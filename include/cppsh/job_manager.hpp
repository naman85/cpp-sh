#pragma once

#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <vector>

namespace cppsh {

enum class JobState {
    Running,
    Stopped,
    Done,
};

struct JobProcess {
    pid_t pid{0};
    bool completed{false};
    bool stopped{false};
    int status{0};
};

struct Job {
    int id{0};
    pid_t pgid{0};
    std::string command;
    JobState state{JobState::Running};
    std::vector<JobProcess> processes;

    [[nodiscard]] bool is_completed() const noexcept;
    [[nodiscard]] bool is_stopped() const noexcept;
    [[nodiscard]] bool is_running() const noexcept;
    [[nodiscard]] int last_exit_status() const noexcept;
    void refresh_state() noexcept;
};

/**
 * @brief Tracks background and stopped foreground process groups (jobs).
 */
class JobManager {
public:
    JobManager() = default;

    /**
     * @brief Register a newly launched pipeline as a job and return its ID.
     */
    int add_job(
        pid_t pgid,
        const std::vector<pid_t>& pids,
        std::string command,
        JobState initial_state = JobState::Running);

    /**
     * @brief Drain async SIGCHLD events, update job states, optionally print
     *        status transitions, and remove completed jobs.
     */
    void reap_and_update(bool announce = true);

    /**
     * @brief Apply a waitpid() status update to the matching process.
     * @return True if the pid belonged to a tracked job.
     */
    bool update_process_status(pid_t pid, int status);

    [[nodiscard]] Job* find_job(int job_id) noexcept;
    [[nodiscard]] const Job* find_job(int job_id) const noexcept;
    [[nodiscard]] Job* find_default_job() noexcept;
    [[nodiscard]] Job* find_by_pgid(pid_t pgid) noexcept;

    bool remove_job(int job_id);

    /**
     * @brief Print active and stopped jobs in standard POSIX shell format.
     */
    void list_jobs(std::ostream& out) const;

    /**
     * @brief Parse a job specifier such as "", "%1", "1", "%+", "%%", "%-".
     */
    [[nodiscard]] std::optional<int> resolve_job_spec(
        std::string_view spec) const;

    [[nodiscard]] bool empty() const noexcept { return jobs_.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return jobs_.size(); }

    static void print_job_status(
        std::ostream& out,
        const Job& job,
        char marker,
        std::string_view state_label,
        bool show_ampersand = false);

private:
    [[nodiscard]] std::optional<int> current_job_id() const noexcept;
    [[nodiscard]] std::optional<int> previous_job_id() const noexcept;
    void compact_next_id() noexcept;

    std::vector<Job> jobs_;
    int next_job_id_{1};
};

}  // namespace cppsh
