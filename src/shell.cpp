#include "cppsh/shell.hpp"
#include "cppsh/signal_handler.hpp"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <unistd.h>

using namespace std;

namespace cppsh {

Shell::Shell(bool allow_interactive) {
    init_terminal(allow_interactive);

    parser_ = make_unique<Parser>([this](string_view name) -> optional<string> {
        if (name == "?") {
            return to_string(executor_ ? executor_->last_exit_status() : 0);
        }
        if (name == "$") {
            return to_string(static_cast<long>(::getpid()));
        }
        string key(name);
        if (const char* val = ::getenv(key.c_str()); val != nullptr) {
            return string(val);
        }
        return nullopt;
    });

    executor_ = make_unique<Executor>(
        job_manager_,
        shell_pgid_,
        terminal_fd_,
        interactive_);
}

void Shell::init_terminal(bool allow_interactive) {
    terminal_fd_ = STDIN_FILENO;
    interactive_ = allow_interactive && (::isatty(terminal_fd_) == 1);

    if (interactive_) {
        // Ensure the shell has a controlling terminal and is in the foreground
        // before taking terminal control.
        pid_t fg_pgid = ::tcgetpgrp(terminal_fd_);
        if (fg_pgid == -1) {
            interactive_ = false;
            shell_pgid_ = ::getpgrp();
            SignalManager::install_shell_handlers(false);
            return;
        }

        while ((fg_pgid = ::tcgetpgrp(terminal_fd_)) != -1 &&
               fg_pgid != (shell_pgid_ = ::getpgrp())) {
            ::kill(-shell_pgid_, SIGTTIN);
        }

        // Ignore job-control signals before manipulating process groups.
        SignalManager::install_shell_handlers(true);

        shell_pgid_ = ::getpid();
        if (::setpgid(shell_pgid_, shell_pgid_) < 0 && errno != EPERM) {
            perror("cpp-sh: setpgid");
        }
        ::tcsetpgrp(terminal_fd_, shell_pgid_);
    } else {
        shell_pgid_ = ::getpgrp();
        SignalManager::install_shell_handlers(false);
    }
}

string Shell::format_prompt() const {
    error_code ec;
    string cwd = filesystem::current_path(ec).string();
    if (ec) {
        cwd = "?";
    } else if (const char* home = ::getenv("HOME"); home != nullptr && home[0] != '\0') {
        string_view home_sv(home);
        if (cwd == home_sv) {
            cwd = "~";
        } else if (cwd.starts_with(home_sv) && cwd.size() > home_sv.size() &&
                   cwd[home_sv.size()] == '/') {
            cwd.replace(0, home_sv.size(), "~");
        }
    }

    if (::isatty(STDOUT_FILENO) == 1) {
        return "\033[1;32mcpp-sh\033[0m:\033[1;34m" + cwd + "\033[0m$ ";
    }
    return "cpp-sh:" + cwd + "$ ";
}

int Shell::run_command(string_view line) {
    job_manager_.reap_and_update(interactive_);

    ParseListResult parsed = parser_->parse_list(line);
    if (!parsed.ok()) {
        cerr << "cpp-sh: syntax error: "
             << parsed.error.value_or("invalid command") << '\n';
        executor_->set_last_exit_status(2);
        return 2;
    }

    if (!parsed.list.has_value() || parsed.list->empty()) {
        return executor_->last_exit_status();
    }

    int status = executor_->last_exit_status();
    bool should_run = true;

    for (const auto& node : parsed.list->nodes) {
        if (should_run) {
            status = executor_->execute(node.pipeline);
            if (executor_->exit_requested()) {
                return status;
            }
        }

        switch (node.next_op) {
            case ListOperator::And:
                should_run = (status == 0);
                break;
            case ListOperator::Or:
                should_run = (status != 0);
                break;
            case ListOperator::Always:
            case ListOperator::None:
                should_run = true;
                break;
        }
    }

    return status;
}

int Shell::run_repl() {
    filesystem::path history_path;
    if (interactive_) {
        history_path = LineEditor::default_history_path();
        line_editor_.load_history(history_path);
    }

    string line;

    while (!executor_->exit_requested()) {
        job_manager_.reap_and_update(interactive_);

        if (interactive_) {
            ReadLineResult input = line_editor_.read_line(format_prompt());
            if (input.status == ReadStatus::Interrupted) {
                (void)SignalManager::consume_sigint();
                continue;
            }
            if (input.status == ReadStatus::Eof) {
                break;
            }
            line = std::move(input.line);
            line_editor_.add_history(line);
        } else {
            if (!getline(cin, line)) {
                if (SignalManager::consume_sigint()) {
                    clearerr(stdin);
                    cin.clear();
                    continue;
                }
                if (cin.eof()) {
                    break;
                }
                clearerr(stdin);
                cin.clear();
                continue;
            }
        }

        run_command(line);
    }

    if (interactive_) {
        line_editor_.save_history(history_path);
    }

    // Reap any already-terminated background jobs before exiting.
    job_manager_.reap_and_update(false);
    return executor_->last_exit_status();
}

}  // namespace cppsh
