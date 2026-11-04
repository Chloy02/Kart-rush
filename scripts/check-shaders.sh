#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Shader gate (ADR-005). Every GLSL shader under assets/shaders/ (any depth, named
# *.vert or *.frag) must be strict `#version 330 core`, the version raylib's
# OPENGL_VERSION=3.3 gives us. It fails if a shader
#   1. does not open with `#version 330 core` (the first line that is neither blank
#      nor a // comment, so that an SPDX header may come before it);
#   2. uses gl_FragColor, texture2D, attribute or varying: legacy GLSL that
#      glslangValidator lets through silently or only warns about;
#   3. makes glslangValidator print an error or a warning. Warnings count as
#      failures, though glslangValidator itself exits 0 on them.
# Each shader is validated on its own. glslangValidator runs in kartrush-win-build:1
# (packaging/windows/Dockerfile): Ubuntu is the only one of our images with the
# tool, because AlmaLinux 8 has no package for it. Without shaders the check
# passes at once, and Docker is not needed.
#
# Exit status: 0 clean, 1 violations, 2 the check could not run.
set -euo pipefail
export LC_ALL=C

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
shader_dir=assets/shaders
image=kartrush-win-build:1

die() {
    printf 'check-shaders: error: %s\n' "$*" >&2
    exit 2
}

cd "$root"
if [[ ! -d "$shader_dir" ]]; then
    echo "check-shaders: PASS (0 shaders: $shader_dir does not exist yet)"
    exit 0
fi

# Other names that shader files go by. The gate reads only .vert and .frag, so one of
# these would be a shader that is never checked.
mapfile -d '' -t strays < <(find "$shader_dir" -type f \( -name '*.vs' -o -name '*.fs' -o -name '*.gs' \
    -o -name '*.glsl' -o -name '*.geom' -o -name '*.comp' -o -name '*.tesc' -o -name '*.tese' \) -print0 | sort -z)
if ((${#strays[@]} > 0)); then
    printf 'check-shaders: FAIL: shaders must be named *.vert or *.frag; the gate would not check these:\n' >&2
    printf '    %s\n' "${strays[@]}" >&2
    exit 1
fi

mapfile -d '' -t shaders < <(find "$shader_dir" -type f \( -name '*.vert' -o -name '*.frag' \) -print0 | sort -z)
if ((${#shaders[@]} == 0)); then
    echo "check-shaders: PASS (0 shaders)"
    exit 0
fi

failures=0
fail() {
    printf 'check-shaders: FAIL: %s\n' "$*" >&2
    failures=$((failures + 1))
}

legacy='gl_FragColor|texture2D|(^|[^[:alnum:]_])(attribute|varying)([^[:alnum:]_]|$)'
for shader in "${shaders[@]}"; do
    first=$(awk '
        { sub(/\r$/, "") }
        /^[[:space:]]*(\/\/.*)?$/ { next }
        { print; exit }
    ' "$shader")
    [[ "$first" == '#version 330 core' ]] ||
        fail "$shader: the first line that is not blank or a // comment must be exactly '#version 330 core', not '${first}'"

    # Text after // is not looked at, so that a comment may say why a name is avoided.
    hits=$(LEGACY="$legacy" awk '
        BEGIN { legacy = ENVIRON["LEGACY"] }
        { code = $0; sub(/\/\/.*$/, "", code); if (code ~ legacy) printf "%d: %s\n", FNR, $0 }
    ' "$shader")
    if [[ -n "$hits" ]]; then
        fail "$shader uses legacy GLSL (gl_FragColor, texture2D, attribute, varying), which is not allowed in 330 core:"
        sed 's/^/    /' <<<"$hits" >&2
    fi
done

command -v docker >/dev/null || die "docker is needed to run glslangValidator in $image, and was not found"
# Cached when nothing changed, as in scripts/build-windows.sh.
docker build -q -t "$image" "$root/packaging/windows" >/dev/null || die "cannot build the image $image"

# The shaders go in read-only, by paths relative to their directory, and are checked
# one by one: a vertex shader alone has no fragment shader to link with.
relative=()
for shader in "${shaders[@]}"; do relative+=("${shader#"$shader_dir"/}"); done
status=0
# No network, and the invoking user's id, as in the build scripts.
output=$(docker run --rm --network none -u "$(id -u):$(id -g)" \
    -v "$root/$shader_dir":/shaders:ro -w /shaders "$image" \
    sh -c 'status=0; for file in "$@"; do glslangValidator "$file" || status=1; done; exit $status' sh \
    "${relative[@]}" 2>&1) || status=$?
if ((status != 0)); then
    fail "glslangValidator rejected a shader:"
    sed 's/^/    /' <<<"$output" >&2
elif grep -q '^WARNING:' <<<"$output"; then
    fail "glslangValidator warns about a shader (warnings count as failures):"
    sed 's/^/    /' <<<"$output" >&2
fi

if ((failures > 0)); then
    echo "check-shaders: FAIL ($failures problem(s) in ${#shaders[@]} shaders)" >&2
    exit 1
fi
echo "check-shaders: PASS (${#shaders[@]} shaders)"
