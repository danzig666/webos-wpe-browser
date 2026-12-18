// SPDX-License-Identifier: GPL-3.0-or-later
#include "perf_stats.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#include <dirent.h>

namespace browser {

void FrameTimes::add(double ms) {
    if (ms < 0) return;
    if (ring_.size() < capacity_) {
        ring_.push_back(ms);
    } else {
        ring_[next_] = ms;
        next_ = (next_ + 1) % capacity_;
    }
}

void FrameTimes::clear() {
    ring_.clear();
    next_ = 0;
}

FrameTimes::Summary FrameTimes::summary() const {
    Summary s;
    s.samples = ring_.size();
    if (ring_.empty()) return s;
    std::vector<double> v = ring_;
    std::sort(v.begin(), v.end());
    // Nearest rank: the smallest value with at least p of the samples at or below it.
    auto pct = [&](double p) {
        const size_t rank = static_cast<size_t>(p * static_cast<double>(v.size()) + 0.999999);
        return v[std::min(v.size() - 1, rank == 0 ? 0 : rank - 1)];
    };
    s.median_ms = pct(0.50);
    s.p95_ms = pct(0.95);
    s.p99_ms = pct(0.99);
    s.max_ms = v.back();
    double total = 0;
    for (double d : v) {
        total += d;
        if (d > 33.4) ++s.over_33ms;
        if (d > 100.0) ++s.over_100ms;
    }
    s.fps = total > 0 ? 1000.0 * static_cast<double>(v.size()) / total : 0;
    return s;
}

uint64_t TreeSample::role_kb(const std::string &role) const {
    uint64_t kb = 0;
    for (const auto &p : processes)
        if (p.role == role) kb += p.mem_kb;
    return kb;
}

uint64_t TreeSample::role_ticks(const std::string &role) const {
    uint64_t t = 0;
    for (const auto &p : processes)
        if (p.role == role) t += p.cpu_ticks;
    return t;
}

bool parse_proc_stat(const std::string &text, ProcessSample &out) {
    // "pid (comm) state ppid ... utime(14) stime(15) ...": comm ends at the LAST ')'.
    const size_t open = text.find('('), close = text.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close < open) return false;
    out.pid = std::atoi(text.c_str());
    out.name = text.substr(open + 1, close - open - 1);
    std::istringstream rest(text.substr(close + 1));
    std::string field;
    std::vector<std::string> f;
    while (rest >> field) f.push_back(field);
    // f[0] = state (field 3), f[1] = ppid (4), f[11] = utime (14), f[12] = stime (15)
    if (f.size() < 13 || out.pid <= 0) return false;
    out.ppid = std::atoi(f[1].c_str());
    out.cpu_ticks = std::strtoull(f[11].c_str(), nullptr, 10) + std::strtoull(f[12].c_str(), nullptr, 10);
    return true;
}

long long parse_smaps_kb(const std::string &text, const char *key) {
    const std::string k = key;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        if (text.compare(at, k.size(), k) == 0) {
            const char *p = text.c_str() + at + k.size();
            char *stop = nullptr;
            const long long v = std::strtoll(p, &stop, 10);
            return stop == p ? -1 : v;
        }
        at = end + 1;
    }
    return -1;
}

namespace {

std::string slurp(const std::string &path) {
    std::ifstream in(path);
    if (!in) return {};
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

std::string role_of(const ProcessSample &p, int root_pid, int engine_pid) {
    if (p.pid == root_pid) return "ui";
    if (p.pid == engine_pid) return "engine";
    // comm is cut at 15 characters: "WPENetworkProce".
    if (p.name.rfind("WPEWebProc", 0) == 0) return "web";
    if (p.name.rfind("WPENetworkProc", 0) == 0) return "network";
    return "other";
}

}  // namespace

TreeSample sample_process_tree(int root_pid, const std::string &proc_root, bool with_memory) {
    TreeSample out;
    std::map<int, ProcessSample> all;
    if (DIR *d = ::opendir(proc_root.c_str())) {
        while (const dirent *e = ::readdir(d)) {
            const int pid = std::atoi(e->d_name);
            if (pid <= 0) continue;
            ProcessSample p;
            if (parse_proc_stat(slurp(proc_root + "/" + e->d_name + "/stat"), p)) all[p.pid] = p;
        }
        ::closedir(d);
    }
    if (all.find(root_pid) == all.end()) return out;
    // Descendants of the root, breadth first (the table is small: a TV has a few hundred processes).
    std::vector<int> queue{root_pid};
    int engine_pid = 0;
    for (size_t i = 0; i < queue.size(); ++i) {
        for (const auto &[pid, p] : all) {
            if (p.ppid != queue[i] || std::find(queue.begin(), queue.end(), pid) != queue.end()) continue;
            queue.push_back(pid);
            if (queue[i] == root_pid && p.name.rfind("wpe-engine", 0) == 0) engine_pid = pid;
        }
    }
    for (int pid : queue) {
        ProcessSample p = all[pid];
        p.role = role_of(p, root_pid, engine_pid);
        if (!with_memory) {
            out.processes.push_back(p);
            continue;
        }
        const std::string dir = proc_root + "/" + std::to_string(pid);
        long long kb = parse_smaps_kb(slurp(dir + "/smaps_rollup"));
        p.pss = kb >= 0;
        if (kb < 0) {
            // No smaps_rollup (old kernel) or not readable: VmRSS from status, labelled as such.
            kb = parse_smaps_kb(slurp(dir + "/status"), "VmRSS:");
            out.pss = false;
        }
        p.mem_kb = kb > 0 ? static_cast<uint64_t>(kb) : 0;
        out.total_kb += p.mem_kb;
        out.processes.push_back(p);
    }
    return out;
}

}  // namespace browser
