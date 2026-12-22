#include "cppsh/job_manager.hpp"
#include "cppsh/signal_handler.hpp"

#include <algorithm>
#include <iomanip>
#include <iostream>
#include <sys/wait.h>

using namespace std;

namespace cppsh {

bool Job::is_completed() const noexcept {
    return all_of(processes.begin(), processes.end(), [](const JobProcess& p) {
        return p.completed;
    });
}

bool Job::is_stopped() const noexcept {
    if (is_completed()) {
        return false;
    }
    bool any_stopped = false;
    for (const auto& p : processes) {
        if (!p.completed && !p.stopped) {
            return false;
        }
        if (p.stopped) {
            any_stopped = true;
        }
    }
    return any_stopped;
}

bool Job::is_running() const noexcept {
    return !is_completed() && !is_stopped();
}

int Job::last_exit_status() const noexcept {
    if (processes.empty()) {
        return 0;
    }
    int status = processes.back().status;
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    if (WIFSTOPPED(status)) {
        return 128 + WSTOPSIG(status);
    }
    return 1;
}

void Job::refresh_state() noexcept {
    if (is_completed()) {
        state = JobState::Done;
    } else if (is_stopped()) {
        state = JobState::Stopped;
    } else {
        state = JobState::Running;
    }
}

int JobManager::add_job(
    pid_t pgid,
    const vector<pid_t>& pids,
    string command,
    JobState initial_state) {
    Job job;
    job.id = next_job_id_++;
    job.pgid = pgid;
    job.command = std::move(command);
    job.state = initial_state;
    job.processes.reserve(pids.size());

    for (pid_t pid : pids) {
        JobProcess proc;
        proc.pid = pid;
        proc.stopped = (initial_state == JobState::Stopped);
        job.processes.push_back(proc);
    }

    int assigned_id = job.id;
    jobs_.push_back(std::move(job));
    return assigned_id;
}

bool JobManager::update_process_status(pid_t pid, int status) {
    for (auto& job : jobs_) {
        for (auto& proc : job.processes) {
            if (proc.pid == pid) {
                proc.status = status;
                if (WIFSTOPPED(status)) {
                    proc.stopped = true;
                    proc.completed = false;
                } else if (WIFCONTINUED(status)) {
                    proc.stopped = false;
                    proc.completed = false;
                } else if (WIFEXITED(status) || WIFSIGNALED(status)) {
                    proc.completed = true;
                    proc.stopped = false;
                }
                job.refresh_state();
                return true;
            }
        }
    }
    return false;
}

void JobManager::reap_and_update(bool announce) {
    SigChldGuard guard;

    bool overflowed = false;
    auto events = SignalManager::drain_child_events(&overflowed);

    // Track state before applying updates so we only notify on transitions.
    vector<pair<int, JobState>> prev_states;
    prev_states.reserve(jobs_.size());
    for (const auto& job : jobs_) {
        prev_states.emplace_back(job.id, job.state);
    }

    for (const auto& ev : events) {
        update_process_status(ev.pid, ev.status);
    }

    // Fallback sweep if the async signal queue reached capacity.
    if (overflowed) {
        while (true) {
            int status = 0;
            pid_t pid = ::waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED);
            if (pid <= 0) {
                break;
            }
            update_process_status(pid, status);
        }
    }

    auto find_prev = [&](int id) -> JobState {
        for (const auto& [jid, st] : prev_states) {
            if (jid == id) {
                return st;
            }
        }
        return JobState::Running;
    };

    if (announce) {
        auto cur = current_job_id();
        auto prev = previous_job_id();

        for (const auto& job : jobs_) {
            JobState before = find_prev(job.id);
            char marker = ' ';
            if (cur.has_value() && job.id == *cur) {
                marker = '+';
            } else if (prev.has_value() && job.id == *prev) {
                marker = '-';
            }

            if (job.state == JobState::Done && before != JobState::Done) {
                print_job_status(cerr, job, marker, "Done", false);
            } else if (
                job.state == JobState::Stopped &&
                before != JobState::Stopped) {
                print_job_status(cerr, job, marker, "Stopped", false);
            }
        }
    }

    erase_if(jobs_, [](const Job& job) { return job.is_completed(); });
    compact_next_id();
}

Job* JobManager::find_job(int job_id) noexcept {
    for (auto& job : jobs_) {
        if (job.id == job_id) {
            return &job;
        }
    }
    return nullptr;
}

const Job* JobManager::find_job(int job_id) const noexcept {
    for (const auto& job : jobs_) {
        if (job.id == job_id) {
            return &job;
        }
    }
    return nullptr;
}

Job* JobManager::find_default_job() noexcept {
    auto id = current_job_id();
    return id.has_value() ? find_job(*id) : nullptr;
}

Job* JobManager::find_by_pgid(pid_t pgid) noexcept {
    for (auto& job : jobs_) {
        if (job.pgid == pgid) {
            return &job;
        }
    }
    return nullptr;
}

bool JobManager::remove_job(int job_id) {
    size_t removed = erase_if(jobs_, [job_id](const Job& job) {
        return job.id == job_id;
    });
    compact_next_id();
    return removed > 0;
}

optional<int> JobManager::current_job_id() const noexcept {
    // Prefer the most recent stopped job, else the most recent job overall.
    for (auto it = jobs_.rbegin(); it != jobs_.rend(); ++it) {
        if (it->state == JobState::Stopped) {
            return it->id;
        }
    }
    if (!jobs_.empty()) {
        return jobs_.back().id;
    }
    return nullopt;
}

optional<int> JobManager::previous_job_id() const noexcept {
    auto cur = current_job_id();
    if (!cur.has_value() || jobs_.size() < 2) {
        return nullopt;
    }
    for (auto it = jobs_.rbegin(); it != jobs_.rend(); ++it) {
        if (it->id != *cur && it->state == JobState::Stopped) {
            return it->id;
        }
    }
    for (auto it = jobs_.rbegin(); it != jobs_.rend(); ++it) {
        if (it->id != *cur) {
            return it->id;
        }
    }
    return nullopt;
}

void JobManager::compact_next_id() noexcept {
    int max_id = 0;
    for (const auto& job : jobs_) {
        if (job.id > max_id) {
            max_id = job.id;
        }
    }
    next_job_id_ = max_id + 1;
}

void JobManager::print_job_status(
    ostream& out,
    const Job& job,
    char marker,
    string_view state_label,
    bool show_ampersand) {
    out << '[' << job.id << ']' << marker << "  "
        << left << setw(24) << state_label << right
        << job.command;
    if (show_ampersand) {
        out << " &";
    }
    out << '\n';
}

void JobManager::list_jobs(ostream& out) const {
    auto cur = current_job_id();
    auto prev = previous_job_id();

    for (const auto& job : jobs_) {
        char marker = ' ';
        if (cur.has_value() && job.id == *cur) {
            marker = '+';
        } else if (prev.has_value() && job.id == *prev) {
            marker = '-';
        }

        string_view label = "Running";
        bool show_amp = false;
        if (job.state == JobState::Stopped) {
            label = "Stopped";
        } else if (job.state == JobState::Done) {
            label = "Done";
        } else {
            show_amp = true;
        }

        print_job_status(out, job, marker, label, show_amp);
    }
}

optional<int> JobManager::resolve_job_spec(string_view spec) const {
    if (spec.empty() || spec == "%+" || spec == "%%" || spec == "%") {
        return current_job_id();
    }
    if (spec == "%-") {
        return previous_job_id();
    }

    string_view num_part = spec;
    if (num_part.starts_with('%')) {
        num_part.remove_prefix(1);
    }
    if (num_part.empty()) {
        return nullopt;
    }

    int id = 0;
    for (char ch : num_part) {
        if (ch < '0' || ch > '9') {
            return nullopt;
        }
        id = id * 10 + (ch - '0');
    }
    return find_job(id) != nullptr ? optional<int>(id) : nullopt;
}

}  // namespace cppsh
