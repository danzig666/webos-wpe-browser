// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV diagnostics: what the app can measure about itself without root, for the optional overlay and for the
// benchmark runner (flags `overlay` and `perf_log`, both off by default).
//
//   - FrameTimes: the UI loop's frame intervals (median, p95, p99, long stalls). This is the UI process's loop,
//     not the page's compositor: the two are labelled separately wherever they are shown.
//   - ProcessTree: this app's own processes (the UI, wpe-engine and everything it started: WPEWebProcess,
//     WPENetworkProcess), found through parent pids from the UI's own pid. Never "every WPE process on the TV".
//     Memory is PSS from /proc/<pid>/smaps_rollup when the kernel has it and lets us read it, else RSS, and the
//     result says which (summed RSS counts shared pages more than once; summed PSS does not).
//     CPU is utime+stime in clock ticks; the caller divides by sysconf(_SC_CLK_TCK).
// Nothing here reads page content or URLs. The /proc root is a parameter so tests use a fake tree.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace browser {

class FrameTimes {
 public:
    explicit FrameTimes(size_t capacity = 600) : capacity_(capacity) {}
    void add(double ms);
    void clear();
    struct Summary {
        size_t samples = 0;
        double median_ms = 0, p95_ms = 0, p99_ms = 0, max_ms = 0, fps = 0;
        size_t over_33ms = 0;   // frames that took more than two 60 Hz refreshes
        size_t over_100ms = 0;  // stalls a viewer notices
    };
    Summary summary() const;

 private:
    size_t capacity_;
    std::vector<double> ring_;
    size_t next_ = 0;
};

struct ProcessSample {
    int pid = 0, ppid = 0;
    std::string name;        // comm, e.g. "wpebrowser", "WPEWebProcess"
    std::string role;        // ui | engine | web | network | other
    uint64_t cpu_ticks = 0;  // utime + stime
    uint64_t mem_kb = 0;     // PSS or RSS, see TreeSample::pss
    bool pss = false;
};

struct TreeSample {
    std::vector<ProcessSample> processes;
    uint64_t total_kb = 0;
    bool pss = true;  // every process gave PSS; false: at least one RSS fallback is in the total
    // Sum for one role ("web"): several web processes are added up.
    uint64_t role_kb(const std::string &role) const;
    uint64_t role_ticks(const std::string &role) const;
};

// /proc/<pid>/stat: pid, comm (may hold spaces and parentheses), ppid, utime, stime. False when malformed.
bool parse_proc_stat(const std::string &text, ProcessSample &out);
// "Pss:" (or with `key` "Rss:") in kB from smaps_rollup text; -1 when absent.
long long parse_smaps_kb(const std::string &text, const char *key = "Pss:");
// The process `root_pid` and all its descendants, as /proc under `proc_root` shows them now. Without `with_memory`
// only the stat files are read (cheap); smaps_rollup makes the kernel walk a process's page tables, which is not
// something to do every two seconds to a web process that is being measured.
TreeSample sample_process_tree(int root_pid, const std::string &proc_root = "/proc", bool with_memory = true);

}  // namespace browser
