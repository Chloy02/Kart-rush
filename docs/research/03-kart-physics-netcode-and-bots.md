# Kart physics, netcode and bots: what shipped games do

**Date:** 2026-10-23.

**Sources:**
- Primary sources wherever possible: GDC slide PDFs, the source of shipped and open-source games (SuperTuxKart, Kinoko's Mario Kart Wii reimplementation, RocketSim), and engine and library docs and headers.
- Overwatch figures come from secondary write-ups; the talk's transcript was unreachable.

**Labels:**
- **UNVERIFIED** means a secondary source only.
- **(suggested)** marks our own starting numbers, to be measured and tuned.

Abbreviations: RL = Rocket League, STK = SuperTuxKart, MKW = Mario Kart Wii.

## Part 1: Arcade kart physics

### What shipped games actually use

| Game | Approach | Evidence |
|---|---|---|
| **Rocket League** | Bullet at a fixed **120 Hz**. Chassis with suspension and wheels, deliberately simplified: no transmission (a force/acceleration curve instead), constant mass, almost no longitudinal friction. Simplified lateral friction: `ratio = side/(side+forward)`, `slideFriction = curve(ratio)`. Stay-upright forces. Physics presets kept separate from visuals. | [GDC 2018 slides](https://media.gdcvault.com/gdc2018/presentations/Cone_Jared_It_Is_Rocket.pdf), [RocketSim](https://github.com/ZealanL/RocketSim) (reverse-engineered) |
| **SuperTuxKart** | Bullet at 120 Hz. `btKart` is a modified raycast vehicle. Arcade stabilisers: speed-proportional downforce, pull-to-ground, smooth-flying torque, damped roll and pitch. Kart-vs-kart uses a **scripted** side push. **Explosions remove the kart from the physics world** and animate it directly. | [stk-code](https://github.com/supertuxkart/stk-code): `btKart.cpp`, `stk_config.xml`, `kart_characteristics.xml`, `abstract_kart_animation.hpp` |
| **Mario Kart Wii** (Kinoko) | **Fully custom** kart dynamics. Sphere hitboxes tested against triangle collision. Drift and mini-turbo are an integer state machine. **Bit-deterministic** (it aims for perfectly accurate ghost replays). | [Kinoko](https://github.com/vabold/Kinoko): `KartMove.cc`, `KartDynamics.hh` |
| **Photon Quantum Karts** | "Broadphase queries for wheels and collisions", custom friction and drift, fixed-point maths, deterministic rollback, 12 karts | [Photon docs](https://doc.photonengine.com/quantum/v3/game-samples/karts) |
| **Unity Karting Microgame** | Rigid body with WheelColliders for grounding, but velocity is set *directly*. A drift lowers grip from 0.95 to 0.4. In the air, the kart slerps toward the ground normal. | `ArcadeKart.cs` |
| **Sphere tutorials** | One rolling ball; the visual kart follows it; drift is cosmetic | Mix and Jam, Kenney, KidsCanCode |
| Mario Kart 8, CTR Nitro-Fueled | UNVERIFIED (nothing public) | |

**What these share:** every serious arcade racer either writes its own kart dynamics or wraps the physics engine in so many arcade forces and scripted interactions that the engine only resolves contacts.

### The four approaches, compared for this game

| | (a) Rigid body + raycast suspension | (b) Sphere | (c) Full wheeled vehicle (Jolt / PhysX) | (d) Own integrator; physics engine for queries only |
|---|---|---|---|---|
| Drift | Lateral-friction curve; partly emergent | Visual only | Emerges from tyre slip curves; hard to make forgiving | Explicit and designed |
| Ramps and air | Natural; needs self-righting | Rolls off lips | Flips easily | Designed ("magnetic" landings) |
| Kart-vs-kart | Solver contacts, plus scripted bumps (RL, STK) | Bumper-ball feel | Heavy, rolls | Own pairwise resolution plus a scripted bump |
| Explosions | Chaotic (STK scripts them instead) | Faked | Chaotic | Scripted knockback: deterministic and tunable |
| Re-simulation cost | Restore and step the engine world | Engine world | Highest (engine, gears, differential state) | **memcpy of plain structs** |
| Determinism | Jolt: same binary, or cross-platform at about 8% cost | Same as (a) | Same as (a), with much more state | **Fully ours** |
| Effort | Medium, plus heavy stabiliser tuning | Low | High tuning | Highest up-front, simplest to tune and test |

**Recommendation: (d), using (a)'s suspension model.** Fallback: (a). Rejected: (b) and (c). Reasons:

1. **Netcode.**
   - Clients re-simulate about 11 ticks per correction (at 150 ms round-trip time (RTT), 60 Hz, 30 snapshots/s), so about 330 extra ticks per second.
   - With plain structs, a restore is a copy and the cost is predictable.
   - Jolt's `RestoreState` does not survive body add/remove. Its contact cache also changes results unless it is saved too.
2. **Determinism and tests.** `step(state, inputs) → state` is a pure function, which is exactly what HillRush's headless test style wants.
3. **Shipped evidence.** MKW and Quantum Karts are (d). Even the (a)-style games (RL, STK) script their bumps and explosions.

### Tuning values from shipped games (starting points)

**Speed and steering**
- STK: top speed 25 m/s, 350 kg, turn radius by speed `0:2 10:7.5 25:15 45:30` (m at m/s), 0.17–0.28 s to full steer.

**Suspension**
- STK: stiffness 280, rest 0.3 m, travel 0.29 m.
- Jolt sample: 1.5 Hz, damping 0.5, max roll 60°, max steer 30°.
- Rule: at least 5 simulation steps per spring cycle.

**Stabilisers**
- STK: downforce factor 5, pull-to-ground 2, kart-wall friction **0** plus a push-away impulse (160).
- A pitch/roll limit (Jolt's `mMaxPitchRollAngle`).

**Kart-vs-kart**
- STK: side impulse 3000 over 0.1 s, scaled by the speed ratio clamped to [0.8, 1.25]. Speed-dependent restitution `0:1.0 5:1.0 20:0.2`, so fast hits don't launch karts.
- RL: bump velocity grows with speed, with a 0.25 s cooldown.

**Explosions**
- STK: a ballistic arc landing after 1.5 s, radius 6 m, half effect for indirect hits, 7 s invulnerability.
- (suggested) For 3-minute matches: 0.6–1.0 s airtime and 1–2 s invulnerability.

**Drift** (not a mechanic Smash Karts has; useful only if we add one)
- Entry above about 0.55× base speed (MKW) or 10 m/s (STK).
- The hop is visual only.
- Charge counted in **integer ticks** (MKW: mini-turbo at 270 units, +2/+5 per frame).
- Boosts combine by **max, not sum**.

**Boost pads** (STK "zipper")
- +4.5 m/s, capped at +15 m/s, for 3.5 s with a 1 s fade.

### Arcade cheats to treat as real features

All sourced above:
- Stay-upright (self-righting) torque.
- Speed-proportional downforce.
- Pull-to-ground when barely airborne.
- A pitch/roll limit.
- Constant mass, an acceleration curve and no gearbox.
- Physics presets decoupled from visuals.

## Part 2: Netcode for 4–8 player vehicle combat

### What real games do

| Game | Model | Key facts |
|---|---|---|
| **Rocket League** | **Server-authoritative; the client predicts everything** | "100% server authoritative", "Input delay is not an option". Inputs are buffered on the server, with up to 10 frames of input history per packet. On correction the client reverts every physics actor and replays. **No server-side lag compensation.** Time dilation keeps the server's input buffer small (about 25–50 ms). The input buffer also blocks speed and jitter cheats. ([slides](https://media.gdcvault.com/gdc2018/presentations/Cone_Jared_It_Is_Rocket.pdf), [Cone on Reddit](https://old.reddit.com/r/RocketLeague/comments/8m1aed/netcode_lag_explained_with_lots_of_examples/dzkgnam?context=3)) |
| **SuperTuxKart** | **Server-authoritative; clients predict all karts with rewind and replay** | The server never rewinds. Input events are forwarded to all clients immediately. Full state 10 times/s. 28 B per body (3 floats position, 32-bit compressed quaternion, half-float velocities). **Values are rounded identically on both sides.** Projectiles are predicted and deleted if never confirmed. Playable at 300 ms. ([NETWORKING.md](https://github.com/supertuxkart/stk-code/blob/master/NETWORKING.md)) |
| Overwatch (UNVERIFIED) | Predicts the player's own movement, abilities and projectiles | Client ahead by RTT/2 plus a frame; time dilation; favour-the-shooter rewind capped at about 220 ms |
| Source engine | Interpolates remote players about 100 ms in the past; lag-compensated hitscan | Tick 66, about 20 updates/s, 1 s of rewind history ([Valve](https://web.archive.org/web/2023id_/https://developer.valvesoftware.com/wiki/Source_Multiplayer_Networking)) |
| Mario Kart Wii | Peer-to-peer broadcast of each player's own kart | About 7 KB/s each way ([wiki](https://mkwiiki.org/wiki/Network_Protocol)) |
| **Smash Karts** | **Photon PUN 2**: clients own their objects, Photon Cloud relays | PUN defaults: SendRate 20, SerializationRate 10. Photon calls PUN 2 maintenance-only and recommends server-side code for fast games. Ships client anti-cheat and an obfuscator. |

### Models compared

| | (a) Predict own kart, interpolate remotes | **(b) Predict everything (RL / STK)** | (c) Lockstep / GGPO rollback | (d) Client-authoritative per kart |
|---|---|---|---|---|
| Kart-vs-kart bumps | Local kart (present) hits remote karts (past): **two timelines** | All karts in one timeline; corrected by rollback | Consistent | Asymmetric, doubled |
| Hitscan | Server rewind; hit-behind-cover | Test at the server tick; forgiving volumes | Exact | Spoofable |
| Projectiles | Spawn predicted, then fast-forwarded | Same tick on client and server; observers mitigated by a wind-up | Exact | Divergent |
| Client CPU | Low | Medium (world replay) | High (replay on every remote input change) | Low |
| Cheating | Strong | **Strong**, plus the input buffer blocks speed and jitter cheats | Weak without a simulating server | Weak |
| Bit-exact determinism | No | No (high determinism reduces corrections) | **Yes, across platforms** | No |

**Recommendation: (b).** (a) is kept only as a degraded mode for distant karts on weak machines; (c) and (d) are rejected.

### Recommended numbers (suggested, anchored to the sources)

| Item | Value | Anchor |
|---|---|---|
| Simulation tick | **60 Hz**; 120 Hz only if bumps feel inconsistent | RL and STK 120 Hz; Jolt stable at 60 Hz |
| Inputs | Every tick, unreliable, carrying all unacknowledged inputs (≤10–12 ticks) | RL, Overwatch |
| Snapshots | **30 Hz**, delta-compressed against the last acknowledged baseline, quantised identically on both sides, **plus other players' and bots' inputs the server already holds** | Gaffer, STK |
| Server input buffer | Adaptive, 1–3 ticks. Client time dilation of a few %. Starved: repeat the last input. Overflow: consume 2 inputs per tick. | RL |
| Rollback history | ≥32 ticks, preferably 64 (about 1 s) | Valve keeps 1 s |
| Visual error smoothing | Snap above 2 m; decay below that; ignore under 0.1 m | Gaffer, STK |
| Supported RTT | Good ≤150 ms; playable ≤250 ms | STK 300 ms; Overwatch about 220 ms |
| Bandwidth per client | **About 70–180 kbps down, about 30 kbps up**. Worst-case snapshot about 760 B, under ENet's 1392 B MTU. | Our own estimate (33 B per kart quantised) |
| Replay CPU | About 330 extra ticks per second at 150 ms RTT | Measure on the minimum-spec machine |

### Weapons under model (b)

| Weapon | How it works |
|---|---|
| **Machine gun (hitscan or homing)** | Resolved at the tick the server processes the input, with forgiving volumes and auto-aim. Optional bounded shooter claim, capped at about 200–250 ms. |
| **Rockets and bombs** | Spawned at the same tick on client and server: the shooter's input arrives early, because clients run ahead. Observers would see them pop in mid-flight (about 4–8 m), so give weapons a **deterministic wind-up of about 100 ms**: the forwarded fire input then reaches everyone before the spawn tick ([Streeting](https://www.stevestreeting.com/2024/12/12/unreal-network-prediction-for-projectiles/)). |
| **Homing** | The target locks at the fire tick on the server; the missile steers with a turn-rate limit. |
| **Mines** | Spawned at the tick; triggers are decided in the simulation. |
| **Irreversible outcomes** (kill, score) | Shown only once the server confirms them ([Gambetta](https://www.gabrielgambetta.com/client-side-prediction-server-reconciliation.html)) |

### ENet gotchas (from its headers)

- **MTU is 1392.** Oversized *unreliable* packets are fragmented **reliably** unless they carry `ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT`. Keep snapshots under the MTU.
- **The throttle drops unreliable packets as RTT rises.** Tune it with `enet_peer_throttle_configure`, or snapshots vanish under lag.
- **Use separate channels** for inputs, snapshots and reliable events.

### Tests that make (b) safe

1. **Determinism hash:** replaying the same inputs gives the same hash per tick.
2. **Rollback equivalence:** save, step N, restore, step N again; the states must be identical.
3. **Bad-network soak** with Linux `netem` (STK's recommendation).
4. **Headless bots as load clients** (STK runs `--network-ai=n --no-graphics`).

## Part 3: Bots

| Concern | Approach | Source |
|---|---|---|
| Navigation | **Recast navmesh** generated from the arena's collision geometry (handles multiple levels; zlib licence). Add authored off-mesh links for jumps and ramps. Reduce it to a compact polygon graph with **precomputed all-pairs next-hop and distance tables**, so path queries are O(1) and deterministic (STK's `ArenaGraph`). | [recastnavigation](https://github.com/recastnavigation/recastnavigation), STK `arena_graph.cpp` |
| Driving | **Pure pursuit** toward a lookahead point on the string-pulled path, with lookahead scaled by speed. Brake when speed exceeds what the turn radius allows (never below about 5 m/s). Reverse or U-turn when the target is behind. Detect being stuck, then reverse. | [Coulter 1992](https://www.ri.cmu.edu/pub_files/pub3/coulter_r_craig_1992_1/coulter_r_craig_1992_1.pdf), STK `arena_ai.cpp`, Game AI Pro ch. 39–40 |
| Combat | Per-weapon fire rules: range, angle and line-of-sight checks. Intercept aiming by solving the quadratic, with a lob correction for arcs. If holding nothing, fetch a loot box; otherwise chase the closest enemy by graph distance. | STK `battle_ai.cpp` |
| Difficulty | Reaction delay (0.3–0.5 s easy, 0.15–0.2 s hard), aim error, item skill, target choice (easy bots leave humans alone). Rubber-banding with a dead zone. | STK `stk_config.xml` `<ai>`, Game AI Pro 3 ch. 33 |
| Netcode | Bots run **only on the server** and emit the same `InputCmd` as humans. They **plan inputs a few ticks ahead** (about 100–150 ms, roughly human reaction time), and those inputs ride in snapshots, so clients never mispredict bots. Seeded RNG per bot. | STK `network_ai_controller.cpp`, (suggested) |

## Corrections after adversarial review (2026-10-26)

The ADRs built on this note were reviewed adversarially, and some figures above don't survive. **The ADRs hold the corrected values.**

| Above | Corrected |
|---|---|
| Bandwidth "about 70–180 kbps down, about 30 kbps up"; worst-case snapshot about 760 B | 760 B × 30 Hz is already 182 kbps of payload. With a recounted `KartState` and wire overhead, the worst case is **about 235 kbps down and about 47 kbps up.** ADR-004's budgets are ≤ 256 / ≤ 48 kbps, measured as worst-case wire bytes. |
| "A wind-up of about 100 ms … the forwarded fire input reaches everyone before the spawn tick" | An observer learns of a shot about one round trip late. **A 100 ms wind-up only fully hides pop-in up to about 75–100 ms RTT;** beyond that, a muzzle catch-up blend covers the rest (ADR-004). |
| "About 11 ticks per correction … about 330 extra ticks per second" at 150 ms RTT | Replay depth is RTT + input buffer + 1 tick: **about 12 at 150 ms and 19 at 250 ms**, i.e. about 360 and 570 extra ticks per second (ADR-004) |
| Bots "plan inputs a few ticks ahead (about 100–150 ms)" | Preventing bot mispredictions at 150 ms RTT needs **12 ticks (200 ms)**, which also sets a 200 ms reaction floor (ADR-006) |
| Forwarding inputs inside 30 Hz snapshots | SuperTuxKart forwards each input **immediately**. ADR-004 relays inputs every tick. |
| "Values are rounded identically on both sides" | This must mean the **server also continues from the rounded state.** SuperTuxKart writes rounded values back into live bodies on both sides. ADR-004 requires it and adds a test. |

## References

**Physics**
- RL GDC 2018: https://media.gdcvault.com/gdc2018/presentations/Cone_Jared_It_Is_Rocket.pdf
- RocketSim: https://github.com/ZealanL/RocketSim
- SuperTuxKart: https://github.com/supertuxkart/stk-code
- Kinoko: https://github.com/vabold/Kinoko
- Quantum Karts: https://doc.photonengine.com/quantum/v3/game-samples/karts
- Jolt: https://jrouwe.github.io/JoltPhysics/
- Toyful Games, car physics deep dive: https://www.toyfulgames.com/blog/deep-dive-car-physics
- Fix Your Timestep: https://gafferongames.com/post/fix_your_timestep/

**Netcode**
- Gaffer On Games:
  - https://gafferongames.com/post/snapshot_interpolation/
  - https://gafferongames.com/post/snapshot_compression/
  - https://gafferongames.com/post/state_synchronization/
  - https://gafferongames.com/post/floating_point_determinism/
- Gambetta: https://www.gabrielgambetta.com/client-side-prediction-server-reconciliation.html
- Valve: https://developer.valvesoftware.com/wiki/Source_Multiplayer_Networking
- STK NETWORKING.md: https://github.com/supertuxkart/stk-code/blob/master/NETWORKING.md
- Photon PUN (lag compensation): https://doc.photonengine.com/pun/current/gameplay/lagcompensation
- Photon Quantum (client/server roles): https://doc.photonengine.com/quantum/v3/concepts-and-patterns/server-client-role
- Unity Netcode for Entities (physics): https://docs.unity3d.com/Packages/com.unity.netcode@1.6/manual/physics.html
- Unreal Engine networked physics: https://dev.epicgames.com/documentation/unreal-engine/networked-physics-overview
- Streeting, projectile prediction: https://www.stevestreeting.com/2024/12/12/unreal-network-prediction-for-projectiles/
- ENet: https://github.com/lsalzman/enet

**Bots**
- Recast/Detour: https://github.com/recastnavigation/recastnavigation
- Reynolds, steering behaviours: https://www.red3d.com/cwr/steer/gdc99/
- Game AI Pro, chapters 39, 40 and 42, at http://www.gameaipro.com/
- Game AI Pro 3, chapter 33: http://www.gameaipro.com/GameAIPro3/GameAIPro3_Chapter33_Using_Your_Combat_AI_Accuracy_to_Balance_Difficulty.pdf
