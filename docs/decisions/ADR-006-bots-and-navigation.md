# ADR-006: Server-side bots on a Recast navmesh reduced to a capped next-hop graph

## Status
**Accepted** on 2026-10-26.
- Spike S0 passed: Recast/Detour builds from our own source-glob targets with 0 warnings in both containers, and its test suite passes on Linux and under Wine.
- The owner approved the direction.
- `Recast.cpp` references `cosf`. That is acceptable because Recast runs only on the server (see below).
- **Amended on 2026-11-03** (M1 planning, review finding 3): the no-misprediction claim holds on a stable link only. With jitter and loss, the rate is measured and reported (see Timing and difficulty).
- **M1 measured it (2026-11-24):** on a flat link at 120 ms the bot-guess count is 0 at every fire cadence; at 150 ± 20 ms with 2% loss the rate is bursty, 0.03% to 0.88% across seeds 1–3, and about 0.34% on average (see Timing and difficulty).

## Date
2026-10-23 (revised 2026-10-26 after adversarial review; amended 2026-11-03)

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
