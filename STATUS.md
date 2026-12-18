# SwiftTV status

Performance-focused fork of [Wren](https://github.com/sostk/webos-wpe-browser) for an LG OLED C3. This file is the
resume point: what is done, how to run it, what is blocked, what comes next. Longer notes: `docs/swifttv.md`.

Last updated: 2026-12-18.

## Base

| | |
|---|---|
| Upstream | `https://github.com/sostk/webos-wpe-browser.git`, `main` |
| Base commit | `742fc141a1b27b9abd3b6e73fd4e2312cf129b46` (2026-11-20; the reviewed snapshot is still upstream's tip) |
| Kit submodule | `third_party/webos-native-app-kit` @ `0bffcba2045ca2f22e69ca0a148ecb08cbb87f91` |
| Branch | `swifttv/c3` (local; nothing pushed) |
| Remotes | `upstream` (read-only use), `origin` = the user's fork `danzig666/webos-wpe-browser` (push only when asked) |
| App id | `org.swifttv.c3` (Wren is `org.sostk.wpebrowser`; neither is installed on the TV, no collision) |

Differences from the brief found while setting up:

- **Kit patches are already in the submodule.** At the pinned kit commit, patches 0001, 0003 and 0004 are detected
  as applied; 0002 and 0005 are upstreamed in a later form, so `third_party/patches/apply-kit-patches.sh` stops with
  "patch does not apply" on 0002. Nothing needs applying: the submodule stays clean. Do not run the script.
- **`docker/run.sh` had the upstream author's path hard-coded** as `/src`; it now mounts this checkout.
- **No bootstrap existed** for the toolchain and the Buildroot checkout: `tools/bootstrap-engine.sh` does it.
- **No CI workflows** exist upstream.
- **The engine stage folder**: the JIT build stages to `build/engine-stage-jit/engine`, while upstream's
  `browser/CMakeLists.txt` only looked in `build/engine-stage/engine` and packaged an IPK without an engine and
  without an error. Fixed: the JIT stage is preferred, and `tools/swifttv/package.sh` fails without an engine.

## Where things are (this PC)

| What | Where |
|---|---|
| Repository (edit and commit here) | `C:\claude\SwiftTV` |
| Build mirror (ext4, WSL Debian) | `~/SwiftTV`: a clone, kept in step with `rsync` (below). Builds never run from `/mnt/c` |
| Upstream baseline worktree | `~/SwiftTV-base` (detached at the base commit, kit linked from the mirror) |
| Engine build root | `~/webos-browser-build` (toolchain, Buildroot, WebKit; tens of GB) |
| Results kept out of Git | `~/swifttv-results/` |
| Docker | Docker 26.1 inside WSL Debian; image `webos-browser-build:1` |
| webOS NDK | `~/webos-ndk/arm-webos-linux-gnueabi_sdk-buildroot` (copied from the existing image `vplayer-build:2`) |

Sync and test (from Windows, Git Bash or PowerShell):

```sh
wsl -d Debian -- bash -lc 'rsync -rlt --delete --exclude=.git --exclude=/build --exclude=/browser/build --exclude=/third_party/webos-native-app-kit /mnt/c/claude/SwiftTV/ ~/SwiftTV/ && cd ~/SwiftTV/browser && ./build.sh'
```

A build started from a WSL shell dies with that shell unless it is detached (`setsid nohup ...`), and the WSL VM
stops when no `wsl.exe` is running: keep one open while the engine builds.

## Target (recorded read-only over SSH, 2026-12-18)

| | |
|---|---|
| Model | OLED C3, 65" (webOS TV 23, `webos_release` 10.2.2, platform code 10) |
| Kernel | Linux 5.4.268, `aarch64` |
| Userspace | 32-bit ARM (only `/lib/ld-linux.so.3`), glibc 2.35 |
| CPU | Cortex-A55 (part `0xd0b`), **3 cores online**; `asimd aes crc32 atomics asimddp` |
| RAM | 2.0 GB total, about 490 MB `MemAvailable` with the TV idle on another app, 600 MB swap |
| Storage | app partition 1.7 GB free; `/tmp` tmpfs 970 MB free |
| Clock ticks | 100 per second |
| Panel | UHD; refresh rate not exposed by the config service (measure with the bench) |
| Access | rooted, SSH key login. Developer Mode status not checked. `ares-*` tools are not installed on this PC |

Device identifiers and the address stay out of Git.

## Done

| Phase | State | Tested on |
|---|---|---|
| Fork, baseline host build (5/5 upstream tests) | done | host |
| Engine bootstrap script, `docker/run.sh` fix | done; first engine build **running** (restarted 2026-12-18 ~22:00 without LLVM) | - |
| P1 send queue (`browser/send_queue.*`), flag `send_queue` | done | host: unit, real stalled socket, fake-engine stall/hang/death |
| P2 scroll target cache (`engine/src/scroll_script.h`), flags `scroll_cache`, `scroll_raf` | done | host: headless Chromium, 13 fixtures. Engine build pending |
| P3 tab policy (`browser/tab_policy.*`), flag `adaptive_tabs`; IPC 13 (`WPE_ENGINE_TAB_STATE`) | done | host: unit. Engine side syntax-checked only |
| P4 chrome refresh batching, icon debounce, engine wake (`socket_watcher.*`), flags `dirty_chrome`, `engine_wake` | done | host: unit + selftest through the real callbacks |
| P5 speed presets and site versions (`browser/site_modes.*`, Settings > Speed) | done | host: unit. Engine side syntax-checked only; the Settings rows were never seen on a screen |
| P6 render modes, flag `render` | plumbing and logging done; **unproven** (needs the TV) | builds |
| P7 C3-specific compilation | not started (last by the brief; needs on-TV numbers first) | - |
| Widevine off by default, flag `eme` | done | host: `ocdm_disabled_by_default` |
| Diagnostics: overlay, `perf` log line (`browser/perf_stats.*`), flags `overlay`, `perf_log` | done | host: unit, one offscreen run |
| Packaging: `tools/swifttv/package.sh`, `verify-ipk.py` | done; UI-only IPK built and verified | host |
| Benchmark kit: `tools/perf-bench/run.sh`, `ab.sh`, `report.py`, `fixtures/` | done | dry run, synthetic records, fixtures in headless Chrome. Never against a TV |
| Docs: `docs/swifttv.md` (flag table, build, install, rollback), `docs/swifttv-report.md` | done | - |

Host numbers (WSL, debug build; **not** TV measurements): 6900 input events into a stalled socket in 2 ms with
the queue, where upstream's path blocked for the whole 500 ms stall; 30 container searches per held key -> 1;
302 tab-row rebuilds for a loading page's events -> 6.

Known, not ours: `e2e.wpebrowser.starts_and_quits` fails under LeakSanitizer (2936 bytes) on the untouched base
commit too (`~/swifttv-results/baseline-host/asan.log`).

## Commands

```sh
# Everything that needs no TV (in WSL, from ~/SwiftTV after the rsync above). Verified on a fresh clone.
bash tools/swifttv/test-host.sh
# On Windows, where node and Chrome are (WSL has no node): the page script (13 fixtures) and the bench fixtures (14)
node tools/swifttv/scroll-test/run.mjs
node tools/perf-bench/selftest.mjs

# Engine: status, and what to do when it finishes
bash tools/bootstrap-engine.sh status           # ~/webos-browser-build/br-jit.status: "exit=0" = staged
#   restart after an interruption (keeps what is built):
WPEB_NO_LLVM=1 setsid nohup bash tools/bootstrap-engine.sh start >/dev/null 2>&1 &
#   if the log ends in an error about legal-info after WebKit compiled:
docker/run.sh 'make -C /build/buildroot O=/build/br-out BR2_EXTERNAL=/src/buildroot-external WPEB_SOFTFP_JIT=y legal-info'
docker/run.sh 'OUT=/src/build/engine-stage-jit/engine ENGINE_BUILD=/build/engine-build sh /src/tools/stage-engine.sh'

# Package (fails without a staged engine; --ui-only for the UI alone)
bash tools/swifttv/package.sh
```

The webOS NDK was copied out of the `vplayer-build:2` image to `~/webos-ndk/arm-webos-linux-gnueabi_sdk-buildroot`
(1.2 GB) and relocated; the kit finds it there.

## Blocked or waiting

- **Engine build**: running in the container `webos-wpe-softfp-jit-build`. Until it finishes there is no complete
  IPK. Its last step compiles `engine/src` for real for the first time: expect to fix a compile error or two there
  (only a syntax check against Debian's WebKit 2.48 headers was possible so far). `engine/webos-backend`
  (`tools/build-webos-backend.sh`, NDK) has not been built either; `stage-engine.sh` picks it up from
  `build/webos-backend` when present, and direct presentation needs it.
- **TV runs** (install, launch, benchmarks): need the owner's go-ahead. Nothing was installed or started on the TV;
  only read-only inspection was done.
- **Push to the fork / CI**: waiting for the owner's go-ahead. `origin` is set; nothing was pushed.
- **`Installed-Size` unit: settled.** The kit writes KiB; `com.sostk.vplayer_0.2.0` (same kit, KiB figure, checked in
  `~/vplayer/dist`) is installed on this TV, so KiB is accepted. No repacking needed.
- **GitHub**: `.github/workflows/swifttv-host.yml` (host tests on push) is prepared and has never run. The engine
  is not built on GitHub: hours of build and ~30 GB on a free runner is an experiment, not a plan.

## Next action

1. When the engine build ends: fix what the wrapper compile reports, build `engine/webos-backend`, restage,
   `bash tools/swifttv/package.sh`.
2. With the go-ahead: install, first launch with `{"swiftFlags":"overlay=1"}`, check Home, a page, the Settings >
   Speed rows, a video; then `tools/perf-bench/ab.sh 10` and the report.
3. From the numbers: tune P3 thresholds for a 2 GB TV with ~490 MB available, decide on `scroll_raf`, test P6
   (`render=performance` with `fixtures/corners.html`), then P7.

## Tidy-up owed on this PC (when the work is done)

`~/SwiftTV-base` (git worktree of the baseline), `~/swifttv-results`, `~/webos-ndk` (a copy; the original stays in
the `vplayer-build:2` image), `~/webos-browser-build` (tens of GB; needed for every engine rebuild), the Debian
packages installed in WSL for this work: `rsync` (syncing), `libwpewebkit-2.0-dev` (syntax check of the engine
wrapper), `qemu-user-static` + `binfmt-support` (the engine's staging runs an ARM tool to compile the ad-block
rules; without them it fails at its last step).
