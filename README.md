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

**Status: milestone M0 (foundations).** The game (`kartrush`) and the dedicated server (`kartrush-server`) are stubs that answer `--version` and `--help`. The game modes and the other commands below arrive during M0 and in later milestones.

## Build, test and run

You need a C++20 compiler (GCC 13 or newer), Python 3 with `venv`, and the X11 and OpenGL development headers. The pinned CMake, Ninja, REUSE, clang-format and clang-tidy are installed into `.tools/venv`, so nothing else goes on your system:

```sh
./scripts/bootstrap-tools.sh               # one time; safe to re-run
export PATH="$PWD/.tools/venv/bin:$PATH"   # use the pinned tools in this shell
```

The project's commands:

```sh
./run.sh                                   # build (RelWithDebInfo) and play; bootstraps pinned cmake/ninja
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
cmake --preset asan && cmake --build --preset asan && ctest --preset asan   # ASan + UBSan
./scripts/check-all.sh                     # pre-merge gate: tests, maths/include checks, shaders,
                                           # Linux + MinGW container builds, Wine tests, server and netem tests
./scripts/build-all.sh                     # AppImage, .deb, tarball, Windows zip, SHA256SUMS
./build/dev/bin/kartrush --handling-test   # handling numbers as JSON
./build/dev/bin/kartrush --sim-match --bots 8 --seconds 180   # headless soak, JSON stats
./build/dev/bin/kartrush --script FILE --telemetry FILE       # automated play-tests (HillRush style)
./build/dev/bin/kartrush-server --port 47831 --arenas lava-isle,sky-docks --bots fill
```

Each preset builds into `build/<preset>/`, with the programs in `build/<preset>/bin/`:

| Preset | Build type | Purpose |
|---|---|---|
| `dev` | RelWithDebInfo | everyday development |
| `ci` | RelWithDebInfo | the same, with warnings as errors |
| `asan` | Debug | AddressSanitizer and UndefinedBehaviorSanitizer |
| `release` | Release | portable Linux binaries: static libstdc++ and libgcc, warnings as errors |
| `mingw-release` | Release | the Windows cross-build, run inside the build containers |

## Licence

Kart Rush is free software, released under the GNU General Public License, version 3 or (at your option) any later version. The full text is in [COPYING](COPYING).

- Documentation is licensed CC-BY-SA-4.0, and small configuration files CC0-1.0.
- The third-party code in `third_party/` keeps its own licence. [third_party/README.md](third_party/README.md) lists each library with its source, checksum and licence.
- Every file carries SPDX tags or is covered by [REUSE.toml](REUSE.toml). The licence texts are in [LICENSES/](LICENSES/), and `reuse lint` checks the whole tree.

## More

- [docs/README.md](docs/README.md): the design documents (research, architecture decisions, the v1 spec and the milestone plans).
- [CONTRIBUTING.md](CONTRIBUTING.md): how to propose a change.
- [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md), [SECURITY.md](SECURITY.md) and [CHANGELOG.md](CHANGELOG.md).
