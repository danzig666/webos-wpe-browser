#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Performance benchmark on the TV. SwiftTV's extension of upstream's runner: the same LABEL / RUNS / ARES_DEVICE /
# SITES / NO_SCROLL / WPEB_ENV workflow, plus an SSH transport, a configurable app id, feature flags, local
# fixtures, the app's own process-tree numbers (its "perf" log line) and machine-readable records.
#
#   tools/perf-bench/run.sh LABEL [RUNS]
#
# What it does on the TV, and nothing else: starts and closes ONE app (APP_ID, default org.swifttv.c3); creates one
# temporary folder (/tmp/swifttv-bench.<random>), runs a loopback test server from it, and removes both at the end
# (also on Ctrl-C or an error). It never touches another app, another folder, the profile, cookies or caches, so a
# "cold" run here is a fresh process with whatever cache the profile already has; a truly cold cache only exists
# on a freshly installed app, and records say which it was (cache=profile-as-is).
#
# Transport (one of):
#   TV_SSH=root@<address> [TV_SSH_KEY=<key file>]   SSH (rooted TV or Developer Mode's prisoner account)
#   ARES_DEVICE=<name>                               webOS CLI (ares-shell, ares-push, ares-launch), default "tv"
# Options (environment):
#   APP_ID=org.swifttv.c3          the app to measure. To compare with upstream behaviour use the same build with
#                                  SWIFT_FLAGS=upstream (equal instrumentation); another build needs its own id.
#   SWIFT_FLAGS="upstream"         feature flags for every launch (docs/swifttv.md); perf_log=1 is always added
#   WPEB_ENV='{"JSC_...":"100"}'   engine environment for every launch (launch parameter wpebEnv)
#   SITES="https://a https://b"    live sites for the page-load scenario (signed-out pages only)
#   SCENARIOS="sites fixtures idle tabs"   which parts run (default: sites fixtures idle); also: soak media manual
#   NO_SCROLL=1                    upstream's switch: only the page loads (same as SCENARIOS=sites)
#   TABS="1 2 4 8"                 tab counts for the tabs scenario;  TAB_MB=48  memory each test tab holds
#   SOAK_MIN=30                    length of the soak scenario
#   ORDER=<n>                      position of this run in an A/B sequence (recorded; tools/perf-bench/ab.sh sets it)
#   DRY_RUN=1                      print what would be done on the TV instead of doing it (no TV needed)
# Results: build/perf-bench/LABEL.tsv (one record per line, kind then key=value fields) and LABEL.txt (readable).
# tools/perf-bench/report.py turns one or more .tsv files into JSONL and a Markdown comparison.
set -euo pipefail
label=${1:?usage: run.sh LABEL [RUNS]}; runs=${2:-3}
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../.." && pwd)
out="$root/build/perf-bench"; mkdir -p "$out"; rep="$out/$label.txt"; tsv="$out/$label.tsv"; : > "$rep"; : > "$tsv"
app=${APP_ID:-org.swifttv.c3}; logs=/tmp/$app
read -r -a sites <<< "${SITES:-https://en.wikipedia.org/wiki/Wren https://www.bbc.com/news https://github.com/about}"
scenarios=${SCENARIOS:-sites fixtures idle}
[ -n "${NO_SCROLL:-}" ] && scenarios=sites
flags="${SWIFT_FLAGS:+$SWIFT_FLAGS,}perf_log=1"
port=${BENCH_PORT:-8099}
tmp="/tmp/swifttv-bench.$$-$RANDOM"   # this run's own folder on the TV; the only thing ever removed
dry=${DRY_RUN:-}

if [ -n "${TV_SSH:-}" ]; then
    transport=ssh
    ssh_opts=(-o BatchMode=yes -o ConnectTimeout=8 ${TV_SSH_KEY:+-i "$TV_SSH_KEY"})
    sh_tv() { if [ -n "$dry" ]; then echo "[tv] $1" >&2; return 0; fi; ssh "${ssh_opts[@]}" "$TV_SSH" "$1" 2>/dev/null; }
    push() { if [ -n "$dry" ]; then echo "[push] $1 -> $2" >&2; return 0; fi; scp -q "${ssh_opts[@]}" "$1" "$TV_SSH:$2/"; }
    # luna-send as the device user; the JSON never contains a single quote (checked in launch()).
    launch_cmd() { echo "luna-send -n 1 luna://com.webos.applicationManager/launch '{\"id\":\"$app\",\"params\":$1}'"; }
    close_app() { sh_tv "luna-send -n 1 luna://com.webos.applicationManager/closeByAppId '{\"id\":\"$app\"}' >/dev/null 2>&1; true"; }
else
    transport=ares; dev=${ARES_DEVICE:-tv}
    sh_tv() { if [ -n "$dry" ]; then echo "[tv] $1" >&2; return 0; fi; ares-shell -d "$dev" -r "$1" 2>/dev/null; }
    push() { if [ -n "$dry" ]; then echo "[push] $1 -> $2" >&2; return 0; fi; ares-push -d "$dev" "$1" "$2/" >/dev/null; }
    launch_cmd() { echo "__ares__ $1"; }
    close_app() { if [ -n "$dry" ]; then echo "[close] $app" >&2; else ares-launch -d "$dev" --close "$app" >/dev/null 2>&1 || true; fi; }
fi

say() { echo "$*" | tee -a "$rep"; }
# rec KIND key=value...: one machine-readable record (tab separated; values hold no tabs).
rec() { local IFS=$'\t'; echo "$*" >> "$tsv"; }
order=${ORDER:-1}; seq_no=0

cleanup() {
    trap - EXIT INT TERM
    close_app
    # Only this run's server (by its pid file) and this run's folder.
    sh_tv "[ -f $tmp/httpd.pid ] && kill \$(cat $tmp/httpd.pid) 2>/dev/null; rm -rf $tmp" || true
}
trap cleanup EXIT INT TERM

wait_for() {  # wait_for FILE PATTERN TRIES: until PATTERN appears in FILE on the TV
    local i
    [ -n "$dry" ] && return 0
    for ((i = 0; i < $3; i++)); do sh_tv "grep -q '$2' $1" && return 0; sleep 0.5; done
    return 1
}

launch() {  # launch URL: a fresh process with this URL; waits until the engine log has started afresh
    case "$1" in *\'*) echo "URL with a single quote refused: $1" >&2; return 1 ;; esac
    local params="{\"target\":\"$1\",\"swiftFlags\":\"$flags\"${WPEB_ENV:+,\"wpebEnv\":$WPEB_ENV}}"
    close_app
    [ -z "$dry" ] && sleep 2
    local cmd; cmd=$(launch_cmd "$params")
    if [ "$transport" = ares ]; then
        if [ -n "$dry" ]; then echo "[launch] $app $params" >&2; else ares-launch -d "$dev" "$app" -p "$params" >/dev/null; fi
    else
        sh_tv "$cmd >/dev/null"
    fi
    seq_no=$((seq_no + 1))
    local i
    [ -n "$dry" ] && return 0
    for ((i = 0; i < 40; i++)); do sh_tv "! grep -q 'tab 1 load finished' $logs/engine.log" && return 0; sleep 0.25; done
}

open_tab() {  # open_tab URL: another tab in the running app (a relaunch with a target)
    local params="{\"target\":\"$1\"}"
    if [ "$transport" = ares ]; then
        if [ -n "$dry" ]; then echo "[relaunch] $app $params" >&2; else ares-launch -d "$dev" "$app" -p "$params" >/dev/null; fi
    else
        sh_tv "$(launch_cmd "$params") >/dev/null"
    fi
}

# The app's own numbers: its "perf ..." log lines (flag perf_log=1), written every 2 s. Prints the newest N.
perf_lines() { sh_tv "grep -a ' perf ' $logs/events.log | tail -n ${1:-1} | sed 's/^.* perf //'"; }
# perf_rec KIND extra-fields...: one record per collected perf line.
perf_rec() {
    local kind=$1 n=$2; shift 2
    local line
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        # shellcheck disable=SC2086
        rec "$kind" "$@" ${line}
    done < <(perf_lines "$n")
}

# ---- what is being measured ----------------------------------------------------------------------------------
rev=$(git -C "$root" rev-parse --short HEAD 2>/dev/null || echo unknown)
dirty=$(git -C "$root" status --porcelain 2>/dev/null | grep -qv '^??' && echo "+local-changes" || true)
fixrev=$(sed -n 's/^var FIXTURES_REV = \([0-9]*\);.*/\1/p' "$here/fixtures/bench.js")
# Model family and firmware only: no serial numbers, addresses or account data.
tvinfo=$(sh_tv "nyx-cmd DeviceInfo query product_id 2>/dev/null | head -1; nyx-cmd OSInfo query webos_release 2>/dev/null | head -1; uname -m; grep -c ^processor /proc/cpuinfo; awk '/MemTotal/{print int(\$2/1024)}' /proc/meminfo; getconf CLK_TCK" | tr '\n' ' ' || true)
read -r tv_model tv_fw tv_arch tv_cores tv_mem tv_tck <<< "${tvinfo:-? ? ? ? ? ?}"
installed=$(sh_tv "cat /media/developer/apps/usr/palm/applications/$app/appinfo.json 2>/dev/null | tr -d '\n' | sed -n 's/.*\"version\" *: *\"\\([^\"]*\\)\".*/\\1/p'" || true)
say "== $label  $(date -u +%FT%TZ)  rev $rev$dirty  app $app ${installed:-?}  flags $flags  env ${WPEB_ENV:-none}"
say "== tv ${tv_model:-?} webOS ${tv_fw:-?} ${tv_arch:-?} ${tv_cores:-?} cores ${tv_mem:-?} MB  transport $transport  fixtures rev $fixrev"
rec meta "label=$label" "date=$(date -u +%FT%TZ)" "rev=$rev$dirty" "app=$app" "app_version=${installed:-unknown}" "flags=$flags" \
    "wpeb_env=${WPEB_ENV:-none}" "tv_model=${tv_model:-unknown}" "tv_firmware=${tv_fw:-unknown}" "tv_arch=${tv_arch:-unknown}" \
    "tv_cores=${tv_cores:-unknown}" "tv_mem_mb=${tv_mem:-unknown}" "clk_tck=${tv_tck:-unknown}" "transport=$transport" \
    "fixtures_rev=$fixrev" "runs=$runs" "order=$order" "scenarios=${scenarios// /,}" "cache=profile-as-is"

has() { case " $scenarios " in *" $1 "*) return 0 ;; esac; return 1; }

# ---- live sites: a fresh process per run ----------------------------------------------------------------------
if has sites; then
    for site in "${sites[@]}"; do
        for ((r = 1; r <= runs; r++)); do
            launch "$site"
            if wait_for "$logs/engine.log" 'tab 1 timing:' 240; then
                t=$(sh_tv "grep -m1 'tab 1 timing:' $logs/engine.log | sed 's/.*timing: //'")
                ev=$(sh_tv "awk '/first frame/{f=\$1} /engine ready/{e=\$1} /tab 1: page surface/{p=\$1} END{print \"first_frame_ms=\" f \" engine_ready_ms=\" e \" page_shown_ms=\" p}' $logs/events.log")
                # The page's own timing line: "dns 3 connect 20 (tls 15) ttfb 80 html 12 | interactive 900 dcl 950 fcp 700 load 1500 | 42 resources 900 KB | host"
                pt=$(echo "$t" | sed -n 's/.*interactive \([0-9]*\) dcl \([0-9]*\) fcp \([0-9]*\) load \([0-9]*\) | \([0-9]*\) resources \([0-9]*\) KB.*/interactive_ms=\1 dcl_ms=\2 fcp_ms=\3 load_ms=\4 requests=\5 transfer_kb=\6/p')
                [ -z "$dry" ] && sleep 3   # let one perf sample land after the load
                say "$site run $r | $ev | $t"
                # shellcheck disable=SC2086
                rec load "site=$site" "run=$r" "seq=$seq_no" "start=process-restart" $ev $pt
                perf_rec load_perf 1 "site=$site" "run=$r"
            else
                say "$site run $r | no timing within the wait"
                rec load "site=$site" "run=$r" "seq=$seq_no" "failed=no-timing"
            fi
        done
    done
fi

# ---- the test server and local fixtures -----------------------------------------------------------------------
if has fixtures || has idle || has tabs || has soak || has media || has manual; then
    httpd="$root/build/minihttpd"
    if [ ! -x "$httpd" ] && [ -z "$dry" ]; then
        # A static ARM binary: the webOS NDK's compiler is enough (see tools/eme-test/README.md for the other way).
        ndk=${WEBOS_NDK:-$HOME/webos-ndk/arm-webos-linux-gnueabi_sdk-buildroot}
        "$ndk/bin/arm-webos-linux-gnueabi-gcc" -O2 -static -o "$httpd" "$root/tools/eme-test/minihttpd.c"
    fi
    sh_tv "mkdir -p $tmp"
    push "$httpd" "$tmp"
    for f in "$here"/fixtures/*.html "$here"/fixtures/bench.js "$here/scroll.html"; do push "$f" "$tmp"; done
    [ -f "${CLIP:-$root/build/media-tests/clip.mp4}" ] && push "${CLIP:-$root/build/media-tests/clip.mp4}" "$tmp"
    sh_tv "cd $tmp && chmod +x minihttpd && rm -f report.txt && (setsid ./minihttpd $port $tmp $tmp/report.txt >/dev/null 2>&1 & echo \$! > $tmp/httpd.pid)"
fi
base="http://127.0.0.1:$port"

# fixture NAME QUERY WAIT_HALF_SECONDS: run a self-driving fixture once per run, record its report lines
fixture() {
    local name=$1 query=$2 tries=$3 r line
    for ((r = 1; r <= runs; r++)); do
        sh_tv "rm -f $tmp/report.txt"
        launch "$base/$name.html$query"
        if wait_for "$tmp/report.txt" "^$name ended" "$tries"; then
            while IFS= read -r line; do
                [ -n "$line" ] || continue
                say "$name run $r | $line"
                # "name key=value ..." or "name words key=value ...": words without '=' become one "what" field.
                what=$(echo "$line" | tr ' ' '\n' | grep -v = | sed 1d | tr '\n' '_' | sed 's/_$//')
                # shellcheck disable=SC2046
                rec fixture "fixture=$name" "run=$r" "seq=$seq_no" "what=${what:-result}" $(echo "$line" | tr ' ' '\n' | grep = | tr '\n' ' ')
            done < <(sh_tv "grep -v ' ended\$' $tmp/report.txt")
            perf_rec fixture_perf 3 "fixture=$name" "run=$r"
        else
            say "$name run $r | did not finish within the wait"
            rec fixture "fixture=$name" "run=$r" "seq=$seq_no" "failed=timeout"
        fi
    done
}

if has fixtures; then
    fixture long "?px=12&s=6" 60
    fixture nested "?auto=1&px=12&s=6" 60
    fixture dom-replace "?s=10" 80
    fixture head-churn "?s=10&hz=20" 80
    fixture delayed-script "?tasks=6&ms=400" 80
fi
if has media; then
    if sh_tv "[ -f $tmp/clip.mp4 ]"; then fixture media "?s=15" 120
    else say "media | skipped: no clip (tools/media-tests/generate.sh, then CLIP=<file>)"; rec fixture fixture=media failed=no-clip; fi
fi

# ---- idle: CPU of every process on a still page ---------------------------------------------------------------
if has idle; then
    launch "$base/forms.html"
    [ -z "$dry" ] && sleep 20
    perf_rec idle 5
    say "idle | $(perf_lines 1)"
fi

# ---- tabs: memory with 1, 2, 4, 8 tabs that each hold TAB_MB ---------------------------------------------------
if has tabs; then
    for n in ${TABS:-1 2 4 8}; do
        launch "$base/tab-pressure.html?id=1&mb=${TAB_MB:-48}"
        for ((i = 2; i <= n; i++)); do
            [ -z "$dry" ] && sleep 4
            open_tab "$base/tab-pressure.html?id=$i&mb=${TAB_MB:-48}"
        done
        # Memory right after, and after 5 / 30 / 60 s (discards and their recovery show in live=, discards=, total_kb=).
        for after in 5 30 60; do
            [ -z "$dry" ] && sleep $([ $after = 5 ] && echo 5 || echo $((after == 30 ? 25 : 30)))
            perf_rec tabs 1 "tabs_opened=$n" "after_s=$after"
            say "tabs $n after ${after}s | $(perf_lines 1)"
        done
        rec tabs_reloads "tabs_opened=$n" "loads=$(sh_tv "grep -c '^tab-pressure id=' $tmp/report.txt" || echo 0)"
        sh_tv "rm -f $tmp/report.txt"
    done
fi

# ---- soak: mixed use for SOAK_MIN minutes ---------------------------------------------------------------------
if has soak; then
    end=$(( $(date +%s) + ${SOAK_MIN:-30} * 60 )); k=0
    pages=("$base/long.html?s=20" "$base/dom-replace.html?s=20" "$base/tab-pressure.html?mb=32" "$base/head-churn.html?s=20" "${sites[@]}")
    launch "${pages[0]}"
    while [ "$(date +%s)" -lt "$end" ] || { [ -n "$dry" ] && [ $k -lt 3 ]; }; do
        k=$((k + 1))
        open_tab "${pages[$((k % ${#pages[@]}))]}"
        [ -z "$dry" ] && sleep 30
        perf_rec soak 1 "step=$k"
        [ -n "$dry" ] && [ $k -ge 3 ] && break
    done
    lost=$(sh_tv "grep -c 'engine lost' $logs/events.log" || echo 0)
    crashed=$(sh_tv "grep -c 'web process' $logs/engine.log" || echo 0)
    say "soak | $k steps, engine restarts $lost, web process terminations $crashed | $(perf_lines 1)"
    rec soak_end "steps=$k" "engine_lost=${lost:-0}" "web_process_terminated=${crashed:-0}"
fi

# ---- manual: fixtures a person drives with the remote ---------------------------------------------------------
if has manual; then
    for item in "corners::Click TL, TR, BL, BR and C with the pointer, then focus the field at the bottom" "elements:?n=6000:Hold DOWN for 10 seconds (nothing will scroll)" "elements:?n=6000&app=1:Hold DOWN for 10 seconds" \
                "nested::Hold DOWN for 10 seconds, then UP for 10 seconds" "delayed-script:?tasks=20&ms=400&after=8000:Press keys and move the pointer while it says busy"; do
        IFS=: read -r name query hint <<< "$item"
        sh_tv "rm -f $tmp/report.txt"
        launch "$base/$name.html$query"
        echo ">> $name: $hint. Press Enter here when done."; [ -z "$dry" ] && read -r _
        [ -z "$dry" ] && sleep 6
        while IFS= read -r line; do
            [ -n "$line" ] || continue
            say "manual $name | $line"
            # shellcheck disable=SC2046
            rec manual "fixture=$name" "query=$query" $(echo "$line" | tr ' ' '\n' | grep = | tr '\n' ' ')
        done < <(sh_tv "cat $tmp/report.txt 2>/dev/null | grep -v ' ready '")
        perf_rec manual_perf 3 "fixture=$name"
    done
fi

say "== done"
