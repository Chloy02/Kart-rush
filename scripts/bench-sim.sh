#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The simulation's cost gate (M1 Task 23, ADR-003 and ADR-004). Builds kartrush in
# the release preset, runs `kartrush --bench-sim` three times pinned to core 2
# (taskset -c 2) into build/bench/run{1,2,3}.json, and takes, for each
# configuration, the median of the three runs' p95s. Exits non-zero unless
#   - the step's p95 is at most 100 us for deck/20 and open/20 (typical: 8 karts,
#     20 entities) and at most 150 us for deck/64, open/64 and open/64-weapons (the
#     entity cap; the last with v1's own weapons in a v1 combat match, M7 Task 4);
#   - every replay19 p95 (restore plus 19 ticks: ADR-004's worst-case correction) of
#     those rows is at most 3,000 us; the worst replay19 of each row is reported;
#   - the three cap rows end every run with all 64 entities live (R13), and every run
#     exits 0;
#   - open/bots7's think_p95_us is at most 100 us: the seven bots' thinks summed per
#     tick (M4 D17), one more typical step on a server that has 16.7 ms per tick; and
#     its bots_active is at least 0.5, so that bots doing nothing cannot pass it (M4
#     Task 6, the wave-A review's M2).
# The deck/64-stress row (S1's 64 bouncers, past the caps), the open/combat row
# and open/bots7's step and replay are reported, not gated.
#
# The timings are valid only on a quiet machine: no builds, no tests, no indexer.
# Before each run the script prints the 1-minute load and how idle core 2 and its
# hyperthread sibling were over the previous two seconds, so the conditions travel
# with the figures. It never touches the CPU governor or the power profile
# (spec section 10): those are the machine owner's settings.
set -euo pipefail
export LC_ALL=C

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"
# The pinned tools first, as in check-all.sh: cmake, and the ninja its presets look for.
export PATH="$root/.tools/venv/bin:$PATH"
out=build/bench
core=2
runs=3
mkdir -p "$out"

die() {
    printf 'bench-sim: error: %s\n' "$*" >&2
    exit 2
}

python="$root/.tools/venv/bin/python3"
[[ -x "$python" ]] || python=$(command -v python3) || die "no python3 (run scripts/bootstrap-tools.sh)"
command -v taskset >/dev/null || die "taskset (util-linux) is needed to pin the runs to core $core"
[[ -r /proc/stat ]] || die "/proc/stat is needed to report how busy core $core is"

echo "== build: release preset, kartrush (log: $out/build.log)"
# The timers are switched off explicitly: a profiling configure of the same build
# directory (-DKR_SIM_PHASE_TIMERS=ON) would otherwise stay in its cache.
if ! { cmake --preset release -DKR_SIM_PHASE_TIMERS=OFF && cmake --build --preset release --target kartrush; } \
    >"$out/build.log" 2>&1; then
    tail -n 30 "$out/build.log" >&2
    die "the release build failed"
fi

# idle_share CPU_A CPU_B: the share of the last two seconds each of the two CPUs
# spent idle, from /proc/stat, as "A% B%".
idle_share() {
    local before after
    before=$(grep -E "^cpu($1|$2) " /proc/stat)
    sleep 2
    after=$(grep -E "^cpu($1|$2) " /proc/stat)
    printf '%s\n%s\n' "$before" "$after" | awk '
        { busy = $2 + $3 + $4 + $7 + $8 + $9; idle = $5 + $6
          if ($1 in b) printf "%s %.1f%% ", $1, 100 * (idle - i[$1]) / ((idle + busy) - (i[$1] + b[$1]))
          else { b[$1] = busy; i[$1] = idle } }'
}

sibling=$(cut -d, -f2 "/sys/devices/system/cpu/cpu$core/topology/thread_siblings_list" 2>/dev/null || echo "$core")
[[ "$sibling" =~ ^[0-9]+$ ]] || sibling=$core

echo "== the timings are valid only on a quiet machine: nothing else running, pinned to core $core"
status=0
for ((run = 1; run <= runs; run++)); do
    conditions="load $(cut -d' ' -f1 /proc/loadavg), idle $(idle_share "$core" "$sibling")"
    echo "== run $run of $runs ($conditions)"
    if ! taskset -c "$core" build/release/bin/kartrush --bench-sim >"$out/run$run.json" 2>"$out/run$run.err"; then
        cat "$out/run$run.err" >&2
        echo "bench-sim: run $run exited non-zero" >&2
        status=1
    fi
done

# The medians and the gate.
"$python" -I - "$out" "$runs" <<'EOF' || status=1
import json
import statistics
import sys

out, runs = sys.argv[1], int(sys.argv[2])
step_gate = {"open/20": 100.0, "deck/20": 100.0, "open/64": 150.0, "deck/64": 150.0, "open/64-weapons": 150.0}
replay_gate = 3000.0
think_gate = 100.0  # open/bots7: the seven thinks summed per tick (D17)
active_floor = 0.5  # open/bots7: the share of the bots' inputs that are not neutral (review M2)

rows = {}
for run in range(1, runs + 1):
    with open(f"{out}/run{run}.json", encoding="utf-8") as f:
        report = json.load(f)
    if report.get("phase_timers") or report.get("smoke"):
        sys.exit(f"bench-sim: run {run} is a smoke run or has the phase timers compiled in; it cannot be gated")
    for row in report["results"]:
        rows.setdefault(row["config"], []).append(row)

failures = []
print(f"bench-sim: median of {runs} runs, times in microseconds")
print(f"  {'config':<16}{'step p95':>10}  {'gate':<10}{'replay19 p95':>14}  {'gate':<10}{'live end':>12}  {'refills'}")
for config in ["open/20", "deck/20", "open/64", "deck/64", "deck/64-stress", "open/combat", "open/64-weapons",
               "open/bots7"]:
    results = rows.get(config, [])
    if len(results) != runs:
        failures.append(f"{config}: {len(results)} of {runs} runs reported it")
        continue
    step = statistics.median(r["step_us"]["p95"] for r in results)
    replay = statistics.median(r["replay19_us"]["p95"] for r in results)
    live = sorted({r["live_entities_end"] for r in results})
    refills = "/".join(str(r["refills"]) for r in results)
    gated = config in step_gate
    step_note = f"<= {step_gate[config]:g}" if gated else "reported"
    replay_note = f"<= {replay_gate:g}" if gated else "reported"
    live_text = "/".join(str(n) for n in live)
    print(f"  {config:<16}{step:>10.2f}  {step_note:<10}{replay:>14.2f}  {replay_note:<10}{live_text:>12}  {refills}")
    print("    per run step p95: " + ", ".join(f"{r['step_us']['p95']:.2f}" for r in results)
          + "; replay19 max (the worst correction, reported): "
          + ", ".join(f"{r['replay19_us']['max']:.2f}" for r in results))
    if config == "open/bots7":
        think = statistics.median(r["think_p95_us"] for r in results)
        print(f"    think p95 (7 thinks summed per tick): {think:.2f}  <= {think_gate:g}; per run: "
              + ", ".join(f"{r['think_p95_us']:.2f}" for r in results)
              + f"; the step p95 is reported against {step_gate['open/20']:g}")
        if think > think_gate:
            failures.append(f"{config}: think p95 {think:.2f} > {think_gate:g}")
        active = statistics.median(r["bots_active"] for r in results)
        print(f"    bots active (non-neutral inputs): {active:.4f}  >= {active_floor:g}")
        if not active >= active_floor:
            failures.append(f"{config}: bots_active {active:.4f} < {active_floor:g}")
    if not gated:
        continue
    if step > step_gate[config]:
        failures.append(f"{config}: step p95 {step:.2f} > {step_gate[config]:g}")
    if replay > replay_gate:
        failures.append(f"{config}: replay19 p95 {replay:.2f} > {replay_gate:g}")
    if step_gate[config] == 150.0 and live != [64]:  # the cap rows
        failures.append(f"{config}: live_entities_end {live_text}, not 64 in every run (R13)")

for failure in failures:
    print(f"bench-sim: FAIL: {failure}")
sys.exit(1 if failures else 0)
EOF

if ((status == 0)); then
    echo "bench-sim: PASS (valid only if the machine was quiet: see the load and idle figures above)"
else
    echo "bench-sim: FAIL"
fi
exit "$status"
