#pragma once

#include <csignal>
#include <sys/types.h>
#include <vector>

namespace cppsh {

struct ChildEvent {
    pid_t pid{0};
    int status{0};
};

/**
 * @brief RAII guard that blocks SIGCHLD for the current scope.
 *
 * Used around fork(), job registration, foreground waitpid(), and event-queue
 * draining to eliminate race conditions with asynchronous SIGCHLD reaping.
 */
class SigChldGuard {
public:
    SigChldGuard() noexcept;
    ~SigChldGuard() noexcept;

    SigChldGuard(const SigChldGuard&) = delete;
    SigChldGuard& operator=(const SigChldGuard&) = delete;
    SigChldGuard(SigChldGuard&&) = delete;
    SigChldGuard& operator=(SigChldGuard&&) = delete;

private:
    sigset_t old_mask_{};
    bool active_{false};
};

/**
 * @brief Manages POSIX signal dispositions via sigaction() and async-signal-safe
 *        SIGCHLD reaping.
 */
class SignalManager {
public:
    /**
     * @brief Configure shell signal handlers.
     * @param interactive When true, handles SIGINT gracefully at the prompt and
     *                    ignores SIGTSTP/SIGTTIN/SIGTTOU for job control.
     */
    static void install_shell_handlers(bool interactive);

    /**
     * @brief Restore default signal dispositions and unblock SIGCHLD in a
     *        forked child process prior to execvp().
     */
    static void restore_child_defaults() noexcept;

    /**
     * @brief Drain events queued asynchronously by the SIGCHLD handler.
     * @param overflowed Set to true if the fixed-size queue filled up and the
     *                   caller should perform a fallback waitpid() sweep.
     */
    [[nodiscard]] static std::vector<ChildEvent> drain_child_events(
        bool* overflowed = nullptr);

    /**
     * @brief Check and clear whether SIGINT was received while idle at prompt.
     */
    [[nodiscard]] static bool consume_sigint() noexcept;

    /**
     * @brief Check whether any SIGCHLD event has been queued since last drain.
     */
    [[nodiscard]] static bool has_pending_child_events() noexcept;
};

}  // namespace cppsh
