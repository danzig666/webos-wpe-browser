// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV: frame-time percentiles and the process-tree sampler, against a fake /proc.
#include "perf_stats.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#include <unistd.h>

namespace {

void require(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error(why);
}

void frame_percentiles() {
    browser::FrameTimes f(1000);
    require(f.summary().samples == 0 && f.summary().fps == 0, "empty");
    for (int i = 0; i < 97; ++i) f.add(16.0);
    f.add(40.0);
    f.add(50.0);
    f.add(250.0);
    const auto s = f.summary();
    require(s.samples == 100 && s.median_ms == 16.0, "median");
    require(s.p95_ms == 16.0 && s.p99_ms == 50.0 && s.max_ms == 250.0, "p95 " + std::to_string(s.p95_ms) + " p99 " + std::to_string(s.p99_ms));
    require(s.over_33ms == 3 && s.over_100ms == 1, "missed-frame counts");
    require(s.fps > 52 && s.fps < 54, "fps from total time: " + std::to_string(s.fps));
    browser::FrameTimes ring(10);
    for (int i = 0; i < 100; ++i) ring.add(i < 90 ? 100.0 : 10.0);
    require(ring.summary().samples == 10 && ring.summary().max_ms == 10.0, "the ring keeps only the newest samples");
}

void stat_parsing() {
    browser::ProcessSample p;
    require(browser::parse_proc_stat("4321 (WPEWebProcess) S 4000 4321 4321 0 -1 4194560 100 0 0 0 150 50 0 0 20 0 9 0 100 1 2", p), "plain");
    require(p.pid == 4321 && p.ppid == 4000 && p.name == "WPEWebProcess" && p.cpu_ticks == 200, "fields");
    require(browser::parse_proc_stat("7 (a b) c)) R 1 7 7 0 -1 0 0 0 0 0 3 4 0 0 20 0 1 0 5 1 2", p), "comm with spaces and parentheses");
    require(p.name == "a b) c)" && p.ppid == 1 && p.cpu_ticks == 7, "comm ends at the last parenthesis");
    require(!browser::parse_proc_stat("garbage", p) && !browser::parse_proc_stat("1 (x) S 0", p), "malformed");
    require(browser::parse_smaps_kb("Rss:  900 kB\nPss:   512 kB\nPss_Anon: 1 kB\n") == 512, "Pss");
    require(browser::parse_smaps_kb("Rss: 1 kB\n") == -1, "no Pss");
    require(browser::parse_smaps_kb("Name: x\nVmRSS:\t  2048 kB\n", "VmRSS:") == 2048, "VmRSS");
}

void process_tree() {
    char pattern[] = "/tmp/swifttv-proc-XXXXXX";
    const std::filesystem::path root = mkdtemp(pattern);
    auto proc = [&](int pid, const std::string &comm, int ppid, int utime, int stime, int pss_kb, int rss_kb) {
        std::filesystem::create_directories(root / std::to_string(pid));
        std::ofstream(root / std::to_string(pid) / "stat")
            << pid << " (" << comm << ") S " << ppid << " 1 1 0 -1 0 0 0 0 0 " << utime << ' ' << stime << " 0 0 20 0 1 0 5 1 2\n";
        if (pss_kb >= 0) std::ofstream(root / std::to_string(pid) / "smaps_rollup") << "Rss: " << rss_kb << " kB\nPss: " << pss_kb << " kB\n";
        std::ofstream(root / std::to_string(pid) / "status") << "Name:\t" << comm << "\nVmRSS:\t" << rss_kb << " kB\n";
    };
    proc(1, "init", 0, 1, 1, 100, 100);
    proc(100, "wpebrowser", 1, 10, 5, 40000, 60000);
    proc(110, "wpe-engine", 100, 20, 5, 30000, 50000);
    proc(120, "WPEWebProcess", 110, 300, 100, 150000, 200000);
    proc(121, "WPEWebProcess", 110, 30, 10, 50000, 90000);
    proc(130, "WPENetworkProce", 110, 8, 2, 20000, 40000);
    proc(140, "sh", 120, 1, 0, 300, 600);
    // Someone else's browser on the same TV: its processes have the same names and must not be counted.
    proc(500, "wpebrowser", 1, 999, 999, 99999, 99999);
    proc(510, "wpe-engine", 500, 999, 999, 99999, 99999);
    proc(520, "WPEWebProcess", 510, 999, 999, 99999, 99999);
    std::filesystem::create_directories(root / "self");
    std::ofstream(root / "meminfo") << "x\n";

    auto t = browser::sample_process_tree(100, root.string());
    require(t.processes.size() == 6, "our six processes, not the other app's: " + std::to_string(t.processes.size()));
    require(t.pss && t.total_kb == 40000 + 30000 + 150000 + 50000 + 20000 + 300, "summed PSS: " + std::to_string(t.total_kb));
    require(t.role_kb("ui") == 40000 && t.role_kb("engine") == 30000 && t.role_kb("web") == 200000 && t.role_kb("network") == 20000 &&
                t.role_kb("other") == 300, "roles");
    require(t.role_ticks("web") == 440 && t.role_ticks("ui") == 15, "cpu ticks per role");
    // One process without smaps_rollup: RSS is used for it and the total is marked as not pure PSS.
    std::filesystem::remove(root / "121" / "smaps_rollup");
    t = browser::sample_process_tree(100, root.string());
    require(!t.pss && t.role_kb("web") == 150000 + 90000, "RSS fallback is labelled");
    require(browser::sample_process_tree(4242, root.string()).processes.empty(), "unknown root");
    const auto cheap = browser::sample_process_tree(100, root.string(), false);
    require(cheap.processes.size() == 6 && cheap.total_kb == 0 && cheap.role_ticks("web") == 440, "without memory: ticks only");
    std::filesystem::remove_all(root);
    // The real /proc: this test process itself.
    const auto self = browser::sample_process_tree(static_cast<int>(::getpid()));
    require(!self.processes.empty() && self.processes[0].role == "ui" && self.total_kb > 0, "real /proc works");
}

}  // namespace

int main() {
    const std::pair<const char *, void (*)()> tests[] = {
        {"frame_percentiles", frame_percentiles}, {"stat_parsing", stat_parsing}, {"process_tree", process_tree}};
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
