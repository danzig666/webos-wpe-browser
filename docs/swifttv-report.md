# SwiftTV: report on the first work session (2026-12-18)

**Where it stands.** The fork exists, the backlog items P1 to P6 are implemented with switches and host tests, the
UI package builds with the webOS NDK, and the benchmark kit is ready. **Nothing has run on the TV yet**: the WebKit
engine build was still running when this was written, and no app was installed or started on the TV. Every
performance number below is from this PC, not from the C3.

## What changed, and what the evidence is

| | Change | Evidence so far (host only) | On the C3 |
|---|---|---|---|
| P1 | Input to the engine never blocks the UI thread: direct send, else a bounded queue; adjacent pointer moves and wheel steps merge, nothing is reordered; a hung engine is replaced | 6900 events into a stalled socket in 2 ms; critical events complete and in order; upstream's path blocked the caller for the whole 500 ms stall in the same test | pending |
| P2 | Arrow-key fallback remembers its scroll target; one cancellable sequence of checks | headless Chromium, 13 fixtures: holding Down over a web-app container 30 searches -> 1 (90 180 -> 3 006 elements inspected), same scroll distance as upstream | pending |
| P3 | Live-view budget 4/3/2/1 from `MemAvailable`, slow and gradual; tabs with media, unsaved input, uploads or popups are protected; discarded tabs keep title, URL and scroll position | policy unit tests (13 cases: boundaries, hysteresis, no oscillation, all-protected, upstream mode) | pending; the thresholds are hypotheses |
| P4 | One toolbar refresh per frame, widgets rebuilt only when they changed; icon lookups debounced; idle UI loop woken by engine messages | 302 engine events of a loading page: 302 tab-row rebuilds -> 6; a watcher wake arrives in under 50 ms instead of at the next 100 ms probe | pending |
| P5 | Settings > Speed: Standard / Balanced / Lite, per site, site versions (YouTube, Wikipedia), reset | unit tests for matching, encoding, version addresses | pending; the engine side is only syntax-checked |
| P6 | Experimental render sizes `balanced` (1600x900) and `performance` (1280x720) by device scale | builds; logging in place | pending, and **unproven in principle**: it depends on the compositor enlarging a smaller page surface |
| - | Widevine off by default (`eme=1` enables) | a host test proves the CDM library is not opened without the flag | pending |
| - | Diagnostics overlay and `perf` log line (own process tree, PSS) | unit tests with a fake `/proc` | pending |
| - | Benchmark runner over SSH or ares, fixtures, A/B alternation, report | dry run; report on synthetic records | pending |

Host tests: 13 in `browser/` (5 upstream, 8 new suites), 4 for the CDM adapter, 13 page-script fixtures, 14
benchmark-fixture runs. All pass, the C++ ones also on a fresh clone and under ASan/UBSan, except upstream's own smoke test under LeakSanitizer, which reports the same 2936-byte leak
on the untouched base commit.

## Which changes helped, which failed

Nothing can be said about the TV yet, so nothing is claimed as a win or a loss there. On the host:

- Measured and large: P1's blocking (gone), P2's repeated searches (30 -> 1), P4's rebuilds (302 -> 6).
- Found on the way, and fixed: the engine wrote `start()` off as failed with an empty message when it died before
  reading its first packet; the idle UI loop only looked at the engine every 100 ms.
- Did not work as first written: in the frame-based scroll check (`scroll_raf`) every key repeat acted, which
  scrolled 2.7 times faster than upstream; it now steps at most once per check interval and stays off by default.
- Left out on purpose: forcing a JavaScript garbage collection under memory pressure (WPE's API has no call for it);
  lazy loading, animated-image pausing, reduced motion and font blocking in Lite mode (no supported switch).
- Not started: P7 (C3-specific compilation). The brief puts it last, and it needs on-TV numbers to beat first.

## What was found about the target

OLED C3, webOS 10.2.2 (webOS 23), Linux 5.4 `aarch64` kernel with a **32-bit** userspace, glibc 2.35, Cortex-A55
with **three** cores online, 2 GB RAM of which about 490 MB was available with another app in front. So: the
softfp/32-bit build is the right one, the "at least 700 MiB" tier of the tab policy may rarely apply on this TV,
and `WEBKIT_SKIA_CPU_PAINTING_THREADS=4` / `JSC_numberOfGCMarkers=4` (upstream's values) exceed the cores online,
which is worth measuring before P7.

## Differences from the brief

- The kit patches do not need applying: the pinned kit already contains them, and the script fails on two of them.
- Upstream has no CI workflows and no bootstrap for its toolchain; `tools/bootstrap-engine.sh` is new.
- The WSL virtual machine stops when no session is open, which killed the first engine build after a few minutes.
- The first engine build runs without LLVM (`WPEB_NO_LLVM=1`): the default package ships no Mesa, so it is the
  same package, built hours sooner.

## Risks

1. **No TV run.** A host test is not a working TV build. The first install may fail on something small (a missing
   library, the loader link path).
2. **P6** may simply not work on this compositor (the page would show smaller, in a corner). It is off by default.
3. **P3 thresholds** are guesses. On a TV with 490 MB available the budget would be 3, soon 2, under real use;
   whether discarding helps more than reloading costs needs the `tabs` scenario.
4. **Balanced/Lite** block autoplay through WebKit's policy; sites that depend on autoplay (video backgrounds, some
   players' first frame) will look different. Per-site "Standard" is the remedy.
5. **Widevine off** breaks DRM services until `eme=1`; that is the brief's choice, listed in `docs/swifttv.md`.
6. The engine-side code (`engine/src/main.cpp`, `scroll_script.h`) has only been compiled against Debian's WebKit
   headers for syntax; the real cross-compile happens when the engine build reaches its last step.

## Artifacts

| | Path |
|---|---|
| Repository, branch `swifttv/c3` | `C:\claude\SwiftTV` (mirror for builds: `~/SwiftTV` in WSL Debian) |
| UI-only package (no engine) | `~/SwiftTV/browser/build/webos-release/dist/org.swifttv.c3_0.1.0_arm.ipk`, with `.manifest.txt` and `.sha256` |
| Complete package | not built yet (needs the engine) |
| Upstream baseline, host | `~/SwiftTV-base`, logs in `~/swifttv-results/baseline-host/` |
| Engine build | `~/webos-browser-build` (log `br-jit.log`, status `br-jit.status`) |
| Flag table, build, install, rollback, measuring | [docs/swifttv.md](swifttv.md) |
| Resume point | [STATUS.md](../STATUS.md) |

## Next commands

```sh
# 1. When ~/webos-browser-build/br-jit.status says exit=0 (see docs/swifttv.md if staging asks for legal-info):
bash tools/swifttv/package.sh

# 2. With the owner's go-ahead: install (docs/swifttv.md), then upstream behaviour against the defaults
TV_SSH=root@<tv> TV_SSH_KEY=<key> bash tools/perf-bench/ab.sh 10
python3 tools/perf-bench/report.py --a 'build/perf-bench/upstream-r*.tsv' --b 'build/perf-bench/swifttv-r*.tsv'
```
