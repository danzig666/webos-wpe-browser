#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SwiftTV: every test that runs without a TV, in one go. From the repository root (Linux or WSL):
#   bash tools/swifttv/test-host.sh [asan]
# 1. browser/: host build + ctest (upstream's tests and swifttv.*: send queue, engine stall, tab policy, chrome refresh)
# 2. drm/ocdm-widevine: its host tests, including "the CDM does not load unless eme=1"
# 3. tools/swifttv/scroll-test: the injected page script in a headless Chromium (skipped without node + a browser)
# Nothing here proves anything about a TV build; see STATUS.md for what is and is not verified on the C3.
set -uo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
fail=0
step() { echo; echo "== $*"; }

step "browser host tests (${1:-host})"
(cd "$root/browser" && ./build.sh "${1:-host}") > "$root/browser/build/test-host.log" 2>&1 || fail=1
grep -E 'Passed|Failed|tests passed|tests failed' "$root/browser/build/test-host.log" || tail -n 30 "$root/browser/build/test-host.log"

step "ocdm-widevine host tests"
b="$root/build/ocdm-host"
if cmake -S "$root/drm/ocdm-widevine" -B "$b" -DOCDM_WIDEVINE_TESTS=ON > "$b.log" 2>&1 && cmake --build "$b" -j"$(nproc)" >> "$b.log" 2>&1; then
    (cd "$b" && ctest 2>&1 | grep -E 'Passed|Failed|tests passed|tests failed') || fail=1
    (cd "$b" && ctest > /dev/null 2>&1) || fail=1
else
    tail -n 20 "$b.log"; fail=1
fi

step "page script in a headless browser"
if command -v node > /dev/null 2>&1; then
    node "$root/tools/swifttv/scroll-test/run.mjs" || { rc=$?; [ $rc -eq 1 ] && fail=1; }
else
    echo "skipped: node is not installed here (on Windows: node tools/swifttv/scroll-test/run.mjs)"
fi

echo
[ $fail -eq 0 ] && echo "ALL HOST TESTS PASSED" || echo "SOME HOST TESTS FAILED"
exit $fail
