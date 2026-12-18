// SPDX-License-Identifier: GPL-3.0-or-later
#include "flags.hpp"

namespace browser {
namespace {

bool truthy(const std::string &v) { return v == "1" || v == "on" || v == "true" || v == "yes"; }
bool falsy(const std::string &v) { return v == "0" || v == "off" || v == "false" || v == "no"; }

}  // namespace

void Flags::apply(const std::string &spec, std::vector<std::string> *unknown) {
    size_t i = 0;
    while (i < spec.size()) {
        const size_t start = spec.find_first_not_of(", \t\n", i);
        if (start == std::string::npos) break;
        size_t end = spec.find_first_of(", \t\n", start);
        if (end == std::string::npos) end = spec.size();
        i = end;
        const std::string item = spec.substr(start, end - start);
        if (item == "upstream") {
            // Wren's behaviour for everything that has a switch. `eme` is left as it is (see the header).
            send_queue = scroll_cache = scroll_raf = adaptive_tabs = dirty_chrome = engine_wake = overlay = false;  // perf_log is a tool, kept
            render = "quality";
            continue;
        }
        if (item == "default") {
            const bool keep_eme = eme;
            *this = Flags{};
            eme = keep_eme;
            continue;
        }
        const size_t eq = item.find('=');
        const std::string name = item.substr(0, eq);
        const std::string value = eq == std::string::npos ? std::string("1") : item.substr(eq + 1);
        bool *b = name == "send_queue"      ? &send_queue
                  : name == "scroll_cache"  ? &scroll_cache
                  : name == "scroll_raf"    ? &scroll_raf
                  : name == "adaptive_tabs" ? &adaptive_tabs
                  : name == "dirty_chrome"  ? &dirty_chrome
                  : name == "engine_wake"   ? &engine_wake
                  : name == "overlay"       ? &overlay
                  : name == "perf_log"      ? &perf_log
                  : name == "eme"           ? &eme
                                            : nullptr;
        if (b != nullptr && (truthy(value) || falsy(value))) {
            *b = truthy(value);
        } else if (name == "render" && (value == "quality" || value == "balanced" || value == "performance")) {
            render = value;
        } else if (unknown != nullptr) {
            unknown->push_back(item);
        }
    }
}

std::string Flags::describe() const {
    auto b = [](bool v) { return v ? "1" : "0"; };
    return std::string("send_queue=") + b(send_queue) + " scroll_cache=" + b(scroll_cache) + " scroll_raf=" +
           b(scroll_raf) + " adaptive_tabs=" + b(adaptive_tabs) + " dirty_chrome=" + b(dirty_chrome) + " engine_wake=" + b(engine_wake) + " overlay=" +
           b(overlay) + " perf_log=" + b(perf_log) + " eme=" + b(eme) + " render=" + render;
}

}  // namespace browser
