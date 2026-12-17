# ADR-006: Server-side bots on a Recast navmesh reduced to a capped next-hop graph

## Status
**Accepted** on 2026-10-26.
- Spike S0 passed: Recast/Detour builds from our own source-glob targets with 0 warnings in both containers, and its test suite passes on Linux and under Wine.
- The owner approved the direction.
- `Recast.cpp` references `cosf`. That is acceptable because Recast runs only on the server (see below).
- **Amended on 2026-11-03** (M1 planning, review finding 3): the no-misprediction claim holds on a stable link only. With jitter and loss, the rate is measured and reported (see Timing and difficulty).
- **M1 measured it (2026-11-24):** on a flat link at 120 ms the bot-guess count is 0 at every fire cadence; at 150 ± 20 ms with 2% loss the rate is bursty, 0.03% to 0.88% across seeds 1–3, and about 0.34% on average (see Timing and difficulty).
- **Amended on 2026-12-14** (M4 close): the bots are built, for Proving Grounds and M3's four weapons. "M4 as built" below records the values, the changes Task 6's tuning made to the M4 plan, and the measured gates. Two values above change: easy's added reaction is 750 ms, not 200 ms, and the graph's two tables take about 1.5 MB at the 512-node cap, not 0.5 MB.
- **Amended on 2026-12-16** (M6 close): the bots play Lava Isle and Sky Docks and use the four new weapons. "M6 as built" below records the values. Two rules above change: the danger zones (rule 2) are boxes marked after the erosion, not polygons before the build, and **off-mesh links (rule 4) are cut to v1.1:** bots avoid jump pads and teleporters, and both new arenas are connected on the ground.
- **Amended on 2026-12-16** (M7 close): Sky Docks' docks are railed beside each bridge, and near lethal ground a bot's pursuit point slides past a close aim. Ruling R-M6-6 stays for v1.0: Sky Docks' bot soak is reported, not gated. See "M7 as built".
- **Amended on 2026-12-17** (v1.1 close): Lava Isle gains a spire (its outer-road boxes are held back), Sky Docks becomes a figure-eight, and ruling R-M6-6 is lifted: Sky Docks' soak is gated again under R-M4-2. See "v1.1 as built".
- **Amended on 2026-12-17** (v1.2 close): the ground map and its driving are an arena's opt-in (`ArenaDef::arenaDriving`), not a consequence of its hazards; bots keep to a lane too narrow to U-turn in; Lava Isle's outer-road boxes are in; Lock Yard, the hazard-free arena, is built and gated. See "v1.2 as built".

## Date
2026-10-23 (revised 2026-10-26 after adversarial review; amended 2026-11-03, 2026-12-14, 2026-12-16 and 2026-12-17)

## Context

**Bots are core to the loop:** they fill empty seats in every public match ([teardown §2](../research/01-smash-karts-teardown.md)). They also serve as our headless soak testers and as the load clients in the netem gate (ADR-005).

**What they must handle:**
- Multi-level arenas, ramps, jump pads, teleporters, and lava or void edges.
- Steering a car-like kart, which can't turn on the spot.
- Choosing targets and using six weapon mechanisms.
- Being beatable on easy and dangerous on hard.

**Constraints:**
- They must fit the netcode (ADR-004).
- They must never disturb what clients predict.

**Prior art:** SuperTuxKart's battle AI ([research §3](../research/03-kart-physics-netcode-and-bots.md)).

## Decision

### Navigation (built by the server when an arena loads)

1. **Generate the navmesh with Recast/Detour** (zlib licence) from the arena's collision geometry.
   - Vendored at master `9f4ce64` (verified). It's built from a source glob in our own CMake target, because its CMake forces `-Werror` and `-g` and its demo needs SDL2.
   - Only the server runs Recast, and clients receive bot *inputs*, not bot reasoning. So Recast's floating-point maths never has to agree across machines.
2. **Mark the danger zones:** every kill volume (lava, void) is marked `RC_NULL_AREA` with `rcMarkConvexPolyArea` before the build, so no path crosses one.
3. **Erode the walkable area by the kart's half-width plus the controller's maximum cross-track error,** not Recast's default round-agent radius. Pure pursuit cuts corners by design.
4. **Off-mesh links come from arena data:** jump pads, teleporters and ramp jumps already declare their endpoints, each with the approach speed it needs.
5. **Reduce to a region graph of at most 512 nodes,** with a precomputed all-pairs **next-hop and distance table** (SuperTuxKart's `ArenaGraph`).
   - The table is at most 512² entries (about 0.5 MB), built by running Dijkstra from each node in milliseconds.
   - Path queries are then O(1).

### Driving

- **Pure pursuit** toward a lookahead point on the path. The lookahead grows with speed but is **capped near ledges**, and speed is limited there too.
- **Speed control** from the turn radius ahead, never below about 5 m/s.
- **Reverse or U-turn** when the target is behind.
- **Stuck detection,** then a reverse manoeuvre.

### Combat

- **Choosing what to do:** holding nothing → fetch the nearest loot box. Armed → chase the closest enemy by graph distance.
- **Per-weapon fire rules,** with range, angle and line-of-sight checks:

  | Weapon | Bot fires when |
  |---|---|
  | Homing stream | Target in a cone and in range |
  | Lobbed shot | Target in a min–max range band, charge from range |
  | Mine | A pursuer is behind and closing |
  | Ramming buff | Close enough to charge the target |

- **Aiming:** solve the quadratic intercept, with a correction for lob arcs.
- The deployable turret is **not** a bot. It is a sim entity that clients predict (ADR-004).

### Timing and difficulty

**Planning horizon:**
- Bots decide **12 ticks (200 ms) ahead**, and their inputs are forwarded to clients (ADR-004).
- **On a stable link, clients never mispredict a bot** while 12 ticks covers RTT + input buffer + relay delay. By that arithmetic the limit is about 150 ms of RTT; M1 asserts zero at a flat 120 ms to keep a margin.
- **With jitter and loss, some relays arrive late and the bot's input is guessed.** M1 measures and reports that rate rather than asserting zero. A 30 s Monte Carlo at 150 ± 20 ms RTT with 2% loss gave 14 to 1,740 guesses, depending on the input lead the tick clock holds.
- **M1's measurement** (the `--sim-match` tool, 4 clients and 4 server-seat bots, 30 s or 1,791 ticks, 150 ± 20 ms RTT with 2% loss):
  - Guesses are counted per (client, bot, tick), so the rate is the count over 4 × 4 × 1,791 = 28,656.
  - Seeds 1–3 gave **8 to 252 guesses, 0.03% to 0.88%**: 240, 44 and 8 at fire cadence 120; 16, 24 and 8 at cadence 15; 252, 52 and 24 with no fire.
  - **The mean at cadence 120 is about 0.34%** (about 0.38% with no fire). Whether cadence 15 truly lowers it is unproven, with three seeds.
  - The count is a burst lottery: each lost relay makes every client guess every bot for a tick, in units of 16 or 8. So a single run says little, and the 0.056% that M1's gate reports for seed 1 at cadence 15 is a sample at the low end, not the rate.
  - It is reported and never gated. M2 should take its figure from a multi-seed sweep.
- Beyond about 150 ms, bots are corrected like any remote kart.
- **That sets a 200 ms reaction floor for every bot,** close to the human average of about 215 ms.

**Difficulty** (data in `BotSkillDef`):
- added reaction delay (easy +200 ms, hard +0 ms);
- aim error;
- item skill;
- target choice (easy bots leave humans alone unless only humans remain);
- whether it drifts through sharp turns.

### Randomness and the netcode

- **Bot randomness is a server-only stream,** `hash(matchSeed, botId, tick)`, kept **outside** the sim's random-number generator.
- If bots drew from the sim's generator, which clients also predict, every bot decision would shift every predicted random outcome (loot, spread).
- Bots run on the `MatchServer` thread and emit the same `InputCmd` as players. Replays record bot inputs like any other inputs, so replaying never re-runs the AI.

### Interface

`BotBrain::think(const MatchView&, int botId, Tick planTick) -> InputCmd`. This is the same shape as HillRush's `Bot::think(const Session&) -> InputState`.

### Soak metrics

Recorded per arena and checked against budgets:
- bot deaths by environment (lava, void);
- stuck time;
- kills per minute at each difficulty.

### M4 as built (2026-12-14)

D-numbers are the [M4 plan](../superpowers/plans/2026-12-09-m4-bots.md)'s, and R-M4-1 and R-M4-2 are its coordinator's rulings, all approved under the owner's delegation; the owner can overrule any of them at the close. Measured values are in virtual time at seed 1 unless stated. **What M4 covers:** Proving Grounds and M3's four weapons (the Stinger, Tri-Rockets, Pocket Mines and the Spike Ring). Kill volumes (`RC_NULL_AREA`) and off-mesh links come in M6 with Lava Isle and Sky Docks, which need them: Proving Grounds has neither, because its void edges are eroded borders. Bots for the Boomer (with the lob correction), the Frost Blaster, Overdrive and the Sentry come in M6 too.

**Where bots run (D1).** Each bot is a seat brain on the `MatchServer`, through M1's `setSeatBrain` hook, on the server's thread: `MatchServerThread` in real time, the inline server under `--fixed-step`.
- Each tick S, the server asks every brain for the input of tick S + 12, from the state at S. Plan ticks 0–11 are planned from the tick-0 state.
- A bot's input is an ordinary `InputCmd`. The simulation, the wire (protocol 2) and the client did not change.
- **Threads:** the brains are made before the server thread starts, on the thread that sets the match up, and the server thread then owns them. Each brain owns its `NavQuery`, because Detour's query object is not thread-safe; the graph is read-only and shared. Owner-thread violations stay 0, and bots never query Jolt.
- **The seam (D14):** `sim/tools/BotHook.hpp` holds `SeatDriver`, `BotLevel`, `BotRequest` and `BotFactory`. `bots::botFactory()` is the one real factory. `main.cpp` passes it to `--sim-match` and `--bench-sim`, and `LocalMatch` calls it, so `kr_sim` and `kr_net` never include `bots/`.
- **The graph cache (D20):** one graph per process for each (arena name, chassis radius), behind a mutex. The first request builds it before the server starts, and every later bot and every play-again shares it.

**What a bot reads (D2).**
- The authoritative `WorldState`, as `const&`, of which it reads only the karts, `match.lootReadyTick` and `tick`, never the random-number state;
- the immutable graph;
- what its `BotRequest` fixed when it was made: the arena's loot points, the handling, the rules, the match seed, its seat, the bot mask and its level;
- its own memory.

It never touches `PhysicsWorld`, `Simulation`, a client's state, the wall clock or the thread. **Line of sight is Detour's navmesh raycast** (`NavQuery::clearLine`), never Jolt: the brain runs off Jolt's owner thread, and the mesh's walls and eroded edges are a conservative stand-in. The Stinger's own lock still uses the simulation's cast. **Rule P10** (ADR-005) enforces the include side: `src/bots` includes no simulation internals and nothing under `net/` or `game/`, and nothing in `src/sim` or `src/net` includes `bots/`.

**Randomness (D3).** `botHash(matchSeed, seat, tick, salt)` is SplitMix64's finaliser over the four values, widened before the shifts. It holds no state and is never the simulation's PCG stream. It is used only for the Tri-Rocket aim error: one draw per rocket, keyed on the rockets in hand rather than the plan tick (Task 4's advice: a stable key). Every tie goes to the lower seat or the lower box index.

**Determinism and replay (D4).** `think` and the graph build hold `core::ScopedSimFpState`. `src/bots` uses `core::det` and + − × ÷ √ only, with no libm transcendental, and the maths gate covers `kr_bots` (ADR-005), so the bot gates give the same figures on dev Linux, in the AlmaLinux container and under Wine. Recast's one `cosf` is in `librecast.a`; it decides only triangles at exactly 40°, and Proving Grounds has none. Bot memory is not simulation state: it is never hashed, snapshotted or restored. No replay runs a brain: a client re-runs recorded inputs. The same seed and the same client inputs give identical bot inputs and per-tick hashes, run after run (`bots/match`). There is no cross-platform bot golden, because a match's bots run on one machine. But Recast is outside `-ffp-contract=off` and the maths gate, so `NavGraphTest` pins Proving Grounds' graph digest (`0xa71db7ac3934c067`); `kr_tests` runs it on dev Linux, in the container and under Wine, so a platform that builds another mesh shows it there (FX1).

**The navmesh (D6).** Recast over a triangle soup of the arena's parts, with these `NavConfig` defaults:

| Value | Setting |
|---|---|
| Cell | 0.5 m across, 0.2 m high |
| Walkable slope, height, climb | 40° (every ramp), 1.2 m, 0.4 m (the 1 m ledge is not climbable) |
| Erosion (rule 3 above) | `chassisRadius` 0.45 m + 1.0 m of cross-track error = 1.45 m, 3 cells |
| Polygons | edges ≤ 24 m; simplification 1.3 cells; regions 8² and 20² cells; 6 vertices; watershed |
| **Area cells** | before the distance field, `rcMarkBoxArea` paints a 4-colour checkerboard of 24 m squares, which bounds every polygon to one square. Without it, one polygon of 35,557 m² held every loot point and spawn, and graph distances meant nothing. |
| Cap | at most 512 nodes (`NavConfig::maxNodes`); more throws, and such an arena needs a coarser `NavConfig` |

- **Proving Grounds, measured:** 395 nodes in 3 components; the largest polygon 576 m²; every loot point within 14.1 m of its node's centroid.
- **Build time, reported and not gated:** 0.2–0.57 s at -O2, depending on the machine's load (D6's target was about 250 ms in release), and 6.4 s under ASan. It happens once per process.
- **Recast and Detour are UBSan-clean** through the whole pipeline.
- **Inside the 1.45 m erosion band** a point has no polygon under it, so brains snap with `nearestNode(p, 3 m)`.
- **`clearLine`** nudges both ends 1 cm into their polygons and requires the ray to end on the far point's own polygon. Task 2 found that lines along shared edges and area-cell borders failed without the nudge: 1,360 of 5,456 test lines.

**The graph (D7).** The nodes are Detour's polygons. Edges join polygons that share an edge, weighted centroid → the shared edge's midpoint → centroid. Dijkstra runs from every node, with ties to the lower node index, and gives the next-hop (u16) and distance (float) tables, n² each: about 1.5 MB at 512 nodes. **Point to point:** in one node, the straight line; otherwise ‖p − c(nₚ)‖ + distance(nₚ, n_q) + ‖c(n_q) − q‖, and +∞ when unreachable.

**Driving (D8, with Task 3's and Task 6's accepted changes).** Pure pursuit on the planned pose: 12 ticks of linear and yaw-rate extrapolation, with the speed at the plan tick predicted from the throttles already committed for the ticks between.
- **The aim (Task 6):** the farthest of the route's next 4 points, and the goal, that has a clear line, within the lookahead clamp(0.6 × speed, 5, 16) m. Near the aim, the pursuit point runs on along the next leg, so the kart turns into a corner before it reaches it. The steering pursues from no farther than the lookahead.
- **Speed:** at most √(`cornerGrip` × `maxLateralAccel` × R), R being the radius of the turn ahead, and never planned below 5 m/s.
- **The lock cap and Back (Task 6, from the wave-A review's C1):** the kart is also kept slow enough for full lock to drive the arc to its aim, down to 2 m/s. An aim inside the circle full lock drives at 2 m/s (2.9 m) gets the Back mode, for up to 45 plan ticks, until the aim is in reach with a 1.3 × margin. Before this, a kart could circle an aim beside it for ever: 34 of 144 test aims were never reached.
- **Near an edge** (less than 3 m to the mesh's edge): the lookahead is at most 6 m and the speed at most 10 m/s, rams included (Task 3).
- **Behind** (more than 107° off the forward, cos < −0.3): within 8 m it reverses to the aim, until it is 12 m away or no longer behind, at 5 m/s. Farther, it makes a U-turn at full lock until the aim is within 60°, capped at 8 m/s (Task 3: D8's "throttle ≤ 64" as a speed, because D9 has no throttle 64). An aim that comes near during a U-turn goes to the near modes (Task 6), which a U-turn would otherwise circle.
- **Stuck:** a planar speed under 1 m/s for 30 world ticks with throttle asked (Task 6: D8's 45, plus the plan delay, broke the 5 s budget when wedged on a kart). Then 40 plan ticks of recovery, away from what stopped it: in reverse with the opposite lock, or forward with the lock towards the aim when it stuck reversing (Task 6). A second stuck within 180 ticks recovers the same way with the wheels straight, for 60. Stuck time counts world ticks, not calls.
- **Measured, before Task 6's retune** (Task 3's circuit: 3 laps of the 8 outer loot points): easy 2,663, normal 2,588 and hard 2,543 ticks; every point passed within 2.24 m; 91–95% of inputs repeated; stuck recovery in 57 ticks; the edge cap held at 10.26 m/s.

**Inputs (D9).** Steer on 9 levels (−127, −96, −64, −32, 0, 32, 64, 96, 127), changed only when the wanted value is **0.75 of a level** from the last (Task 3: D9's 0.6 flipped on every call with a ±0.05 wobble on a boundary). Throttle is −127, 0 or 127. Fire is edges only: a press, then a release with charge 1 on the next plan tick. Every output is canonical. A neutral input still sends a release that is owed (Task 6): a bot wrecked mid-press does not leave its button down. The soaks measured about 0.89–0.90 of consecutive inputs equal, against D9's target of 0.70.

**Goals and targets (D10, with Task 6's additions).**
- **Box:** unarmed (no weapon, or a spent one), the nearest ready box by point-to-point distance, skipping one that another live unarmed kart is nearer to (straight line); ties go to the straight line, then the lower index.
- **Target:** armed, the live enemy with the least sight distance (the straight line when clear, else the graph's), kept unless another is at least 25% nearer. Easy spares humans while any bot enemy is live: it neither targets them nor drops mines for them, the mine-drop lever included (FX1, from the wave-B/C review's M1).
- **Ram:** the Spike Ring is on.
- **None:** with no box and no target, it visits the loot points in turn, 10 s each.
- **Sight within the query budget:** Detour lines go only to the current target, to one other kart in turn and to a new target; the rest get graph distances. A think makes at most 12 Detour queries (D17's cap is 16).
- **Passing (Task 6, from C1):** a target nearer than 10 m and off the nose is passed. The bot drives to a point at least 25 m away until it is 25 m from the target, or for 150 ticks, then turns on it from range. Circling it would never line up a shot, and a circling pair never leaves the stuck rule's 5 m disc.
- **Recover, the watchdogs (Task 6):** less than 4 m of progress in 120 ticks, or no way out of a 14 m disc in 540 ticks (R-M4-1's loiter), sends the bot to a point away from its goal until it is 12 m from where it left, or for 240 ticks. Both act inside the gates' 5 m and 5 s, and 12 m and 15 s.
- An inactive or wrecked seat, or a plan tick at or after the match's end with combat on, gets neutral input.

**Fire rules (D11, with Task 4's and Task 6's rulings).**

| Weapon | A bot fires when |
|---|---|
| Stinger | the magazine is full, and the target is within `stingerRange`, within 30° of the forward and in a clear line |
| Tri-Rockets | the aim is within `fireConeCos` of the forward, 40 m at most, in a clear line. The aim is the quadratic intercept (the 6-tick wind-up at the muzzle, then 35 m/s plus the kart's velocity), or the target's planned position when the level doesn't lead or the target is receding faster; then the aim error sideways |
| Pocket Mines | with `minesNeedPursuer`, an enemy within 15 m, more than 120° off the forward and closing at over 1 m/s; otherwise any live enemy within 15 m. No line of sight needed (Task 4). Easy skips the humans while a bot enemy is live (FX1). |
| Spike Ring | the target is within `spikeRange`, within 30° and in a clear line; then the bot rams |

- **Never** while the weapon's cooldown is over 12 ticks, nor at a target whose shield lasts more than 12 ticks, nor with no weapon (Task 4).
- **Debounce:** the rule must hold `reactionTicks` plan ticks in a row; then press, and release on the next plan tick. After a press, no new press for 12 calls (Task 4's `blindPlans`, which saves bandwidth).
- **The mine-drop lever (Task 6):** a held weapon, even a spent one, blocks every pickup. So mines held for 10 s (600 ticks; D11 started at 5 s) go off whenever any enemy is within 15 m.

**Difficulty (D12): the final `BotSkillDef` table, as Task 6 retuned it** to meet the soak and difficulty gates.

| Level | Reaction (plan ticks) | Aim error | Leads | Fire cone | Stinger range | Mines need a pursuer | Spike range | Spares humans | Corner grip |
|---|---|---|---|---|---|---|---|---|---|
| Easy | **45** (+750 ms) | **0.35** | no | 20° | 15 m | **yes** | **25 m** | yes | **0.50** |
| Normal | 6 (+100 ms) | 0.087 | yes | 10° | 22 m | **no** | 12 m | no | 0.70 |
| Hard | 0 (+0 ms) | 0.026 | yes | 6° | 28 m | **no** | **9 m** | no | 0.85 |

- Bold values differ from the plan's table: easy's reaction was 12, its aim error 0.17, its mines rule "no", its spike range 8 m and its grip 0.55; normal's and hard's mines rule was "yes", and hard's spike range 15 m.
- The reaction is on top of the 12-tick plan's 200 ms floor. The aim error is a slope: the aim moves sideways by draw × error × distance (0.35 is about 19°).
- **"Drifts through sharp turns" became `cornerGrip`:** the kart has no drift (ADR-003), so the knob is how hard a bot carries speed into a turn.

**The gates and their measured numbers.**
- **The soak budgets (D15, with R-M4-1),** per run, in `MatchRunReport::botBudgetsOk()`, which `budgetsOk()` requires whenever there are bot seats:
  - **stuck, as progress:** the longest run of a bot seat's Driving, match-not-over ticks within 5 m of where the run started is at most **5 s**. That catches a parked kart and one that wedges, reverses and re-wedges alike;
  - **loiter (R-M4-1, stricter than the plan's D15):** the same rule within 12 m, at most **15 s**. The wave-A review found the 5 m rule blind to a kart circling in one patch;
  - **environment deaths** (a bot seat's Void wreck with no credit), summed: at most **1**;
  - **with combat:** at least **2.5 bot kills per minute**, and every bot seat at least **1 pickup**. These floors only prove the loop (fetch, chase, kill) closes; they are not tuning targets.
- **`check-all.sh`'s `soak` step (ruling R-M4-2)** runs `kartrush --sim-match --combat --bots 8 --bot-skill L --seconds 180 --seed S` for L = easy, normal and hard and S = 1, 2 and 3, and keeps every report in its log. **A level fails when 2 or more of its 3 runs miss a budget.** Anything else fails the step at once: a report that does not show `"bot_seats": 8`, a usage error or a crash.
  - **Why (the wave-B/C review's I1):** the budgets sit on the tail of a chaotic distribution. Over seeds 1–100 at each level (300 runs of 180 s on the integrated tree), 6 missed a budget, each by one figure: stuck 5.15 s (easy, seed 10), 5.08 s (easy, 13), 5.82 s (normal, 45), 5.28 s (normal, 63) and 5.48 s (hard, 50), and loiter 16.23 s (easy, 71). No run had an environment death, fell under the kill floor (easy's fewest: 4.4 a minute) or left a bot without a pickup (the fewest: 3).

    | Over seeds 1–100 | Easy | Normal | Hard |
    |---|---|---|---|
    | Longest stuck run, median / p90 / p98 / max | 3.47 / 4.50 / 4.87 / 5.15 s | 3.53 / 4.32 / 4.68 / 5.82 s | 3.53 / 4.30 / 4.72 / 5.48 s |
    | Longest loiter run, median / p90 / max | 10.48 / 12.77 / 16.23 s | 8.98 / 12.20 / 13.82 s | 8.73 / 11.28 / 13.12 s |
    | Runs that missed a budget | 3 | 2 | 1 |

    So a gate on one seed passes or fails by chance: any change that moves a kart at all (the simulation, the server or the bots) gives a new draw, and about 1 in 50 misses at each level. With 3 seeds and 2 needed to fail, a level fails by chance about once in 800 changes (3 × 0.02², about 0.12%). The review also tried matching the brain's watchdog discs to the gates' (5 m and 12 m, with a leave that lasts until the gate's disc is left): 5 of 300 still missed, at other seeds, so the misses come from the tuning's tail, not from one bug.
  - **Seeds 1–3, all within budget:**

    | 180 s, 8 bots | Easy, seeds 1 / 2 / 3 | Normal | Hard |
    |---|---|---|---|
    | Kills per minute | 10.17 / 8.47 / 7.12 | 18.31 / 19.32 / 20.34 | 22.71 / 20.68 / 21.36 |
    | Longest stuck run | 4.10 / 3.25 / 3.32 s | 4.50 / 4.50 / 3.83 s | 3.67 / 4.47 / 3.08 s |
    | Longest loiter run | 10.30 / 9.45 / 12.67 s | 9.62 / 10.10 / 9.52 s | 11.18 / 7.05 / 7.12 s |
    | Fewest pickups of a bot | 7 / 6 / 7 | 15 / 15 / 16 | 15 / 15 / 17 |
    | Environment deaths | 0 | 0 | 0 |

  The seed-1 figures, in detail:

  | Seed 1, 180 s, 8 bots | Easy | Normal | Hard | Budget |
  |---|---|---|---|---|
  | Kills per minute | 10.17 | 18.31 | 22.71 | ≥ 2.5 |
  | Longest stuck run | 4.10 s | 4.50 s | 3.67 s | ≤ 5 s |
  | Longest loiter run | 10.30 s | 9.62 s | 11.18 s | ≤ 15 s |
  | Environment deaths | 0 | 0 | 0 | ≤ 1 |
  | Fewest pickups of a bot | 7 | 15 | 15 | ≥ 1 |
  | Inputs repeated | about 0.89–0.90 | | | reported |

  Seeds 1–8 at all three levels pass; the worst stuck run among them is 4.87 s.
- **The levels differ (D16):** 4 hard bots (seats 0, 2, 4, 6) against 4 easy ones, 120 s, seeds 1–3. Hard scored 69 kills against easy's 25 (2.76 times; the gate is 1.5), and at least as many on every seed.
- **The think budget (D17):** `--bench-sim`'s `open/bots7` row is the `open/combat` scene with seat 0 scripted and seats 1–7 normal bots. `scripts/bench-sim.sh` gates the median `think_p95_us`, the 7 thinks summed per tick, at **≤ 100 µs**: one more typical step, on a server with 16.7 ms a tick. It also requires the bots to be active (at least half their inputs not neutral; the wave-A review's M2). **Measured only indicatively:** 18.8 µs on a loaded dev build, with 0.858 of the bots' inputs active. **The quiet-machine run passed on 2026-12-15** (release build, pinned to core 2, load 1.35–1.78, median of 3 runs). The think p95 was **23.4 µs** against 100, the bots were active 0.858 of the time, and the `open/bots7` step p95 was 15.5 µs against 14.3 µs for `open/combat`. Every M1 row still passes, deck/20 at 75.6 µs.
- **Bots on the wire (D18):** one scripted client firing every 15 ticks and 7 normal bots, combat, 150 ± 20 ms RTT with 2% loss, seed 1, a 45 s match in a 60 s run. `budgetsOk()` holds: down peak 126.3 kbps against 256, and 0 of 12 predicted wrecks false. See ADR-004's "M4 bot values".

**Risks carried forward.**
- **The stuck margin is thin:** about 1 seed in 50 misses a soak budget at each level (R-M4-2 above), and a change to a bot lever, the handling or the arena can move any one run a long way. R-M4-2's 2-of-3 rule absorbs a single miss. A level that fails 2 of 3 after a change needs its distribution measured over seeds 1–100 and compared with the figures above, not a rerun.
- **The think budget** passed with about 4× headroom on the quiet-machine run of 2026-12-15 (23.4 µs against 100). One Detour query costs 0.2–1.55 µs at -O2 (Task 2), so a brain that drops the sight and lookahead limits above could break it.
- **The graph's build time** depends on the machine's load (0.2–0.57 s at -O2). It is reported, not gated.
- **Bot guesses on lossy links** stay a measured, reported rate, as M1 found.

### M6 as built (2026-12-16)

D-numbers are the [M6 plan](../superpowers/plans/2026-12-15-m6-content.md)'s; FX1, FX3 and FX4 are its coordinator's fix-up tasks. All are approved under the owner's delegation, and the owner can overrule any of them. **What M6 covers:** Lava Isle and Sky Docks, and bots for the Boomer, the Frost Blaster, Overdrive and the Sentry. The navigation and driving changes below leave Proving Grounds as M4 built it: its graph digest is unchanged, and its 9 bot soaks gave the same reports, byte for byte, before and after FX1 and FX3.

**Navigation on the new arenas (D11; rules 2 and 4 above, as built).**
- **The holes:** every hazard box (lava and the void), jump pad and teleporter of `ArenaDef::features` cuts a hole in the navmesh: `rcMarkBoxArea` paints `RC_NULL_AREA` after the erosion and the area checkerboard. Each box is grown sideways by the erosion radius, as the erosion grows every other edge, and downwards by the kart's ride height, never upwards, so Lava Isle's floor, 1.5 m above its lava's top, stays walkable. Lava Isle's pit and Sky Docks' open edges are eroded borders, as Proving Grounds' are.
- **No off-mesh links (rule 4, cut to v1.1):** bots use neither pads nor teleporters, so both are holes, and both arenas are connected on the ground. Every spawn and loot point snaps to a node, and all of them reach each other (`NavGraphTest`); each graph builds in at most 0.6 s at -O2.
- **`NavConfig`** is D6's defaults on every arena; Task 9's sweep found no setting that fixed the bots' trouble near edges, which was their driving (below).
- **Each arena's `NavGraph::digest()` is pinned** in `NavGraphTest`, as Proving Grounds' is; Sky Docks' was re-pinned when FX3 moved its cargo blocks. The digests as finally built: Lava Isle `0x8734c5a11754a0fe` (re-pinned when FX4 widened its ramps), Sky Docks `0x7210aae241a9fd4e` (re-pinned by FX4's bridges and FX6's pads), Proving Grounds `0xa71db7ac3934c067`, unchanged.

**Driving near lethal ground (FX1, FX3).** M4's soak budgets failed on both new arenas at first (Task 9: stuck runs of 13.6 to 38 s and 2 to 7 deaths by environment a run), because pure pursuit, rocking turns and the brain's 2 s leave timer took karts over the pit's rim and the docks' edges.
- **The ground map (FX1):** built only for an arena with hazard boxes. A column of the arena's 2D grid is lethal when nothing solid in it stands clear of every hazard box. `lethalDistance(p)` is the planar distance to the nearest lethal column (to 0.1 m, capped at 25 m), and `groundTop(p)` the top of the highest solid thing in p's column, so a rail or a wall that stops a kart is not mistaken for a cliff (FX3).
- **The drive (FX1, FX3),** with a ground map: it slows near lethal ground; it steers the pursuit off it; it checks a U-turn's circle, a recovery's way and Back's way before it takes them, each kept 1.5 m from lethal ground; and it turns to an aim behind with **Turn**, a three-point turn that keeps one sense of rotation, each leg ending at lethal ground, a stop or its length, instead of reversing to it. A kart that makes no progress drives straight out the longer of its safe ways (`escape`, after 1.5 s). Without a ground map the drive is M4's, byte for byte.
- **The brain (FX3):** the aim is held with hysteresis, so it no longer jumps between portals mid-turn; the leave and progress watchdogs do not reset while a kart turns; targets and boxes are sticky; close aims get a manoeuvre only where it is safe; and a blocked pursuit turns.
- **A level-design lever** (FX3, approved by the coordinator for genuine traps, symmetric and with every test green): Sky Docks' cargo blocks moved into the docks' near corners, flush with both open edges, because the pocket left beside them was too narrow for a kart to turn in. FX4 then widened Sky Docks' bridges from 6 m to 10 m and Lava Isle's eight ramps from 6 m to 9 m (wider plateau tops and 12 m ramps measured worse), and FX6 moved Sky Docks' jump pads to leave 1.5 m between each bridge mouth and its pad.

**Fire rules for the new weapons (Task 14, with D11's debounce and `blindPlans` unchanged).**

| Weapon | A bot fires when |
|---|---|
| Boomer | the target is at least 8 m away and within 20° of the forward, with no line of sight needed (a lob), and in reach: `boomerCharge` finds the least charge, 1 to 60, whose shell lands at least as far ahead as the aim, or 0 when none lands within the splash radius of it. The bot holds fire for that many ticks and lets go, asking afresh each plan tick; out of reach mid-hold, it lets go. Levels that lead (normal, hard) count the kart's run-up to the launch: that is the lob correction |
| Frost Blaster | as Tri-Rockets, with the intercept at its 45 m/s |
| Overdrive | as the Spike Ring: the target within `spikeRange` and 30°, in a clear line; then the bot rams |
| Sentry | the target within 20 m (the turret reaches 25) in a clear line |

- **Never** at a kart in Overdrive past the plan tick (immune, as a shielded one is), and never while frozen: `canFire` checks the ammo, the cooldown and the freeze at the plan tick. A kart in Overdrive is not a target either.
- **A frozen target is rammed,** armed or not, while the bot can get there at 15 m/s before it thaws: any bump shatters it (D13).
- **Getting clear:** a bot gets away (the Recover goal) from an enemy in Overdrive within 20 m, and else from the nearest enemy turret within its 25 m plus 3 m in a clear line (one Detour query). A bot in Overdrive ignores both.
- **The held-weapon lever** (M4's mine drop, 10 s) extends to the new weapons: one held that long is used as soon as it can be.
- **Randomness:** the Boomer's reach uses the same per-shot aim draw as the Tri-Rockets' error (keyed on the weapon and the shot in hand); nothing new is drawn.

**The gates.**
- **`bots/arena-bots`** (Task 9, FX1, FX3): 30 s runs of 8 bots on each new arena, for quick checks of deaths by environment and stuck time.
- **`check-all.sh`'s `soak` step** runs the normal bot soak on Lava Isle and on Sky Docks at seeds 1, 2 and 3, with R-M4-2's rule (a level fails at 2 misses of 3). Besides M4's budgets, each run must use all 8 weapons and name its arena. Proving Grounds' 9 soaks now play v1's rules (all 8 weapons from the boxes), since `--sim-match --combat` does.
- **Measured** (normal bots, 180 s, v1 rules, seeds 1–3): Lava Isle passes at 3 of 3 seeds (stuck 3.98/4.47/4.02 s, no environment deaths); Sky Docks is reported, not gated (ruling R-M6-6): stuck 5.50/4.32/4.33 s and no environment deaths, but loiter 16.45/24.25/13.70 s against 15, from a navmesh node that flickers at the bridge mouths, M7's first item. FX6's brain changes on the new arenas only (a turn's headway resets the watchdog, the leave point lies ahead of the kart, a 2.5 s backstop picks the clear arc that ends farthest out, no escapes while frozen or stunned, a 7 s loiter watchdog) took Lava Isle from 0 to 3 passing seeds. Proving Grounds' nine soaks are byte-identical to M4's code path at every step.

### M7 as built (2026-12-16)

Task 1 and its fix-up T1b are the [M7 plan](../superpowers/plans/2026-12-16-m7-release.md)'s, approved by its coordinator under the owner's delegation; the owner can overrule them. **What M7 covers:** Sky Docks' loiter and stuck runs at the bridge mouths, which M6 left reported, not gated (R-M6-6). Proving Grounds' 9 bot soaks are byte-identical before and after.

**The diagnosis (Task 1; no change kept in its 90-minute box).**
- A held aim dropped at a blocked bridge-mouth corner falls back to the doorway's midpoint, behind the kart.
- **The main stuck cause:** the 5 m strip of dock beside each bridge mouth, with the void on the hub side. There a three-point turn's legs are cut short by the 1.5 m keep-away from lethal ground, to 1 to 7 ticks, against the bots' 12-tick input delay.

**The rails (T1b; a level-design lever, as FX3's).** 8 rails, 5.25 × 0.8 × 0.25 m, on the docks' near edges either side of each bridge, from the bridge's rail to the dock's corner. A rail is not a cliff to the ground map (FX3's `groundTop`), so the strip becomes a railed corner. Sky Docks' `NavGraph::digest()` is re-pinned in `NavGraphTest`: `0xbbf1e235a1846651` (M6: `0x7210aae241a9fd4e`).

**The slide (T1b, `BotDrive`).** With a ground map, an aim nearer than `kReverseRange` (8 m) is passed by along the route (the leg from the aim to the next point), as the lookahead already did, but by at least 8 m from the kart. So a doorway's midpoint inside the turning circle never asks for a three-point turn by the void. Without a ground map (Proving Grounds) the pursuit point is M4's.

**Measured** (normal bots, 180 s, v1 rules).
- **The gate's seeds 1–3:** Lava Isle passes at 3 of 3; Sky Docks still at 1 of 3 (seed 2 stuck 5.18 s, seed 3 loiter 15.35 s).
- **Over 10 seeds:** Sky Docks passes at 4 of 10, and its misses shrank to at most 5.68 s stuck and 16.0 s loiter (before: 6.63 s and 24.25 s). Lava Isle passes at 9 of 10 (7 of 10 before the slide).

**Ruling R-M6-6 stays for v1.0** (the coordinator, 2026-12-16, after six rounds with diminishing returns). Sky Docks' soak is reported, not gated, and v1.0 ships with the known issue that on Sky Docks bots occasionally take 5 to 6 s to turn round on a bridge or by the hub's centre block. That misses spec §9.4's "no bot stuck for more than 5 s" on Sky Docks by under 1 s; the owner decides before the tag. The causes left: slow three-point turns on the railed bridges, the hub's centre block, head-on jams on the bridges, and the south dock's cargo pocket.

**The next levers (v1.1):**
- limit three-point turns to places with lethal ground in reach;
- lane discipline on the bridges;
- the hub's centre block;
- check `escape`, which may curve only when a straight way of at least 4 m exists (a lead from Task 1's traces).

### v1.1 as built (2026-12-17)

P-numbers are the arena research's prioritised changes, as the [v1.1 plan](../superpowers/plans/2026-12-17-v1.1-menus-and-arenas.md) took them; the rulings are its coordinator's, under the owner's delegation. **Why level design, not more bot tuning:** the research found that every Sky Docks trap fixed or left open was a space narrower than a kart's swept U-turn (2R + W from the handling data: 13.2 m at 10 m/s, 21.9 m at top speed) and bounded by the void or a block. A bot in a cul-de-sac has no move but to turn round there; a loop gives it one, which is also what lets "don't turn round here" levers work at all. So Sky Docks became a figure-eight before any further brain changes. Proving Grounds is unchanged (D7): its digest and its 9 soaks are byte-identical.

**Lava Isle (P1-6, P1-7).**
- **The spire (P1-6):** a solid 4 × 4 m basalt box from the pit's floor (−4 m) to +8 m, the arena's last body. It stands inside the lava's hole in the navmesh, so the graph is unchanged (digest `0x8734c5a11754a0fe`); `ArenaDriveTest`'s probe moved from the centre to (5, 0, 0). Soak-10 (normal bots, 180 s, seeds 1–10): 9 of 10; the gate's seeds 1–3 pass (stuck 3.9–4.1 s).
- **The outer-road boxes (P1-7) are held back.** Four boxes at (±43, 0, ±43) took Soak-10 to 7 of 10 (over 40 seeds, 24 against 29 without them): a bot that took one stalled turning for its next target on the 8 m walled road, under the 13.2 m U-turn. **Ruling:** ship the spire alone, with 12 boxes; P1-7 waits for bots that can turn in corridors (v1.2).

**Sky Docks as a figure-eight (P1-1 to P1-5).**
- **The wharves (P1-1):** two railed L-shaped decks, 12 m wide, rails on both sides. In the north dock's frame the north-east one runs x 10..37 by z 37..49 off the dock's east side, then x 37..49 by z 10..49 into the east dock's north side; its twin, turned a half turn, joins the south and west docks. Every dock gains a second ground exit, and the wharves' inner edges stay beyond Sentry reach of the hub's middle.
- **The pads** are mirrored across their docks' axes to throw across the loops: north → west and south → east, landing about 31 m out and 4 m inside the dock's edges.
- **No cargo blocks (P1-2),** nor their crate and barrel props (the buoys stay): the nook beside each was the last open trap.
- **The mound (P1-3):** the hub's 4 × 4 × 1 m block, which left a 12.75 m ring round it, is now a 12 × 12 × 1 m square pyramid (faces of 9.5°) that karts drive over; it still breaks level shots and a Sentry's sight across the hub.
- **Spawns (P1-4):** every one at least 6.2 m (a braking distance) from an open edge and 12 m from pad landings and teleporter exits; 4 on the docks facing the bridge, 4 on the wharves facing along them. The teleporters' exits moved to 14 m short of the gate (dock-local z 30; 39 before).
- **Loot (P1-5):** 16 in two tiers: 4 on the hub round the mound; on each dock a safe box on its axis 10 m from the void and a risk box 3 m from its open tip, on the wharf's side, so a kart that takes it drives on instead of turning between two edges; and 2 on each wharf.
- **Symmetry:** two-fold (a half turn), as the pads and teleporter already were; four-fold cannot hold with two wharves. 54 bodies. `NavGraph::digest()` re-pinned: `0xe1e75194266ef86c` (M7: `0xbbf1e235a1846651`).

**Measured** (normal bots, 180 s, v1 rules). Sky Docks: Soak-10 from 4 of 10 to 6 of 10 (over 20 seeds, 8), with 0 environment deaths on every seed and 11–15 kills a minute; the gate's seeds 1–3 pass (stuck 4.52/4.48/4.08 s). The soak is deterministic, so the gate's result changes only when the sim, the bots or the arena do.

**Ruling R-M6-6 is lifted** (the coordinator, 2026-12-17). `check-all.sh`'s soak step runs `bot_soak normal sky-docks` again under R-M4-2's rule (seeds 1–3, a level fails at 2 misses of 3), and the R-M6-6 case leaves `test-gates.sh` (142 of 142 pass). The research's target, Soak-10 at 9 of 10, is not met: 6 of 10 is recorded here as a known weakness.

**The known weakness: the wharves' L-corners.** Most of the remaining stuck and loiter runs are bots dithering at a wharf's corner, where the two ways round the figure-eight are about as long: the target flips between them, and the kart turns back and forth instead of driving on.

**The levers for v1.2:**
- hold the route choice at equidistant corners (no target flips at the wharves' L-corners);
- lane discipline on the bridges and wharves, and three-point turns only near lethal ground;
- turning in walled corridors, which also unblocks Lava Isle's outer-road boxes (P1-7);
- the research's soak additions: the position of every stuck run and wreck, pickups per box, and the time to first damage;
- only if the evidence asks: Lava Isle's ramp-nook fans (P3-1), Sky Docks' bridges widened to 13.2 m (P3-3), a four-wharf ring (P3-4);
- the hazard-free multi-level arena (P2-1). v1.1's attempt, Lock Yard, was cut: its bots got stuck for 13–39 s on all 10 seeds.

### v1.2 as built (2026-12-17)

Tasks 1 and 2 of the [v1.2 plan](../superpowers/plans/2026-12-17-v1.2-leftovers.md); the rulings are its coordinator's, under the owner's delegation. Proving Grounds is unchanged (D7): its digest and its 9 soaks are byte-identical.

**Arena driving is an arena's opt-in.** Until v1.1, FX1's ground map, and with it M6's and M7's edge-aware driving (the backstop, the leave, the slide), came with an arena's hazard boxes, so a hazard-free arena got M4's driving. Now `ArenaDef::arenaDriving` keys it: true for Lava Isle, Sky Docks and Lock Yard, false for Proving Grounds, whose bots drive as M4's, byte for byte. `ArenaDriveTest` pins it for Proving Grounds, Lava Isle and Sky Docks.

**Lane discipline** (`BotBrain::laneExit`, `uTurnRoom`). With arena driving, each think asks whether the planned pose has room for a U-turn: a half turn on full lock either way, at the kart's speed (at least the U-turn speed), along clear ground. With no room, for a kart driving on (over 2 m/s, not recovering), on a node, whose way starts behind it (more than about 107° off its nose), the route goes through the node's exit most nearly ahead that still leads to the goal, then on by the table's hops that do not come back through the node: the kart drives on to where it can turn round, rather than a three-point turn in the lane. A stopped, reversing or crawling kart still turns where it is.

**The leave keeps its point.** A backstop during a leave keeps the leave's point: picked afresh, most nearly ahead of a kart part way round a turn, it often lay the other way, and the kart turned back.

**Lava Isle's outer-road boxes (P1-7) are in:** the 4 boxes at (±43, 0, ±43), held back in v1.1, so it has 16.

**Tried and worse.** Lock Yard on M4's driving (before the flag, as a hazard-free arena) passed Soak-10 at 0 of 10; with edge-aware driving forced on, an estimated 7 of 10. That is why the flag is keyed on the arena, not on its hazards. v1.1's own attempt (a pinwheel layout) was stuck 13–39 s on all 10 seeds. The lane-discipline work also measured these and dropped them (40 seeds each, neutral or worse): a turn cost in route choice (15 m for a U-turn in the open, 50 m in a lane, with 25% hysteresis on the first hop; the same costs on target and box choice were much worse); freezing target, box and aim while turning; a longer target hold (180 ticks) or keeping a box until another is 35% nearer; a progress grace after a turn; capping the escape at 6 or 8 m/s; judging U-turn room at a fixed 4, 6 or 8 m/s instead of max(speed, 8); lanes limited to walled ones; keeping the leave point across consecutive leaves. Next levers: the turn itself near the void (reverse out first, then turn) on Sky Docks, and the outer-road corners on Lava Isle where a kart overshoots the corner box.

**Lock Yard (P2-1)** (`sim/world/LockYard`, arena id 3, protocol 6 in ADR-004): a drained canal lock yard, an 84 m square inside a 2 m wall, with nothing lethal and nothing overhead.
- **The deck:** the keeper's deck in the middle, 24 m square and 3 m high, sloped at 18.4° on all four sides and corners down to a 42 m foot; the landmark, a 2 m square gate tower 9 m tall, in its middle.
- **The basins:** between the deck's foot and each wall a drained lock basin, 21 m wide, 24 m long and 2.5 m deep (a hole in the ground, so a lane below the yard), with a ramp across its full width at each end; the deck's slope drops into it on its inner side. 21 m is wider than the 13.2 m U-turn; a 14 m version stuck its bots.
- **The yards:** in each corner a 30 m yard that holds the ends of two basins and the foot of one of the deck's corners, with a 45° wall across its corner. A kerb on the deck's foot beside each basin ramp's top (8).
- **Spawns and loot:** 8 spawns, two per yard, one into a basin and one up the deck's corner; 16 boxes on three levels: 4 on the deck, 8 in the yards and one on each basin's floor.
- **Symmetry:** four-fold; the north quarter is written out and turned about the centre (a swap and a negation, so the same bits on any machine). 16 bodies. `LockYardTest` (9 cases) checks that every zone has at least 3 exits, that no place a kart may turn is narrower than 13.2 m and the quarter-turn symmetry. `NavGraph::digest()` pinned: `0xebb09f5ceb66a8d4`.

**Measured** (normal bots, 180 s, v1 rules).
- **Over 40 seeds:** Lava Isle, now with its outer-road boxes, from 23 to 26 of 40; Sky Docks from 19 to 24 of 40.
- **Soak-10:** Lava Isle 5 of 10 and Sky Docks 7 of 10 (the same driving passes different seeds: over 40 seeds both improved); Lock Yard 7 of 10, its misses a loiter of 15.08 s (seed 3) and stuck runs of 7.37 s (seed 6) and 15.55 s (seed 10), with 0 environment deaths and all 8 weapons used.
- **The gate (R-M4-2):** seeds 1–3 pass on every arena; on Lock Yard, seeds 1 and 2 pass and seed 3 misses, which the rule allows. `check-all.sh`'s soak step runs `bot_soak normal lock-yard` beside the other arenas, and `test-gates.sh` checks its line.

**The known weakness:** bots still sometimes take 5–15 s to turn round in tight spots, so no arena reaches the research's Soak-10 target of 9 of 10. **The levers left:** the research's soak additions (the position of every stuck run and wreck, pickups per box, the time to first damage), so that the next change aims at the places bots actually stall; and, only if that evidence asks, the arena levers in "v1.1 as built" (Lava Isle's ramp-nook fans, Sky Docks' bridges widened to 13.2 m, a four-wharf ring).

## Alternatives considered

### Hand-placed waypoint graphs per arena
- **Pros:** no dependency.
- **Cons:** laborious, fragile on multi-level arenas, and goes stale whenever an arena changes.
- **Rejected:** our arenas are built from data, so navigation should be too.

### Detour pathfinding at runtime, or DetourCrowd steering
- **Pros:** standard tools.
- **Cons:** per-query cost at runtime, and crowd steering assumes agents that can move in any direction, not cars.
- **Rejected:** a capped next-hop table is cheaper. Pure pursuit is made for car-like steering.

### Baking the graph offline into the binary
- **Pros:** no Recast at runtime.
- **Cons:** a build step that has to re-bake whenever an arena changes.
- **Deferred:** generating at load is fast for capped graphs. Revisit only if load times or arena sizes grow.

### Machine-learned bots (Unity's Karting Microgame uses ML-Agents)
- **Rejected:** a training pipeline, behaviour that is hard to debug, and difficulty that is hard to tune.

## Consequences

**Good:**
- **Bots for any arena come for free** once its geometry exists; danger zones are excluded automatically.
- **Bots double as load and soak clients** for tests and CI.
- **No bot mispredictions** on a stable link up to about 150 ms RTT (M1 asserts zero at 120 ms). With jitter and loss, there is a measured, reported rate: bursty, about 0.34% of (client, bot, tick) triples on average in M1.

**Costs:**
- **A 200 ms reaction floor** for all bots, so difficulty comes from accuracy, item skill and target choice rather than raw speed.
- **One more vendored dependency** (Recast/Detour), built from our own target; the S0 spike confirms its MinGW build.
- **Arena features must declare their endpoints and kill volumes,** which they need to do anyway.
