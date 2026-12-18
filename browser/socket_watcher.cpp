// SPDX-License-Identifier: GPL-3.0-or-later
#include "socket_watcher.hpp"

#include <cerrno>
#include <utility>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace browser {

SocketWatcher::~SocketWatcher() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        quit_ = true;
    }
    interrupt();
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    for (int &p : pipe_) {
        if (p >= 0) ::close(p);
        p = -1;
    }
}

void SocketWatcher::set_wake(std::function<void()> wake) {
    std::lock_guard<std::mutex> lock(mu_);
    wake_ = std::move(wake);
}

void SocketWatcher::interrupt() {
    if (pipe_[1] >= 0) {
        const char c = 1;
        (void)!::write(pipe_[1], &c, 1);  // non-blocking; a full pipe already interrupts
    }
}

void SocketWatcher::set_fd(int fd) {
    std::unique_lock<std::mutex> lock(mu_);
    if (!thread_.joinable()) {
        if (fd < 0) return;
        if (::pipe2(pipe_, O_CLOEXEC | O_NONBLOCK) != 0) return;  // no watcher: the loop's own 100 ms probe remains
        thread_ = std::thread([this] { run(); });
    }
    fd_ = fd;
    armed_ = false;
    const uint64_t mine = ++generation_;
    interrupt();
    cv_.notify_all();
    // Until the thread has let go of the previous descriptor.
    cv_.wait(lock, [&] { return seen_generation_ >= mine || quit_; });
}

void SocketWatcher::arm(bool want_write) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (fd_ < 0 || (armed_ && want_write_ == want_write)) return;
        armed_ = true;
        want_write_ = want_write;
    }
    interrupt();
    cv_.notify_all();
}

uint64_t SocketWatcher::wakes() const {
    std::lock_guard<std::mutex> lock(mu_);
    return wakes_;
}

void SocketWatcher::run() {
    std::unique_lock<std::mutex> lock(mu_);
    for (;;) {
        seen_generation_ = generation_;
        cv_.notify_all();
        cv_.wait(lock, [&] { return quit_ || (armed_ && fd_ >= 0) || seen_generation_ != generation_; });
        if (quit_) return;
        if (seen_generation_ != generation_ || !armed_ || fd_ < 0) continue;
        const int fd = fd_;
        const bool want_write = want_write_;
        const uint64_t generation = generation_;
        lock.unlock();
        pollfd fds[2] = {{fd, static_cast<short>(POLLIN | (want_write ? POLLOUT : 0)), 0}, {pipe_[0], POLLIN, 0}};
        int n;
        do {
            n = ::poll(fds, 2, -1);
        } while (n < 0 && errno == EINTR);
        if (fds[1].revents != 0) {
            char buf[64];
            while (::read(pipe_[0], buf, sizeof(buf)) > 0) {}
        }
        lock.lock();
        if (quit_) return;
        // Re-armed with other wishes or given another descriptor meanwhile: look again with the new state.
        if (generation != generation_ || !armed_ || want_write != want_write_) continue;
        if (n > 0 && fds[0].revents != 0) {
            armed_ = false;  // one wake; the main thread arms again when it has dealt with it
            ++wakes_;
            const auto wake = wake_;
            lock.unlock();
            if (wake) wake();
            lock.lock();
        }
    }
}

}  // namespace browser
