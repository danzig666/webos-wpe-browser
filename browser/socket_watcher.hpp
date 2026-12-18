// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV: wakes the UI loop when the engine's socket needs attention.
//
// EngineClient::poll() runs once per UI loop iteration. With direct presentation the UI itself draws nothing while
// a page is used, so the kit's loop idles and only comes round every 100 ms (AppConfig::idle_probe_ms): a message
// from the engine (the toolbar's edge signal, a field's focus for the TV keyboard, a title) then waits up to
// 100 ms, and so does a queued packet when the socket becomes writable again.
//
// This is one thread blocked in poll(2): no timeout, no busy loop, nothing while the socket is quiet. When the
// socket turns readable (or writable, if asked) it calls `wake` once and then waits to be armed again, which
// EngineClient::poll() does after it has read everything. So one burst of engine messages costs one wake-up, and
// a main thread that is already busy is never flooded.
//
// The watcher never reads or writes the socket; it only looks. set_fd(-1) returns once the thread no longer
// watches the old descriptor, so the caller can close it.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

namespace browser {

class SocketWatcher {
 public:
    SocketWatcher() = default;
    ~SocketWatcher();
    SocketWatcher(const SocketWatcher &) = delete;
    SocketWatcher &operator=(const SocketWatcher &) = delete;

    // `wake` is called on the watcher's thread; it must only poke the main loop (e.g. post an empty task).
    void set_wake(std::function<void()> wake);
    // Watch this descriptor from now on (-1: none). Returns when the old one is no longer being watched.
    void set_fd(int fd);
    // The main thread has handled what was there: report the next readiness. `want_write`: also when the socket can
    // take data again (packets are waiting in the send queue).
    void arm(bool want_write);

    uint64_t wakes() const;

 private:
    void run();
    void interrupt();

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::function<void()> wake_;
    std::thread thread_;
    int pipe_[2] = {-1, -1};  // interrupts the thread's poll()
    int fd_ = -1;
    uint64_t generation_ = 0, seen_generation_ = 0;
    bool armed_ = false, want_write_ = false, quit_ = false;
    uint64_t wakes_ = 0;
};

}  // namespace browser
