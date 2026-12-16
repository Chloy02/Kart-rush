#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The project's quality gate. There is no CI service and no git here, so this
# script is the only thing between a change and its release: work is handed over
# only when it prints PASS for every step.
#
#   scripts/check-all.sh           the full gate (the two container builds take minutes)
#   scripts/check-all.sh --quick   the same steps up to and including the shader check,
#                                  without the container builds, and with the real-time
#                                  tests (*RealtimeTest.cpp) left out of the dev and asan
#                                  ctest runs and the off-screen gate's real-time runs
#                                  left out: for use between changes
#
# The 14 steps, in order (each gate is also a script of its own in scripts/):
#   bootstrap-tools  the pinned tools in .tools/venv
#   format           clang-format over src/ and tests/            check-format.sh
#   reuse            REUSE licence compliance                     check-reuse.sh
#   dev              dev preset: build, then every test
#   soak             kartrush --sim-match, 8 clients for 60 s of virtual time, then M3's 180 s
#                    combat soak (--combat --fire-every 30), then M4's 180 s bot soaks
#                    (--bots 8 --bot-skill easy|normal|hard) at seeds 1, 2 and 3: exit status
#                    0 from the first two; and at each level, at most 1 of the 3 bot soaks
#                    misses a budget (ruling R-M4-2), and every report shows its 8 bot seats
#   offscreen        the game under a private Xvfb (offscreen.sh) test-offscreen.sh
#   asan             asan preset (ASan and UBSan): build, then every test
#   ci               ci preset: build with warnings as errors
#   boundaries       dependency and presentation boundaries       check-boundaries.sh
#   maths            no libm in the simulation, FP flags          check-maths.sh
#   initorder        the CPU check runs first                     check-initorder.sh
#   shaders          GLSL validation                              check-shaders.sh
#   linux            portable Linux binaries in AlmaLinux 8       build-linux.sh
#   windows          MinGW cross-build, then its tests in Wine,   build-windows.sh, test-windows.sh,
#                    then online play: Linux and Wine clients     test-online.sh (it runs the linux
#                    against a Linux server and a Linux host      step's binaries too)
#
# Every step runs even if an earlier one fails, except those that cannot mean
# anything without it: they are marked SKIP and count as failures. Each step's
# output goes to build/check/STEP.log; only the table is printed, and the end of the
# log of each failed step. A step that passed because it had nothing to check (no
# shaders yet) says so in the table. The exit status is 0 only if every step ran and
# passed. No step uses git.
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
logs=build/check

usage() {
    echo "usage: scripts/check-all.sh [--quick]"
    echo "  no option  every step, including the Linux and Windows container builds"
    echo "  --quick    stop after the shader check, leaving out the container builds and the real-time tests"
}

quick=0
case "$#:${1:-}" in
0:) ;;
1:--quick) quick=1 ;;
1:-h | 1:--help)
    usage
    exit 0
    ;;
*)
    usage >&2
    exit 2
    ;;
esac

cd "$root" || exit 2
# The pinned tools come first, so that every step, and every cmake preset (which
# looks for ninja on the PATH), uses them rather than whatever the host has. The
# directory may not exist yet: the first step creates it.
export PATH="$root/.tools/venv/bin:$PATH"

# --- the steps -----------------------------------------------------------

order=(bootstrap-tools format reuse dev soak offscreen asan ci boundaries maths initorder shaders linux windows)
last_quick_step=shaders

declare -A what needs
what[bootstrap-tools]="pinned tools in .tools/venv"
what[format]="clang-format over src/ and tests/"
what[reuse]="REUSE licence compliance"
what[dev]="dev preset: build and ctest"
what[soak]="8 clients, 60 s of virtual time: kartrush --sim-match; then 180 s of combat; then 8 bots per level, 3 seeds"
what[offscreen]="game under Xvfb: drive smoke and goldens"
what[asan]="asan preset (ASan, UBSan): build and ctest"
what[ci]="ci preset: build, warnings are errors"
what[boundaries]="dependency and presentation boundaries, raylib type names"
what[maths]="libm-free sim, Jolt allowlist, FP flags"
what[initorder]="CPU check is first in .init_array"
what[shaders]="GLSL validation (glslang)"
what[linux]="AlmaLinux 8 release build and tests"
what[windows]="MinGW build and tests under Wine; online play, Linux and Wine"
# A step that needs another one is skipped when that one did not pass.
for step in format reuse dev asan ci; do needs[$step]="bootstrap-tools"; done
for step in maths initorder; do needs[$step]="ci"; done
# The soak and the off-screen gate run the binary that the dev step built, so a failed dev step
# leaves them nothing to run.
needs[soak]="dev"
needs[offscreen]="dev"

# --quick leaves out the real-time tests: the ctest tests named *Realtime*, one per
# *RealtimeTest.cpp. They run on the wall clock and want a quiet machine, so only the
# full gate, run where nothing else is building, judges them. The table says so.
ctest_filter=()
if ((quick)); then
    ctest_filter=(-E Realtime)
    what[dev]+=", no real-time tests"
    what[asan]+=", no real-time tests"
fi

# build_and_test PRESET: configure, build and run the tests of one preset.
build_and_test() {
    cmake --preset "$1" && cmake --build --preset "$1" && ctest --preset "$1" "${ctest_filter[@]}"
}

# One function per step, named after it. Each ends in the status of what it ran, so
# the steps are chains of && rather than depending on `set -e`.
step_bootstrap_tools() { scripts/bootstrap-tools.sh; }
step_format() { scripts/check-format.sh; }
step_reuse() { scripts/check-reuse.sh; }
step_dev() { build_and_test dev; }
# The M1 soak: a whole 8-client match on the loopback, with the report's gates behind the exit status (budgets, no resync,
# events that agree). Then M3's combat soak (Task 13): weapons, boxes, wrecks and scores, whose report also gates the
# standings' agreement. Virtual time, so each takes seconds and gives the same answer every run.
step_soak() {
    build/dev/bin/kartrush --sim-match --clients 8 --seconds 60 &&
        build/dev/bin/kartrush --sim-match --combat --clients 8 --seconds 180 --fire-every 30 &&
        bot_soak easy && bot_soak normal && bot_soak hard
}
# M4's bot soak at one level (D15), at seeds 1, 2 and 3 (ruling R-M4-2): eight bots, server-only, whose reports gate
# the soak budgets (stuck, loiter, environment deaths, kills, pickups). The budgets sit on the tail of a chaotic
# distribution (about 2% of seeds miss one), so a level fails when 2 or more of its 3 runs miss a budget. Anything else
# fails it at once: a report that does not show its 8 bot seats (review minor 10: a parse regression could otherwise
# make it a scripted soak, which passes), a usage error or a crash.
bot_soak() {
    local seed missed=0
    for seed in 1 2 3; do
        bot_soak_run "$1" "$seed"
        case $? in
        0) ;;
        1) missed=$((missed + 1)) ;;
        *) return 1 ;;
        esac
    done
    if ((missed >= 2)); then
        echo "soak: the $1 bot soak missed a budget at $missed of 3 seeds: the level fails (R-M4-2)" >&2
        return 1
    fi
    echo "soak: the $1 bot soak passed at $((3 - missed)) of 3 seeds"
}
# bot_soak_run LEVEL SEED: one bot soak, its report in the step's log. 0: it passed; 1: its report, with its 8 bot seats,
# missed a budget; 2: anything else.
bot_soak_run() {
    local report status
    report=$(build/dev/bin/kartrush --sim-match --combat --bots 8 --bot-skill "$1" --seconds 180 --seed "$2")
    status=$?
    echo "soak: the $1 bot soak at seed $2 exited with status $status"
    printf '%s\n' "$report"
    if ((status > 1)); then
        echo "soak: the $1 bot soak at seed $2 ended with status $status, not a verdict on its budgets" >&2
        return 2
    fi
    if ! grep -q '"bot_seats": 8,' <<<"$report"; then
        echo "soak: the $1 bot soak's report at seed $2 does not show its 8 bot seats" >&2
        return 2
    fi
    return "$status"
}
# The dev build's game, run only through scripts/offscreen.sh. --quick leaves out its runs in real time.
step_offscreen() { scripts/test-offscreen.sh $( ((quick)) && echo --quick ); }
step_asan() { build_and_test asan; }
step_ci() { cmake --preset ci && cmake --build --preset ci; }
step_boundaries() { scripts/check-boundaries.sh; }
step_maths() { scripts/check-maths.sh; }
step_initorder() { scripts/check-initorder.sh; }
step_shaders() { scripts/check-shaders.sh; }
step_linux() { scripts/build-linux.sh; }
# M5 D18: test-online.sh plays Linux and Wine clients against a Linux server and a Linux host, so it needs the linux
# step's binaries too; it says so and fails when they are missing.
step_windows() { scripts/build-windows.sh && scripts/test-windows.sh && scripts/test-online.sh; }

# --- running them ----------------------------------------------------------

planned=()
for step in "${order[@]}"; do
    planned+=("$step")
    if ((quick)) && [[ "$step" == "$last_quick_step" ]]; then
        break
    fi
done

declare -A result
failed=()
skipped=()
total=${#planned[@]}

# duration SECONDS: "45s" or "3m05s".
duration() {
    if (($1 >= 60)); then
        printf '%dm%02ds' $(($1 / 60)) $(($1 % 60))
    else
        printf '%ds' "$1"
    fi
}

mkdir -p "$logs" || exit 2
# A log left from an earlier run would look like this run's.
rm -f "$logs"/*.log

if ((quick)); then
    echo "check-all --quick: $total steps (the container builds are left out); each step logs to $logs/STEP.log"
else
    echo "check-all: $total steps; each step logs to $logs/STEP.log"
fi
echo
printf '%2s  %-16s  %-6s  %6s  %s\n' '#' step result time what

number=0
for step in "${planned[@]}"; do
    number=$((number + 1))
    printf '%2d  %-16s  ' "$number" "$step"

    missing=""
    for dependency in ${needs[$step]:-}; do
        [[ "${result[$dependency]:-}" == PASS ]] || missing="$dependency"
    done
    if [[ -n "$missing" ]]; then
        result[$step]=SKIP
        skipped+=("$step")
        printf '%-6s  %6s  %s\n' SKIP - "needs $missing, which did not pass"
        continue
    fi

    started=$SECONDS
    "step_${step//-/_}" >"$logs/$step.log" 2>&1
    status=$?
    elapsed=$((SECONDS - started))
    detail="${what[$step]}"
    if ((status == 0)); then
        result[$step]=PASS
        # A gate that passed because it had nothing to check says so in the table: its
        # verdict line is then "PASS (0 shaders ...)", and a plain PASS would hide it.
        nothing=$(sed -n 's/^[^:]*: PASS (\(0 [^:)]*\).*/\1/p' "$logs/$step.log" | head -n 1)
        if [[ -n "$nothing" ]]; then
            detail+=": checked nothing ($nothing)"
        fi
    else
        result[$step]=FAIL
        failed+=("$step")
    fi
    printf '%-6s  %6s  %s\n' "${result[$step]}" "$(duration "$elapsed")" "$detail"
done

# --- the verdict -------------------------------------------------------------

echo
for step in "${failed[@]}"; do
    echo "---- $step failed: the end of $logs/$step.log"
    tail -n 15 "$logs/$step.log" | sed 's/^/    /'
    echo
done

scope="all $total steps"
if ((quick)); then
    scope="all $total steps of --quick"
fi
if ((${#failed[@]} == 0 && ${#skipped[@]} == 0)); then
    echo "check-all: PASS: $scope passed in $(duration "$SECONDS")"
    if ((quick)); then
        echo "check-all: this was --quick; the full gate also builds and tests in the Linux and Windows containers"
    fi
    exit 0
fi
summary="${#failed[@]} of $total steps failed (${failed[*]:-none})"
if ((${#skipped[@]} > 0)); then
    summary+=", ${#skipped[@]} skipped (${skipped[*]})"
fi
echo "check-all: FAIL: $summary, after $(duration "$SECONDS")"
exit 1
