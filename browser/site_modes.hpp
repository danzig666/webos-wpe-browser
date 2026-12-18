// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV P5: page speed presets (Standard, Balanced, Lite), per-site overrides, and site versions.
//
// A preset only switches things WebKit supports natively and that a reload undoes:
//   Standard  as upstream Wren.
//   Balanced  media does not start by itself (WebKit's per-navigation autoplay policy "deny"); media the user
//             starts plays as usual.
//   Lite      Balanced, plus a two-rule user style sheet that turns off backdrop blur (very expensive with CPU
//             painting) and forced smooth scrolling.
// The ad and tracker blocker is separate and unchanged (EasyList/EasyPrivacy, on by default, per-site allowlist).
// Not offered, because WPE WebKit 2.50 has no supported switch and a script or blanket CSS would break pages:
// lazy-loading other sites' images and frames, pausing animated images, a reduced-motion preference, blocking web
// fonts (icon fonts would go with them). docs/swifttv.md lists them.
//
// Site versions: for the few sites with a documented address per version, the user can choose which one a typed
// or opened address goes to. Only the address is rewritten, once, when the user navigates; the user agent is never
// changed, and what the site redirects to afterwards is left alone (so there is no loop to get into).
// This file has no dependencies beyond the standard library (tests: browser/tests/site_modes.cpp).
#pragma once

#include <map>
#include <string>
#include <vector>

namespace browser {

enum class SpeedMode { Standard = 0, Balanced = 1, Lite = 2 };
const char *speed_mode_name(SpeedMode m);

// "example.com" for "https://www.Example.com:8443/x": lower case, without "www." and the port. "" unless http(s).
std::string site_key(const std::string &url);

struct SiteModes {
    SpeedMode global = SpeedMode::Standard;
    std::map<std::string, SpeedMode> sites;  // site_key -> mode; applies to the site's subdomains too

    // The mode for a page: the longest matching site entry, else the global mode.
    SpeedMode mode_for(const std::string &url) const;
    // Whether this exact site has its own entry (for the settings row).
    bool has_override(const std::string &url) const { return sites.count(site_key(url)) != 0; }
    void reset() {
        global = SpeedMode::Standard;
        sites.clear();
    }
    // For the engine (WPE_APP_SET_SITE_MODES): "<global>\n<host>=<mode>\n...", digits 0..2, at most max_bytes.
    std::string encode(size_t max_bytes) const;
    static SiteModes decode(const std::string &text);
};

enum class SiteVersion { Default = 0, Desktop = 1, Mobile = 2, Tv = 3 };
const char *site_version_name(SiteVersion v);
// A site's TV version (a /tv path or a tv. host, the same rule as the UI's): made for a remote, it starts its
// own playback, so the autoplay restriction of Balanced and Lite is not applied to it.
bool is_tv_app_url(const std::string &url);
// The site family that has versions ("youtube.com", "wikipedia.org"), or "" (the key a version choice is kept under).
std::string site_family(const std::string &url);
// The versions a site is known to have at documented addresses (always starts with Default), or just {Default}.
std::vector<SiteVersion> site_versions(const std::string &url);
// The address of `version` of this page, or "" when the site has no such version or the URL is already there.
std::string site_version_url(const std::string &url, SiteVersion version);

}  // namespace browser
