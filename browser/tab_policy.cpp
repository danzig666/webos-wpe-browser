// SPDX-License-Identifier: GPL-3.0-or-later
#include "tab_policy.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <utility>

namespace browser {

MemoryReading parse_mem_available(const std::string &meminfo) {
    static const char kKey[] = "MemAvailable:";
    size_t at = 0;
    while (at < meminfo.size()) {
        size_t end = meminfo.find('\n', at);
        if (end == std::string::npos) end = meminfo.size();
        if (meminfo.compare(at, sizeof(kKey) - 1, kKey) == 0) {
            const char *p = meminfo.c_str() + at + sizeof(kKey) - 1;
            char *stop = nullptr;
            const unsigned long long kb = std::strtoull(p, &stop, 10);
            if (stop == p) return {};
            return {true, static_cast<uint64_t>(kb / 1024)};
        }
        at = end + 1;
    }
    return {};
}

MemoryReading read_mem_available() {
    std::ifstream in("/proc/meminfo");
    if (!in) return {};
    std::stringstream text;
    text << in.rdbuf();
    return parse_mem_available(text.str());
}

TabPolicy::TabPolicy(TabPolicyConfig config, MemoryReader reader)
    : cfg_(config), reader_(std::move(reader)), budget_(std::max<size_t>(1, config.upstream_limit)) {}

size_t TabPolicy::desired(uint64_t mib, size_t current) const {
    // Going down uses the plain thresholds; going up asks for the hysteresis on top.
    auto level = [&](uint64_t extra) -> size_t {
        if (mib >= cfg_.full_mib + extra) return cfg_.upstream_limit;
        if (mib >= cfg_.three_mib + extra) return std::min<size_t>(3, cfg_.upstream_limit);
        if (mib >= cfg_.two_mib + extra) return std::min<size_t>(2, cfg_.upstream_limit);
        return 1;
    };
    const size_t plain = level(0);
    if (plain < current) return plain;
    const size_t cleared = level(cfg_.hysteresis_mib);
    return cleared > current ? cleared : current;
}

void TabPolicy::sample(double now_ms, bool force) {
    if (!cfg_.adaptive) return;
    if (!force && now_ms - last_sample_ms_ < cfg_.sample_interval_ms) return;
    last_sample_ms_ = now_ms;
    last_ = reader_ ? reader_() : MemoryReading{};
    if (!last_.valid) {
        // No readings: behave as upstream does.
        budget_ = std::max<size_t>(1, cfg_.upstream_limit);
        below_ = above_ = 0;
        return;
    }
    const size_t want = desired(last_.available_mib, budget_);
    if (want < budget_) {
        above_ = 0;
        if (++below_ >= cfg_.lower_after) {
            --budget_;  // one step; the next needs its own readings
            below_ = 0;
        }
    } else if (want > budget_) {
        below_ = 0;
        if (++above_ >= cfg_.raise_after) {
            ++budget_;
            above_ = 0;
        }
    } else {
        below_ = above_ = 0;
    }
}

void TabPolicy::set_suspended(bool suspended, double now_ms) {
    if (suspended && !suspended_) suspended_since_ms_ = now_ms;
    suspended_ = suspended;
}

std::string TabPolicy::protection(const TabView &v, const std::vector<TabView> &tabs) {
    if (!v.live) return "not live";
    if (v.active) return "shown";
    if (!v.state_known) return "state unknown";
    if (v.audible) return "playing media";
    if (v.unsaved_input) return "unsaved input";
    if (v.transfer) return "upload or download";
    if (v.pinned) return "pinned";
    // A popup and its opener belong together while both have a view (sign-in windows post back to their opener).
    if (v.opener != 0)
        for (const TabView &o : tabs)
            if (o.id == v.opener && o.live) return "popup of an open tab";
    for (const TabView &p : tabs)
        if (p.live && p.opener == v.id) return "opener of an open popup";
    return {};
}

const TabView *TabPolicy::victim(const std::vector<TabView> &tabs, uint32_t except) const {
    const TabView *best = nullptr;
    for (const TabView &t : tabs) {
        if (t.id == except) continue;
        // Upstream's rule (adaptive off) only spares the shown tab.
        if (cfg_.adaptive ? !protection(t, tabs).empty() : (!t.live || t.active)) continue;
        if (best == nullptr || t.last_shown_ms < best->last_shown_ms) best = &t;
    }
    return best;
}

void TabPolicy::discarded(double now_ms) {
    last_discard_ms_ = now_ms;
    below_ = above_ = 0;
    ++discards_;
}

TabPolicy::Decision TabPolicy::before_open(const std::vector<TabView> &tabs, uint32_t opening, double now_ms) {
    Decision d;
    sample(now_ms);
    std::vector<TabView> left = tabs;
    auto live_count = [&] {
        return static_cast<size_t>(std::count_if(left.begin(), left.end(), [](const TabView &t) { return t.live; }));
    };
    // The view being opened counts against the budget too.
    while (live_count() + 1 > budget_) {
        const TabView *v = victim(left, opening);
        if (v == nullptr) break;  // everything left is protected: the budget is exceeded rather than data lost
        d.discard.push_back(v->id);
        const uint32_t id = v->id;
        for (TabView &t : left)
            if (t.id == id) t.live = false;
    }
    if (!d.discard.empty()) {
        d.why = "making room for a new view (budget " + std::to_string(budget_) + ")";
        for (size_t i = 0; i < d.discard.size(); ++i) discarded(now_ms);
    }
    return d;
}

TabPolicy::Decision TabPolicy::periodic(const std::vector<TabView> &tabs, double now_ms) {
    Decision d;
    if (!cfg_.adaptive) return d;
    sample(now_ms);
    if (last_.valid && last_.available_mib < cfg_.reclaim_mib && now_ms - last_reclaim_ms_ >= cfg_.reclaim_interval_ms) {
        last_reclaim_ms_ = now_ms;
        d.reclaim = true;
    }
    if (now_ms - last_discard_ms_ < cfg_.cooldown_ms) return d;
    const size_t live = static_cast<size_t>(std::count_if(tabs.begin(), tabs.end(), [](const TabView &t) { return t.live; }));
    size_t allowed = budget_;
    std::string why = "memory budget " + std::to_string(budget_) +
                      (last_.valid ? " (" + std::to_string(last_.available_mib) + " MiB available)" : "");
    if (cfg_.suspend_trim_ms > 0 && suspended_ && now_ms - suspended_since_ms_ >= cfg_.suspend_trim_ms && allowed > 1) {
        allowed = 1;
        why = "in the background";
    }
    const TabView *v = nullptr;
    if (live > allowed) {
        v = victim(tabs, 0);
    } else if (cfg_.expire_after_ms > 0) {
        const TabView *oldest = victim(tabs, 0);
        if (oldest != nullptr && now_ms - oldest->last_shown_ms >= cfg_.expire_after_ms) {
            v = oldest;
            why = "not shown for a long time";
        }
    }
    if (v != nullptr) {
        d.discard.push_back(v->id);
        d.why = why;
        discarded(now_ms);
    }
    return d;
}

}  // namespace browser
