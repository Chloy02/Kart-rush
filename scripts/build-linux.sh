#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Builds the portable Linux binaries in the AlmaLinux 8 container
# (packaging/linux/Dockerfile, glibc 2.28) and runs the tests there; see
# packaging/container-build.sh for the checks. The checked kartrush,
# kartrush-server and kr_tests land in build/linux-release/bin.
# Needs only Docker. Exits non-zero if any step fails.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
image=kartrush-build:1
out="$root/build/linux-release/bin"

echo "== image $image"
docker build -q -t "$image" "$root/packaging/linux" >/dev/null

rm -rf "$out"
# Created here: docker would create a missing mount source as root.
mkdir -p "$out"

echo "== build and test in $image"
# No network: every dependency is vendored, so the build must not fetch anything.
docker run --rm --network none -u "$(id -u):$(id -g)" -e HOME=/tmp \
    -v "$root":/src:ro -v "$out":/out \
    "$image" bash /src/packaging/container-build.sh

echo "== done in ${SECONDS}s: the binaries are in build/linux-release/bin"
