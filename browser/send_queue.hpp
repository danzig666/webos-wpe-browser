// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV: the UI's outgoing message queue to wpe-engine (common/wpe_ipc.h).
//
// Upstream's EngineClient::send retried EAGAIN with a 1 ms sleep in an unbounded loop on the UI thread: while the
// engine did not read its socket, the remote froze. Here a packet goes straight to the socket when nothing is
// waiting (no added delay for an uncongested click); otherwise it joins a bounded FIFO that drain() empties from the
// UI loop (EngineClient::poll, once per loop iteration), without ever sleeping.
//
// The socket is SOCK_SEQPACKET: a packet is sent whole or not at all, so whole packets are queued.
//
// Order is never changed. The only rewriting is of the queue's tail, by a packet of the same kind right behind it:
//   - a pointer MOVE replaces a MOVE (same tab) while no button is down (a drag, a drawing or a selection keeps
//     every point, up to the soft limit; beyond it drag points merge too, so that a long drag during a stall can
//     never use up the room kept for the release and for control packets);
//   - a SCROLL adds to a SCROLL (same tab, same position, each axis in the same direction, no overflow);
//   - above the soft limit, a key-down identical to the tail (auto-repeat) is dropped.
// Anything else in between (keys, buttons, focus, tabs, navigation, text, resize, frame acks) is a barrier simply by
// being the tail. Above the soft limit new MOVEs and SCROLLs that cannot merge are dropped and counted (a button
// press carries its own position); every other packet is kept until the hard limit. A packet refused at the hard
// limit while the head has waited overflow_grace_ms, or a head packet waiting stall_ms, means the engine is not
// reading at all: the queue reports `stuck` and EngineClient restarts the engine (its existing recovery), which
// also resets the input state.
// The queue itself reads no clock and no socket: both are passed in, so tests drive it deterministically.
#pragma once

#include "wpe_ipc.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <utility>
#include <vector>

namespace browser {

class SendQueue {
 public:
    enum class Io { Sent, WouldBlock, Error };
    // Sends one whole packet without blocking.
    using SendFn = std::function<Io(const uint8_t *packet, size_t size)>;

    struct Limits {
        size_t soft_packets = 192;      // above this: droppable input is dropped, key repeats collapse
        size_t hard_packets = 256;      // above this the engine counts as stuck (64 packets kept for control)
        size_t hard_bytes = 256 * 1024; // the same, by size (a text packet is up to ~2 KB)
        uint64_t stall_ms = 15000;      // the oldest packet has waited this long: stuck
        uint64_t overflow_grace_ms = 2000;  // a full queue only counts as stuck once the head has waited this long
    };

    struct Stats {
        uint64_t sent = 0;             // packets written to the socket (directly or from the queue)
        uint64_t queued = 0;           // packets that had to wait
        uint64_t would_block = 0;      // EAGAIN answers
        uint64_t merged_moves = 0;     // pointer moves replaced by a newer one
        uint64_t merged_scrolls = 0;   // wheel steps added to the one before
        uint64_t dropped_moves = 0;    // above the soft limit
        uint64_t dropped_scrolls = 0;
        uint64_t dropped_repeats = 0;  // key auto-repeats above the soft limit
        uint64_t overflows = 0;        // packets refused at the hard limit (the engine is then restarted)
        uint64_t max_depth = 0;        // most packets waiting at once
        uint64_t max_bytes = 0;
        uint64_t max_wait_ms = 0;      // longest a packet waited before it was sent
        uint64_t episodes = 0;         // times the queue went from empty to waiting
    };

    enum class Push { Sent, Queued, Merged, Dropped, Overflow, Error };

    explicit SendQueue(SendFn send) : send_(std::move(send)) {}
    SendQueue(SendFn send, const Limits &limits) : send_(std::move(send)), limits_(limits) {}

    Push push(uint32_t type, uint32_t tab, const void *payload, uint32_t size, uint64_t now_ms);
    // Sends what the socket takes, oldest first. False when the socket failed (the connection is gone).
    bool drain(uint64_t now_ms);
    // Disconnect or restart: what was queued belongs to a process that is gone. Also forgets held buttons.
    void clear();

    void set_limits(const Limits &limits) { limits_ = limits; }
    bool empty() const { return queue_.empty(); }
    size_t depth() const { return queue_.size(); }
    size_t bytes() const { return bytes_; }
    // The engine is not reading: the hard limit was hit, or the head has waited stall_ms.
    bool stuck(uint64_t now_ms) const;
    const Stats &stats() const { return stats_; }

 private:
    struct Packet {
        uint32_t type = 0, tab = 0;
        uint64_t queued_ms = 0;
        std::vector<uint8_t> bytes;  // header + payload, as sent
    };

    bool merge_into_tail(uint32_t type, uint32_t tab, const void *payload, uint32_t size);
    void track_buttons(uint32_t type, const void *payload, uint32_t size);

    SendFn send_;
    Limits limits_;
    std::deque<Packet> queue_;
    size_t bytes_ = 0;
    uint32_t buttons_down_ = 0;  // bit per button, as of the last packet pushed
    bool overflowed_ = false;
    Stats stats_;
};

}  // namespace browser
