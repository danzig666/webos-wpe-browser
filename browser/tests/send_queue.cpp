// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV: the UI's send queue (send_queue.hpp) against a scripted socket and against a real stalled
// SOCK_SEQPACKET pair. Order, bounds, coalescing rules, and no sleeping on the caller's thread.
#include "flags.hpp"
#include "send_queue.hpp"

#include <chrono>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include <cerrno>
#include <sys/socket.h>
#include <unistd.h>

using browser::SendQueue;
using Push = SendQueue::Push;
using Io = SendQueue::Io;

namespace {

void require(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error(why);
}

struct Seen {
    uint32_t type, tab;
    std::vector<uint8_t> payload;
    template <typename T> T as() const {
        T v{};
        require(payload.size() == sizeof(T), "payload size");
        std::memcpy(&v, payload.data(), sizeof(T));
        return v;
    }
};

Seen parse(const uint8_t *p, size_t n) {
    require(n >= sizeof(WpeMsgHeader), "short packet");
    WpeMsgHeader h;
    std::memcpy(&h, p, sizeof(h));
    require(n == sizeof(h) + h.size, "packet size does not match its header");
    return {h.type, h.tab, std::vector<uint8_t>(p + sizeof(h), p + n)};
}

// A socket that takes packets only while `open`.
struct FakeSocket {
    bool open = true, fail = false;
    std::vector<Seen> got;
    SendQueue::SendFn fn() {
        return [this](const uint8_t *p, size_t n) {
            if (fail) return Io::Error;
            if (!open) return Io::WouldBlock;
            got.push_back(parse(p, n));
            return Io::Sent;
        };
    }
};

Push move(SendQueue &q, int x, int y, uint32_t t, uint32_t tab = 0) {
    const WpePointer p{WPE_POINTER_MOVE, 0, x, y, t};
    return q.push(WPE_APP_POINTER, tab, &p, sizeof(p), t);
}
Push button(SendQueue &q, bool down, int x, int y, uint32_t t) {
    const WpePointer p{down ? WPE_POINTER_DOWN : WPE_POINTER_UP, 1, x, y, t};
    return q.push(WPE_APP_POINTER, 0, &p, sizeof(p), t);
}
Push key(SendQueue &q, bool down, uint32_t keyval, uint64_t t) {
    const WpeKey k{down ? 1u : 0u, keyval, 0, 0};
    return q.push(WPE_APP_KEY, 0, &k, sizeof(k), t);
}
Push wheel(SendQueue &q, int x, int y, int dy, uint64_t t, int dx = 0) {
    const WpeScroll s{x, y, dx, dy};
    return q.push(WPE_APP_SCROLL, 0, &s, sizeof(s), t);
}
Push plain(SendQueue &q, uint32_t type, uint32_t tab, uint64_t t) { return q.push(type, tab, nullptr, 0, t); }

void uncongested_is_immediate() {
    FakeSocket s;
    SendQueue q(s.fn());
    require(move(q, 1, 2, 10) == Push::Sent, "a move goes straight out");
    require(button(q, true, 1, 2, 11) == Push::Sent && button(q, false, 1, 2, 12) == Push::Sent, "a click goes straight out");
    require(q.empty() && s.got.size() == 3, "nothing waits");
    require(q.stats().queued == 0 && q.stats().would_block == 0 && q.stats().sent == 3, "stats");
}

void thousands_of_moves_then_a_click() {
    FakeSocket s;
    SendQueue q(s.fn());
    s.open = false;
    for (int i = 0; i < 5000; ++i) move(q, i, i * 2, static_cast<uint32_t>(i));
    require(q.depth() == 1, "moves collapse to the newest: depth " + std::to_string(q.depth()));
    require(q.stats().merged_moves == 4999, "4999 merged");
    require(button(q, true, 4999, 9998, 5000) == Push::Queued, "press kept");
    require(button(q, false, 4999, 9998, 5001) == Push::Queued, "release kept");
    require(move(q, 7, 7, 5002) == Push::Queued, "a move after the release is a new packet");
    require(move(q, 8, 8, 5003) == Push::Merged, "and merges again");
    require(q.depth() == 4 && !q.stuck(5003), "bounded and not stuck");
    s.open = true;
    require(q.drain(5010) && q.empty(), "drains");
    require(s.got.size() == 4, "four packets arrive");
    const auto m = s.got[0].as<WpePointer>();
    require(m.kind == WPE_POINTER_MOVE && m.x == 4999 && m.y == 9998 && m.time_ms == 4999, "newest position and time");
    require(s.got[1].as<WpePointer>().kind == WPE_POINTER_DOWN && s.got[2].as<WpePointer>().kind == WPE_POINTER_UP, "press, release in order");
    require(s.got[3].as<WpePointer>().x == 8, "last move");
    require(q.stats().max_wait_ms >= 5010, "wait measured");
}

void nothing_merges_across_a_barrier() {
    // Every other packet type between two moves keeps them apart, and keeps its own place.
    const uint32_t barriers[] = {WPE_APP_FOCUS, WPE_APP_TAB_ACTIVATE, WPE_APP_LOAD_URI, WPE_APP_TEXT_COMMIT, WPE_APP_RESIZE,
                                 WPE_APP_VISIBLE, WPE_APP_FRAME_DONE, WPE_APP_GO_BACK, WPE_APP_TAB_CLOSE, WPE_APP_KEY};
    for (uint32_t b : barriers) {
        FakeSocket s;
        SendQueue q(s.fn());
        s.open = false;
        move(q, 1, 1, 1);
        plain(q, b, 3, 2);
        move(q, 2, 2, 3);
        require(q.depth() == 3, "barrier type " + std::to_string(b));
        s.open = true;
        q.drain(4);
        require(s.got.size() == 3 && s.got[0].type == WPE_APP_POINTER && s.got[1].type == b && s.got[1].tab == 3 &&
                    s.got[2].type == WPE_APP_POINTER && s.got[2].as<WpePointer>().x == 2,
                "order around barrier " + std::to_string(b));
    }
    // Moves for different tabs do not merge either.
    FakeSocket s;
    SendQueue q(s.fn());
    s.open = false;
    move(q, 1, 1, 1, 5);
    move(q, 2, 2, 2, 6);
    require(q.depth() == 2, "per tab");
}

void a_drag_keeps_every_point() {
    FakeSocket s;
    SendQueue q(s.fn());
    s.open = false;
    button(q, true, 0, 0, 1);
    for (int i = 1; i <= 50; ++i) require(move(q, i, i, static_cast<uint32_t>(i + 1)) == Push::Queued, "drag point kept");
    button(q, false, 50, 50, 60);
    move(q, 60, 60, 61);
    require(move(q, 61, 61, 62) == Push::Merged, "after the release moves merge again");
    require(q.depth() == 53, "press + 50 points + release + one move");
    s.open = true;
    q.drain(70);
    for (int i = 1; i <= 50; ++i) require(s.got[static_cast<size_t>(i)].as<WpePointer>().x == i, "drag order");
}

// A long drag while the engine stalls briefly: points are kept up to the soft limit, then merge, and the release
// and what follows still fit. When the engine reads again nothing is refused and nothing is "stuck".
void a_long_drag_cannot_crowd_out_the_release() {
    FakeSocket s;
    SendQueue q(s.fn());
    s.open = false;
    button(q, true, 0, 0, 1);
    for (int i = 1; i <= 5000; ++i) {
        const Push r = move(q, i, i, static_cast<uint32_t>(i + 1));
        require(r == Push::Queued || r == Push::Merged, "a drag point is kept or merged, never refused");
    }
    require(q.depth() <= 193, "drag points stop growing the queue at the soft limit: " + std::to_string(q.depth()));
    require(button(q, false, 5000, 5000, 6000) == Push::Queued, "the release fits");
    require(key(q, true, 0xff1b, 6001) == Push::Queued && plain(q, WPE_APP_TAB_ACTIVATE, 3, 6002) == Push::Queued, "and so does what follows");
    require(q.stats().overflows == 0 && !q.stuck(6002), "no overflow, not stuck");
    s.open = true;
    require(q.drain(6003) && q.empty(), "drains");
    require(s.got.front().as<WpePointer>().kind == WPE_POINTER_DOWN, "press first");
    const auto last_move = s.got[s.got.size() - 4].as<WpePointer>();
    require(last_move.kind == WPE_POINTER_MOVE && last_move.x == 5000, "the drag ends where the pointer was");
    require(s.got[s.got.size() - 3].as<WpePointer>().kind == WPE_POINTER_UP, "then the release");
}

void a_drag_begun_before_the_stall_is_known() {
    // The press went straight out; the queue must still know a button is held.
    FakeSocket s;
    SendQueue q(s.fn());
    require(button(q, true, 0, 0, 1) == Push::Sent, "press sent");
    s.open = false;
    move(q, 1, 1, 2);
    require(move(q, 2, 2, 3) == Push::Queued && q.depth() == 2, "no merge while the button is down");
}

void wheel_steps_add_up_carefully() {
    FakeSocket s;
    SendQueue q(s.fn());
    s.open = false;
    wheel(q, 10, 20, 120, 1);
    require(wheel(q, 10, 20, 120, 2) == Push::Merged && wheel(q, 10, 20, 60, 3) == Push::Merged, "same direction adds");
    require(wheel(q, 10, 20, -120, 4) == Push::Queued, "a reversal is its own step");
    require(wheel(q, 10, 20, -120, 5) == Push::Merged, "and then adds");
    require(wheel(q, 11, 20, -120, 6) == Push::Queued, "another position does not merge");
    require(wheel(q, 11, 20, -120, 7, 40) == Push::Merged, "a new axis joins");
    require(wheel(q, 11, 20, -120, 8, -40) == Push::Queued, "an axis reversing does not");
    wheel(q, 0, 0, 2147483000, 9);
    require(wheel(q, 0, 0, 2147483000, 10) == Push::Queued, "no integer overflow");
    s.open = true;
    q.drain(11);
    require(s.got.size() == 6, "six steps: " + std::to_string(s.got.size()));
    require(s.got[0].as<WpeScroll>().delta_y == 300 && s.got[1].as<WpeScroll>().delta_y == -240, "sums");
    const auto third = s.got[2].as<WpeScroll>();
    require(third.x == 11 && third.delta_y == -240 && third.delta_x == 40, "position and both axes");
    int64_t total = 0;
    for (const auto &g : s.got) total += g.as<WpeScroll>().delta_y;
    require(total == 300 - 240 - 240 - 120 + 2147483000LL * 2, "no wheel distance lost");
}

void held_key_and_overflow() {
    FakeSocket s;
    SendQueue::Limits lim;
    lim.soft_packets = 8;
    lim.hard_packets = 12;
    SendQueue q(s.fn(), lim);
    s.open = false;
    // Below the soft limit every repeat is kept (each one is a scroll step the user asked for).
    for (int i = 0; i < 8; ++i) require(key(q, true, 0xff54, static_cast<uint64_t>(i)) == Push::Queued, "repeat kept");
    require(key(q, true, 0xff54, 9) == Push::Dropped, "above the soft limit an identical repeat is dropped");
    require(move(q, 1, 1, 10) == Push::Dropped && wheel(q, 1, 1, 120, 11) == Push::Dropped, "droppable input is dropped");
    require(key(q, false, 0xff54, 12) == Push::Queued, "the release is never dropped");
    require(key(q, true, 0xff0d, 13) == Push::Queued && key(q, false, 0xff0d, 14) == Push::Queued, "another key is kept");
    require(plain(q, WPE_APP_TAB_ACTIVATE, 2, 15) == Push::Queued, "control fits in the reserve");
    require(q.depth() == 12 && !q.stuck(15), "at the hard limit, not over");
    require(plain(q, WPE_APP_GO_BACK, 2, 16) == Push::Overflow, "over the hard limit");
    require(!q.stuck(16) && q.stats().overflows == 1, "a full queue is not yet a hung engine (a short stall can fill it)");
    require(q.stuck(2000), "it is once the head has also waited the grace time");
    require(q.depth() == 12, "bounded");
    const auto &st = q.stats();
    require(st.dropped_repeats == 1 && st.dropped_moves == 1 && st.dropped_scrolls == 1, "drops are counted");
    q.clear();
    require(q.empty() && q.bytes() == 0 && !q.stuck(17), "clear resets");
    s.open = true;
    require(key(q, true, 0xff54, 18) == Push::Sent, "usable again");
    require(s.got.size() == 1, "nothing stale was delivered after clear");
}

void bytes_are_bounded() {
    FakeSocket s;
    SendQueue::Limits lim;
    lim.hard_bytes = 16 * 1024;
    SendQueue q(s.fn(), lim);
    s.open = false;
    WpeText t{};
    t.length = WPE_IPC_MAX_TEXT - 1;
    int kept = 0;
    for (int i = 0; i < 100; ++i)
        if (q.push(WPE_APP_LOAD_URI, 1, &t, sizeof(t), 1) == Push::Queued) ++kept;
    require(kept > 0 && kept < 100 && q.bytes() <= lim.hard_bytes, "byte bound holds: " + std::to_string(q.bytes()));
    require(!q.stuck(1) && q.stuck(1 + lim.overflow_grace_ms), "and reports stuck after the grace time");
    uint8_t big[WPE_IPC_MAX_PACKET] = {};
    require(q.push(WPE_APP_RUN_JS, 1, big, sizeof(big), 1) == Push::Error, "an oversized packet is refused");
}

void a_stall_times_out() {
    FakeSocket s;
    SendQueue::Limits lim;
    lim.stall_ms = 1000;
    SendQueue q(s.fn(), lim);
    s.open = false;
    key(q, true, 1, 100);
    require(!q.stuck(1099) && q.stuck(1100), "stuck once the head has waited stall_ms");
    s.open = true;
    q.drain(1100);
    require(!q.stuck(5000), "not once it drained");
}

void a_dead_peer_is_an_error() {
    FakeSocket s;
    SendQueue q(s.fn());
    s.open = false;
    key(q, true, 1, 1);
    s.fail = true;
    require(!q.drain(2), "drain reports the failure");
    require(key(q, false, 1, 3) == Push::Error, "push reports the failure");
    q.clear();
    require(key(q, false, 1, 4) == Push::Error && q.empty(), "direct send failure, nothing queued");
}

// The real thing: a SOCK_SEQPACKET pair whose reader sleeps. Thousands of events must not block the sender, the
// queue must stay bounded, and when the reader wakes it must see every critical event in order.
void real_stalled_socket() {
    int sv[2];
    require(::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) == 0, "socketpair");
    int small = 4096;
    ::setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &small, sizeof(small));
    uint64_t would_block = 0;
    SendQueue q([&](const uint8_t *p, size_t n) {
        for (;;) {
            if (::send(sv[0], p, n, MSG_NOSIGNAL | MSG_DONTWAIT) >= 0) return Io::Sent;
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                ++would_block;
                return Io::WouldBlock;
            }
            return Io::Error;
        }
    });
    const auto start = std::chrono::steady_clock::now();
    uint32_t t = 0;
    std::vector<uint32_t> critical;  // the order critical packets were pushed in: type, or 1000+kind for buttons
    auto crit = [&](Push r, uint32_t tag) {
        require(r == Push::Sent || r == Push::Queued, "a critical event was not accepted");
        critical.push_back(tag);
    };
    for (int round = 0; round < 25; ++round) {
        for (int i = 0; i < 250; ++i) move(q, i, round, ++t);            // pointer wandering during a page load
        crit(button(q, true, 249, round, ++t), 1000 + WPE_POINTER_DOWN);  // click
        crit(button(q, false, 249, round, ++t), 1000 + WPE_POINTER_UP);
        for (int i = 0; i < 20; ++i) wheel(q, 249, round, 120, ++t);
        crit(key(q, true, 0xff54, ++t), WPE_APP_KEY);                     // Down, held briefly
        crit(key(q, false, 0xff54, ++t), WPE_APP_KEY);
        if (round % 10 == 9) crit(plain(q, WPE_APP_TAB_ACTIVATE, static_cast<uint32_t>(round), ++t), WPE_APP_TAB_ACTIVATE);
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    require(would_block > 0, "the socket filled up (the test would prove nothing otherwise)");
    require(ms < 1000, "6 900 events took " + std::to_string(ms) + " ms: the sender blocked");
    require(q.depth() <= 256 && q.bytes() <= 256 * 1024 && !q.stuck(t), "bounded: depth " + std::to_string(q.depth()));

    // The reader wakes up: read and drain in turns until everything has arrived.
    std::vector<uint32_t> seen;
    uint64_t moves = 0;
    int64_t wheel_total = 0;
    for (int spins = 0; spins < 100000; ++spins) {
        uint8_t buf[WPE_IPC_MAX_PACKET];
        const ssize_t n = ::recv(sv[1], buf, sizeof(buf), MSG_DONTWAIT);
        if (n > 0) {
            const Seen m = parse(buf, static_cast<size_t>(n));
            if (m.type == WPE_APP_POINTER) {
                const auto p = m.as<WpePointer>();
                if (p.kind == WPE_POINTER_MOVE) ++moves;
                else seen.push_back(1000 + p.kind);
            } else if (m.type == WPE_APP_SCROLL) {
                wheel_total += m.as<WpeScroll>().delta_y;
            } else {
                seen.push_back(m.type);
            }
            continue;
        }
        require(q.drain(t), "drain");
        if (q.empty()) {
            uint8_t probe;
            if (::recv(sv[1], &probe, 1, MSG_DONTWAIT | MSG_PEEK) < 0) break;
        }
    }
    require(seen == critical, "critical events arrived complete and in order (" + std::to_string(seen.size()) + " of " +
                                  std::to_string(critical.size()) + ")");
    require(moves < 6000, "moves were coalesced: " + std::to_string(moves));
    require(wheel_total == 25 * 20 * 120, "no wheel distance lost: " + std::to_string(wheel_total));
    ::close(sv[0]);
    ::close(sv[1]);
    std::cout << "stalled socket: 6900 events in " << ms << " ms, " << moves << " moves delivered, max depth "
              << q.stats().max_depth << ", " << q.stats().merged_moves << " merged\n";
}

void flags() {
    browser::Flags f;
    require(f.send_queue && f.scroll_cache && f.adaptive_tabs && f.dirty_chrome && !f.overlay && !f.eme && f.render == "quality", "defaults");
    std::vector<std::string> unknown;
    f.apply("upstream, render=performance overlay=1,bogus=3 nonsense", &unknown);
    require(!f.send_queue && !f.scroll_cache && !f.adaptive_tabs && !f.dirty_chrome && f.overlay && f.render == "performance", "preset then overrides");
    require(!f.eme, "the upstream preset does not turn Widevine on");
    require(unknown.size() == 2, "unknown items reported");
    f.apply("eme=1");
    f.apply("default");
    require(f.send_queue && f.eme, "the default preset restores switches and leaves an explicit eme choice");
    f.apply("render=huge", &unknown);
    require(f.render == "quality" && unknown.size() == 3, "bad values are refused");
    require(f.describe().find("send_queue=1") != std::string::npos, "describe");
}

}  // namespace

int main() {
    const std::pair<const char *, void (*)()> tests[] = {
        {"uncongested_is_immediate", uncongested_is_immediate},
        {"thousands_of_moves_then_a_click", thousands_of_moves_then_a_click},
        {"nothing_merges_across_a_barrier", nothing_merges_across_a_barrier},
        {"a_drag_keeps_every_point", a_drag_keeps_every_point},
        {"a_long_drag_cannot_crowd_out_the_release", a_long_drag_cannot_crowd_out_the_release},
        {"a_drag_begun_before_the_stall_is_known", a_drag_begun_before_the_stall_is_known},
        {"wheel_steps_add_up_carefully", wheel_steps_add_up_carefully},
        {"held_key_and_overflow", held_key_and_overflow},
        {"bytes_are_bounded", bytes_are_bounded},
        {"a_stall_times_out", a_stall_times_out},
        {"a_dead_peer_is_an_error", a_dead_peer_is_an_error},
        {"real_stalled_socket", real_stalled_socket},
        {"flags", flags},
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
