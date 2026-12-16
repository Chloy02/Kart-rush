# Kart Rush (working title): design docs

An original 3D online kart-battle arena game in the style of Smash Karts. It is native on Linux first, with Windows later, and is built the same way as HillRush (`~/Documents/Hill_clim_racing`).

**Status (2026-12-16):**
- ADR-002 to ADR-006 are **accepted:** S0 passed, and S1 passed with one cost item carried into M1.
- ADR-004 and ADR-006 were **amended** on 2026-11-03/04 during M1 planning (bandwidth definitions, stable-link wording), and again at the M4 close (2026-12-14): ADR-006's "M4 as built" and ADR-004's "M4 bot values".
- ADR-004 and ADR-005 were **amended** at the M5 close (2026-12-16): ADR-004's "M5 online values" (a predicted wreck is shown once it is certain or confirmed, D14), and ADR-005's netem gate (a user-space relay instead of `tc` in a container), `test-online.sh`, the dedicated server as built and rule P11.
- ADR-001, ADR-004, ADR-005 and ADR-006 were **amended** at the M6 close (2026-12-16): ADR-001's mixer and instanced props as built (rule P3 now also allows the audio device's thread), ADR-004's "M6 content values" (protocol 4 and the v1 bandwidth), ADR-005's rule P12 (the player's files), and ADR-006's "M6 as built" (the new arenas' navigation, edge-aware driving and the new weapons' fire rules; off-mesh links cut to v1.1).
- ADR-001 is **Accepted** (2026-12-14): R1's real-GPU run passed on the Iris Xe at 1920 × 1080, fullscreen. The median p95 was 4.39 ms per frame and 3.75 ms on the GPU under XWayland, and 3.33 and 3.26 ms under native Wayland, against 13 ms. R1's off-screen checks passed in 2026-10.
- ADR-007 (licensing) is **accepted:** GPL-3.0-or-later.
- The v1 spec is **approved.**
- **M0 (foundations) is done** (2026-11-04): every task is integrated, and `./scripts/check-all.sh` passes all 12 steps.
- **M1 (headless sim and netcode skeleton) is done** (2026-11-24, version 0.2.0): `./scripts/check-all.sh` passes all 13 steps. The step-cost gate (`scripts/bench-sim.sh`) measured the dense-deck step at p95 82.9 µs against the 100 µs budget (S1: 113 µs), on a quiet machine on 2026-11-26. M2 changed no simulation code (`src/sim` and `src/core` are untouched), so this result also stands for v0.3.0.
- **M2 (first playable) is done** (2026-11-26, version 0.3.0): a window, the render layer, input, a chase camera, a minimal HUD and a pause overlay, with practice through the local server thread and loopback, you plus 7 scripted karts in Proving Grounds. `./scripts/check-all.sh` has 14 steps (the new one runs the game under a private Xvfb and compares goldens), and all 14 pass on the M2 tree (2026-11-26). The exit check, the frame budget on the dev laptop's real GPU, is the owner's run: replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16).
- **M3 (combat) is built** (2026-12-08, version 0.4.0): four weapons from loot boxes, HP, wrecks, respawn with a shield, scoring and 3-minute matches with a results screen; the full HUD in the Lilita One font, particles and the first sound effects; protocol 2. Practice is now a combat match. The combat gate (8 clients at 150 ± 20 ms with 2% loss) measured a down peak of 120.6 kbps against 256, with every client's confirmed wrecks, pickups and standings equal to the server's. The exit check, a full match against the idle karts and the frame budget with combat, is the owner's: replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16).
- **M4 (bots) is built** (2026-12-14, version 0.5.0): practice opponents are bots, at three levels (easy, normal by default, hard). They run on the match server as seat brains, navigate Proving Grounds on a Recast navmesh reduced to a 395-node next-hop graph, drive by pure pursuit, fetch loot and use all four weapons. Rule P10 keeps them out of the simulation. The 180 s bot soaks at seed 1 scored 10.17, 18.31 and 22.71 kills a minute (easy, normal, hard; the floor is 2.5), with the longest stuck run 4.50 s against 5 s and no deaths by environment. The bot net gate measured a down peak of 126.3 kbps against 256. The exit check, a full 3-minute match against 7 bots with the soak metrics within budget, is the owner's: replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16).
- **M5 (online play) is built** (2026-12-15, version 0.6.0): ENet online play behind the transport interface, the lobby, LAN discovery, hosting from the game (`--host`, `--join`), the dedicated server `kartrush-server`, and protocol 3. A predicted wreck is shown only once it is certain or the server confirms it (D14), which took M3's combat gate from 11 false wrecks in 75 (14.7%) to none, and rotation corrections are smoothed (D15). The netem gate (`net/NetemGateRealtimeTest`: 8 bot clients over real ENet through a user-space impairment relay) measured, on a loaded machine at 150 ± 20 ms with 2% loss, a down peak of 125.3 kbps against 256, 0 visible jumps and 0 shown false wrecks of 16 server wrecks; the final gate's figures are on 2026-12-16 at load 1.7–3.2: case 150 down 119.8 / up 34.1 kbps, 0 visible jumps, 16 server wrecks shown 128 times on 8 clients with 0 false, show delay p95 13 ticks, delivery 0.970, replay p95 14; case 250 down 123.5 / up 35.2 kbps, 0 false wrecks, 0 resyncs, replay p95 19 (reported); test-online.sh: Linux, Wine and host digests all equal, 0 resyncs, room owner-thread violations 0. `scripts/test-online.sh` plays a Linux server with Linux and Wine clients, and a Linux host with a Wine client, with every digest equal. The exit check, a Linux host, a Wine client and the dedicated server playing together, is the owner's: replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16).
- **M6 (content and polish) is built** (2026-12-16, version 0.7.0): two new arenas, Lava Isle (a lava pit and raised corners) and Sky Docks (void edges, two jump pads and a teleporter pair), with props on ADR-001's instanced path and a light and sky each; four new weapons, the Boomer, the Frost Blaster, Overdrive and the Sentry, so all 8 of v1's drop from the loot crystals; bots for both (a navmesh per arena with the hazards cut out, a lethal-ground map and edge-aware driving, and fire rules for the new weapons); our own mixer with 8 positional engine voices, the effects and 3 original music tracks; the title menu, practice setup, settings with keyboard rebinding, the garage and credits; XP, levels and a checksummed, backed-up save (rule P12); `--practice` and `--arena`; and protocol 4. The v1 gate (8 clients at 150 ± 20 ms with 2% loss, all 8 weapons from the boxes) measured a down peak of 123.2 kbps against 256 and an up peak of 36.3 kbps against 48. The bot soaks on the new arenas: Lava Isle passes at 3 of 3 seeds (stuck 3.98/4.47/4.02 s, no environment deaths); Sky Docks is reported, not gated (ruling R-M6-6): stuck 5.50/4.32/4.33 s and no environment deaths, but loiter 16.45/24.25/13.70 s against 15, from a navmesh node that flickers at the bridge mouths, M7's first item. The final `check-all.sh`: check-all.sh --quick on 2026-12-16 (the local Linux and Wine container steps are left to GitHub CI): 11 of 12 steps pass, among them the dev and ASan/UBSan suites, warnings as errors, the off-screen runs with every golden and the menu, save and arena smokes; the soak step's only miss is Sky Docks' bot soak, reported, not gated (R-M6-6). By the owner's decision (2026-12-16), the per-milestone exit checks of M2 to M6 are replaced by one combined hands-on check after M6, before any release: optional, at the owner's convenience, and not yet done.

## Research

| Doc | What it covers |
|---|---|
| [00 HillRush baseline](research/00-hillrush-baseline.md) | How HillRush is built, what carries over, what must change, and issues found in HillRush itself |
| [01 Smash Karts teardown](research/01-smash-karts-teardown.md) | Match rules, handling feel, the 12 weapons, about 20 arenas, progression, netcode (Photon PUN 2) and implications for us |
| [02 Tech evaluation](research/02-tech-evaluation.md) | raylib vs SDL3 vs Godot vs others; Jolt vs Bullet vs PhysX vs Box3D; transports; version pins (checked against primary sources) |
| [03 Kart physics, netcode and bots](research/03-kart-physics-netcode-and-bots.md) | What Rocket League, SuperTuxKart, Mario Kart Wii and Quantum Karts actually do, with sources |

## Specs

| Spec | Status |
|---|---|
| [Kart Rush v1](superpowers/specs/2026-10-26-kart-rush-v1-design.md): v1 scope, game design, capability map, milestones M0–M7, standards, success criteria | **Approved** 2026-10-26 |

## Plans

| Plan | Status |
|---|---|
| [M0: foundations](superpowers/plans/2026-10-26-m0-foundations.md): skeleton, core library, build pipelines, gates | **Done** 2026-11-04 |
| [M1: headless sim and netcode skeleton](superpowers/plans/2026-11-04-m1-sim-and-netcode.md): 29 tasks in 8 waves, loopback netcode with injected latency and loss | **Done** 2026-11-24 (adopted 2026-11-04, after three adversarial review cycles) |
| [M2: first playable](superpowers/plans/2026-11-24-m2-first-playable.md): 12 entries in waves S, A and B, then the close: a window, the render layer, input, camera, HUD, and practice through the local server thread | **Done** 2026-11-26 (adopted 2026-11-24, after one adversarial review cycle); exit check replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16) |
| [M3: combat](superpowers/plans/2026-11-26-m3-combat.md): 15 tasks in waves S, A and B, then the close (Task 14 deferred): weapons, loot, HP and respawn, scoring, the full HUD, particles, the first sound effects and protocol 2 | **Built** 2026-12-08 (adopted 2026-11-26, after one adversarial review cycle); exit check replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16) |
| [M4: bots](superpowers/plans/2026-12-09-m4-bots.md): 8 tasks in waves S, A, B and C, then the close: the navmesh and graph, driving, combat decisions, three difficulty levels, the bot soak, difficulty and net gates, and practice against bots | **Built** 2026-12-14 (adopted 2026-12-14, after one adversarial review cycle); exit check replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16) |
| [M5: online](superpowers/plans/2026-12-15-m5-online.md): 10 tasks in waves S, A and B, then the close, run beside M6: ENet behind the transport, the lobby and rooms, LAN discovery, `kartrush-server`, the online screens, the wreck hold and orientation smoothing, protocol 3, the netem gate on a user-space relay, and `test-online.sh` | **Built** 2026-12-15 (adopted 2026-12-15, after one adversarial review cycle); exit check replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16) |
| [M6: content and polish](superpowers/plans/2026-12-15-m6-content.md): 20 tasks in waves S, A, B and C, then the close, run beside M5, with the fix-ups FX1 and FX3–FX5: Lava Isle and Sky Docks with their props, lights and navmeshes, the Boomer, Frost Blaster, Overdrive and Sentry and their bots, our own mixer with engines and 3 original music tracks, the title and menus, settings with keyboard rebinding, the garage, XP and the save, and protocol 4 | **Built** 2026-12-16 (adopted 2026-12-15, after one review cycle, blockers only); exit check: the combined hands-on check, optional, at the owner's convenience, and not yet done |

## Decisions

| ADR | Decision | Status | Accepting it depends on |
|---|---|---|---|
| [001](decisions/ADR-001-language-framework-and-layering.md) | C++20 + raylib 6.2; HillRush layering plus a headless server; our own render layer and audio mixer | Accepted (2026-12-14) | R1 real-GPU run passed: 4.39 ms per frame, 3.75 ms GPU p95, under XWayland (off-screen passed) |
| [002](decisions/ADR-002-physics-engine.md) | Jolt 5.6.0 as a deterministic **collision library** (no dynamic bodies); determinism rules with build checks | **Accepted** | S0 ✓ |
| [003](decisions/ADR-003-kart-vehicle-model.md) | Karts on our own phase-major arcade integrator; scripted bumps and cosmetic wrecks | **Accepted** | S1 ✓; M1 ✓ (dense-deck step p95 82.9 µs against 100) |
| [004](decisions/ADR-004-multiplayer-model.md) | Server-authoritative; clients predict everything and roll back; tick-tagged inputs; quantisation on both sides | **Accepted** | S1 ✓; budgets tested in M1, M3, M4, M5 (the netem gate on real ENet) and M6 (the v1 gate, all 8 weapons) |
| [005](decisions/ADR-005-build-packaging-and-platforms.md) | HillRush's pipeline plus a dedicated server, real gates, a licence manifest, CI | **Accepted** | S0 ✓ |
| [006](decisions/ADR-006-bots-and-navigation.md) | Server-only bots; Recast navmesh → capped next-hop graph; 200 ms planning horizon | **Accepted** | S0 ✓; built in M4 (2026-12-14); the new arenas and weapons in M6 (2026-12-16) |
| [007](decisions/ADR-007-licensing-and-foss-standards.md) | GPL-3.0-or-later; REUSE/SPDX; DCO; Corresponding Source with every release | **Accepted** | Owner decision |

**Review history:** one adversarial review cycle on 2026-10-26.
- Two independent reviewers produced 45 findings: 18 major, 27 minor, **0 blockers**.
- Every finding was fixed in the ADRs, except two documented limitations:
  - XWayland is blurry at fractional scaling on GNOME 46 (a v1 limitation);
  - players behind carrier-grade NAT can't host. **This is the owner's call:** is a VPS-hosted server or a VPN overlay an acceptable answer?
- **The revised text has not been reviewed again.** The spikes below are the proposed next round of doubt, because they test what paper review can't.

## Spikes that gate acceptance

These are throwaway prototypes; none of their code is kept. They test the claims that paper review can't settle.

| Spike | What it proves | Passes when |
|---|---|---|
| **S0: toolchain** (**PASSED 2026-10-26**) | Jolt, Recast/Detour, ENet master and raylib's 3D path build, and their tests pass, in the AlmaLinux 8 and MinGW cross containers | All four build and pass in both containers; the maths gate holds on Jolt; the host tools (ninja, glslangValidator, netem in Docker) are present |
| **S1: kart physics** (correctness **PASSED**; cost passed except dense-deck step p95 113 µs vs 100, re-measured in M1 at 82.9 µs; 2026-10-26) | The integrator gives solid pushes and handling, rolls back exactly and fits the budget | ADR-003's scenarios pass (including ledge push, wall pin and 8-kart pile-up); rollback equivalence with quantisation; step ≤ 100 µs typical and ≤ 150 µs at the entity cap |
| **R1: rendering** (off-screen build and checks **PASSED** 2026-10-26; real-GPU run **PASSED** 2026-12-14, with the owner: 4.39 ms per frame and 3.75 ms GPU p95 under XWayland; 3.33 and 3.26 ms under native Wayland) | The hardware floor is reachable with raylib | ≤ 13 ms per frame at 1080p on the dev laptop; fullscreen works under XWayland and native Wayland on GNOME 46. **Run together with the owner** (it takes over the desktop). M2 ships X11 only (XWayland on GNOME), so native Wayland becomes M7 work if its run passes, and the GNOME 50 fullscreen check moved to M7's manual pre-release checks (ADR-001, ADR-005). |

## Shared numbers

**This table is the source of truth.** If a value changes, change it here and in every ADR that uses it.

| Quantity | Value | Used in |
|---|---|---|
| Simulation tick | 60 Hz | 002, 003, 004 |
| Snapshot rate / input relay | 30 Hz snapshots on even ticks; input relay on odd ticks | 004 |
| Client input buffer target | 1–3 ticks; time dilation ±5% | 004 |
| Rollback history | 64 ticks | 004 |
| RTT targets | Good ≤ 150 ms, playable ≤ 250 ms | 004, 006 |
| Projectile wind-up | 6 ticks (100 ms); fully hides pop-in up to about 75–100 ms RTT | 004 |
| Bot planning horizon | 12 ticks (200 ms); no bot mispredictions on a stable link up to about 150 ms RTT (asserted at 120 ms); with jitter and loss, a measured rate | 004, 006 |
| Entity cap | 64 live entities. Per owner ≤ 4 projectiles, ≤ 3 traps, ≤ 1 deployable; the oldest is evicted. Bullets and the machine gun are hitscan, not entities. | 002, 004 |
| Sim step budget | ≤ 100 µs typical (8 karts + 20 entities), ≤ 150 µs at the entity cap; one thread on the i7-1185G7 | 003, 004, 005 |
| Worst-case correction | ≤ 3 ms (19 replayed ticks × 150 µs at 250 ms RTT) | 003, 004, 005 |
| Correction quality (provisional) | ≤ 1 visible correction (> 0.5 m) per 10 s at 150 ms RTT; ≤ 1% false wrecks; Windows ≤ 1.5× Linux correction rate | 002, 004, 005 |
| Bandwidth per client | ≤ 256 kbps down in the worst 1 s window of real traffic (gated at one projectile per 15 ticks per seat); ≤ 384 kbps down in the synthetic every-tick worst case; ≤ 48 kbps up (worst case); every packet ≤ 1,360 B. Wire bytes include 40 B per packet. | 004, 005 |
| Frame budget | p95 frame time and p95 GPU time ≤ 13 ms at 1080p on the dev laptop (headroom for the 80-EU Iris Xe floor); plus the ≤ 3 ms worst-case correction, that fits in 16.7 ms | 001, 004, 005 |
| Ports | UDP 47830 (LAN discovery), 47831 (game) | 004, 005 |
| Pins | raylib 6.2 · Jolt v5.6.0 · ENet `5a9c537` · Recast/Detour `9f4ce64` | 002, 005, 006 |
| Hardware | Dev: i7-1185G7 (4 cores / 8 threads, 96-EU Iris Xe). Floor: i5-1135G7 class (80 EU), dual-channel memory. | 001, 003, 004, 005 |
