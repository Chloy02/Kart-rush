# Spec: Kart Rush v1 (working title)

Status: **Approved** on 2026-10-26. The owner delegated the decisions ("go ahead… you are the owner… it's all going to be open source"). D10 changed to FOSS (ADR-007); the answers are in §11. · Date: 2026-10-26.

Architecture is fixed by [ADR-001 … ADR-006](../../decisions/). The values below come from the [shared-numbers table](../../README.md#shared-numbers).

This spec covers **what** v1 is, **in what order** it gets built, and **how we know it's done**. Each module in the capability map gets its own short spec and plan when its milestone starts.

## 1. Objective

**What:** an original 3D kart-battle arena game for **native Linux**, with Windows as a second target from day one.
- Up to 8 karts fight in 3-minute free-for-all matches.
- Weapons come from loot boxes.
- Bots fill empty seats.
- Online play on LAN, friend-hosted, or on a self-hosted server, with **server authority so every hit agrees for everyone**. That is the thing Smash Karts gets wrong ([teardown](../../research/01-smash-karts-teardown.md)).

**Who it's for:**
- PC players on Linux (and Windows) with keyboard or gamepad.
- Friends playing together.
- Solo players practising against bots.

**Done means:** the v1.0 success criteria in §9 all pass, on packages built by one command, the HillRush way ([baseline](../../research/00-hillrush-baseline.md)).

## 2. Decisions taken for v1 (veto any of them)

| # | Decision | Why |
|---|---|---|
| D1 | **PC only:** Linux x86-64 and Windows x64. Keyboard, mouse and gamepad. No mobile, touch or web. | It is the stated goal; touch and web would double the UI and the platform work |
| D2 | **8 players per match**; bots fill empty seats | Matches the original; keeps the budgets valid |
| D3 | **Online = LAN discovery + join by address + friend-hosted + self-hostable dedicated server.** No public matchmaking, accounts or cloud services. | Ships without running servers or storing personal data. Matchmaking can come later behind `net`. |
| D4 | **Hosting limits:** players behind carrier-grade NAT host through a VPS-run server or a VPN overlay (Tailscale), the same as HillRush | ENet has no NAT traversal (ADR-004). Your call: say so if that isn't acceptable. |
| D5 | **Mode:** free-for-all only in v1. Teams 4v4 and capture-the-flag in v1.1. | FFA exercises every system; teams add UI and rules without new technology |
| D6 | **Content:** 3 arenas, 8 weapons covering all 6 mechanisms (§3) | Enough variety to be a real game, small enough to finish and tune |
| D7 | **Progression is local and cosmetic-only.** XP and levels unlock kart colours, hats and wheels. No currencies to buy, no ads, no gacha. | The original's own "no pay-to-win" pillar, without its monetisation |
| D8 | **Art and audio as in HillRush:** procedural low-poly with vertex colours; audio synthesised at start-up; one embedded OFL font | No art pipeline needed; the binary stays small (ADR-001) |
| D9 | **"Kart Rush" is an internal codename.** The release name comes later, after a trademark search, and is defined once in CMake. | It collides with KartRider Rush+ |
| D10 | **Licence: GPL-3.0-or-later** for code; CC-BY-SA-4.0 for docs; REUSE-compliant; DCO sign-off; Corresponding Source shipped with every release ([ADR-007](../../decisions/ADR-007-licensing-and-foss-standards.md)) | The owner's decision: the project is FOSS |
| D11 | **Tests use doctest** (single header, MIT) instead of HillRush's 60-line framework | Name filters, subcases, CTest/JUnit output for CI. HillRush's framework stays as the fallback if you'd rather avoid a dependency. |
| D12 | **Team:** you plus AI agents; no dedicated artists | Underpins rejecting Godot (ADR-001) |

## 3. v1 game design (starting values live in data tables and are tuned later)

### Match rules

| Rule | Value |
|---|---|
| Format | Free-for-all, 8 seats, **180 s** |
| Scoring | A kill is **+1**. Dying in lava or the void with no attacker in the last 3 s is **−1** (never below 0). Otherwise the last attacker within 3 s gets the kill; a bump counts as an attack. |
| Health and respawn | 100 HP. Respawn **3 s** after death at a server-chosen spawn point. **2 s spawn shield**, not cancelled by attacking. |
| End of match | The winner's celebration plays, then the results screen. Ties are decided by fewer deaths, then a shared win. |
| Loot boxes | 10–16 fixed points per arena; **6 s respawn**; one weapon per box from a weighted rarity table. Not collected while you already hold a weapon. |
| Streaks | Original call-outs at 3, 5, 7 and 10 kills without dying, plus multi-kill banners. The names are ours, not Smash Karts'. |

### Weapons (8 in v1; one or more per mechanism from ADR-004)

| Weapon | Mechanism | Starting values |
|---|---|---|
| **Stinger** | Homing stream (machine gun) | 120 rounds over 6 s; 1 dmg per round at ≤ 10 m, falling to 0.5 at 30 m; 35° lock cone; can't be stopped once started |
| **Tri-Rockets** | Straight projectile | 3 rockets; 45 direct + 20 splash (radius 2.5 m); 35 m/s |
| **Boomer** | Lobbed, hold-to-charge | 4 shells; a direct hit kills; 45 splash (radius 4 m); range 8–30 m by charge |
| **Frost Blaster** | Straight projectile + status | 3 shots; 10 dmg + **freeze 2.5 s**; a frozen kart hit by anything shatters (kill) |
| **Pocket Mines** | Dropped trap | 3 mines; 100 dmg; despawn after 30 s; harmless to their owner |
| **Spike Ring** | Ramming buff | 6 s; kill on contact; +25% top speed, wider turns |
| **Overdrive** | Ramming buff + invulnerable | 5 s; immune to damage; kill on contact; +45% top speed |
| **Sentry** | Deployable | One turret for 10 s; homing rounds at the nearest enemy in line of sight within 25 m |

Deferred to v1.1: nuke, sticky timed bomb, decoy box, bullet bursts.

**Same-tick rules** (ADR-004):
- Trades kill both karts.
- Mutual rams: Spike vs Spike kills both; Overdrive vs Overdrive bounces, nobody dies; Overdrive beats Spike.
- A spawn shield or Overdrive beats any ram.

### Arenas (3 in v1; a fourth in v1.2)

| Arena | Purpose and layout |
|---|---|
| **Proving Grounds** | Practice and test arena: S1's ramps, ledge, bridge and walls, dressed up. Used by tests and the handling tool. Since v1.1 the handling field, kept byte-identical (D7), no longer the default |
| **Lava Isle** | Small symmetric island; central lava pit; ramps up to raised corners; for 4–8 players. **v1.1:** the default practice arena, with a basalt floor, a hazard band round the pit, a 4 × 4 m basalt spire in the pit and its own music |
| **Sky Docks** | Floating platforms with void edges, **jump pads** and one **teleporter pair**; for 4–8 players. **v1.1:** a figure-eight: two railed 12 m wharves join the north and east docks and the south and west ones, the pads cross the loops (north → west, south → east), a drivable 12 × 12 × 1 m mound replaces the hub's block, no cargo blocks, spawns ≥ 6.2 m from open edges, 16 boxes |
| **Lock Yard** (v1.2) | A drained canal lock yard, hazard-free and multi-level; for 4–8 players. As built: an 84 m square inside a 2 m wall; a 24 m keeper's deck 3 m high in the middle, sloped on all four sides and corners, with a 9 m gate tower as the landmark; four drained basins 21 m wide and 2.5 m deep between the deck and the walls, each with a full-width ramp at both ends; 16 boxes on three levels (4 on the deck, 8 in the corner yards, one in each basin); 8 spawns; no drops, no lava, nothing overhead; arena id 3 (protocol 6) |

v1.1 gives each arena its own palette, with one reserved hazard stripe for lava and lethal edges only. v1.1 deferred a hazard-free multi-level arena to v1.2 (its first attempt got its bots stuck on every seed); v1.2 built it as Lock Yard, above. In v1.2, Lava Isle's 4 outer-road boxes are in (16), and the bots on Lava Isle, Sky Docks and Lock Yard keep to their lane where there is no room to U-turn (ADR-006, "v1.2 as built").

### Karts and controls

- **Handling:** ADR-003's starting numbers; one handling preset for every cosmetic.
- **Keyboard:** W/↑ throttle, S/↓ brake then reverse, A/D or ←/→ steer, **Space** fire (hold to charge), Esc pause.
- **Gamepad:** left stick steers, RT throttle, LT brake/reverse, A or RB fire, Start pause.
- **Also (M2):** F11 or Alt + Enter toggles fullscreen, F12 takes a screenshot, and Q quits from the pause overlay. Fire is mapped since M3, and on the results screen Enter plays again and Q quits.
- **Menus (v1.1):** Enter, keypad Enter, Space, a left click (on release) or A select; Esc, Backspace, a right-click or B go back; the arrows, W A S D, the d-pad or the stick move; the mouse focuses an item only when it moves; lists wrap. The press that starts a match never fires in it, and a text field types Space. A reduced-motion setting stops the slides and the title's camera.
- **Camera:** low chase camera that doesn't swing round in reverse; on death it follows your killer.

### HUD and screens

**HUD** (as in the teardown):

| Where | What |
|---|---|
| Top left | Rank and mini leaderboard |
| Top centre | HP and timer |
| Top right | Ping and FPS |
| Bottom right | Weapon and ammo |
| Over karts | Name tags and health bars |
| Messages | Kill feed, streak banners |

**Screens:** title (since v1.1 over a live bot match: PLAY, ONLINE, GARAGE, SETTINGS, CREDITS, QUIT) · practice vs bots (PLAY's arena cards) · host · join (LAN list + by address) · lobby · match · results · garage (cosmetics) · settings (video: fullscreen, render scale, vsync; audio; controls, with keyboard rebinding since M6; online name) · credits.

**Practice runs through the same path as online play:** a local `MatchServer` thread and a predicted client over the loopback transport.

**Lobby settings for the host:** arena, match length (2, 3 or 5 min), bots on or off and their difficulty, max players.

### Audio

- Synthesised per-kart engines (8 positional voices).
- Weapon, explosion, pickup and UI sounds.
- A music loop.
- All mixed by our own mixer (ADR-001).

### Out of scope for v1

| Area | What's out |
|---|---|
| Platforms | Mobile, touch, web |
| Online services | Accounts, cloud saves, matchmaking, ranked, text or voice chat |
| Networking | NAT traversal, IPv6 |
| Content and tools | Mods, level editor, replay viewer (input logs exist for tests only) |
| Localisation | English only |
| Controls | Gamepad remapping comes later (not in v1.1); v1 shows the pad's bindings. **Keyboard remapping ships in v1** (M6, D26: the owner's M6 brief asked for it) |

## 4. Capability map and build order (netcode-first)

| Module id | Responsibility | Depends on |
|---|---|---|
| `core` | Vec3/Quat/Pose, deterministic maths, RNG, logging, XDG/Windows paths, embedded files | — |
| `sim-world` | Arena definitions → Jolt static world; sorted queries; entity-collision module | `core` |
| `sim-kart` | `KartState`, the phase-major integrator, `HandlingDef`, `--handling-test` | `sim-world` |
| `sim-match` | HP, the 6 weapon mechanisms, entity caps, loot boxes, scoring, respawn, tick-stamped events | `sim-kart` |
| `net-model` | Tick-tagged `InputCmd`, snapshot/delta encoding, `Wire`. Quantisation lives in `kr_sim` (every float that becomes sim state is computed there); this module only moves the integers | `sim-match` |
| `net-transport` | Transport interface; **loopback (with injected latency and loss)**; later ENet and LAN discovery | `core` |
| `net-server` | `MatchServer` on its own thread with a fixed clock; input buffers; time-dilation feedback; the bot hook | `net-model`, `net-transport` |
| `net-client` | Predicted client: history, restore and replay, smoothing, input echo | `net-model`, `net-transport` |
| `bots` | Recast navmesh → region graph; driving; combat; `BotSkillDef` | `sim-match` |
| `game-render` | ADR-001's render layer, procedural meshes, `Gl.cpp` | `core` + raylib |
| `game-audio` | Mixer and synths | `core` |
| `game-app` | App, screens, HUD, UI, input, camera, settings, save, automation, presentation ledger | all of the above |
| `server-app` | `kartrush-server` main, command line, the hostless room rule | `net-server`, `bots` |
| `release` | Packaging, licence manifest, gates, CI scripts | everything |

**Milestones.** Each one ends with something you can run or test. Prediction and rollback exist from M1 on, so multiplayer is never bolted on later.

| Milestone | Delivers | Check at the end |
|---|---|---|
| **M0 Foundations** (done 2026-11-04) | Repo, CMake presets, vendored deps (from S0), `core`, doctest, `check-all.sh`; Linux, MinGW and Wine pipelines green from day one | `check-all.sh` passes in both containers |
| **M1 Headless sim + netcode skeleton** (done 2026-11-24) | `sim-world`, `sim-kart` (from S1), `net-model`, the loopback transport, `net-server`, `net-client` | **8 scripted karts play through `MatchServer` and predicted clients over loopback with injected 150 ms latency and loss.** Determinism and rollback-with-quantisation tests pass; `--handling-test` output is pinned. **Step p95 ≤ 100 µs on S1's dense-deck scenario** (S1 measured 113 µs; M1 measured 82.9 µs). |
| **M2 First playable** (done 2026-11-26) | Window, arena and kart rendering, camera, input, minimal HUD; practice through the local server thread + loopback | **You drive around Proving Grounds;** R1's frame budget holds on your laptop (R1 passed on 2026-12-14: median p95 4.39 ms per frame and 3.75 ms on the GPU under XWayland; the exit check: replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16)) |
| **M3 Combat** (built 2026-12-08) | `sim-match`: HP, loot boxes, Stinger, Tri-Rockets, Pocket Mines, Spike Ring; respawn, scoring, 3-min FFA; event ledger; full HUD; particles; first sound effects | A full match against idle karts; event and confirmation tests (the exit check: replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16)) |
| **M4 Bots** (built 2026-12-14) | Navmesh, driving, combat, difficulty levels | **A full 3-minute FFA against 7 bots;** soak metrics within budget (the exit check: replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16)) |
| **M5 Online** (built 2026-12-15) | ENet transport, lobby, LAN discovery, `kartrush-server`, netem gate | **Linux host + Wine client + dedicated server play together** (`test-online.sh`, and the owner's exit check: replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16)); netem budgets pass (`net/NetemGateRealtimeTest`: on 2026-12-16 at load 1.7–3.2: case 150 down 119.8 / up 34.1 kbps, 0 visible jumps, 16 server wrecks shown 128 times on 8 clients with 0 false, show delay p95 13 ticks, delivery 0.970, replay p95 14; case 250 down 123.5 / up 35.2 kbps, 0 false wrecks, 0 resyncs, replay p95 19 (reported); test-online.sh: Linux, Wine and host digests all equal, 0 resyncs, room owner-thread violations 0) |
| **M6 Content and polish** (built 2026-12-16) | Boomer, Frost Blaster, Overdrive, Sentry; Lava Isle, Sky Docks; full audio and music; menus, garage, progression and save; settings, with keyboard rebinding (D26); protocol 4 | **All v1 content playable** (`check-all.sh`'s soaks on all 3 arenas with all 8 weapons used, and a smoke on each arena: check-all.sh --quick on 2026-12-16 (the local Linux and Wine container steps are left to GitHub CI): 11 of 12 steps pass, among them the dev and ASan/UBSan suites, warnings as errors, the off-screen runs with every golden and the menu, save and arena smokes; the soak step's only miss is Sky Docks' bot soak, reported, not gated (R-M6-6); the bot soaks on the new arenas: Lava Isle passes at 3 of 3 seeds (stuck 3.98/4.47/4.02 s, no environment deaths); Sky Docks is reported, not gated (ruling R-M6-6): stuck 5.50/4.32/4.33 s and no environment deaths, but loiter 16.45/24.25/13.70 s against 15, from a navmesh node that flickers at the bridge mouths, M7's first item); save tests (a missing, corrupt, truncated, old and newer profile, and the off-screen save pair). The owner's exit check: one combined hands-on check after M6, before any release, by the owner's decision (2026-12-16): optional, at the owner's convenience, and not yet done |
| **M7 Release** (built 2026-12-16) | Packages, licence manifest, every gate, real-GPU render benchmark, manual real-Windows check, release notes; the hardening from the M5 and M6 reviews; rails on Sky Docks' docks beside the bridges and the bots' slide | §9 passes, giving **v1.0** (version 1.0.0): check-all.sh --quick on 2026-12-16: all 12 steps pass (the dev and ASan/UBSan suites, warnings as errors, the soaks on all 3 arenas with Sky Docks' reported under R-M6-6, the off-screen runs and goldens, the maths, boundary, start-up-order and shader checks); the packages build and install on 9 of 9 images (test-packages.sh); GitHub CI builds Linux and Windows on every push; the sim bench on a quiet core: step p95 61.7 µs on the busiest typical row (≤ 100) and 78.0 µs at the entity cap (≤ 150); the worst client correction 1.83 ms (≤ 3); the render benchmark (`scripts/bench-render.sh`, the owner's run): not run for v1.0, by the owner's decision (2026-12-16); the last real-GPU measurement is R1's (2026-12-14, Iris Xe, 1920 × 1080 fullscreen: median p95 4.39 ms per frame and 3.75 ms on the GPU, against 13 ms), before M6's arenas; `scripts/bench-render.sh` measures the busiest arena for a later release; the manual real-Windows check: skipped for v1.0 by the owner's decision (2026-12-16); Windows is tested under Wine only. §9.4 on Sky Docks: its bot soak stays reported, not gated (R-M6-6): 4 of 10 seeds pass, and the misses are at most 5.68 s stuck against 5 and 16.0 s loiter against 15; the owner decides before the tag |
| **v1.1 Menus and arenas** (built 2026-12-17) | A live title (a silent bot match, an orbiting camera, your kart on a pedestal); modern menus with Space and mouse input and reduced motion; a palette per arena, Lava Isle's track and a final-minute track; Lava Isle as the default with its spire; Sky Docks as a figure-eight; protocol 5 | Version 1.1.0: on 2026-12-17: the full test suite passes (137 test programs), as do the format, licence and boundary checks, the off-screen runs with Proving Grounds' goldens exact, and the bot soaks' gate seeds on Lava Isle and Sky Docks (stuck at most 4.5 s, no environment deaths, all 8 weapons used); GitHub CI builds and tests Linux and Windows on push. Sky Docks' soak passes at 6 of 10 seeds and its gate seeds 1–3 (R-M6-6 lifted); Lava Isle's at 9 of 10; Proving Grounds byte-identical |
| **v1.2 What v1.1 left** (built 2026-12-17) | Lock Yard, the hazard-free multi-level arena (id 3); arena driving as an arena's opt-in with lane discipline (Lava Isle, Sky Docks, Lock Yard); Lava Isle's outer-road boxes; the v1.1 review's title and menu fixes; protocol 6 | Version 1.2.0: on 2026-12-17: the full test suite passes (140 test programs), as do the format, licence and boundary checks, the gate-script tests (142 cases), the off-screen runs with Proving Grounds' goldens exact, and the bot soaks' gate seeds on every arena (Lava Isle 2/3, Sky Docks 3/3, Lock Yard 2/3; R-M4-2 needs 2; no environment deaths); GitHub CI builds and tests Linux and Windows on push. Soak-10: Lava Isle 5, Sky Docks 7 and Lock Yard 7 of 10, every arena's gate seeds 1–3 passing (R-M4-2); over 40 seeds, Lava Isle 26 (23 before) and Sky Docks 24 (19 before); Proving Grounds byte-identical |

**Rough size:** about 8–14 working days of agent time across M0–M7. This is an estimate, not a commitment. Each milestone is reviewed before the next starts.

## 5. Tech stack

From ADR-001 to ADR-006:
- C++20, CMake ≥ 3.25 + Ninja.
- raylib 6.2 (GLFW, OpenGL 3.3).
- Jolt v5.6.0 (deterministic collision library).
- ENet master `5a9c537`.
- Recast/Detour master `9f4ce64`.
- doctest (D11; pinned and hashed in M0).

Every dependency is vendored in `third_party/`, listed in its manifest, and built offline.

## 6. Commands (they exist from M0; M2 added the game's options, M5 online play, M6 the title and `--practice`, and v1.1 Lava Isle as the default arena)

```sh
./run.sh                                   # build (RelWithDebInfo) and open the title menu; bootstraps pinned cmake/ninja
./run.sh --practice --arena sky-docks      # straight into practice, without the title (lava-isle, the default; lock-yard; proving-grounds)
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
cmake --preset asan && cmake --build --preset asan && ctest --preset asan   # ASan + UBSan
./scripts/check-all.sh                     # pre-merge gate: tests (the netem gate among them), maths/include checks, shaders,
                                           # Linux + MinGW container builds, Wine tests, online play (test-online.sh)
./scripts/build-all.sh                     # AppImage, .deb, tarball, Windows zip, SHA256SUMS
./build/dev/bin/kartrush --handling-test   # handling numbers as JSON
./build/dev/bin/kartrush --sim-match --combat --bots 8 --bot-skill normal --seconds 180   # headless bot soak (easy, normal or hard), JSON stats
                                           # (--arena lava-isle, sky-docks or lock-yard for another arena; --combat plays v1's rules)
./build/dev/bin/kartrush --script FILE --telemetry FILE       # automated play-tests (HillRush style)
./scripts/test-offscreen.sh                # the game under a private Xvfb: smoke runs and goldens (never on your display)
./build/dev/bin/kartrush --practice --fullscreen --no-vsync --autodrive --seconds 25 --render-scale S --frame-report FILE   # the frame budget
./build/dev/bin/kartrush-server --port 47831 --arenas lava-isle,sky-docks --bots fill   # the dedicated server; --lan for discovery
./run.sh --host                            # host a match from the game (UDP 47831; LAN discovery on UDP 47830)
./run.sh --join [ADDRESS[:PORT]]           # join by address, or with none pick a match on the LAN
./build/dev/bin/kartrush --net-client ADDRESS[:PORT]   # headless bot client: one match, JSON report (--host: host in-process)
./scripts/test-online.sh                   # Linux server + Linux and Wine clients, then Linux host + Wine client, no network
```

**The game's options** (M2 to M4, and M6's; `--help` has the exact text):
- `--practice` starts practice at once, without the title (M6, D24), and `--arena NAME` (`lava-isle`, the default since v1.1, `sky-docks`, `lock-yard` since v1.2, or `proving-grounds`) picks its arena. `--host` and `--join` skip the title too. Without them the game opens on the title menu, whose practice setup picks the arena, the opponents, their level and the length;
- `--size WxH`, `--fullscreen`, `--render-scale S` (0.25 to 1.0) and `--no-vsync`: the window and the renderer;
- `--karts N` (1 to 8): you and N − 1 opponents, which are bots at `--bot-skill easy|normal|hard` (default normal), or M3's scripted karts with `--scripted-karts`;
- `--match-seconds N` (10 to 600, default 180), `--no-audio` and `--armed-karts` (scripted karts that fire every 90 ticks; it implies `--scripted-karts`): M3's match;
- `--gl-debug`: log the OpenGL driver's debug messages;
- `--seconds N`, `--autodrive` and `--frame-report FILE`: the frame-budget run;
- `--frames N`, `--fixed-step`, `--script FILE`, `--telemetry FILE` and `--screenshot-dir DIR`: play-tests.

**Online** (M5; `--help` has the exact text):
- the game: `--host`, `--join [ADDRESS[:PORT]]`, `--name NAME` (at most 16), `--port N` (default 47831; 0 hosts on any free port), `--password P` (at most 32) and `--bind ADDR` (default 0.0.0.0). In the lobby R readies, and the host's 1 to 5 change the arena, the length, bots on or off, their level and the most players;
- the server: `kartrush-server [--port N] [--bind ADDR] [--arenas a,b] [--max-players N] [--bots fill|N|off] [--bot-skill L] [--password P] [--match-seconds N] [--countdown N] [--name NAME] [--lan] [--discovery-port N] [--seed N] [--once] [--report FILE]`. It exits 0 after a clean stop, 2 for a usage error, 3 when it cannot bind, and 1 when the report cannot be written. LAN discovery is off unless `--lan`.

## 7. Project structure

```
CMakeLists.txt  CMakePresets.json  run.sh  README.md  CHANGELOG.md  COPYING (GPL-3.0)
CONTRIBUTING.md  CODE_OF_CONDUCT.md  SECURITY.md  REUSE.toml  LICENSES/
.clang-format  .clang-tidy  .editorconfig  .gitignore
cmake/        toolchain-mingw-w64.cmake  EmbedFiles.cmake  Warnings.cmake  Checks.cmake
src/core/     no dependencies
src/sim/      world/, kart/, match/              (Jolt private to sim/*.cpp)
src/net/      model/, transport/, server/, client/  (ENet private to net/*.cpp)
src/bots/     (Recast private to bots/*.cpp)
src/game/     render/, audio/, ui/, screens/, app/  (raylib)
src/server/   kartrush-server main
tests/        mirrors src/ (doctest); fixtures/ holds recorded input logs
third_party/  raylib/ jolt/ enet/ recastnavigation/ doctest/ README.md (the manifest)
packaging/    linux/ (desktop file, AppStream metainfo), windows/ (rc, ico), Dockerfiles, wine-test/
scripts/      check-all.sh build-all.sh build-release.sh build-windows.sh test-*.sh
assets/fonts/ the one embedded font (OFL)
docs/         README.md, research/, decisions/, superpowers/specs/, superpowers/plans/
```

## 8. Code style and engineering standards

HillRush's style, made enforceable. **clang-format and clang-tidy** are pinned in the tools venv; formatting is checked in `check-all.sh`.

```cpp
namespace kr::sim {

// One kart's physical state. Plain data: copied for rollback, serialised for
// snapshots and hashing, so every field is fixed-width (ADR-002 rule 1).
struct KartState {
    Vec3 position;
    Quat orientation;
    Vec3 velocity;
    Vec3 angularVelocity;
    std::array<float, 4> suspension{};
    uint16_t boostTicks = 0;      // timers are integer ticks, never seconds
    uint8_t health = kMaxHealth;
    LifeState life = LifeState::Driving;
};

// Advances every kart one tick, phase by phase (ADR-003): no kart sees
// another kart's state from later in the same tick.
void stepKarts(World& world, std::span<KartState> karts, std::span<const InputCmd> inputs);

} // namespace kr::sim
```

| Topic | Rule |
|---|---|
| Naming | Types `PascalCase`; functions and variables `camelCase`; members `trailing_`; constants `kName`; files `PascalCase.cpp/.hpp`; namespace `kr::<layer>` |
| Size and comments | Files under about 700 lines, one job each. Comments say *why*. |
| Warnings | `-Wall -Wextra -Wshadow -Wno-missing-field-initializers`, with `-Werror` in CI and release builds |
| Builds | ASan + UBSan preset in `check-all.sh` |
| Version control | **Done by the owner alone.** Agents never run git or create git files; at the end of each task they report which files changed, so the owner can commit them. Recommended for the owner's commits and for contributors: Conventional Commits and DCO sign-off (ADR-007). |
| Versioning | SemVer and *Keep a Changelog*. The owner tags releases. |
| Linux integration | The XDG Base Directory spec for save and config; a freedesktop `.desktop` file and AppStream metainfo, validated with `appstreamcli` and `desktop-file-validate`; FHS paths in the `.deb` (`/usr/games`); reproducible builds (`SOURCE_DATE_EPOCH`) |

## 9. Testing strategy

**TDD** (red → green → refactor) for all `sim`, `net` and `bots` logic. A failing test comes before the code.

| Level | What | Where it runs |
|---|---|---|
| Unit | Maths, quantisation, encoding, rules, caps, ordering | `ctest`, both containers |
| Scenario | ADR-003's S1 scenarios, handling numbers, weapon behaviours, same-tick rules | `ctest` |
| Determinism | Same inputs → identical per-tick hash; recorded input logs in `tests/fixtures` | `ctest`; Linux-vs-Wine as a tracked metric |
| Rollback | Save → N ticks → restore → N ticks, with quantisation, equals continuing on | `ctest` |
| Net integration | Server + predicted clients over loopback with injected latency and loss (M1); real ENet sessions (M5) | `ctest` |
| Soak | Headless bot matches on every arena: stuck time, deaths by environment, kills per minute | `check-all.sh` |
| Network-condition | Real ENet sessions through a user-space impairment relay on 127.0.0.1 (M5, D16: it replaced netem in Docker, which needs root): 8 bot clients at 150 ± 20 ms with 2% loss, and at 250 ms | `ctest` (`net/NetemGateRealtimeTest`, real time) |
| Visual / play-test | Scripted sessions under Xvfb, with goldens (M2) and screenshots reviewed | `test-offscreen.sh` (a `check-all.sh` step), `test-online.sh`, automation |
| Performance | Sim benchmark (quiet machine) and render benchmark (real Iris Xe, run with you) | Dev laptop |
| Packages | 7-distro install/run; Wine; dedicated server in a minimal container | Containers |

### v1.0 success criteria (all must pass)

1. **Packages:** `build-all.sh` produces the AppImage, .deb, tarball and Windows zip with one `SHA256SUMS`.
   - The Linux packages pass on the 7-distro matrix.
   - The Windows exe passes the Wine gate.
   - A manual real-Windows check is recorded in the release notes.
2. **Performance:**
   - p95 frame time and p95 GPU time ≤ 13 ms at 1080p on the dev laptop, in the busiest arena with 8 karts.
   - Sim step ≤ 100 µs typical and ≤ 150 µs at the entity cap.
   - Worst-case correction ≤ 3 ms.
3. **Netcode:** under netem at 150 ± 20 ms with 2% loss, with 8 bot clients and a server:
   - confirmed events agree across every client;
   - ≤ 1 visible correction per 10 s;
   - ≤ 1% false wrecks;
   - bandwidth within ADR-004's budgets;
   - matches complete at 250 ms.
4. **Gameplay:**
   - A full 3-minute FFA against 7 bots completes on all 3 arenas.
   - No bot is stuck for more than 5 s.
   - All 8 weapons are used.
   - `--handling-test` matches `HandlingDef`.
5. **Correctness gates:** determinism, rollback with quantisation, the maths and include checks, shader validation and ASan/UBSan runs all pass.
6. **Cross-platform play:** a Linux host, a Windows (Wine) client and a dedicated server play one match together.
7. **Saves:** XP and unlocks survive restarts; a corrupted or old save is handled cleanly.

## 10. Boundaries

| | |
|---|---|
| **Always** | Put SPDX headers on every new file; keep `reuse lint` clean. Report the changed files at the end of every task. Write a failing test first for sim, net and bot logic. Run `check-all.sh` before a merge. Follow ADR-002's determinism rules. Keep the shared-numbers table and ADRs in step with the code. Pin and hash every dependency. Keep spike code out of the repo. |
| **Ask first** | Adding or upgrading a dependency. Changing a budget, threshold or ADR decision. Changing protocol or save compatibility. Anything that opens a window on your desktop or changes system settings (power profile). Deleting or skipping tests. Pushing to any remote. |
| **Never** | **Run any git command or create git files: version control is the owner's alone.** Add secrets to the tree. Edit vendored code in place (patches are recorded in the manifest). Use libm transcendental functions, pointer-keyed maps or unordered containers on sim outcome paths. Weaken a gate to get green. |

## 11. Answers (2026-10-26)

1. **Git: no.** Version control is done by the owner alone.
   - Agents never run git commands or create git files; they report which files changed.
   - An earlier `git init` was a mistake and was removed completely on 2026-10-26.
   - The spike code is kept as plain files in `spikes/` (reference only, not built).
   - `check-all.sh` is the gate. Any CI or forge setup is the owner's.
2. **Licence: open source.** GPL-3.0-or-later (ADR-007).
3. **No vetoes** on D1–D12. D10 is replaced as above.
