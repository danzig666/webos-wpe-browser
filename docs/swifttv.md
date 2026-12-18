# SwiftTV

A performance-focused fork of [Wren](https://github.com/sostk/webos-wpe-browser) (base commit `742fc14`, Wren 0.3.4)
for an LG OLED C3. Same architecture as Wren: the native C++ UI, WPE WebKit 2.50 with the softfp JIT, direct GPU
presentation with the shared-memory fallback, the ad blocker and LG's hardware media pipeline. No UI rewrite: the
app looks like Wren.

The current state, what is verified where, and the next step are in [STATUS.md](../STATUS.md). The summary of the
work is in [swifttv-report.md](swifttv-report.md).

## What differs from Wren

| Area | Wren | SwiftTV |
|---|---|---|
| App id, name | `org.sostk.wpebrowser`, Wren | `org.swifttv.c3`, SwiftTV. Installs next to Wren; shares no profile, runtime folder or update feed |
| Sending input to the engine | retried with 1 ms sleeps on the UI thread, without limit | sent at once, else queued (bounded), never sleeps; a hung engine is replaced after 15 s |
| Arrow keys on pages that scroll a container | up to 5000 elements inspected on every key | scroll target remembered; one search per document or miss |
| Live tabs | fixed 4 | 4/3/2/1 from `MemAvailable`; tabs with media, unsaved input or popups are never discarded |
| Toolbar refresh | all tab widgets rebuilt on every engine event | one refresh per frame; widgets rebuilt only when they changed |
| Engine messages while the UI idles | picked up at the next 100 ms probe | the loop is woken at once |
| Widevine | on | **off**; `eme=1` turns it on (see below) |
| Page speed | - | Settings > Speed: Standard / Balanced / Lite, per site, site versions |
| Diagnostics | page timing in the engine log | plus an optional overlay and a `perf` log line |
| Render size (experimental) | full resolution in direct mode | `render=balanced` / `performance` |

## Feature flags

Every behaviour change has a switch. Give them as a comma-separated list in the launch parameter `swiftFlags`, or in
the environment variable `SWIFTTV_FLAGS` for host runs:

```sh
ares-launch -d <device> org.swifttv.c3 -p '{"swiftFlags":"upstream"}'             # everything as in Wren
ares-launch -d <device> org.swifttv.c3 -p '{"swiftFlags":"upstream,send_queue=1"}' # Wren plus one change
```

| Flag | Default | What it does | To get Wren's behaviour |
|---|---|---|---|
| `send_queue` | 1 | P1: bounded non-blocking send queue to the engine | `send_queue=0` |
| `scroll_cache` | 1 | P2: remembered scroll target, one cancellable check sequence | `scroll_cache=0` |
| `scroll_raf` | 0 | P2 experiment: check two frames after the key instead of after 120 ms | already off |
| `adaptive_tabs` | 1 | P3: live-view budget from memory, protected tabs | `adaptive_tabs=0` (fixed 4, only the shown tab spared) |
| `dirty_chrome` | 1 | P4: one toolbar refresh per frame, change-driven; debounced icon lookups | `dirty_chrome=0` |
| `engine_wake` | 1 | P4: wake the idle UI loop when the engine's socket has news | `engine_wake=0` |
| `render` | `quality` | P6 experiment: `balanced` (device scale 1.25), `performance` (1.0) | `render=quality` |
| `overlay` | 0 | diagnostics overlay, bottom left | already off |
| `perf_log` | 0 | a `perf key=value ...` log line every 2 s | already off |
| `eme` | 0 | Widevine through the TV's own CDM | `eme=1` (not part of any preset) |

Presets: `upstream` switches every change off (not `eme`, not `perf_log`); `default` restores the defaults. Later
items win. Unknown names are logged and ignored. The flags in effect are logged at start
(`SwiftTV 0.1.0 (Wren 0.3.4 base), flags: ...`).

Page speed presets and site choices are ordinary settings (Settings > Speed), stored in the profile; "Reset speed
settings" there returns to Standard everywhere.

Tunables that are code constants for now: the tab policy's thresholds and timings (`TabPolicyConfig` in
`browser/tab_policy.hpp`, including inactivity expiry and background trimming, both off), the send queue's limits
(`SendQueue::Limits`), the scroll check interval (`kCheckMs` in `engine/src/scroll_script.h`).

### Widevine is off by default

With `eme=0` pages see no Encrypted Media API, and `libocdm` refuses to open the TV's CDM
(`libwidevine_ce_cdm_shared.so` is never loaded or called). What stops working: every service that needs DRM
(Netflix, Disney+, Prime Video, DRM-protected live TV and rentals). What keeps working: clear video and audio
(YouTube, news clips, MSE/DASH/HLS without DRM), on LG's hardware decoder as before. `eme=1` restores Wren's
behaviour, with Wren's caveats (software security level; use of the TV's CDM outside its terms).

### Page speed presets: what they do and do not do

| Preset | Effect |
|---|---|
| Standard | nothing (Wren's behaviour) |
| Balanced | media does not start by itself (WebKit's per-navigation autoplay policy); media you start plays |
| Lite | Balanced, plus a two-rule user style sheet: no backdrop blur, no forced smooth scrolling |

Not offered, because WPE WebKit 2.50's API has no supported switch and doing it with scripts or blanket CSS would
break pages: lazy loading of other sites' images and frames, pausing animated images, a reduced-motion preference,
blocking web fonts (icon fonts would go too), blocking third-party frames (maps, logins and payments live there).
The ad and tracker blocker (EasyList, EasyPrivacy, with a per-site allowlist) is unchanged and independent of the
preset. Presets reduce what a page does; they do not make the same page faster, and a "site version" is a
different page: neither is a like-for-like speed comparison.

## Building

Needs Linux (or WSL 2 with the checkout on its own filesystem, not `/mnt/c`), Docker, about 30 GB of disk, and the
webOS NDK. `third_party/patches/apply-kit-patches.sh` is **not** needed: the pinned kit already contains the patches.

```sh
git submodule update --init
docker build -t webos-browser-build:1 docker/

# Engine, first time (hours; detached). WPEB_NO_LLVM=1 skips two LLVM builds; the default package is the same.
WPEB_NO_LLVM=1 bash tools/bootstrap-engine.sh start
bash tools/bootstrap-engine.sh status            # "exit=0" in ~/webos-browser-build/br-jit.status = finished

# If staging stopped for missing legal-info (after WebKit compiled), make it and stage again:
docker/run.sh 'make -C /build/buildroot O=/build/br-out BR2_EXTERNAL=/src/buildroot-external WPEB_SOFTFP_JIT=y legal-info'
docker/run.sh 'OUT=/src/build/engine-stage-jit/engine ENGINE_BUILD=/build/engine-build sh /src/tools/stage-engine.sh'

# After a change in engine/src or common/: only the wrapper is rebuilt and restaged (minutes)
docker/run.sh 'OUT=/src/build/engine-stage-jit/engine ENGINE_BUILD=/build/engine-build sh /src/tools/stage-engine.sh'

# Tests that need no TV, then the package
bash tools/swifttv/test-host.sh
bash tools/swifttv/package.sh                    # browser/build/webos-release/dist/org.swifttv.c3_0.1.0_arm.ipk
bash tools/swifttv/package.sh --ui-only          # UI without an engine, for UI work only
```

`package.sh` fails when no engine is staged, verifies the IPK (`verify-ipk.py`) and writes
`<ipk>.manifest.txt` and `<ipk>.sha256`. The engine's loader path is compiled in for the app id
(`/tmp/org.swifttv.c3/ld-linux.so.3`); a different id (`SWIFTTV_APPID=...` for both `stage-engine.sh` and
`package.sh`) needs the engine staged again.

## Installing, launching, logs, removing

Nothing here is run by the build. Use the exact file name, never a wildcard, and name the device.

With LG Developer Mode (no root; `ares-*` from the webOS CLI):

```sh
ares-install -d <device> browser/build/webos-release/dist/org.swifttv.c3_0.1.0_arm.ipk
ares-launch  -d <device> org.swifttv.c3
ares-launch  -d <device> org.swifttv.c3 -p '{"target":"https://en.wikipedia.org/","swiftFlags":"overlay=1"}'
ares-shell   -d <device> -r 'tail -n 50 /tmp/org.swifttv.c3/events.log /tmp/org.swifttv.c3/engine.log'
ares-launch  -d <device> --close org.swifttv.c3
```

Over SSH (rooted TV), the same through the TV's own services:

```sh
ssh <tv> 'mkdir -p /tmp/org.swifttv.c3'
scp browser/build/webos-release/dist/org.swifttv.c3_0.1.0_arm.ipk <tv>:/tmp/org.swifttv.c3/
ssh <tv> "luna-send -w 60000 -i luna://com.webos.appInstallService/dev/install '{\"id\":\"com.ares.defaultName\",\"ipkUrl\":\"/tmp/org.swifttv.c3/org.swifttv.c3_0.1.0_arm.ipk\",\"subscribe\":true}'"
ssh <tv> "luna-send -n 1 luna://com.webos.applicationManager/launch '{\"id\":\"org.swifttv.c3\"}'"
```

Wait for `"state":"installed"`. (`Installed-Size` is written in KiB by the kit; a package of the same kit with a KiB
figure is installed on the target TV, so that unit is accepted there.)

Rollback removes only SwiftTV:

```sh
ares-install -d <device> --remove org.swifttv.c3
# or: ssh <tv> "luna-send -w 60000 -i luna://com.webos.appInstallService/dev/remove '{\"id\":\"org.swifttv.c3\",\"subscribe\":true}'"
```

Removing the app can remove its profile: bookmarks, history, settings, cookies and site data live in
`<the TV's app data folder>/org.swifttv.c3.data`. Wren's own package and profile are never touched; SwiftTV does not
read or copy them.

Logs are in `/tmp/org.swifttv.c3/` (cleared when the TV restarts): `events.log` (the UI; `perf` lines with
`perf_log=1`), `engine.log` (page timing, `scroll-fallback` counters with
`{"wpebEnv":{"WPE_BROWSER_DEBUG_SCROLL":"1"}}`), `engine.prev.log`. Settings > Help and feedback > Save logs to USB
writes them without address queries.

## Measuring

```sh
# One run: live sites, local fixtures and idle, three times each
TV_SSH=root@<tv> TV_SSH_KEY=<key file> bash tools/perf-bench/run.sh mylabel 3
ARES_DEVICE=<device> bash tools/perf-bench/run.sh mylabel 3          # the same with the webOS CLI

# Upstream behaviour against SwiftTV's defaults, same build, alternating order, 10 rounds
TV_SSH=root@<tv> bash tools/perf-bench/ab.sh 10
python3 tools/perf-bench/report.py --a 'build/perf-bench/upstream-r*.tsv' --b 'build/perf-bench/swifttv-r*.tsv'

# More scenarios
SCENARIOS="tabs" TABS="1 2 4 8" bash tools/perf-bench/run.sh tabs 1
SCENARIOS="soak" SOAK_MIN=30 bash tools/perf-bench/run.sh soak 1
SCENARIOS="manual" bash tools/perf-bench/run.sh keys 1               # asks you to hold keys on the remote
DRY_RUN=1 TV_SSH=x bash tools/perf-bench/run.sh try 1                # prints what it would do; needs no TV
```

Where to run it: anywhere with `bash`, `ssh`/`scp` (or the webOS CLI) and this checkout. On the development PC
that is Git Bash on Windows, where the SSH key is; the test server `build/minihttpd` (a static ARM binary) is built
once in WSL with the NDK and copied to `build/` on both sides. `node tools/perf-bench/selftest.mjs` checks the
fixtures in a desktop browser first.

The runner starts and closes only the app named by `APP_ID`, works in its own `/tmp/swifttv-bench.<n>` folder on the
TV and removes only that. It never clears a profile, so every run is a fresh process with the cache as it is; a truly
cold cache only exists right after installation. What each number is, and is not, is written into the report: page
numbers are JavaScript clocks, "UI loop" numbers are the UI process's loop, and neither is what the panel physically
shows. Fixtures are described in [tools/perf-bench/fixtures/README.md](../tools/perf-bench/fixtures/README.md).

## Following upstream

```sh
git fetch upstream main --tags
git log --oneline swifttv/c3..upstream/main        # what is new
git rebase upstream/main                           # or merge; then: git submodule update --init
bash tools/swifttv/test-host.sh
```

SwiftTV's changes are concentrated in new files (`browser/send_queue.*`, `flags.*`, `tab_policy.*`, `perf_stats.*`,
`socket_watcher.*`, `site_modes.*`, `engine/src/scroll_script.h`, `tools/swifttv/`, `tools/perf-bench/`); the edits
to upstream files are in `browser/main.cpp`, `browser/engine_client.*`, `engine/src/main.cpp`, `common/wpe_ipc.h`
and the build files. An upstream change of the IPC (`WPE_IPC_VERSION`) needs SwiftTV's additions renumbered after it.

## Licence

GPL-3.0-or-later, as Wren. Upstream's authorship, notices and third-party manifests are unchanged; the package
bundles the same licence files (`licenses/`, `engine/licenses/` with `manifest.csv`).
