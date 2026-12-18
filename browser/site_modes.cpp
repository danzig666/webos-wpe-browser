// SPDX-License-Identifier: GPL-3.0-or-later
#include "site_modes.hpp"

#include <algorithm>
#include <cctype>

namespace browser {
namespace {

struct Parts {
    std::string scheme, host, rest;  // rest starts with '/', '?', '#' or is empty
};

bool split(const std::string &url, Parts &p) {
    const size_t s = url.find("://");
    if (s == std::string::npos) return false;
    p.scheme = url.substr(0, s);
    std::transform(p.scheme.begin(), p.scheme.end(), p.scheme.begin(), [](unsigned char c) { return std::tolower(c); });
    if (p.scheme != "http" && p.scheme != "https") return false;
    const size_t h = s + 3, e = url.find_first_of("/?#", h);
    std::string authority = url.substr(h, e == std::string::npos ? std::string::npos : e - h);
    if (const size_t at = authority.rfind('@'); at != std::string::npos) authority = authority.substr(at + 1);
    if (const size_t colon = authority.find(':'); colon != std::string::npos) authority = authority.substr(0, colon);
    std::transform(authority.begin(), authority.end(), authority.begin(), [](unsigned char c) { return std::tolower(c); });
    if (authority.empty()) return false;
    p.host = authority;
    p.rest = e == std::string::npos ? std::string() : url.substr(e);
    return true;
}

bool ends_with(const std::string &s, const std::string &suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// host is `domain` or a subdomain of it
bool in_domain(const std::string &host, const std::string &domain) {
    return host == domain || ends_with(host, "." + domain);
}

}  // namespace

const char *speed_mode_name(SpeedMode m) {
    return m == SpeedMode::Lite ? "Lite" : m == SpeedMode::Balanced ? "Balanced" : "Standard";
}

std::string site_key(const std::string &url) {
    Parts p;
    if (!split(url, p)) return {};
    return p.host.rfind("www.", 0) == 0 ? p.host.substr(4) : p.host;
}

SpeedMode SiteModes::mode_for(const std::string &url) const {
    const std::string key = site_key(url);
    if (key.empty()) return global;
    const std::pair<const std::string, SpeedMode> *best = nullptr;
    for (const auto &entry : sites)
        if (in_domain(key, entry.first) && (best == nullptr || entry.first.size() > best->first.size())) best = &entry;
    return best != nullptr ? best->second : global;
}

std::string SiteModes::encode(size_t max_bytes) const {
    std::string out(1, static_cast<char>('0' + static_cast<int>(global)));
    for (const auto &[host, mode] : sites) {
        const std::string line = "\n" + host + "=" + static_cast<char>('0' + static_cast<int>(mode));
        if (out.size() + line.size() > max_bytes) break;  // more sites than fit: the rest follow the global mode
        out += line;
    }
    return out;
}

SiteModes SiteModes::decode(const std::string &text) {
    SiteModes m;
    auto mode = [](char c) { return c == '2' ? SpeedMode::Lite : c == '1' ? SpeedMode::Balanced : SpeedMode::Standard; };
    size_t at = 0;
    bool first = true;
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(at, end - at);
        if (first) {
            if (!line.empty()) m.global = mode(line[0]);
            first = false;
        } else if (const size_t eq = line.rfind('='); eq != std::string::npos && eq > 0 && eq + 1 < line.size()) {
            m.sites[line.substr(0, eq)] = mode(line[eq + 1]);
        }
        at = end + 1;
    }
    return m;
}

const char *site_version_name(SiteVersion v) {
    switch (v) {
    case SiteVersion::Desktop: return "Desktop";
    case SiteVersion::Mobile: return "Mobile";
    case SiteVersion::Tv: return "TV";
    default: return "Default";
    }
}

bool is_tv_app_url(const std::string &url) {
    Parts p;
    if (!split(url, p)) return false;
    if (p.host.rfind("tv.", 0) == 0) return true;
    const std::string path = p.rest.substr(0, p.rest.find_first_of("?#"));
    return path == "/tv" || path.rfind("/tv/", 0) == 0;
}

std::string site_family(const std::string &url) {
    Parts p;
    if (!split(url, p)) return {};
    if (in_domain(p.host, "youtube.com")) return "youtube.com";
    if (in_domain(p.host, "wikipedia.org") && p.host != "wikipedia.org" && p.host != "www.wikipedia.org") return "wikipedia.org";
    return {};
}

std::vector<SiteVersion> site_versions(const std::string &url) {
    Parts p;
    if (!split(url, p)) return {SiteVersion::Default};
    if (in_domain(p.host, "youtube.com")) return {SiteVersion::Default, SiteVersion::Tv, SiteVersion::Desktop, SiteVersion::Mobile};
    if (in_domain(p.host, "wikipedia.org") && p.host != "wikipedia.org" && p.host != "www.wikipedia.org")
        return {SiteVersion::Default, SiteVersion::Desktop, SiteVersion::Mobile};
    return {SiteVersion::Default};
}

std::string site_version_url(const std::string &url, SiteVersion version) {
    Parts p;
    if (version == SiteVersion::Default || !split(url, p)) return {};
    std::string host = p.host, rest = p.rest;
    if (in_domain(p.host, "youtube.com")) {
        // www.youtube.com is the desktop site, m.youtube.com the mobile one, www.youtube.com/tv the TV app.
        const bool tv_path = rest == "/tv" || rest.rfind("/tv/", 0) == 0 || rest.rfind("/tv?", 0) == 0 || rest.rfind("/tv#", 0) == 0;
        if (version == SiteVersion::Tv) {
            if (tv_path) return {};
            return "https://www.youtube.com/tv";
        }
        host = version == SiteVersion::Mobile ? "m.youtube.com" : "www.youtube.com";
        if (tv_path) rest = "/";  // the TV app's own paths mean nothing on the other versions
    } else if (in_domain(p.host, "wikipedia.org") && p.host != "wikipedia.org" && p.host != "www.wikipedia.org") {
        // <language>.wikipedia.org and <language>.m.wikipedia.org carry the same paths.
        const std::string mobile_tail = ".m.wikipedia.org", tail = ".wikipedia.org";
        const bool is_mobile = ends_with(p.host, mobile_tail);
        const std::string lang = p.host.substr(0, p.host.size() - (is_mobile ? mobile_tail.size() : tail.size()));
        if (lang.empty() || lang.find('.') != std::string::npos || version == SiteVersion::Tv) return {};
        host = lang + (version == SiteVersion::Mobile ? mobile_tail : tail);
    } else {
        return {};
    }
    if (host == p.host && rest == p.rest) return {};
    return "https://" + host + rest;
}

}  // namespace browser
