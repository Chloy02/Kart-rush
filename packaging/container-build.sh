#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs inside kartrush-build:1 (packaging/linux/Dockerfile) as the invoking
# user; scripts/build-linux.sh starts it. Builds the release preset, runs the
# tests, checks that every binary runs on glibc 2.28 without the system
# libstdc++ (ADR-005), and only then copies the binaries out.
#   /src  the project, read-only, so nothing can write into the source tree
#   /out  build/linux-release/bin on the host
set -euo pipefail

# Container-local: the host's build/<preset>/CMakeCache.txt files hold host paths.
build=/tmp/build
bins=(kartrush kartrush-server kr_tests)
glibc_limit=GLIBC_2.28

echo "== tools"
cmake --version | head -1
echo "ninja $(ninja --version)"
g++ --version | head -1

echo "== configure (release preset)"
cd /src
# -B replaces the preset's binaryDir (under the read-only /src). Ninja is named
# explicitly: the presets append the host's .tools/venv to PATH, and its
# wrappers cannot run in here.
cmake --preset release -B "$build" \
    -DCMAKE_MAKE_PROGRAM="$(command -v ninja)" \
    -DOpenGL_GL_PREFERENCE=LEGACY \
    -DCMAKE_EXE_LINKER_FLAGS=-Wl,--as-needed

echo "== build"
cmake --build "$build" -j"$(nproc)"

echo "== unit tests"
"$build/bin/kr_tests"

echo "== version"
"$build/bin/kartrush" --version
"$build/bin/kartrush-server" --version

echo "== runtime dependencies"
failed=0
highest=""
for bin in "${bins[@]}"; do
    file="$build/bin/$bin"
    # Captured before grepping: with pipefail, `objdump | grep -q` can see
    # objdump die of SIGPIPE when grep exits early, and read that as no match.
    headers=$(objdump -p "$file")
    symbols=$(objdump -T "$file")
    echo "$bin NEEDED: $(awk '/NEEDED/ {print $2}' <<<"$headers" | tr '\n' ' ')"
    glibc=$(grep -o 'GLIBC_2\.[0-9]*' <<<"$symbols" | sort -uV | tail -1 || true)
    if [[ -z "$glibc" ]]; then
        echo "error: $bin: no GLIBC_ symbol versions found" >&2
        failed=1
        continue
    fi
    echo "$bin: highest glibc symbol: $glibc"
    if [[ "$(printf '%s\n' "$glibc" "$glibc_limit" | sort -V | tail -1)" != "$glibc_limit" ]]; then
        echo "error: $bin needs a glibc newer than ${glibc_limit#GLIBC_}" >&2
        failed=1
    fi
    if grep -qE 'GLIBCXX|CXXABI' <<<"$symbols"; then
        echo "error: $bin depends on the system libstdc++ (GLIBCXX/CXXABI symbols)" >&2
        failed=1
    fi
    highest=$(printf '%s\n' "${highest:-$glibc}" "$glibc" | sort -V | tail -1)
done
if ((failed)); then
    exit 1
fi
echo "highest glibc symbol: $highest"
echo "no GLIBCXX or CXXABI dependency"

for bin in "${bins[@]}"; do
    cp "$build/bin/$bin" /out/
done
echo "== copied to build/linux-release/bin: ${bins[*]}"
