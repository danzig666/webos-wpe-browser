// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV: speed presets per site and site versions (site_modes.hpp).
#include "site_modes.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

using namespace browser;

namespace {

void require(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error(why);
}

void keys() {
    require(site_key("https://www.Example.com:8443/a?b#c") == "example.com", "www, case and port");
    require(site_key("http://user:pw@sub.example.co.uk") == "sub.example.co.uk", "credentials are not the host");
    require(site_key("about:blank").empty() && site_key("file:///x").empty() && site_key("example.com").empty() && site_key("").empty(), "only http(s)");
    require(site_key("https://") .empty(), "no host");
}

void modes() {
    SiteModes m;
    require(m.mode_for("https://news.example/") == SpeedMode::Standard, "default is Standard");
    m.global = SpeedMode::Balanced;
    m.sites["example.com"] = SpeedMode::Lite;
    m.sites["maps.example.com"] = SpeedMode::Standard;
    require(m.mode_for("https://other.test/") == SpeedMode::Balanced, "global");
    require(m.mode_for("https://www.example.com/x") == SpeedMode::Lite, "site");
    require(m.mode_for("https://shop.example.com/") == SpeedMode::Lite, "subdomains follow their site");
    require(m.mode_for("https://maps.example.com/") == SpeedMode::Standard, "the most specific entry wins (an exception inside a site)");
    require(m.mode_for("https://notexample.com/") == SpeedMode::Balanced, "a suffix that is not a subdomain does not match");
    require(m.mode_for("about:blank") == SpeedMode::Balanced, "non-web pages follow the global mode");
    require(m.has_override("https://example.com/") && !m.has_override("https://shop.example.com/"), "override rows are exact");
    const SiteModes back = SiteModes::decode(m.encode(4096));
    require(back.global == m.global && back.sites == m.sites, "wire text round trip: " + m.encode(4096));
    require(SiteModes::decode("").global == SpeedMode::Standard && SiteModes::decode("9\n=1\nx=\n=\ny").sites.empty(), "garbage decodes to nothing");
    // More sites than fit in a packet: a prefix is sent, never a broken line.
    SiteModes big;
    for (int i = 0; i < 500; ++i) big.sites["site" + std::to_string(i) + ".example"] = SpeedMode::Lite;
    const std::string wire = big.encode(2000);
    require(wire.size() <= 2000 && wire.back() == '2', "bounded, ends on a whole entry");
    require(!SiteModes::decode(wire).sites.empty() && SiteModes::decode(wire).sites.size() < 500, "prefix");
    m.reset();
    require(m.global == SpeedMode::Standard && m.sites.empty(), "reset");
}

void versions() {
    using V = SiteVersion;
    require(site_versions("https://example.com/").size() == 1, "unknown sites have no versions to choose");
    require(is_tv_app_url("https://www.youtube.com/tv#/watch?v=x") && is_tv_app_url("https://www.youtube.com/tv/") &&
                is_tv_app_url("https://tv.example.com/") && !is_tv_app_url("https://www.youtube.com/tvshows") &&
                !is_tv_app_url("https://www.youtube.com/watch?v=x") && !is_tv_app_url("about:blank"), "TV apps");
    require(site_family("https://m.youtube.com/x") == "youtube.com" && site_family("https://de.m.wikipedia.org/") == "wikipedia.org" &&
                site_family("https://example.com/").empty() && site_family("https://www.wikipedia.org/").empty(), "families");
    require(site_versions("https://en.wikipedia.org/wiki/Wren").size() == 3 && site_versions("https://www.youtube.com/").size() == 4, "known sites");
    require(site_version_url("https://en.wikipedia.org/wiki/Wren?x=1#top", V::Mobile) == "https://en.m.wikipedia.org/wiki/Wren?x=1#top", "wikipedia mobile");
    require(site_version_url("https://hu.m.wikipedia.org/wiki/X", V::Desktop) == "https://hu.wikipedia.org/wiki/X", "wikipedia desktop");
    require(site_version_url("https://en.wikipedia.org/wiki/Wren", V::Desktop).empty(), "already there: nothing to do");
    require(site_version_url("https://en.m.wikipedia.org/wiki/Wren", V::Mobile).empty(), "already there (mobile)");
    require(site_version_url("https://en.wikipedia.org/", V::Tv).empty(), "no TV version of Wikipedia");
    require(site_version_url("https://www.wikipedia.org/", V::Mobile).empty(), "the portal has no language to keep");
    require(site_version_url("https://www.youtube.com/watch?v=abc", V::Tv) == "https://www.youtube.com/tv", "youtube TV app");
    require(site_version_url("https://www.youtube.com/tv#/browse", V::Tv).empty(), "already the TV app");
    require(site_version_url("https://www.youtube.com/tv#/browse", V::Desktop) == "https://www.youtube.com/", "TV paths are dropped on other versions");
    require(site_version_url("https://www.youtube.com/watch?v=abc", V::Mobile) == "https://m.youtube.com/watch?v=abc", "youtube mobile");
    require(site_version_url("http://m.youtube.com/watch?v=abc", V::Desktop) == "https://www.youtube.com/watch?v=abc", "youtube desktop, https");
    require(site_version_url("https://notyoutube.com/", V::Tv).empty() && site_version_url("https://evil.example/?u=youtube.com", V::Tv).empty(), "host match is exact");
    require(site_version_url("https://youtube.com.evil.example/", V::Desktop).empty(), "a look-alike host is not the site");
    require(site_version_url("ftp://en.wikipedia.org/", V::Mobile).empty() && site_version_url("", V::Mobile).empty(), "only http(s)");
    // Applying a version to its own result changes nothing: no loop.
    for (const char *u : {"https://en.wikipedia.org/wiki/Wren", "https://www.youtube.com/watch?v=abc", "https://m.youtube.com/"})
        for (V v : {V::Desktop, V::Mobile, V::Tv}) {
            const std::string once = site_version_url(u, v);
            if (!once.empty()) require(site_version_url(once, v).empty(), std::string("idempotent: ") + u);
        }
}

}  // namespace

int main() {
    const std::pair<const char *, void (*)()> tests[] = {{"keys", keys}, {"modes", modes}, {"versions", versions}};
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
