#include "cppsh/signal_handler.hpp"

#include <cerrno>
#include <sys/wait.h>

using namespace std;

namespace cppsh {

namespace {

constexpr size_t kEventQueueCapacity = 256;

struct RawChildEvent {
    volatile sig_atomic_t pid{0};
    volatile sig_atomic_t status{0};
};

// Accessed strictly by the SIGCHLD handler (producer) and drained while
// SIGCHLD is blocked via SigChldGuard (consumer), making access race-free and
// strictly async-signal-safe.
RawChildEvent g_event_queue[kEventQueueCapacity];
volatile sig_atomic_t g_queue_head = 0;
volatile sig_atomic_t g_queue_tail = 0;
volatile sig_atomic_t g_queue_overflow = 0;
volatile sig_atomic_t g_sigint_received = 0;

void sigchld_handler(int /*sig*/) {
    const int saved_errno = errno;

    while (true) {
        int status = 0;
        pid_t pid = ::waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED);
        if (pid > 0) {
            auto head = static_cast<size_t>(g_queue_head);
            auto tail = static_cast<size_t>(g_queue_tail);
            size_t next_head = (head + 1) % kEventQueueCapacity;

            if (next_head != tail) {
                g_event_queue[head].pid = static_cast<sig_atomic_t>(pid);
                g_event_queue[head].status = static_cast<sig_atomic_t>(status);
                g_queue_head = static_cast<sig_atomic_t>(next_head);
            } else {
                g_queue_overflow = 1;
            }
        } else if (pid == -1 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }

    errno = saved_errno;
}

void sigint_handler(int /*sig*/) {
    g_sigint_received = 1;
}

void set_signal_disposition(int sig, void (*handler)(int), int flags) noexcept {
    struct sigaction sa{};
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = flags;
    ::sigaction(sig, &sa, nullptr);
}

}  // namespace

SigChldGuard::SigChldGuard() noexcept {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    if (::sigprocmask(SIG_BLOCK, &mask, &old_mask_) == 0) {
        active_ = true;
    }
}

SigChldGuard::~SigChldGuard() noexcept {
    if (active_) {
        ::sigprocmask(SIG_SETMASK, &old_mask_, nullptr);
    }
}

void SignalManager::install_shell_handlers(bool interactive) {
    // Reap background children asynchronously via SIGCHLD.
    set_signal_disposition(SIGCHLD, sigchld_handler, SA_RESTART);

    if (interactive) {
        // Do not restart blocking reads on SIGINT so Ctrl+C cleanly resets
        // the prompt when no foreground child is running.
        set_signal_disposition(SIGINT, sigint_handler, 0);

        // Protect the shell itself from terminal stop/background signals.
        set_signal_disposition(SIGTSTP, SIG_IGN, 0);
        set_signal_disposition(SIGTTIN, SIG_IGN, 0);
        set_signal_disposition(SIGTTOU, SIG_IGN, 0);
        set_signal_disposition(SIGQUIT, SIG_IGN, 0);
    }
}

void SignalManager::restore_child_defaults() noexcept {
    set_signal_disposition(SIGINT, SIG_DFL, 0);
    set_signal_disposition(SIGQUIT, SIG_DFL, 0);
    set_signal_disposition(SIGTSTP, SIG_DFL, 0);
    set_signal_disposition(SIGTTIN, SIG_DFL, 0);
    set_signal_disposition(SIGTTOU, SIG_DFL, 0);
    set_signal_disposition(SIGCHLD, SIG_DFL, 0);

    sigset_t empty;
    sigemptyset(&empty);
    ::sigprocmask(SIG_SETMASK, &empty, nullptr);
}

vector<ChildEvent> SignalManager::drain_child_events(bool* overflowed) {
    SigChldGuard guard;

    vector<ChildEvent> events;
    auto head = static_cast<size_t>(g_queue_head);
    auto tail = static_cast<size_t>(g_queue_tail);

    while (tail != head) {
        events.push_back(ChildEvent{
            static_cast<pid_t>(g_event_queue[tail].pid),
            static_cast<int>(g_event_queue[tail].status),
        });
        tail = (tail + 1) % kEventQueueCapacity;
    }

    g_queue_tail = static_cast<sig_atomic_t>(tail);

    bool ovf = (g_queue_overflow != 0);
    g_queue_overflow = 0;
    if (overflowed != nullptr) {
        *overflowed = ovf;
    }

    return events;
}

bool SignalManager::consume_sigint() noexcept {
    if (g_sigint_received != 0) {
        g_sigint_received = 0;
        return true;
    }
    return false;
}

bool SignalManager::has_pending_child_events() noexcept {
    return g_queue_head != g_queue_tail || g_queue_overflow != 0;
}

}  // namespace cppsh
