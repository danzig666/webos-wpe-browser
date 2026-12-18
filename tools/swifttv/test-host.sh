#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SwiftTV: every test that runs without a TV, in one go. From the repository root (Linux or WSL):
#   bash tools/swifttv/test-host.sh [asan]
# 1. browser/: host build + ctest (upstream's tests and swifttv.*: send queue, engine stall, tab policy, chrome refresh)
# 2. drm/ocdm-widevine: its host tests, including "the CDM does not load unless eme=1"
# 3. tools/swifttv/scroll-test and tools/perf-bench/selftest.mjs: the injected page script and the benchmark
#    fixtures in a headless Chromium (skipped, and said so, without node; they also run on Windows)
# Nothing here proves anything about a TV build; see STATUS.md for what is and is not verified on the C3.
set -uo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
fail=0
step() { echo; echo "== $*"; }

logs="$root/build/test-host"; mkdir -p "$logs"   # build/ is ignored by Git; a fresh clone has none yet

step "browser host tests (${1:-host})"
(cd "$root/browser" && ./build.sh "${1:-host}") > "$logs/browser.log" 2>&1 || fail=1
grep -E 'Passed|Failed|tests passed|tests failed' "$logs/browser.log" || tail -n 30 "$logs/browser.log"

step "ocdm-widevine host tests"
b="$root/build/ocdm-host"
if cmake -S "$root/drm/ocdm-widevine" -B "$b" -DOCDM_WIDEVINE_TESTS=ON > "$logs/ocdm.log" 2>&1 && cmake --build "$b" -j"$(nproc)" >> "$logs/ocdm.log" 2>&1; then
    (cd "$b" && ctest 2>&1 | grep -E 'Passed|Failed|tests passed|tests failed') || fail=1
    (cd "$b" && ctest > /dev/null 2>&1) || fail=1
else
    tail -n 20 "$logs/ocdm.log"; fail=1
fi

step "page script in a headless browser"
if command -v node > /dev/null 2>&1; then
    node "$root/tools/swifttv/scroll-test/run.mjs" || fail=1
    step "benchmark fixtures in a headless browser"
    node "$root/tools/perf-bench/selftest.mjs" || fail=1
else
    echo "SKIPPED: node is not installed here. Run these two where node and a Chromium-family browser are:"
    echo "  node tools/swifttv/scroll-test/run.mjs && node tools/perf-bench/selftest.mjs"
fi

echo
[ $fail -eq 0 ] && echo "ALL HOST TESTS PASSED" || echo "SOME HOST TESTS FAILED"
exit $fail
