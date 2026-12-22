#include "cppsh/unique_fd.hpp"

#include <cerrno>
#include <fcntl.h>
#include <system_error>
#include <unistd.h>

using namespace std;

namespace cppsh {

UniqueFd::UniqueFd(int fd) noexcept : fd_(fd) {}

UniqueFd::~UniqueFd() noexcept {
    reset();
}

UniqueFd::UniqueFd(UniqueFd&& other) noexcept : fd_(other.release()) {}

UniqueFd& UniqueFd::operator=(UniqueFd&& other) noexcept {
    if (this != &other) {
        reset(other.release());
    }
    return *this;
}

int UniqueFd::release() noexcept {
    int released = fd_;
    fd_ = -1;
    return released;
}

void UniqueFd::reset(int new_fd) noexcept {
    if (fd_ >= 0) {
        // Per POSIX/Linux close(2), do not retry close() on EINTR because the
        // descriptor state is unspecified after interruption.
        ::close(fd_);
    }
    fd_ = new_fd;
}

void UniqueFd::swap(UniqueFd& other) noexcept {
    std::swap(fd_, other.fd_);
}

pair<UniqueFd, UniqueFd> UniqueFd::create_pipe() {
    int fds[2]{-1, -1};
    if (::pipe(fds) == -1) {
        throw system_error(errno, generic_category(), "pipe");
    }

    UniqueFd read_end(fds[0]);
    UniqueFd write_end(fds[1]);

    // Mark both ends close-on-exec so unused pipe descriptors never leak
    // across execvp() in child processes.
    for (int fd : {read_end.get(), write_end.get()}) {
        int flags = ::fcntl(fd, F_GETFD);
        if (flags == -1 || ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == -1) {
            throw system_error(errno, generic_category(), "fcntl(FD_CLOEXEC)");
        }
    }

    return {std::move(read_end), std::move(write_end)};
}

UniqueFd UniqueFd::open_file(
    const filesystem::path& path,
    int flags,
    mode_t mode) {
    int fd = -1;
    do {
        fd = ::open(path.c_str(), flags, mode);
    } while (fd == -1 && errno == EINTR);

    if (fd == -1) {
        throw system_error(
            errno,
            generic_category(),
            "open(" + path.string() + ")");
    }
    return UniqueFd(fd);
}

UniqueFd UniqueFd::duplicate_cloexec(int src_fd) {
    // Duplicate above stdio descriptors (fd >= 3) to avoid colliding with
    // stdin/stdout/stderr while saving them in the parent process.
    int dup_fd = -1;
    do {
        dup_fd = ::fcntl(src_fd, F_DUPFD_CLOEXEC, 3);
    } while (dup_fd == -1 && errno == EINTR);

    if (dup_fd == -1) {
        throw system_error(errno, generic_category(), "fcntl(F_DUPFD_CLOEXEC)");
    }
    return UniqueFd(dup_fd);
}

void UniqueFd::duplicate_to(int src_fd, int target_fd) {
    if (src_fd == target_fd) {
        return;
    }

    int rc = -1;
    do {
        rc = ::dup2(src_fd, target_fd);
    } while (rc == -1 && errno == EINTR);

    if (rc == -1) {
        throw system_error(errno, generic_category(), "dup2");
    }
}

}  // namespace cppsh
