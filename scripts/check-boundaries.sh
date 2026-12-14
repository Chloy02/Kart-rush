#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Dependency-boundary gate over src/. Fails if
#   - a Jolt header is included from anywhere but a .cpp file under src/sim/, at any
#     depth (src/sim/**/*.cpp: the sim's world/, kart/ and tools/ too),
#   - an ENet header is included from anywhere but a .cpp file under src/net/, at any
#     depth (src/net/**/*.cpp),
#   - a Recast or Detour header is included from anywhere but src/bots/*.cpp,
#   - a raylib header (raylib.h, rlgl.h, raymath.h, ...) or the GLFW header that raylib
#     bundles (GLFW/glfw3.h) is included from anywhere but a .cpp file under src/game/,
#     at any depth (rule P6: every game header uses our own types, so that tests include
#     any of them without raylib),
#   - src/game/ has a const_cast, or includes sim/Simulation.hpp, sim/Step.hpp,
#     sim/Phases.hpp, sim/world/PhysicsWorld.hpp or sim/match/MatchPhases.hpp (rule P1:
#     presentation reads the world through PredictedClient's const accessors and cannot
#     bypass the netcode; M3 adds the combat tick's internals),
#   - src/game/ names std::thread, std::jthread or std::async (rule P3: the main thread
#     owns the window and every presentation object; the only other thread is the
#     match server's, in src/net/),
#   - src/bots/ includes sim/Simulation.hpp, sim/Step.hpp, sim/Phases.hpp,
#     sim/world/PhysicsWorld.hpp, sim/match/MatchPhases.hpp or anything under net/ or
#     game/, or src/sim/ or src/net/ includes anything under bots/ (rule P10, M4: bots
#     read the world and never step it, and the tools only receive them),
#   - or any type of ours is declared with the name of a global type that
#     third_party/raylib/src/raylib.h declares.
# The last rule exists because src/game/ sees both our headers and raylib's, where
# a second Transform or Mesh would clash (ruling R7: our Transform became Pose).
# The names are read from raylib.h on every run, so a raylib upgrade cannot leave
# the list stale. Comments are ignored (the text after //), so that a comment can
# talk about #include <Jolt/Jolt.h> or "a struct Mesh". Both kinds of include, <...>
# and "...", count. The scope is src/. tests/ is not scanned: the CMake targets keep
# every third-party include path private, so a test cannot include one anyway.
#
# Exit status: 0 clean, 1 violations, 2 the check could not run.
set -euo pipefail
export LC_ALL=C

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
raylib_header=third_party/raylib/src/raylib.h

die() {
    printf 'check-boundaries: error: %s\n' "$*" >&2
    exit 2
}

cd "$root"
[[ -f "$raylib_header" ]] || die "$root/$raylib_header is missing"
mapfile -d '' -t files < <(find src -type f -print0 | sort -z)
((${#files[@]} > 0)) || die "found no files under $root/src"

# The global type names raylib.h declares, one per line, sorted. There are four forms:
#   typedef struct Vector2 {  /  typedef enum bool {       the tag after struct or enum
#   } ConfigFlags;                                         the name that closes an anonymous enum or struct
#   typedef Vector4 Quaternion;  /  typedef T *Name;       the last name of a plain typedef
#   typedef void (*TraceLogCallback)(...);                 a function-pointer typedef
raylib_types() {
    sed -E 's,//.*$,,' "$raylib_header" | sed -nE \
        -e 's/^[[:space:]]*typedef[[:space:]]+(struct|enum)[[:space:]]+([A-Za-z_][A-Za-z0-9_]*).*/\2/p' \
        -e 's/^[[:space:]]*\}[[:space:]]*([A-Za-z_][A-Za-z0-9_]*)[[:space:]]*;.*/\1/p' \
        -e 's/^[[:space:]]*typedef[[:space:]][^;(]*[^A-Za-z0-9_]([A-Za-z_][A-Za-z0-9_]*)[[:space:]]*;.*/\1/p' \
        -e 's/^[[:space:]]*typedef[[:space:]][^;]*\([[:space:]]*\*[[:space:]]*([A-Za-z_][A-Za-z0-9_]*)[[:space:]]*\).*/\1/p' |
        sort -u
}
types=$(raylib_types) || die "could not read the type names from $raylib_header"

# If raylib.h ever changes its layout, an empty or partial list would let every
# name through. One canary per form turns that into a failure instead.
for canary in Mesh BoundingBox Transform Quaternion Texture2D ConfigFlags KeyboardKey TraceLogCallback; do
    [[ $'\n'"$types"$'\n' == *$'\n'"$canary"$'\n'* ]] ||
        die "$raylib_header no longer yields the type name $canary: the extraction in this script needs updating"
done
type_count=$(wc -l <<<"$types")

# scan RULE [ALLOWED [ONLY]]: prints "FILE:LINE: TEXT" for each line of src/ that matches
# the extended regular expression RULE (the text after // is not looked at), except in
# files whose path matches ALLOWED and, when ONLY is given, in files whose path does not
# match ONLY. The rule comes through the environment, because awk -v would process the
# backslashes in it.
scan() {
    RULE="$1" ALLOWED="${2:-}" ONLY="${3:-}" awk '
        BEGIN { rule = ENVIRON["RULE"]; allowed = ENVIRON["ALLOWED"]; only = ENVIRON["ONLY"] }
        FNR == 1 { skip = (allowed != "" && FILENAME ~ allowed) || (only != "" && FILENAME !~ only) }
        skip { next }
        {
            code = $0
            sub(/\/\/.*$/, "", code)
            if (code ~ rule) printf "%s:%d: %s\n", FILENAME, FNR, $0
        }
    ' "${files[@]}"
}

violations=0
# check_rule WHY RULE [ALLOWED]: reports the matches of scan, if any.
check_rule() {
    local why=$1 hits
    hits=$(scan "${@:2}")
    if [[ -n "$hits" ]]; then
        printf 'check-boundaries: FAIL: %s:\n' "$why" >&2
        sed 's/^/    /' <<<"$hits" >&2
        violations=$((violations + $(wc -l <<<"$hits")))
    fi
}

include='^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]'
# Public headers expose only our own types, so a header never includes Jolt or ENet,
# whatever directory it is in.
check_rule "Jolt headers may be included only from src/sim/*.cpp and src/sim/**/*.cpp" \
    "${include}Jolt/" '^src/sim/.+\.cpp$'
check_rule "ENet headers may be included only from src/net/*.cpp and src/net/**/*.cpp" \
    "${include}enet/" '^src/net/.+\.cpp$'
check_rule "Recast and Detour headers may be included only from src/bots/*.cpp" \
    "${include}"'([^>"]*/)?(Recast|Detour)[A-Za-z]*\.h[>"]' '^src/bots/[^/]+\.cpp$'
check_rule "raylib and GLFW headers may be included only from src/game/**/*.cpp (rule P6)" \
    "${include}"'([^>"]*/)?(raylib|rlgl|raymath|rcamera|rgestures|glfw3|glfw3native)\.h[>"]' '^src/game/.+\.cpp$'

# Presentation (src/game/) reads the simulation and never drives it or races it.
game='^src/game/'
check_rule "src/game/ may not const_cast: it reads the world through PredictedClient's const accessors (rule P1)" \
    '(^|[^[:alnum:]_])const_cast([^[:alnum:]_]|$)' '' "$game"
check_rule "src/game/ may not include the simulation's insides, so practice cannot bypass the netcode (rule P1)" \
    "${include}"'([^>"]*/)?sim/(Simulation|Step|Phases|world/PhysicsWorld|match/MatchPhases)\.hpp[>"]' '' "$game"
check_rule "src/game/ may not start a thread: the main thread owns every presentation object (rule P3)" \
    'std::(thread|jthread|async)([^[:alnum:]_]|$)' '' "$game"

# Rule P10 (M4): bots read the world and never step it, and the tools below them only receive bots, through
# sim/tools/BotHook.hpp.
check_rule "src/bots/ may not include the step, the physics world, the netcode or the game (rule P10)" \
    "${include}"'([^>"]*/)?(sim/(Simulation|Step|Phases|world/PhysicsWorld|match/MatchPhases)\.hpp[>"]|(net|game)/)' \
    '' '^src/bots/'
check_rule "src/sim/ and src/net/ may not include anything under bots/: tools receive bots via sim/tools/BotHook.hpp (rule P10)" \
    "${include}"'([^>"]*/)?bots/' '' '^src/(sim|net)/'

# Declarations of a banned name, in the forms C++ code uses (the brief's
# \b(struct|class|enum( class)?|using|typedef)\s+NAME\b, but with a typedef's name
# taken from where it really is, at the end):
#   struct NAME / class NAME / union NAME / enum NAME / enum class NAME, with anything
#     the language allows in between: alignas(N), [[attributes]], __attribute__((...)),
#     or an all-caps macro (struct alignas(16) NAME, struct [[nodiscard]] NAME,
#     class KR_API NAME)
#   using NAME = ...;
#   typedef ... NAME;  /  typedef ... (*NAME)(...);  /  } NAME;
# A macro must be set off from the name by a space: ABMesh is one name, not ABM and esh.
w='[^[:alnum:]_]' # a character that cannot be part of a name
names="($(paste -sd'|' <<<"$types"))"
between='(\[\[[^]]*\]\][[:space:]]*|alignas[[:space:]]*\(([^()]|\([^()]*\))*\)[[:space:]]*'
between+='|__attribute__[[:space:]]*\(\(([^()]|\([^()]*\))*\)\)[[:space:]]*|[A-Z][A-Z0-9_]*[[:space:]]+)*'
decl="(^|$w)(struct|class|union|enum)([[:space:]]+(class|struct))?[[:space:]]+$between$names($w|\$)"
decl+="|(^|$w)using[[:space:]]+$names[[:space:]]*="
decl+="|(^|$w)typedef[[:space:]][^;(]*$w$names[[:space:]]*;"
decl+="|(^|$w)typedef[[:space:]][^;]*\\([[:space:]]*\\*+[[:space:]]*$names[[:space:]]*\\)"
decl+="|^[[:space:]]*\\}[[:space:]]*$names[[:space:]]*;"
check_rule "these declare a type named like a global type of raylib.h, which would clash in src/game/ (ruling R7); rename it" \
    "$decl"

if ((violations > 0)); then
    echo "check-boundaries: FAIL ($violations violation(s))" >&2
    exit 1
fi
echo "check-boundaries: PASS (${#files[@]} files under src/, $type_count raylib type names derived from raylib.h)"
