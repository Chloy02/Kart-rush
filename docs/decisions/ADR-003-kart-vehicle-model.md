# ADR-003: Karts use our own deterministic arcade integrator, not engine rigid bodies

## Status
**Accepted** on 2026-10-26.
- Spike S1's correctness criteria all passed.
- Its cost run passed every budget except one: the densest-geometry step at p95 (113 µs against 100).
- That case is now an **M1 acceptance test** (see the results at the end). The budget is unchanged.

## Date
2026-10-23 (revised 2026-10-26 after adversarial review)

## Context

**The feel to hit** ([teardown](../research/01-smash-karts-teardown.md)):
- Only four inputs: throttle, brake/reverse, steer, fire.
- "Drift predictably around corners" and "super responsive".
- Not fast; strong reverse.
- Air only from ramps and jump pads, with forgiving landings.
- **Solid kart-vs-kart pushing, enough to shove someone off a ledge.**
- Smashed karts flung and flipped.

**What the netcode needs** (ADR-004):
- Clients restore and replay the whole world: about 12 ticks per correction at 150 ms RTT and about 19 at 250 ms, 30 times a second.
- So the step must be cheap, and the same inputs must give the same result.

**What shipped games do** ([research](../research/03-kart-physics-netcode-and-bots.md)):
- Mario Kart Wii (Kinoko) and Photon's Quantum Karts use **custom kart dynamics** on top of collision queries.
- Rocket League and SuperTuxKart wrap Bullet bodies in arcade forces and **script** bumps and explosions.

## Decision

### Kart state

A kart is a plain `KartState` struct of fixed-width fields (ADR-002, rule 1). It holds:
- position, orientation, linear and angular velocity;
- the four suspension compressions, contact flags and surface;
- integer-tick timers for boost, stun, freeze, invulnerability (including the spawn shield) and respawn;
- health, weapon, ammo, charge and cooldown;
- the **last attacker and tick**, for kill credit when a push ends in lava or the void;
- life state: `Driving` or `Wrecked`.

### The step is phase-major

Each phase runs for **all** karts before the next phase starts, in id order, and reads only data the previous phase finished. No kart gets ahead of another within a tick, so contact outcomes depend on id only through the seat as the last tie-break of exact ties (kart pairs at bitwise-equal positions, entity hits at equal fractions, a mine touched by two strangers at once).

1. **Inputs.** Apply each kart's `InputCmd` for this tick. Humans and bots are identical here; tick tagging is defined in ADR-004.
2. **Drive and forces**, from the state at the start of the tick:
   - Acceleration curve (no gearbox); steering that depends on speed (a turn-radius-by-speed table).
   - **Wheel probes:** four sphere casts against the arena, giving suspension compression, ground normal and surface. Two rules from S1 prevent karts being launched (scraping a railing hit 102° roll without them):
     - probe hardpoints lie *inside* the chassis shape;
     - probe hits that *start* overlapping geometry are ignored.
   - **Landing assist:** after ≥ 6 airborne ticks, rebound speed along the ground normal is capped at 0.5 m/s for 15 ticks. S1: springs alone bounced 0.35–0.42 m off a 3 m drop, at every setting in the 2–4 Hz range, because springs only push.
   - Gravity, suspension spring and damper.
   - **Lateral grip** from a curve over the slip ratio `side / (side + forward)` (Rocket League's formula). A predictable drift *emerges* at speed, and grip drops under throttle, which rewards the original's "W-tap" skill.
   - Drag and speed-proportional downforce.
   - In the air: self-righting torque, a pitch/roll limit, and pull-to-ground when barely airborne.
   - Speed clamps; reverse is capped at about 60% of forward speed.
3. **Arena sweep.** Each kart's displacement is swept against the arena: collide-and-slide, at most 3 iterations, by **our own `CastShape` loop.** S1 chose it: `CharacterVirtual` snagged 12–14% on seams between separate bodies at Jolt's default settings, and depends on Jolt internals such as its hit cap and sort. Walls give zero tangential friction, a small speed penalty and a push-away. Landing smooths the up-vector onto the ground normal.
4. **Kart-vs-kart.**
   - Every pairwise separation (chassis capsules; 8 karts = 28 pairs) is computed from the **same** post-sweep positions (Jacobi; 2–4 iterations).
   - Equal masses exchange momentum.
   - A **scripted bump impulse** follows, with a 0.25 s cooldown and speed-dependent restitution, so fast hits push but never launch.
   - **Each separation displacement is itself swept against the arena,** so a kart shoved into a wall or railing stops at it instead of entering it. A kart blocked by a wall takes none of the separation.
   - **Pairs closing faster than about 22 m/s are sub-stepped to their first contact,** and that contact's normal is used. S1: separating from post-sweep positions alone let karts ride over each other above about 54 m/s closing.
   - Jolt's character-vs-character collision is not used.
5. **Entities and weapons** (ADR-004):
   - Projectiles, splash, mines, pickups and rams are detected with **swept** tests, so contact at buff speed can't be missed between 60 Hz ticks.
   - Damage is **collected from the pre-tick state and applied simultaneously** (two phases).
6. **Life cycle.**
   - At 0 HP a kart becomes `Wrecked`: no collision, no input.
   - Its tumbling wreck is a **cosmetic** animation. It is never simulated, so it can't desync.
   - After about 3 s it respawns at a spawn point the server chooses **at the death tick**. That point travels in the match state, not in the kill event, and reaches clients in the next snapshot, so it's known long before the respawn.
   - **M3 (2026-12-08, D9 of the [M3 plan](../superpowers/plans/2026-11-26-m3-combat.md)):** the choice is made after every wreck of that tick is applied: of the arena's spawns, the one whose nearest live enemy is farthest away. It is stored in `MatchState`, which the snapshot's match section carries; `KartWrecked` does not carry it (ADR-004, "M3 combat values").

### Handling is data, separate from visuals

All handling numbers live in one `HandlingDef` table. Every cosmetic kart shares the same preset, so nothing you can buy changes performance (the original's "no pay-to-win" pillar).

### Starting numbers (S1-tuned; play-testing refines them)

| Quantity | Value |
|---|---|
| Top speed | 20 m/s (25 boosted) |
| Acceleration | 21·(1 − (v/20)²) m/s² with drag compensation. 0 → 95% of top speed in 1.73 s. |
| Brakes | 30 m/s² (6.2 m from 20 m/s) |
| Reverse | Capped at 12 m/s (60%) |
| Gravity | 1.75× |
| Suspension | 3 Hz, damping ratio 0.7; rest length 0.35 m; probe sphere radius 0.30 m; ride height 0.60 m |
| Chassis | Capsule, radius 0.45 m, length 2.0 m |
| Grip | Multiplier by slip ratio 0 / 0.15 / 0.35 / 0.6 / 1 → 1 / 0.95 / 0.70 / 0.45 / 0.35, times 34 m/s²; −25% at full throttle. **Drift emerges at speed:** at full steer, slip is 0.03 at 10 m/s and 0.62 at 20 m/s. Turn radius 6.2 m at 10 m/s, 9.6 m at 20 m/s. |
| Bumps | Restitution 0.55 at ≤ 4 m/s closing, falling to 0.10 at ≥ 30 m/s. Scripted bump 2.0 + 0.10 × closing speed (max 5 m/s, split between the karts). 15-tick cooldown per pair; 4 Jacobi iterations. |
| Walls | Zero friction along the wall; a 10% speed penalty scaled by impact speed; push-away of 0.15 × impact speed (max 2 m/s) |

### Measurement tool

`kartrush --handling-test` runs headless and prints JSON:
- 0→top time, braking distance, reverse speed;
- turn radius by speed;
- the speed at which drift starts;
- jump distance off a reference ramp;
- the push distance and the scenario results below;
- µs per tick.

Tests pin these numbers so handling can't drift by accident.

### Spike S1 (before committing)

A throwaway prototype, measured on the i7-1185G7 dev laptop on a single thread.

| Area | Pass criteria |
|---|---|
| **One kart** | Ramps of 15–35° and ramp lips; triangle seams at 20 m/s lose < 5% speed; no fall-through on a multi-level bridge at 25 m/s; a 3 m drop settles within 0.5 s with bounce under 0.2 m; a 30° wall run at 25 m/s slides with no penetration over 2 cm. |
| **Several karts** | **Side push off a 1 m ledge** at 10 and 20 m/s (push distance recorded and tuned to a target). **Wall pin:** a kart driven into a wall by another at top speed, penetration < 2 cm, no tunnelling through a 0.2 m railing. **Head-on** at twice top speed (closing speed): no tunnelling. **8-kart pile-up:** resolves within 0.5 s, no kart faster than 1.25× top speed afterwards. |
| **Netcode** | **Rollback equivalence with quantisation** (ADR-004): save, step N, restore, step N, and the hashes must match, *including* any `CharacterVirtual` state. `CharacterVirtual`'s contact order must be deterministic. The scenarios above replayed by a predicted client under netem at 150 ms RTT: correction size recorded, target p95 < 0.5 m during pushes. |
| **Cost** | **Step ≤ 100 µs typical** (8 karts + 20 live entities) and **≤ 150 µs worst case** (8 karts + the 64-entity cap). **Worst-case correction ≤ 3 ms** (19 replayed ticks at 250 ms RTT). The same numbers are ADR-004's budgets. |

**Each failure has its own fallback:**
- `CharacterVirtual` snags, orders contacts nondeterministically, or breaks rollback equivalence → our own `CastShape` collide-and-slide loop.
- Cost over budget → cut work per kart (fewer probes, a simpler chassis shape). Not option (a), which costs more per replayed tick.
- Pushes or pile-ups can't be made to feel solid with our own resolution → option (a), recorded in a new ADR together with its measured replay cost.

### S1 results (2026-10-26)

Evidence: `spikes/s1/logs/FINAL_default.log`; 87 checks passed.

| Criterion | Result |
|---|---|
| One kart | **PASS** with our own sweep:<br>• ramps of 15/25/35° jump cleanly and land flat;<br>• 0–0.8% loss across seams (< 5% required);<br>• no fall-through on the bridge;<br>• a 3 m drop settles in 0.33 s with a 1 mm bounce;<br>• a 25 m/s wall run slides with 0 mm penetration.<br>`CharacterVirtual` **failed** seams between separate bodies: 12.1% and 14.3% loss. |
| Several karts | **PASS:**<br>• ledge push carries the target 8.2 m at 10 m/s and 11.9 m at 20 m/s, and both are pushed off;<br>• wall pin: 0 mm into the 0.2 m railing;<br>• head-on up to 80 m/s closing (after the sub-stepping fix);<br>• 8-kart pile-up resolves in 0.067 s, with a peak of 20.8 m/s afterwards. |
| Determinism | **PASS:** identical per-tick hashes across runs and processes. Permuting kart ids changes nothing, bit for bit. |
| Rollback with quantisation, 19 ticks | **PASS, bit-exact.** This includes a client that mispredicted 3 karts and restores the server's quantised bytes. A control with deliberately unsaved state fails, as it must. |
| Predicted client under netem | Moved to M1, because it needs the netcode: 8 karts through `MatchServer` and predicted clients over loopback with injected 150 ms latency. |
| Cost (median of 3 runs, one pinned core of the i7-1185G7, light desktop apps open) | Our sweep, step p95 against the budget:<br>• open arena: 72 µs (20 entities, ≤ 100) and 101 µs (64, ≤ 150);<br>• railed deck: **113 µs (20, ≤ 100), FAIL**, and 139 µs (64, ≤ 150).<br>Means are 64–116 µs. **Worst-case correction p95 is 1.3–2.7 ms, inside the ≤ 3 ms budget everywhere** (p99 reaches 3.6 ms only on the deck with 64 entities).<br>**Action:** "deck, 20 entities, step p95 ≤ 100 µs" is an M1 acceptance test, with a profiling pass. The levers are cheaper probes on flat ground, skipping sweep iterations when there's no contact, and reusing broadphase results within a tick. If M1 can't reach it, the cost fallback above applies. |
| Cost, re-measured in M1 (2026-11-24; `scripts/bench-sim.sh`: the release build, median of 3 runs pinned to core 2 of the i7-1185G7, on a quiet machine; that run was on 2026-11-26, with `src/sim` and `src/core` unchanged since 2026-11-24) | Step p95 against the budget:<br>• railed deck, 20 entities, **S1's failing case: 82.9 µs (≤ 100)**, against S1's 113 µs;<br>• open arena, 20 entities: 21.6 µs (≤ 100; S1: 72);<br>• the 64-entity cap: 87.9 µs on the deck and 37.4 µs on the open arena (≤ 150). **The composition** is 32 TestBouncers, 24 TestMines and 8 TestTurrets, which keeps every per-owner cap (4 projectiles, 3 traps, 1 deployable); a refill keeps all 64 live, and the bench fails if one run ends with fewer;<br>• stress, S1's load of 64 bouncers (8 per owner, past the caps, so it cannot occur in play; reported, not gated): 96.9 µs on the deck, against S1's 139 µs;<br>• worst-case correction (restore plus 19 replayed ticks), p95 in every row: at most 1,860 µs (≤ 3,000).<br>**The three levers are kept.** None changes the handling pin (`tests/fixtures/handling-test.json`):<br>1. skip the sweep work when no body is near. Bit-exact;<br>2. keep 16 cached broadphase regions of at most 16 bodies, reused across the kart queries, and a region persists across ticks, not only within one. Bit-exact, and free of query history by construction. It replicates five Jolt 5.6.0 internals, so a Jolt upgrade has a checklist (`third_party/README.md`);<br>3. answer the wheel probe with an analytic sphere-and-plane contact on flat areas derived from the arena's grids. It changes last bits only: it moved the deck golden (`tests/fixtures/sim-deck-600.hashes`) and the pair-ordering constants, and the 60 s soak's corrections went from 11,820 to 11,857.<br>**Contract of lever 3:** a probe that takes the plane's answer lists one hit with `subShape` 0 and a computed `point`, so nothing may read a probe's `subShape` or `point` on flat ground. Flat areas trust the arena's `Grid` descriptions: a future arena's flat grids must have no sanitised triangles and no hidden steps, and holes only through `Grid::holes`. |

## Alternatives considered

### (a) Jolt rigid-body chassis with our own wheel probes (the Rocket League / SuperTuxKart style)
- **Pros:** the solver handles kart-vs-kart contact and tumbling.
- **Cons:**
  - Months of stabiliser tuning, and bumps and explosions get scripted anyway.
  - Rollback needs `SaveState`/`RestoreState` including the contact cache, which costs more per replayed tick.
  - Hidden engine state in every comparison.
- **Kept as the fallback only for the "pushes don't feel solid" failure.**

### (b) Sphere controller (a rolling ball drives a visual kart)
- **Pros:** trivial to build.
- **Cons:** the collision footprint is a ball. Side-swipes, wall scrapes, landing pitch and hit volumes don't match the kart. Drift is only visual.
- **Rejected:** wrong for a game whose fights hinge on collisions.

### (c) Full wheeled vehicle (Jolt `VehicleConstraint`)
- **Pros:** realism.
- **Cons:** engine, gearbox, differential and tyre-slip state to roll back and tune. Drift is hard to make forgiving. Rocket League removed its gearbox and longitudinal friction.
- **Rejected:** fights the arcade feel.

## Consequences

**Good:**
- **Full control over feel**, with every knob explicit and measurable.
- **The sim is a pure function of (state, inputs).** It is easy to test, replay, roll back and snapshot.
- **Contact outcomes depend on id order only as the last tie-break of exact ties** (the seat, for bitwise-equal kart positions, equal entity-hit fractions, and a mine touched by two strangers at once).

**Costs:**
- **More up-front code:** collide-and-slide, Jacobi kart-vs-kart resolution with swept separation, swept entity tests, and the arcade stabilisers.
- **No physically emergent tumbling or stacking:** wrecks are cosmetic, as in every kart game we studied.
- **Tuning needs tools:** the `--handling-test` harness and the S1 scenarios are part of the work, not extras.
