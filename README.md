<!--
SPDX-FileCopyrightText: 2026 Kart Rush contributors
SPDX-License-Identifier: CC-BY-SA-4.0
-->
# Kart Rush

Kart Rush (a working title) is a Linux-first, native 3D kart-battle arena game inspired by Smash Karts (it isn't affiliated with or endorsed by Smash Karts' makers), with Windows as a second target.

- Up to 8 karts fight in 3-minute free-for-all matches, with weapons from loot boxes.
- Bots fill the empty seats.
- Online play works on a LAN, friend-hosted, or on a self-hosted server. The server is authoritative, so every hit agrees for everyone.

It is written in C++20 on [raylib](https://www.raylib.com), [Jolt Physics](https://github.com/jrouwe/JoltPhysics), [ENet](https://github.com/lsalzman/enet) and [Recast/Detour](https://github.com/recastnavigation/recastnavigation). Every dependency is vendored in `third_party/` and builds offline.

**Status: version 1.2.0, from v1.2 (what v1.1 left). M0 to M7 built v1.0: the foundations (0.1.0), the headless simulation and netcode (0.2.0), the first playable build (0.3.0), combat (0.4.0), bots (0.5.0), online play (0.6.0), content and polish (0.7.0) and the release (1.0.0). v1.1 brought a live title and new menus that answer Space and the mouse, a look and music for each arena, Sky Docks as a figure-eight, Lava Isle's spire and Lava Isle as the default arena (protocol 5). v1.2 adds Lock Yard, a hazard-free arena on three levels, bots that drive on through lanes too narrow to turn in (on Lava Isle, Sky Docks and Lock Yard), Lava Isle's outer-road boxes and the fixes from v1.1's review of the menus, behind protocol 6 (1.1 and 1.2 don't play together). Its gate: on 2026-12-17: the full test suite passes (140 test programs), as do the format, licence and boundary checks, the gate-script tests (142 cases), the off-screen runs with Proving Grounds' goldens exact, and the bot soaks' gate seeds on every arena (Lava Isle 2/3, Sky Docks 3/3, Lock Yard 2/3; R-M4-2 needs 2; no environment deaths); GitHub CI builds and tests Linux and Windows on push. Known issue: bots still sometimes take 5–15 s to turn round in tight spots; the soaks pass at 5 (Lava Isle), 7 (Sky Docks) and 7 (Lock Yard) of 10 seeds, and every arena's gate seeds 1–3 pass.** The game (`kartrush`) opens on a live title, with bots fighting behind the menu: play, online play, a garage, settings and credits. Practice is a combat match (3 minutes by default) against up to 7 bots at three difficulty levels, on Lava Isle (the default), Sky Docks, Lock Yard or Proving Grounds (the handling field): eight weapons from loot boxes, wrecks, respawns, scores and a results screen, with a full HUD, particles, engine sounds, effects and five original music tracks. It plays online too: host a match, join one by address or from the LAN, or play on the dedicated server (`kartrush-server`), with bots in the empty seats. Matches earn XP, levels unlock cosmetics in the garage, and the settings (with keyboard rebinding) and the profile are saved. It also runs five headless tools (`--handling-test`, `--sim-match`, `--bench-sim`, `--compare-images` and `--net-client`, a bot client for online tests).

## Install

Each [release](https://github.com/Chloy02/Kart-rush/releases) has these packages for 64-bit x86, with a `SHA256SUMS` file to check them against. The Linux packages need a desktop with OpenGL 3.3 (X11, or XWayland on Wayland). VER below is the version, such as 1.0.0.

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
./scripts/test-offscreen.sh                # the game under a private Xvfb: boot, drive, combat, bots, play-again, menu, save and
                                           # arena smokes, goldens, fullscreen, window guard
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
./build/dev/bin/kartrush --sim-match --combat --clients 8 --seconds 180 --fire-every 30   # the same with v1's combat: the soak
./build/dev/bin/kartrush --sim-match --combat --bots 8 --bot-skill normal --seconds 180   # the bot soak (easy, normal or hard)
./build/dev/bin/kartrush --sim-match --combat --bots 8 --bot-skill normal --seconds 180 --arena lava-isle   # on another arena
KR_DUMP_AUDIO="$PWD/wav" ctest --preset dev -R game/MusicTest   # every effect, the engine loop and the music as WAVs in wav/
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
./run.sh                                # build if needed, then open the title menu
./run.sh --practice                     # straight into a 3-minute match: you and 7 bots (normal) on Lava Isle
./run.sh --practice --arena sky-docks   # the same on Sky Docks; lock-yard, or proving-grounds for the handling field
./run.sh --practice --bot-skill easy    # easier bots; --bot-skill hard for dangerous ones
./run.sh --practice --scripted-karts    # M3's idle scripted karts instead of bots; --armed-karts makes them fire
./run.sh --fullscreen                   # fullscreen
./run.sh --help                         # every option
```

**The title:** a practice match plays behind the menu, with your kart on a pedestal beside it. The menu is PLAY, ONLINE, GARAGE, SETTINGS, CREDITS and QUIT, with your name, level and XP at the top left and the controls' prompts at the bottom.
- **Select:** Enter, keypad Enter, Space, a click (on release) or the pad's A. **Back:** Esc, Backspace, a right-click or the pad's B. **Move:** the arrows, W A S D, the d-pad or the left stick; Left and Right change a choice. Pointing at an item with the mouse focuses it; clicking the left or right half of a choice steps it back or on. Lists wrap round.
- **PLAY:** pick an arena from its cards, 0 to 7 opponents, their level (easy, normal or hard) and the length (2, 3 or 5 minutes), then START. START has the focus, so Select twice from the title starts a match. The Space or A that starts it does not fire in the match until you let go.
- **ONLINE:** Host, Join (type an address and press Enter) and the LAN list (see [Online play](#online-play)).
- **Garage:** your kart on a turntable. Left and Right try each paint, helmet topper and set of wheels. One that your level has unlocked is worn and saved at once; a locked one shows the level it needs. Your seat's colour stays on the stripe and the helmet, so the others can still tell your kart.
- **Settings:** Video (fullscreen, render scale, vsync, reduced motion), Audio (master, effects and music volume), Controls and Name. A change takes effect at once and is saved. **Reduced motion** stops the menus' slides, the title's camera and the turning kart.
  - **Controls:** two keys for each action. Left and Right pick one of the two, Enter waits for the new key, and Esc cancels. Esc, F11 and F12 can only keep their own jobs (Esc may be one of Pause's keys). A key that another action had moves over, and that action takes the old key in its place. The gamepad's buttons are shown here, and can't be changed.
  - **Name:** press Enter on it, type your name (Space types a space, Backspace deletes) and press Enter again (Esc cancels): 1 to 16 characters, "Player" by default. The other players see it online; your own HUD still says YOU.
- **Credits:** the licences of the game, its font and its libraries.

**Controls** (the keyboard's are the defaults, which Settings > Controls changes):

| Action | Keyboard | Gamepad |
|---|---|---|
| Accelerate | W or Up | right trigger |
| Brake, then reverse | S or Down | left trigger |
| Steer | A and D, or Left and Right | left stick |
| Fire (hold, then let go, to lob the Boomer) | Space | A or RB |
| Pause or resume | Esc or P | Start |
| Play again | Enter, on the results screen | none |
| Leave the match | Q, from the pause overlay or the results screen: back to the title, or out of the game after `--practice` | none |
| Fullscreen on or off | F11, or Alt + Enter | none |
| Screenshot | F12 | none |

**The match:** a free-for-all, 3 minutes by default. Every wreck you cause scores a point.
- **Loot:** drive through one of the amber crystals to take a weapon. A crystal comes back 6 s after it is taken. You can't take one while you hold a weapon, even a spent one.
- **The weapons** (the HUD's bottom right shows yours and what it has left):
  - **Stinger:** one press starts a 6 s stream of 120 rounds at the nearest kart in sight within 30 m and 35° of straight ahead; it can't be stopped once started, and it hurts more close up.
  - **Tri-Rockets:** three rockets, one per press, that fly straight; a direct hit does 45 damage, and the blast 20 to karts nearby.
  - **Pocket Mines:** three mines, one per press, dropped behind you; a mine deals 100 damage to the first other kart that touches it, and lasts 30 s.
  - **Spike Ring:** one press gives 6 s of more speed and wider turns, and any kart you touch is wrecked.
  - **Boomer:** four shells. Hold fire to charge (the HUD shows how far) and let go to lob one 8 m to 30 m ahead; a full charge takes 1 s. A direct hit wrecks, and the blast does 45 damage within 4 m.
  - **Frost Blaster:** three shots, one per press, that fly straight. A hit does 10 damage and freezes the kart for 2.5 s: it can neither drive nor fire, and anything that hits it, even a bump, shatters it.
  - **Overdrive:** one press gives 5 s of 45% more top speed. No weapon or ram can hurt you, and any kart you touch is wrecked, unless it is in Overdrive too: then you just bounce.
  - **Sentry:** one press drops a turret behind you. For 10 s it shoots at the nearest enemy in sight within 25 m, 2 damage a round, 6 rounds a second.
- **The arenas:**
  - **Lava Isle** (the default): an island in a lava sea, with a lava pit in the middle round a basalt spire, and a raised plateau in each corner, up two ramps.
  - **Sky Docks:** a figure-eight floating over the void: a hub with a low mound, four docks joined to it by bridges, and two railed wharves joining the north dock to the east one and the south dock to the west one. The jump pads (the chevrons) throw you from the north dock to the west one and from the south dock to the east one, and the arches at the far ends of the west and east docks are a teleporter pair.
  - **Lock Yard:** a drained canal lock yard, walled all round, with nothing that kills: a deck in the middle with a gate tower on it, gently sloped down on every side, and four sunken lock basins round it, each with a ramp at both ends.
  - **Proving Grounds:** the handling field: ramps, a ledge, a bridge and walls, with open edges.
  - Lava and the edges that kill, and nothing else, wear the striped hazard band. In the last minute the music changes.
- **Health and respawn:** every kart has 100 HP. A wrecked kart comes back after 3 s with a 2 s shield (the ring under it) that stops damage and rams. While you are wrecked, the camera follows the kart that wrecked you.
- **Scoring:** a fall out of the arena, or into lava, scores for whoever last hit or bumped you within 3 s; with nobody, it costs you a point (never below 0). Two karts that wreck each other in the same tick both score.
- **The end:** a winner banner, then the results, by score and then by fewer deaths. Press **Enter** to play again, or **Q** to leave.
- **The opponents** are bots. They fetch crystals, chase the nearest enemy (you or another bot), use every weapon, keep clear of a kart in Overdrive and of a turret, and drive round lava and the void.
  - **Normal** is the default. Easy bots are slower, less accurate and leave you alone while another bot is still in play; hard ones are quick and accurate.
  - `--scripted-karts` brings back M3's scripted karts, which pick up weapons but never fire (they are made for Proving Grounds); `--armed-karts` makes them fire every 1.5 s.

**XP and levels:** each match, in practice or online, gives 20 XP for finishing, 10 for each kill (counting 20 at most) and 30 for a win (a shared win counts). Level L needs 50 × L × (L − 1) XP in all, up to level 20, and new looks unlock in the garage from level 2 to level 10.

**Your files:**
- The **settings** are in `~/.config/kartrush/settings.cfg`, and the **profile** (your XP, matches, kills, wins and look) in `~/.local/share/kartrush/profile.sav`; `XDG_CONFIG_HOME` and `XDG_DATA_HOME` move them. On Windows both are in `%APPDATA%\KartRush`.
- Both are plain text, `key = value`, and are written whole or not at all. A settings file the game cannot read is left as it is: the game starts from the defaults and saves no change over it. `--fullscreen`, `--no-vsync`, `--render-scale` and `--name` override the settings for one run, without changing the file.
- Each save keeps the previous good profile as `profile.sav.bak`. A damaged profile is replaced by that backup; with no good backup, it is moved to `profile.sav.corrupt` (or `.corrupt.2` and on, never over an older one) and you start afresh. A profile from a newer version of the game is played but never saved over.

**Also:**
- The pause overlay stops your input, not the match: the other karts keep driving, as they would online.
- The camera follows the way the kart faces. It does not swing round when you reverse.
- The HUD shows the FPS and the ping at the top right. "-- ms" means the ping has no sample yet.
- The camera does not collide with the arena (still to come), so it can sit inside the bridge deck when you drive under Proving Grounds' bridge.

**Game options** (the text is `--help`'s):

| Option | What it does |
|---|---|
| `--size WxH` | play in a window of W x H pixels (default: 80% of the monitor at 16:9) |
| `--fullscreen` | play fullscreen; F11 or Alt + Enter switch at any time |
| `--render-scale S` | draw the 3D scene at S times the window's resolution, 0.25 to 1.0 (default 1.0) |
| `--karts N` | you and N - 1 opponents, 1 to 8 (default 8) |
| `--bot-skill LEVEL` | the opponents' level: easy, normal or hard (default normal) |
| `--match-seconds N` | the match's length in seconds, 10 to 600 (default 180) |
| `--practice` | start practice at once, without the title |
| `--arena NAME` | practice on proving-grounds, lava-isle, sky-docks or lock-yard (default lava-isle) |
| `--no-audio` | play without sound |
| `--no-vsync` | do not wait for the display's refresh, and set no frame-rate target |
| `--gl-debug` | log the OpenGL driver's debug messages |

`--karts`, `--bot-skill`, `--match-seconds` and `--arena` set the match that `--practice` starts. From the title, the practice setup sets them instead.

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

**Measuring the frame budget** (fullscreen, vsync off, AC power; the budget is p95 frame time and p95 GPU time of at most 13 ms at 1080p, ADR-001):

```sh
./build/dev/bin/kartrush --practice --fullscreen --no-vsync --autodrive --seconds 25 --frame-report frames.json
```

With `--armed-karts` the frames include combat, and with `--arena sky-docks` the busiest arena (Lava Isle is the default). The report's `criterion` block says whether both p95 values pass. The first 3 s of a run are warm-up and are not counted. On a panel with more than 1080 rows, add `--render-scale S` with S = 1080 divided by the rows, so that the scene is 1080 rows high.

**The release's render benchmark** (for maintainers, at the real GPU, about 5 minutes hands-off): `KR_ALLOW_WINDOW=1 ./scripts/bench-render.sh` plays 3 practice matches of 90 s on Sky Docks, the busiest arena, with 8 karts, fullscreen with vsync off, and passes when the medians of both p95 values are at most 13 ms. Run it on AC power with the balanced power profile and nothing else running. Without `KR_ALLOW_WINDOW=1` it refuses to open a window.

## Online play

Up to 8 karts play a match, and bots fill the empty seats. The game uses **UDP 47831**, and LAN discovery **UDP 47830**. Every player needs the same version of Kart Rush: another version is refused with a version mismatch (1.2 and 1.1 don't play together).

```sh
./run.sh --host --name ALICE              # host a match from the game
./run.sh --join 192.168.1.20 --name BOB   # join the match at that address (ADDRESS:PORT for another port)
./run.sh --join                           # pick a match on the LAN
./build/dev/bin/kartrush-server --lan     # the dedicated server, which LAN players can find
```

- **From the title,** ONLINE's Host, Join and LAN list do what `--host`, `--join ADDRESS` and `--join` do. Your name is the one in Settings unless `--name` gives another, and the other players see your kart in its garage look.
- **Hosting:** `--host` runs the match on your machine and puts you in its lobby. You play with no lag, and the other players join over the network. A game host answers LAN discovery.
- **Joining:** `--join ADDRESS` joins a game host or a dedicated server. `--join` alone lists the matches on your LAN, with their players, arena and whether they need a password: pick one with Up and Down, and press **Enter**.
- **The lobby** shows the 8 seats, with each player's name and the bots. **R** readies you, and **Q** quits.
  - The host changes the settings: **1** the arena (Proving Grounds, Lava Isle, Sky Docks or Lock Yard), **2** the length (120, 180 or 300 s), **3** bots on or off, **4** the bots' level, **5** the most players.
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

**The dedicated server, `kartrush-server`,** runs a room with no host: players join, ready up and play, and bots fill the empty seats. It opens no window and needs no GPU. A match with no human left in it ends at once, and the server goes back to the lobby. It runs until Ctrl+C or SIGTERM, and logs to standard error, starting with `kartrush-server: listening on ADDRESS:PORT`. It exits with 0 after a clean stop, 2 for a usage error, 3 when the port cannot be bound, and 1 when the `--report` file cannot be written. Its options (`kartrush-server --help`):

| Option | What it does |
|---|---|
| `--port N` | the game's UDP port (default 47831) |
| `--bind ADDR` | the address to listen on (default 0.0.0.0: every interface) |
| `--arenas a,b` | the arenas, one per match in turn (default proving-grounds); the names are proving-grounds, lava-isle, sky-docks and lock-yard |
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
