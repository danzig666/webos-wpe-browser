// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV: the socket watcher wakes once per readiness, stays silent otherwise, and lets go of a descriptor.
#include "socket_watcher.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

#include <sys/socket.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;

void require(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error(why);
}

bool wait_for(const std::function<bool()> &cond, int ms = 2000) {
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    while (Clock::now() < end) {
        if (cond()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return cond();
}

void pause_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

void readable_wakes_once_until_armed_again() {
    int sv[2];
    require(::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) == 0, "socketpair");
    std::atomic<int> wakes{0};
    browser::SocketWatcher w;
    w.set_wake([&] { ++wakes; });
    w.set_fd(sv[0]);
    w.arm(false);
    pause_ms(150);
    require(wakes == 0, "a quiet socket wakes nobody");
    const auto t = Clock::now();
    require(::send(sv[1], "x", 1, 0) == 1, "send");
    require(wait_for([&] { return wakes == 1; }), "readable: one wake");
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count();
    require(took < 50, "the wake comes at once, not at the next 100 ms probe: " + std::to_string(took) + " ms");
    // Still unread and more arriving: no flood while the main thread has not armed again.
    ::send(sv[1], "y", 1, 0);
    pause_ms(100);
    require(wakes == 1, "no second wake before arm(): " + std::to_string(wakes));
    // Armed with data still waiting: reported again (the main thread missed something).
    w.arm(false);
    require(wait_for([&] { return wakes == 2; }), "armed with unread data: wake");
    char buf[8];
    while (::recv(sv[0], buf, sizeof(buf), MSG_DONTWAIT) > 0) {}
    w.arm(false);
    pause_ms(100);
    require(wakes == 2, "drained and armed: quiet again");
    require(w.wakes() == 2, "counter");
    ::close(sv[1]);  // the peer goes away
    require(wait_for([&] { return wakes == 3; }), "hang-up wakes");
    w.set_fd(-1);
    ::close(sv[0]);
}

void writable_when_asked() {
    int sv[2];
    require(::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) == 0, "socketpair");
    int small = 4096;
    ::setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &small, sizeof(small));
    char packet[512] = {};
    int sent = 0;
    while (::send(sv[0], packet, sizeof(packet), MSG_DONTWAIT) > 0) ++sent;  // fill it
    require(sent > 0, "filled");
    std::atomic<int> wakes{0};
    browser::SocketWatcher w;
    w.set_wake([&] { ++wakes; });
    w.set_fd(sv[0]);
    w.arm(true);
    pause_ms(150);
    require(wakes == 0, "a full socket is not writable: no wake, no spinning");
    for (int i = 0; i < sent; ++i) ::recv(sv[1], packet, sizeof(packet), MSG_DONTWAIT);  // the peer reads
    require(wait_for([&] { return wakes == 1; }), "writable again: wake");
    // Not asked for writability: a writable socket is the normal state and must not wake.
    w.arm(false);
    pause_ms(150);
    require(wakes == 1, "writable but not asked: quiet");
    w.set_fd(-1);
    ::close(sv[0]);
    ::close(sv[1]);
}

void descriptors_can_be_swapped_and_closed() {
    std::atomic<int> wakes{0};
    browser::SocketWatcher w;
    w.set_wake([&] { ++wakes; });
    w.set_fd(-1);  // nothing to watch yet: fine
    w.arm(false);
    for (int round = 0; round < 200; ++round) {
        int sv[2];
        require(::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) == 0, "socketpair");
        w.set_fd(sv[0]);
        w.arm(round % 2 == 0);
        if (round % 3 == 0) ::send(sv[1], "x", 1, 0);
        w.set_fd(-1);  // returns only when the thread no longer polls sv[0]
        ::close(sv[0]);
        ::close(sv[1]);
    }
    const int before = wakes;
    pause_ms(100);
    require(wakes == before, "nothing fires for closed descriptors");
}

}  // namespace

int main() {
    const std::pair<const char *, void (*)()> tests[] = {
        {"readable_wakes_once_until_armed_again", readable_wakes_once_until_armed_again},
        {"writable_when_asked", writable_when_asked},
        {"descriptors_can_be_swapped_and_closed", descriptors_can_be_swapped_and_closed},
    };
    int failed = 0;
    for (const auto &[name, fn] : tests) {
        try {
            fn();
            std::cout << "ok   " << name << '\n';
        } catch (const std::exception &e) {
            std::cout << "FAIL " << name << ": " << e.what() << '\n';
            ++failed;
        }
    }
    return failed == 0 ? 0 : 1;
}
