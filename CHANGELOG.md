<!--
SPDX-FileCopyrightText: 2026 Kart Rush contributors
SPDX-License-Identifier: CC-BY-SA-4.0
-->
# Changelog

All notable changes to Kart Rush are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.1.0] - 2026-11-04

Milestone M0, foundations.

### Added

- **The project skeleton:**
  - the CMake presets `dev`, `asan`, `ci`, `release` and `mingw-release`;
  - the vendored dependencies, each pinned by SHA-256 in `third_party/README.md`: raylib 6.2, Jolt Physics 5.6.0, ENet, Recast/Detour and doctest 2.5.3;
  - the stub `kartrush` and `kartrush-server` programs, which answer `--version` and `--help`;
  - the doctest suite.
- **The core library (`kr_core`):**
  - `Vec3`, `Quat` and `Pose` maths;
  - deterministic `det::` sin, cos, atan2, acos and exp: bit-identical on Linux and Windows, and pinned by a golden-hash test;
  - the simulation's floating-point mode (`FpEnv`: flush-to-zero and denormals-are-zero);
  - a PCG32 random number generator, and FNV-1a hashing over bytes;
  - logging (`KR_LOG_*`);
  - user paths (XDG on Linux, wide-character on Windows) and atomic file writes.
- **A start-up CPU check:** a CPU without SSE4.2 or POPCNT gets a readable message instead of a crash.
- **Build pipelines:**
  - a portable Linux release build in an AlmaLinux 8 container, which needs only glibc 2.28;
  - a statically linked MinGW-w64 cross-build for Windows;
  - the test suite under Wine.
- **The quality gate `scripts/check-all.sh`:** formatting, REUSE licence compliance, sanitizer and warnings-as-errors builds, module boundaries, a libm-free and fast-math-free simulation, start-up order, shaders, and both pipelines. `scripts/test-gates.sh` is a self-test of the gates.
- **Free-software hygiene:** GPL-3.0-or-later, REUSE 3.3 compliance, the Developer Certificate of Origin, a code of conduct and a security policy.
