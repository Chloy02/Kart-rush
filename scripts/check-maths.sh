#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Determinism gate for the maths (ADR-002, simulation rule 3). Linux's libm and
# mingw-w64's give different last bits for sin, exp and the like, so the simulation
# may call none of them. Nor may the bots (M4, review I7): their decisions feed gates
# that run on Linux, in the AlmaLinux container and under Wine, which must agree.
# This script checks the ci build (build/ci) and fails if
#   1. an object of kr_core, kr_sim or kr_bots (libkr_core.a, libkr_sim.a,
#      libkr_bots.a) references one of the functions below. No exceptions;
#   2. an object of Jolt (libJolt.a) references one, unless its (object, function)
#      pair is in scripts/maths-allowlist.txt;
#   3. kartrush, kartrush-server or kr_tests contain a JPH::Hair symbol. The
#      allowlist excuses Hair.cpp.o only because we never link it (ruling R9);
#   4. a source file in src/core, src/sim or src/bots calls one of them as std::NAME(, ::NAMEf(
#      or __builtin_NAME(. The objects cannot show a call that the compiler folded
#      into a constant, as in std::sin(1.0f), so this backs the object check up
#      (ADR-002);
#   5. a compile or link flag is in use that changes floating-point results or asks
#      for a newer CPU than the CPU check does: the last -ffp-contract= of every
#      kr_core, kr_sim and kr_bots translation unit must be off, and no translation unit and
#      no link line may have -ffast-math, -Ofast, -funsafe-math-optimizations,
#      -fassociative-math, -ffinite-math-only, -mfma, -mavx, -mavx2, -march=native
#      or the other instruction sets that ADR-002's Jolt options turn off.
#
# The functions: those of the Global Constraints (sin cos tan asin acos atan atan2
# exp exp2 log log2 log10 pow sinh cosh tanh cbrt hypot fmod, and their f and l
# variants), plus the rest of the same family, so that nothing slips through under
# another name. sincos in particular: GCC turns a sinf and a cosf of one argument
# into a single sincosf call. The exact functions stay allowed (sqrt floor ceil
# trunc round fabs fmin fmax ldexp).
#
# Symbols are matched whole and raw: nm -u without -C, the entire symbol against the
# names below. A C++ function keeps its mangled name that way (core's own
# kr::core::det::sin(float) is _ZN2kr4core3det3sinEf), so only a C symbol such as
# sinf can match. Demangling, or searching for a substring, would flag core's own
# deterministic maths, which is allowed and is exactly what replaces libm.
#
# The ci build is brought up to date first (a no-op when it is), so that the
# objects inspected are never older than the sources.
#
# Exit status: 0 clean, 1 violations, 2 the check could not run.
set -euo pipefail
export LC_ALL=C

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build=build/ci
allowlist=scripts/maths-allowlist.txt
binaries=(kartrush kartrush-server kr_tests)

banned='sin|cos|tan|asin|acos|atan|atan2|sinh|cosh|tanh|asinh|acosh|atanh|exp|exp2|expm1|exp10|log|log2|log10|log1p|logb|pow|cbrt|hypot|fmod|remainder|remquo|sincos|erf|erfc|lgamma|tgamma'
# The whole raw symbol: one of the names above, with its f or l variant, and with the
# underscores and _finite suffix of glibc's internal aliases (__expf_finite). A version
# suffix (fmodf@GLIBC_2.38) is removed by the caller first.
banned_symbol="^_*($banned)[fl]?(_finite)?\$"

die() {
    printf 'check-maths: error: %s\n' "$*" >&2
    exit 2
}

cd "$root"
cmake="$root/.tools/venv/bin/cmake"
python="$root/.tools/venv/bin/python3"
[[ -x "$cmake" ]] || die "$cmake is missing; run scripts/bootstrap-tools.sh"
[[ -x "$python" ]] || die "$python is missing; run scripts/bootstrap-tools.sh"
for tool in nm ar; do
    command -v "$tool" >/dev/null || die "$tool (binutils) was not found"
done

[[ -f "$build/build.ninja" ]] || "$cmake" --preset ci || die "cannot configure the ci preset"
"$cmake" --build --preset ci || die "the ci build failed"

scratch=$(mktemp -d "${TMPDIR:-/tmp}/kartrush-maths.XXXXXX") || die "cannot create a temporary directory"
trap 'rm -rf -- "$scratch"' EXIT

# find_one NAME: the path of the one file called NAME in the build tree.
find_one() {
    local found
    mapfile -t found < <(find "$build" -type f -name "$1")
    ((${#found[@]} == 1)) || die "expected exactly one $1 under $root/$build, found ${#found[@]}"
    printf '%s\n' "${found[0]}"
}
core_lib=$(find_one libkr_core.a)
sim_lib=$(find_one libkr_sim.a)
bots_lib=$(find_one libkr_bots.a)
jolt_lib=$(find_one libJolt.a)
for binary in "${binaries[@]}"; do
    [[ -x "$build/bin/$binary" ]] || die "$root/$build/bin/$binary was not built"
done

# libm_refs ARCHIVE: one "OBJECT FUNCTION" line, sorted, for every banned function
# that an object file in ARCHIVE calls without defining it. nm -u prints an
# archive as "OBJECT:" lines, each followed by that object's undefined symbols.
libm_refs() {
    nm -u "$1" | awk -v banned="$banned_symbol" '
        /^[^[:space:]].*:$/ { object = $0; sub(/:$/, "", object); next }
        $1 == "U" { symbol = $2; sub(/@.*/, "", symbol); if (symbol ~ banned) print object, symbol }
    ' | sort -u
}
# object_count ARCHIVE: how many object files it holds.
object_count() { ar t "$1" | wc -l; }
# Jolt's objects certainly call undefined functions. If the parse above sees none, nm's
# output no longer looks the way libm_refs expects, and "no hits" would mean nothing.
nm -u "$jolt_lib" | awk '/^[^[:space:]].*:$/ { objects++ } $1 == "U" { undefined++ } END { exit !(objects && undefined) }' ||
    die "nm -u $jolt_lib lists no objects or no undefined symbols: its output format is not what this script reads"

failures=0
fail() {
    printf 'check-maths: FAIL: %s\n' "$*" >&2
    failures=$((failures + 1))
}

# 1. Our own objects: nothing allowed.
: >"$scratch/ours.txt"
our_objects=0
for lib in "$core_lib" "$sim_lib" "$bots_lib"; do
    count=$(object_count "$lib")
    ((count > 0)) || die "$lib holds no object files"
    our_objects=$((our_objects + count))
    libm_refs "$lib" | sed "s|^|$(basename "$lib") |" >>"$scratch/ours.txt" || die "nm failed on $lib"
done
if [[ -s "$scratch/ours.txt" ]]; then
    fail "kr_core, kr_sim and kr_bots must not reference libm or C runtime maths (ADR-002); library, object, function:"
    sed 's/^/    /' "$scratch/ours.txt" >&2
fi

# 2. Jolt's objects: only what the allowlist names. A line is "OBJECT FUNCTION", an
# optional # comment after it is fine; blank and comment-only lines are skipped.
[[ -f "$allowlist" ]] || die "$root/$allowlist is missing"
awk '
    { sub(/#.*/, "") }
    NF == 0 { next }
    NF != 2 { printf "check-maths: error: %s line %d: expected \"OBJECT FUNCTION\", got: %s\n", FILENAME, NR, $0 > "/dev/stderr"; bad = 1; next }
    { print $1, $2 }
    END { exit bad }
' "$allowlist" | sort -u >"$scratch/allowed.txt" || die "$allowlist is malformed"
jolt_objects=$(object_count "$jolt_lib")
((jolt_objects > 0)) || die "$jolt_lib holds no object files"
libm_refs "$jolt_lib" >"$scratch/jolt.txt" || die "nm failed on $jolt_lib"
unexpected=$(comm -23 "$scratch/jolt.txt" "$scratch/allowed.txt")
if [[ -n "$unexpected" ]]; then
    fail "Jolt objects reference libm functions that $allowlist does not allow (re-check on every Jolt upgrade); object, function:"
    sed 's/^/    /' <<<"$unexpected" >&2
fi
# Not an error: an entry that matches nothing is harmless today, but it would excuse
# the same reference if it came back.
unused=$(comm -13 "$scratch/jolt.txt" "$scratch/allowed.txt")
if [[ -n "$unused" ]]; then
    printf 'check-maths: warning: %s has entries that match no reference in %s any more (remove them?):\n' "$allowlist" "$jolt_lib" >&2
    sed 's/^/    /' <<<"$unused" >&2
fi

# 3. No Hair in our binaries. The symbol table is what is searched, so a stripped
# binary, which has none, would pass for the wrong reason: require "main" in it.
for binary in "${binaries[@]}"; do
    nm -C "$build/bin/$binary" >"$scratch/$binary.symbols" || die "nm failed on $build/bin/$binary"
    awk '$2 ~ /^[Tt]$/ && $3 == "main" { found = 1 } END { exit !found }' "$scratch/$binary.symbols" ||
        die "$build/bin/$binary has no symbol table (stripped?), so it cannot be searched for JPH::Hair"
    hair=$(awk 'index($0, "JPH::Hair") { print }' "$scratch/$binary.symbols")
    if [[ -n "$hair" ]]; then
        fail "$binary contains $(wc -l <<<"$hair") JPH::Hair symbols: Jolt's hair simulation, whose expf and powf are allowed only because it is never linked (ruling R9). The first five:"
        head -n 5 <<<"$hair" | sed 's/^/    /' >&2
    fi
done

# 4. The source rule, for what the objects cannot show: a call that the compiler folded
# into a constant, as in std::sin(1.0f), leaves no reference behind. It looks, in code
# without its // comments, for the spellings that can only be libm's: std::NAME(, a
# global-qualified ::NAMEf( or ::NAMEl(, and __builtin_NAME(. An unqualified NAMEf( is
# left alone on purpose: by name it cannot be told from a function of ours, such as the
# logging function kr::core::logf. A real unqualified call has a run-time argument and
# shows in the objects (check 1); a folded one is a constant that is the same on every
# platform.
mapfile -d '' -t sources < <(find src/core src/sim src/bots -type f -print0 | sort -z)
((${#sources[@]} > 0)) || die "found no files under src/core, src/sim and src/bots"
w='[^[:alnum:]_]'
call="(^|$w)std::($banned)[fl]?[[:space:]]*\\(|(^|[^[:alnum:]_:])::($banned)[fl][[:space:]]*\\("
call+="|(^|$w)__builtin_($banned)[fl]?[[:space:]]*\\("
calls=$(CALL="$call" awk '
    BEGIN { call = ENVIRON["CALL"] }
    { code = $0; sub(/\/\/.*$/, "", code); if (code ~ call) printf "%s:%d: %s\n", FILENAME, FNR, $0 }
' "${sources[@]}")
if [[ -n "$calls" ]]; then
    fail "src/core, src/sim and src/bots must not call libm maths functions (ADR-002); only core's own deterministic maths is allowed:"
    sed 's/^/    /' <<<"$calls" >&2
fi

# 5. The flags (ADR-002: "-ffp-contract=off, never -ffast-math"), from the compile
# commands CMake wrote and from the link statements in build.ninja. The python script
# prints "SUMMARY ours all links" and then one line per problem. A -ffast-math at link
# time matters as much as at compile time: it adds crtfastmath.o, whose constructor sets
# flush-to-zero and denormals-are-zero before main() runs.
flag_report=$("$python" -I - "$root" "$build" <<'PY'
import json
import os
import re
import shlex
import sys

root, build = sys.argv[1], sys.argv[2]
# Fast-math in its parts, and the instruction sets that Jolt's USE_AVX, USE_AVX2, USE_AVX512,
# USE_FMADD, USE_F16C, USE_LZCNT and USE_TZCNT options (all OFF, ADR-002) would switch on.
banned = re.compile(
    r"-(ffast-math|Ofast|funsafe-math-optimizations|fassociative-math|ffinite-math-only|march=native"
    r"|mfma|mf16c|mlzcnt|mbmi2?|mavx(2|512[a-z0-9]*)?)$"
)
roots = {root, os.path.realpath(root)}
ours = tuple(r + d for r in roots for d in ("/src/core/", "/src/sim/"))
bots = tuple(r + "/src/bots/" for r in roots)
problems = []


def words(text):
    try:
        return shlex.split(text)
    except ValueError:
        return text.split()


with open(os.path.join(build, "compile_commands.json")) as handle:
    units = json.load(handle)
mine = bots_units = 0
for unit in units:
    args = unit["arguments"] if "arguments" in unit else words(unit["command"])
    hits = [a for a in args if banned.match(a)]
    if hits:
        problems.append("%s: %s" % (unit["file"], " ".join(hits)))
    if unit["file"].startswith(ours + bots):
        mine += unit["file"].startswith(ours)
        bots_units += unit["file"].startswith(bots)
        # Of several -ffp-contract= flags the last one wins, so the last one is what counts.
        last = [a for a in args if a.startswith("-ffp-contract=")][-1:]
        if last != ["-ffp-contract=off"]:
            problems.append("%s: its last -ffp-contract= must be off, but it is %s" % (unit["file"], last[0] if last else "absent"))
if mine == 0:
    problems.append("compile_commands.json has no translation unit of kr_core or kr_sim")
if bots_units == 0:
    problems.append("compile_commands.json has no translation unit of kr_bots")

links = 0
target = None
with open(os.path.join(build, "build.ninja")) as ninja:
    for line in ninja:
        statement = re.match(r"build\s+([^\s:]+)[^:]*:\s*(\S+)", line)
        if statement:
            target = statement.group(1) if "LINKER" in statement.group(2) else None
            links += target is not None
        elif line.strip() and not line[0].isspace():
            target = None
        elif target:
            variable = re.match(r"\s+(\w+)\s*=\s*(.*)", line)
            hits = [a for a in words(variable.group(2)) if banned.match(a)] if variable else []
            if hits:
                problems.append("build.ninja, link of %s, %s: %s" % (target, variable.group(1), " ".join(hits)))
if links == 0:
    problems.append("build.ninja has no link statement: its format is not what this check reads")

print("SUMMARY %d %d %d" % (mine + bots_units, len(units), links))
print("\n".join(problems))
PY
) || die "cannot read the compile flags in $build (compile_commands.json and build.ninja)"
IFS=' ' read -r _ flag_units flag_commands flag_links <<<"$(head -n 1 <<<"$flag_report")"
flag_problems=$(tail -n +2 <<<"$flag_report")
if [[ -n "$flag_problems" ]]; then
    fail "compile or link flags that ADR-002 forbids (kr_core, kr_sim and kr_bots need -ffp-contract=off last; no fast-math, FMA, AVX or -march=native anywhere):"
    sed 's/^/    /' <<<"$flag_problems" >&2
fi

if ((failures > 0)); then
    echo "check-maths: FAIL ($failures check(s) failed)" >&2
    exit 1
fi
echo "check-maths: PASS"
echo "    kr_core, kr_sim and kr_bots: $our_objects objects, no libm references"
echo "    Jolt: $jolt_objects objects, $(wc -l <"$scratch/jolt.txt") libm references, all on the allowlist"
echo "    ${binaries[*]}: no JPH::Hair symbol"
echo "    src/core, src/sim and src/bots: ${#sources[@]} files, no direct call of a libm maths function"
echo "    flags: $flag_units kr_core, kr_sim and kr_bots units end in -ffp-contract=off; none of the $flag_commands compile" \
    "commands and $flag_links link lines has fast-math, FMA, AVX or -march=native"
