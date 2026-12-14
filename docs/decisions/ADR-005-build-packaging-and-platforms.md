# ADR-005: HillRush's build and packaging pipeline, plus a dedicated server and real gates

## Status
**Accepted** on 2026-10-26. Spike S0 passed (results below) and the owner approved the direction.
- **Amended on 2026-11-26** (M2 close). D2 and D22 are decisions of the [M2 plan](../superpowers/plans/2026-11-24-m2-first-playable.md):
  - the game is a **GUI-subsystem** program on Windows (ruling R13, done);
  - the **`offscreen` gate** is a step of `check-all.sh`;
  - the game ships **X11 only** for now (D2), with the Wayland backend and the GNOME 50 check in M7 (D22).
- **Amended on 2026-12-08** (M3 close): **rule P9**, silence for agent and off-screen runs, joins P8 (see "Off-screen test safety"). It is a rule of the [M3 plan](../superpowers/plans/2026-11-26-m3-combat.md).
- **Amended on 2026-12-14** (M4 close): **rule P10**, bots read the world and never step it, joins P1–P9 (see "Maths and boundary checks" under Release gate). The maths gate now covers `kr_bots`, and the sim benchmark gates the bots' think time. These are rules of the [M4 plan](../superpowers/plans/2026-12-09-m4-bots.md).

## Date
2026-10-23 (revised 2026-10-26 after adversarial review; amended 2026-11-26, 2026-12-08 and 2026-12-14)

## Context

- **The goal:** build "the same way" as HillRush: native Linux first, Windows later, maintained for years.
- **HillRush's pipeline already ships, and is tested:**
  - Packages: AppImage, .deb, tarball, and a Windows zip.
  - Linux smoke tests in 7 distro containers.
  - Windows tests under Wine.
  - One `SHA256SUMS` for every package. See the [baseline](../research/00-hillrush-baseline.md).
- **What the kart game adds:**
  - A 3D renderer with custom shaders (ADR-001).
  - Jolt and Recast (ADR-002, ADR-006).
  - A headless dedicated server.
  - Prediction and rollback netcode, whose correctness only shows under real latency (ADR-004).
- **Neither project has version control or CI today.** HillRush's "gates" are scripts run by hand.

## Decision

### Kept from HillRush

Copy HillRush's scripts, Dockerfiles and toolchain file, change the names, and fix what the review found.

| Piece | Specification |
|---|---|
| Build | CMake ≥ 3.25 (CMakePresets schema 6 needs it; AlmaLinux 8's 3.26.5 qualifies). Ninja in dev builds *and* in both release containers (HillRush's Linux container uses make). On AlmaLinux 8, `ninja-build` 1.8.2 comes from the **PowerTools** repository, not EPEL; S0 verified it with CMake 3.26.5. `run.sh` bootstraps **pinned** `cmake==` and `ninja==` in a venv when the system has none. |
| Dependencies | Vendored in `third_party/`, pinned and verified on 2026-10-23: raylib 6.2, Jolt v5.6.0, ENet master `5a9c537`, Recast/Detour master `9f4ce64`. **`third_party/README.md` is the manifest:** name, version or commit, URL, SHA-256 of the source archive, licence. (HillRush's CMakeLists refers to this file, but it doesn't exist there.) |
| How each dependency is built | **raylib:** its CMake, with unused model loaders compiled out (`SUPPORT_FILEFORMAT_OBJ/MTL/IQM/VOX/M3D=0`). **Jolt:** its CMake with ADR-002's overrides. **ENet and Recast/Detour:** source globs in our own CMake targets, as HillRush does for ENet. Recast's own CMake forces `-Werror` and `-g` and needs SDL2 for its demo. ENet master needs `HAS_OFFSETOF=1`, which HillRush's 1.3.18 target doesn't set. Exact option sets: S0's `src/CMakeLists.txt`. |
| Linux release | AlmaLinux 8 container (gcc-toolset-13). Static libstdc++/libgcc. The build **fails** if any symbol needs glibc above 2.28 or links the system libstdc++. **The same checks apply to `kartrush-server`.** |
| Linux packages | AppImage (appimagetool and runtime pinned by SHA-256), `.deb`, tarball with `install.sh` |
| Windows release | MinGW-w64 posix in an Ubuntu 24.04 container. One static `KartRush.exe` needing only system DLLs; an `.rc` file adds the icon and version info; GUI subsystem. **`-Werror` in this build too** (HillRush omits it). |
| Toolchain pinning | Base images pinned **by digest**; compiler versions recorded in `third_party/README.md` |
| Licences | `THIRD-PARTY-LICENSES` is **generated from the manifest**. It covers every compiled-in sub-library: raylib's bundled GLFW, miniaudio and cgltf, and par_shapes if mesh generation is used. It also covers the AppImage runtime and what it links statically (**libfuse, LGPL-2.1**), with the runtime's version and source link. The release gate checks the manifest against `third_party/`. |

### CPU and platform scope

- **x86-64 only.** No ARM Linux, no Windows on ARM.
- **Baseline x86-64-v2 (SSE4.2), for Jolt's SIMD paths.** It excludes:
  - pre-2009 Intel CPUs;
  - AMD K10 (Phenom, Athlon II) and Bobcat parts, sold until about 2011–12.

  None of these can meet the GPU floor anyway.
- **A CPU check at startup** prints a clear message, and on a console-less Windows game exe also shows a dialog, instead of crashing with an illegal-instruction signal (SIGILL). Exit code is 2.
  - It lives in **its own small target that doesn't link Jolt.** Jolt's `-msse4.2 -mpopcnt` are PUBLIC flags and would otherwise reach it.
  - **It runs before any other static initialiser** (rulings R8 and R14): a file-local `constructor(101)` function, kept linked by an explicit call in each `main()`. Jolt's own static initialisers use SSE4.1, so "first thing in `main`" would be too late. `scripts/check-initorder.sh` guards the ordering.
  - The dialog only shows when there's no console (`GetConsoleWindow() == nullptr`), so a console server never blocks. The game exe is a GUI-subsystem build since M2 (ruling R13). Its `main()` calls `platform::attachParentConsole()` right after the CPU check, which borrows the parent's console for a standard stream that is not redirected, so `--version` and `--help` still print.

### The dedicated server (`kartrush-server`)

| Item | Specification |
|---|---|
| Process model | One match per process; several matches = several processes on different ports |
| Command line | `--port`, `--arenas` (rotation list), `--max-players`, `--bots fill\|N`, `--password`, `--match-seconds` |
| Ports | Defaults are UDP 47831 (game) and 47830 (LAN discovery), different from HillRush's 47820/47821 so both games can share a LAN. `--port` overrides them. |
| Room without a host | A lobby countdown starts when the first human readies up. The match starts when it expires, or earlier when every human present is ready. Bots fill the empty seats. Arenas rotate, and the server returns to the lobby after the results. |
| LAN discovery | **Off by default** on the dedicated server. HillRush's responder answers any sender with a larger reply, which would make a public server a reflection amplifier. It stays on for in-game hosting. |
| Security | ADR-004: unencrypted ENet and validated inputs; a password for private servers |
| Ships as | A Linux tarball; a Docker image later if needed |

### Release gate

Every item has a numeric pass/fail threshold.

| Gate | Where it runs | Pass criterion |
|---|---|---|
| Unit and sim tests: determinism hash, **rollback equivalence with quantisation**, handling numbers | Both containers | All pass |
| **Maths and boundary checks:** `nm -u` finds no libm or C-runtime transcendental functions in our `core`, `sim` and `bots` objects, and only ADR-002's allowlisted symbols in Jolt objects. No Jolt include outside `sim/*.cpp`, no ENet include outside `net/*.cpp`, and no Recast or Detour include outside `bots/*.cpp`. **Rule P10 (M4): bots read the world and never step it.** `scripts/check-boundaries.sh` fails when a file in `src/bots/` includes `sim/Simulation.hpp`, `sim/Step.hpp`, `sim/Phases.hpp`, `sim/world/PhysicsWorld.hpp`, `sim/match/MatchPhases.hpp` or anything under `net/` or `game/`, or when a file in `src/sim/` or `src/net/` includes anything under `bots/`. `src/game` may include `bots/BotFactory.hpp`. (ADR-001, ADR-002, ADR-006) | Build | Zero unlisted hits |
| **Shader validation:** `glslangValidator` (glslang-tools 15.1.0) as strict `#version 330 core`, **run in the Ubuntu container**, because AlmaLinux 8 has no glslang package in any repository. Warnings count as failures, and a grep rejects `gl_FragColor`, `texture2D`, `attribute` and `varying`, which glslang lets through silently or only warns about. | Ubuntu container | Zero errors, zero warnings, zero banned tokens |
| `build-all.sh`: every package, `SHA256SUMS`, licence manifest check | Containers | Complete |
| `test-packages.sh`: install, run and render in distro containers | Containers | 7 distros pass |
| `test-windows.sh`: Wine tests, a scripted session, **a save under a non-ASCII `--data-dir`** | Container | Pass |
| **`test-server.sh`:** `kartrush-server` plays a full bot match in a minimal container with no X11 or GL | Container | Match completes; symbol checks pass |
| **`test-netem.sh`:** runs in Docker with `--cap-add NET_ADMIN`; the host needs the `sch_netem` module.<br>• **Profiles are round-trip times:** 150 ± 20 ms with 2% loss, and 250 ms. netem delays only outgoing packets, so each side's egress gets half the round trip.<br>• `tc` must run as **root** inside the container (S0: a non-root user gets no capabilities, even with `NET_ADMIN`). The script configures as root, then drops privileges for the game processes.<br>• Headless bot clients play against `kartrush-server`. | Container | Confirmed events agree across clients. Correction rate, false wreck rate and worst-case bandwidth are within ADR-004's budgets. |
| `test-online.sh`: several instances under Xvfb, inherited from HillRush | Host | Race completes |
| **Sim benchmark** | Dev laptop | Step ≤ 100 µs typical and ≤ 150 µs at the entity cap; worst-case correction ≤ 3 ms (ADR-004). **M4:** the 7 bots' thinks, summed per tick, ≤ 100 µs at p95 (`open/bots7`, ADR-006) |
| **Render benchmark:** scripted worst-case arena at 1080p, fixed power profile | Dev laptop (real Iris Xe) | p95 frame time ≤ 13 ms and p95 GPU time ≤ 13 ms (ADR-001) |
| **Off-screen gate** (M2): `scripts/test-offscreen.sh`, `check-all.sh`'s `offscreen` step. The game runs under a private Xvfb with llvmpipe (`scripts/offscreen.sh`). | Host | A boot run, an 8-kart drive smoke, the goldens in `tests/fixtures/render/`, a fullscreen run with the frame report, and the window guard all pass with 0 GL errors and 0 owner-thread violations. The full gate adds a real-time smoke. The goldens must match exactly when this run's renderer is the one that recorded them, and within a tolerance on another (0.5% of pixels over 24, mean at most 2.0 per colour channel). |
| Linux-vs-Wine replay hash | Container | **Tracked metric**, not a blocker (ADR-002) |
| **Before each release, manual:** real Windows on Iris Xe. Run the game, compile its shaders on Intel's driver, and check the replay hash. | Windows PC | Recorded in the release notes |

### CI

- **Version control and any CI service are the owner's alone.** Agents never run git.
- **`scripts/check-all.sh` is the gate.** It runs every check above locally and must pass before work is handed back to the owner.
- If the owner later sets up a forge, CI can call the same script. The dev laptop already has Docker and the real Iris Xe needed for the render benchmark.

### Windowing: GLFW with X11 for v1, as in HillRush

**For v1 (M2 ships X11 only, D2):**
- Native on X11, and through XWayland on Wayland desktops (GNOME 50 dropped the X11 *session* but keeps XWayland).
- Fullscreen is driven through GLFW directly, using HillRush's GNOME workaround.
- **Known v1 limitation:** at fractional scaling, GNOME 46 (the dev desktop) shows X11 windows blurry. Only mutter 47+ lets XWayland clients scale themselves.

**Native Wayland through GLFW: deferred to spike R1, not rejected.** M2 ships X11 only (D2). R1's native-Wayland run passed on 2026-12-14 (median p95 3.33 ms per frame, 3.26 ms on the GPU), so the dual-backend build is M7 work.
- AlmaLinux 8 AppStream has `wayland-devel` 1.21.0, `libxkbcommon-devel` 0.9.1 and `wayland-protocols-devel` 1.25. GLFW 3.5.1 bundles its protocol files and loads libdecor at runtime.
- **R1 tests fullscreen on GNOME 46** (the dev desktop). **The GNOME 50 check moved to M7's manual pre-release checks (D22),** from a live image or VM: GNOME 50 keeps XWayland, so the X11 path stays usable. The VM only checks fullscreen behaviour; its GPU says nothing about performance. If native Wayland works on both, we ship GLFW with both backends (it tries Wayland first).
- R1 takes over the desktop in fullscreen and needs a fixed power profile, so it's **run together with the user, not unattended.**
- **What R1 found off-screen about a build with both backends:**
  - **It runs native Wayland by default on GNOME,** because GLFW tries Wayland first. Testing the XWayland path needs a platform hint set before `InitWindow`.
  - **Display scaling:** raylib 6.2 disables GLFW framebuffer scaling only in Wayland-*only* builds, and it resets window hints during init. So supporting scaled Wayland displays means a small patch to our vendored raylib, recorded in the manifest.
  - **Wayland windows have no position** (GLFW error 65548). HillRush's fullscreen restore and raylib's `GetCurrentMonitor` both rely on it, so multi-monitor fullscreen needs a Wayland-specific path.
  - **Window decorations need libdecor plus its GTK plugin** installed on the user's system.

### Off-screen test safety (all Xvfb and automation runs)

**Unsetting `WAYLAND_DISPLAY` is not enough to keep a test off the user's desktop.** libwayland falls back to `$XDG_RUNTIME_DIR/wayland-0`. Every off-screen run therefore uses a harness that:
- **clears the environment;**
- gives the run a **private `XDG_RUNTIME_DIR`**;
- sets `XDG_SESSION_TYPE=x11`;
- refuses displays below `:99`.

This is R1's `run_offscreen.sh`, which became `scripts/offscreen.sh` in M2.

**The game refuses a window itself, as a second layer (rule P8).** `App::run()` exits with status 5, before it loads a script or calls `InitWindow`, when all three hold:
- an agent started it (`CLAUDECODE` or `AI_AGENT` is non-empty);
- `KR_ALLOW_WINDOW` is not `1`;
- the display is not private: `DISPLAY` is not `:N` or `:N.S` with N ≥ 99, or `WAYLAND_DISPLAY` or `WAYLAND_SOCKET` is set.

`scripts/offscreen.sh` runs under `env -i`, so the agent markers never reach a harness run. When the Wayland backend arrives (M7), the display test must also look at `XDG_RUNTIME_DIR/wayland-0`.

**The game makes no sound for an agent or off-screen (rule P9, M3).** `App` opens the audio device only when `platform::audioRefusal` gives no reason. It refuses:
- with `--no-audio`;
- on a private display (P8's definition, so every `scripts/offscreen.sh` run);
- when an agent started the run (`CLAUDECODE` or `AI_AGENT` is non-empty), even with `KR_ALLOW_WINDOW=1`.

A refused or missing audio device is not an error: the game runs silent and logs why once. Two checks hold the rule: `game/audio-guard` tests `audioRefusal` itself, and `scripts/test-offscreen.sh` requires the boot run's log to say `no sound: rule P9`, so `App` is known to ask.

**SDL3 platform-backend spike before 1.0**, for gamepad rumble and Steam Deck input. Its real touch points:
- the GLFW calls in `App.cpp`;
- the `.rc` icon name (`GLFW_ICON`);
- the desktop file's `StartupWMClass` and app id;
- vendoring SDL 3.4.18 **and libdecor**, which AlmaLinux 8 lacks.

### Windows details

- Save paths use the **wide-character** APIs (`SHGetKnownFolderPath`, wide filesystem paths).
- HillRush's narrow `getenv("APPDATA")` breaks for profile names outside the ANSI code page.

### Long-term maintenance

- AlmaLinux 8's security support ends on **2029-05-31**.
- Before then we move the Linux build to EL9. That raises the floor to glibc 2.34, matching Godot 4.8 and most distros of that era. Record that move in a new ADR at the time.

### Spike S0, the first milestone's exit criterion: **PASSED 2026-10-26**

**Results** (evidence in `spikes/s0/logs/findings.txt`):
- All four libraries build with 0 warnings in both containers, with our code at `-Werror`.
- Jolt's 578 unit-test cases and Recast's test suite pass on Linux and under Wine.
- The Linux binary needs at most GLIBC_2.27 and has no GLIBCXX dependency.
- Linux and Wine query hashes are identical.
- Jolt's 5 upstream determinism hashes reproduce on our MinGW cross-build.
- The tools check passed (Ninja from PowerTools; glslang only in Ubuntu; netem as root).
- The `nm` gate needed the allowlist recorded in ADR-002.

The original exit criterion:

**Jolt, Recast/Detour, ENet master and raylib's 3D path all build, and their tests pass, in both containers:** AlmaLinux 8 and the MinGW cross toolchain. Jolt's own MinGW CI runs natively in MSYS2, not as a cross-build, so our cross-build is unverified until S0 passes.

S0 also proves two things the gates assume:
1. **The `nm -u` maths gate holds on Jolt as built.** If Jolt code we never call references libm, S0 documents an allowlist for it.
2. **The new host tools exist in both containers:**
   - `ninja-build` on AlmaLinux 8 (which repository provides it is unverified: probably PowerTools or EPEL);
   - `glslangValidator`;
   - netem (`tc` with `sch_netem`) working inside Docker with `NET_ADMIN`.

## Alternatives considered

### Native Wayland through GLFW from day one
- **Deferred to R1:** the build packages exist, but fullscreen behaviour on GNOME 46/50 isn't tested yet.

### Flatpak
- **Rejected for v1, as in HillRush:** needs Flathub build infrastructure and a runtime of several hundred MB.

### Steam / Steamworks
- **Out of scope for v1.** Steam Networking could become a second transport behind the transport interface.

### MSVC for Windows
- **Rejected:** MinGW cross-builds from Linux are proven in-house, so no Windows machine is needed for builds. A real Windows PC is still needed for the manual pre-release check.

## Consequences

**Good:**
- **One command builds every package,** and the build itself checks binary compatibility, maths and include boundaries, shaders and licences.
- **Windows stays green from the first milestone,** so "adding Windows later" is mostly done already. Only the manual real-Windows check remains per release.
- **The dedicated server is specified and tested,** not assumed.

**Costs:**
- **More gates to maintain:** the netem, server, render and benchmark gates are new work.
- **The gate is a script someone runs,** not an automatic CI service, unless the owner sets one up.
- **The render benchmark needs the real dev laptop,** so it can't run in containers.
