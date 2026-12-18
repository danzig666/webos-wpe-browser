// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV: how many tabs may keep a live WebKit view, decided from the system's MemAvailable.
//
// Upstream Wren keeps up to four live views whatever the TV's memory looks like, and discards the least recently
// shown one only when a fifth is opened. Here the budget follows memory:
//
//   MemAvailable (MiB)     live views, the shown one included
//   >= 700                 4
//   450 .. <700            3
//   250 .. <450            2
//   < 250                  1
//   < 150                  also ask the engine to drop its in-memory caches (nothing on disk, no site data)
//
// These are starting hypotheses to be tuned from measurements on the C3, not measured optima.
//
// The policy only ever proposes discarding. It never reloads: a higher budget just lets later tabs stay live.
// It is slow on purpose: the budget moves one step at a time, down only after `lower_after` consecutive low
// readings and up only after `raise_after` readings that clear the threshold by `hysteresis_mib`; after a discard
// nothing else is discarded for `cooldown_ms`, and the readings start over (closing a view does not free its
// memory at once, and the same low reading must not evict twice).
// Without readings the budget is upstream's fixed limit.
//
// Never discarded: the shown tab, a tab playing sound or video, a tab with unsaved form input, uploads or
// downloads in progress, a popup and the tab that opened it (sign-in flows) while both are open, pinned tabs, and
// tabs whose state is unknown. Only whether such state exists is tracked, never its content.
//
// The class reads no clock and no file: times are passed in and memory comes from an injected reader, so tests
// drive it deterministically (browser/tests/tab_policy.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace browser {

struct MemoryReading {
    bool valid = false;
    uint64_t available_mib = 0;
};
using MemoryReader = std::function<MemoryReading()>;
// MemAvailable from /proc/meminfo; invalid when it cannot be read (other systems, old kernels).
MemoryReading read_mem_available();
// The same from a meminfo text (for tests).
MemoryReading parse_mem_available(const std::string &meminfo);

struct TabView {
    uint32_t id = 0;
    bool live = false;
    bool active = false;        // the shown tab
    bool state_known = true;    // the engine has reported this view's state; unknown is treated as protected
    bool audible = false;       // playing sound or video
    bool unsaved_input = false; // the user typed into a form that was not submitted
    bool transfer = false;      // an upload or a download depends on the view
    bool pinned = false;
    uint32_t opener = 0;        // the tab that opened this one (popups), 0 if none
    double last_shown_ms = 0;
};

struct TabPolicyConfig {
    bool adaptive = true;            // false: upstream's behaviour (fixed limit, discards only when a view is opened)
    size_t upstream_limit = 4;       // the budget without readings, and its ceiling
    uint64_t full_mib = 700;         // >= : upstream_limit
    uint64_t three_mib = 450;        // >= : 3
    uint64_t two_mib = 250;          // >= : 2; below: 1
    uint64_t reclaim_mib = 150;      // below: also ask for cache reclamation
    uint64_t hysteresis_mib = 50;    // a threshold must be cleared by this much before the budget rises
    int lower_after = 3;             // consecutive readings below before one step down
    int raise_after = 6;             // consecutive readings above (with hysteresis) before one step up
    double sample_interval_ms = 5000;
    double cooldown_ms = 20000;      // after a discard: no other discard, and readings start over
    double reclaim_interval_ms = 60000;
    double expire_after_ms = 0;      // > 0: discard background views not shown for this long (off by default)
    double suspend_trim_ms = 0;      // > 0: this long in the background, keep only the shown view (off by default)
};

class TabPolicy {
 public:
    TabPolicy(TabPolicyConfig config, MemoryReader reader);

    // Takes a memory reading when one is due (every sample_interval_ms; `force` for events such as opening a tab or
    // coming back to the foreground). Cheap to call every frame.
    void sample(double now_ms, bool force = false);

    // The app went to the background (true) or came back.
    void set_suspended(bool suspended, double now_ms);

    struct Decision {
        std::vector<uint32_t> discard;  // views to discard now, in order
        bool reclaim = false;           // ask the engine to drop in-memory caches
        std::string why;                // for the log
    };
    // A new live view is about to be opened for `opening` (not yet live): make room for it within the budget.
    // As upstream, this may discard more than one view at once (the user asked for the new page now).
    Decision before_open(const std::vector<TabView> &tabs, uint32_t opening, double now_ms);
    // The periodic look: at most one discard, respecting the cooldown.
    Decision periodic(const std::vector<TabView> &tabs, double now_ms);

    size_t budget() const { return budget_; }
    bool has_reading() const { return last_.valid; }
    uint64_t last_available_mib() const { return last_.available_mib; }
    uint64_t discards() const { return discards_; }

    // Why a view may not be discarded, or "" when it may (for the log and tests).
    static std::string protection(const TabView &view, const std::vector<TabView> &tabs);

 private:
    size_t desired(uint64_t mib, size_t current) const;
    const TabView *victim(const std::vector<TabView> &tabs, uint32_t except) const;
    void discarded(double now_ms);

    TabPolicyConfig cfg_;
    MemoryReader reader_;
    MemoryReading last_;
    size_t budget_;
    int below_ = 0, above_ = 0;
    double last_sample_ms_ = -1e18;
    double last_discard_ms_ = -1e18;
    double last_reclaim_ms_ = -1e18;
    bool suspended_ = false;
    double suspended_since_ms_ = 0;
    uint64_t discards_ = 0;
};

}  // namespace browser
