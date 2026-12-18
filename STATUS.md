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
- **The engine stage folder**: the JIT build stages to `build/engine-stage-jit/engine`, while
  `browser/CMakeLists.txt` defaults to `build/engine-stage/engine`. Pass `-DWPEB_ENGINE_STAGE=...` (see below) or
  the IPK is built without an engine and without an error.

## Where things are (this PC)

| What | Where |
|---|---|
| Repository (edit and commit here) | `C:\claude\SwiftTV` |
| Build mirror (ext4, WSL Debian) | `~/SwiftTV`: a clone, kept in step with `rsync` (below). Builds never run from `/mnt/c` |
| Upstream baseline worktree | `~/SwiftTV-base` (detached at the base commit, kit linked from the mirror) |
| Engine build root | `~/webos-browser-build` (toolchain, Buildroot, WebKit; tens of GB) |
| Results kept out of Git | `~/swifttv-results/` |
| Docker | Docker 26.1 inside WSL Debian; image `webos-browser-build:1` |
| webOS NDK | inside the existing image `vplayer-build:2` at `/opt/arm-webos-linux-gnueabi_sdk-buildroot` (not yet copied out) |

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
| Engine bootstrap script, `docker/run.sh` fix | done; first engine build **running** (started 2026-12-18 evening) | - |
| P1 send queue (`browser/send_queue.*`), flag `send_queue` | done | host: unit, real stalled socket, fake-engine stall/hang/death |
| Feature flags (`browser/flags.*`), own app id | done | host |

Host test numbers (WSL, debug build): 6900 input events into a stalled socket in 2 ms with the queue; the same
burst through upstream's send path blocked the caller for 575 ms (the whole 500 ms stall). These are host numbers,
not TV measurements.

## Commands

```sh
# Engine (first time; hours): in WSL, from ~/SwiftTV
docker build -t webos-browser-build:1 docker/
setsid nohup bash tools/bootstrap-engine.sh start >/dev/null 2>&1 &
bash tools/bootstrap-engine.sh status         # also ~/webos-browser-build/br-jit.log, br-jit.status ("exit=0" = done)

# Host build and tests
(cd browser && ./build.sh)
```

## Blocked or waiting

- **Engine build**: running. Until it finishes there is no IPK with SwiftTV's engine changes.
- **TV runs** (install, launch, benchmarks): need the user's go-ahead; nothing was installed or started on the TV.
- **Push to the fork / CI**: waiting for the user's go-ahead.

## Next action

P2 (scroll-container cache in `engine/src/main.cpp`), then P3 (tab policy), P4, bench runner, P5-P7.
