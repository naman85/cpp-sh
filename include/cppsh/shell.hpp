#pragma once

#include "cppsh/executor.hpp"
#include "cppsh/job_manager.hpp"
#include "cppsh/line_editor.hpp"
#include "cppsh/parser.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <sys/types.h>

namespace cppsh {

/**
 * @brief Top-level shell controller owning the REPL, parser, job manager,
 *        and executor.
 */
class Shell {
public:
    explicit Shell(bool allow_interactive = true);

    /**
     * @brief Run the shell interactively (if stdin is a TTY) or read commands
     *        from stdin line-by-line until EOF or `exit`.
     */
    int run_repl();

    /**
     * @brief Execute a single command line (e.g., via `-c` option).
     */
    int run_command(std::string_view line);

private:
    void init_terminal(bool allow_interactive);
    [[nodiscard]] std::string format_prompt() const;

    bool interactive_{false};
    int terminal_fd_{-1};
    pid_t shell_pgid_{0};

    JobManager job_manager_;
    LineEditor line_editor_;
    std::unique_ptr<Executor> executor_;
    std::unique_ptr<Parser> parser_;
};

}  // namespace cppsh
