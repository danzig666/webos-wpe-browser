// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV: EngineClient against an engine that stops reading its socket, hangs for good, or dies. The real spawn
// path and socket are used (this binary, started as "wpe-engine", plays the engine). The UI thread must never wait
// for the engine; critical input must arrive complete and in order once it reads again; a hung engine must be
// replaced within a bound, with nothing stale delivered to its successor.
#include "engine_client.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <sys/socket.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;

void require(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error(why);
}

long ms_since(Clock::time_point t) {
    return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count());
}

// WPE_TEST_MODE: "stall:<ms>" reads nothing for <ms>, then logs every packet; "hang" never reads; "die" exits.
int fake_engine() {
    const std::string mode = std::getenv("WPE_TEST_MODE") ? std::getenv("WPE_TEST_MODE") : "stall:0";
    if (mode == "die") return 0;
    if (mode == "hang") {
        ::pause();
        return 0;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(std::atoi(mode.c_str() + 6)));
    std::ofstream out(std::getenv("WPE_TEST_CAPTURE"));
    char packet[WPE_IPC_MAX_PACKET];
    for (;;) {
        const auto size = ::recv(WPE_IPC_ENGINE_FD, packet, sizeof(packet), 0);
        if (size < static_cast<ssize_t>(sizeof(WpeMsgHeader))) return 0;
        WpeMsgHeader h;
        std::memcpy(&h, packet, sizeof(h));
        out << h.type << ' ' << h.tab;
        if (h.type == WPE_APP_POINTER) {
            WpePointer p;
            std::memcpy(&p, packet + sizeof(h), sizeof(p));
            out << ' ' << p.kind << ' ' << p.x;
        } else if (h.type == WPE_APP_KEY) {
            WpeKey k;
            std::memcpy(&k, packet + sizeof(h), sizeof(k));
            out << ' ' << k.down << ' ' << k.keyval;
        } else if (h.type == WPE_APP_SCROLL) {
            WpeScroll s;
            std::memcpy(&s, packet + sizeof(h), sizeof(s));
            out << ' ' << s.delta_y;
        }
        out << std::endl;
        if (h.type == WPE_APP_QUIT) return 0;
    }
}

std::vector<std::vector<long>> read_capture(const std::filesystem::path &file) {
    std::vector<std::vector<long>> rows;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        std::vector<long> row;
        size_t pos = 0;
        while (pos < line.size()) {
            size_t used = 0;
            row.push_back(std::stol(line.substr(pos), &used));
            pos += used;
        }
        rows.push_back(row);
    }
    return rows;
}

struct Fixture {
    std::filesystem::path base, capture;
    browser::EngineLaunch launch;
    Fixture() {
        char pattern[] = "/tmp/swifttv-stall-test-XXXXXX";
        const char *dir = mkdtemp(pattern);
        require(dir != nullptr, "mkdtemp");
        base = dir;
        std::filesystem::create_symlink(std::filesystem::read_symlink("/proc/self/exe"), base / "wpe-engine");
        std::filesystem::create_directories(base / "etc/ssl/certs");
        std::ofstream(base / "etc/ssl/certs/ca-certificates.crt") << "test fixture\n";
        capture = base / "capture";
        setenv("WPE_TEST_CAPTURE", capture.c_str(), 1);
        launch.engine_dir = base;
        launch.runtime_dir = base;
        launch.data_dir = base / "data";
        launch.cache_dir = base / "cache";
    }
    ~Fixture() { std::filesystem::remove_all(base); }
};

// A page load's worth of remote use while the engine reads nothing: pointer wandering, a click, keys, wheel, a tab
// switch. Returns how long the calls took.
long burst(browser::EngineClient &c) {
    const auto t = Clock::now();
    for (int i = 0; i < 3000; ++i) c.pointer(WPE_POINTER_MOVE, 0, i, 5, static_cast<uint32_t>(i));
    c.pointer(WPE_POINTER_DOWN, 1, 2999, 5, 3000);
    c.pointer(WPE_POINTER_UP, 1, 2999, 5, 3001);
    c.key(true, 0xff54, 0, 0);
    c.key(false, 0xff54, 0, 0);
    for (int i = 0; i < 50; ++i) c.scroll(10, 10, 0, 120);
    c.tab_activate(7);
    c.key(true, 0xff0d, 0, 0);
    c.key(false, 0xff0d, 0, 0);
    return ms_since(t);
}

void check_burst_arrived(const std::filesystem::path &capture) {
    const auto rows = read_capture(capture);
    std::vector<std::vector<long>> critical;
    long last_move_x = -1, wheel = 0, moves = 0;
    bool click_seen = false;
    for (const auto &r : rows) {
        if (r[0] == WPE_APP_POINTER && r[2] == WPE_POINTER_MOVE) {
            ++moves;
            if (!click_seen) last_move_x = r[3];
            continue;
        }
        if (r[0] == WPE_APP_SCROLL) {
            wheel += r[2];
            continue;
        }
        if (r[0] == WPE_APP_POINTER && r[2] == WPE_POINTER_DOWN) click_seen = true;
        critical.push_back(r);
    }
    const std::vector<std::vector<long>> expect = {
        {WPE_APP_HELLO, 0},
        {WPE_APP_POINTER, 0, WPE_POINTER_DOWN, 2999},
        {WPE_APP_POINTER, 0, WPE_POINTER_UP, 2999},
        {WPE_APP_KEY, 0, 1, 0xff54},
        {WPE_APP_KEY, 0, 0, 0xff54},
        {WPE_APP_TAB_ACTIVATE, 7},
        {WPE_APP_KEY, 0, 1, 0xff0d},
        {WPE_APP_KEY, 0, 0, 0xff0d},
        {WPE_APP_QUIT, 0},
    };
    require(critical == expect, "critical events complete and in order (" + std::to_string(critical.size()) + " rows)");
    require(last_move_x == 2999, "the click lands where the pointer last was: " + std::to_string(last_move_x));
    require(wheel == 50 * 120, "wheel distance kept: " + std::to_string(wheel));
    std::cout << "  " << moves << " of 3000 moves delivered\n";
}

void stalled_engine_does_not_block_the_ui() {
    Fixture f;
    setenv("WPE_TEST_MODE", "stall:500", 1);
    browser::EngineClient c({});
    std::string error;
    require(c.start(f.launch, error), error);
    const long took = burst(c);
    require(took < 250, "the burst took " + std::to_string(took) + " ms while the engine was stalled");
    require(c.send_backlog() > 0, "the socket filled (the test would prove nothing otherwise)");
    require(c.send_backlog() <= 256, "bounded backlog: " + std::to_string(c.send_backlog()));
    const auto deadline = Clock::now() + std::chrono::seconds(5);
    while (c.send_backlog() > 0 && Clock::now() < deadline) {
        c.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(4));  // the UI loop's frames
    }
    require(c.send_backlog() == 0 && c.running(), "the queue drains once the engine reads again");
    const auto st = c.send_stats();
    c.stop();
    check_burst_arrived(f.capture);
    std::cout << "  queue: burst " << took << " ms, " << st.queued << " queued, " << st.merged_moves << " moves merged, max depth "
              << st.max_depth << ", longest wait " << st.max_wait_ms << " ms\n";
}

// Upstream's send (flag send_queue=0), for the record: the same burst holds the caller until the engine reads.
void upstream_send_blocks_the_ui() {
    Fixture f;
    setenv("WPE_TEST_MODE", "stall:500", 1);
    browser::EngineClient c({});
    c.set_send_queue(false);
    std::string error;
    require(c.start(f.launch, error), error);
    const long took = burst(c);
    const auto sleeps = c.legacy_send_sleeps();
    c.stop();
    require(took >= 300 && sleeps > 0, "expected upstream's path to wait for the engine: " + std::to_string(took) + " ms");
    std::cout << "  upstream path: burst blocked the caller for " << took << " ms (" << sleeps << " sleeps)\n";
}

void hung_engine_is_replaced() {
    Fixture f;
    setenv("WPE_TEST_MODE", "hang", 1);
    std::vector<std::string> exits;
    browser::EngineCallbacks cb;
    cb.exited = [&](const std::string &why) { exits.push_back(why); };
    browser::EngineClient c(cb);
    browser::SendQueue::Limits lim;
    lim.stall_ms = 300;
    c.set_send_limits(lim);
    std::string error;
    require(c.start(f.launch, error), error);
    for (int i = 0; i < 100000 && c.send_backlog() == 0; ++i) c.key(true, 0xff54, 0, 0);  // fill the socket
    require(c.send_backlog() > 0, "socket never filled");
    c.pointer(WPE_POINTER_DOWN, 1, 1, 1, 1);  // a held button that must not survive the restart
    const auto t = Clock::now();
    while (exits.empty() && ms_since(t) < 3000) {
        c.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    require(exits.size() == 1 && exits[0] == "stopped responding", "the hung engine is reported once");
    require(ms_since(t) < 1500, "recovery is bounded: " + std::to_string(ms_since(t)) + " ms");
    require(!c.running() && c.send_backlog() == 0, "stale input is gone");
    c.key(true, 1, 0, 0);  // into the void while no engine runs: must not queue for the next one
    // The restart (browser/main.cpp does this from `exited`).
    setenv("WPE_TEST_MODE", "stall:0", 1);
    require(c.start(f.launch, error), error);
    c.pointer(WPE_POINTER_MOVE, 0, 42, 0, 2);
    c.pointer(WPE_POINTER_MOVE, 0, 43, 0, 3);
    c.stop();
    const auto rows = read_capture(f.capture);
    const std::vector<std::vector<long>> expect = {{WPE_APP_HELLO, 0},
                                                   {WPE_APP_POINTER, 0, WPE_POINTER_MOVE, 42},
                                                   {WPE_APP_POINTER, 0, WPE_POINTER_MOVE, 43},
                                                   {WPE_APP_QUIT, 0}};
    require(rows == expect, "the new engine sees only new input (" + std::to_string(rows.size()) + " rows)");
    c.poll();
    require(exits.size() == 1, "no second exit report");
}

void dead_engine_is_noticed() {
    Fixture f;
    setenv("WPE_TEST_MODE", "die", 1);
    int exits = 0;
    browser::EngineCallbacks cb;
    cb.exited = [&](const std::string &) { ++exits; };
    browser::EngineClient c(cb);
    std::string error;
    require(c.start(f.launch, error), error);
    const auto t = Clock::now();
    while (exits == 0 && ms_since(t) < 3000) {
        c.key(true, 0xff54, 0, 0);
        c.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(exits == 1 && !c.running() && c.send_backlog() == 0, "peer death ends the connection cleanly");
    for (int i = 0; i < 1000; ++i) c.key(true, 0xff54, 0, 0);
    require(c.send_backlog() == 0, "nothing queues without an engine");
}

}  // namespace

int main(int, char **argv) {
    if (std::filesystem::path(argv[0]).filename() == "wpe-engine") return fake_engine();
    const std::pair<const char *, void (*)()> tests[] = {
        {"stalled_engine_does_not_block_the_ui", stalled_engine_does_not_block_the_ui},
        {"upstream_send_blocks_the_ui", upstream_send_blocks_the_ui},
        {"hung_engine_is_replaced", hung_engine_is_replaced},
        {"dead_engine_is_noticed", dead_engine_is_noticed},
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
