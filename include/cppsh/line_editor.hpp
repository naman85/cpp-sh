#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace cppsh {

enum class ReadStatus {
    Ok,
    Interrupted,  // Ctrl+C pressed while editing
    Eof,          // Ctrl+D on empty line or stream closed
};

struct ReadLineResult {
    ReadStatus status{ReadStatus::Ok};
    std::string line;
};

/**
 * @brief Interactive raw-mode terminal line editor using POSIX termios.
 *
 * Supports:
 *  - Up/Down arrow history navigation (persisted to ~/.cppsh_history)
 *  - Left/Right cursor movement, Home/End, Ctrl+A/Ctrl+E
 *  - Backspace, Delete, Ctrl+U (kill to start), Ctrl+K (kill to end)
 *  - Ctrl+L (clear screen), Ctrl+C (cancel line), Ctrl+D (EOF on empty line)
 */
class LineEditor {
public:
    explicit LineEditor(std::size_t max_history = 500);

    /**
     * @brief Read a line interactively with raw-mode editing and history.
     *        Temporarily enables raw mode and restores original termios on exit.
     */
    [[nodiscard]] ReadLineResult read_line(std::string_view prompt);

    /**
     * @brief Append a command to in-memory history (ignoring empty lines and
     *        consecutive duplicates).
     */
    void add_history(std::string_view line);

    /**
     * @brief Load command history from a file if it exists.
     */
    void load_history(const std::filesystem::path& path);

    /**
     * @brief Persist command history to a file (best-effort).
     */
    void save_history(const std::filesystem::path& path) const;

    [[nodiscard]] static std::filesystem::path default_history_path();

private:
    static void refresh_line(
        std::string_view prompt,
        std::string_view buffer,
        std::size_t cursor);

    std::vector<std::string> history_;
    std::size_t max_history_;
};

}  // namespace cppsh
