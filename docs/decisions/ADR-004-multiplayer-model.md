# ADR-004: Server-authoritative simulation; clients predict the whole world and roll back

## Status
**Accepted** on 2026-10-26.
- The model rests on bit-exact rollback with quantisation, which spike S1 proved, including a mispredicted client restoring the server's bytes.
- The owner approved the direction.
- The budgets below are acceptance tests: the M1 loopback test with injected latency, and the M5 netem gate (ADR-005).
- **Amended on 2026-11-03** (M1 planning): the down budget now applies to the worst 1 s window of real traffic, and the synthetic every-tick worst case has its own ceiling (see Budgets).
- **Revised on 2026-11-04:**
  - every snapshot is a complete world state;
  - the packet limit is enforced by mechanism;
  - the gate assumes one projectile per 15 ticks per seat.
- **v1.2 (2026-12-17): protocol 6.** Lock Yard joins the arena table as id 3 (`lock-yard`; still a u8), so `kProtocolVersion` goes from 5 to 6: a 1.1 peer, which knows ids 0–2 only, is refused with a version mismatch, and a 1.1 server is not listed on the LAN. The wire format is otherwise unchanged; `LobbyWireTest`, `WalkingSkeletonTest` and `MatchSectionTest` are re-pinned for the new version.
- **v1.1 (2026-12-17): protocol 5.** Sky Docks' and Lava Isle's geometry changed, and every client predicts on the simulation the server runs, so `kProtocolVersion` goes from 4 to 5: a 1.0 peer is refused with a version mismatch, and a 1.0 server is not listed on the LAN. The wire format is otherwise unchanged.
- **M7 hardening (2026-12-16):** the Boomer's charge is the sim's own count of the ticks fire is held, never the `InputCmd::charge` a client sends, which stays on the wire, ignored (protocol 4 is unchanged); and a dedicated server ends a match once no human is left in it. See "M7 hardening".
- **M6 content (2026-12-16):** protocol 4 widens four snapshot codes from 3 to 4 bits for v1's 8 weapons and carries each player's kart look; the four new weapons resolve as the mechanisms below say. The v1 gate holds the budgets with all 8 weapons: down peak 123.2 kbps. See "M6 content values".
- **M5 online (2026-12-15):** ENet behind the transport interface, protocol 3 with the lobby, and the netem gate on real ENet sessions. **Amended:** a predicted wreck is no longer shown immediately, but once it is certain or the server confirms it, and a false wreck is now a shown wreck that is undone (D14). Rotation corrections are smoothed (D15). See "M5 online values".
- **M4 bots (2026-12-14):** bot inputs travel as relayed inputs, like any remote kart's, within the budgets. The bot net gate measured a down peak of 126.3 kbps. See "M4 bot values".
- **M3 combat (2026-12-08):** protocol 2, two-phase damage, ties by PCG draw, and the spawn carried in state, not in the kill event (D9). The combat gate holds the budgets: down peak 120.6 kbps. See "M3 combat values".
- **M2 presentation (2026-11-26):** the game draws one tick behind the newest prediction (D10), and orientation smoothing waits for M5 (D9). See "M2 presentation values".
- **M1 budgets tested (2026-11-24).** M1's loopback gates pass (virtual time, seed 1):
  - 8 clients at 150 ± 20 ms with 2% loss: down peak 188.9 kbps (≤ 256), up peak 34.6 kbps (≤ 48), replay P95 14 ticks, no visible jump above 0.5 m;
  - 4 clients plus 4 server seats: down peak 196.5 kbps;
  - at 250 ms: replay P95 18 ticks against a gate of 19, and 0.336 visible jumps per 10 s (reported);
  - the fire-spam stress, one projectile every 2 ticks per seat: down peak 310.7 kbps (8 clients) and 339.0 kbps (4 plus 4), reported against the 256 ceiling as the amendment says; the caps, the event channel and the packet limit hold;
  - the 180 s `--sim-match` soak: `budgets_ok` is true, down peak 138.2 kbps at its default cadence (see M1 implementation values).
  - The step and correction budgets are ADR-003's M1 row: the dense-deck step p95 is 82.9 µs against 100.
  - **Still open:** the netem gate on real ENet sessions (M5).

## Date
2026-10-23 (revised 2026-10-26 after adversarial review; amended 2026-11-03, 2026-11-04 and 2026-12-17)

## Context

**Why HillRush's online model can't be reused.** In HillRush:
- Each client simulates only its own car and broadcasts snapshots.
- Cars pass through each other, so nothing needs to agree.

In a kart-battle game, karts collide and weapons hit, so **every outcome must agree for everyone**.

**The original's evidence.** Smash Karts runs on Photon PUN 2: clients own their karts, and a relay forwards messages. Its most persistent player complaints are exactly that model's failure modes ([teardown §9](../research/01-smash-karts-teardown.md)):
- inconsistent hits;
- trade kills;
- visible cheating.

**Real games compared** ([research](../research/03-kart-physics-netcode-and-bots.md)):
- Rocket League and SuperTuxKart: server authority, with clients predicting the whole world.
- Source and Overwatch: predict your own player, interpolate the others.
- GGPO/Quantum: lockstep or rollback.
- Mario Kart Wii and PUN: client authority.

## Decision

### Who runs the match

- **One `MatchServer`** (in `net`, built on `sim`) owns the authoritative match. **The server never rewinds.**
- **Inside the host's game** (LAN and friend rooms):
  - `MatchServer` runs **on its own thread with a fixed-step clock**, with its own ENet host and its own Jolt world.
  - The host's own client connects through an **in-process loopback transport** that implements the same transport interface as ENet.
  - So a hitch in the host's rendering (a shader compile, alt-tab, a window drag) can't stall the match for everyone.
- **As `kartrush-server`**, the headless dedicated server, for internet play without a player acting as host (ADR-005 specifies it).
- **The lobby is new work.**
  - HillRush's room *behaviour* carries over: ready flags, version handshake, rejection messages, LAN discovery, join by address.
  - Its code doesn't: HillRush's `Online` class calls ENet directly, and the host isn't a peer.
  - The lobby is rebuilt on the transport interface.

### Clients predict the world (the Rocket League / SuperTuxKart model)

**Inputs are tagged with a tick**
- Each `InputCmd` (steering, throttle/brake, fire held; about 4 B) carries **the server tick it is meant for**.
- Clients send every tick, unreliably, with all unacknowledged inputs (≤ 12; an input that repeats the previous one costs one bit).
- **The server applies exactly the input tagged for each tick.**
  - **Missing input:** the server repeats the previous **levels** (steering, throttle, fire held), never edges.
  - **Late input** (its tick has passed): its button edges merge into the next unprocessed tick. A press is OR-ed in; a release is kept with its charge.
- Each snapshot tells every client which of its inputs was applied at tick S, or whether a repeat was used. The client replays with exactly what the server used.

**Running ahead of the server**
- Each client runs `RTT/2 + input buffer + 1 tick` ahead of the server.
- The server reports how early each client's inputs arrive (the target is 1–3 ticks). The client speeds up or slows down its simulation by up to ±5% to hold that target.

**What the server sends: one packet per tick**
- **Even ticks: a snapshot (30 Hz)**, delta-compressed against the client's last acknowledged baseline. It contains:
  - the quantised world state at tick S;
  - the client's input echo;
  - every input the server already holds for ticks after S, from players and bots;
  - **tick-stamped game events, repeated until acknowledged.**
- **Odd ticks: an input-relay packet** with inputs received since the last packet. Other players' inputs therefore reach clients at 60 Hz, as in SuperTuxKart's immediate forwarding, not only every other tick.

**Quantisation on both sides**
- At every snapshot tick, **server and client both replace their live state with `dequantise(quantise(state))`** before stepping on.
- So a client replaying from the snapshot's state computes exactly what the server computes. (SuperTuxKart writes rounded values back into live state on both sides.)
- A state restored from a snapshot is already quantised and is never quantised again, because `quantise(dequantise(q))` is not always `q`: a kart whose rotation has two nearly equal largest components can decode to another code.

**Reconciliation**
1. If the predicted state at S differs from the snapshot, restore S and replay to the present.
2. Inputs used in the replay: the client's own inputs, every forwarded input, and "hold last level" guesses for the rest.
3. Rendering interpolates between ticks and blends away corrections: snap above 2 m, decay below that, ignore under 0.1 m.
4. History is 64 ticks.

### Events, ids and kills under replay

**Events and entity ids**
- Events carry `(tick, kind, stable ids)`. The game's presentation ledger plays each event once, ignores repeats during replays, and fades out predicted events that aren't reproduced (ADR-001 conventions).
- **Entity ids are `(owner seat, spawn tick, slot within that tick)`.** A replay that adds or drops one spawn can't renumber the other entities.

**Wrecks and the kill feed**
- Every kart is wrecked at its predicted kill tick, on both server and client, by the same rules. **Amended at M5 (D14):** the wreck is shown once it is certain or the server confirms it, not immediately; until then the kart is held (see "M5 online values").
- **The kill feed, score and death camera wait for the server's confirmed kill event.**
- A mispredicted wreck is undone by the next correction. How often a *shown* wreck is undone is the "false wreck rate" of the netem gate (M5, D14).

**Respawn**
- The server chooses the spawn point at the death tick. It travels in the match state, in the next snapshot, not in the kill event (M3, D9; see "M3 combat values").
- The respawn delay (about 3 s) is far longer than any supported RTT, so the client always knows the real spawn point in time.

### Weapons: six mechanisms

| Mechanism | Weapons | How it resolves |
|---|---|---|
| **Homing stream / hitscan** | Machine gun, bullets (per round, with spread), turret fire | At the tick the server processes the input; no rewind (Rocket League has no server-side lag compensation). Auto-lock cone; forgiving volumes. Rounds are not entities; tracers are cosmetic. |
| **Straight projectile** | Rockets, nuke, snowball (freezes) | Spawns after a **6-tick (100 ms) wind-up**; swept sphere |
| **Lobbed, hold-to-charge** | Cannon balls, sticky timed bomb | Charge = ticks held (edge-safe inputs above). The wind-up starts at release. A sticky bomb attaches as (entity id, local offset) and keeps its timer; if its carrier is wrecked, it falls off. |
| **Dropped trap** | Mines, fake loot box | Spawns at its tick; triggered by a swept overlap; harmless to its owner and team |
| **Ramming buff** | Spiky, invincibility | Timers in `KartState`; contact found by swept capsule pairs |
| **Deployable** | Turret | A sim entity. It targets the nearest enemy, scanning in id order, with line of sight from sorted queries. That is fully deterministic, so clients predict it like everything else. |

**Entity caps** (deterministic, so the budgets below hold):
- At most **64 live entities**.
- Per owner: **≤ 4 projectiles in flight, ≤ 3 traps** (mines and fake boxes together), **≤ 1 deployable**.
- Exceeding a cap despawns that owner's oldest entity of the same class.
- Loot boxes are arena fixtures with respawn timers, not entities.

**Wind-up coverage, stated honestly.**
- An observer learns of a shot about `RTT_observer + Δbuffer + ≤ 1 tick` after the shooter's tick.
- **A 100 ms wind-up fully hides pop-in for observers up to roughly 75–100 ms RTT.**
- Beyond that the projectile appears late by about `RTT − 100 ms`: about 50–67 ms at 150 ms RTT, or about 2 m of rocket. It is drawn catching up from the muzzle over 100 ms.
- The shooter never sees pop-in.

**Same-tick rules** (never decided by id):
- **Damage happens in two phases.** All hits are computed from the pre-tick state, then applied together. A trade kills both karts, and each gets credit.
- **Mutual rams are symmetric:** both outcomes or neither. The exact per-weapon rule goes in the design spec.
- **A spawn shield or invincibility beats a ram.** The rammer gets no kill.
- **Contested loot box:** the winner comes from a seeded rotation, `hash(matchSeed, tick)`, never the lowest id.
- **Kill credit for lava and void deaths** goes to the last attacker within 3 s (stored in `KartState`).

### Bots

- Bots run only on the server.
- They plan **12 ticks (200 ms) ahead**, and their inputs are forwarded like any player's (ADR-006). **On a stable link, that prevents bot mispredictions for observers up to about 150 ms RTT.** With jitter and loss some late relays are guessed, at a measured rate (ADR-006). Beyond that, bots are corrected like remote players.

### Transport

| Item | Choice |
|---|---|
| Library | ENet (pinned master `5a9c537`, verified), behind our transport interface; private to `net/*.cpp` |
| Channels | 0 reliable (lobby and control only), 1 unreliable (inputs up, input relays down), 2 unreliable (snapshots). Events travel only in snapshots, so they stay aligned with ticks and avoid reliable-channel head-of-line blocking. |
| MTU | Every packet stays under ENet's 1392 B MTU; oversized unreliable packets would otherwise be fragmented reliably. A full snapshot is split into up to three parts, and the payload cap per packet is 1,360 B (see Budgets). |
| Throttle | Configured (`enet_peer_throttle_configure`) so ENet doesn't silently drop snapshots as RTT rises |
| Ports | UDP 47830 (LAN discovery) and 47831 (game), both configurable |
| **Internet hosting** | ENet is IPv4-only with no NAT traversal. **A home host must forward UDP 47831.** A host behind carrier-grade NAT can't host at all. They can use a dedicated server on a machine with a public IPv4 address, or a VPN overlay (Tailscale, ZeroTier), as HillRush's README documents. The game explains this in its UI. Port mapping (UPnP) or IPv6 would mean a transport change behind `net`. |

### Budgets

The netem gate (ADR-005) measures these **on the i7-1185G7 dev laptop**: wire bytes (payload plus 40 B per packet) and times, each as its row defines it.

| Budget | Target |
|---|---|
| Down per client | **≤ 256 kbps in the worst 1 s window of real traffic** (delta snapshots plus input relays), gated with every seat firing a projectile every 15 ticks. **≤ 384 kbps in the synthetic every-tick worst case:** every snapshot carries 8 kart deltas, 32 moving projectiles, a burst of new spawns, turrets, match state with clock, scores, loot-box timers and RNG, 32 events, 7 bot seats × 12 distinct held inputs and every seat's applied input. M1's bit-level estimate for that case is about 1,350 B per snapshot plus a 112 B relay, about 370 kbps. Every packet ≤ 1,360 B, enforced by mechanism (see below the table). Traps at rest send nothing. (Amended 2026-11-03 and 2026-11-04.) |
| Full snapshot (on join, or after a lost baseline) | **Bit-packed** (Gaffer-style, as are all snapshots): about 1.6 KB of world state at the entity cap, or about 2.2 KB with M1's input and event sections, so over the MTU. Byte-aligned it would not fit: S1 measured 1,269 B at 20 entities and 2,633 B at 64. Sent in **up to three parts**, each under the MTU, and used only when all of them arrive. At most one per second per client, except as the oversize fallback (see below the table), and except for a client that has never acked a snapshot, which gets its full set again after `min(1 s, its event outbox's resend timeout)` (the 2026-11-09 amendment, ruling R19). |
| Up per client | ≤ 48 kbps worst case (M1's InputUp worst case is 51 B per packet); about 29 kbps typical. Each input that repeats the previous one costs one bit. |
| Sim step | ≤ 100 µs typical (8 karts + 20 live entities); ≤ 150 µs worst case (the 64-entity cap); single thread (= ADR-003 S1) |
| Correction | ≤ 3 ms worst case (19 replayed ticks × 150 µs at 250 ms RTT). Typical replay cost: about 3.6% of a core at 150 ms RTT, 5.7% at 250 ms. With ADR-001's ≤ 13 ms render budget, a frame still fits in 16.7 ms. |
| Visible corrections (provisional) | After smoothing, the local kart jumps more than 0.5 m at most once per 10 s, at 150 ± 20 ms RTT with 2% loss. S1 and the netem gate set the final number. |
| False wrecks (provisional) | ≤ 1% of shown wrecks are undone (amended at M5, D14: of predicted wrecks before) |
| Windows vs Linux | A Windows client on a Linux server: ≤ 1.5× a Linux client's correction rate (ADR-002) |
| RTT | Good ≤ 150 ms; playable ≤ 250 ms. Beyond that, input delay is added to cap the rollback depth. |

**Amendment, 2026-11-03, revised 2026-11-04 (M1 planning: review finding 12, then the cycle-2 review).**
- **Before:** the down row budgeted the worst case itself at 256 kbps, from a recount of about 880 B per snapshot (about 211 kbps, plus about 21 kbps of relays).
- **What changed:** once M1 specified the bit-level format and counted inputs and events in the worst case, the estimate became about 370 kbps. That case cannot last a whole second:
  - the event outbox sends each event once;
  - spawns are bounded by cooldowns and the entity cap;
  - bots' 12-tick plans rarely change on every tick.
- **Now:** the number players feel, 256 kbps, applies to the worst 1 s window of real traffic.
  - M1 gates it with every seat firing a projectile every 15 ticks (4 per second), with and without server-driven seats.
  - Weapon tuning (M3) keeps every projectile weapon's cooldown at 15 ticks or more, or re-runs the gate at its own cadence.
  - Faster fire is a stress test: it must still respect the caps, the event channel and the packet limit, and its bandwidth is reported, not gated.
  - The synthetic every-tick case has its own 384 kbps ceiling, a tripwire against the format growing.
- **Every snapshot is a complete world state.** Clients restore the server's state bit-exactly, so no remedy may leave an entity out of a snapshot: an omitted entity would decode as its baseline and turn every such snapshot into a state mismatch. That rules out a priority accumulator.
- **The 1,360 B packet limit is enforced by mechanism, not by margin:**
  1. events that do not fit wait for the next snapshot (the outbox resends them anyway);
  2. a delta whose world state alone exceeds the limit is replaced by a full snapshot in parts, even within the one-per-second rule.
- **If the sustained gate fails,** apply the remedies in this order:
  1. stop resending held inputs the client has acked (delta-code them against the baseline);
  2. cap the events per snapshot and leave the rest to the outbox;
  3. encode moving and newly spawned entities as residuals against a deterministic prediction: the baseline advanced by its velocity, or a new projectile from its owner's muzzle.
- **Raising the 256 kbps budget** needs another amendment.

**Amendment, 2026-11-09 (M1 Task 22a review; owner-delegate ruling R19).** This amendment covers only a client that has never acknowledged a snapshot.
- **The rule:** such a client gets its full set again after `min(1 s, its event outbox's resend timeout)`, not after a whole second.
- **Unchanged:** once a client has acknowledged any snapshot, the one-full-set-per-second rule applies as before, for example to a baseline lost later in a match.
- **Why:**
  - A join full set lost on the wire left that client with no baseline. Under the one-per-second rule the server skipped about 33 snapshots (1.16 s), while the client's event outbox kept filling at about 8 events per tick in the fire-spam stress, so the outbox overflowed. That happened in about one run in three at 2% loss.
  - Clients whose join arrived matched the capacity model: about 87 events pending on average, with peaks of 137–178 against the 192 gate.
  - With the shorter retry, the failing runs measured 0 overflow and peaks of 156–161.
- **Cost:** a client that never acknowledges (gone before the server times it out) receives a full set (about 2.2 KB in 2–3 parts) every resend timeout.
  - Before any RTT sample, that timeout is about 283 ms, which rounds up to 300 ms on the even-tick grid.
  - That makes about 3.5 full sets a second, roughly 60 kbps, well within the client's 256 kbps budget.
  - It lasts only until the join completes or the client times out.
  - Measured in the Task FX review.

### M1 implementation values (2026-11-24)

The sections above give no number for these, so M1's plan fixed them, and its controller approved them under the owner's delegation (ruling O3). Changing one is a budget or protocol change, so the owner is asked first. The protocol version is 1.

**Wire and limits**
- **Packet payload cap:** `kMaxPacketPayload` = 1,360 B, ENet's fragmentation threshold with checksums on (1,392 B MTU, minus 4 B protocol header, 24 B fragment command and 4 B CRC).
- **Wire overhead in the budgets:** `kAssumedWireOverheadBytes` = 40 B per packet, nominal (IPv4 20, UDP 8, ENet about 12).
- **InputUp:** ≤ 55 B (48 kbps ÷ 8 ÷ 63 packets/s, minus 40 B); the format's worst case is 51 B.
- **Snapshot plus relay:** ≤ 986 B per tick pair over the worst 1 s window (256 kbps ÷ 30 minus 2 × 40 B); ≤ 1,520 B in the synthetic every-tick case (384 kbps ÷ 30 minus 2 × 40 B). The format's estimate for that case is 1,347 + 112 = 1,459 B, about 369 kbps: about 4% under the ceiling, 13 B under the packet cap.
- **Oversize:** a delta over 1,360 B even with zero events becomes a full snapshot in parts, counted in `oversizeFallbacks`. A snapshot is never skipped for size.
- **Snapshot input section:** every occupied seat's input applied at S (the receiver's own entry is its echo), plus the held inputs for ticks after S. A relay carries ≤ 4 new inputs per seat.
- **Channels:** `Inputs` is sequenced; `Snapshots` is unsequenced (`ENET_PACKET_FLAG_UNSEQUENCED`). Confirm ENet's duplicate suppression when ENet lands in M5.
- **Quantisation:** S1's scales, except entity velocity at 1/256 m/s (±128 m/s). A state restored from a snapshot counts as quantised at its tick, and replays quantise the even ticks before writing history, because re-quantising is not idempotent (smallest-three flips its index at a y = w tie, at yaw ±90°).
- **Wire widths to respect:** the bump cooldown is a u4 and `bumpCooldownTicks` is 15, its maximum (a larger value wraps silently in a release build); suspension is a u12, about 1 m at 1/4096, against `maxCompression` 0.30 m.
- **Kill height:** y = −100 m. An entity below it despawns, and a kart below it is re-placed at its seat's spawn pose. That keeps every position inside the wire's ±1,024 m. It is a boundary rule, not M3's respawn: no wreck, no delay, no event.

**Clock and client**
- **Lead sample:** once per tick, on the first InputUp whose newest input is that tick: that tick minus the server's next tick, saturated to [−127, 127]. The report is the minimum over the last 30 server ticks, or `kLeadUnknown` (−128) if there were none; clients ignore −128.
- **Dilation:** rate 1 while the lead is in [1, 3], otherwise 1 + clamp(0.02 × (2 − lead), −0.05, +0.05). Resync when the last known |lead| > 16, or when more than 8 ticks are due in one pump.
- **First predicted tick:** S + ceil(SRTT / 16,667 µs) + 3. It uses the full RTT, because S is already RTT/2 old when it arrives.
- **Client RTT:** a smoothed RTT per RFC 6298 (α = 1/8; the first sample replaces the initial value). The first sample is Hello to Welcome, and each snapshot's `echoMs` gives another.
- **Error smoothing:** position offset × 0.9 per tick (half-life about 110 ms).
- **Event delivery:** sent once, then resent if still unacked after the outbox's RTT + 2 ticks (the first RTT sample replaces 250 ms). ≤ 32 per snapshot and ≤ 256 pending per client. The gates hold the high water at ≤ 192. An overflow is counted and fails `budgetsOk()`.
- **Match start:** the server's tick clock starts once `MatchConfig::expectedSeats` seats are occupied. Brains plan ticks 0–11 from the tick-0 state, before tick 0 runs.

**What the gates run**
- **Network profiles:** 150 ± 20 ms RTT is 75 ms ± 10 ms each way with 2% loss each way (ADR-005's netem profile); 250 ms is 125 ms each way with no loss; the flat profile (≤ 120 ms) is 60 ms each way with no jitter and no loss.
- **Test entity kinds:** TestRocket and TestBouncer (projectiles), TestMine (trap) and TestTurret (deployable). A fire press spawns one TestRocket at the press tick, without the 6-tick wind-up, which is a weapon rule and arrives with M3's weapons.
- **Fire phase and shape:** the scripted seats are staggered by seat number. A tap is `Held | Pressed` on one tick, then `Released` with charge 1 on the next.
- **The cadence decision:** `net/integration` cases 1–4 and the real-time gate fire one projectile per 15 ticks per seat (`kGatedFireCadenceTicks`); case 5, the fire-spam stress, fires every 2 ticks; the `--sim-match` soak defaults to every 120 ticks. A bandwidth regression of up to about 25% passes every gate, so bandwidth alone will not catch a mistake in a change that affects it.
- **One seed:** every gate runs at seed 1 only. The integration gates would catch a revert of ruling R19 (the shorter retry for a never-acked client) only because seed 1 happens to lose a join set. That gate is not R19's only guard: three `net/server` unit tests pin it (in `tests/net/MatchServerSnapshotTest.cpp`): full parts every `min(1 s, resend timeout)` with no ack, a lost join set resent after the resend timeout, and the one-per-second rule kept for a client that has acked.

### M2 presentation values (2026-11-26)

The practice screen draws from the client's `renderPose(seat, alpha)`. D9, D10, D15 and D16 are decisions of the [M2 plan](../superpowers/plans/2026-11-24-m2-first-playable.md).
- **Draw one tick behind the newest prediction (D10).** `renderPose(seat, alpha)` blends the smoothed pose at the start of the tick run last with the newest one, by `alpha`: how far the tick clock has got through that tick (HillRush's accumulator alpha). Karts and the camera use the same alpha in a frame. A first sync and a resync snap.
- **Orientation smoothing is deferred to M5 (D9).** M2 smooths positions with the values above (snap above 2 m, ignore under 0.1 m, × 0.9 per tick) and interpolates both position and rotation between ticks. A correction to a kart's rotation shows at once. Practice runs on instant loopback links, so corrections are rare; M5's real links need the smoothing.
- **The ledger fix (M1's N2).** After a backward resync, the event ledger no longer cancels an event and then plays it again. `endReplay` takes a bound and judges only keys before it: a mismatch replay passes its present tick, and a resync passes its first tick.
- **Carried forward:**
  - an unreproduced event that a correction should cancel stays played until a mismatch replay covers its tick, or until R6's 90-tick horizon cancels it (about 1.5 s plus the RTT). M2 presents no events, so M3 decides whether that is fast enough;
  - skipping a stale Play (D16) is M3's work too;
  - the snapshot decoder does not enforce the per-owner entity caps (D15); the entity store's guard keeps the client memory-safe, and a test pins it. Revisit it in M5, when snapshots come from the internet.

### M3 combat values (2026-12-08)

D-numbers and rulings (R) are the [M3 plan](../superpowers/plans/2026-11-26-m3-combat.md)'s, approved by its controller under the owner's delegation. Changing one is a protocol or rules change, so the owner is asked first. Measured values are Task 13's, in virtual time at seed 1.

**Protocol 2** (`kProtocolVersion` = 2)
- **The match section** gains the match block, `MatchState` (96 B in `WorldState`, serialised after `pairCooldown`, so M1's 3,448-byte prefix and its goldens are unchanged). In a delta it is one changed bit, then per seat a u8 score, a u8 deaths and a u3 next spawn, and per loot box (16) a u1 zero, else a u16 ready tick − S.
- **Timers go on the wire as they are,** not predicted (D15). The measured bandwidth below leaves no reason to predict them.
- **Two new event kinds (D10):**
  - `KartWrecked`: the victim, the credited seat or none, and the cause (Stinger, Rocket, Mine, Ram or Void): the cause of the credited attacker's strongest hit;
  - `LootPicked`: the seat, the box and the weapon.
  - Stinger rounds, activations and respawns emit no event: presentation reads them from state. The u3 kind code is now full, so M6 widens it.
  - The server passes every event to the outbox through one wire-form check (`wireFormEvent`).
- **The synthetic every-tick case** with a changed match block sends 1,357 B per snapshot (24 of its 32 events; 8 wait for the next), 371 kbps against the 384 kbps tripwire. With combat off, bandwidth is unchanged within 0.1 kbps.

**The combat switch (D1).** `MatchRules::combat`, false by default.
- False is M1's step, byte for byte: a fire press launches a TestRocket, a fallen kart is re-placed, and there is no damage, clock or loot. Every M1 gate and golden keeps its meaning.
- True replaces M1's kill-height rule: a live kart below y = −100 m is wrecked (`Void`) instead of re-placed (D12).
- Practice, the combat soak and every combat test set it true.
- The match clock is the tick (D3): the match is over once the tick reaches `matchTicks` (by default 10,800, 180 s). After that, inputs are neutral and nothing fires, takes damage, picks up or respawns.

**Two-phase damage, as built.**
- Phase 4b (rams) and phase 5 (weapons fire, entities step) push every hit into one damage list; phase 5c applies them all at once. Nothing reads health in between, so a kart wrecked in a tick still fires in it.
- A trade wrecks both karts and credits both; Spike Ring against Spike Ring wrecks both.
- A shield beats any damage and any ram, and gives no credit. Nothing damages its owner (D7).
- Health is an integer; the Stinger's fractional damage is an integer dither over the round index (D4).
- The credit goes to the attacker with the most damage in the tick (a lethal hit counts as the most). A void death goes to the last attacker within 3 s; a bump counts as an attack.

**Ties are never decided by seat.**
- A contested loot box and a tied credit are draws from the world's PCG stream, which is seeded from `matchSeed` and rolled back with the state. That is the "seeded rotation" of the same-tick rules above.
- Kill outcomes never tie-break: a trade kills both.
- **One exception (R27):** a Stinger target at exactly equal float distance goes to the lower seat. It is not a contest: it can only happen in a measure-zero case, and it is deterministic on every peer.

**The spawn is chosen at the wreck tick and carried in state (D9, R30).**
- At the wreck tick, after every wreck of that tick is applied: of the arena's 8 spawns, the one whose nearest live enemy is farthest away; ties go to the lower index.
- It is stored in `MatchState`, so it reaches clients in the next snapshot, far inside the 3 s delay. `KartWrecked` does not carry it.
- Karts wrecked in the same tick share that tick's spawn (R30). M1's contact rule separates them, and both are shielded.
- A wreck in tick T shows as wrecked in states T + 1 to T + 179; the kart drives at T + 180 with full health and a 120-tick shield.
- A kart that falls after the match's end goes back to its seat's spawn, with no wreck, score or event (R29).

**Presenting events (D16).** Play: effects and sounds at once. Confirm: the kill feed, the banners and the death camera. Cancel: the effect fades. A Play more than 30 ticks stale gets no effect or sound, and its Confirm still feeds the kill feed. The 90-tick cancel horizon stays.

**The combat gate's numbers**
- **The gate** (`net/CombatGateTest`): 8 clients at 150 ± 20 ms with 2% loss, every seat firing every 15 ticks, a 45 s match in a 60 s run.
  - Down peak 120.6 kbps (≤ 256); up peak 33.6 kbps (≤ 48).
  - Every client confirms at least one wreck and one pickup; every client's confirmed `KartWrecked` and `LootPicked` events equal the server's; the final standings agree; no event overflow.
- **The combat soak** (`kartrush --sim-match --combat --clients 8 --seconds 180 --fire-every 30`, in `check-all.sh`'s `soak` step): down peak 122.5 kbps; 30 kills, 64 pickups, all four weapons used.
- Both are well inside 256 kbps, so no remedy applies and D15's predicted timers stay cut.
- **The combat step** (`kartrush --bench-sim --combat`, reported only): p95 16.4 µs, on a dev build on a loaded machine, so indicative. `scripts/bench-sim.sh`'s table does not print this row yet; it is in the JSON.

**False wrecks: reported, for M5.** Predicted wrecks that the server overturned were 14.7% in the gate and 32.4% in the soak, both at 150 ± 20 ms with 2% loss, against the provisional ≤ 1% budget. M3 does not gate them (D16): loopback practice rarely corrects. M5's netem gate judges them, with orientation smoothing and the cancel horizon.

**Still open:** the damage list's dropped count is not surfaced in the step's diagnostics, so no gate checks it (waiting on the owner).

### M4 bot values (2026-12-14)

D-numbers are the [M4 plan](../superpowers/plans/2026-12-09-m4-bots.md)'s; ADR-006's "M4 as built" has the rest.
- **Bot inputs are relayed inputs.** A bot is a seat brain on the server (D1). Each tick S it plans tick S + 12 from the state at S, and its `InputCmd` goes out in the input relay and the snapshot's applied inputs like any other seat's. Clients predict bots like any remote kart and never run one, so nothing on the wire changed: the protocol is still 2.
- **Coarse, held inputs (D9).** Steer on 9 levels with hysteresis, throttle −127, 0 or 127, fire as edges only. `cmdSeq` codes a repeated input in 1 bit and a change in about 20, so held inputs keep the relay small and give a late relay less to guess. In the bot soaks about 0.89–0.90 of a bot's consecutive inputs were equal (D9's target: 0.70).
- **The bot net gate (D18, `net/bot-gate`):** one scripted client firing every 15 ticks and 7 normal bots, combat, 150 ± 20 ms RTT with 2% loss, seed 1, a 45 s match in a 60 s run.
  - `budgetsOk()` holds, including ADR-006's bot budgets and the agreement of every confirmed event and the standings.
  - Down peak 126.3 kbps (≤ 256). Predicted wrecks that the server overturned: 0 of 12.
  - Bot guesses are reported, not gated, as in M1.

### M5 online values (2026-12-15)

D-numbers are the [M5 plan](../superpowers/plans/2026-12-15-m5-online.md)'s, approved by its controller under the owner's delegation; the owner can overrule any of them, D14 first. Changing one is a protocol or rules change, so the owner is asked first.

**Protocol 3** (`kProtocolVersion` = 3 in M5, D5)
- **Six lobby messages,** all on the reliable channel, which the room keeps and never hands the match:
  - `Join`: the version, the build fingerprint, the name and the password (59 B);
  - `LobbyState`: the phase, the countdown, the settings, the recipient's slot, the dedicated and password flags, the server's name, and 8 slots of 19 B (189 B in all);
  - `Ready` (2 B), `Settings` (7 B; the host's, in the lobby only), `StartMatch` (16 B: the arena, combat, the match's ticks, the seed and the recipient's seat) and `ReturnToLobby` (1 B).
- **Three new Reject reasons:** `BadPassword` (3), `LobbyFull` (4) and `Kicked` (5).
- **Welcome grows from 18 to 24 B** with `arenaId`, `combat` and `matchTicks`: the match length that M1 left for M5. The client compares the arena and the combat switch with what `StartMatch` announced, and the length only with combat on (with it off, the length has no effect). A mismatch refuses the match ("the server's match differs"); it is never a desync.
- **Frozen for every later protocol:** `Join`'s first 11 bytes (the type, `protocolVersion` and `buildFingerprint`) and `Reject`'s 2 bytes. The server reads that prefix before it checks the size, so another version's `Join` gets `Reject{VersionMismatch}`, and so does a `Hello` from a peer that never joined (a 0.5 client).
- **The snapshot is unchanged,** so every M1–M4 bandwidth figure and golden holds.
- **Decoders** accept exact sizes only, booleans 0 or 1, enums in range, arena ids in the table (`net/model/ArenaIds`; a u8 on the wire), `matchSeconds` 10–600, `maxPlayers` 1–8 and slots below 8. Names are bytes on the wire; the server makes them printable ASCII, at most 16 bytes (`sanitizeName`), before any other client sees them.
- **M6 has since moved the protocol to 4** (M6 Task 15): u4 event and entity kinds, damage causes 1–9 and weapons 1–8, and a 4-byte kart look at the end of `Join` and in every `LobbyState` slot. The sizes are now: Welcome 24 B, `Join` 63 B (its 11-byte frozen prefix unchanged), a lobby slot 23 B and `LobbyState` 221 B. Discovery replies carry the protocol version, so a protocol-3 server is not listed by a protocol-4 game.

**ENet** (`EnetTransport`, D2)
- **Channels:** 0 Reliable (`ENET_PACKET_FLAG_RELIABLE`), 1 Inputs (unreliable sequenced, ENet's default) and 2 Snapshots (`ENET_PACKET_FLAG_UNSEQUENCED`). CRC32 checksums are on (`enet_crc32`), which `kMaxPacketPayload` = 1,360 B already assumes.
- **The throttle is held open,** `enet_peer_throttle_configure(peer, ENET_PEER_PACKET_THROTTLE_INTERVAL, ENET_PEER_PACKET_THROTTLE_SCALE, 0)`, so ENet never drops snapshots as RTT rises. **Peer timeouts** are 5 s minimum and 10 s maximum, so a vanished peer gives `Disconnected` (the client timeouts M1 left for M5). Both are set at `Connected`, on both ends, because ENet's connect handshake copies the other end's values over the peer's.
- **Limits** (`EnetLimits`): peers = the most players + 2, so there is room to refuse a joiner with a `Reject`; 3 channels; `maximumPacketSize` 4 KiB; `maximumWaitingData` 64 KiB; `duplicatePeers` 8, because friends behind one NAT share an address.
- **The listener's guard:** a token bucket per peer, 120 packets a second with a burst of 60 (a client sends about 63 a second, and up to 8 at once after a catch-up). Unreliable excess is dropped and counted. Reliable excess is delivered, because ENet has already acknowledged it to the sender, and more than 100 such packets disconnect the peer (the close review's M2). A packet over 1,360 B or on a channel above 2 is dropped as malformed and counted.
- **Peer ids:** clients are 1, 2, … in connect order, never reused; the server is 0 to a client.
- **Duplicate suppression** (left open by the M1 values; read in `protocol.c`, not tested): each unsequenced packet carries a 16-bit group number, and the receiver keeps a bitmap of the 1,024 groups of the current window. A group already marked is dropped, as is any group older than the window or more than 32 windows ahead; a group in a newer window moves the window on and clears the bitmap. So ENet drops a duplicated snapshot datagram, and the snapshot decoder drops a stale snapshot anyway.
- **`Transport::flush()`** (new; a no-op on the loopback) sends what a pump queued. `MatchServer`, `PredictedClient`, `Room` and `LobbyClient` end every pump with it, so an input never waits up to a frame for ENet's next service.
- **The host's own client** stays on the in-process loopback (D3). A `MergedTransport` joins it to the ENet endpoint, with bit 31 set in its peer ids, so a render hitch on the host never times out the host's own session.

**The room** (`Room`, `RoomThread`, `HostedRoom`; D4, D6, D7)
- **Above an unchanged `MatchServer`:** the room owns the transport and hands the match its share through a `SubTransport`. A lobby slot is the match seat. At `StartMatch` the room reserves each member's seat and gives the empty ones to bots; the client then says `Hello` as in M1. A `Hello` from a peer that is not a member gets `Reject{MatchFull}`.
- **The countdown** starts when the first human readies: 10 s on a dedicated server (`--countdown`), 3 s for a game host. It starts the match at once when every human present is ready, and stops when nobody is.
- **Seats:** bots, when on, fill every empty seat up to 8, and `maxPlayers` caps the humans. A member that has not said `Hello` 5 s after `StartMatch` has gone out loses its seat to a bot, so the match always starts. The bots' brains are built before the `StartMatch` goes out, so a slow graph build never eats those 5 s, and a dedicated server builds the graph of every arena in its rotation before its lobby opens. A late `Hello` gets `Reject{MatchFull}`, and that member sits the match out in the lobby and plays the next (the close review's I1).
- **Joining and leaving:** a connection that has not sent a valid `Join` within 5 s is disconnected; 100 malformed packets get it `Reject{Kicked}`. Passwords are at most 32 bytes, compared in constant time and never logged. A newcomer during a match waits in the lobby; a leaver's seat idles (M1's contract item 7).
- **`LobbyState`** goes out at most every 100 ms, the newest state, so a member toggling Ready cannot make the room send more (the close review's M1).
- **After the match:** `ReturnToLobby` comes 13 s after its end (3 s for the winner, 10 s of results).
- **Settings:** the arena, the length (120, 180 or 300 s), bots on or off and their level, and the most players. Only the host sends them, and only in the lobby; anything else is ignored and counted. A dedicated server takes its settings from its command line, rotates its `--arenas` one per match, and seeds matches 1, 2, … unless `--seed`.
- **One source for an online match's rules,** `onlineRules(StartMatch)` (`net/model/OnlineRules`): the room, `--net-client` and the game's online mode all call it.

**The wreck hold** (D14; amends "Wrecks and the kill feed")
- **The simulation is unchanged:** both ends still wreck at the predicted tick, so determinism and rollback are untouched. Only presentation waits.
- **Certain:** every occupied seat's input in [S, t] is known (applied, forwarded, or the client's own, never a guess), where S is the newest snapshot the client has reconciled and t the wreck's tick. The client's own input counts as known only while the server reports a lead of at least 2 ticks for it, because the server replaces a late input with the previous levels; otherwise it waits for the server's applied echo. A pass over known inputs from the server's state is the server's pass: the audit's spurious-correction count, gated at 0, proves it.
- **The ledger** holds an uncertain `KartWrecked` as *tentative*, with no effect or sound. It plays it once it becomes certain or the server confirms it, and drops it silently when a replay no longer makes it, or at the cancel horizon (`tentativeWrecksDropped`).
- **Presentation** draws `PredictedClient::presented()` and `renderPose()`: the prediction, except that a kart with a tentative wreck is held, state and drawn pose, as it was at the start of its wreck tick. That costs at most about one RTT of delay on an uncertain wreck, which the kill feed already waits.
- **The false-wreck metric from M5 on:** a wreck that was shown, then undone (Play, then Cancel). The budget stays ≤ 1%, of shown wrecks. The simulation-level count is reported as `tentative_wrecks_dropped`. The gate is not vacuous: it needs at least 10 server wrecks, every client's confirmed wrecks equal to the server's, and a show delay p95 of at most 30 ticks.
- **Measured:** M3's combat gate (`net/CombatGateTest`, 150 ± 20 ms with 2% loss) went from 11 undone of 75 shown wrecks (14.7%) to 0 of 63. v0.5.0's `--sim-match --combat --clients 8` at the same link showed 11 of 91 (12.1%).
- **Known gap (the close review's I2):** a relayed input is not always the input the server applied. A late input is merged into the next tick the server takes, keeping only its edges (fire pressed or released, and the charge), and that tick may already have been relayed to the other clients without them. Those clients count the relayed input as known, so a wreck that depends on the merged fire, or on its absence, can be judged certain and shown, and the next snapshot's replay undoes it. It needs a late input carrying an edge and a wreck that depends on it within about one RTT, so it is rare: the netem gate showed 0 shown false wrecks in about 290, and the 1% budget would absorb it. Fixes for later, cheapest first: count "edges merged into an already-relayed tick" on the server and report it in the netem gate; merge pending edges into the first tick after the newest one relayed to any client (no wire change, but a late fire moves by a few ticks); or stop relaying a seat's run at the first tick that will receive merged edges.
- **If the owner overrules D14,** the fallback is to show a wreck at once and report the rate.

**Orientation smoothing** (D15; M2's D9 deferral)
- `ErrorSmoother` keeps a rotation offset, and the drawn rotation is the offset × the simulation's.
- A correction over 60° snaps, and one under 1° is ignored. The offset decays towards identity by an nlerp of 0.1 a tick (× 0.9, the position's rate).
- The comparisons use |w| against cos(θ/2) constants, so they need no trigonometry.
- "Visible correction" stays the position's 0.5 m jump: a rotation snap is not counted.

**The netem gate** (D16, D17; ADR-005 has the relay)
- **`net/NetemGateRealtimeTest`,** on the wall clock: an `EnetTransport` server pumped on the test thread, and 8 clients, each through its own `NetemRelay` on 127.0.0.1 and each driven by a normal bot, with combat, at seed 1. Bandwidth is the relays' real datagrams, plus 28 B each (IPv4 and UDP).
- **Case 150:** 150 ± 20 ms RTT (75 ± 10 ms each way) with 2% loss each way; a 45 s match in a 60 s run. It gates `netemBudgetsOk()`: `budgetsOk()`, at most 1 visible correction per 10 s (gated from M5 on), shown false wrecks ≤ 1% with at least 10 server wrecks, a wreck show delay p95 ≤ 30 ticks, a snapshot delivery ≥ 0.95 (so a throttle that drops snapshots fails), and a relay that really lost datagrams.
- **Case 250:** a flat 250 ms (125 ms each way); a 20 s match in a 30 s run. It gates every client synced, the match completed, the confirmed events and standings agreeing, and the bandwidth. **Its replay p95 is reported, not gated** (the close's ruling): it measured 21 ticks against M1's gate of 19, where virtual time measures 18 (M1) and ENet with 2 clients 19. One test thread pumping 9 endpoints in real time adds about 2 ticks; that is the harness, not the netcode.
- **Under the sanitizers:** 2 clients for 10 s, structural checks only.
- **Measured on a loaded machine** (2026-12-15, with M6 building alongside): case 150, down peak 125.3 kbps (≤ 256), up peak 34.5 kbps (≤ 48), 0 visible jumps per 10 s, 16 server wrecks, 0 shown false wrecks, show delay p95 13 ticks (≤ 30), snapshot delivery 0.969 (≥ 0.95), replay p95 14 ticks (≤ 19). Case 250 passed its gates, with a replay p95 of 21 ticks (reported).
- **The final gate, on a quiet machine:** on 2026-12-16 at load 1.7–3.2: case 150 down 119.8 / up 34.1 kbps, 0 visible jumps, 16 server wrecks shown 128 times on 8 clients with 0 false, show delay p95 13 ticks, delivery 0.970, replay p95 14; case 250 down 123.5 / up 35.2 kbps, 0 false wrecks, 0 resyncs, replay p95 19 (reported); test-online.sh: Linux, Wine and host digests all equal, 0 resyncs, room owner-thread violations 0.

**Unchanged:** the snapshot decoder's per-owner entity caps (M2's "revisit in M5"). The entity store's guard keeps the client memory-safe, and the `PredictedClient` fuzz case (20,000 mutated and truncated packets) proves it on internet-shaped input, so nothing more is added. No shared number changes.

### M6 content values (2026-12-16)

D-numbers are the [M6 plan](../superpowers/plans/2026-12-15-m6-content.md)'s, approved by its coordinator under the owner's delegation; the owner can overrule any of them, D17 (the protocol) first. Changing one is a protocol or rules change, so the owner is asked first.

**Protocol 4** (`kProtocolVersion` = 4, D17; one bump, after M5's protocol 3)
- **Four codes grow from u3 to u4:** the event kind, the entity kind, `KartWrecked`'s cause and `LootPicked`'s weapon. The causes are 1–9 (Stinger, Rocket, Mine, Ram, Void, and M6's Shell, Frost, Sentry and Shatter), the weapons 1–8, and the entity kinds gain Shell (7), FrostShot (8) and Sentry (9). There is no new event kind: the u3 kind was full at M3, and v1.0 freezes the wire for public servers, so this was the last cheap chance, at 1 bit per event.
- **The kart look** (`KartLookBytes`: paint, topper, wheels and a reserved byte) goes at the end of `Join` (63 B; its frozen 11-byte prefix is unchanged) and in every `LobbyState` slot (23 B, so `LobbyState` is 221 B). A bot's and an empty slot's look are 0, the default. Looks are bytes on the wire, as names are: a game clamps a look it receives to the catalogue (`clampLook`) before it draws it. `Welcome` is unchanged at 24 B.
- **The arena table** (`net/model/ArenaIds`) forwards to `sim::Arenas`: ids 0, 1 and 2 (Proving Grounds, Lava Isle and Sky Docks), still a u8.
- **One source for the rules,** `onlineRules(StartMatch)`, now returns `v1MatchRules()` with the lobby's combat switch and length, so a client never predicts with M3's loot weights while the server rolls v1's (D16). Practice and `--sim-match --combat` take the same rules. `MatchRules{}` keeps M3's table, so every M1–M4 golden holds.
- **0.6 and 0.7 refuse each other:** `Join`'s frozen prefix gets a protocol-3 game `Reject{VersionMismatch}`, and discovery replies carry the protocol, so a protocol-3 server is not listed.

**The new weapons on the mechanisms above** (D12–D15)
- **Boomer** (lobbed, hold-to-charge): 4 shells; the charge is the ticks held, up to 60, and the range runs from 8 m to 30 m with it; the shell rides the muzzle through the 6-tick wind-up from the release, then flies a 45° lob, at most 240 ticks. A direct hit is lethal; the splash does 45 within 4 m.
- **Frost Blaster** (straight projectile plus a status): 3 shots at 45 m/s for 120 ticks, after the 6-tick wind-up. A hit on a surviving, unshielded kart does 10 and sets `freezeTicks` to 150. A frozen kart neither drives nor fires (a running Stinger pauses). A kart frozen at the start of phase 5c that takes **any** damage entry, a bump's included, is wrecked: cause `Shatter`, credited to that entry's attacker.
- **Overdrive** (ramming buff plus invulnerability): 300 ticks at 1.45 times the top speeds, steering unchanged. `applyDamage` skips a kart in Overdrive as it skips a shield, so it takes no damage and gives no credit. It pushes a lethal `Ram` on every touching kart not in Overdrive, so Overdrive against Overdrive does nothing and Overdrive beats the Spike Ring. Its kill is credited as a `Ram`.
- **Sentry** (deployable): dropped 2 m behind the kart, it falls and rests where it first touches the arena, lives 600 ticks and cannot be destroyed; one per owner. While resting it fires every 10 ticks at the nearest live enemy of its owner within 25 m in sight (the Stinger's cast, from 0.6 m above it). Its rounds are damage entries, 2 each, not entities, and emit no event; the tracer is drawn from the owner's live turret by the Stinger's `lastAttacker` rule.
- **Loot (D16):** `kV1LootWeights` = Stinger 14, Tri-Rockets 18, Pocket Mines 14, Spike Ring 10, Boomer 12, Frost Blaster 12, Overdrive 8, Sentry 12 (of 100).
- **Arena features** (D4–D6) hold no state and emit no event, so nothing about them is on the wire: lava is a hazard box that wrecks with cause `Void` (presentation names lava from the wreck's position), a jump pad sets a grounded kart's velocity, and a teleporter moves a kart to its exit, which `interpolatePose` already snaps.

**The v1 bandwidth (Task 15)**
- **The v1 gate** (`net/CombatGateTest`, "the v1 gate"): M3's combat gate run with `v1MatchRules`: 8 clients at 150 ± 20 ms with 2% loss, every seat firing every 15 ticks, a 45 s match in a 60 s run, at seed 2, the first whose match spawns every v1 entity kind (seed 1 never rolls Pocket Mines or a Boomer). It needs every client synced, no malformed packet, the events and standings agreeing, no event overflow, all 5 entity kinds (Rocket, Mine, Shell, FrostShot, Sentry) on the wire and all 8 weapons used (`weaponsOk()`).
  - **Measured:** down peak **123.2 kbps** (≤ 256; M3's gate 120.6), up peak **36.3 kbps** (≤ 48). Seeds 1–8 all measured 116–127 kbps down and 33–37 kbps up.
- **The synthetic worst case** (`net/SnapshotLimitTest`): the ruling's every-tick case is now 1,352 B with all 32 events (10,813 bits) and fits one packet: 370 kbps with the relay, against the 384 kbps tripwire. With a changed match block, 1,356 B goes out with 23 events and the rest wait: 371 kbps.
- **Sentry rounds and freezes are state, not entities or events,** and the entity caps are unchanged, so no remedy applies. No shared number changes.
- **The final gate's figures:** check-all.sh --quick on 2026-12-16 (the local Linux and Wine container steps are left to GitHub CI): 11 of 12 steps pass, among them the dev and ASan/UBSan suites, warnings as errors, the off-screen runs with every golden and the menu, save and arena smokes; the soak step's only miss is Sky Docks' bot soak, reported, not gated (R-M6-6).

### M7 hardening (2026-12-16)

Task 2 of the [M7 plan](../superpowers/plans/2026-12-16-m7-release.md), from the M5 and M6 reviews, approved by its coordinator under the owner's delegation. Nothing on the wire changes: the protocol is still 4, and no golden moved.
- **The Boomer's charge is the sim's own count** (the M6 review's minor 4). `fireWeapons` keeps it in `KartState::charge`, which is already in the state and its snapshot: for a live kart that holds a Boomer, a press sets it to 1, each tick with fire held adds one (to 255), and anything else clears it; every other kart's stays 0. The count runs through a cooldown or a freeze, as the player's hold does. A release fires the shell with that count, so a server never takes a client's word for the charge, and every client predicts the same count from the relayed buttons. `InputCmd::charge` stays on the wire, ignored by the sim. A press merged into a later tick (the late-input rule above) shortens that shot's charge by the delay.
- **A dedicated server ends a match with no human left** (the M5 review's M10). Once no seat of the match is a connected human (each has gone, or sat it out for a bot), the `Room` finishes the match at once: the report's digests, then `ReturnToLobby`. Newcomers waiting in the lobby need not wait out the bots. A game host's match plays on, since the host plays.
- **Left for a cleanup:** `InputPipeline`'s `pendingCharge_` and the bots' `charge` output no longer reach the simulation.

### Host loss and cheating

- **Host loss:** the 3-minute match ends with a clear message (v1).
- **Cheating:**
  - **On the dedicated server,** server authority plus validated, tick-tagged inputs remove speed, teleport and fire-rate cheats, and, since M7, a forged Boomer charge.
  - **On a listen server the host's process is the authority,** so the host can cheat. That is acceptable among friends; fair public play uses the dedicated server.
  - ENet is unencrypted. Public matchmaking would add authenticated connect tokens (yojimbo-style) behind the same `net` interfaces.

## Alternatives considered

### Predict only your own kart; interpolate the others (Source / Overwatch)
- **Pros:** the lowest client CPU.
- **Cons:** your kart lives in the present while the others live about 100–150 ms in the past. **Two timelines.** Bumps and explosions between them are either predicted against ghosts or felt late; Rocket League walked through this exact problem.
- **Rejected**, except as a possible degraded mode for distant karts on weak machines.

### Deterministic lockstep / GGPO-style rollback
- **Pros:** exact agreement, tiny bandwidth.
- **Cons:**
  - Needs bit-exact physics on every client platform.
  - Every input change from 7 other players triggers a rollback.
  - A desync kills the match.
  - With a relay that doesn't simulate, there is no authority.
- **Rejected:** fragile, and our server already simulates.

### Client-authoritative karts, server arbitrates hits (Photon PUN, Mario Kart Wii, HillRush)
- **Pros:** the simplest, and it is HillRush's existing code.
- **Cons:** inconsistent collisions and hits, and trivial cheating. These are the original game's top complaints.
- **Rejected:** this is the main thing we can do better than the original.

### Steam Networking or GameNetworkingSockets as transport
- **Rejected for v1:** heavy dependencies (protobuf and Abseil, plus a crypto library). Steam is out of scope. Both remain swappable behind the transport interface.

## Consequences

**Good:**
- **On a dedicated server, hits and collisions agree for everyone,** and cheats that rely on client authority don't exist.
- **Players can self-host** a dedicated server; it is just another binary.

**Costs:**
- **A more complex client:** prediction, rollback, tick-tagged inputs with edge merging, time dilation, quantisation on both sides, the presentation ledger and error smoothing. Each piece is unit-tested headless.
- **New lobby and threading work:** a transport interface, the lobby rebuilt on it, and `MatchServer` on its own thread inside the game.
- **Required gates** (ADR-005's release gate):
  - determinism hash;
  - **rollback equivalence with quantisation:** a server continuing from the quantised state and a client replaying from it must be bit-identical N ticks later;
  - **netem soak:** 150 ± 20 ms with 2% loss, and 250 ms. Headless bot clients play against `kartrush-server`, and the gate checks that confirmed events agree across clients, plus correction rate, false wreck rate and worst-case bandwidth. As built in M5 it is `net/NetemGateRealtimeTest`: bot clients against a `MatchServer` over real ENet, through a user-space relay (ADR-005); `test-online.sh` plays `kartrush-server` across processes;
  - HillRush-style multi-instance play-tests.
- **The listen-server host plays with 0 ms latency and full authority.** That is acceptable among friends only.
