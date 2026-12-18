// SPDX-License-Identifier: GPL-3.0-or-later
#include "send_queue.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace browser {
namespace {

template <typename T> bool read_payload(const std::vector<uint8_t> &packet, T &out) {
    if (packet.size() != sizeof(WpeMsgHeader) + sizeof(T)) return false;
    std::memcpy(&out, packet.data() + sizeof(WpeMsgHeader), sizeof(T));
    return true;
}

template <typename T> void write_payload(std::vector<uint8_t> &packet, const T &in) {
    std::memcpy(packet.data() + sizeof(WpeMsgHeader), &in, sizeof(T));
}

// a + b, unless it leaves int32 or the two point in opposite directions (a reversal is its own step).
bool add_same_direction(int32_t a, int32_t b, int32_t &sum) {
    if ((a > 0 && b < 0) || (a < 0 && b > 0)) return false;
    const int64_t s = static_cast<int64_t>(a) + b;
    if (s > std::numeric_limits<int32_t>::max() || s < std::numeric_limits<int32_t>::min()) return false;
    sum = static_cast<int32_t>(s);
    return true;
}

}  // namespace

void SendQueue::track_buttons(uint32_t type, const void *payload, uint32_t size) {
    if (type != WPE_APP_POINTER || size != sizeof(WpePointer)) return;
    WpePointer p;
    std::memcpy(&p, payload, sizeof(p));
    const uint32_t bit = 1u << (p.button & 31u);
    if (p.kind == WPE_POINTER_DOWN) buttons_down_ |= bit;
    if (p.kind == WPE_POINTER_UP) buttons_down_ &= ~bit;
    if (p.kind == WPE_POINTER_LEAVE) buttons_down_ = 0;
}

bool SendQueue::merge_into_tail(uint32_t type, uint32_t tab, const void *payload, uint32_t size) {
    if (queue_.empty()) return false;
    Packet &tail = queue_.back();
    if (tail.type != type || tail.tab != tab) return false;
    if (type == WPE_APP_POINTER && size == sizeof(WpePointer)) {
        WpePointer next, prev;
        std::memcpy(&next, payload, sizeof(next));
        // During a drag every point is kept, until the queue reaches its soft limit.
        if (next.kind != WPE_POINTER_MOVE || (buttons_down_ != 0 && queue_.size() < limits_.soft_packets)) return false;
        if (!read_payload(tail.bytes, prev) || prev.kind != WPE_POINTER_MOVE) return false;
        write_payload(tail.bytes, next);  // the newest position and its time
        ++stats_.merged_moves;
        return true;
    }
    if (type == WPE_APP_SCROLL && size == sizeof(WpeScroll)) {
        WpeScroll next, prev;
        std::memcpy(&next, payload, sizeof(next));
        if (!read_payload(tail.bytes, prev) || prev.x != next.x || prev.y != next.y) return false;
        WpeScroll sum = prev;
        if (!add_same_direction(prev.delta_x, next.delta_x, sum.delta_x) ||
            !add_same_direction(prev.delta_y, next.delta_y, sum.delta_y))
            return false;
        write_payload(tail.bytes, sum);
        ++stats_.merged_scrolls;
        return true;
    }
    return false;
}

SendQueue::Push SendQueue::push(uint32_t type, uint32_t tab, const void *payload, uint32_t size, uint64_t now_ms) {
    if (sizeof(WpeMsgHeader) + size > WPE_IPC_MAX_PACKET) return Push::Error;
    // What waits goes first; usually nothing does.
    if (!queue_.empty() && !drain(now_ms)) return Push::Error;

    if (queue_.empty()) {
        uint8_t packet[WPE_IPC_MAX_PACKET];
        const WpeMsgHeader h{type, size, tab};
        std::memcpy(packet, &h, sizeof(h));
        if (size) std::memcpy(packet + sizeof(h), payload, size);
        const Io io = send_(packet, sizeof(h) + size);
        if (io == Io::Sent) {
            track_buttons(type, payload, size);
            ++stats_.sent;
            return Push::Sent;
        }
        if (io == Io::Error) return Push::Error;
        ++stats_.would_block;
        ++stats_.episodes;
    } else if (merge_into_tail(type, tab, payload, size)) {
        return Push::Merged;
    }

    const bool over_soft = queue_.size() >= limits_.soft_packets;
    if (over_soft) {
        if (type == WPE_APP_POINTER && size == sizeof(WpePointer)) {
            WpePointer p;
            std::memcpy(&p, payload, sizeof(p));
            if (p.kind == WPE_POINTER_MOVE) {
                ++stats_.dropped_moves;
                return Push::Dropped;
            }
        }
        if (type == WPE_APP_SCROLL) {
            ++stats_.dropped_scrolls;
            return Push::Dropped;
        }
        if (type == WPE_APP_KEY && size == sizeof(WpeKey) && !queue_.empty()) {
            const Packet &tail = queue_.back();
            WpeKey k;
            std::memcpy(&k, payload, sizeof(k));
            if (k.down && tail.type == type && tail.tab == tab && tail.bytes.size() == sizeof(WpeMsgHeader) + size &&
                std::memcmp(tail.bytes.data() + sizeof(WpeMsgHeader), payload, size) == 0) {
                ++stats_.dropped_repeats;
                return Push::Dropped;
            }
        }
    }
    if (queue_.size() >= limits_.hard_packets || bytes_ + sizeof(WpeMsgHeader) + size > limits_.hard_bytes) {
        overflowed_ = true;
        ++stats_.overflows;
        return Push::Overflow;
    }

    Packet p;
    p.type = type;
    p.tab = tab;
    p.queued_ms = now_ms;
    p.bytes.resize(sizeof(WpeMsgHeader) + size);
    const WpeMsgHeader h{type, size, tab};
    std::memcpy(p.bytes.data(), &h, sizeof(h));
    if (size) std::memcpy(p.bytes.data() + sizeof(h), payload, size);
    bytes_ += p.bytes.size();
    queue_.push_back(std::move(p));
    track_buttons(type, payload, size);
    ++stats_.queued;
    stats_.max_depth = std::max<uint64_t>(stats_.max_depth, queue_.size());
    stats_.max_bytes = std::max<uint64_t>(stats_.max_bytes, bytes_);
    return Push::Queued;
}

bool SendQueue::drain(uint64_t now_ms) {
    if (queue_.empty()) overflowed_ = false;
    while (!queue_.empty()) {
        const Packet &p = queue_.front();
        const Io io = send_(p.bytes.data(), p.bytes.size());
        if (io == Io::WouldBlock) {
            ++stats_.would_block;
            return true;
        }
        if (io == Io::Error) return false;
        ++stats_.sent;
        if (now_ms >= p.queued_ms) stats_.max_wait_ms = std::max(stats_.max_wait_ms, now_ms - p.queued_ms);
        bytes_ -= p.bytes.size();
        queue_.pop_front();
        overflowed_ = false;  // it reads again: an earlier full queue is history
    }
    return true;
}

void SendQueue::clear() {
    queue_.clear();
    bytes_ = 0;
    buttons_down_ = 0;
    overflowed_ = false;
}

bool SendQueue::stuck(uint64_t now_ms) const {
    if (queue_.empty() || now_ms < queue_.front().queued_ms) return false;
    const uint64_t waited = now_ms - queue_.front().queued_ms;
    return waited >= limits_.stall_ms || (overflowed_ && waited >= limits_.overflow_grace_ms);
}

}  // namespace browser
