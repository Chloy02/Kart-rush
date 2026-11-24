<!--
SPDX-FileCopyrightText: 2026 Kart Rush contributors
SPDX-License-Identifier: CC-BY-SA-4.0
-->
# Changelog

All notable changes to Kart Rush are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.2.0] - 2026-11-24

Milestone M1, the headless simulation and the netcode skeleton.

### Added

- **The headless deterministic simulation (`kr_sim`):**
  - the arena collision world on Jolt Physics, used as a collision library only;
  - our own kart integrator, with a swept chassis, scripted bumps and Jacobi kart-vs-kart resolution;
  - fixed-width plain state and the entity store, with its per-owner caps and eviction;
  - quantisation, with bit-exact rollback;
  - the proving-grounds scenarios (S1's) and the determinism gates, including the Linux-versus-Wine comparison.
- **The loopback netcode skeleton (`kr_net`, protocol 1):**
  - tick-tagged inputs, delta snapshots and event delivery, in a bit-level wire format with every packet at most 1,360 B;
  - the transport interface, with a loopback transport that injects latency, jitter and loss;
  - `MatchServer` on its own fixed-step thread, with a bot hook;
  - the predicted client: rollback, replay and error smoothing.
- **The M1 gates:**
  - eight scripted karts play a match through `MatchServer` and predicted clients at 150 ms with loss, within the bandwidth and correction budgets;
  - the simulation cost gate, `scripts/bench-sim.sh`;
  - the real-time server and client tests, which run only under `check-all.sh` (not `--quick`).
- **Command-line tools in `kartrush`:**
  - `--handling-test`: the handling numbers as JSON, pinned by `tests/fixtures/handling-test.json`;
  - `--sim-match`: a headless match soak with JSON statistics, run by `check-all.sh`;
  - `--bench-sim`: the simulation's step and replay timings.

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
