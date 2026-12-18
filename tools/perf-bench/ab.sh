#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# A/B comparison with alternating order, so drift (network, TV temperature, caches warming) hits both sides alike.
#   tools/perf-bench/ab.sh ROUNDS [RUNS_PER_ROUND]
# Side A = upstream behaviour (SWIFT_FLAGS=upstream), side B = SwiftTV's defaults, the SAME installed build, so
# the instrumentation and the compiler flags are identical. Override with A_FLAGS / B_FLAGS / A_LABEL / B_LABEL
# (for one feature: A_FLAGS=send_queue=0 B_FLAGS=). Order per round: A B, B A, A B, ... Each round is one run.sh
# call per side, labelled <label>-r<round>; everything else (TV_SSH, APP_ID, SCENARIOS, SITES, ...) passes through.
# For a release comparison use at least 5 rounds, better 10 (ROUNDS x RUNS_PER_ROUND measured runs per scenario).
# Then: python3 tools/perf-bench/report.py --a 'build/perf-bench/<A>-r*.tsv' --b 'build/perf-bench/<B>-r*.tsv'
set -euo pipefail
rounds=${1:?usage: ab.sh ROUNDS [RUNS_PER_ROUND]}; per=${2:-1}
here=$(cd "$(dirname "$0")" && pwd)
a_label=${A_LABEL:-upstream}; b_label=${B_LABEL:-swifttv}
a_flags=${A_FLAGS-upstream}; b_flags=${B_FLAGS-}
order=0
for ((round = 1; round <= rounds; round++)); do
    if ((round % 2)); then sides=(a b); else sides=(b a); fi
    for side in "${sides[@]}"; do
        order=$((order + 1))
        if [ "$side" = a ]; then label=$a_label; flags=$a_flags; else label=$b_label; flags=$b_flags; fi
        echo "### round $round: $label (position $order)"
        ORDER=$order SWIFT_FLAGS="$flags" bash "$here/run.sh" "$label-r$round" "$per"
    done
done
