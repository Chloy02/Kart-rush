#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Self-test of the gates (not a step of check-all.sh). The gates are the only quality
# control there is, so a gate that quietly stops catching what it was written for must
# not go unnoticed. For every violation a gate exists to catch, this script plants it in
# a throwaway project, runs the real gate script there and demands exit status 1 and a
# message that says why. Exit status 2 means "could not run" and has caught nothing, so
# it counts as a failure here. It also demands that correct look-alikes pass:
# kr::core::logf, kr::core::det::sin, std::sqrt, a struct called Pose, std::thread in
# src/net, a const_cast in a comment.
#
# The gates run unchanged: no variable or switch tells them to behave differently,
# because such an override would itself be a way to pass in silence. Instead each
# throwaway project looks like the real one: a copy of the scripts; clang-format, reuse
# and python from the real .tools; a cmake that does nothing (the gates only ask it to
# bring build/ci up to date, which this script has done itself); and, for the maths and
# start-up gates, a build/ci made with g++ and ar from a few lines of C++ each.
#
# A case that cannot run (the shader cases without Docker) is reported as SKIP and makes
# the whole run fail: it proved nothing.
#
# Usage: scripts/test-gates.sh      (about 15 seconds; needs g++, binutils, rsync and the .tools venv)
# Exit status: 0 if every case ran and behaved, 1 otherwise, 2 if it could not start.
set -uo pipefail
export LC_ALL=C

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
tools="$root/.tools/venv/bin"

die() {
    printf 'test-gates: error: %s\n' "$*" >&2
    exit 2
}

for tool in g++ ar nm rsync; do
    command -v "$tool" >/dev/null || die "$tool was not found"
done
for tool in clang-format reuse python3; do
    [[ -x "$tools/$tool" ]] || die "$tools/$tool is missing; run scripts/bootstrap-tools.sh"
done

work=$(mktemp -d "${TMPDIR:-/tmp}/kartrush-test-gates.XXXXXX") || die "cannot create a temporary directory"
trap 'rm -rf -- "$work"' EXIT
case_dir="$work/case"
passed=0
failed=0
skipped=0

# --- running and judging -------------------------------------------------------

# run DIR COMMAND...: runs COMMAND in DIR. $status and $output are what it exited with
# and what it printed.
run() {
    local dir=$1
    shift
    output=$(cd "$dir" && "$@" 2>&1 </dev/null)
    status=$?
}

# verdict NAME STATUS REGEX...: the last run must have exited with exactly STATUS and its
# output must match every REGEX (extended); a REGEX that starts with ! must not match.
verdict() {
    local name=$1 want=$2 problem="" regex
    shift 2
    ((status == want)) || problem="exit status $status, wanted $want"
    for regex in "$@"; do
        if [[ "$regex" == '!'* ]]; then
            [[ ! "$output" =~ ${regex#!} ]] || problem+="${problem:+; }the output matches /${regex#!}/"
        else
            [[ "$output" =~ $regex ]] || problem+="${problem:+; }the output lacks /$regex/"
        fi
    done
    if [[ -z "$problem" ]]; then
        passed=$((passed + 1))
        printf 'ok    %s\n' "$name"
    else
        failed=$((failed + 1))
        printf 'FAIL  %s: %s\n' "$name" "$problem"
        tail -n 12 <<<"$output" | sed 's/^/        | /'
    fi
}

skip() {
    skipped=$((skipped + 1))
    printf 'SKIP  %s: %s\n' "$1" "$2"
}

# --- throwaway projects --------------------------------------------------------

# put FILE: writes standard input to FILE, creating its directory.
put() {
    mkdir -p "$(dirname "$1")" && cat >"$1"
}

# fresh TEMPLATE: the project for the next case, a copy of "$work/TEMPLATE".
fresh() {
    rm -rf "$case_dir"
    cp -a "$work/$1" "$case_dir"
    # compile_commands.json names its files by absolute path, and the copy is elsewhere.
    [[ ! -f "$case_dir/build/ci/units.txt" ]] || compile_db "$case_dir"
}

# project NAME GATE...: a template with those gate scripts and the real tools.
project() {
    local dir="$work/$1" file
    shift
    mkdir -p "$dir/scripts" "$dir/.tools/venv/bin"
    for file in "$@"; do
        cp "$root/scripts/$file" "$dir/scripts/"
    done
    for file in clang-format reuse python3; do
        ln -s "$tools/$file" "$dir/.tools/venv/bin/$file"
    done
    printf '#!/bin/sh\nexit 0\n' >"$dir/.tools/venv/bin/cmake"
    chmod +x "$dir/.tools/venv/bin/cmake"
}

# --- format, reuse, boundaries, shaders -------------------------------------------

test_format() {
    project format check-format.sh
    cp -a "$root/src" "$root/tests" "$root/.clang-format" "$work/format/"
    fresh format
    run "$case_dir" ./scripts/check-format.sh
    verdict "format: the real src and tests are clean" 0 'check-format: PASS'
    sed -i "s/line += ' ';/line   +=   ' ' ;/" "$case_dir/src/core/Version.cpp"
    run "$case_dir" ./scripts/check-format.sh
    verdict "format: a mis-formatted line is caught" 1 \
        'src/core/Version\.cpp:[0-9]+:[0-9]+: error: code should be clang-formatted' \
        'check-format: FAIL: 1 file\(s\) are not clang-formatted'
}

rcase() { # NAME STATUS FILES REGEX...: the compliant project plus files without an SPDX header
    local name=$1 want=$2 files=$3 file
    shift 3
    fresh reuse
    for file in $files; do
        put "$case_dir/$file" <<<'int bare() { return 1; }'
    done
    run "$case_dir" ./scripts/check-reuse.sh
    verdict "reuse: $name" "$want" "$@"
}

# The next function holds text with SPDX tags in it, which REUSE would read as this file's
# own; the markers tell it not to.
# REUSE-IgnoreStart
test_reuse() {
    project reuse check-reuse.sh
    mkdir -p "$work/reuse/LICENSES"
    cp "$root/LICENSES/GPL-3.0-or-later.txt" "$work/reuse/LICENSES/"
    put "$work/reuse/src/core/A.cpp" <<'EOF'
// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
int a() { return 1; }
EOF
    rcase "a compliant project passes" 0 "" 'check-reuse: PASS' 'Congratulations'
    rcase "a file without an SPDX header is caught, by its project-relative path" 1 src/core/NoSpdx.cpp \
        'MISSING COPYRIGHT AND LICENSING INFORMATION' '\* src/core/NoSpdx\.cpp' 'check-reuse: FAIL'
    rcase "the top-level build/, .tools/ and dist/ are left out of the lint (R5)" 0 \
        "build/Junk.cpp .tools/Junk.cpp dist/Junk.cpp" \
        'check-reuse: PASS'
    rcase "a build/ below the top level is still linted (the exclusion is anchored)" 1 src/build/Junk.cpp \
        '\* src/build/Junk\.cpp'
}
# REUSE-IgnoreEnd

bcase() { # NAME STATUS FILE TEXT REGEX...: the project with TEXT in FILE (none if FILE is empty)
    local name=$1 want=$2 file=$3 text=$4
    shift 4
    fresh boundaries
    [[ -z "$file" ]] || put "$case_dir/$file" <<<"$text"
    run "$case_dir" ./scripts/check-boundaries.sh
    verdict "boundaries: $name" "$want" "$@"
}

test_boundaries() {
    project boundaries check-boundaries.sh
    cp -a "$root/src" "$work/boundaries/"
    mkdir -p "$work/boundaries/third_party/raylib/src"
    ln -s "$root/third_party/raylib/src/raylib.h" "$work/boundaries/third_party/raylib/src/"
    bcase "the real src is clean" 0 "" "" 'check-boundaries: PASS \(.* files under src/, [0-9]+ raylib type names'

    local why='may be included only from'
    bcase "a Jolt include in src/core" 1 src/core/Plant.hpp '#include <Jolt/Jolt.h>' \
        "Jolt headers $why src/sim/\*\.cpp" 'src/core/Plant\.hpp:1: '
    bcase "a quoted Jolt include in a src/sim header (only the .cpp files may)" 1 src/sim/Plant.hpp \
        '#include "Jolt/Jolt.h"' "Jolt headers $why"
    bcase "an ENet include in src/sim" 1 src/sim/Plant.cpp '#include <enet/enet.h>' "ENet headers $why src/net/\*\.cpp"
    bcase "a Recast include in src/game" 1 src/game/Plant.cpp '#include <Recast.h>' \
        "Recast and Detour headers $why src/bots/\*\.cpp"
    bcase "a spaced Detour include in src/net" 1 src/net/Plant.cpp '#  include "DetourNavMesh.h"' \
        'Recast and Detour headers'
    local raylib='raylib and GLFW headers may be included only from src/game/\*\*/\*\.cpp \(rule P6\)'
    bcase "a raylib include in src/net" 1 src/net/Plant.cpp '#include <raylib.h>' "$raylib"
    bcase "a raymath include in src/core" 1 src/core/Plant.hpp '#include <raymath.h>' "$raylib"
    # Rule P6: game headers use our types only, so that a test includes any of them without raylib.
    bcase "a raylib include in a src/game header" 1 src/game/app/Plant.hpp '#include <raylib.h>' "$raylib" \
        'src/game/app/Plant\.hpp:1: '
    bcase "an include of raylib's GLFW in a src/game header" 1 src/game/render/Plant.hpp '#include <GLFW/glfw3.h>' \
        "$raylib" 'src/game/render/Plant\.hpp:1: '
    bcase "an rlgl include in src/game/render/Plant.cpp, two levels down, passes" 0 src/game/render/Plant.cpp \
        '#include <rlgl.h>' 'check-boundaries: PASS'

    # Rules P1 and P3: presentation reads the world through the client and starts no thread.
    bcase "a const_cast in src/game (P1)" 1 src/game/app/Plant.cpp 'int* f(const int* p) { return const_cast<int*>(p); }' \
        "src/game/ may not const_cast" 'src/game/app/Plant\.cpp:1: '
    bcase "a const_cast in a comment in src/game passes" 0 src/game/app/Plant.cpp \
        'int f(int x) { return x; } // never a const_cast here (P1)' 'check-boundaries: PASS'
    local header
    for header in sim/Simulation.hpp sim/Step.hpp sim/Phases.hpp sim/world/PhysicsWorld.hpp \
        sim/match/MatchPhases.hpp; do
        bcase "$header included from src/game (P1)" 1 src/game/screens/Plant.cpp "#include \"$header\"" \
            "src/game/ may not include the simulation's insides" 'src/game/screens/Plant\.cpp:1: '
    done
    bcase "sim/Simulation.hpp included from src/net passes" 0 src/net/Plant.cpp '#include "sim/Simulation.hpp"' \
        'check-boundaries: PASS'
    local thread
    for thread in 'std::thread worker([] {});' 'std::jthread worker([] {});' 'auto done = std::async([] {});'; do
        bcase "$thread in src/game (P3)" 1 src/game/app/Plant.cpp "void f() { $thread }" \
            "src/game/ may not start a thread" 'src/game/app/Plant\.cpp:1: '
    done
    bcase "std::thread in src/net passes" 0 src/net/Plant.cpp 'void f() { std::thread worker([] {}); worker.join(); }' \
        'check-boundaries: PASS'
    bcase "std::this_thread in src/game passes" 0 src/game/app/Plant.cpp \
        'void f() { std::this_thread::yield(); }' 'check-boundaries: PASS'

    # Rule P10 (M4): bots read the world and never step it, and the sim and the netcode never reach the bots.
    for header in sim/Simulation.hpp sim/Step.hpp sim/Phases.hpp sim/world/PhysicsWorld.hpp sim/match/MatchPhases.hpp \
        net/server/MatchServer.hpp game/app/LocalMatch.hpp; do
        bcase "$header included from src/bots (P10)" 1 src/bots/Plant.cpp "#include \"$header\"" \
            'src/bots/ may not include the step, the physics world, the netcode or the game' 'src/bots/Plant\.cpp:1: '
    done
    local bots='src/sim/ and src/net/ may not include anything under bots/'
    bcase "bots/NavGraph.hpp included from src/net (P10)" 1 src/net/Plant.cpp '#include "bots/NavGraph.hpp"' "$bots" \
        'src/net/Plant\.cpp:1: '
    bcase "bots/BotFactory.hpp included from src/sim/tools (P10)" 1 src/sim/tools/Plant.cpp \
        '#include <bots/BotFactory.hpp>' "$bots" 'src/sim/tools/Plant\.cpp:1: '
    bcase "bots/BotFactory.hpp included from src/game passes (practice makes its bots there)" 0 src/game/app/Plant.cpp \
        '#include "bots/BotFactory.hpp"' 'check-boundaries: PASS'
    bcase "the world, the seam and the arena included from src/bots pass" 0 src/bots/Plant.cpp \
        $'#include "sim/WorldState.hpp"\n#include "sim/tools/BotHook.hpp"\n#include "sim/world/ArenaDef.hpp"' \
        'check-boundaries: PASS'

    # Jolt and ENet are allowed in the .cpp files of their tree at any depth (M1's src/sim/world/, src/net/tools/...),
    # never in a header wherever it is, and never in the other tree or in one that only starts with the same name.
    local jolt='#include <Jolt/Jolt.h>' enet='#include <enet/enet.h>'
    bcase "a Jolt include in src/sim/world/Plant.cpp passes" 0 src/sim/world/Plant.cpp "$jolt" 'check-boundaries: PASS'
    bcase "a Jolt include two levels down, in src/sim/tools/deep/Plant.cpp, passes" 0 src/sim/tools/deep/Plant.cpp \
        "$jolt" 'check-boundaries: PASS'
    bcase "a Jolt include in the nested header src/sim/world/Plant.hpp" 1 src/sim/world/Plant.hpp "$jolt" \
        "Jolt headers $why src/sim/\*\.cpp and src/sim/\*\*/\*\.cpp" 'src/sim/world/Plant\.hpp:1: '
    bcase "a Jolt include in src/net/tools/Plant.cpp" 1 src/net/tools/Plant.cpp "$jolt" "Jolt headers $why" \
        'src/net/tools/Plant\.cpp:1: '
    bcase "a Jolt include in src/simx/Plant.cpp (not src/sim/)" 1 src/simx/Plant.cpp "$jolt" "Jolt headers $why" \
        'src/simx/Plant\.cpp:1: '
    bcase "an ENet include in src/net/tools/Plant.cpp passes" 0 src/net/tools/Plant.cpp "$enet" 'check-boundaries: PASS'
    bcase "an ENet include in the nested header src/net/model/Plant.hpp" 1 src/net/model/Plant.hpp "$enet" \
        "ENet headers $why src/net/\*\.cpp and src/net/\*\*/\*\.cpp" 'src/net/model/Plant\.hpp:1: '
    bcase "an ENet include in src/sim/world/Plant.cpp" 1 src/sim/world/Plant.cpp "$enet" "ENet headers $why" \
        'src/sim/world/Plant\.cpp:1: '

    bcase "struct Mesh {} and struct BoundingBox {} (only the derived list has the second)" 1 src/core/PlantNames.hpp \
        $'namespace kr::core {\nstruct Mesh {};\nstruct BoundingBox {};\n}' \
        'PlantNames\.hpp:2: struct Mesh' 'PlantNames\.hpp:3: struct BoundingBox' 'FAIL \(2 violation'

    # What C++ lets stand between the keyword and the name, and the other declaration forms.
    local form
    for form in 'struct alignas(16) Mesh {};' 'struct alignas(alignof(float)) Camera {};' 'struct [[nodiscard]] Mesh {};' \
        'struct [[nodiscard]] [[maybe_unused]] Ray {};' 'struct __attribute__((aligned(16))) Ray {};' \
        'class KR_API Mesh {};' 'struct KR_API alignas(16) Mesh {};' 'enum class [[deprecated]] Gesture { A };' \
        'using Image = int;' 'typedef int Texture;' '} Wave;'; do
        bcase "$form" 1 src/core/PlantDecl.hpp "$form" 'PlantDecl\.hpp:1: ' 'FAIL \(1 violation'
    done
    bcase "struct Pose, MeshData, ABMesh, a macro before another name, and a use of Mesh all pass" 0 \
        src/core/PlantOk.hpp $'namespace kr::core {\nstruct Pose {};\nstruct alignas(16) MeshData {};\nstruct ABMesh {};
class KR_API Pose2 {};\nstruct [[nodiscard]] Transformed {};\nMesh* use(Mesh* m);\n}' 'check-boundaries: PASS'
}

scase() { # NAME STATUS FILE TEXT REGEX...: the project with the shader FILE (TEXT has \n escapes)
    local name=$1 want=$2 file=$3 text=$4
    shift 4
    fresh shaders
    mkdir -p "$case_dir/assets/shaders"
    printf '%b' "$text" >"$case_dir/assets/shaders/$file"
    run "$case_dir" ./scripts/check-shaders.sh
    verdict "shaders: $name" "$want" "$@"
}

# REUSE-IgnoreStart
test_shaders() {
    project shaders check-shaders.sh
    ln -s "$root/packaging" "$work/shaders/packaging"
    fresh shaders
    run "$case_dir" ./scripts/check-shaders.sh
    verdict "shaders: no assets/shaders passes and says 0 shaders" 0 'check-shaders: PASS \(0 shaders'
    if ! command -v docker >/dev/null; then
        skip "shaders: the cases that run glslangValidator" "docker was not found"
        return
    fi
    local main=$'void main()\\n{\\n    c = vec4(1.0);\\n}\\n'
    scase "a clean shader, with an SPDX header and legacy words in comments before #version, passes" 0 ok.frag \
        "// SPDX-License-Identifier: GPL-3.0-or-later\\n// not varying, not attribute, not gl_FragColor\\n#version 330 core\\nout vec4 c;\\n$main" \
        'check-shaders: PASS \(1 shaders\)'
    scase "varying, gl_FragColor and texture2D" 1 bad.frag \
        '#version 330 core\nvarying vec2 uv;\nvoid main()\n{\n    gl_FragColor = texture2D(t, uv);\n}\n' 'uses legacy GLSL'
    scase "a shader that only makes glslang warn (it exits 0)" 1 warns.frag \
        "#version 330 core\\n#extension GL_ARB_no_such_extension : enable\\nout vec4 c;\\n$main" \
        'glslangValidator warns about a shader'
    scase "no #version line" 1 noversion.frag "out vec4 c;\\n$main" "must be exactly '#version 330 core'"
    scase "a glslang error" 1 error.frag '#version 330 core\nout vec4 c;\nvoid main()\n{\n    c = vec3(1.0);\n}\n' \
        'glslangValidator rejected a shader'
    scase "a name the gate would not read" 1 stray.fs '#version 330 core\nvoid main() {}\n' \
        'must be named \*\.vert or \*\.frag'
}
# REUSE-IgnoreEnd

# --- a fake build/ci for the maths and start-up gates --------------------------------

core_flags='-O2 -g -DNDEBUG -std=c++20 -ffp-contract=off -Wall -Wextra'
sim_flags="$core_flags -msse4.2 -mpopcnt"
jolt_flags='-O2 -g -DNDEBUG -std=c++17 -ffp-contract=off -msse4.2 -mpopcnt -mfpmath=sse'
other_flags='-O2 -g -DNDEBUG -std=c++20'

# cxx ARGS...: g++ with what the project's ci build uses.
cxx() {
    g++ -std=c++20 -O2 -g -DNDEBUG -ffp-contract=off "$@"
}

# archive DIR SOURCEDIR LIB [recursive]: every .cpp in SOURCEDIR becomes the object FILE.o,
# and all of them go into the archive LIB, the way CMake names the members of libkr_core.a.
# With "recursive", so do the .cpp files of its subdirectories, as kr_sim's GLOB_RECURSE
# takes them; their members keep bare names, as in CMake's archives.
archive() {
    local dir=$1 sources=$2 lib=$3 source objects=() files depth=(-maxdepth 1)
    [[ "${4:-}" != recursive ]] || depth=()
    mkdir -p "$(dirname "$lib")" "$dir/build/ci/obj"
    rm -f "$lib"
    mapfile -d '' -t files < <(find "$sources" "${depth[@]}" -name '*.cpp' -print0 | sort -z)
    for source in "${files[@]}"; do
        cxx -c "$source" -o "$dir/build/ci/obj/$(basename "$source").o" || return 1
        objects+=("$dir/build/ci/obj/$(basename "$source").o")
    done
    ar rcs "$lib" "${objects[@]}"
}

# binaries DIR: kartrush, kartrush-server and kr_tests, all one program made of the CPU
# check, a main() and a static initialiser, with symbols.
binaries() {
    local b="$1/build/ci" name
    mkdir -p "$b/bin" "$b/obj"
    g++ -std=c++20 -O2 -g -march=x86-64 -mtune=generic -c "$1/src/cpucheck/CpuCheck.cpp" -o "$b/obj/CpuCheck.o" &&
        g++ -std=c++20 -O2 -g -c "$1/src/game/main.cpp" -o "$b/obj/main.o" &&
        g++ -std=c++20 -O2 -g -c "$1/src/game/Other.cpp" -o "$b/obj/Other.o" &&
        g++ "$b/obj/main.o" "$b/obj/CpuCheck.o" "$b/obj/Other.o" -o "$b/bin/kartrush" || return 1
    for name in kartrush-server kr_tests; do
        cp "$b/bin/kartrush" "$b/bin/$name"
    done
}

# compile_db DIR: units.txt (one compile command per line, with the flags above) and from
# it compile_commands.json. A case changes a flag by editing units.txt with sed and
# calling render_db.
compile_db() {
    local b="$1/build/ci" source flags sim_sources
    # As in the real build, kr_sim's sources are found at any depth, the others in one directory.
    mapfile -d '' -t sim_sources < <(find "$1/src/sim" -name '*.cpp' -print0 | sort -z)
    : >"$b/units.txt"
    for source in "$1"/src/core/*.cpp "${sim_sources[@]}" "$1"/third_party/jolt/Jolt/Fake/*.cpp \
        "$1"/src/bots/*.cpp "$1"/src/cpucheck/*.cpp "$1"/src/game/*.cpp; do
        case "$source" in
        */src/core/* | */src/bots/*) flags=$core_flags ;;
        */src/sim/*) flags=$sim_flags ;;
        */Jolt/*) flags=$jolt_flags ;;
        *) flags=$other_flags ;;
        esac
        printf '{"directory": "%s", "command": "/usr/bin/c++ %s -c %s -o %s.o", "file": "%s", "output": "%s.o"}\n' \
            "$b" "$flags" "$source" "$(basename "$source")" "$source" "$(basename "$source")" >>"$b/units.txt"
    done
    render_db "$1"
}
render_db() {
    { printf '[\n'; paste -sd, "$1/build/ci/units.txt"; printf '\n]\n'; } >"$1/build/ci/compile_commands.json"
}

# write_ninja DIR [LINKFLAGS]: a build.ninja with the link statements of the executables
# and the archive, as CMake writes them. LINKFLAGS go on the link of kartrush.
write_ninja() {
    local name
    {
        printf 'ninja_required_version = 1.5\nrule CXX_COMPILER__x_RelWithDebInfo\n  command = c++ $FLAGS -c $in\n\n'
        for name in kartrush kartrush-server kr_tests; do
            printf 'build bin/%s: CXX_EXECUTABLE_LINKER__%s_RelWithDebInfo CMakeFiles/%s.dir/main.cpp.o | libkr_core.a\n' \
                "$name" "$name" "$name"
            printf '  FLAGS = -O2 -g -DNDEBUG\n  LINK_FLAGS = -pthread %s\n  LINK_LIBRARIES = libkr_core.a\n\n' \
                "$([[ $name == kartrush ]] && echo "${2:-}")"
        done
        printf 'build libkr_core.a: CXX_STATIC_LIBRARY_LINKER__kr_core_RelWithDebInfo CMakeFiles/kr_core.dir/a.o\n'
        printf '  FLAGS = -O2 -g -DNDEBUG\n  LINK_FLAGS =\n\n'
    } >"$1/build/ci/build.ninja"
}

# jolt_source DIR NAME BODY: a stand-in for Jolt's NAME.cpp, with a function that calls libm.
jolt_source() {
    put "$1/third_party/jolt/Jolt/Fake/$2.cpp" <<<"#include <cmath>
namespace JPH { float f$2(float a, float b) { return $3; } }"
}

# cpucheck_source ATTRIBUTE EXTRA BODY: src/cpucheck/CpuCheck.cpp, as in the real project
# but small: requireSupportedCpu() does BODY, and the constructor calls it.
cpucheck_source() {
    cat <<EOF
#include <cstdio>
namespace kr::cpucheck {
$2
void requireSupportedCpu()
{
$3
}
namespace {
$1 void requireSupportedCpuBeforeStaticInit()
{
    requireSupportedCpu();
}
} // namespace
} // namespace kr::cpucheck
EOF
}

test_ci_template() {
    project ci check-maths.sh check-initorder.sh maths-allowlist.txt
    local d="$work/ci" name
    for name in GearConstraint PathConstraint RackAndPinionConstraint SkeletalAnimation TrackedVehicleController \
        WheeledVehicleController; do
        jolt_source "$d" "$name" 'std::fmod(a, b)'
    done
    jolt_source "$d" Hair 'std::exp(a) + std::pow(a, b)'
    jolt_source "$d" Body 'a * b'
    put "$d/src/core/CoreClean.cpp" <<<'namespace kr::core { int coreClean(int x) { return x + 1; } }'
    put "$d/src/sim/SimClean.cpp" <<<'namespace kr::sim { int simClean(int x) { return x * 2; } }'
    put "$d/src/bots/BotsClean.cpp" <<<'namespace kr::bots { int botsClean(int x) { return x - 1; } }'
    put "$d/src/game/main.cpp" <<<'namespace kr::cpucheck { void requireSupportedCpu(); }
int main() { kr::cpucheck::requireSupportedCpu(); return 0; }'
    put "$d/src/game/Other.cpp" <<<'#include <cstdio>
namespace { struct Init { Init() { std::puts("a static initialiser, like Jolt'\''s"); } } init; }'
    cpucheck_source '__attribute__((constructor(101)))' '' '    std::puts("cpu ok");' | put "$d/src/cpucheck/CpuCheck.cpp"
    archive "$d" "$d/src/core" "$d/build/ci/libkr_core.a" &&
        archive "$d" "$d/src/sim" "$d/build/ci/libkr_sim.a" recursive &&
        archive "$d" "$d/src/bots" "$d/build/ci/libkr_bots.a" &&
        archive "$d" "$d/third_party/jolt/Jolt/Fake" "$d/build/ci/third_party/jolt/libJolt.a" && binaries "$d" ||
        die "cannot build the fake ci tree with g++"
    compile_db "$d"
    write_ninja "$d"
}

# rebuild_core: the archives of the case, from what src/core, src/sim and src/bots hold now.
rebuild_core() {
    archive "$case_dir" "$case_dir/src/core" "$case_dir/build/ci/libkr_core.a" &&
        archive "$case_dir" "$case_dir/src/sim" "$case_dir/build/ci/libkr_sim.a" recursive &&
        archive "$case_dir" "$case_dir/src/bots" "$case_dir/build/ci/libkr_bots.a" || die "cannot compile the plant"
    compile_db "$case_dir"
}
rebuild_binaries() { binaries "$case_dir" || die "cannot link the plant"; }

# --- the maths gate --------------------------------------------------------------------

mcase() { # NAME STATUS REGEX...: check-maths.sh on the case as it stands
    run "$case_dir" ./scripts/check-maths.sh
    verdict "maths: $1" "${@:2}"
}

# plant_case NAME STATUS FILE CODE REGEX...: a fresh case with CODE as src/core/FILE
plant_case() {
    local name=$1 want=$2 file=$3 code=$4
    shift 4
    fresh ci
    printf '%s\n' "$code" >"$case_dir/src/core/$file"
    rebuild_core
    mcase "$name" "$want" "$@"
}

test_maths() {
    fresh ci
    # M4 re-pin: the gate covers kr_bots too (review I7), so the fake build's three units are counted, not two.
    mcase "the fake ci build is clean (kr_core, kr_sim, kr_bots, Jolt's 8 allowlisted references, the flags)" 0 \
        'check-maths: PASS' 'Jolt: 8 objects, 8 libm references' 'flags: 3 kr_core, kr_sim and kr_bots units end in'

    local sin='#include <cmath>'
    plant_case "a run-time std::sin is caught, by the objects and by the source rule" 1 PlantSin.cpp \
        "$sin"$'\nnamespace kr::core { float f(int a) { return std::sin(static_cast<float>(a)); } }' \
        'libkr_core\.a PlantSin\.cpp\.o sinf' 'src/core/PlantSin\.cpp:2: .*std::sin\(' 'FAIL \(2 check'

    # kr_sim takes its sources from subdirectories too (M1's src/sim/world/, src/sim/kart/...): so must the gate.
    fresh ci
    printf '%s\n' "$sin" 'namespace kr::sim { float f(float x) { return std::sin(x); } }' |
        put "$case_dir/src/sim/world/PlantSin.cpp"
    rebuild_core
    mcase "a run-time std::sin in a subdirectory, src/sim/world/, is caught by the objects and by the source rule" 1 \
        'libkr_sim\.a PlantSin\.cpp\.o sinf' 'src/sim/world/PlantSin\.cpp:2: .*std::sin\(' 'FAIL \(2 check'
    # M4 (review I7): the bots' decisions feed gates that run on three platforms, so kr_bots is held to the same rule.
    fresh ci
    printf '%s\n' "$sin" 'namespace kr::bots { float f(float y, float x) { return std::atan2(y, x); } }' |
        put "$case_dir/src/bots/PlantAtan2.cpp"
    rebuild_core
    mcase "a run-time std::atan2 in src/bots is caught, by the objects and by the source rule" 1 \
        'libkr_bots\.a PlantAtan2\.cpp\.o atan2f' 'src/bots/PlantAtan2\.cpp:2: .*std::atan2\(' 'FAIL \(2 check'
    plant_case "a std::sin of a constant, folded away, is caught by the source rule alone" 1 PlantSin.cpp \
        "$sin"$'\nnamespace kr::core { float f(int a) { return std::sin(1.0f) + static_cast<float>(a); } }' \
        'src/core/PlantSin\.cpp:2: .*std::sin\(1\.0f\)' '!libkr_core\.a PlantSin' 'FAIL \(1 check'
    plant_case "sin and cos of one value, which GCC fuses into sincosf, are caught" 1 PlantSin.cpp \
        "$sin"$'\nnamespace kr::core { float f(float x) { return std::sin(x) * std::cos(x); } }' \
        'libkr_core\.a PlantSin\.cpp\.o sincosf'
    plant_case "a global-qualified ::sinf of a constant is caught by the source rule" 1 PlantSin.cpp \
        "$sin"$'\nnamespace kr::core { float f() { return ::sinf(1.0f); } }' 'src/core/PlantSin\.cpp:2: .*::sinf\(1\.0f\)'
    plant_case "__builtin_sin of a constant is caught by the source rule" 1 PlantSin.cpp \
        'namespace kr::core { double f() { return __builtin_sin(1.0); } }' 'src/core/PlantSin\.cpp:1: .*__builtin_sin\(1\.0\)'
    plant_case "an unqualified sinf of a run-time value is caught by the objects (not by its name)" 1 PlantSin.cpp \
        "$sin"$'\nnamespace kr::core { float f(float x) { return sinf(x); } }' \
        'libkr_core\.a PlantSin\.cpp\.o sinf' '!must not call libm maths functions'

    fresh ci
    grep -v 'Hair.cpp.o *powf' "$case_dir/scripts/maths-allowlist.txt" >"$case_dir/allow.txt"
    cp "$case_dir/allow.txt" "$case_dir/scripts/maths-allowlist.txt"
    mcase "a Jolt reference that is not on the allowlist is caught" 1 'does not allow' 'Hair\.cpp\.o powf'

    fresh ci
    jolt_source "$case_dir" Body 'std::cos(a) + b'
    archive "$case_dir" "$case_dir/third_party/jolt/Jolt/Fake" "$case_dir/build/ci/third_party/jolt/libJolt.a" ||
        die "cannot compile the Jolt plant"
    mcase "a Jolt object that is not on the allowlist and calls cosf is caught" 1 'Body\.cpp\.o cosf'

    fresh ci
    put "$case_dir/src/game/Other.cpp" <<<'namespace JPH { struct Hair { int run(); }; int Hair::run() { return 1; } }'
    rebuild_binaries
    mcase "Jolt's Hair in a binary is caught (R9)" 1 'kr_tests contains [0-9]+ JPH::Hair symbols'

    # What must pass: our own functions with libm's names inside theirs, and the exact functions.
    fresh ci
    put "$case_dir/src/core/PlantLog.cpp" <<'EOF'
#include <cstdarg>
#include <cstdio>
namespace kr::core {
void logf(int level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void logf(int level, const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    std::printf("[%d] ", level);
    std::vprintf(fmt, args);
    va_end(args);
}
} // namespace kr::core
EOF
    put "$case_dir/src/core/PlantLogUse.cpp" <<'EOF'
namespace kr::core {
void logf(int level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void useLog(int x)
{
    logf(1, "x=%d", x);
    kr::core::logf(2, "y=%d", x);
}
} // namespace kr::core
EOF
    rebuild_core
    mcase "kr::core::logf declared, defined and called passes (it is not libm's logf)" 0 'check-maths: PASS'

    fresh ci
    put "$case_dir/src/core/PlantDetDef.cpp" <<'EOF'
namespace kr::core::det {
float sin(float x) { return x - x * x * x * (1.0f / 6.0f); }
float cos(float x) { return 1.0f - x * x * 0.5f; }
void sinCos(float x, float& s, float& c) { s = sin(x); c = cos(x); }
float atan2(float y, float x) { return y / (x + 1.0f); }
float acos(float x) { return 1.5f - x; }
float exp(float x) { return 1.0f + x; }
} // namespace kr::core::det
EOF
    put "$case_dir/src/core/PlantDetUse.cpp" <<'EOF'
namespace kr::core::det {
float sin(float x);
float cos(float x);
void sinCos(float x, float& s, float& c);
float atan2(float y, float x);
float acos(float x);
float exp(float x);
} // namespace kr::core::det
namespace kr::core {
float useDet(float x)
{
    float s = 0.0f, c = 0.0f;
    det::sinCos(x, s, c);
    return det::sin(x) + det::cos(x) + det::atan2(x, s) + det::acos(c) + det::exp(x);
}
} // namespace kr::core
EOF
    rebuild_core
    mcase "kr::core::det::sin, cos, sinCos, atan2, acos and exp, defined and called from another object, pass" 0 \
        'check-maths: PASS'
    # The case above proves something only if the object really has the mangled names undefined.
    nm -u "$case_dir/build/ci/obj/PlantDetUse.cpp.o" | grep -q ' U _ZN2kr4core3det3sinEf' || {
        failed=$((failed + 1))
        echo "FAIL  maths: the det:: plant has no undefined _ZN2kr4core3det3sinEf for the gate to look at"
    }

    plant_case "std::sqrt, floor, ldexp, fabs, fmin and fmax (the exact functions) pass" 0 PlantExact.cpp \
        "$sin"$'\nnamespace kr::core { float f(float x) { return std::sqrt(x) + std::floor(x) + std::ldexp(x, 2) +
std::fabs(x) + std::fmin(x, 1.0f) + std::fmax(x, 2.0f); } }' 'check-maths: PASS'
    plant_case "an unqualified sinf of a constant passes (by design: it folds to a constant on every platform)" 0 \
        PlantFolded.cpp "$sin"$'\nnamespace kr::core { float f() { return sinf(1.0f); } }' 'check-maths: PASS'

    test_flags
}

# --- the flags, part of the maths gate -------------------------------------------------------

test_flags() {
    local name edit why link
    while IFS='|' read -r name edit why; do
        fresh ci
        sed -i "$edit" "$case_dir/build/ci/units.txt"
        render_db "$case_dir"
        mcase "flags: $name" 1 'check-maths: FAIL: compile or link flags that ADR-002 forbids' "$why"
    done <<'EOF'
-ffp-contract=fast on a kr_core unit|/src\/core\/CoreClean/ s/-ffp-contract=off/-ffp-contract=fast/|src/core/CoreClean\.cpp: its last -ffp-contract= must be off, but it is -ffp-contract=fast
no -ffp-contract on a kr_sim unit|/src\/sim\/SimClean/ s/ -ffp-contract=off//|src/sim/SimClean\.cpp: its last -ffp-contract= must be off, but it is absent
-ffp-contract=fast after =off (the last one wins)|/src\/core\/CoreClean/ s/-ffp-contract=off/-ffp-contract=off -ffp-contract=fast/|but it is -ffp-contract=fast
-ffast-math on a kr_sim unit|/src\/sim\/SimClean/ s/ -std=c++20/ -std=c++20 -ffast-math/|src/sim/SimClean\.cpp: -ffast-math
-mfma on a Jolt unit|/Fake\/GearConstraint/ s/ -msse4.2/ -msse4.2 -mfma/|Fake/GearConstraint\.cpp: -mfma
-Ofast on a unit of the game|/src\/game\/main/ s/ -std=c++20/ -std=c++20 -Ofast/|src/game/main\.cpp: -Ofast
-mavx2 and -march=native on one unit|/src\/core\/CoreClean/ s/ -Wall/ -mavx2 -march=native -Wall/|CoreClean\.cpp: -mavx2 -march=native
-funsafe-math-optimizations on a Jolt unit|/Fake\/Body/ s/ -std=c++17/ -std=c++17 -funsafe-math-optimizations/|Fake/Body\.cpp: -funsafe-math-optimizations
-ffinite-math-only and -fassociative-math|/Fake\/Hair/ s/ -std=c++17/ -std=c++17 -ffinite-math-only -fassociative-math/|-ffinite-math-only -fassociative-math
-mavx512f on a Jolt unit (Jolt's USE_AVX512 is off)|/Fake\/PathConstraint/ s/ -mpopcnt/ -mpopcnt -mavx512f/|Fake/PathConstraint\.cpp: -mavx512f
no kr_core or kr_sim unit at all|/\/src\/core\//d;/\/src\/sim\//d|no translation unit of kr_core or kr_sim
-ffp-contract=fast on a kr_bots unit|/src\/bots\/BotsClean/ s/-ffp-contract=off/-ffp-contract=fast/|src/bots/BotsClean\.cpp: its last -ffp-contract= must be off, but it is -ffp-contract=fast
no kr_bots unit at all|/\/src\/bots\//d|no translation unit of kr_bots
EOF

    fresh ci
    sed -i '/src\/core\/CoreClean/ s/-ffp-contract=off/-ffp-contract=fast -ffp-contract=off/' "$case_dir/build/ci/units.txt"
    render_db "$case_dir"
    mcase "flags: -ffp-contract=off after =fast is fine (the last one wins)" 0 'check-maths: PASS'

    for link in -ffast-math -Ofast -march=native; do
        fresh ci
        write_ninja "$case_dir" "$link"
        mcase "flags: $link on a link line of build.ninja" 1 "build\.ninja, link of bin/kartrush, LINK_FLAGS: $link"
    done
    fresh ci
    printf 'ninja_required_version = 1.5\n' >"$case_dir/build/ci/build.ninja"
    mcase "flags: a build.ninja without link statements fails closed" 1 'build\.ninja has no link statement'
    fresh ci
    printf 'not json' >"$case_dir/build/ci/compile_commands.json"
    mcase "flags: an unreadable compile_commands.json is 'could not run' (2), not a pass" 2 \
        'check-maths: error: cannot read the compile flags'
}

# --- the start-up gate -----------------------------------------------------------------------

icase() { # NAME STATUS REGEX...: check-initorder.sh on the case as it stands
    run "$case_dir" ./scripts/check-initorder.sh
    verdict "initorder: $1" "${@:2}"
}

# iplant NAME STATUS ATTRIBUTE EXTRA BODY REGEX...: a fresh case whose CPU check is
# written and linked as given
iplant() {
    local name=$1 want=$2
    fresh ci
    cpucheck_source "$3" "$4" "$5" | put "$case_dir/src/cpucheck/CpuCheck.cpp"
    rebuild_binaries
    shift 5
    icase "$name" "$want" "$@"
}

test_initorder() {
    local ctor='__attribute__((constructor(101)))' puts='    std::puts("cpu ok");' hook='static void (*volatile hook)() = &helper; hook();'
    fresh ci
    icase "the constructor is first of the .init_array entries and reaches baseline code only" 0 \
        'check-initorder: kartrush: the CPU check is first of [0-9]+ \.init_array entries' 'check-initorder: PASS'
    iplant "the constructor attribute removed is caught" 1 '[[maybe_unused]]' '' "$puts" \
        'first entry of \.init_array is not the CPU check\. It is: ' 'frame_dummy|_GLOBAL__sub_I'
    iplant "only the priority removed is caught (the constructor then comes behind frame_dummy)" 1 \
        '__attribute__((constructor))' '' "$puts" 'first entry of \.init_array is not the CPU check' \
        '\[1\] 0x[0-9a-f]+ kr::cpucheck::\(anonymous namespace\)::requireSupportedCpuBeforeStaticInit'
    iplant "a popcnt in code that runs before the check has passed is caught" 1 "$ctor" \
        '__attribute__((target("popcnt"), noinline)) unsigned planted(unsigned v) { return static_cast<unsigned>(__builtin_popcount(v)); }' \
        '    std::printf("%u", planted(7u));' 'planted\(unsigned int\) uses popcnt'
    iplant "an indirect call before the check is caught (it cannot be followed)" 1 "$ctor" 'void helper() {}' \
        "    $hook std::puts(\"cpu ok\");" 'makes an indirect call'
    iplant "an indirect tail jump before the check is caught like an indirect call" 1 "$ctor" 'void helper() {}' \
        "    std::puts(\"cpu ok\"); $hook" 'makes an indirect jump'

    fresh ci
    strip "$case_dir/build/ci/bin/kr_tests"
    icase "a stripped binary fails closed instead of passing unread" 1 \
        'kr_tests: the first entry of \.init_array is not the CPU check. It is: \(no symbol\)'

    # Other spellings of objdump's output, made by an objdump in front on the PATH: older binutils
    # print callq and jmpq and must still be followed; a format whose calls are not recognised at
    # all must stop the check, not leave it walking nothing.
    local real_objdump popcnt
    real_objdump=$(command -v objdump)
    mkdir -p "$work/bin"
    popcnt='__attribute__((target("popcnt"), noinline)) unsigned planted(unsigned v) { return __builtin_popcount(v); }'
    printf '#!/bin/sh\n%s "$@" | sed "s/\\tcall /\\tcallq /;s/\\tjmp /\\tjmpq /"\n' "$real_objdump" >"$work/bin/objdump"
    chmod +x "$work/bin/objdump"
    PATH="$work/bin:$PATH" iplant "callq and jmpq (older binutils) are followed too" 1 "$ctor" "$popcnt" \
        '    std::printf("%u", planted(7u));' 'planted\(unsigned int\) uses popcnt'
    printf '#!/bin/sh\n%s "$@" | sed "s/\\tcall /\\tinvoke /;s/\\tjmp /\\tgoto /"\n' "$real_objdump" >"$work/bin/objdump"
    PATH="$work/bin:$PATH" iplant "an objdump whose calls are not recognised stops the check (2); the walk does not shrink" 2 \
        "$ctor" '' "$puts" 'no call instruction was recognised'
}

# --- the orchestrator ------------------------------------------------------------------------

test_check_all() {
    project all check-all.sh
    local d="$work/all" step
    put "$d/scripts/stub" <<'EOF'
#!/usr/bin/env bash
# A step that does nothing but note its arguments in the project, unless the project holds a file "fail-STEP".
name=$(basename "$0" .sh)
echo "$name $*" >>"$(dirname "$0")/../stub-args.txt"
if [[ -e "$(dirname "$0")/../fail-$name" ]]; then
    echo "stub $name: failing on purpose" >&2
    exit 1
fi
if [[ "$name" == check-shaders && -e "$(dirname "$0")/../zero-shaders" ]]; then
    echo "check-shaders: PASS (0 shaders: assets/shaders does not exist yet)"
else
    echo "stub $name ran"
fi
EOF
    for step in bootstrap-tools check-format check-reuse test-offscreen check-boundaries check-maths check-initorder \
        check-shaders build-linux build-windows test-windows test-online; do
        cp "$d/scripts/stub" "$d/scripts/$step.sh"
        chmod +x "$d/scripts/$step.sh"
    done
    # The soak step runs the dev build's kartrush: a stub that notes its arguments in the project, and fails when the
    # project holds a file "fail-soak", or, for the combat soak only, "fail-combat-soak". A bot soak (M4) prints a report
    # with its "bot_seats": 8 line, which "no-bot-seats" leaves out; it misses a budget (the report, then exit status 1)
    # with "fail-bot-soak" at every level and seed, or "fail-bot-soak-LEVEL-SEED" at that one (R-M4-2); and it ends with
    # status 3 and no report, which is no verdict on its budgets, with "crash-bot-soak-LEVEL-SEED". M6 Task 16: a bot
    # soak with --arena reports that arena ("wrong-arena": proving-grounds instead), and every combat report says
    # "weapons_ok": true, false for the v1 combat soak with "no-weapons" and for an arena's bot soaks with
    # "no-weapons-ARENA".
    put "$d/build/dev/bin/kartrush" <<'EOF2'
#!/bin/sh
here="$(dirname "$0")/../../.."
echo "kartrush $*" >>"$here/soak-args.txt"
if [ -e "$here/fail-soak" ]; then
    echo "stub kartrush: failing on purpose" >&2
    exit 1
fi
case " $* " in
*" --bot-skill "*)
    level="" seed="" arena="" previous=""
    for argument in "$@"; do
        [ "$previous" = --bot-skill ] && level=$argument
        [ "$previous" = --seed ] && seed=$argument
        [ "$previous" = --arena ] && arena=$argument
        previous=$argument
    done
    if [ -e "$here/crash-bot-soak-$level-$seed" ]; then
        echo "stub kartrush: the $level bot soak at seed $seed crashes on purpose" >&2
        exit 3
    fi
    [ -e "$here/no-bot-seats" ] && exit 0
    weapons=true
    [ -n "$arena" ] && [ -e "$here/no-weapons-$arena" ] && weapons=false
    printf '{\n'
    if [ -n "$arena" ]; then
        [ -e "$here/wrong-arena" ] && arena=proving-grounds
        printf '  "arena": "%s",\n' "$arena"
    fi
    if [ -e "$here/fail-bot-soak" ] || [ -e "$here/fail-bot-soak-$level-$seed" ]; then
        printf '  "bot_seats": 8,\n  "weapons_ok": %s,\n  "budgets_ok": false\n}\n' "$weapons"
        echo "stub kartrush: the $level bot soak at seed $seed misses a budget on purpose" >&2
        exit 1
    fi
    printf '  "bot_seats": 8,\n  "weapons_ok": %s,\n  "budgets_ok": true\n}\n' "$weapons"
    ;;
*" --combat "*)
    if [ -e "$here/fail-combat-soak" ]; then
        echo "stub kartrush: the combat soak fails on purpose" >&2
        exit 1
    fi
    weapons=true
    [ -e "$here/no-weapons" ] && weapons=false
    printf '{\n  "weapons_ok": %s,\n  "budgets_ok": true\n}\n' "$weapons"
    ;;
esac
EOF2
    chmod +x "$d/build/dev/bin/kartrush"
    # A cmake whose --preset NAME fails when the project holds a file "fail-NAME" (the dev and ci steps).
    printf '#!/bin/sh\n[ "$1" = --preset ] && [ -e "$(dirname "$0")/../../../fail-$2" ] && exit 1\nexit 0\n' \
        >"$d/.tools/venv/bin/cmake"
    # A ctest that notes its arguments in the project, for the cases about the real-time tests.
    printf '#!/bin/sh\necho "ctest $*" >>"$(dirname "$0")/../../../ctest-args.txt"\n' >"$d/.tools/venv/bin/ctest"
    chmod +x "$d/.tools/venv/bin/ctest"

    acase() { # NAME STATUS MARKERS OPTION REGEX...: check-all.sh OPTION in a project with the files MARKERS (spaced)
        local name=$1 want=$2 markers=$3 option=$4 marker
        shift 4
        fresh all
        for marker in $markers; do
            touch "$case_dir/$marker"
        done
        run "$case_dir" ./scripts/check-all.sh $option
        verdict "check-all: $name" "$want" "$@"
    }
    acase "--quick runs 12 steps and stops after the shader check" 0 "" --quick \
        'check-all --quick: 12 steps' '12  shaders +PASS' ' 5  soak +PASS' ' 6  offscreen +PASS' '!linux' '!windows' \
        'check-all: PASS: all 12 steps of --quick'
    acase "the full run has 14 steps, the container ones included" 0 "" "" \
        'check-all: 14 steps' '13  linux +PASS' '14  windows +PASS' 'check-all: PASS: all 14 steps passed'
    acase "a failing step is FAIL, its log is shown, the exit status is 1, the other steps still run" 1 \
        fail-check-format --quick ' 2  format +FAIL' ' 4  dev +PASS' '---- format failed' \
        'stub check-format: failing on purpose' 'check-all: FAIL: 1 of 12 steps failed \(format\)'
    acase "a failing soak is FAIL, its log is shown, and the steps after it still run" 1 fail-soak --quick \
        ' 4  dev +PASS' ' 5  soak +FAIL' ' 6  offscreen +PASS' ' 7  asan +PASS' '---- soak failed' \
        'stub kartrush: failing on purpose' 'check-all: FAIL: 1 of 12 steps failed \(soak\)'
    acase "a failing combat soak alone is a failing soak step (M3)" 1 fail-combat-soak --quick ' 5  soak +FAIL' \
        'stub kartrush: the combat soak fails on purpose' 'check-all: FAIL: 1 of 12 steps failed \(soak\)'
    acase "a bot soak that misses a budget at all 3 seeds fails the soak step (M4 D15, R-M4-2)" 1 fail-bot-soak --quick \
        ' 5  soak +FAIL' 'stub kartrush: the easy bot soak at seed 3 misses a budget on purpose' \
        'soak: the easy bot soak missed a budget at 3 of 3 seeds' 'check-all: FAIL: 1 of 12 steps failed \(soak\)'
    local level
    for level in easy normal hard; do
        acase "the $level bot soak alone missing a budget at 2 of its 3 seeds fails the soak step (R-M4-2)" 1 \
            "fail-bot-soak-$level-1 fail-bot-soak-$level-3" --quick ' 5  soak +FAIL' \
            "soak: the $level bot soak missed a budget at 2 of 3 seeds" 'check-all: FAIL: 1 of 12 steps failed \(soak\)'
    done
    acase "a bot soak run with no verdict on its budgets fails the soak step, though it is 1 of 3 (R-M4-2)" 1 \
        crash-bot-soak-normal-2 --quick ' 5  soak +FAIL' 'the normal bot soak at seed 2 ended with status 3' \
        'check-all: FAIL: 1 of 12 steps failed \(soak\)'
    acase "a bot soak whose report shows no 8 bot seats fails the soak step (M4, review minor 10)" 1 no-bot-seats \
        --quick ' 5  soak +FAIL' "the easy bot soak's report at seed 1 does not show its 8 bot seats" \
        'check-all: FAIL: 1 of 12 steps failed \(soak\)'
    # R-M4-2: one run of three that misses a budget is tolerated, and the step's log keeps every run's report.
    fresh all
    touch "$case_dir/fail-bot-soak-hard-2"
    run "$case_dir" ./scripts/check-all.sh --quick
    ((status != 0)) || output="$(cat "$case_dir/build/check/soak.log" 2>&1)
reports: $(grep -c '"bot_seats": 8,' "$case_dir/build/check/soak.log" 2>&1)"
    verdict "check-all: a bot soak run of three that misses a budget is tolerated (R-M4-2); the log has every report" 0 \
        'soak: the hard bot soak at seed 2 exited with status 1' \
        'stub kartrush: the hard bot soak at seed 2 misses a budget on purpose' \
        'soak: the hard bot soak passed at 2 of 3 seeds' 'soak: the easy bot soak passed at 3 of 3 seeds' \
        'soak: the normal bot soak on sky-docks passed at 3 of 3 seeds' 'reports: 15$'
    # M6 Task 16: the v1 lines need all 8 weapons used (spec 9.4), and an arena's soak a report of that arena (I4).
    acase "a v1 combat soak that did not use all 8 weapons fails the soak step (M6 Task 16)" 1 no-weapons --quick \
        ' 5  soak +FAIL' 'soak: the v1 combat soak did not use all 8 weapons' \
        'check-all: FAIL: 1 of 12 steps failed \(soak\)'
    acase "an arena's bot soak that never uses all 8 weapons misses at every seed and fails the soak step" 1 \
        no-weapons-lava-isle --quick ' 5  soak +FAIL' \
        'soak: the normal bot soak on lava-isle at seed 2 did not use all 8 weapons' \
        'soak: the normal bot soak on lava-isle missed a budget at 3 of 3 seeds' \
        'check-all: FAIL: 1 of 12 steps failed \(soak\)'
    # R-M6-6: Sky Docks' bot soak is reported, not gated; its misses stay in the step's log.
    fresh all
    touch "$case_dir/no-weapons-sky-docks"
    run "$case_dir" ./scripts/check-all.sh --quick
    ((status != 0)) || output="$(cat "$case_dir/build/check/soak.log" 2>&1)"
    verdict "check-all: Sky Docks' bot soak missing at every seed leaves the soak step passing (R-M6-6)" 0 \
        'soak: the normal bot soak on sky-docks at seed 2 did not use all 8 weapons' \
        'soak: the normal bot soak on sky-docks passed at 0 of 3 seeds \(reported, not gated: R-M6-6\)'
    acase "an arena's bot soak whose report names another arena fails the soak step at once (review I4)" 1 \
        wrong-arena --quick ' 5  soak +FAIL' 'soak: the normal bot soak on lava-isle at seed 1 reported another arena' \
        '!on lava-isle at seed 2' 'check-all: FAIL: 1 of 12 steps failed \(soak\)'
    # M5 D18: the windows step ends with the online matches, after the Wine tests.
    acase "a failing test-online.sh fails the windows step, and its log is shown" 1 fail-test-online "" \
        '13  linux +PASS' '14  windows +FAIL' '---- windows failed' 'stub test-online: failing on purpose' \
        'check-all: FAIL: 1 of 14 steps failed \(windows\)'
    fresh all
    run "$case_dir" ./scripts/check-all.sh
    ((status != 0)) || output=$(grep -E '^(build|test)-windows|^test-online' "$case_dir/stub-args.txt" 2>&1)
    verdict "check-all: the windows step runs test-online.sh after the Wine tests (M5 D18)" 0 \
        $'^build-windows \ntest-windows \ntest-online $'
    acase "a failing off-screen gate is FAIL, its log is shown, and the steps after it still run" 1 \
        fail-test-offscreen --quick ' 6  offscreen +FAIL' ' 7  asan +PASS' '---- offscreen failed' \
        'stub test-offscreen: failing on purpose' 'check-all: FAIL: 1 of 12 steps failed \(offscreen\)'
    acase "when the dev build fails, the soak and the off-screen gate, which run its kartrush, are SKIP" 1 fail-dev \
        --quick ' 4  dev +FAIL' ' 5  soak +SKIP +- +needs dev' ' 6  offscreen +SKIP +- +needs dev' ' 7  asan +PASS' \
        'check-all: FAIL: 1 of 12 steps failed \(dev\), 2 skipped \(soak offscreen\)'
    acase "when the ci build fails, maths and initorder are SKIP, which is a failure too" 1 fail-ci --quick \
        ' 8  ci +FAIL' '10  maths +SKIP +- +needs ci' '11  initorder +SKIP' '12  shaders +PASS' \
        'check-all: FAIL: 1 of 12 steps failed \(ci\), 2 skipped \(maths initorder\)'
    acase "when the tools cannot be installed, everything that needs them is SKIP" 1 fail-bootstrap-tools --quick \
        ' 1  bootstrap-tools +FAIL' ' 2  format +SKIP' ' 6  offscreen +SKIP' ' 7  asan +SKIP' ' 9  boundaries +PASS' \
        '9 skipped \(format reuse dev soak offscreen asan ci maths initorder\)'
    acase "a gate that passed because it had nothing to check says so in the table" 0 zero-shaders --quick \
        '12  shaders +PASS .*checked nothing \(0 shaders\)'
    acase "an unknown option is a usage error" 2 "" --bogus 'usage: scripts/check-all\.sh'

    ccase() { # NAME OPTION REGEX...: check-all.sh OPTION passes, judged by what its ctest runs were given
        local name=$1 option=$2
        shift 2
        fresh all
        run "$case_dir" ./scripts/check-all.sh $option
        ((status != 0)) || output=$(cat "$case_dir/ctest-args.txt" 2>&1)
        verdict "check-all: $name" 0 "$@"
    }
    ccase "--quick leaves the real-time tests out of both ctest runs (M4)" --quick \
        'ctest --preset dev -E Realtime' 'ctest --preset asan -E Realtime'
    ccase "the full run gives ctest no filter, so the real-time tests run too" "" \
        'ctest --preset dev' 'ctest --preset asan' '!-E' '!Realtime'

    # The soak is the 8-client, 60 s virtual-time match of the dev build, then M3's 180 s combat soak, then M4's 180 s
    # bot soaks at each level (D15; review I3), each at seeds 1, 2 and 3 (R-M4-2), then M6's normal ones on lava-isle
    # and sky-docks (Task 16), in --quick too.
    scase() { # NAME OPTION: check-all.sh OPTION passes, and the soak ran with exactly the plans' arguments
        local name=$1 option=$2 level seed arena
        fresh all
        run "$case_dir" ./scripts/check-all.sh $option
        ((status != 0)) || output=$(cat "$case_dir/soak-args.txt" 2>&1)
        local want=$'^kartrush --sim-match --clients 8 --seconds 60\n'
        want+='kartrush --sim-match --combat --clients 8 --seconds 180 --fire-every 30'
        for level in easy normal hard; do
            for seed in 1 2 3; do
                want+=$'\n'"kartrush --sim-match --combat --bots 8 --bot-skill $level --seconds 180 --seed $seed"
            done
        done
        for arena in lava-isle sky-docks; do # M6 Task 16
            for seed in 1 2 3; do
                want+=$'\n'"kartrush --sim-match --combat --bots 8 --bot-skill normal --seconds 180 --seed $seed"
                want+=" --arena $arena"
            done
        done
        verdict "check-all: $name" 0 "$want\$"
    }
    scase "--quick runs the soaks: M1's, the --combat one, the bot soaks at each level, then on each new arena" --quick
    scase "the full run runs the soaks too" ""

    # The off-screen gate gets check-all's mode: --quick leaves out its runs in real time.
    ocase() { # NAME OPTION REGEX: check-all.sh OPTION passes, and test-offscreen.sh ran with the arguments REGEX says
        local name=$1 option=$2
        fresh all
        run "$case_dir" ./scripts/check-all.sh $option
        ((status != 0)) || output=$(grep '^test-offscreen' "$case_dir/stub-args.txt" 2>&1)
        verdict "check-all: $name" 0 "$3"
    }
    ocase "--quick passes --quick on to test-offscreen.sh" --quick '^test-offscreen --quick$'
    ocase "the full run gives test-offscreen.sh no option, so its real-time runs run too" "" '^test-offscreen $'
}

test_format
test_reuse
test_boundaries
test_shaders
test_ci_template
test_maths
test_initorder
test_check_all

printf '\ntest-gates: %d cases behaved, %d did not, %d skipped\n' "$passed" "$failed" "$skipped"
((failed == 0 && skipped == 0))
