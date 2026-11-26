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
#   drive  the drive smoke: --fixed-step --karts 2 --frames 600 at 1280 x 720 with
#          tests/fixtures/game/drive-forward.txt (wait-synced 300, press w, wait 300,
#          screenshot drive, release w, wait 10, quit). Exit status 0; on the last frame the
#          client is synced on seat 0, and seat 0 is active; seat 0 ends at least 10 m from
#          its spawn along the spawn's heading (the summary's spawn: [x, z, yaw]); the summary
#          says 0 GL errors and 0 owner-thread violations on the client and on the server; and
#          drive.png exists.
#   drive-realtime  not with --quick: the same run without --fixed-step, so through the
#          server thread on the wall clock, with the same gates, into shots/realtime/.
#   guard  rule P8's window guard, wired into the game: started by an agent
#          (CLAUDECODE=1) with no private display, kartrush exits 5 and prints the
#          refusal. Safe even with a broken guard: under env -i there is no DISPLAY and no
#          XDG_RUNTIME_DIR, so the X11-only GLFW reaches no display, and a broken guard
#          shows as exit 4, never as a window.
# Earlier runs' files are deleted first, so that none of them can pass this run. A run
# whose output says "Xvfb failed to start" (xvfb-run -a racing another copy for a
# display) is tried again, up to 3 times in all, 1 to 3 s apart.
#
# Usage: scripts/test-offscreen.sh [--quick]
#   --quick  leaves out the runs in real time (drive-realtime); check-all --quick passes it
#            on. The other runs are --fixed-step, in virtual time, so other load on the
#            machine changes nothing in them.
# Exit status: 0 pass, 1 a check failed, 2 it could not run.
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out=build/offscreen
kartrush=build/dev/bin/kartrush
python=.tools/venv/bin/python3

die() {
    echo "test-offscreen: FAIL (could not run: $*)"
    exit 2
}

quick=0
case "$#:${1:-}" in
0:) ;;
1:--quick) quick=1 ;;
*)
    echo "usage: scripts/test-offscreen.sh [--quick]" >&2
    exit 2
    ;;
esac

cd "$root" || die "cannot enter $root"
[[ -x "$kartrush" ]] || die "$kartrush is missing; build the dev preset first"
[[ -x "$python" ]] || die "$python is missing; run scripts/bootstrap-tools.sh"
mkdir -p "$out" && rm -rf "$out/shots" && rm -f "$out"/*.jsonl "$out"/*.log || die "cannot clear $out"

problems=()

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

# --- drive ------------------------------------------------------------------------------------

notes=()
# drive NAME SHOTS [OPTION...]: the drive smoke with the OPTIONs, its telemetry in NAME.jsonl and
# its screenshot in SHOTS/drive.png.
drive() {
    local name=$1 shots=$2 why
    shift 2
    offscreen "$out/$name.log" --size 1280x720 "$kartrush" "$@" --size 1280x720 --karts 2 --frames 600 \
        --script tests/fixtures/game/drive-forward.txt --telemetry "$out/$name.jsonl" --screenshot-dir "$shots"
    ((status == 0)) || problems+=("$name: exit status $status, wanted 0 (see $out/$name.log)")
    if [[ ! -f "$out/$name.jsonl" ]]; then
        problems+=("$name: no telemetry in $out/$name.jsonl (see $out/$name.log)")
    elif why=$("$python" -I - "$out/$name.jsonl" <<'EOF'
import json, math, sys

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
last = frames[-1]
if last.get("synced") is not True:
    problems.append("the client never synced")
if last.get("seat") != 0 or last.get("active") is not True:
    problems.append(f"seat 0 is not active (seat {last.get('seat')}, active {last.get('active')})")
for key in ("gl_errors", "exit", "client_owner_thread_violations", "server_owner_thread_violations"):
    if summary.get(key) != 0:
        problems.append(f"the summary's {key} is {summary.get(key)}, wanted 0")
try:
    x, z, yaw = summary["spawn"]
    moved = (last["x"] - x) * math.sin(yaw) + (last["z"] - z) * math.cos(yaw)
except (KeyError, TypeError, ValueError) as error:
    problems.append(f"no distance from the spawn ({error!r})")
else:
    if not moved >= 10.0:  # also false for NaN
        problems.append(f"seat 0 moved {moved:.2f} m along its spawn's heading, wanted at least 10")
if problems:
    print("; ".join(problems))
    sys.exit(1)
synced = next(line["frame"] for line in frames if line.get("synced") is True)
print(f"synced at frame {synced}, {moved:.1f} m along the heading in {len(frames)} frames")
EOF
    ); then
        notes+=("$name: $why")
    else
        problems+=("$name: ${why:-the telemetry check failed}")
    fi
    [[ -f "$shots/drive.png" ]] || problems+=("$name: no screenshot $shots/drive.png")
}

drive drive "$out/shots" --fixed-step
((quick)) || drive drive-realtime "$out/shots/realtime"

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
drives=$(printf '%s; ' "${notes[@]}")
echo "test-offscreen: PASS (boot: 120 frames, 0 GL errors, boot.png; ${drives}guard: exit 5 with the refusal)"
