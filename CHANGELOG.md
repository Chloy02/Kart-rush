<!--
SPDX-FileCopyrightText: 2026 Kart Rush contributors
SPDX-License-Identifier: CC-BY-SA-4.0
-->
# Changelog

All notable changes to Kart Rush are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.3.0] - 2026-11-26

Milestone M2, the first playable build.

### Added

- **Practice mode, playable in a window** (`./run.sh`, or `kartrush` with no mode flag):
  - you and 7 scripted karts drive around Proving Grounds, through the local server thread and a loopback link, so practice runs the same prediction and rollback code as online play;
  - the keyboard and a gamepad (W/S, A/D or the arrows; the left stick and the triggers);
  - a low chase camera that follows the kart's facing and does not swing round when you reverse;
  - a HUD with the FPS and the ping, and a pause overlay (Esc, with Q to quit from it);
  - F11 or Alt + Enter switch fullscreen at any time.
- **The render layer** (`src/game/render`):
  - a directional shadow map with percentage-closer filtering, vertex-coloured Lambert lighting with a hemisphere term, fog and a sky, FXAA, and a render-scale setting;
  - meshes for the arena and the karts, built from the same definitions as the collision shapes, and checked against them;
  - `Gl.cpp`, the only file that calls OpenGL, with GPU timer queries and opt-in debug output.
- **Interpolated drawing:** the client draws one tick behind its newest prediction and blends corrections away, so karts and the camera move smoothly between ticks.
- **Display and test options:**
  - `--fullscreen`, `--no-vsync`, `--render-scale S` and `--karts N`;
  - `--gl-debug`, which logs the driver's debug messages;
  - `--autodrive`, which lets a scripted driver steer your kart;
  - `--seconds N`, which quits after N seconds;
  - `--frame-report FILE`.
- **The frame report:** a JSON file with the frame and GPU times (p50, p95, p99), the display and render settings, the power state and the pass rule (p95 frame time and p95 GPU time at most 13 ms). It is how the real-GPU benchmark and the M2 exit check are judged.
- **The off-screen gate:**
  - `scripts/offscreen.sh` runs the game under a private Xvfb with a scrubbed environment, so a test can never reach your display;
  - `scripts/test-offscreen.sh` is a new `check-all.sh` step: a boot run, an 8-kart drive smoke, the fullscreen and frame-report path, the window guard, and, outside `--quick`, a real-time smoke;
  - the goldens in `tests/fixtures/render/`, recorded at 640 x 360, are compared exactly on the recording renderer and within a tolerance on another;
  - `kartrush --compare-images A.png B.png` compares two screenshots and prints the difference as JSON.
- **Play-test automation** in the game: `--script FILE` (`wait`, `wait-synced`, `press`, `release`, `tap`, `screenshot`, `log`, `quit`), `--telemetry FILE`, `--screenshot-dir DIR`, `--fixed-step` (virtual time) and `--frames N`. F12 takes a screenshot.
- **Presentation rules, enforced by `scripts/check-boundaries.sh`:** the game reads the world only through the client's `const` accessors, creates no threads, and includes raylib only from `.cpp` files.
- **A window guard:** a run started by an agent on a display that is not private exits with status 5, before any window opens.

### Changed

- **`kartrush.exe` is a GUI-subsystem program.** It borrows its parent's console for a standard stream that is not redirected, so `--version` and `--help` still print.
- **`check-all.sh` has 14 steps:** the new `offscreen` step runs after `soak`.
- **Every ctest test has a 1200 s timeout,** so a hung server thread fails the gate instead of blocking it.

### Fixed

- **The client's event ledger and backward resyncs:** after the client's clock jumped back, the ledger could cancel an event and then play it again (M1's known issue N2). It no longer does.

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
