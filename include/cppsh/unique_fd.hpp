#pragma once

#include <filesystem>
#include <sys/types.h>
#include <utility>

namespace cppsh {

/**
 * @brief RAII wrapper for a POSIX file descriptor.
 *
 * Guarantees automatic closure on scope exit, preventing descriptor leaks
 * across pipe(), open(), dup2(), and error paths. Non-copyable, movable.
 */
class UniqueFd {
public:
    UniqueFd() noexcept = default;
    explicit UniqueFd(int fd) noexcept;
    ~UniqueFd() noexcept;

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept;
    UniqueFd& operator=(UniqueFd&& other) noexcept;

    [[nodiscard]] int get() const noexcept { return fd_; }
    [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }
    [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

    int release() noexcept;
    void reset(int new_fd = -1) noexcept;
    void swap(UniqueFd& other) noexcept;

    /**
     * @brief Create a POSIX pipe with O_CLOEXEC set on both ends.
     * @return Pair of {read_end, write_end}.
     * @throws std::system_error on failure.
     */
    [[nodiscard]] static std::pair<UniqueFd, UniqueFd> create_pipe();

    /**
     * @brief Open a file and wrap the resulting descriptor in a UniqueFd.
     * @throws std::system_error on failure.
     */
    [[nodiscard]] static UniqueFd open_file(
        const std::filesystem::path& path,
        int flags,
        mode_t mode = 0644);

    /**
     * @brief Duplicate an existing file descriptor with F_DUPFD_CLOEXEC.
     * @throws std::system_error on failure.
     */
    [[nodiscard]] static UniqueFd duplicate_cloexec(int src_fd);

    /**
     * @brief Redirect target_fd to refer to src_fd via dup2(), retrying on EINTR.
     * @throws std::system_error on failure.
     */
    static void duplicate_to(int src_fd, int target_fd);

private:
    int fd_{-1};
};

}  // namespace cppsh
