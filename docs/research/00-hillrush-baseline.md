# HillRush baseline: how it is built, and what carries over

Source: a read of `~/Documents/Hill_clim_racing` (Hill Rush 1.1.0) on 2026-10-23.
The kart game is to be built "the same way", so this is the reference.

## What HillRush is

| Area | What it does |
|---|---|
| Language / build | C++20, CMake 3.22+. Ninja for dev builds; the Linux release container builds with make. `run.sh` rebuilds and runs, and sets up CMake + Ninja in a Python venv if the system has none (this machine has none). |
| Dependencies | Vendored and pinned in `third_party/`: raylib 6.2 (zlib), Box2D 3.1.1 (MIT), ENet 1.3.18 (MIT). Built from source, offline. Third-party headers are marked SYSTEM so the game's warning flags (`-Wall -Wextra -Wshadow -Wno-missing-field-initializers`) skip them. `-Werror` is on only in the **Linux** release build, not the Windows one. `CMakeLists.txt` refers to a `third_party/README.md` that doesn't exist. |
| Size | About 14.5k lines in about 80 files; the largest is about 700 lines. Small files with one job each. |
| Layers | `core` (math, noise, RNG, log, XDG paths; no dependencies) → `sim` (rules + Box2D; no graphics) → `net` (ENet, kept private) → `game` (raylib). `sim` and `net` are static libraries, so tests link them without raylib. |
| Simulation | `Session::step(InputState)` at a fixed 60 Hz with 8 Box2D sub-steps. The sim pushes `GameEvent`s (coin, flip, crash...) into a vector, and the play screen empties it each frame to trigger sound, particles and banners. Rendering interpolates between the last two physics states. |
| Content | All defined in code (`Defs.cpp`): stages, vehicles, upgrades, prices. Art is drawn procedurally; all audio (engine, effects, music) is synthesised at start-up. Only one font is embedded (`cmake/EmbedFiles.cmake`). The binary is about 3 MB. |
| Bots and tools | `Bot::think(const Session&) -> InputState` drives through the same input path as a player. Headless tools: `--sim` (bot run, JSON stats, about 2000x real time), `--climb-test`, `--terrain-stats`. Tuning was measured with these tools, not guessed. |
| Automation | `--script FILE` feeds key presses and clicks through the real `Input` object, takes screenshots and asserts which screen is showing. `--telemetry FILE` logs JSON lines. |
| Tests | A tiny `TEST`/`CHECK` framework with 47 tests: noise, terrain, rules, saves, vehicle physics, and real host/guest sessions over loopback (lobby, race, timeouts, version mismatch, malformed packets). |
| Online | ENet. A host-authoritative room in a star topology. LAN discovery by UDP broadcast on port 47820; race traffic on port 47821. Channel 0 is reliable (room state); channel 1 is unreliable and sequenced (car snapshots at 20 Hz). Remote cars are drawn 0.1 s in the past, interpolated. **Cars never collide**, so there is no shared physics. |
| Linux release | Compiled in an **AlmaLinux 8 container** (glibc 2.28, gcc-toolset-13) with static libstdc++/libgcc. The build *fails* if any symbol needs glibc above 2.28 or links the system libstdc++. Ships an AppImage (appimagetool and runtime pinned by SHA-256), a `.deb` and a tarball with `install.sh`. Smoke-tested in 7 distro containers. |
| Windows release | Cross-compiled with **MinGW-w64 (posix threads)** in an Ubuntu 24.04 container into one static `HillRush.exe` that needs only system DLLs. An `.rc` file adds the icon and version info. Unit tests and a scripted game session run under **Wine**. `build-all.sh` writes one `SHA256SUMS` for every package. |
| Windowing | GLFW **X11 only**, so it runs through XWayland on Wayland desktops. OpenGL 3.3. Fullscreen is driven through GLFW directly, because raylib's toggle misbehaved on GNOME. |

## What carries over

| Piece | Why it carries over |
|---|---|
| CMake layout, `run.sh`, `scripts/`, both Dockerfiles, the MinGW toolchain file, packaging, smoke tests | Platform plumbing that doesn't depend on the game. Only names change. |
| `tests/TestFramework.hpp` | Small, no dependencies, already used for physics and network tests. |
| `core/Log`, `Rng`, `Paths`, `Embedded` | Not specific to the game. |
| `net/Wire` (binary Reader/Writer that rejects NaN), `EnetSupport`, `Discovery` (LAN rooms) | Transport-level code. The kart game still needs rooms, LAN discovery and join-by-address. |
| The lobby half of `net/Online`: rooms, ready flags, version handshake, rejection messages, packet validation | Same lobby flow; only the race half changes. |
| `game/Input` + `Automation`, `Platform` (fullscreen fix), `Ui`, the `Audio` synth framework | Engine-level game code. `Input` gains a steering axis and fire/use-item actions. |
| The "content in code" approach (`Defs`) | Karts, weapons and arenas become data tables in the same style. |

## What must change

| HillRush has | Why it can't stay | Direction (see ADRs) |
|---|---|---|
| Box2D (2D only) | The kart game is 3D | A 3D physics engine (ADR-002) |
| `b2Vec2` / `b2Transform` in public sim and net headers | Swapping the physics engine would then ripple through every layer | Own `Vec3`/`Quat`/`Pose` in `core` (not "Transform": raylib.h declares a global `Transform`); the physics engine stays private to `sim/*.cpp`, as ENet already does in `net` |
| "Each client simulates only its own car; cars pass through each other" | Karts collide, and weapon hits must agree for everyone | Server-authoritative simulation (ADR-004) |
| 2D `WorldView`, `VehicleArt`, `Draw`, `Particles` | 2D | A small 3D render layer over raylib (ADR-001) |
| `Terrain` (an endless procedural height profile) | Kart battles happen in closed arenas | Arenas defined as data, from which both collision shapes and render meshes are built |
| `Bot` (drive right, keep wheels down) | Different task | Arena bots: navigation, target choice, item use |
| `kMaxPlayers = 4` | Kart battles need more players | 8 per match (bots fill empty seats) |

## Lessons from HillRush's DESIGN.md to keep

1. **Pin versions, and don't adopt a `.0` release days old.** HillRush stayed on Box2D 3.1.1 because 3.2.0 shipped with breaking changes days before the project started.
2. **Build on the oldest glibc you support and check it in the build**, not by hand.
3. **Keep platform-heavy headers private.** On Windows, ENet's headers pull in `windows.h`, whose `CloseWindow`, `Rectangle` and `DrawText` clash with raylib's names; HillRush builds only because ENet is confined to `src/net/*.cpp`. The same applies to the physics engine's headers.
4. **Measure handling with headless tools** (`--climb-test`, `--sim`) instead of tuning by feel alone.
5. **Automation goes through the real input path**, so automated play-tests exercise what players do.

## Issues in HillRush itself (worth fixing there too)

The adversarial review of the kart game's ADRs (2026-10-26) found these in the shipped HillRush 1.1.0. They are not verified on real hardware.

1. **A missing LGPL notice in the AppImage.** The AppImage type2 runtime links libfuse statically, and libfuse's library is LGPL-2.1. None of HillRush's packages carry that notice, or the runtime's version and source link.
2. **Saving on Windows with non-ASCII profile names.**
   - The save folder comes from the narrow `std::getenv("APPDATA")` (`src/core/Paths.cpp:38`), and the exe links the legacy msvcrt.
   - Profile paths with characters outside the ANSI code page probably fail to save. Use `SHGetKnownFolderPath` and wide paths.
3. **No version control or CI.** The "gates" (`test-packages.sh`, `test-windows.sh`) run only when someone remembers to run them.
4. **`-Werror` only on Linux.** The Windows build can quietly gain warnings.
5. **Toolchain not pinned.**
   - Base images (`almalinux:8`, `ubuntu:24.04`) aren't pinned by digest.
   - `run.sh` installs whatever CMake pip offers (4.4.4 today).
