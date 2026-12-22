#pragma once

#include "cppsh/command.hpp"
#include "cppsh/job_manager.hpp"

#include <string_view>
#include <sys/types.h>
#include <vector>

namespace cppsh {

/**
 * @brief Executes parsed pipelines, standalone built-ins, redirections,
 *        and foreground/background job control transitions.
 */
class Executor {
public:
    Executor(
        JobManager& job_manager,
        pid_t shell_pgid,
        int terminal_fd,
        bool interactive);

    /**
     * @brief Execute a parsed pipeline and return its exit status.
     */
    int execute(const Pipeline& pipeline);

    [[nodiscard]] int last_exit_status() const noexcept {
        return last_exit_status_;
    }

    void set_last_exit_status(int status) noexcept {
        last_exit_status_ = status;
    }

    [[nodiscard]] bool exit_requested() const noexcept {
        return exit_requested_;
    }

    [[nodiscard]] static bool is_builtin(std::string_view name) noexcept;

private:
    int execute_builtin_in_parent(const Command& cmd);
    int dispatch_builtin(const Command& cmd);
    int execute_pipeline(const Pipeline& pipeline);
    int wait_for_foreground(int job_id);

    void give_terminal_to(pid_t pgid) const noexcept;
    void reclaim_terminal() const noexcept;

    // Built-in implementations
    int builtin_cd(const Command& cmd);
    int builtin_pwd(const Command& cmd);
    int builtin_exit(const Command& cmd);
    int builtin_export(const Command& cmd);
    int builtin_jobs(const Command& cmd);
    int builtin_fg(const Command& cmd);
    int builtin_bg(const Command& cmd);

    static bool apply_redirections(
        const std::vector<Redirection>& redirections);
    static void exec_external(const Command& cmd);

    JobManager& job_manager_;
    pid_t shell_pgid_;
    int terminal_fd_;
    bool interactive_;
    int last_exit_status_{0};
    bool exit_requested_{false};
};

}  // namespace cppsh
