#include "cppsh/parser.hpp"

#include <cctype>
#include <charconv>
#include <cstdlib>
#include <glob.h>
#include <sstream>

using namespace std;

namespace cppsh {

namespace {

bool is_var_start(char ch) noexcept {
    auto u = static_cast<unsigned char>(ch);
    return isalpha(u) != 0 || ch == '_';
}

bool is_var_char(char ch) noexcept {
    auto u = static_cast<unsigned char>(ch);
    return isalnum(u) != 0 || ch == '_';
}

bool is_operator_char(char ch) noexcept {
    return ch == '|' || ch == '<' || ch == '>' || ch == '&' || ch == ';';
}

optional<int> parse_nonneg_int(string_view s) noexcept {
    if (s.empty()) {
        return nullopt;
    }
    int value = 0;
    auto [ptr, ec] = from_chars(s.data(), s.data() + s.size(), value);
    if (ec != errc{} || ptr != s.data() + s.size() || value < 0) {
        return nullopt;
    }
    return value;
}

string format_redirection(const Redirection& redir) {
    switch (redir.mode) {
        case RedirectMode::Read:
            return (redir.fd == STDIN_FILENO ? "" : to_string(redir.fd)) +
                   "< " + redir.target;
        case RedirectMode::WriteTruncate:
            return (redir.fd == STDOUT_FILENO ? "" : to_string(redir.fd)) +
                   "> " + redir.target;
        case RedirectMode::WriteAppend:
            return (redir.fd == STDOUT_FILENO ? "" : to_string(redir.fd)) +
                   ">> " + redir.target;
        case RedirectMode::DuplicateFd:
            return to_string(redir.fd) + ">&" + to_string(redir.dup_target_fd);
    }
    return "";
}

}  // namespace

string Command::to_string() const {
    ostringstream oss;
    bool first = true;
    for (const auto& arg : args) {
        if (!first) {
            oss << ' ';
        }
        first = false;
        oss << arg;
    }
    for (const auto& redir : redirections) {
        if (!first) {
            oss << ' ';
        }
        first = false;
        oss << format_redirection(redir);
    }
    return oss.str();
}

string Pipeline::display_string() const {
    ostringstream oss;
    for (size_t i = 0; i < commands.size(); ++i) {
        if (i > 0) {
            oss << " | ";
        }
        oss << commands[i].to_string();
    }
    if (background) {
        oss << " &";
    }
    return oss.str();
}

Parser::Parser(VarResolver resolver)
    : resolver_(resolver ? std::move(resolver) : VarResolver(default_env_resolver)) {}

optional<string> Parser::default_env_resolver(string_view name) {
    string key(name);
    if (const char* value = ::getenv(key.c_str()); value != nullptr) {
        return string(value);
    }
    return nullopt;
}

optional<string> Parser::expand_variable(string_view input, size_t& pos) const {
    // Expects input[pos] == '$'
    if (pos + 1 >= input.size()) {
        ++pos;
        return string("$");
    }

    char next = input[pos + 1];

    // Special variables: $? and $$
    if (next == '?' || next == '$') {
        pos += 2;
        return resolver_(input.substr(pos - 1, 1)).value_or("");
    }

    // Braced variable: ${VAR}
    if (next == '{') {
        size_t close_brace = input.find('}', pos + 2);
        if (close_brace == string_view::npos) {
            return nullopt;  // Unclosed ${
        }
        string_view var_name = input.substr(pos + 2, close_brace - (pos + 2));
        if (var_name.empty()) {
            return nullopt;
        }
        pos = close_brace + 1;
        return resolver_(var_name).value_or("");
    }

    // Standard identifier: $VAR
    if (is_var_start(next)) {
        size_t start = pos + 1;
        size_t end = start;
        while (end < input.size() && is_var_char(input[end])) {
            ++end;
        }
        pos = end;
        return resolver_(input.substr(start, end - start)).value_or("");
    }

    // Bare '$' followed by non-identifier character remains literal
    ++pos;
    return string("$");
}

Parser::TokenizeResult Parser::tokenize(string_view input) const {
    TokenizeResult result;
    size_t pos = 0;
    const size_t len = input.size();

    while (pos < len) {
        // Skip leading whitespace
        while (pos < len && isspace(static_cast<unsigned char>(input[pos])) != 0) {
            ++pos;
        }
        if (pos >= len) {
            break;
        }

        // Line comment at the start of an unquoted word
        if (input[pos] == '#') {
            break;
        }

        // Numeric fd prefix immediately followed by '<' or '>' (e.g., 2>, 2>>, 2>&1, 0<)
        if (isdigit(static_cast<unsigned char>(input[pos])) != 0) {
            size_t num_end = pos;
            while (num_end < len && isdigit(static_cast<unsigned char>(input[num_end])) != 0) {
                ++num_end;
            }
            if (num_end < len && (input[num_end] == '>' || input[num_end] == '<')) {
                auto fd_opt = parse_nonneg_int(input.substr(pos, num_end - pos));
                if (fd_opt.has_value()) {
                    int fd_num = *fd_opt;
                    pos = num_end;
                    if (input[pos] == '<') {
                        result.tokens.push_back({TokenType::RedirectIn, "<", false, fd_num});
                        ++pos;
                    } else if (pos + 1 < len && input[pos + 1] == '>') {
                        result.tokens.push_back({TokenType::RedirectAppend, ">>", false, fd_num});
                        pos += 2;
                    } else if (pos + 1 < len && input[pos + 1] == '&') {
                        result.tokens.push_back({TokenType::RedirectDup, ">&", false, fd_num});
                        pos += 2;
                    } else {
                        result.tokens.push_back({TokenType::RedirectOut, ">", false, fd_num});
                        ++pos;
                    }
                    continue;
                }
            }
        }

        // Operators: |, ||, &, &&, ;, <, >, >>, >&
        if (is_operator_char(input[pos])) {
            char ch = input[pos];
            if (ch == '|') {
                if (pos + 1 < len && input[pos + 1] == '|') {
                    result.tokens.push_back({TokenType::OrIf, "||"});
                    pos += 2;
                } else {
                    result.tokens.push_back({TokenType::Pipe, "|"});
                    ++pos;
                }
            } else if (ch == '&') {
                if (pos + 1 < len && input[pos + 1] == '&') {
                    result.tokens.push_back({TokenType::AndIf, "&&"});
                    pos += 2;
                } else {
                    result.tokens.push_back({TokenType::Background, "&"});
                    ++pos;
                }
            } else if (ch == ';') {
                result.tokens.push_back({TokenType::Semicolon, ";"});
                ++pos;
            } else if (ch == '<') {
                result.tokens.push_back({TokenType::RedirectIn, "<", false, STDIN_FILENO});
                ++pos;
            } else if (ch == '>') {
                if (pos + 1 < len && input[pos + 1] == '>') {
                    result.tokens.push_back({TokenType::RedirectAppend, ">>", false, STDOUT_FILENO});
                    pos += 2;
                } else if (pos + 1 < len && input[pos + 1] == '&') {
                    result.tokens.push_back({TokenType::RedirectDup, ">&", false, STDOUT_FILENO});
                    pos += 2;
                } else {
                    result.tokens.push_back({TokenType::RedirectOut, ">", false, STDOUT_FILENO});
                    ++pos;
                }
            }
            continue;
        }

        // Parse a word token (may concatenate unquoted, single-quoted, and
        // double-quoted segments).
        string word;
        bool starts_with_tilde = (input[pos] == '~');
        bool quoted_any = false;
        bool has_unquoted_glob = false;

        while (pos < len) {
            char ch = input[pos];
            if (isspace(static_cast<unsigned char>(ch)) != 0 ||
                is_operator_char(ch)) {
                break;
            }

            if (ch == '\'') {
                quoted_any = true;
                ++pos;
                size_t close_quote = input.find('\'', pos);
                if (close_quote == string_view::npos) {
                    result.error = "unterminated single quote";
                    return result;
                }
                word.append(input.substr(pos, close_quote - pos));
                pos = close_quote + 1;
            } else if (ch == '"') {
                quoted_any = true;
                ++pos;
                bool closed = false;
                while (pos < len) {
                    char qch = input[pos];
                    if (qch == '"') {
                        ++pos;
                        closed = true;
                        break;
                    }
                    if (qch == '\\') {
                        if (pos + 1 >= len) {
                            result.error = "unterminated escape in double quotes";
                            return result;
                        }
                        char esc = input[pos + 1];
                        if (esc == '"' || esc == '\\' || esc == '$' || esc == '`') {
                            word.push_back(esc);
                        } else if (esc == 'n') {
                            word.push_back('\n');
                        } else {
                            word.push_back('\\');
                            word.push_back(esc);
                        }
                        pos += 2;
                    } else if (qch == '$') {
                        auto expanded = expand_variable(input, pos);
                        if (!expanded.has_value()) {
                            result.error = "invalid variable expansion syntax";
                            return result;
                        }
                        word.append(*expanded);
                    } else {
                        word.push_back(qch);
                        ++pos;
                    }
                }
                if (!closed) {
                    result.error = "unterminated double quote";
                    return result;
                }
            } else if (ch == '\\') {
                quoted_any = true;
                if (pos + 1 >= len) {
                    result.error = "trailing backslash";
                    return result;
                }
                word.push_back(input[pos + 1]);
                pos += 2;
            } else if (ch == '$') {
                auto expanded = expand_variable(input, pos);
                if (!expanded.has_value()) {
                    result.error = "invalid variable expansion syntax";
                    return result;
                }
                word.append(*expanded);
            } else {
                if (ch == '*' || ch == '?' || ch == '[') {
                    has_unquoted_glob = true;
                }
                word.push_back(ch);
                ++pos;
            }
        }

        // Expand leading unquoted tilde (~ or ~/...)
        if (starts_with_tilde && !quoted_any && !word.empty() &&
            (word.size() == 1 || word[1] == '/')) {
            if (auto home = resolver_("HOME"); home.has_value()) {
                word.replace(0, 1, *home);
            }
        }

        result.tokens.push_back({TokenType::Word, std::move(word), has_unquoted_glob});
    }

    result.tokens.push_back({TokenType::EndOfInput, ""});
    return result;
}

ParseListResult Parser::parse_list(string_view input) const {
    ParseListResult result;
    TokenizeResult lex = tokenize(input);
    if (lex.error.has_value()) {
        result.error = std::move(lex.error);
        return result;
    }

    const auto& tokens = lex.tokens;
    if (tokens.size() == 1 && tokens[0].type == TokenType::EndOfInput) {
        result.list = CommandList{};
        return result;
    }

    CommandList list;
    Pipeline current_pipeline;
    Command current_cmd;
    size_t idx = 0;

    auto finalize_pipeline = [&]() -> optional<string> {
        if (!current_cmd.empty()) {
            if (current_cmd.args.empty()) {
                return "redirection specified without a command";
            }
            current_pipeline.commands.push_back(std::move(current_cmd));
            current_cmd = Command{};
        }
        return nullopt;
    };

    while (idx < tokens.size() && tokens[idx].type != TokenType::EndOfInput) {
        const Token& tok = tokens[idx];

        switch (tok.type) {
            case TokenType::Word:
                if (tok.allow_glob) {
                    glob_t glob_result{};
                    int grc = ::glob(tok.value.c_str(), 0, nullptr, &glob_result);
                    if (grc == 0 && glob_result.gl_pathc > 0) {
                        for (size_t gi = 0; gi < glob_result.gl_pathc; ++gi) {
                            current_cmd.args.emplace_back(glob_result.gl_pathv[gi]);
                        }
                    } else {
                        current_cmd.args.push_back(tok.value);
                    }
                    ::globfree(&glob_result);
                } else {
                    current_cmd.args.push_back(tok.value);
                }
                ++idx;
                break;

            case TokenType::RedirectIn:
            case TokenType::RedirectOut:
            case TokenType::RedirectAppend: {
                if (idx + 1 >= tokens.size() ||
                    tokens[idx + 1].type != TokenType::Word) {
                    result.error =
                        "expected file path after redirection operator '" +
                        tok.value + "'";
                    return result;
                }
                Redirection redir;
                if (tok.type == TokenType::RedirectIn) {
                    redir.mode = RedirectMode::Read;
                    redir.fd = (tok.fd >= 0) ? tok.fd : STDIN_FILENO;
                } else if (tok.type == TokenType::RedirectOut) {
                    redir.mode = RedirectMode::WriteTruncate;
                    redir.fd = (tok.fd >= 0) ? tok.fd : STDOUT_FILENO;
                } else {
                    redir.mode = RedirectMode::WriteAppend;
                    redir.fd = (tok.fd >= 0) ? tok.fd : STDOUT_FILENO;
                }
                redir.target = tokens[idx + 1].value;
                current_cmd.redirections.push_back(std::move(redir));
                idx += 2;
                break;
            }

            case TokenType::RedirectDup: {
                if (idx + 1 >= tokens.size() ||
                    tokens[idx + 1].type != TokenType::Word) {
                    result.error = "expected target file descriptor after '>&'";
                    return result;
                }
                auto target_fd = parse_nonneg_int(tokens[idx + 1].value);
                if (!target_fd.has_value()) {
                    result.error = "invalid file descriptor '" +
                                   tokens[idx + 1].value + "' after '>&'";
                    return result;
                }
                Redirection redir;
                redir.mode = RedirectMode::DuplicateFd;
                redir.fd = (tok.fd >= 0) ? tok.fd : STDOUT_FILENO;
                redir.dup_target_fd = *target_fd;
                current_cmd.redirections.push_back(std::move(redir));
                idx += 2;
                break;
            }

            case TokenType::Pipe:
                if (current_cmd.args.empty()) {
                    result.error = "unexpected '|' with empty command stage";
                    return result;
                }
                current_pipeline.commands.push_back(std::move(current_cmd));
                current_cmd = Command{};
                ++idx;
                if (idx >= tokens.size() ||
                    tokens[idx].type == TokenType::EndOfInput ||
                    tokens[idx].type == TokenType::Pipe ||
                    tokens[idx].type == TokenType::AndIf ||
                    tokens[idx].type == TokenType::OrIf ||
                    tokens[idx].type == TokenType::Semicolon ||
                    tokens[idx].type == TokenType::Background) {
                    result.error = "expected command after '|'";
                    return result;
                }
                break;

            case TokenType::AndIf:
            case TokenType::OrIf:
            case TokenType::Semicolon: {
                if (auto err = finalize_pipeline(); err.has_value()) {
                    result.error = std::move(err);
                    return result;
                }
                if (current_pipeline.empty()) {
                    if (tok.type == TokenType::Semicolon && !list.nodes.empty()) {
                        ++idx;
                        continue;
                    }
                    result.error = "unexpected '" + tok.value + "' without a command";
                    return result;
                }
                ListOperator op = ListOperator::Always;
                if (tok.type == TokenType::AndIf) {
                    op = ListOperator::And;
                } else if (tok.type == TokenType::OrIf) {
                    op = ListOperator::Or;
                }
                current_pipeline.raw_line = current_pipeline.display_string();
                list.nodes.push_back({std::move(current_pipeline), op});
                current_pipeline = Pipeline{};
                ++idx;

                if ((op == ListOperator::And || op == ListOperator::Or) &&
                    (idx >= tokens.size() ||
                     tokens[idx].type == TokenType::EndOfInput ||
                     tokens[idx].type == TokenType::AndIf ||
                     tokens[idx].type == TokenType::OrIf ||
                     tokens[idx].type == TokenType::Semicolon ||
                     tokens[idx].type == TokenType::Pipe ||
                     tokens[idx].type == TokenType::Background)) {
                    result.error = "expected command after '" + tok.value + "'";
                    return result;
                }
                break;
            }

            case TokenType::Background:
                if (current_cmd.args.empty() && current_pipeline.commands.empty()) {
                    result.error = "unexpected '&' without a command";
                    return result;
                }
                current_pipeline.background = true;
                ++idx;
                if (idx < tokens.size() &&
                    tokens[idx].type != TokenType::EndOfInput) {
                    result.error = "'&' must appear at the end of a command line";
                    return result;
                }
                break;

            case TokenType::EndOfInput:
                break;
        }
    }

    if (auto err = finalize_pipeline(); err.has_value()) {
        result.error = std::move(err);
        return result;
    }

    if (!current_pipeline.empty()) {
        current_pipeline.raw_line = current_pipeline.display_string();
        list.nodes.push_back({std::move(current_pipeline), ListOperator::None});
    }

    result.list = std::move(list);
    return result;
}

ParseResult Parser::parse(string_view input) const {
    ParseResult result;
    ParseListResult list_res = parse_list(input);
    if (!list_res.ok()) {
        result.error = std::move(list_res.error);
        return result;
    }
    if (list_res.list->empty()) {
        result.pipeline = Pipeline{};
        return result;
    }
    result.pipeline = std::move(list_res.list->nodes.front().pipeline);
    return result;
}

}  // namespace cppsh
