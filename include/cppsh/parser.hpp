#pragma once

#include "cppsh/command.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cppsh {

enum class TokenType {
    Word,
    Pipe,            // |
    OrIf,            // ||
    AndIf,           // &&
    Semicolon,       // ;
    RedirectIn,      // <  (or n<)
    RedirectOut,     // >  (or n>)
    RedirectAppend,  // >> (or n>>)
    RedirectDup,     // >& (or n>&m)
    Background,      // &
    EndOfInput,
};

struct Token {
    TokenType type{TokenType::Word};
    std::string value;
    bool allow_glob{false};
    int fd{-1};  // Explicit fd prefix for redirections (e.g., 2 in 2>err.log)
};

struct ParseResult {
    std::optional<Pipeline> pipeline;
    std::optional<std::string> error;

    [[nodiscard]] bool ok() const noexcept {
        return pipeline.has_value() && !error.has_value();
    }
};

struct ParseListResult {
    std::optional<CommandList> list;
    std::optional<std::string> error;

    [[nodiscard]] bool ok() const noexcept {
        return list.has_value() && !error.has_value();
    }
};

/**
 * @brief Lexer and recursive-descent parser for shell command lines.
 *
 * Handles:
 *  - Single quotes ('...') with literal content
 *  - Double quotes ("...") with variable expansion and basic escapes
 *  - Backslash escaping outside quotes
 *  - Environment and special variable expansion ($VAR, ${VAR}, $?, $$)
 *  - Tilde expansion (~, ~/...) and unquoted glob expansion (*, ?, [...])
 *  - I/O & fd redirection (<, >, >>, 2>, 2>>, 2>&1, 1>&2, etc.)
 *  - Multi-stage pipelines (|)
 *  - Command chaining (&&, ||, ;)
 *  - Background execution (&)
 *  - Line comments (#)
 */
class Parser {
public:
    using VarResolver = std::function<std::optional<std::string>(std::string_view)>;

    explicit Parser(VarResolver resolver = default_env_resolver);

    [[nodiscard]] ParseResult parse(std::string_view input) const;
    [[nodiscard]] ParseListResult parse_list(std::string_view input) const;

private:
    struct TokenizeResult {
        std::vector<Token> tokens;
        std::optional<std::string> error;
    };

    [[nodiscard]] TokenizeResult tokenize(std::string_view input) const;
    [[nodiscard]] std::optional<std::string> expand_variable(
        std::string_view input,
        std::size_t& pos) const;

    [[nodiscard]] static std::optional<std::string> default_env_resolver(
        std::string_view name);

    VarResolver resolver_;
};

}  // namespace cppsh
