// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV: the tab memory policy (tab_policy.hpp) with a scripted memory reader and clock.
#include "tab_policy.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using browser::MemoryReading;
using browser::TabPolicy;
using browser::TabPolicyConfig;
using browser::TabView;

namespace {

void require(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error(why);
}

struct World {
    MemoryReading mem{true, 1000};
    double now = 0;
    TabPolicyConfig cfg;
    std::vector<TabView> tabs;
    TabPolicy policy;
    uint64_t reads = 0;
    explicit World(TabPolicyConfig c = {})
        : cfg(c), policy(c, [this] {
              ++reads;
              return mem;
          }) {}
    // n live tabs, the last one shown, shown in order (tab 1 least recently).
    void open(size_t n) {
        tabs.clear();
        for (uint32_t i = 1; i <= n; ++i) {
            TabView t;
            t.id = i;
            t.live = true;
            t.last_shown_ms = i;
            tabs.push_back(t);
        }
        tabs.back().active = true;
    }
    size_t live() const {
        size_t n = 0;
        for (const auto &t : tabs) n += t.live ? 1 : 0;
        return n;
    }
    void apply(const TabPolicy::Decision &d) {
        for (uint32_t id : d.discard)
            for (auto &t : tabs)
                if (t.id == id) {
                    require(t.live, "discarded a view that was not live");
                    require(!t.active, "discarded the shown tab");
                    t.live = false;
                }
    }
    // Runs the periodic look every `step` ms for `ms`; returns how many views were discarded.
    size_t run(double ms, double step = 1000) {
        size_t n = 0;
        for (double end = now + ms; now < end; now += step) {
            const auto d = policy.periodic(tabs, now);
            n += d.discard.size();
            apply(d);
        }
        return n;
    }
};

void meminfo_parsing() {
    const auto r = browser::parse_mem_available("MemTotal:  2030560 kB\nMemFree:  43656 kB\nMemAvailable:   486972 kB\nBuffers: 1 kB\n");
    require(r.valid && r.available_mib == 475, "MemAvailable in MiB: " + std::to_string(r.available_mib));
    require(!browser::parse_mem_available("MemTotal: 1 kB\n").valid, "missing line");
    require(!browser::parse_mem_available("MemAvailable: lots\n").valid, "garbage");
    require(!browser::parse_mem_available("").valid, "empty");
}

void threshold_boundaries() {
    struct Case { uint64_t mib; size_t budget; };
    for (const Case c : {Case{5000, 4}, Case{700, 4}, Case{699, 3}, Case{450, 3}, Case{449, 2}, Case{250, 2}, Case{249, 1}, Case{0, 1}}) {
        World w;
        w.open(4);
        w.mem.available_mib = c.mib;
        w.run(10 * 60 * 1000);
        require(w.policy.budget() == c.budget, std::to_string(c.mib) + " MiB -> budget " + std::to_string(w.policy.budget()));
        require(w.live() == c.budget, std::to_string(c.mib) + " MiB -> live " + std::to_string(w.live()));
    }
}

void missing_readings_mean_upstream() {
    World w;
    w.mem.valid = false;
    w.open(4);
    require(w.run(5 * 60 * 1000) == 0 && w.policy.budget() == 4, "no readings: the fixed limit, nothing discarded");
    // Readings appear, show pressure, then vanish again.
    w.mem = {true, 100};
    w.run(60 * 1000);
    require(w.policy.budget() < 4, "pressure seen");
    w.mem.valid = false;
    w.run(10 * 1000);
    require(w.policy.budget() == 4, "back to the fixed limit when readings stop");
}

void slow_and_gradual() {
    World w;
    w.open(4);
    w.mem.available_mib = 100;
    // Two low readings are not enough.
    w.run(9000);
    require(w.policy.budget() == 4 && w.live() == 4, "two readings do not move the budget");
    // The third moves it one step, and one view goes.
    w.run(6000);
    require(w.policy.budget() == 3 && w.live() == 3, "one step after three readings: budget " + std::to_string(w.policy.budget()));
    // During the cooldown nothing else is discarded, however low memory stays.
    const double t = w.now;
    size_t extra = 0;
    while (w.now - t < w.cfg.cooldown_ms - 6000) extra += w.run(1000);
    require(extra == 0, "cooldown holds");
    // It then continues, one at a time, down to the shown tab only.
    w.run(5 * 60 * 1000);
    require(w.live() == 1 && w.tabs.back().live && w.tabs.back().active, "ends with the shown tab");
    require(w.policy.discards() == 3, "three discards in all");
    // LRU order: tab 1 went first.
}

void least_recently_shown_goes_first() {
    World w;
    w.open(4);
    w.tabs[0].last_shown_ms = 50;  // tab 1 was shown after 2 and 3
    w.mem.available_mib = 500;     // budget 3
    w.run(60 * 1000);
    require(!w.tabs[1].live && w.tabs[0].live && w.tabs[2].live, "tab 2 (oldest) was discarded");
}

void no_oscillation_at_a_threshold() {
    // Memory hovering around 450: the budget may settle, but must not flap, and discarding one view (which frees
    // memory) must not immediately raise the budget again.
    World w;
    w.open(4);
    size_t discards = 0, changes = 0, prev = w.policy.budget();
    for (int i = 0; i < 2000; ++i) {
        w.mem.available_mib = (i % 2) ? 440 : 470;
        discards += w.run(1000);
        if (w.policy.budget() != prev) ++changes, prev = w.policy.budget();
    }
    require(changes <= 2, "budget changes while hovering: " + std::to_string(changes));
    require(discards <= 2, "discards while hovering: " + std::to_string(discards));
    // Rapid swings between plenty and none: consecutive readings are needed either way.
    World s;
    s.open(4);
    for (int i = 0; i < 600; ++i) {
        s.mem.available_mib = (i % 2) ? 900 : 100;
        s.run(5000, 5000);
    }
    require(s.policy.budget() == 4 && s.live() == 4, "alternating readings never reach three in a row");
}

void raising_needs_hysteresis_and_never_reloads() {
    World w;
    w.open(4);
    w.mem.available_mib = 300;
    w.run(5 * 60 * 1000);
    require(w.policy.budget() == 2 && w.live() == 2, "down to two");
    w.mem.available_mib = 480;  // above 450, but not by the 50 MiB hysteresis
    w.run(5 * 60 * 1000);
    require(w.policy.budget() == 2, "450 not cleared by the hysteresis");
    w.mem.available_mib = 520;
    w.run(20 * 1000);
    require(w.policy.budget() == 2, "not after a few readings");
    w.run(5 * 60 * 1000);
    require(w.policy.budget() == 3, "one step up: " + std::to_string(w.policy.budget()));
    require(w.live() == 2, "raising the budget reloads nothing");
    w.mem.available_mib = 5000;
    w.run(5 * 60 * 1000);
    require(w.policy.budget() == 4 && w.live() == 2, "up to the ceiling, still nothing reloaded");
}

void protected_views_stay() {
    struct Case { const char *name; void (*set)(World &); };
    const Case cases[] = {
        {"playing media", [](World &w) { w.tabs[0].audible = true; }},
        {"unsaved input", [](World &w) { w.tabs[0].unsaved_input = true; }},
        {"upload or download", [](World &w) { w.tabs[0].transfer = true; }},
        {"pinned", [](World &w) { w.tabs[0].pinned = true; }},
        {"state unknown", [](World &w) { w.tabs[0].state_known = false; }},
        {"popup of an open tab", [](World &w) { w.tabs[0].opener = 2; }},
        {"opener of an open popup", [](World &w) { w.tabs[1].opener = 1; }},
    };
    for (const Case &c : cases) {
        World w;
        w.open(4);
        c.set(w);
        require(TabPolicy::protection(w.tabs[0], w.tabs) == c.name, std::string("reason: ") + c.name + " / " + TabPolicy::protection(w.tabs[0], w.tabs));
        w.mem.available_mib = 50;
        w.run(10 * 60 * 1000);
        require(w.tabs[0].live, std::string(c.name) + ": the protected view was discarded");
        require(w.tabs[3].live, "the shown tab stays");
    }
    // Everything protected: nothing is discarded, the budget is simply exceeded.
    World all;
    all.open(4);
    for (auto &t : all.tabs) t.audible = true;
    all.mem.available_mib = 50;
    require(all.run(10 * 60 * 1000) == 0 && all.live() == 4, "all protected: none discarded");
    require(all.policy.budget() == 1, "the budget still reflects memory");
    // A popup whose opener was closed or discarded is an ordinary tab again.
    World p;
    p.open(3);
    p.tabs[0].opener = 99;
    require(TabPolicy::protection(p.tabs[0], p.tabs).empty(), "orphan popup is not protected");
}

void opening_a_view_makes_room() {
    World w;
    w.open(4);
    // Plenty of memory: as upstream, the fifth live view pushes out the least recently shown one.
    TabView fresh;
    fresh.id = 5;
    w.tabs.push_back(fresh);
    auto d = w.policy.before_open(w.tabs, 5, w.now);
    require(d.discard == std::vector<uint32_t>{1}, "one view makes room");
    w.apply(d);
    // Low memory, budget already down to 2: opening discards as many as needed at once, protected ones excepted.
    World low;
    low.open(4);
    low.mem.available_mib = 300;
    low.tabs[1].unsaved_input = true;
    low.run(15 * 1000);  // budget 3 by now, one view gone (tab 1)
    low.run(60 * 1000);
    require(low.policy.budget() == 2, "budget 2");
    TabView n;
    n.id = 9;
    low.tabs.push_back(n);
    d = low.policy.before_open(low.tabs, 9, low.now);
    low.apply(d);
    low.tabs.back().live = true;
    require(low.tabs[1].live, "the tab with unsaved input stays");
    for (uint32_t id : d.discard) require(id != 2 && id != 4, "protected or shown discarded");
}

void upstream_mode_is_upstream() {
    TabPolicyConfig c;
    c.adaptive = false;
    World w(c);
    w.open(4);
    w.mem.available_mib = 10;
    require(w.run(10 * 60 * 1000) == 0 && w.reads == 0, "no periodic discards and no memory reads");
    // Upstream spares only the shown tab: a view with unsaved input can go when a fifth is opened.
    w.tabs[0].unsaved_input = true;
    TabView fresh;
    fresh.id = 5;
    w.tabs.push_back(fresh);
    const auto d = w.policy.before_open(w.tabs, 5, w.now);
    require(d.discard == std::vector<uint32_t>{1}, "upstream's LRU rule");
}

void reclaim_is_rate_limited() {
    World w;
    w.open(1);
    w.mem.available_mib = 120;
    int reclaims = 0;
    for (; w.now < 5 * 60 * 1000; w.now += 1000) reclaims += w.policy.periodic(w.tabs, w.now).reclaim ? 1 : 0;
    require(reclaims >= 4 && reclaims <= 6, "about one reclaim a minute under 150 MiB: " + std::to_string(reclaims));
    w.mem.available_mib = 160;
    reclaims = 0;
    for (double end = w.now + 5 * 60 * 1000; w.now < end; w.now += 1000) reclaims += w.policy.periodic(w.tabs, w.now).reclaim ? 1 : 0;
    require(reclaims == 0, "none at 160 MiB");
}

void expiry_and_suspension_are_opt_in() {
    World off;
    off.open(4);
    for (auto &t : off.tabs) t.last_shown_ms = 0;
    off.policy.set_suspended(true, 0);
    require(off.run(24.0 * 3600 * 1000, 60000) == 0, "off by default: a day idle in the background discards nothing");

    TabPolicyConfig c;
    c.expire_after_ms = 30 * 60 * 1000;
    World w(c);
    w.open(4);
    require(w.run(29 * 60 * 1000, 10000) == 0, "not before the expiry");
    w.tabs[1].last_shown_ms = w.now;  // tab 2 was looked at just now
    w.run(10 * 60 * 1000, 10000);
    require(!w.tabs[0].live && !w.tabs[2].live && w.tabs[1].live && w.tabs[3].live, "idle background views expire, recent and shown stay");

    TabPolicyConfig s;
    s.suspend_trim_ms = 60000;
    World b(s);
    b.open(4);
    b.policy.set_suspended(true, b.now);
    require(b.run(59000) == 0, "not before the delay");
    b.run(5 * 60 * 1000);
    require(b.live() == 1, "in the background for long: only the shown view stays");
    World f(s);
    f.open(4);
    f.policy.set_suspended(true, f.now);
    f.run(30000);
    f.policy.set_suspended(false, f.now);
    require(f.run(5 * 60 * 1000) == 0, "back in the foreground in time: nothing discarded");
}

void sampling_is_cheap() {
    World w;
    w.open(4);
    for (; w.now < 60000; w.now += 16) w.policy.periodic(w.tabs, w.now);  // once per frame for a minute
    require(w.reads >= 11 && w.reads <= 13, "one reading every 5 s: " + std::to_string(w.reads));
}

}  // namespace

int main() {
    const std::pair<const char *, void (*)()> tests[] = {
        {"meminfo_parsing", meminfo_parsing},
        {"threshold_boundaries", threshold_boundaries},
        {"missing_readings_mean_upstream", missing_readings_mean_upstream},
        {"slow_and_gradual", slow_and_gradual},
        {"least_recently_shown_goes_first", least_recently_shown_goes_first},
        {"no_oscillation_at_a_threshold", no_oscillation_at_a_threshold},
        {"raising_needs_hysteresis_and_never_reloads", raising_needs_hysteresis_and_never_reloads},
        {"protected_views_stay", protected_views_stay},
        {"opening_a_view_makes_room", opening_a_view_makes_room},
        {"upstream_mode_is_upstream", upstream_mode_is_upstream},
        {"reclaim_is_rate_limited", reclaim_is_rate_limited},
        {"expiry_and_suspension_are_opt_in", expiry_and_suspension_are_opt_in},
        {"sampling_is_cheap", sampling_is_cheap},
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
