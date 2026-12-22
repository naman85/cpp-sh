#pragma once

#include <string>
#include <unistd.h>
#include <vector>

namespace cppsh {

enum class RedirectMode {
    Read,           // <
    WriteTruncate,  // >
    WriteAppend,    // >>
    DuplicateFd,    // >& (e.g., 2>&1, 1>&2)
};

struct Redirection {
    RedirectMode mode{RedirectMode::Read};
    std::string target;      // File path for <, >, >> (unused for DuplicateFd)
    int fd{STDIN_FILENO};    // Destination descriptor (0 for <, 1 for >, 2 for 2>, etc.)
    int dup_target_fd{-1};   // Source descriptor for DuplicateFd (e.g., 1 in 2>&1)
};

struct Command {
    std::vector<std::string> args;
    std::vector<Redirection> redirections;

    [[nodiscard]] bool empty() const noexcept {
        return args.empty() && redirections.empty();
    }

    [[nodiscard]] std::string to_string() const;
};

struct Pipeline {
    std::vector<Command> commands;
    bool background{false};
    std::string raw_line;

    [[nodiscard]] bool empty() const noexcept {
        return commands.empty();
    }

    [[nodiscard]] std::string display_string() const;
};

enum class ListOperator {
    None,
    Always,  // ;
    And,     // &&
    Or,      // ||
};

struct CommandNode {
    Pipeline pipeline;
    ListOperator next_op{ListOperator::None};
};

struct CommandList {
    std::vector<CommandNode> nodes;

    [[nodiscard]] bool empty() const noexcept {
        return nodes.empty();
    }
};

}  // namespace cppsh
