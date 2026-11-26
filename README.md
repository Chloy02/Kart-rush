<!--
SPDX-FileCopyrightText: 2026 Kart Rush contributors
SPDX-License-Identifier: CC-BY-SA-4.0
-->
# Kart Rush

Kart Rush (a working title) is an original 3D kart-battle arena game for native Linux, with Windows as a second target.

- Up to 8 karts fight in 3-minute free-for-all matches, with weapons from loot boxes.
- Bots fill the empty seats.
- Online play works on a LAN, friend-hosted, or on a self-hosted server. The server is authoritative, so every hit agrees for everyone.

It is written in C++20 on [raylib](https://www.raylib.com), [Jolt Physics](https://github.com/jrouwe/JoltPhysics), [ENet](https://github.com/lsalzman/enet) and [Recast/Detour](https://github.com/recastnavigation/recastnavigation). Every dependency is vendored in `third_party/` and builds offline.

**Status: milestones M0 (foundations) and M1 (the headless simulation and netcode skeleton, version 0.2.0) are complete. M2 (the first playable build, version 0.3.0) is built, and is complete when the owner's exit check passes: the frame budget on the dev laptop's real GPU, ⟨M2 exit⟩.** The game (`kartrush`) opens a window and plays a practice match in Proving Grounds, with you and 7 scripted karts. It has no weapons, menus or sound yet; M3 adds combat. It also runs four headless tools (`--handling-test`, `--sim-match`, `--bench-sim` and `--compare-images`). The dedicated server (`kartrush-server`) is still a stub that answers `--version` and `--help`.

## Build, test and run

**You need:**
- a C++20 compiler (GCC 13 or newer);
- Python 3 with `venv`;
- the X11 and OpenGL development headers, and, to play, a desktop with OpenGL 3.3 (X11, or XWayland on Wayland);
- for the container pipelines, Docker;
- for `check-all.sh`, also bash 4.4+, GNU coreutils/awk/sed/find, binutils (`nm`, `readelf`, `objdump`), rsync, and Xvfb (`xvfb-run`) with Mesa's software renderer for the off-screen gate.

The pinned CMake, Ninja, REUSE, clang-format and clang-tidy are installed into `.tools/venv`, so nothing else goes on your system:

```sh
./scripts/bootstrap-tools.sh               # one time; safe to re-run
export PATH="$PWD/.tools/venv/bin:$PATH"   # use the pinned tools in this shell
```

**Works today:**

```sh
./run.sh                                   # build (RelWithDebInfo) and start kartrush; its arguments go to kartrush
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
cmake --preset asan && cmake --build --preset asan && ctest --preset asan   # ASan + UBSan
./scripts/check-all.sh                     # the quality gate: format, REUSE, dev/asan/ci builds and tests,
                                           # layering, determinism, init order, shaders, and both pipelines below
./scripts/check-all.sh --quick             # the same without the two container pipelines and the real-time tests
./scripts/test-offscreen.sh                # the game under a private Xvfb: boot, drive smoke, goldens, fullscreen, window guard
./scripts/test-gates.sh                    # self-test of the gates; run it after editing any check script
./scripts/build-linux.sh                   # AlmaLinux 8 container: portable release build (glibc ≤ 2.28) + tests
./scripts/build-windows.sh && ./scripts/test-windows.sh   # MinGW cross-build, then the tests under Wine
./build/dev/bin/kartrush --handling-test   # the handling numbers as JSON (pinned by tests/fixtures/handling-test.json)
./build/dev/bin/kartrush --sim-match --seconds 180   # headless match over the loopback transport: JSON stats
./build/dev/bin/kartrush --script FILE --telemetry FILE   # an automated play-test (run it through scripts/offscreen.sh)
./build/dev/bin/kartrush --compare-images A.png B.png [--region x,y,w,h] [--exact]   # compare two screenshots: JSON
./scripts/bench-sim.sh                     # the step-cost gate: release build, pinned to a core; needs a quiet machine
```

**Planned (see the milestone table in the spec):**

```sh
./build/dev/bin/kartrush-server --port 47831 --arenas lava-isle,sky-docks --bots fill   # later: the server
./scripts/build-all.sh                     # release packaging: AppImage, .deb, tarball, Windows zip, SHA256SUMS
```

Each preset builds into `build/<preset>/`, with the programs in `build/<preset>/bin/`:

| Preset | Build type | Purpose |
|---|---|---|
| `dev` | RelWithDebInfo | everyday development |
| `ci` | RelWithDebInfo | the same, with warnings as errors |
| `asan` | Debug | AddressSanitizer and UndefinedBehaviorSanitizer |
| `release` | Release | portable Linux binaries: static libstdc++ and libgcc, warnings as errors |
| `mingw-release` | Release | the Windows cross-build, run inside the build containers |

## How to play

```sh
./run.sh                    # build if needed, then play: you and 7 scripted karts in Proving Grounds
./run.sh --fullscreen       # the same, fullscreen
./run.sh --help             # every option
```

**Controls:**

| Action | Keyboard | Gamepad |
|---|---|---|
| Accelerate | W or Up | right trigger |
| Brake, then reverse | S or Down | left trigger |
| Steer | A and D, or Left and Right | left stick |
| Pause or resume | Esc or P | Start |
| Quit | Q, from the pause overlay | none |
| Fullscreen on or off | F11, or Alt + Enter | none |
| Screenshot | F12 | none |

- The pause overlay stops your input, not the match: the other karts keep driving, as they would online.
- The camera follows the way the kart faces. It does not swing round when you reverse.
- The HUD shows the FPS and the ping at the top right. "-- ms" means the ping has no sample yet.
- The camera does not collide with the arena (that is M6 work), so it can sit inside the bridge deck when you drive under the bridge.
- Fire is not mapped: weapons arrive in M3.

**Game options** (the text is `--help`'s):

| Option | What it does |
|---|---|
| `--size WxH` | play in a window of W x H pixels (default: 80% of the monitor at 16:9) |
| `--fullscreen` | play fullscreen; F11 or Alt + Enter switch at any time |
| `--render-scale S` | draw the 3D scene at S times the window's resolution, 0.25 to 1.0 (default 1.0) |
| `--karts N` | you and N - 1 scripted karts, 1 to 8 (default 8) |
| `--no-vsync` | do not wait for the display's refresh, and set no frame-rate target |
| `--gl-debug` | log the OpenGL driver's debug messages |

**Testing options:**

| Option | What it does |
|---|---|
| `--fixed-step` | virtual time: one tick per frame, the server inline |
| `--frames N` | quit after N frames |
| `--seconds N` | quit after N seconds (N x 60 frames with `--fixed-step`); N may be a decimal |
| `--autodrive` | a scripted driver steers your kart |
| `--script FILE` | run an automation script, one command to a line: `wait N`, `wait-synced N`, `press KEY`, `release KEY`, `tap KEY [N]`, `screenshot NAME`, `log TEXT`, `quit` |
| `--telemetry FILE` | write one JSON line per frame, then a summary line |
| `--screenshot-dir DIR` | where screenshots go (default: `screenshots/` in the data directory) |
| `--frame-report FILE` | write the frame times, the GPU times and the settings as JSON when the run ends |

The game opens a window, so agents and scripts run it only through `scripts/offscreen.sh`. A run started by an agent on a display that is not private exits with status 5.

**Measuring the frame budget** (the M2 exit check: fullscreen, vsync off, AC power; the budget is p95 frame time and p95 GPU time of at most 13 ms at 1080p, ADR-001):

```sh
./build/dev/bin/kartrush --fullscreen --no-vsync --autodrive --seconds 25 --frame-report frames.json
```

The report's `criterion` block says whether both p95 values pass. The first 3 s of a run are warm-up and are not counted. On a panel with more than 1080 rows, add `--render-scale S` with S = 1080 divided by the rows, so that the scene is 1080 rows high.

## Licence

Kart Rush is free software, released under the GNU General Public License, version 3 or (at your option) any later version. The full text is in [COPYING](COPYING).

- Documentation is licensed CC-BY-SA-4.0, and small configuration files CC0-1.0.
- The third-party code in `third_party/` keeps its own licence. [third_party/README.md](third_party/README.md) lists each library with its source, checksum and licence.
- Every file carries SPDX tags or is covered by [REUSE.toml](REUSE.toml). The licence texts are in [LICENSES/](LICENSES/), and `reuse lint` checks the whole tree.

## More

- [docs/README.md](docs/README.md): the design documents (research, architecture decisions, the v1 spec and the milestone plans).
- [CONTRIBUTING.md](CONTRIBUTING.md): how to propose a change.
- [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md), [SECURITY.md](SECURITY.md) and [CHANGELOG.md](CHANGELOG.md).
