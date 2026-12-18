// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV feature flags: every behaviour change against upstream Wren can be switched off on its own, or all at
// once with the "upstream" preset, to isolate a regression or to measure one change (docs/swifttv.md has the table).
//
// Sources, later ones win:
//   1. the defaults below;
//   2. the environment variable SWIFTTV_FLAGS (host runs, tests);
//   3. the launch parameter {"swiftFlags": "..."} (an installed app gets no environment from the launcher).
// Syntax: comma or space separated `name=value` items; a bare `upstream` or `default` is a preset. Unknown names
// are reported and ignored. Example: {"swiftFlags": "upstream,send_queue=1"}.
//
// The DRM policy is not part of any preset: Widevine stays off unless `eme=1` is given explicitly.
#pragma once

#include <string>
#include <vector>

namespace browser {

struct Flags {
    bool send_queue = true;     // P1: non-blocking bounded send queue (0: upstream's sleep-and-retry on the UI thread)
    bool scroll_cache = true;   // P2: cached scroll container in the engine's key fallback (0: upstream's scan each key)
    bool scroll_raf = false;    // P2: frame-based settle check instead of the 120 ms timer (experimental)
    bool adaptive_tabs = true;  // P3: live-view budget from MemAvailable (0: upstream's fixed 4)
    bool dirty_chrome = true;   // P4: batched, change-driven toolbar refresh (0: rebuild on every event)
    bool engine_wake = true;    // P4: wake the idle UI loop when the engine's socket has news (0: next 100 ms probe)
    bool overlay = false;       // diagnostics overlay (frame times, memory, CPU, tabs, input backlog)
    bool perf_log = false;      // the same numbers as a "perf ..." log line every 2 s (tools/perf-bench reads it)
    bool eme = false;           // Widevine/EME. Off by default in SwiftTV; no CDM is touched while off
    std::string render = "quality";  // P6: quality | balanced | performance (page raster size)

    // Applies a spec; unknown items are appended to `unknown` (when given).
    void apply(const std::string &spec, std::vector<std::string> *unknown = nullptr);
    // One line for logs and benchmark records, e.g. "send_queue=1 scroll_cache=1 ... render=quality".
    std::string describe() const;
};

}  // namespace browser
