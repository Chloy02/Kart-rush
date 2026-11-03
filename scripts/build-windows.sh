#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Cross-compiles the Windows build (the mingw-release preset) in the MinGW-w64
# container (packaging/windows/Dockerfile). Writes stripped kartrush.exe,
# kartrush-server.exe and kr_tests.exe to build/mingw-release/bin and lists
# the DLLs each one imports; scripts/test-windows.sh then runs them under Wine.
# Needs only Docker. Exits non-zero if any step fails.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
image=kartrush-win-build:1
out="$root/build/mingw-release/bin"

echo "== image $image"
docker build -q -t "$image" "$root/packaging/windows" >/dev/null

# Wine results from an earlier run describe the exes about to be replaced.
rm -rf "$out" "$root/build/mingw-release/wine-results.txt"
# Created here: docker would create a missing mount source as root.
mkdir -p "$out"

# Runs in the container, with the project read-only at /src and a
# container-local build directory, as packaging/container-build.sh does.
# test-windows.sh mounts the project at /src too, because kr_tests.exe has its
# KR_FIXTURE_DIR (/src/tests/fixtures) built in.
build_script=$(cat <<'EOF'
set -euo pipefail
cmake --version | head -1
echo "ninja $(ninja --version)"
x86_64-w64-mingw32-g++-posix --version | head -1
cd /src
# -B replaces the preset's binaryDir (under the read-only /src). Ninja is named
# explicitly: the presets append the host's .tools/venv to PATH, and its
# wrappers cannot run in here.
cmake --preset mingw-release -B /tmp/build -DCMAKE_MAKE_PROGRAM="$(command -v ninja)"
cmake --build /tmp/build -j"$(nproc)"

echo "== DLLs the exes need"
failed=0
for exe in kartrush kartrush-server kr_tests; do
    x86_64-w64-mingw32-strip -o "/out/$exe.exe" "/tmp/build/bin/$exe.exe"
    dlls=$(x86_64-w64-mingw32-objdump -p "/out/$exe.exe" | awk '/DLL Name:/ {print $3}' | sort -f)
    echo "$exe.exe: $(tr '\n' ' ' <<<"$dlls")"
    # -static links libstdc++, libgcc and winpthread in, so the only imports
    # are Windows' own DLLs, never a MinGW runtime lib*.dll to ship alongside.
    if grep -qi '^lib' <<<"$dlls"; then
        echo "error: $exe.exe needs a MinGW runtime DLL" >&2
        failed=1
    fi
done
exit "$failed"
EOF
)

echo "== cross-build in $image"
# No network: every dependency is vendored, so the build must not fetch anything.
docker run --rm --network none -u "$(id -u):$(id -g)" -e HOME=/tmp \
    -v "$root":/src:ro -v "$out":/out \
    "$image" bash -c "$build_script"

echo "== done in ${SECONDS}s: the exes are in build/mingw-release/bin"
