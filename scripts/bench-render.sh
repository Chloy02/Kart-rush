#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The render benchmark (M7 Task 4; spec section 9.2, ADR-001's R1 criterion): p95 frame time and p95 GPU time at most
# 13 ms, fullscreen at 1080p on the dev laptop, on the busiest arena with 8 karts. The owner's real-GPU run is
#
#   KR_ALLOW_WINDOW=1 scripts/bench-render.sh
#
# It builds kartrush in the release preset (as bench-sim.sh does), then plays RUNS (3) practice matches of SECONDS (90)
# each, as M2's exit check did: --fullscreen at the monitor's mode, --no-vsync, D12's render scale 1.0, and here
# --arena sky-docks --karts 8: the player and 7 normal bots in v1's combat. Sky Docks is the busiest arena: the most draw
# calls (59 against 51 and 44 at a spawn), the most props, and the slowest of the three under llvmpipe. The player's kart
# holds its spawn and taps fire every 60 frames, so the bots fight around it in view (off-screen it was wrecked 10% of
# the time; --autodrive, whose driver knows Proving Grounds only, 35%, and a held circle 55%). Each run writes
# --frame-report build/bench-render/runN.json and screenshots 600, 3,000 and 12,000 frames after the sync into
# build/bench-render/runN/. The verdict is on the medians over the runs of the frame p95 and the GPU p95, each against
# 13 ms; PASS also needs every run to have GPU timings, no GL error, fullscreen, a scene of 1080 rows and a render
# scale of 1.0 (the game's settings can lower it). The figures are valid under D21's conditions: AC power, the
# balanced power profile, nothing else running; each run's line prints the profile and the AC state it saw. About
# RUNS x (SECONDS + 5) s hands-off, with the game's sound on.
#
# Rule P8: it opens a fullscreen window on the display, so it refuses (exit 5) unless KR_ALLOW_WINDOW=1, which only the
# owner sets. --offscreen WxH runs each match under scripts/offscreen.sh on a private Xvfb of that size instead, which
# needs no KR_ALLOW_WINDOW: that proves the script, and its llvmpipe timings mean nothing.
#
# Usage: [KR_ALLOW_WINDOW=1] scripts/bench-render.sh [--seconds N] [--runs N] [--arena NAME] [--offscreen WxH]
#        scripts/bench-render.sh --self-test    (the verdict's own cases, on made-up reports; opens nothing)
# Exit status: 0 PASS, 1 FAIL, 2 it could not run, 5 refused (P8).
set -euo pipefail
export LC_ALL=C

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"
export PATH="$root/.tools/venv/bin:$PATH" # the pinned cmake and ninja, as in bench-sim.sh
out="$root/build/bench-render"
kartrush="$root/build/release/bin/kartrush"
seconds=90 runs=3 arena=sky-docks offscreen="" mode=judge

die() {
    printf 'bench-render: error: %s\n' "$*" >&2
    exit 2
}

while (($#)); do
    case "$1" in
    --seconds | --runs | --arena | --offscreen)
        (($# >= 2)) || die "$1 needs a value"
        case "$1" in
        --seconds) seconds=$2 ;;
        --runs) runs=$2 ;;
        --arena) arena=$2 ;;
        --offscreen) offscreen=$2 ;;
        esac
        shift 2
        ;;
    --self-test)
        mode=self-test
        shift
        ;;
    *) die "unknown argument '$1' (usage: [--seconds N] [--runs N] [--arena NAME] [--offscreen WxH] | --self-test)" ;;
    esac
done
[[ "$seconds" =~ ^[0-9]+$ ]] && ((seconds >= 10 && seconds <= 590)) || die "--seconds is 10 to 590, not '$seconds'"
[[ "$runs" =~ ^[0-9]+$ ]] && ((runs >= 1 && runs <= 9)) || die "--runs is 1 to 9, not '$runs'"
[[ -z "$offscreen" || "$offscreen" =~ ^[0-9]+x[0-9]+$ ]] || die "--offscreen is WxH, not '$offscreen'"

python="$root/.tools/venv/bin/python3"
[[ -x "$python" ]] || python=$(command -v python3) || die "no python3 (run scripts/bootstrap-tools.sh)"

# judge MODE [REPORT...]: the verdict on the reports (judge), or its own cases (self-test). Exit 0 PASS, 1 FAIL.
judge() {
    "$python" -I - "$@" <<'EOF'
import json
import statistics
import sys

LIMIT_MS = 13.0


def verdict(reports):
    """The lines to print and whether the runs pass, from the frame reports' dicts."""
    lines, problems = [], []
    for n, r in enumerate(reports, 1):
        frame, gpu = r["frame_ms"], r["gpu_ms"]
        system = r.get("system", {})
        lines.append(
            f"run {n}: frame p95 {frame['p95']:.2f} ms, GPU p95 {gpu['total']['p95']:.2f} ms; {frame['n']} frames"
            f" over {r['measure_s']:.1f} s; {r['gl']['renderer']}; {r['mode']}, scene {r['scene_target'][0]}x"
            f"{r['scene_target'][1]}, render scale {r['render_scale']:g}; {r['karts']} karts,"
            f" {r['scene']['draw_calls']} draw calls; {r['gl_errors_frames']} GL error frames;"
            f" power profile {system.get('platform_profile') or '?'}, AC {system.get('ac_online') or '?'}")
        if frame["n"] == 0:
            problems.append(f"run {n}: no frames were measured")
        if not gpu["available"]:
            problems.append(f"run {n}: no GPU timings (the GL context has no timer queries)")
        if r["gl_errors_frames"] != 0:
            problems.append(f"run {n}: {r['gl_errors_frames']} frames had GL errors")
        if r["mode"] != "fullscreen":
            problems.append(f"run {n}: the window is {r['mode']}, not fullscreen")
        if r["scene_target"][1] != 1080:
            problems.append(f"run {n}: the scene is {r['scene_target'][1]} rows, not 1080 (spec 9.2 is at 1080p)")
        if r["render_scale"] != 1.0:
            problems.append(f"run {n}: render scale {r['render_scale']:g}, not D12's 1.0 (the game's settings)")
        if r["criterion"]["looks_refresh_limited"]:
            lines.append(f"run {n}: note: the frames look refresh-limited, so the GPU p95 is the one to trust (R1)")
    frame_p95 = statistics.median(r["frame_ms"]["p95"] for r in reports)
    gpu_p95 = statistics.median(r["gpu_ms"]["total"]["p95"] for r in reports)
    lines.append(f"median of {len(reports)} run(s): frame p95 {frame_p95:.2f} ms, GPU p95 {gpu_p95:.2f} ms,"
                 f" each against {LIMIT_MS:g} ms")
    if frame_p95 > LIMIT_MS:
        problems.append(f"frame p95 {frame_p95:.2f} ms > {LIMIT_MS:g} ms")
    if gpu_p95 > LIMIT_MS:
        problems.append(f"GPU p95 {gpu_p95:.2f} ms > {LIMIT_MS:g} ms")
    return lines + [f"FAIL: {p}" for p in problems], not problems


def self_test():
    def report(frame=5.0, gpu=4.0, **changes):
        r = {"frame_ms": {"n": 20000, "p95": frame}, "gpu_ms": {"available": True, "total": {"p95": gpu}},
             "measure_s": 87.0, "gl": {"renderer": "test"}, "mode": "fullscreen", "scene_target": [1920, 1080],
             "render_scale": 1.0, "karts": 8, "scene": {"draw_calls": 59}, "gl_errors_frames": 0,
             "criterion": {"looks_refresh_limited": False}}
        r.update(changes)
        return r

    cases = [
        ("three good runs pass", [report()] * 3, True),
        ("at the limit passes", [report(frame=13.0, gpu=13.0)], True),
        ("one disturbed run of three does not decide", [report(frame=30.0), report(), report()], True),
        ("a frame p95 over the limit fails", [report(frame=13.01)] * 3, False),
        ("a GPU p95 over the limit fails", [report(gpu=13.5)] * 3, False),
        ("no GPU timings fail", [report(gpu_ms={"available": False, "total": {"p95": 0.0}})], False),
        ("a GL error fails", [report(gl_errors_frames=1)], False),
        ("a window fails", [report(mode="windowed")], False),
        ("720 rows fail", [report(scene_target=[1280, 720])], False),
        ("a lowered render scale fails", [report(render_scale=0.75)], False),
        ("no frames fail", [report(frame_ms={"n": 0, "p95": 0.0})], False),
    ]
    wrong = [name for name, reports, want in cases if verdict(reports)[1] != want]
    for name in wrong:
        print(f"bench-render: self-test: WRONG: {name}")
    print(f"bench-render: self-test: {len(cases) - len(wrong)} of {len(cases)} cases right")
    return not wrong


if sys.argv[1] == "self-test":
    sys.exit(0 if self_test() else 1)
reports = []
for path in sys.argv[2:]:
    with open(path, encoding="utf-8") as f:
        reports.append(json.load(f))
lines, ok = verdict(reports)
for line in lines:
    print(f"bench-render: {line}")
print("bench-render: PASS" if ok else "bench-render: FAIL")
sys.exit(0 if ok else 1)
EOF
}

if [[ "$mode" == self-test ]]; then
    judge self-test && exit 0 || exit 1
fi

# Rule P8, before anything is built or opened.
if [[ -z "$offscreen" && "${KR_ALLOW_WINDOW:-}" != 1 ]]; then
    echo "bench-render: refusing to open a fullscreen window on this display (rule P8): the owner runs it as" \
        "KR_ALLOW_WINDOW=1 scripts/bench-render.sh; an off-screen proof is --offscreen WxH" >&2
    exit 5
fi

mkdir -p "$out"
rm -rf "$out"/run* "$out/drive.txt"
echo "== build: release preset, kartrush (log: $out/build.log)"
# As bench-sim.sh: the phase timers off explicitly, so that a profiling configure cannot stay in the cache.
if ! { cmake --preset release -DKR_SIM_PHASE_TIMERS=OFF && cmake --build --preset release --target kartrush; } \
    >"$out/build.log" 2>&1; then
    tail -n 30 "$out/build.log" >&2
    die "the release build failed"
fi

# The drive: hold the spawn, tap fire every 60 frames (enough taps for 1,000 fps), three screenshots. No quit: the
# run ends at --seconds.
{
    echo 'wait-synced 600'
    for ((tap = 1; tap <= seconds * 1000 / 60; tap++)); do
        printf '%s\n' 'tap space 2' 'wait 60'
        case $tap in 10 | 50 | 200) echo "screenshot busy-$((tap * 60))" ;; esac
    done
} >"$out/drive.txt"

launch=()
if [[ -n "$offscreen" ]]; then
    launch=(env OFFSCREEN_TIMEOUT=$((seconds + 120)) scripts/offscreen.sh --size "$offscreen")
fi
reports=()
for ((run = 1; run <= runs; run++)); do
    echo "== run $run of $runs: $arena, 8 karts, $seconds s, fullscreen${offscreen:+ on a private ${offscreen} Xvfb}" \
        "(load $(cut -d' ' -f1 /proc/loadavg))"
    if [[ -n "$offscreen" ]]; then # P12: the private HOME's settings and profile start from the defaults
        rm -rf build/offscreen/env/home/.config/kartrush build/offscreen/env/home/.local/share/kartrush
    fi
    status=0
    "${launch[@]}" "$kartrush" --practice --arena "$arena" --karts 8 --match-seconds 600 --fullscreen --no-vsync \
        --render-scale 1.0 --seconds "$seconds" --script "$out/drive.txt" --frame-report "$out/run$run.json" \
        --screenshot-dir "$out/run$run" >"$out/run$run.log" 2>&1 || status=$?
    if ((status != 0)) || [[ ! -s "$out/run$run.json" ]]; then
        tail -n 20 "$out/run$run.log" >&2
        die "run $run: kartrush exited $status (log: $out/run$run.log)"
    fi
    reports+=("$out/run$run.json")
done
echo "== screenshots for the review: $out/run*/busy-*.png"
judge judge "${reports[@]}"
