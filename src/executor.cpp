#include "cppsh/executor.hpp"
#include "cppsh/signal_handler.hpp"
#include "cppsh/unique_fd.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>

extern char** environ;

using namespace std;

namespace cppsh {

namespace {

constexpr array<string_view, 7> kBuiltins = {
    "cd",
    "pwd",
    "exit",
    "export",
    "jobs",
    "fg",
    "bg",
};

bool is_valid_env_name(string_view name) noexcept {
    if (name.empty()) {
        return false;
    }
    char first = name[0];
    if (!((first >= 'A' && first <= 'Z') ||
          (first >= 'a' && first <= 'z') ||
          first == '_')) {
        return false;
    }
    for (char ch : name.substr(1)) {
        if (!((ch >= 'A' && ch <= 'Z') ||
              (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') ||
              ch == '_')) {
            return false;
        }
    }
    return true;
}

string strip_trailing_ampersand(string cmd) {
    while (!cmd.empty() && cmd.back() == ' ') {
        cmd.pop_back();
    }
    if (!cmd.empty() && cmd.back() == '&') {
        cmd.pop_back();
        while (!cmd.empty() && cmd.back() == ' ') {
            cmd.pop_back();
        }
    }
    return cmd;
}

}  // namespace

Executor::Executor(
    JobManager& job_manager,
    pid_t shell_pgid,
    int terminal_fd,
    bool interactive)
    : job_manager_(job_manager),
      shell_pgid_(shell_pgid),
      terminal_fd_(terminal_fd),
      interactive_(interactive) {}

bool Executor::is_builtin(string_view name) noexcept {
    return find(kBuiltins.begin(), kBuiltins.end(), name) != kBuiltins.end();
}

void Executor::give_terminal_to(pid_t pgid) const noexcept {
    if (interactive_ && terminal_fd_ >= 0) {
        ::tcsetpgrp(terminal_fd_, pgid);
    }
}

void Executor::reclaim_terminal() const noexcept {
    if (interactive_ && terminal_fd_ >= 0) {
        ::tcsetpgrp(terminal_fd_, shell_pgid_);
    }
}

bool Executor::apply_redirections(const vector<Redirection>& redirections) {
    try {
        for (const auto& redir : redirections) {
            if (redir.mode == RedirectMode::DuplicateFd) {
                if (::fcntl(redir.dup_target_fd, F_GETFD) == -1) {
                    cerr << "cpp-sh: redirection error: " << redir.dup_target_fd
                         << ": Bad file descriptor\n";
                    return false;
                }
                UniqueFd::duplicate_to(redir.dup_target_fd, redir.fd);
                continue;
            }

            int flags = 0;
            switch (redir.mode) {
                case RedirectMode::Read:
                    flags = O_RDONLY;
                    break;
                case RedirectMode::WriteTruncate:
                    flags = O_WRONLY | O_CREAT | O_TRUNC;
                    break;
                case RedirectMode::WriteAppend:
                    flags = O_WRONLY | O_CREAT | O_APPEND;
                    break;
                case RedirectMode::DuplicateFd:
                    break;
            }
            UniqueFd fd = UniqueFd::open_file(redir.target, flags, 0644);
            UniqueFd::duplicate_to(fd.get(), redir.fd);
        }
        return true;
    } catch (const system_error& err) {
        cerr << "cpp-sh: redirection error: " << err.what() << '\n';
        return false;
    }
}

void Executor::exec_external(const Command& cmd) {
    vector<char*> argv;
    argv.reserve(cmd.args.size() + 1);
    for (const auto& arg : cmd.args) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);

    ::execvp(argv[0], argv.data());

    const int err = errno;
    cerr << "cpp-sh: " << cmd.args[0] << ": " << strerror(err) << '\n';
    ::_exit(err == ENOENT ? 127 : 126);
}

int Executor::execute(const Pipeline& pipeline) {
    if (pipeline.empty()) {
        return last_exit_status_;
    }

    // Run standalone foreground built-ins directly in the parent process so
    // state changes (cd, export, exit, fg, bg) persist in the shell.
    if (pipeline.commands.size() == 1 && !pipeline.background &&
        is_builtin(pipeline.commands[0].args[0])) {
        last_exit_status_ = execute_builtin_in_parent(pipeline.commands[0]);
        return last_exit_status_;
    }

    last_exit_status_ = execute_pipeline(pipeline);
    return last_exit_status_;
}

int Executor::execute_builtin_in_parent(const Command& cmd) {
    // Save and restore any file descriptors affected by redirections via RAII.
    struct SavedFd {
        int target_fd;
        UniqueFd backup;
    };
    vector<SavedFd> saved;

    if (!cmd.redirections.empty()) {
        try {
            for (const auto& redir : cmd.redirections) {
                bool already_saved = any_of(
                    saved.begin(),
                    saved.end(),
                    [&](const SavedFd& s) { return s.target_fd == redir.fd; });
                if (!already_saved) {
                    saved.push_back({
                        redir.fd,
                        UniqueFd::duplicate_cloexec(redir.fd),
                    });
                }
            }
        } catch (const system_error& err) {
            cerr << "cpp-sh: failed to save descriptor: " << err.what() << '\n';
            return 1;
        }

        if (!apply_redirections(cmd.redirections)) {
            for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
                UniqueFd::duplicate_to(it->backup.get(), it->target_fd);
            }
            return 1;
        }
    }

    int status = dispatch_builtin(cmd);
    fflush(nullptr);

    for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
        UniqueFd::duplicate_to(it->backup.get(), it->target_fd);
    }

    return status;
}

int Executor::dispatch_builtin(const Command& cmd) {
    string_view name = cmd.args[0];
    if (name == "cd") {
        return builtin_cd(cmd);
    }
    if (name == "pwd") {
        return builtin_pwd(cmd);
    }
    if (name == "exit") {
        return builtin_exit(cmd);
    }
    if (name == "export") {
        return builtin_export(cmd);
    }
    if (name == "jobs") {
        return builtin_jobs(cmd);
    }
    if (name == "fg") {
        return builtin_fg(cmd);
    }
    if (name == "bg") {
        return builtin_bg(cmd);
    }
    return 127;
}

int Executor::builtin_cd(const Command& cmd) {
    if (cmd.args.size() > 2) {
        cerr << "cpp-sh: cd: too many arguments\n";
        return 1;
    }

    string target;
    bool print_dir = false;

    if (cmd.args.size() == 1) {
        const char* home = ::getenv("HOME");
        if (home == nullptr || home[0] == '\0') {
            cerr << "cpp-sh: cd: HOME not set\n";
            return 1;
        }
        target = home;
    } else if (cmd.args[1] == "-") {
        const char* oldpwd = ::getenv("OLDPWD");
        if (oldpwd == nullptr || oldpwd[0] == '\0') {
            cerr << "cpp-sh: cd: OLDPWD not set\n";
            return 1;
        }
        target = oldpwd;
        print_dir = true;
    } else {
        target = cmd.args[1];
    }

    error_code ec;
    filesystem::path prev_dir = filesystem::current_path(ec);
    if (::chdir(target.c_str()) != 0) {
        cerr << "cpp-sh: cd: " << target << ": " << strerror(errno) << '\n';
        return 1;
    }

    filesystem::path new_dir = filesystem::current_path(ec);
    if (!prev_dir.empty()) {
        ::setenv("OLDPWD", prev_dir.c_str(), 1);
    }
    if (!new_dir.empty()) {
        ::setenv("PWD", new_dir.c_str(), 1);
        if (print_dir) {
            cout << new_dir.string() << '\n';
        }
    }
    return 0;
}

int Executor::builtin_pwd(const Command& /*cmd*/) {
    error_code ec;
    filesystem::path cwd = filesystem::current_path(ec);
    if (ec) {
        cerr << "cpp-sh: pwd: " << ec.message() << '\n';
        return 1;
    }
    cout << cwd.string() << '\n';
    return 0;
}

int Executor::builtin_exit(const Command& cmd) {
    if (cmd.args.size() > 2) {
        cerr << "cpp-sh: exit: too many arguments\n";
        return 1;
    }

    int code = last_exit_status_;
    if (cmd.args.size() == 2) {
        string_view arg = cmd.args[1];
        int parsed = 0;
        auto [ptr, ec] = from_chars(arg.data(), arg.data() + arg.size(), parsed);
        if (ec != errc{} || ptr != arg.data() + arg.size()) {
            cerr << "cpp-sh: exit: " << arg << ": numeric argument required\n";
            exit_requested_ = true;
            return 2;
        }
        code = parsed & 0xFF;
    }

    exit_requested_ = true;
    return code;
}

int Executor::builtin_export(const Command& cmd) {
    if (cmd.args.size() == 1) {
        vector<string> vars;
        if (environ != nullptr) {
            for (char** env = environ; *env != nullptr; ++env) {
                vars.emplace_back(*env);
            }
        }
        sort(vars.begin(), vars.end());
        for (const auto& entry : vars) {
            cout << "export " << entry << '\n';
        }
        return 0;
    }

    int status = 0;
    for (size_t i = 1; i < cmd.args.size(); ++i) {
        string_view arg = cmd.args[i];
        size_t eq_pos = arg.find('=');

        if (eq_pos == string_view::npos) {
            if (!is_valid_env_name(arg)) {
                cerr << "cpp-sh: export: '" << arg << "': not a valid identifier\n";
                status = 1;
            }
            continue;
        }

        string_view name = arg.substr(0, eq_pos);
        string_view value = arg.substr(eq_pos + 1);
        if (!is_valid_env_name(name)) {
            cerr << "cpp-sh: export: '" << arg << "': not a valid identifier\n";
            status = 1;
            continue;
        }

        string key(name);
        string val(value);
        if (::setenv(key.c_str(), val.c_str(), 1) != 0) {
            cerr << "cpp-sh: export: " << strerror(errno) << '\n';
            status = 1;
        }
    }
    return status;
}

int Executor::builtin_jobs(const Command& /*cmd*/) {
    job_manager_.reap_and_update(false);
    job_manager_.list_jobs(cout);
    return 0;
}

int Executor::builtin_fg(const Command& cmd) {
    job_manager_.reap_and_update(false);

    string_view spec = (cmd.args.size() >= 2) ? string_view(cmd.args[1]) : "";
    auto job_id = job_manager_.resolve_job_spec(spec);
    if (!job_id.has_value()) {
        cerr << "cpp-sh: fg: " << (spec.empty() ? "current" : spec)
             << ": no such job\n";
        return 1;
    }

    Job* job = job_manager_.find_job(*job_id);
    if (job == nullptr) {
        return 1;
    }

    cout << job->command << '\n';

    SigChldGuard guard;
    pid_t pgid = job->pgid;

    give_terminal_to(pgid);
    if (job->state == JobState::Stopped) {
        for (auto& proc : job->processes) {
            if (proc.stopped) {
                proc.stopped = false;
            }
        }
        job->refresh_state();
        if (::kill(-pgid, SIGCONT) == -1) {
            reclaim_terminal();
            cerr << "cpp-sh: fg: kill(SIGCONT): " << strerror(errno) << '\n';
            return 1;
        }
    }

    int status = wait_for_foreground(*job_id);
    reclaim_terminal();
    return status;
}

int Executor::builtin_bg(const Command& cmd) {
    job_manager_.reap_and_update(false);

    string_view spec = (cmd.args.size() >= 2) ? string_view(cmd.args[1]) : "";
    auto job_id = job_manager_.resolve_job_spec(spec);
    if (!job_id.has_value()) {
        cerr << "cpp-sh: bg: " << (spec.empty() ? "current" : spec)
             << ": no such job\n";
        return 1;
    }

    Job* job = job_manager_.find_job(*job_id);
    if (job == nullptr) {
        return 1;
    }

    if (job->state == JobState::Running) {
        cerr << "cpp-sh: bg: job " << job->id << " already in background\n";
        return 0;
    }

    for (auto& proc : job->processes) {
        if (proc.stopped) {
            proc.stopped = false;
        }
    }
    job->refresh_state();

    if (::kill(-job->pgid, SIGCONT) == -1) {
        cerr << "cpp-sh: bg: kill(SIGCONT): " << strerror(errno) << '\n';
        return 1;
    }

    cout << '[' << job->id << "]+ " << job->command << " &\n";
    return 0;
}

int Executor::execute_pipeline(const Pipeline& pipeline) {
    // Block SIGCHLD throughout fork(), setpgid(), job registration, and
    // foreground waiting to prevent races with async child reaping.
    SigChldGuard guard;

    const size_t num_cmds = pipeline.commands.size();
    vector<pid_t> child_pids;
    child_pids.reserve(num_cmds);

    pid_t pgid = 0;
    UniqueFd prev_pipe_read;

    for (size_t i = 0; i < num_cmds; ++i) {
        const Command& cmd = pipeline.commands[i];
        const bool is_first = (i == 0);
        const bool is_last = (i == num_cmds - 1);

        UniqueFd pipe_read;
        UniqueFd pipe_write;

        if (!is_last) {
            try {
                auto [r, w] = UniqueFd::create_pipe();
                pipe_read = std::move(r);
                pipe_write = std::move(w);
            } catch (const system_error& err) {
                cerr << "cpp-sh: pipe failed: " << err.what() << '\n';
                return 1;
            }
        }

        pid_t pid = ::fork();
        if (pid == -1) {
            cerr << "cpp-sh: fork failed: " << strerror(errno) << '\n';
            return 1;
        }

        if (pid == 0) {
            // --- Child process ---
            // Move into the job's process group and acquire the terminal while
            // SIGTTOU is still ignored (before restoring default handlers).
            // Otherwise tcsetpgrp() from a background pgid stops the child with
            // SIGTTOU before execvp().
            pid_t child_pgid = is_first ? 0 : pgid;
            ::setpgid(0, child_pgid);
            if (!pipeline.background && interactive_ && terminal_fd_ >= 0) {
                ::tcsetpgrp(terminal_fd_, is_first ? ::getpid() : pgid);
            }

            SignalManager::restore_child_defaults();

            try {
                if (prev_pipe_read.valid()) {
                    UniqueFd::duplicate_to(prev_pipe_read.get(), STDIN_FILENO);
                }
                if (pipe_write.valid()) {
                    UniqueFd::duplicate_to(pipe_write.get(), STDOUT_FILENO);
                }
            } catch (const system_error& err) {
                cerr << "cpp-sh: pipe dup2 failed: " << err.what() << '\n';
                ::_exit(1);
            }

            // Close all pipe descriptors explicitly (FD_CLOEXEC is also set).
            prev_pipe_read.reset();
            pipe_read.reset();
            pipe_write.reset();

            // Redirections take precedence over pipe endpoints per POSIX sh.
            if (!apply_redirections(cmd.redirections)) {
                ::_exit(1);
            }

            if (is_builtin(cmd.args[0])) {
                int rc = dispatch_builtin(cmd);
                fflush(nullptr);
                ::_exit(rc);
            }

            exec_external(cmd);
        }

        // --- Parent process ---
        if (is_first) {
            pgid = pid;
        }
        // Set pgid in parent too to avoid the classic fork/exec race.
        ::setpgid(pid, pgid);
        child_pids.push_back(pid);

        // Close descriptors no longer needed in the parent.
        prev_pipe_read.reset();
        pipe_write.reset();
        prev_pipe_read = std::move(pipe_read);
    }

    string job_cmd = strip_trailing_ampersand(pipeline.display_string());
    int job_id = job_manager_.add_job(
        pgid,
        child_pids,
        std::move(job_cmd),
        JobState::Running);

    if (pipeline.background) {
        if (interactive_) {
            cerr << '[' << job_id << "] " << pgid << '\n';
        }
        return 0;
    }

    give_terminal_to(pgid);
    int exit_status = wait_for_foreground(job_id);
    reclaim_terminal();
    return exit_status;
}

int Executor::wait_for_foreground(int job_id) {
    Job* job = job_manager_.find_job(job_id);
    if (job == nullptr) {
        return 0;
    }

    const pid_t pgid = job->pgid;

    while (!job->is_completed() && !job->is_stopped()) {
        int status = 0;
        pid_t pid = ::waitpid(-pgid, &status, WUNTRACED);
        if (pid > 0) {
            job_manager_.update_process_status(pid, status);
        } else if (pid == -1 && errno == EINTR) {
            continue;
        } else if (pid == -1 && errno == ECHILD) {
            // All children in the process group have already been reaped.
            for (auto& proc : job->processes) {
                proc.completed = true;
                proc.stopped = false;
            }
            job->refresh_state();
            break;
        } else {
            break;
        }
    }

    int exit_status = job->last_exit_status();
    if (job->is_stopped()) {
        cerr << '\n';
        JobManager::print_job_status(cerr, *job, '+', "Stopped", false);
    } else {
        job_manager_.remove_job(job_id);
    }

    return exit_status;
}

}  // namespace cppsh
