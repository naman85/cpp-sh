#include "cppsh/line_editor.hpp"

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <termios.h>
#include <unistd.h>

using namespace std;

namespace cppsh {

namespace {

class RawModeGuard {
public:
    explicit RawModeGuard(int fd) noexcept : fd_(fd) {
        if (::tcgetattr(fd_, &orig_) != 0) {
            return;
        }
        struct termios raw = orig_;
        raw.c_lflag &= static_cast<tcflag_t>(~(ECHO | ICANON | IEXTEN | ISIG));
        raw.c_iflag &= static_cast<tcflag_t>(~(IXON | ICRNL | BRKINT | INPCK | ISTRIP));
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;

        if (::tcsetattr(fd_, TCSADRAIN, &raw) == 0) {
            active_ = true;
        }
    }

    ~RawModeGuard() noexcept {
        if (active_) {
            ::tcsetattr(fd_, TCSADRAIN, &orig_);
        }
    }

    RawModeGuard(const RawModeGuard&) = delete;
    RawModeGuard& operator=(const RawModeGuard&) = delete;

    [[nodiscard]] bool active() const noexcept { return active_; }

private:
    int fd_{-1};
    struct termios orig_{};
    bool active_{false};
};

bool write_all(int fd, string_view data) noexcept {
    size_t written = 0;
    while (written < data.size()) {
        ssize_t n = ::write(fd, data.data() + written, data.size() - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        written += static_cast<size_t>(n);
    }
    return true;
}

ssize_t read_byte(int fd, char& out) noexcept {
    while (true) {
        ssize_t n = ::read(fd, &out, 1);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return n;
    }
}

}  // namespace

LineEditor::LineEditor(size_t max_history) : max_history_(max_history) {}

filesystem::path LineEditor::default_history_path() {
    if (const char* home = ::getenv("HOME"); home != nullptr && home[0] != '\0') {
        return filesystem::path(home) / ".cppsh_history";
    }
    return {};
}

void LineEditor::add_history(string_view line) {
    if (line.empty()) {
        return;
    }
    if (!history_.empty() && history_.back() == line) {
        return;
    }
    if (max_history_ > 0 && history_.size() >= max_history_) {
        history_.erase(history_.begin());
    }
    history_.emplace_back(line);
}

void LineEditor::load_history(const filesystem::path& path) {
    if (path.empty()) {
        return;
    }
    ifstream in(path);
    if (!in.is_open()) {
        return;
    }
    string line;
    while (getline(in, line)) {
        add_history(line);
    }
}

void LineEditor::save_history(const filesystem::path& path) const {
    if (path.empty()) {
        return;
    }
    ofstream out(path, ios::trunc);
    if (!out.is_open()) {
        return;
    }
    for (const auto& entry : history_) {
        out << entry << '\n';
    }
}

void LineEditor::refresh_line(
    string_view prompt,
    string_view buffer,
    size_t cursor) {
    string frame;
    frame.reserve(prompt.size() + buffer.size() + 32);
    frame.push_back('\r');
    frame.append(prompt);
    frame.append(buffer);
    frame.append("\x1b[K");  // Clear to end of line

    if (cursor < buffer.size()) {
        size_t move_left = buffer.size() - cursor;
        frame.append("\x1b[");
        frame.append(to_string(move_left));
        frame.push_back('D');
    }

    write_all(STDOUT_FILENO, frame);
}

ReadLineResult LineEditor::read_line(string_view prompt) {
    RawModeGuard raw(STDIN_FILENO);
    if (!raw.active()) {
        // Fallback when terminal attributes cannot be changed.
        cout << prompt << flush;
        string line;
        if (!getline(cin, line)) {
            return {ReadStatus::Eof, ""};
        }
        return {ReadStatus::Ok, std::move(line)};
    }

    string buffer;
    string draft;
    size_t cursor = 0;
    size_t history_index = history_.size();

    write_all(STDOUT_FILENO, prompt);

    while (true) {
        char ch = 0;
        ssize_t n = read_byte(STDIN_FILENO, ch);
        if (n <= 0) {
            return {ReadStatus::Eof, ""};
        }

        // Enter (CR or LF)
        if (ch == '\r' || ch == '\n') {
            write_all(STDOUT_FILENO, "\n");
            return {ReadStatus::Ok, std::move(buffer)};
        }

        // Ctrl+C: cancel current line
        if (ch == 0x03) {
            write_all(STDOUT_FILENO, "^C\n");
            return {ReadStatus::Interrupted, ""};
        }

        // Ctrl+D: EOF if buffer empty, otherwise delete char under cursor
        if (ch == 0x04) {
            if (buffer.empty()) {
                write_all(STDOUT_FILENO, "\n");
                return {ReadStatus::Eof, ""};
            }
            if (cursor < buffer.size()) {
                buffer.erase(cursor, 1);
                refresh_line(prompt, buffer, cursor);
            }
            continue;
        }

        // Ctrl+A: move cursor to start
        if (ch == 0x01) {
            cursor = 0;
            refresh_line(prompt, buffer, cursor);
            continue;
        }

        // Ctrl+E: move cursor to end
        if (ch == 0x05) {
            cursor = buffer.size();
            refresh_line(prompt, buffer, cursor);
            continue;
        }

        // Ctrl+U: kill from start to cursor
        if (ch == 0x15) {
            if (cursor > 0) {
                buffer.erase(0, cursor);
                cursor = 0;
                refresh_line(prompt, buffer, cursor);
            }
            continue;
        }

        // Ctrl+K: kill from cursor to end
        if (ch == 0x0B) {
            if (cursor < buffer.size()) {
                buffer.erase(cursor);
                refresh_line(prompt, buffer, cursor);
            }
            continue;
        }

        // Ctrl+L: clear screen
        if (ch == 0x0C) {
            write_all(STDOUT_FILENO, "\x1b[2J\x1b[H");
            refresh_line(prompt, buffer, cursor);
            continue;
        }

        // Backspace (DEL or BS)
        if (ch == 0x7F || ch == 0x08) {
            if (cursor > 0) {
                buffer.erase(cursor - 1, 1);
                --cursor;
                refresh_line(prompt, buffer, cursor);
            }
            continue;
        }

        // ANSI escape sequences (arrows, Home, End, Delete)
        if (ch == 0x1B) {
            char seq[3]{};
            if (read_byte(STDIN_FILENO, seq[0]) <= 0) {
                continue;
            }
            if (seq[0] == '[') {
                if (read_byte(STDIN_FILENO, seq[1]) <= 0) {
                    continue;
                }
                if (seq[1] >= '0' && seq[1] <= '9') {
                    if (read_byte(STDIN_FILENO, seq[2]) <= 0) {
                        continue;
                    }
                    if (seq[2] == '~') {
                        if (seq[1] == '3' && cursor < buffer.size()) {
                            // Delete key
                            buffer.erase(cursor, 1);
                            refresh_line(prompt, buffer, cursor);
                        } else if (seq[1] == '1' || seq[1] == '7') {
                            // Home
                            cursor = 0;
                            refresh_line(prompt, buffer, cursor);
                        } else if (seq[1] == '4' || seq[1] == '8') {
                            // End
                            cursor = buffer.size();
                            refresh_line(prompt, buffer, cursor);
                        }
                    }
                } else {
                    switch (seq[1]) {
                        case 'A':  // Up arrow
                            if (!history_.empty() && history_index > 0) {
                                if (history_index == history_.size()) {
                                    draft = buffer;
                                }
                                --history_index;
                                buffer = history_[history_index];
                                cursor = buffer.size();
                                refresh_line(prompt, buffer, cursor);
                            }
                            break;
                        case 'B':  // Down arrow
                            if (history_index < history_.size()) {
                                ++history_index;
                                buffer = (history_index == history_.size())
                                             ? draft
                                             : history_[history_index];
                                cursor = buffer.size();
                                refresh_line(prompt, buffer, cursor);
                            }
                            break;
                        case 'C':  // Right arrow
                            if (cursor < buffer.size()) {
                                ++cursor;
                                refresh_line(prompt, buffer, cursor);
                            }
                            break;
                        case 'D':  // Left arrow
                            if (cursor > 0) {
                                --cursor;
                                refresh_line(prompt, buffer, cursor);
                            }
                            break;
                        case 'H':  // Home
                            cursor = 0;
                            refresh_line(prompt, buffer, cursor);
                            break;
                        case 'F':  // End
                            cursor = buffer.size();
                            refresh_line(prompt, buffer, cursor);
                            break;
                        default:
                            break;
                    }
                }
            } else if (seq[0] == 'O') {
                if (read_byte(STDIN_FILENO, seq[1]) <= 0) {
                    continue;
                }
                if (seq[1] == 'H') {
                    cursor = 0;
                    refresh_line(prompt, buffer, cursor);
                } else if (seq[1] == 'F') {
                    cursor = buffer.size();
                    refresh_line(prompt, buffer, cursor);
                }
            }
            continue;
        }

        // Ignore other control characters
        auto uch = static_cast<unsigned char>(ch);
        if (uch < 0x20 || uch == 0x7F) {
            continue;
        }

        // Insert printable character at cursor position
        buffer.insert(cursor, 1, ch);
        ++cursor;
        refresh_line(prompt, buffer, cursor);
    }
}

}  // namespace cppsh
