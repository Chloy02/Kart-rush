# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Cross-compiler for the 64-bit Windows build (MinGW-w64 with posix threads,
# so std::thread and std::mutex work), as in HillRush. Used by
# scripts/build-windows.sh with the mingw-release preset.
#
# glslang-tools is here too: Ubuntu is the only one of our containers with
# glslangValidator (AlmaLinux 8 has no package for it), and the shader check
# runs in this image (ADR-005).
FROM ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac

RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        gcc-mingw-w64-x86-64-posix g++-mingw-w64-x86-64-posix binutils-mingw-w64-x86-64 \
        mingw-w64-x86-64-dev cmake ninja-build glslang-tools \
    && rm -rf /var/lib/apt/lists/*
