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

**Status: milestones M0 (foundations) and M1 (the headless simulation and netcode skeleton, version 0.2.0) are complete. M2 (the first playable build, version 0.3.0) is built, and is complete when the owner's exit check passes: the frame budget on the dev laptop's real GPU, ⟨M2 exit⟩. M3 (combat, version 0.4.0) is built, and is complete when the owner's exit check passes: a full match against the idle karts, and the frame budget with combat, ⟨M3 exit⟩. M4 (bots, version 0.5.0) is built, and is complete when the owner's exit check passes: a full 3-minute match against 7 bots, with the soak metrics within budget, ⟨M4 exit⟩. M5 (online play, version 0.6.0) is complete: its automated gates pass, and by the owner's decision (2026-12-16) the per-milestone exit checks are replaced by one combined hands-on check after M6.** The game (`kartrush`) opens a window and plays a 3-minute combat match in Proving Grounds, with you and 7 bots at three difficulty levels: four weapons from loot boxes, wrecks, respawns, scores and a results screen, with a full HUD, particles and the first sound effects. It plays online too: host a match, join one by address or from the LAN, or play on the dedicated server (`kartrush-server`), with bots in the empty seats. It has no menus or music yet. It also runs five headless tools (`--handling-test`, `--sim-match`, `--bench-sim`, `--compare-images` and `--net-client`, a bot client for online tests).

## Install

Each [release](https://github.com/Chloy02/Kart-rush/releases) has these packages for 64-bit x86, with a `SHA256SUMS` file to check them against. The Linux packages need a desktop with OpenGL 3.3 (X11, or XWayland on Wayland). VER below is the version, such as 0.6.0.

| Package | For | How to install |
|---|---|---|
| `kart-rush_VER_amd64.deb` | Debian 10+, Ubuntu 20.04+, Linux Mint, Pop!_OS | `sudo apt install ./kart-rush_VER_amd64.deb` |
| `kart-rush-VER-1.x86_64.rpm` | Fedora, RHEL, AlmaLinux and Rocky Linux 8+ | `sudo dnf install ./kart-rush-VER-1.x86_64.rpm` |
| `kart-rush-VER-x86_64.flatpak` | any distribution with Flatpak | `flatpak install --user ./kart-rush-VER-x86_64.flatpak` (it fetches its runtime from Flathub), then start it from the menu or with `flatpak run io.github.kartrush.KartRush` |
| `kart-rush-VER-x86_64.AppImage` | any distribution with glibc 2.28 or newer | `chmod +x kart-rush-VER-x86_64.AppImage`, then run it. Without FUSE, add `--appimage-extract-and-run`. |
| `kart-rush-VER-linux-x86_64.tar.gz` | any distribution with glibc 2.28 or newer | unpack it and run `./kartrush`, or `./install.sh` to install it for your user with a menu entry (`./uninstall.sh` removes it) |
| `kart-rush-VER-windows-x86_64.zip` | Windows 10 and 11, 64-bit | unzip it and run `kartrush.exe` |

The `.deb`, `.rpm` and tarball also install `kartrush-server`, the dedicated server.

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
./scripts/test-offscreen.sh                # the game under a private Xvfb: boot, drive, combat, bots and play-again smokes, goldens, fullscreen, window guard
./scripts/test-gates.sh                    # self-test of the gates; run it after editing any check script
./scripts/build-linux.sh                   # AlmaLinux 8 container: portable release build (glibc ≤ 2.28) + tests
./scripts/build-windows.sh && ./scripts/test-windows.sh   # MinGW cross-build, then the tests under Wine
./scripts/build-release.sh                 # build-linux.sh and build-windows.sh + test-windows.sh, then every package in dist/:
                                           # AppImage, .deb, .rpm, Flatpak (needs docker run --privileged), tarball, Windows zip, SHA256SUMS
./scripts/build-release.sh linux           # only the Linux half (windows: only the Windows half), as the release workflow runs them
./scripts/test-packages.sh [IMAGE...]      # install and smoke-test the Linux packages in clean containers, e.g. ubuntu:24.04 fedora:41
./scripts/make-icons.sh                    # after editing packaging/icons/*.svg: the icon's PNG sizes and the Windows .ico
./build/dev/bin/kartrush --handling-test   # the handling numbers as JSON (pinned by tests/fixtures/handling-test.json)
./build/dev/bin/kartrush --sim-match --seconds 180   # headless match over the loopback transport: JSON stats
./build/dev/bin/kartrush --sim-match --combat --clients 8 --seconds 180 --fire-every 30   # the same with combat: the soak
./build/dev/bin/kartrush --sim-match --combat --bots 8 --bot-skill normal --seconds 180   # the bot soak (easy, normal or hard)
./build/dev/bin/kartrush --script FILE --telemetry FILE   # an automated play-test (run it through scripts/offscreen.sh)
./build/dev/bin/kartrush --compare-images A.png B.png [--region x,y,w,h] [--exact]   # compare two screenshots: JSON
./scripts/bench-sim.sh                     # the step-cost and bot-think gates: release build, pinned to a core; needs a quiet machine
./build/dev/bin/kartrush-server --lan      # the dedicated server on UDP 47831, answering LAN discovery (see Online play)
./build/dev/bin/kartrush --net-client 127.0.0.1   # a headless bot client: join a room, play one match, print JSON
./build/dev/bin/kartrush --net-client --host --bind 127.0.0.1 --port 0   # the same, hosting the room in-process
./scripts/test-online.sh                   # online play in the Wine container, no network: Linux server, Linux and Wine clients,
                                           # then a Linux host and a Wine client (--linux-only: no Windows build needed)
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
./run.sh                    # build if needed, then play a 3-minute match: you and 7 bots (normal) in Proving Grounds
./run.sh --bot-skill easy   # easier bots; --bot-skill hard for dangerous ones
./run.sh --scripted-karts   # M3's idle scripted karts instead of bots; --armed-karts makes them fire
./run.sh --fullscreen       # fullscreen
./run.sh --help             # every option
```

**Controls:**

| Action | Keyboard | Gamepad |
|---|---|---|
| Accelerate | W or Up | right trigger |
| Brake, then reverse | S or Down | left trigger |
| Steer | A and D, or Left and Right | left stick |
| Fire | Space | A or RB |
| Pause or resume | Esc or P | Start |
| Play again | Enter, on the results screen | none |
| Quit | Q, from the pause overlay or the results screen | none |
| Fullscreen on or off | F11, or Alt + Enter | none |
| Screenshot | F12 | none |

**The match:** a free-for-all of 3 minutes. Every wreck you cause scores a point.
- **Loot:** drive through one of the amber crystals to take a weapon. A crystal comes back 6 s after it is taken. You can't take one while you hold a weapon, even a spent one.
- **The weapons** (the HUD's bottom right shows yours and what it has left):
  - **Stinger:** one press starts a 6 s stream of 120 rounds at the nearest kart in sight within 30 m and 35° of straight ahead; it can't be stopped once started, and it hurts more close up.
  - **Tri-Rockets:** three rockets, one per press, that fly straight; a direct hit does 45 damage, and the blast 20 to karts nearby.
  - **Pocket Mines:** three mines, one per press, dropped behind you; a mine deals 100 damage to the first other kart that touches it, and lasts 30 s.
  - **Spike Ring:** one press gives 6 s of more speed and wider turns, and any kart you touch is wrecked.
- **Health and respawn:** every kart has 100 HP. A wrecked kart comes back after 3 s with a 2 s shield (the ring under it) that stops damage and rams. While you are wrecked, the camera follows the kart that wrecked you.
- **Scoring:** a fall out of the arena scores for whoever last hit or bumped you within 3 s; with nobody, it costs you a point (never below 0). Two karts that wreck each other in the same tick both score.
- **The end:** a winner banner, then the results, by score and then by fewer deaths. Press **Enter** to play again, or **Q** to quit.
- **The opponents** are 7 bots. They fetch crystals, chase the nearest enemy (you or another bot) and use every weapon.
  - **Normal** is the default. `--bot-skill easy` gives slower, less accurate bots that leave you alone while another bot is still in play; `--bot-skill hard` gives quick, accurate ones.
  - `--scripted-karts` brings back M3's scripted karts, which pick up weapons but never fire; `--armed-karts` makes them fire every 1.5 s.

**Also:**
- The pause overlay stops your input, not the match: the other karts keep driving, as they would online.
- The camera follows the way the kart faces. It does not swing round when you reverse.
- The HUD shows the FPS and the ping at the top right. "-- ms" means the ping has no sample yet.
- The camera does not collide with the arena (that is M6 work), so it can sit inside the bridge deck when you drive under the bridge.

**Game options** (the text is `--help`'s):

| Option | What it does |
|---|---|
| `--size WxH` | play in a window of W x H pixels (default: 80% of the monitor at 16:9) |
| `--fullscreen` | play fullscreen; F11 or Alt + Enter switch at any time |
| `--render-scale S` | draw the 3D scene at S times the window's resolution, 0.25 to 1.0 (default 1.0) |
| `--karts N` | you and N - 1 opponents, 1 to 8 (default 8) |
| `--bot-skill LEVEL` | the opponents' level: easy, normal or hard (default normal) |
| `--match-seconds N` | the match's length in seconds, 10 to 600 (default 180) |
| `--no-audio` | play without sound |
| `--no-vsync` | do not wait for the display's refresh, and set no frame-rate target |
| `--gl-debug` | log the OpenGL driver's debug messages |

**Testing options:**

| Option | What it does |
|---|---|
| `--fixed-step` | virtual time: one tick per frame, the server inline |
| `--frames N` | quit after N frames |
| `--seconds N` | quit after N seconds (N x 60 frames with `--fixed-step`); N may be a decimal |
| `--autodrive` | a scripted driver steers your kart |
| `--scripted-karts` | M3's idle scripted karts as the opponents, instead of bots |
| `--armed-karts` | scripted karts (as `--scripted-karts`) that tap fire every 90 ticks |
| `--script FILE` | run an automation script, one command to a line: `wait N`, `wait-synced N`, `press KEY`, `release KEY`, `tap KEY [N]`, `screenshot NAME`, `log TEXT`, `quit` |
| `--telemetry FILE` | write one JSON line per frame, then a summary line |
| `--screenshot-dir DIR` | where screenshots go (default: `screenshots/` in the data directory) |
| `--frame-report FILE` | write the frame times, the GPU times and the settings as JSON when the run ends |

The game opens a window, so agents and scripts run it only through `scripts/offscreen.sh`. A run started by an agent on a display that is not private exits with status 5. A run started by an agent, or on that private display, never makes a sound.

**Measuring the frame budget** (the M2 exit check: fullscreen, vsync off, AC power; the budget is p95 frame time and p95 GPU time of at most 13 ms at 1080p, ADR-001):

```sh
./build/dev/bin/kartrush --fullscreen --no-vsync --autodrive --seconds 25 --frame-report frames.json
```

M3's exit check runs the same command with `--armed-karts`, so the frames include combat. The report's `criterion` block says whether both p95 values pass. The first 3 s of a run are warm-up and are not counted. On a panel with more than 1080 rows, add `--render-scale S` with S = 1080 divided by the rows, so that the scene is 1080 rows high.

## Online play

Up to 8 karts play a match, and bots fill the empty seats. The game uses **UDP 47831**, and LAN discovery **UDP 47830**. Every player needs the same version of Kart Rush: another version is refused with a version mismatch.

```sh
./run.sh --host --name ALICE              # host a match from the game
./run.sh --join 192.168.1.20 --name BOB   # join the match at that address (ADDRESS:PORT for another port)
./run.sh --join                           # pick a match on the LAN
./build/dev/bin/kartrush-server --lan     # the dedicated server, which LAN players can find
```

- **Hosting:** `--host` runs the match on your machine and puts you in its lobby. You play with no lag, and the other players join over the network. A game host answers LAN discovery.
- **Joining:** `--join ADDRESS` joins a game host or a dedicated server. `--join` alone lists the matches on your LAN, with their players, arena and whether they need a password: pick one with Up and Down, and press **Enter**.
- **The lobby** shows the 8 seats, with each player's name and the bots. **R** readies you, and **Q** quits.
  - The host changes the settings: **1** the arena, **2** the length (120, 180 or 300 s), **3** bots on or off, **4** the bots' level, **5** the most players.
  - The countdown starts when the first player readies (3 s, or 10 s on a dedicated server), and ends at once when everyone is ready.
  - After the results, everyone is back in the lobby for the next match. A player who arrives during a match waits there for the next one. A player who leaves mid-match leaves an idle kart.
- **If the host leaves,** the match ends for everyone, with a message.

**Online options** (with `--host` or `--join`; the text is `--help`'s):

| Option | What it does |
|---|---|
| `--host` | host a match: R readies you in its lobby, 1 to 5 change its settings |
| `--join [ADDRESS[:PORT]]` | join the match at ADDRESS; without one, pick a match on the LAN |
| `--name NAME` | your name in the lobby, at most 16 characters (default PLAYER) |
| `--port N` | the port to host on, 0 for any free one, or to join (default 47831) |
| `--password P` | the match's password, at most 32 characters (default none) |
| `--bind ADDR` | the address to host on (default 0.0.0.0, every interface); with a loopback address such as 127.0.0.1, LAN discovery stays on this machine |

**The dedicated server, `kartrush-server`,** runs a room with no host: players join, ready up and play, and bots fill the empty seats. It opens no window and needs no GPU. It runs until Ctrl+C or SIGTERM, and logs to standard error, starting with `kartrush-server: listening on ADDRESS:PORT`. It exits with 0 after a clean stop, 2 for a usage error, 3 when the port cannot be bound, and 1 when the `--report` file cannot be written. Its options (`kartrush-server --help`):

| Option | What it does |
|---|---|
| `--port N` | the game's UDP port (default 47831) |
| `--bind ADDR` | the address to listen on (default 0.0.0.0: every interface) |
| `--arenas a,b` | the arenas, one per match in turn (default proving-grounds) |
| `--max-players N` | the most humans, 1 to 8 (default 8) |
| `--bots fill\|N\|off` | bots in the empty seats (default fill); 0 is off, and 1 to 8 fill too, for now |
| `--bot-skill L` | the bots' level: easy, normal or hard (default normal) |
| `--password P` | the password to join, at most 32 bytes; it crosses the network unencrypted |
| `--match-seconds N` | 10 to 600 (default 180) |
| `--countdown N` | seconds from the first ready to the start, 0 to 600 (default 10) |
| `--name NAME` | the server's name in the lobby and the LAN list: 1 to 24 printable ASCII bytes (default Kart Rush) |
| `--lan` | answer LAN discovery (off by default) |
| `--discovery-port N` | the LAN discovery port (default 47830) |
| `--seed N` | the first match's seed; each later match's is one more (default 1) |
| `--once` | stop once the first match is back in the lobby |
| `--report FILE` | write the report there, as JSON, when the server stops |

To run several matches on one machine, start several servers on different ports.

**Playing over the internet:**
- **Forward UDP 47831** on the host's router to the machine that hosts (a game host or `kartrush-server`), and allow it through that machine's firewall. The others join with `--join` and the router's public address. LAN discovery does not cross the internet, so they always join by address.
- **Behind carrier-grade NAT** (CGNAT, common on mobile and some home connections: the router's internet address is not your public one, or is in 100.64.0.0/10), forwarding cannot work, so you can't host from home. Either:
  - run `kartrush-server` on a VPS, a small rented server with a public IPv4 address, forward nothing, and everyone joins its address; or
  - join everyone to a VPN overlay such as [Tailscale](https://tailscale.com) (or ZeroTier), and join the host by its Tailscale address (100.x.y.z). Discovery does not cross Tailscale either.
- Kart Rush uses IPv4 only, with no UPnP and no NAT traversal.
- **Security:** traffic is unencrypted and the password crosses the network in clear, and a game host could cheat. For a fair match among strangers, use a dedicated server. See [SECURITY.md](SECURITY.md).

## Licence

Kart Rush is free software, released under the GNU General Public License, version 3 or (at your option) any later version. The full text is in [COPYING](COPYING).

- Documentation is licensed CC-BY-SA-4.0, and small configuration files CC0-1.0.
- The third-party code in `third_party/` keeps its own licence. [third_party/README.md](third_party/README.md) lists each library with its source, checksum and licence.
- Every file carries SPDX tags or is covered by [REUSE.toml](REUSE.toml). The licence texts are in [LICENSES/](LICENSES/), and `reuse lint` checks the whole tree.

## More

- [docs/README.md](docs/README.md): the design documents (research, architecture decisions, the v1 spec and the milestone plans).
- [CONTRIBUTING.md](CONTRIBUTING.md): how to propose a change.
- [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md), [SECURITY.md](SECURITY.md) and [CHANGELOG.md](CHANGELOG.md).
