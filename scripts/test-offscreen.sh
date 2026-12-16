#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The off-screen gate, check-all's `offscreen` step. The dev build's kartrush runs only
# under scripts/offscreen.sh (a private Xvfb, llvmpipe, a scrubbed environment), never on
# the owner's display, and this script judges what it wrote:
#   boot   --fixed-step at 1280 x 720 with tests/fixtures/game/boot.txt (wait 60,
#          screenshot boot, wait 59, quit) and --frames 120: exit status 0; every line
#          of the telemetry is JSON, one for each of frames 1 to 120 and then the summary;
#          the summary says 120 frames and 0 GL errors; and boot.png exists.
#   smoke  the 8-kart drive smoke: --fixed-step --scripted-karts --karts 8 --size 640x360
#          --frames 900 with tests/fixtures/game/drive-smoke.txt (wait-synced 300, press w,
#          wait 450, quit), M3's karts so that the bots (M4 D13) cannot change seat 0's drive.
#          Exit status 0; synced by frame 300; on the last frame 8 karts active, seat 0
#          among them; seat 0 reached 8 m/s and ends at least 15 m from its spawn (the
#          summary's spawn: [x, z, yaw]), measured from the spawn rather than along its
#          heading because seat 4 starts 12 m ahead, facing it, and a crash can turn it
#          aside; after sync no frame-to-frame jump of seat 0's rendered position over 2 m
#          (one tick per frame, so any such jump is real); the summary says 0 GL errors and
#          0 owner-thread violations on the client and on the server.
#   smoke-realtime  not with --quick: the same run with neither --fixed-step nor
#          --scripted-karts, so through the server thread on the wall clock with the game's
#          defaults: combat on, and 7 bots thinking on that thread (M4 D13). Gated: exit
#          0, synced by frame 300, 8 karts active, seat 0 reached 8 m/s, 0 GL errors, 0
#          owner-thread violations. Reported only: resyncs, corrections and frame times.
#   combat the combat smoke (M3): --fixed-step --autodrive --armed-karts --match-seconds 30
#          --karts 8 --size 640x360 with tests/fixtures/game/combat-smoke.txt (wait-synced
#          300, wait 600, screenshot combat, wait 1500, quit), so every kart fires, through
#          the whole 30 s match, the winner and into the results. Exit status 0; on the last
#          frame at least 1 confirmed pickup, entity spawned and wreck, and 1 respawn;
#          match_over and the results overlay; cancel_then_play 0; the summary says 0 GL
#          errors and 0 owner-thread violations; combat.png (mid-match, for the review)
#          exists. Reported: the counts, and the frames seat 0 spent wrecked (the death
#          camera).
#   bots   the bots smoke (M4 D13): the combat smoke's run without --armed-karts, so against
#          7 normal bots, the default opponents, with tests/fixtures/game/bots-smoke.txt (the
#          same waits, screenshot bots). Structural only, as the bots' behaviour is gated in
#          tests/bots: exit 0; synced by frame 300; on the last frame 8 karts active,
#          match_over and the results overlay; cancel_then_play 0; 0 GL errors and 0
#          owner-thread violations; bots.png (mid-match, for the review) exists. Reported:
#          the combat smoke's counts. Both runs are also gated on the sync and the 8 karts.
#   again  D13's play again (review M1, M3): --fixed-step --karts 2 --match-seconds 10
#          --size 640x360 with tests/fixtures/game/play-again.txt: at the results, Alt + Enter
#          with Alt let go first, then Enter 60 frames later. Exit status 0; the log says
#          "fullscreen on" (Alt + Enter was seen) and has the P9 line; the results overlay
#          shows, and the tick goes back exactly once, at least 60 frames after the results
#          first show (so not on Alt + Enter); the telemetry's match goes from 1 to 2 there (a
#          new seed, review M4); on the last frame the new match is synced, not over, with
#          no results and a tick under 100; the summary says 0 GL errors and 0
#          owner-thread violations. Its opponent is a bot, so play again reuses the cached
#          navigation graph (M4 D20).
#   host   not with --quick, M5 D21's host smoke, in real time: --host --bind 127.0.0.1
#          --port 0 --autodrive --match-seconds 20 --seconds 45 --size 640x360 with
#          tests/fixtures/game/host-smoke.txt, on loopback only (B3: never 0.0.0.0 or UDP 47830
#          here), so the log must say "hosting on 127.0.0.1:" and "LAN discovery on 127.0.0.1:".
#          Exit 0; the P9 line; the telemetry's phase shows the lobby before the first match,
#          then the match synced and over (match_over), then the lobby again; the summary says 0
#          GL errors and 0 client owner-thread violations (the room's server runs on the room
#          thread, which reports no count); lobby.png and match.png exist, for the review.
#          Reported: when each came, and the match's resyncs and corrections.
#   golden the goldens (D14): --fixed-step --scripted-karts (M3's karts, so that M4's bots
#          change no golden) --karts 8 --size 640x360 --render-scale 1.0 with
#          tests/fixtures/game/golden.txt, whose spawn.png and drive.png must match
#          tests/fixtures/render/ (kartrush --compare-images) exactly when this run's renderer
#          is the one in goldens.json, under D14's tolerance otherwise; and the
#          same at --render-scale 0.75, whose drive.png must equal the 1.0 run's exactly
#          inside the HUD's Status panel (the summary's hud_status_panel). Both runs: exit
#          0, 0 GL errors, framebuffer [640, 360] (below SetWindowMinSize, which only Xvfb's
#          lack of a window manager allows). A failed match prints this run's GL renderer
#          and version beside the fixtures' (tests/fixtures/render/goldens.json).
#   fullscreen  the integrated renderer's resize path and the frame report (review m2):
#          --fixed-step on a 1600 x 900 Xvfb with the game at --size 1280x720 and
#          --frame-report, its script written to build/offscreen/fullscreen.txt
#          (wait-synced 300, tap f11, wait 5, screenshot full, quit). Exit 0, 0 GL errors;
#          the report's mode "fullscreen", framebuffer [1600, 900], scene_target the
#          framebuffer times render_scale, and gpu_ms.available true exactly when the GL
#          context has timestamp bits; full.png is 1600 x 900. Not gpu_ms.ui: 0 on llvmpipe.
#   guard  rule P8's window guard, wired into the game: started by an agent
#          (CLAUDECODE=1) with no private display, kartrush exits 5 and prints the
#          refusal. Safe even with a broken guard: under env -i there is no DISPLAY and no
#          XDG_RUNTIME_DIR, so the X11-only GLFW reaches no display, and a broken guard
#          shows as exit 4, never as a window.
# Earlier runs' files are deleted first, so that none of them can pass this run. A run
# whose output says "Xvfb failed to start" (xvfb-run -a racing another copy for a
# display) is tried again, up to 3 times in all, 1 to 3 s apart.
#
# Usage: scripts/test-offscreen.sh [--quick] [--record]
#   --quick   leaves out the runs in real time (smoke-realtime, host); check-all --quick passes it
#             on. The other runs are --fixed-step, in virtual time, so other load on the
#             machine changes nothing in them.
#   --record  rewrites the goldens (spawn.png, drive.png) and goldens.json from this run
#             instead of comparing with them. Only for a deliberate visual change, with the
#             reason in that change's report and in goldens.json's "note", which a
#             recording keeps: edit it by hand to give the new reason.
# Exit status: 0 pass, 1 a check failed, 2 it could not run.
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out=build/offscreen
kartrush=build/dev/bin/kartrush
python=.tools/venv/bin/python3
fixtures=tests/fixtures/render

die() {
    echo "test-offscreen: FAIL (could not run: $*)"
    exit 2
}

quick=0 record=0
for arg in "$@"; do
    case "$arg" in
    --quick) quick=1 ;;
    --record) record=1 ;;
    *)
        echo "usage: scripts/test-offscreen.sh [--quick] [--record]" >&2
        exit 2
        ;;
    esac
done

cd "$root" || die "cannot enter $root"
[[ -x "$kartrush" ]] || die "$kartrush is missing; build the dev preset first"
[[ -x "$python" ]] || die "$python is missing; run scripts/bootstrap-tools.sh"
mkdir -p "$out" && rm -rf "$out/shots" && rm -f "$out"/*.jsonl "$out"/*.json "$out"/*.log || die "cannot clear $out"

problems=()
notes=()

# offscreen LOG ARGS...: scripts/offscreen.sh ARGS, its output in LOG and its exit status in $status.
offscreen() {
    local log=$1 attempt
    shift
    for attempt in 1 2 3; do
        scripts/offscreen.sh "$@" >"$log" 2>&1
        status=$?
        grep -q 'Xvfb failed to start' "$log" || return 0
        if ((attempt < 3)); then
            sleep $((1 + RANDOM % 3))
        fi
    done
}

# --- boot -------------------------------------------------------------------------------------

offscreen "$out/boot.log" --size 1280x720 "$kartrush" --fixed-step --size 1280x720 --frames 120 \
    --script tests/fixtures/game/boot.txt --telemetry "$out/boot.jsonl" --screenshot-dir "$out/shots"
((status == 0)) || problems+=("boot: exit status $status, wanted 0 (see $out/boot.log)")
# P9: App itself must refuse audio here (AudioGuardTest covers only the pure audioRefusal).
grep -q 'no sound: rule P9' "$out/boot.log" ||
    problems+=("boot: no 'no sound: rule P9' line: audio was not refused (see $out/boot.log)")
if [[ -f "$out/boot.jsonl" ]]; then
    why=$("$python" -I - "$out/boot.jsonl" 120 <<'EOF'
import json, sys

path, frames = sys.argv[1], int(sys.argv[2])
try:
    with open(path, encoding="utf-8") as file:
        lines = [json.loads(line) for line in file]
except (OSError, ValueError) as error:
    print(f"the telemetry is not JSON lines: {error}")
    sys.exit(1)
problems = []
numbers = [line.get("frame") for line in lines[:-1]]
if numbers != list(range(1, frames + 1)):
    problems.append(f"the frame lines are not frames 1 to {frames}")
summary = lines[-1].get("summary") if lines else None
if not isinstance(summary, dict):
    problems.append("the last line is not the summary")
else:
    for key, want in (("frames", frames), ("gl_errors", 0), ("exit", 0)):
        if summary.get(key) != want:
            problems.append(f"the summary's {key} is {summary.get(key)}, wanted {want}")
    print(f"{summary.get('gl_renderer')}, {summary.get('framebuffer')}", file=sys.stderr)
print("; ".join(problems))
sys.exit(1 if problems else 0)
EOF
    ) || problems+=("boot: ${why:-the telemetry check failed}")
else
    problems+=("boot: no telemetry in $out/boot.jsonl (see $out/boot.log)")
fi
[[ -f "$out/shots/boot.png" ]] || problems+=("boot: no screenshot $out/shots/boot.png")

# --- smoke ------------------------------------------------------------------------------------

# smoke NAME MODE [OPTION...]: the 8-kart drive smoke with the OPTIONs, its telemetry in
# NAME.jsonl, judged by MODE's gates: fixed (--fixed-step) or realtime.
smoke() {
    local name=$1 mode=$2 why
    shift 2
    offscreen "$out/$name.log" --size 640x360 "$kartrush" "$@" --karts 8 --size 640x360 --frames 900 \
        --script tests/fixtures/game/drive-smoke.txt --telemetry "$out/$name.jsonl"
    ((status == 0)) || problems+=("$name: exit status $status, wanted 0 (see $out/$name.log)")
    if [[ ! -f "$out/$name.jsonl" ]]; then
        problems+=("$name: no telemetry in $out/$name.jsonl (see $out/$name.log)")
    elif why=$("$python" -I - "$out/$name.jsonl" "$mode" <<'EOF'
import json, math, statistics, sys

try:
    with open(sys.argv[1], encoding="utf-8") as file:
        lines = [json.loads(line) for line in file]
except (OSError, ValueError) as error:
    print(f"the telemetry is not JSON lines: {error}")
    sys.exit(1)
fixed = sys.argv[2] == "fixed"
frames = lines[:-1]
summary = lines[-1].get("summary") if lines else None
if not frames or not isinstance(summary, dict):
    print("no frame lines, or no summary after them")
    sys.exit(1)
problems = []
synced = next((line.get("frame") for line in frames if line.get("synced") is True), None)
if synced is None or synced > 300:
    problems.append(f"not synced by frame 300 (synced at {synced})")
last = frames[-1]
if last.get("karts_active") != 8:
    problems.append(f"{last.get('karts_active')} karts active on the last frame, wanted 8")
if last.get("seat") != 0 or last.get("active") is not True:
    problems.append(f"seat 0 is not active (seat {last.get('seat')}, active {last.get('active')})")
top = max(line.get("speed") or 0.0 for line in frames)
if not top >= 8.0:
    problems.append(f"seat 0 reached {top:.2f} m/s, wanted at least 8")
for key in ("gl_errors", "exit", "client_owner_thread_violations", "server_owner_thread_violations"):
    if summary.get(key) != 0:
        problems.append(f"the summary's {key} is {summary.get(key)}, wanted 0")
note = f"synced at frame {synced}, {top:.1f} m/s"
if fixed:
    try:
        x, z, _ = summary["spawn"]
        moved = math.hypot(last["x"] - x, last["z"] - z)
    except (KeyError, TypeError, ValueError) as error:
        problems.append(f"no distance from the spawn ({error!r})")
    else:
        note += f", {moved:.1f} m from the spawn"
        if not moved >= 15.0:  # also false for NaN
            problems.append(f"seat 0 ended {moved:.2f} m from its spawn, wanted at least 15")
    # Seat 0's rendered positions on consecutive frames, both after sync with the kart in the match.
    jump, previous, steps = 0.0, None, 0
    for line in frames:
        here = line.get("rendered") if line.get("synced") is True and line.get("active") is True else None
        try:
            if here is not None and previous is not None:
                step = math.dist(here, previous)
                if not step <= 2.0:  # also true for NaN
                    problems.append(f"seat 0's rendered position jumped {step:.2f} m at frame {line.get('frame')}")
                    break
                jump = max(jump, step)
                steps += 1
        except (TypeError, ValueError) as error:
            problems.append(f"no rendered position at frame {line.get('frame')} ({error!r})")
            break
        previous = here
    note += f", largest rendered step {jump:.2f} m over {steps} steps"
    if steps < 400:  # W is held for 450 frames after sync: a missing "rendered" must not pass (wave-B review I2)
        problems.append(f"only {steps} rendered steps to check, wanted at least 400")
else:
    times = [line.get("t") for line in frames]
    try:
        steps = sorted(1000.0 * (b - a) for a, b in zip(times, times[1:]))
        note += (f", {last.get('resyncs')} resyncs, {last.get('corrections')} corrections, frame ms median "
                 f"{statistics.median(steps):.1f} p95 {steps[int(0.95 * (len(steps) - 1))]:.1f} max {steps[-1]:.1f}")
    except (TypeError, ValueError, IndexError, statistics.StatisticsError) as error:
        note += f", no frame times ({error!r})"
if problems:
    print("; ".join(problems))
    sys.exit(1)
print(note)
EOF
    ); then
        notes+=("$name: $why")
    else
        problems+=("$name: ${why:-the telemetry check failed}")
    fi
}

smoke smoke fixed --fixed-step --scripted-karts
((quick)) || smoke smoke-realtime realtime

# --- combat and bots --------------------------------------------------------------------------

# match NAME [OPTION...]: a 30 s match with seat 0 on autodrive and the OPTIONs, scripted by
# tests/fixtures/game/NAME-smoke.txt, its telemetry in NAME.jsonl and its screenshot NAME.png.
# combat needs at least 1 of each count; bots only reports them (M4 Task 7).
match() {
    local name=$1 why
    shift
    offscreen "$out/$name.log" --size 640x360 "$kartrush" --fixed-step --autodrive "$@" --match-seconds 30 \
        --karts 8 --size 640x360 --frames 2400 --script "tests/fixtures/game/$name-smoke.txt" \
        --telemetry "$out/$name.jsonl" --screenshot-dir "$out/shots/$name"
    ((status == 0)) || problems+=("$name: exit status $status, wanted 0 (see $out/$name.log)")
    [[ -f "$out/shots/$name/$name.png" ]] || problems+=("$name: no screenshot $out/shots/$name/$name.png")
    if [[ ! -f "$out/$name.jsonl" ]]; then
        problems+=("$name: no telemetry in $out/$name.jsonl (see $out/$name.log)")
    elif why=$("$python" -I - "$out/$name.jsonl" "$name" <<'EOF'
import json, sys

try:
    with open(sys.argv[1], encoding="utf-8") as file:
        lines = [json.loads(line) for line in file]
except (OSError, ValueError) as error:
    print(f"the telemetry is not JSON lines: {error}")
    sys.exit(1)
frames = lines[:-1]
summary = lines[-1].get("summary") if lines else None
if not frames or not isinstance(summary, dict):
    print("no frame lines, or no summary after them")
    sys.exit(1)
problems = []
synced = next((line.get("frame") for line in frames if line.get("synced") is True), None)
if synced is None or synced > 300:
    problems.append(f"not synced by frame 300 (synced at {synced})")
last = frames[-1]
if last.get("karts_active") != 8:
    problems.append(f"{last.get('karts_active')} karts active on the last frame, wanted 8")
counts = {key: last.get(key) for key in ("pickups", "entities", "wrecks", "respawns")}
for key, value in counts.items():
    if sys.argv[2] == "combat" and not (isinstance(value, int) and value >= 1):
        problems.append(f"{key} is {value} on the last frame, wanted at least 1")
for key in ("match_over", "results"):
    if last.get(key) is not True:
        problems.append(f"{key} is {last.get(key)} on the last frame, wanted true")
if last.get("cancel_then_play") != 0:
    problems.append(f"cancel_then_play is {last.get('cancel_then_play')}, wanted 0")
for key in ("gl_errors", "exit", "client_owner_thread_violations", "server_owner_thread_violations"):
    if summary.get(key) != 0:
        problems.append(f"the summary's {key} is {summary.get(key)}, wanted 0")
if problems:
    print("; ".join(problems))
    sys.exit(1)
wrecked = sum(1 for line in frames if line.get("life") == "wrecked")
over = next((line.get("frame") for line in frames if line.get("match_over") is True), None)
shown = next((line.get("frame") for line in frames if line.get("results") is True), None)
print(", ".join(f"{value} {key}" for key, value in counts.items()) +
      f", {last.get('plays')} plays, {last.get('cancels')} cancels, seat 0 wrecked for {wrecked} frames, over at "
      f"frame {over}, results from frame {shown}")
EOF
    ); then
        notes+=("$name: $why")
    else
        problems+=("$name: ${why:-the telemetry check failed}")
    fi
}

match combat --armed-karts # M3's armed scripted karts: every kart fires
match bots                 # M4 D13: the default opponents, 7 normal bots

# --- again ------------------------------------------------------------------------------------

offscreen "$out/again.log" --size 640x360 "$kartrush" --fixed-step --karts 2 --match-seconds 10 --size 640x360 \
    --frames 1200 --script tests/fixtures/game/play-again.txt --telemetry "$out/again.jsonl"
((status == 0)) || problems+=("again: exit status $status, wanted 0 (see $out/again.log)")
grep -q 'fullscreen on' "$out/again.log" ||
    problems+=("again: no 'fullscreen on' line: the script's Alt + Enter was not seen (see $out/again.log)")
grep -q 'no sound: rule P9' "$out/again.log" || problems+=("again: no 'no sound: rule P9' line (see $out/again.log)")
if [[ ! -f "$out/again.jsonl" ]]; then
    problems+=("again: no telemetry in $out/again.jsonl (see $out/again.log)")
elif why=$("$python" -I - "$out/again.jsonl" <<'EOF'
import json, sys

try:
    with open(sys.argv[1], encoding="utf-8") as file:
        lines = [json.loads(line) for line in file]
except (OSError, ValueError) as error:
    print(f"the telemetry is not JSON lines: {error}")
    sys.exit(1)
frames = lines[:-1]
summary = lines[-1].get("summary") if lines else None
if not frames or not isinstance(summary, dict):
    print("no frame lines, or no summary after them")
    sys.exit(1)
problems = []
shown = next((i for i, line in enumerate(frames) if line.get("results") is True), None)
resets = [i for i in range(1, len(frames)) if frames[i].get("tick", 0) < frames[i - 1].get("tick", 0)]
if shown is None:
    problems.append("the results never showed")
elif len(resets) != 1:
    problems.append(f"the tick went back {len(resets)} times, wanted once (Enter's new match)")
else:
    reset = resets[0]
    if reset - shown < 60:
        problems.append(f"the new match began {reset - shown} frames after the results showed, before the script's "
                        "Enter: Alt + Enter played again")
    if (frames[reset - 1].get("match"), frames[reset].get("match")) != (1, 2):
        problems.append(f"the match went from {frames[reset - 1].get('match')} to {frames[reset].get('match')}, "
                        "wanted 1 to 2")
last = frames[-1]
if not (last.get("synced") is True and last.get("results") is False and last.get("match_over") is False
        and isinstance(last.get("tick"), int) and last["tick"] < 100):
    problems.append(f"the last frame is not a new match under way: synced {last.get('synced')}, results "
                    f"{last.get('results')}, match_over {last.get('match_over')}, tick {last.get('tick')}")
for key in ("gl_errors", "exit", "client_owner_thread_violations", "server_owner_thread_violations"):
    if summary.get(key) != 0:
        problems.append(f"the summary's {key} is {summary.get(key)}, wanted 0")
if problems:
    print("; ".join(problems))
    sys.exit(1)
print(f"results from frame {frames[shown].get('frame')}, Alt + Enter ignored, Enter's new match (match 2) from "
      f"frame {frames[resets[0]].get('frame')}, synced again by frame {last.get('frame')}")
EOF
); then
    notes+=("again: $why")
else
    problems+=("again: ${why:-the telemetry check failed}")
fi

# --- host -------------------------------------------------------------------------------------

if ((quick == 0)); then
    offscreen "$out/host.log" --size 640x360 "$kartrush" --host --bind 127.0.0.1 --port 0 --autodrive \
        --match-seconds 20 --seconds 45 --size 640x360 --script tests/fixtures/game/host-smoke.txt \
        --telemetry "$out/host.jsonl" --screenshot-dir "$out/shots/host"
    ((status == 0)) || problems+=("host: exit status $status, wanted 0 (see $out/host.log)")
    for line in 'no sound: rule P9' 'hosting on 127\.0\.0\.1:' 'LAN discovery on 127\.0\.0\.1:'; do
        grep -q "$line" "$out/host.log" || problems+=("host: no '$line' line in $out/host.log")
    done
    for shot in lobby match; do
        [[ -f "$out/shots/host/$shot.png" ]] || problems+=("host: no screenshot $out/shots/host/$shot.png")
    done
    if [[ ! -f "$out/host.jsonl" ]]; then
        problems+=("host: no telemetry in $out/host.jsonl (see $out/host.log)")
    elif why=$("$python" -I - "$out/host.jsonl" <<'EOF'
import json, sys

try:
    with open(sys.argv[1], encoding="utf-8") as file:
        lines = [json.loads(line) for line in file]
except (OSError, ValueError) as error:
    print(f"the telemetry is not JSON lines: {error}")
    sys.exit(1)
frames = lines[:-1]
summary = lines[-1].get("summary") if lines else None
if not frames or not isinstance(summary, dict):
    print("no frame lines, or no summary after them")
    sys.exit(1)
problems = []


def first(test, start=0):
    return next((i for i in range(start, len(frames)) if test(frames[i])), None)


lobby = first(lambda line: line.get("phase") == "lobby")
match = first(lambda line: line.get("in_match") is True)
synced = first(lambda line: line.get("in_match") is True and line.get("synced") is True)
over = first(lambda line: line.get("match_over") is True)
back = first(lambda line: line.get("phase") == "lobby", over) if over is not None else None
if lobby is None or match is None or lobby > match:
    problems.append(f"the lobby did not show before the first match (lobby at {lobby}, match at {match})")
if synced is None:
    problems.append("the match never synced")
if over is None:
    problems.append("the match was never over (match_over)")
elif back is None:
    problems.append("the lobby did not come back after the match")
for key in ("gl_errors", "exit", "client_owner_thread_violations"):
    if summary.get(key) != 0:
        problems.append(f"the summary's {key} is {summary.get(key)}, wanted 0")
if problems:
    print("; ".join(problems))
    sys.exit(1)
end = frames[back - 1]
print(f"lobby at {frames[lobby]['t']:.1f} s, synced at {frames[synced]['t']:.1f} s, over at {frames[over]['t']:.1f} s, "
      f"back in the lobby at {frames[back]['t']:.1f} s; {end.get('resyncs')} resyncs, {end.get('corrections')} "
      f"corrections, {summary.get('matches')} matches started, {len(frames)} frames")
EOF
    ); then
        notes+=("host: $why")
    else
        problems+=("host: ${why:-the telemetry check failed}")
    fi
fi

# --- golden -----------------------------------------------------------------------------------

# golden NAME SCALE: the golden script at --render-scale SCALE, its screenshots in shots/NAME/.
# Sets $panel to the summary's hud_status_panel as x,y,w,h and $renderer to its GL renderer and
# version, or leaves both empty when the run failed its checks.
golden() {
    local name=$1 scale=$2 why
    panel="" renderer=""
    offscreen "$out/$name.log" --size 640x360 "$kartrush" --fixed-step --scripted-karts --karts 8 --size 640x360 \
        --render-scale "$scale" --script tests/fixtures/game/golden.txt --telemetry "$out/$name.jsonl" \
        --screenshot-dir "$out/shots/$name"
    ((status == 0)) || problems+=("$name: exit status $status, wanted 0 (see $out/$name.log)")
    if [[ ! -f "$out/$name.jsonl" ]]; then
        problems+=("$name: no telemetry in $out/$name.jsonl (see $out/$name.log)")
        return
    fi
    if ! why=$("$python" -I - "$out/$name.jsonl" <<'EOF'
import json, sys

try:
    with open(sys.argv[1], encoding="utf-8") as file:
        summary = json.loads(file.readlines()[-1])["summary"]
except (OSError, ValueError, IndexError, KeyError, TypeError) as error:
    print(f"no summary in the telemetry ({error!r})")
    sys.exit(1)
problems = []
for key, want in (("exit", 0), ("gl_errors", 0), ("framebuffer", [640, 360])):
    if summary.get(key) != want:
        problems.append(f"the summary's {key} is {summary.get(key)}, wanted {want}")
panel = summary.get("hud_status_panel")
if not (isinstance(panel, list) and len(panel) == 4 and all(isinstance(v, int) for v in panel)
        and panel[2] > 0 and panel[3] > 0):
    problems.append(f"the summary's hud_status_panel is {panel}, wanted [x, y, w, h]")
if problems:
    print("; ".join(problems))
    sys.exit(1)
print(",".join(map(str, panel)))
print(f"gl_renderer {summary.get('gl_renderer')!r}, gl_version {summary.get('gl_version')!r}")
EOF
    ); then
        problems+=("$name: ${why:-the telemetry check failed}")
        return
    fi
    panel=${why%%$'\n'*}
    renderer=${why#*$'\n'}
}

# compare NAME A B [OPTION...]: kartrush --compare-images A B OPTIONs (headless, no window); its
# JSON becomes a note, or a problem when the images do not match.
compare() {
    local name=$1 a=$2 b=$3 result code
    shift 3
    result=$("$kartrush" --compare-images "$a" "$b" "$@" 2>&1)
    code=$?
    if ((code == 0)); then
        notes+=("$name: $result")
        return 0
    fi
    problems+=("$name: $a against $b failed (exit $code): $result")
    return 1
}

golden golden 1.0
full_panel=$panel full_renderer=$renderer
golden golden-s075 0.75
if [[ -n "$full_panel" && -n "$panel" ]]; then
    compare "drive-s075 (Status panel $full_panel, exact)" "$out/shots/golden/drive.png" \
        "$out/shots/golden-s075/drive.png" --region "$full_panel" --exact
    if ((record)) && ((${#problems[@]} > 0)); then # never overwrite the goldens from a failing run (review m1)
        problems+=("golden: not recorded: the run failed")
    elif ((record)); then
        if mkdir -p "$fixtures" && cp "$out/shots/golden/spawn.png" "$out/shots/golden/drive.png" "$fixtures/" &&
            "$python" -I - "$out/golden.jsonl" "$fixtures/goldens.json" <<'EOF'; then
import json, sys

with open(sys.argv[1], encoding="utf-8") as file:
    summary = json.loads(file.readlines()[-1])["summary"]
try:  # the reason for the last recording, kept: the recorder edits it by hand
    with open(sys.argv[2], encoding="utf-8") as file:
        note = json.load(file).get("note")
except (OSError, ValueError, AttributeError):
    note = None
golden = {"gl_renderer": summary["gl_renderer"], "gl_version": summary["gl_version"]}
if note:
    golden["note"] = note
with open(sys.argv[2], "w", encoding="utf-8") as file:
    json.dump(golden, file, indent=2)
    file.write("\n")
EOF
            notes+=("golden: recorded spawn.png, drive.png and goldens.json in $fixtures")
        else
            problems+=("golden: could not record the goldens in $fixtures")
        fi
    else
        recorded=$("$python" -I -c 'import json, sys
g = json.load(open(sys.argv[1], encoding="utf-8"))
print("gl_renderer %r, gl_version %r" % (g.get("gl_renderer"), g.get("gl_version")))' "$fixtures/goldens.json" 2>&1)
        # The recording renderer is deterministic, so identity there; D14's tolerance only for another Mesa or LLVM
        # (wave-B review I1: under D14, a kart drawn one tick ahead passes).
        exact=()
        [[ "$recorded" == "$full_renderer" ]] && exact=(--exact)
        for shot in spawn drive; do
            if [[ ! -f "$fixtures/$shot.png" ]]; then
                problems+=("$shot: no golden $fixtures/$shot.png (record them with --record)")
            elif ! compare "$shot" "$fixtures/$shot.png" "$out/shots/golden/$shot.png" "${exact[@]}"; then
                problems+=("$shot: this run has $full_renderer; the goldens were recorded with $recorded")
            fi
        done
    fi
fi

# --- fullscreen -------------------------------------------------------------------------------

printf '%s\n' 'wait-synced 300' 'tap f11' 'wait 5' 'screenshot full' 'quit' >"$out/fullscreen.txt" ||
    die "cannot write $out/fullscreen.txt"
offscreen "$out/fullscreen.log" --size 1600x900 "$kartrush" --fixed-step --size 1280x720 \
    --script "$out/fullscreen.txt" --telemetry "$out/fullscreen.jsonl" --frame-report "$out/fullscreen.json" \
    --screenshot-dir "$out/shots/fullscreen"
((status == 0)) || problems+=("fullscreen: exit status $status, wanted 0 (see $out/fullscreen.log)")
if why=$("$python" -I - "$out/fullscreen.jsonl" "$out/fullscreen.json" "$out/shots/fullscreen/full.png" <<'EOF'
import json, struct, sys

problems = []
try:
    with open(sys.argv[1], encoding="utf-8") as file:
        summary = json.loads(file.readlines()[-1])["summary"]
    with open(sys.argv[2], encoding="utf-8") as file:
        report = json.load(file)
except (OSError, ValueError, IndexError, KeyError, TypeError) as error:
    print(f"no telemetry summary or frame report ({error!r})")
    sys.exit(1)
for key in ("exit", "gl_errors"):
    if summary.get(key) != 0:
        problems.append(f"the summary's {key} is {summary.get(key)}, wanted 0")
if report.get("mode") != "fullscreen":
    problems.append(f"the report's mode is {report.get('mode')!r}, wanted 'fullscreen'")
framebuffer = report.get("framebuffer")
if framebuffer != [1600, 900]:
    problems.append(f"the report's framebuffer is {framebuffer}, wanted [1600, 900]")
try:
    scale = float(report["render_scale"])
    want = [max(1, int(size * scale + 0.5)) for size in framebuffer]  # the renderer's lround
except (KeyError, TypeError, ValueError) as error:
    problems.append(f"no render_scale or framebuffer in the report ({error!r})")
else:
    if report.get("scene_target") != want:
        problems.append(f"the report's scene_target is {report.get('scene_target')}, wanted {want}")
bits = (report.get("gl") or {}).get("timestamp_bits")
available = (report.get("gpu_ms") or {}).get("available")
if not isinstance(bits, int) or available is not (bits > 0):
    problems.append(f"the report's gpu_ms.available is {available} with timestamp_bits {bits}")
try:
    with open(sys.argv[3], "rb") as file:
        head = file.read(24)
    if len(head) < 24 or head[:8] != b"\x89PNG\r\n\x1a\n" or head[12:16] != b"IHDR":
        raise ValueError("not a PNG")
    size = list(struct.unpack(">II", head[16:24]))
except (OSError, ValueError) as error:
    problems.append(f"no screenshot full.png ({error})")
else:
    if size != [1600, 900]:
        problems.append(f"full.png is {size[0]}x{size[1]}, wanted 1600x900")
if problems:
    print("; ".join(problems))
    sys.exit(1)
print(f"fullscreen: framebuffer {framebuffer}, scene_target {report['scene_target']}, "
      f"gpu_ms.available {available} ({bits} timestamp bits), full.png 1600x900")
EOF
); then
    notes+=("$why")
else
    problems+=("fullscreen: ${why:-the check failed}")
fi

# --- guard ------------------------------------------------------------------------------------

env -i PATH=/usr/bin:/bin CLAUDECODE=1 "$kartrush" --frames 1 >"$out/guard.log" 2>&1
status=$?
((status == 5)) || problems+=("guard: exit status $status, wanted 5 (see $out/guard.log)")
grep -q 'refusing to open a window.*scripts/offscreen\.sh' "$out/guard.log" ||
    problems+=("guard: no refusal naming scripts/offscreen.sh in $out/guard.log")

# --- verdict ----------------------------------------------------------------------------------

if ((${#problems[@]} > 0)); then
    why=$(printf '%s; ' "${problems[@]}")
    echo "test-offscreen: FAIL (${why%; })"
    exit 1
fi
runs=$(printf '%s; ' "${notes[@]}")
echo "test-offscreen: PASS (boot: 120 frames, 0 GL errors, boot.png; ${runs}guard: exit 5 with the refusal)"
