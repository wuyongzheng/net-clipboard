#pragma once
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unistd.h>

[[noreturn]] inline void io_error(const std::string& action) {
    throw std::runtime_error(action + ": " + std::strerror(errno));
}

class Fd {
    int fd_;
public:
    explicit Fd(int fd) : fd_(fd) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { if (fd_ >= 0) close(fd_); }
    int get() const { return fd_; }
    int release() { int fd = fd_; fd_ = -1; return fd; }
    void reset(int fd) { if (fd_ >= 0) close(fd_); fd_ = fd; }

    void write_all(const void* data, size_t size) {
        auto p = static_cast<const char*>(data);
        while (size) {
            ssize_t n = write(fd_, p, size);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) io_error("write");
            p += n;
            size -= n;
        }
    }
};
