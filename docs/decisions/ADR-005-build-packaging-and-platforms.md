# ADR-005: HillRush's build and packaging pipeline, plus a dedicated server and real gates

## Status
**Accepted** on 2026-10-26. Spike S0 passed (results below) and the owner approved the direction.
- **Amended on 2026-11-26** (M2 close). D2 and D22 are decisions of the [M2 plan](../superpowers/plans/2026-11-24-m2-first-playable.md):
  - the game is a **GUI-subsystem** program on Windows (ruling R13, done);
  - the **`offscreen` gate** is a step of `check-all.sh`;
  - the game ships **X11 only** for now (D2), with the Wayland backend and the GNOME 50 check in M7 (D22).
- **Amended on 2026-12-08** (M3 close): **rule P9**, silence for agent and off-screen runs, joins P8 (see "Off-screen test safety"). It is a rule of the [M3 plan](../superpowers/plans/2026-11-26-m3-combat.md).
- **Amended on 2026-12-14** (M4 close): **rule P10**, bots read the world and never step it, joins P1–P9 (see "Maths and boundary checks" under Release gate). The maths gate now covers `kr_bots`, and the sim benchmark gates the bots' think time. These are rules of the [M4 plan](../superpowers/plans/2026-12-09-m4-bots.md).
- **Amended on 2026-12-15** (release packaging): every release ships an AppImage, a `.deb`, an `.rpm`, a tarball, a Windows zip and a **Flatpak bundle**, made from the tested binaries and installed in clean distribution containers before the Release is published (see "Release packages"). Fedora and other rpm distributions are now covered, and Flatpak is no longer rejected (see "Alternatives considered").
- **Amended on 2026-12-15** (M5 close). D11, D12, D16–D19 are decisions of the [M5 plan](../superpowers/plans/2026-12-15-m5-online.md):
  - **the netem gate is a user-space relay** in ctest (`net/NetemGateRealtimeTest`), replacing `test-netem.sh`'s `tc` container, which needs root (D16, D17);
  - **`test-online.sh`** plays Linux and Wine clients against a Linux server and a Linux game host, in `check-all.sh`'s `windows` step (D18);
  - **the dedicated server's command line, discovery and security limits** as built (D10–D12; see "The dedicated server");
  - **rule P11:** tests talk to localhost only (D19; see "Network test safety").
- **Amended on 2026-12-16** (M6 close): **rule P12,** the player's files: the game writes its settings and profile only through `core::writeFileAtomically`, no test touches the real user directories, and every off-screen run but one starts from wiped ones (see "The player's files"). The off-screen gate gains the menu run, the save pair and a smoke on each new arena, and the soak step the new arenas' bot soaks. These are rules of the [M6 plan](../superpowers/plans/2026-12-15-m6-content.md).
- **Amended on 2026-12-16** (M7 close), by the [M7 plan](../superpowers/plans/2026-12-16-m7-release.md): rule P12 adds that a settings file the game cannot read is never written over (see "The player's files"); `scripts/bench-render.sh`, the release's render benchmark, opens a window only with `KR_ALLOW_WINDOW=1` (rule P8; see "Off-screen test safety"); the sim benchmark gains the `open/64-weapons` row and the netem gate reports the worst correction's cost (see "Release gate"); every package ships `COPYING`, `LICENSES/` and a generated third-party licence manifest (`scripts/make-licence-manifest.sh`), and `test-packages.sh` passed on all 9 images.
- **Amended on 2026-12-17** (v1.1 close), by the [v1.1 plan](../superpowers/plans/2026-12-17-v1.1-menus-and-arenas.md): no rule changes. `settings.cfg` gains `reduced_motion`, written as every key is, under rule P12; `check-all.sh`'s soak step gates Sky Docks' normal bot soak again (ruling R-M6-6 lifted; ADR-006); and the off-screen gate's practice runs name `--arena proving-grounds`, since practice's default is now Lava Isle, so every golden holds.

## Date
2026-10-23 (revised 2026-10-26 after adversarial review; amended 2026-11-26, 2026-12-08, 2026-12-14, 2026-12-15, 2026-12-16 and 2026-12-17)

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
| Linux packages | AppImage (appimagetool and runtime pinned by SHA-256), `.deb`, `.rpm`, tarball with `install.sh`, Flatpak bundle (amended 2026-12-15: see "Release packages") |
| Windows release | MinGW-w64 posix in an Ubuntu 24.04 container. One static `kartrush.exe` needing only system DLLs; an `.rc` file adds the icon and version info (`packaging/windows/kartrush.rc.in`); GUI subsystem. **`-Werror` in this build too** (HillRush omits it). |
| Toolchain pinning | Base images pinned **by digest**; compiler versions recorded in `third_party/README.md` |
| Licences | `THIRD-PARTY-LICENSES` is **generated from the manifest**. It covers every compiled-in sub-library: raylib's bundled GLFW, miniaudio and cgltf, and par_shapes if mesh generation is used. It also covers the AppImage runtime and what it links statically (**libfuse, LGPL-2.1**), with the runtime's version and source link. The release gate checks the manifest against `third_party/`. |

### Release packages (amended 2026-12-15)

The owner wants Fedora supported, and the same design as HillRush, which ships an AppImage, a `.deb`, an `.rpm`, a Flatpak and a tarball from one tested binary.
- **`scripts/build-release.sh linux`** runs `build-linux.sh` (compile, unit tests and the glibc 2.28 check in AlmaLinux 8), then packages that one `kartrush` and `kartrush-server` five ways.
- **`scripts/build-release.sh windows`** runs `build-windows.sh` and `test-windows.sh` (Wine), then zips the two exes. With no argument it does both. Each run ends with `dist/SHA256SUMS`.
- **Every package tool runs in a container,** and nothing needs installing on the host but Docker.
- **The release workflow** runs `version`, then `linux` and `windows` in parallel, then `test-linux`: `scripts/test-packages.sh IMAGE` for 9 images at once (fail-fast off). `publish` runs on a `v*` tag only, after every build and test passed: one `SHA256SUMS`, and the GitHub Release. A manual run builds and tests, and publishes nothing.

| Package | For | Made by | Smoke-tested on (`test-packages.sh`) |
|---|---|---|---|
| `kart-rush-VER-x86_64.AppImage` | any distribution with glibc 2.28 or newer; FUSE, or `--appimage-extract-and-run` without it | appimagetool 1.9.1 and the type2 runtime 20251108, pinned by version and SHA-256, in `kartrush-release:1` (`packaging/release/Dockerfile`, AlmaLinux 8) | all 9 images (`--appimage-extract-and-run`) |
| `kart-rush_VER_amd64.deb` | Debian 10+, Ubuntu 20.04+ and their derivatives | `dpkg-deb` in Debian 12 | Ubuntu 20.04, 22.04, 24.04, Debian 11, 12 (`apt install`) |
| `kart-rush-VER-1.x86_64.rpm` | Fedora, RHEL/AlmaLinux/Rocky 8+; other rpm distributions likely, untested | `rpmbuild` with `packaging/linux/kartrush.spec` in `kartrush-release:1`, so it needs nothing newer than EL8's rpm 4.14 (xz payload) | Fedora 41, Fedora 45, AlmaLinux 8 (`dnf install`) |
| `kart-rush-VER-x86_64.flatpak` | any distribution with Flatpak; the runtime, `org.freedesktop.Platform` 25.08 (as HillRush's, so the two games share it), comes from Flathub | `flatpak-builder` with `packaging/linux/io.github.kartrush.KartRush.yml` in Flathub's builder image (`flatpak-github-actions:freedesktop-25.08`, pinned by digest), run `--privileged` | in `build-release.sh`: both programs' `--version` inside the Flatpak sandbox, on the runtime |
| `kart-rush-VER-linux-x86_64.tar.gz` | any distribution with glibc 2.28 or newer | `tar`; `install.sh` and `uninstall.sh` install for one user, in `~/.local` | all 9 images (run, `install.sh`, run, `uninstall.sh`) |
| `kart-rush-VER-windows-x86_64.zip` | 64-bit Windows 10 and 11, portable | `zip` | the exes under Wine (`test-windows.sh`) |

The 9 images are HillRush's 7 (Ubuntu 20.04, 22.04 and 24.04, Debian 11 and 12, Fedora 41, Arch) plus Fedora 45, the current release, and AlmaLinux 8, the oldest system the binaries support. Smoke means: `kartrush --version` and `kartrush-server --version` print the product and version (no window, no sound), and the installed menu entry and metainfo pass `desktop-file-validate` and `appstreamcli validate` where the image has them (AlmaLinux 8 has no `appstreamcli`). HillRush's smoke also renders frames under Xvfb; ours does not, because agents run it and the game's frames are already gated by `test-offscreen.sh`.

- **Desktop integration.** The app id is `io.github.kartrush.KartRush`. `packaging/linux/` holds the menu entry and the AppStream metainfo (OARS 1.1: moderate cartoon violence), and `packaging/icons/` the app icon: an original SVG and its PNG renders, made by `scripts/make-icons.sh`, which also makes the Windows `.ico`. `build-release.sh` fails when the metainfo has no `<release>` for the version being packaged.
- **Install paths.** The `.deb` and the `.rpm` install both programs in `/usr/bin`, not Debian's `/usr/games`, so one menu entry with `Exec=kartrush` serves every package.
- **Dependencies.** The binaries link only glibc and libX11; GLFW and miniaudio load the rest at run time, where package tools cannot see it. So the `.deb` depends on `libgl1`, `libxrandr2`, `libxinerama1`, `libxcursor1` and `libxi6` and recommends PulseAudio or ALSA, and the `.rpm` requires the same libraries by soname (`libGL.so.1()(64bit)` and so on), which every rpm distribution provides.
- **The menu entry declares version 1.1 of the Desktop Entry specification,** not HillRush's 1.5: it uses no newer key, and the `desktop-file-validate` of Debian 12 and Ubuntu 20.04 rejects 1.4 and 1.5. GNOME's "one window" hint is therefore `X-GNOME-SingleWindow`.
- **The icon's SVG has its SPDX comment inside `<svg>`:** Flatpak refuses an icon whose `<svg` is not within its first 256 bytes, where shared-mime-info looks for it.
- **The Flatpak's permissions,** as HillRush's: X11 (`--socket=x11`; Wayland and `fallback-x11` with the Wayland backend in M7), `--share=ipc`, `--socket=pulseaudio`, `--share=network` for online play, and `--device=all`, because gamepads need `/dev/input`, which `--device=dri` does not give.
- **Why `--privileged`.** `flatpak-builder` runs each build step in a bubblewrap sandbox, which needs user namespaces that an ordinary Docker container does not get: without `--privileged`, the build stops at its first step. On the dev laptop the privileged container built the bundle on 2026-12-15, both programs printed their version in the sandbox, and the bundle installed and ran with `flatpak run`.
- **Not done:** signed packages (only `SHA256SUMS`), a Flathub listing (it needs a manifest that builds from source, and an app id whose `io.github` owner and repository exist), and openSUSE (its users have the AppImage, the tarball and the Flatpak).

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
| Process model | One match per process; several matches = several processes on different ports. One room thread (`RoomThread`) runs the lobby and each match's `MatchServer`, and builds the bots on that thread. |
| Command line (as built, M5) | `kartrush-server [--port N] [--bind ADDR] [--arenas a,b] [--max-players N] [--bots fill\|N\|off] [--bot-skill L] [--password P] [--match-seconds N] [--countdown N] [--name NAME] [--lan] [--discovery-port N] [--seed N] [--once] [--report FILE] [--version] [--help]`. Defaults: port 47831, bind 0.0.0.0, `--arenas proving-grounds`, `--max-players 8`, `--bots fill`, `--bot-skill normal`, `--match-seconds 180` (10–600, so tests can be short), `--countdown 10`, `--seed 1`. `--bots N`: 0 is off and 1–8 fill, a shortcut until a room setting carries a count. `--once` stops after the first match is back in the lobby, and `--report FILE` writes JSON (matches, humans, bots, `events_digest`, `standings_digest`) for the tests. The code is `ServerOptions` and `runServer` in `src/net/tools/`, so the tests link it; `src/server/main.cpp` only calls `runServer` with the bot factory. |
| Exit status and logs | 0 a clean stop (SIGINT, SIGTERM, or `--once` done); 2 a usage error; 3 the port cannot be bound; 1 the report cannot be written. Logs go to standard error, from `kartrush-server: listening on ADDRESS:PORT` on: joins, leaves, kicks and match ends. A password is never logged. |
| Ports | Defaults are UDP 47831 (game) and 47830 (LAN discovery), different from HillRush's 47820/47821 so both games can share a LAN. `--port` and `--discovery-port` override them. |
| Room without a host | A lobby countdown starts when the first human readies up. The match starts when it expires, or earlier when every human present is ready. Bots fill the empty seats. Arenas rotate, and the server returns to the lobby after the results. (M5: the countdown is 10 s, `--countdown`; ADR-004's "M5 online values" has the room's rules.) |
| LAN discovery | **Off by default** on the dedicated server: it answers only with `--lan`. HillRush's responder answers any sender with a larger reply, which would make a public server a reflection amplifier. It stays on for in-game hosting, on the address the host binds (on 127.0.0.1 with an ephemeral port when that is a loopback address). As built (M5, D11): a probe is exactly 64 B (magic `KRLP`, the protocol, a nonce, zero padding), and a reply 41 B (magic `KRLR`, the protocol, the nonce, the game port, the phase, the humans, the most players, the arena, the password flag and the server's name). A reply is never larger than its probe, the responder answers at most 32 a second and only well-formed probes, and the browser lists at most 64 servers, probes 255.255.255.255:47830 every second, and forgets a server unseen for 3 s. A busy port 47830 only logs and turns discovery off. |
| Security | ADR-004: unencrypted ENet and validated inputs; a password for private servers. **Limits as built (M5, D10):** ENet's caps (peers = the most players + 2, packets ≤ 4 KiB, 64 KiB of waiting data, 8 peers per address); a token bucket per peer of 120 packets a second with a burst of 60; packets over 1,360 B or on a channel above 2 dropped as malformed; a valid `Join` within 5 s of connecting; a kick after 100 malformed packets; passwords of at most 32 bytes, compared in constant time and never logged; names sanitised to printable ASCII before any other client sees them. Every receive path has a 20,000-packet fuzz case. `SECURITY.md` states the limits for users. |
| Ships as | A Linux tarball; a Docker image later if needed |

### Release gate

Every item has a numeric pass/fail threshold.

| Gate | Where it runs | Pass criterion |
|---|---|---|
| Unit and sim tests: determinism hash, **rollback equivalence with quantisation**, handling numbers | Both containers | All pass |
| **Maths and boundary checks:** `nm -u` finds no libm or C-runtime transcendental functions in our `core`, `sim` and `bots` objects, and only ADR-002's allowlisted symbols in Jolt objects. No Jolt include outside `sim/*.cpp`, no ENet include outside `net/*.cpp`, and no Recast or Detour include outside `bots/*.cpp`. **Rule P10 (M4): bots read the world and never step it.** `scripts/check-boundaries.sh` fails when a file in `src/bots/` includes `sim/Simulation.hpp`, `sim/Step.hpp`, `sim/Phases.hpp`, `sim/world/PhysicsWorld.hpp`, `sim/match/MatchPhases.hpp` or anything under `net/` or `game/`, or when a file in `src/sim/` or `src/net/` includes anything under `bots/`. `src/game` may include `bots/BotFactory.hpp`. (ADR-001, ADR-002, ADR-006) | Build | Zero unlisted hits |
| **Shader validation:** `glslangValidator` (glslang-tools 15.1.0) as strict `#version 330 core`, **run in the Ubuntu container**, because AlmaLinux 8 has no glslang package in any repository. Warnings count as failures, and a grep rejects `gl_FragColor`, `texture2D`, `attribute` and `varying`, which glslang lets through silently or only warns about. | Ubuntu container | Zero errors, zero warnings, zero banned tokens |
| `build-release.sh` (amended 2026-12-15): every package and `SHA256SUMS`, from binaries that passed their tests; the Flatpak's programs run in its sandbox. Every package also ships `COPYING`, `LICENSES/` and `THIRD-PARTY-LICENSES` (generated by `scripts/make-licence-manifest.sh` from `reuse lint`: each library and asset with its SPDX licence and copyright, plus the compiler runtimes; the Windows zip adds MinGW-w64's runtime copyright), and the build fails if any is missing. `test-packages.sh` passed on 9 of 9 images (Ubuntu 20.04, 22.04, 24.04; Debian 11, 12; Fedora 41, 45; AlmaLinux 8; Arch). | Containers | Complete |
| `test-packages.sh` (amended 2026-12-15): each Linux package installed in clean distribution containers; `kartrush --version` and `kartrush-server --version` print the product and version; the installed menu entry and metainfo pass `desktop-file-validate` and `appstreamcli validate` where the container has them. No window and no sound. | Containers | 9 distributions pass |
| `test-windows.sh`: Wine tests, a scripted session, **a save under a non-ASCII `--data-dir`** | Container | Pass |
| **`test-server.sh`** (moved to M7 by the M5 plan, then to v1.1 at the M7 close, R-M7-1: `test-online.sh` already runs `kartrush-server` in the Wine container, which has neither X11 nor GL): `kartrush-server` plays a full bot match in a minimal container with no X11 or GL | Container | Match completes; symbol checks pass |
| **The netem gate** (amended at M5, D16 and D17: it replaces `test-netem.sh`, which ran `tc netem` in Docker with `--cap-add NET_ADMIN`, as root in the container, and needed the host's `sch_netem` module; the owner ruled that tests must not need root, and its loss was not reproducible). **`net/NetemGateRealtimeTest`,** a real-time ctest: 8 normal bot clients over real ENet against a `MatchServer`, each through its own **`NetemRelay`**, a user-space UDP relay on 127.0.0.1. The relay forwards every datagram, ENet's acks and resends included, with the up or down direction's fate: two seeded draws per datagram, loss then jitter, as `LoopbackHub` does.<br>• **Profiles are round-trip times:** 150 ± 20 ms with 2% loss (75 ± 10 ms and 2% each way; a 45 s match), and a flat 250 ms (125 ms each way; a 20 s match).<br>• **Limits:** no bandwidth cap or queue model (netem's default profile has neither), and real time, so a loaded machine adds jitter: a failure on a recorded loaded machine is re-run once on a quiet one.<br>• Under the sanitizers it runs 2 clients for 10 s, structural checks only. | `ctest` (every build; real time) | **At 150 ms:** `netemBudgetsOk()`: confirmed events and standings agree on every client; bandwidth within ADR-004's budgets, counted from the relays' datagrams + 28 B each; ≤ 1 visible correction per 10 s; ≤ 1% shown false wrecks with ≥ 10 server wrecks; wreck show delay p95 ≤ 30 ticks; snapshot delivery ≥ 0.95; the relay lost some datagrams. **At 250 ms:** every client synced, the match completed, events and standings agree, bandwidth within budget; the replay p95 is reported (ADR-004's "M5 online values"). |
| **`test-online.sh`** (as built in M5, D18): in the Wine container (`packaging/wine-test`) started with `--network none`, with the Linux and MinGW binaries mounted read-only, under `xvfb-run` after one `wineboot -i`. **Match 1:** a Linux `kartrush-server --once` (bots fill, a 20 s match) with a Linux and a Windows (Wine) `kartrush --net-client`; **match 2:** a Linux game host (`kartrush --net-client --host`) with a Windows `--net-client`. Every client readies at 2 humans (`--ready-when 2`), so Wine's slow start still makes one match. `check-all.sh`'s `windows` step runs it after `test-windows.sh`; `--linux-only` runs the Linux half alone, and `--linux-bin DIR` takes other Linux binaries. The CI's Windows job does not run it. | Container | Every client completes its match synced, with 0 resyncs, and its events and standings digests equal its server's. The Linux and Wine correction counts are reported (the 1.5× rule is M7's). |
| **Sim benchmark** | Dev laptop | Step ≤ 100 µs typical and ≤ 150 µs at the entity cap; worst-case correction ≤ 3 ms (ADR-004). **M4:** the 7 bots' thinks, summed per tick, ≤ 100 µs at p95 (`open/bots7`, ADR-006). **M7:** `open/64-weapons`, the entity cap with v1's own weapons in a v1 combat match, ≤ 150 µs at p95; the worst correction's cost is the netem gate's `correction_max_ms` (the longest client pump that ran a replay, a ceiling; reported: 1.828 ms at 150 ± 20 ms with 2% loss) |
| **Render benchmark:** scripted worst-case arena at 1080p, fixed power profile. **M7:** `KR_ALLOW_WINDOW=1 scripts/bench-render.sh` (ADR-001), the owner's run: 3 practice matches of 90 s on Sky Docks with 8 karts, fullscreen, under D21's conditions, judged on the medians over the runs | Dev laptop (real Iris Xe) | p95 frame time ≤ 13 ms and p95 GPU time ≤ 13 ms (ADR-001) |
| **Off-screen gate** (M2): `scripts/test-offscreen.sh`, `check-all.sh`'s `offscreen` step. The game runs under a private Xvfb with llvmpipe (`scripts/offscreen.sh`). | Host | A boot run, an 8-kart drive smoke, the goldens in `tests/fixtures/render/`, a fullscreen run with the frame report, and the window guard all pass with 0 GL errors and 0 owner-thread violations. The full gate adds a real-time smoke. **M6:** a run from the title through the practice setup into a match; the save pair (a profile with XP written by the first run is read by the second, rule P12); and a smoke on Lava Isle and on Sky Docks, each with 8 karts synced and a pickup. Every run but the menu, host and guard runs passes `--practice`, so it keeps the meaning it had before the title existed. The goldens must match exactly when this run's renderer is the one that recorded them, and within a tolerance on another (0.5% of pixels over 24, mean at most 2.0 per colour channel). |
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

**Native Wayland through GLFW: deferred to spike R1, not rejected.** M2 ships X11 only (D2). R1's native-Wayland run passed on 2026-12-14 (median p95 3.33 ms per frame, 3.26 ms on the GPU), so the dual-backend build was M7 work; at the M7 close (2026-12-16) it moved to v1.1 (R-M7-1).
- AlmaLinux 8 AppStream has `wayland-devel` 1.21.0, `libxkbcommon-devel` 0.9.1 and `wayland-protocols-devel` 1.25. GLFW 3.5.1 bundles its protocol files and loads libdecor at runtime.
- **R1 tests fullscreen on GNOME 46** (the dev desktop). **The GNOME 50 check moved to M7's manual pre-release checks (D22), then to v1.1 at the M7 close (R-M7-1),** from a live image or VM: GNOME 50 keeps XWayland, so the X11 path stays usable. The VM only checks fullscreen behaviour; its GPU says nothing about performance. If native Wayland works on both, we ship GLFW with both backends (it tries Wayland first).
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

**`scripts/bench-render.sh` is the one script that opens a window on the owner's display** (M7): the release's render benchmark, fullscreen (ADR-001). It refuses with exit status 5 unless `KR_ALLOW_WINDOW=1`, which only the owner sets. `--offscreen WxH` runs it under `scripts/offscreen.sh` instead, which proves the script (llvmpipe's timings mean nothing), and `--self-test` checks its verdict on made-up reports and opens nothing.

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

### The player's files (rule P12, M6)

**The game's own files, and nothing else of the user's.** The owner's machine is a real desktop, and parallel task copies share its home directory.
- **Where:** the settings in `core::userConfigDir()/settings.cfg` and the profile in `core::userDataDir()/profile.sav`. On Linux those are `$XDG_CONFIG_HOME/kartrush` and `$XDG_DATA_HOME/kartrush`, by default `~/.config/kartrush` and `~/.local/share/kartrush`; on Windows both are `%APPDATA%\KartRush`, found through `SHGetKnownFolderPath` with wide paths.
- **How:** only through `core::writeFileAtomically`, which writes a new file beside the target, flushes it and renames it over the target. On Windows the rename retries a sharing violation (or a denied access) 10 times, 20 ms apart, for a virus scanner or an indexer holding the file (M0's deferral).
- **The profile is never lost to a bad write or a bad file** (M6 D21): it ends in an FNV-1a 64 checksum of every earlier byte; a save first copies the last good file to `profile.sav.bak`; a damaged profile is restored from that backup, or else renamed to the first free `profile.sav.corrupt` (`.corrupt.2`, …) and a fresh one started; a profile with a newer `version` is played in memory and never written over. Nothing deletes a player's file.
- **A settings file the game cannot read is never written over** (M7): `loadSettings` returns `SettingsLoad{settings, writable}`. A file that is there but cannot be read gives the default settings with `writable` false, and `App` then keeps every change in memory and never saves over it. A missing file is the first run, written as before.
- **Tests** never read or write the real user directories: the save tests take explicit paths under a temporary directory, and directory lookups use a fake `PathsEnv`, as `PathsTest` does.
- **Off-screen runs:** `test-offscreen.sh` wipes `.config/kartrush` and `.local/share/kartrush` under `scripts/offscreen.sh`'s private HOME before every run except the save pair's second, so every other run starts from the defaults.

### Network test safety (rule P11, M5)

**Tests talk to localhost only.** The owner's machine is on a real network, and parallel task copies share it.
- **The guard:** `net::setLoopbackOnly(true)` runs in a static initialiser of the test binary (`tests/net/LoopbackOnlyTest.cpp`), and nothing turns it off. After that, `UdpSocket` and `EnetTransport` refuse to bind outside 127.0.0.0/8 (0.0.0.0 included), to connect or send to such an address, and to broadcast; name resolution refuses any result outside it.
- **Test ports are ephemeral** (port 0, read back), so parallel runs never collide.
- **Production binaries never set the guard.** Their cross-process runs (`test-online.sh`) happen inside a container started with `--network none`.
- **Runs on the owner's machine** (the off-screen host smoke) bind 127.0.0.1 only (`--bind 127.0.0.1 --port 0`), never 0.0.0.0 or UDP 47830; a loopback bind also moves the host's discovery to 127.0.0.1 on an ephemeral port.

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
- **Amended on 2026-12-15:** shipped after all, as a bundle attached to each GitHub Release, because the owner wants Fedora (where Flatpak is the default way to get applications) covered. `build-release.sh` builds it in Flathub's builder image from the same tested binaries, so no Flathub infrastructure is needed, and the shared runtime is downloaded once per machine, not per application. A Flathub listing remains a later decision.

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
