# ADR-004: Server-authoritative simulation; clients predict the whole world and roll back

## Status
**Accepted** on 2026-10-26.
- The model rests on bit-exact rollback with quantisation, which spike S1 proved, including a mispredicted client restoring the server's bytes.
- The owner approved the direction.
- The budgets below are acceptance tests: the M1 loopback test with injected latency, and the M5 netem gate (ADR-005).

## Date
2026-10-23 (revised 2026-10-26 after adversarial review)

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
- Clients send every tick, unreliably, with all unacknowledged inputs (≤ 12, run-length encoded).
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
- Every kart is wrecked at its predicted kill tick, on both server and client, by the same rules, and the wreck is shown immediately.
- **The kill feed, score and death camera wait for the server's confirmed kill event.**
- A mispredicted wreck is undone by the next correction. How often that happens is measured as the "false wreck rate" in the netem gate.

**Respawn**
- The server chooses the spawn point at the death tick, and it travels in the confirmed kill event.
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
- They plan **12 ticks (200 ms) ahead**, and their inputs are forwarded like any player's (ADR-006). **That prevents bot mispredictions for observers up to about 150 ms RTT.** Beyond that, bots are corrected like remote players.

### Transport

| Item | Choice |
|---|---|
| Library | ENet (pinned master `5a9c537`, verified), behind our transport interface; private to `net/*.cpp` |
| Channels | 0 reliable (lobby and control only), 1 unreliable (inputs up, input relays down), 2 unreliable (snapshots). Events travel only in snapshots, so they stay aligned with ticks and avoid reliable-channel head-of-line blocking. |
| MTU | Every packet stays under ENet's 1392 B MTU; oversized unreliable packets would otherwise be fragmented reliably. A full snapshot is split in two (see Budgets). |
| Throttle | Configured (`enet_peer_throttle_configure`) so ENet doesn't silently drop snapshots as RTT rises |
| Ports | UDP 47830 (LAN discovery) and 47831 (game), both configurable |
| **Internet hosting** | ENet is IPv4-only with no NAT traversal. **A home host must forward UDP 47831.** A host behind carrier-grade NAT can't host at all. They can use a dedicated server on a machine with a public IPv4 address, or a VPN overlay (Tailscale, ZeroTier), as HillRush's README documents. The game explains this in its UI. Port mapping (UPnP) or IPv6 would mean a transport change behind `net`. |

### Budgets

The netem gate (ADR-005) measures these as **worst-case wire bytes and times on the i7-1185G7 dev laptop.**

| Budget | Target |
|---|---|
| Down per client | ≤ 256 kbps of delta snapshots. Worst-case recount: about 880 B per snapshot on the wire (8 kart deltas, 32 moving projectiles, a burst of new spawns, turrets, match state with clock, scores, loot-box timers and RNG, plus inputs and events), about 211 kbps. Plus about 21 kbps of input relays. Traps at rest send nothing. |
| Full snapshot (on join, or after a lost baseline) | **Bit-packed** (Gaffer-style, as are all snapshots): about 1.6 KB at the entity cap, over the MTU. Byte-aligned it would not fit: S1 measured 1,269 B at 20 entities and 2,633 B at 64. Sent as **two packets** (karts and match state; entities), each under the MTU, and used only when both arrive. At most one per second per client. |
| Up per client | ≤ 48 kbps worst case; about 29 kbps typical with run-length-encoded inputs |
| Sim step | ≤ 100 µs typical (8 karts + 20 live entities); ≤ 150 µs worst case (the 64-entity cap); single thread (= ADR-003 S1) |
| Correction | ≤ 3 ms worst case (19 replayed ticks × 150 µs at 250 ms RTT). Typical replay cost: about 3.6% of a core at 150 ms RTT, 5.7% at 250 ms. With ADR-001's ≤ 13 ms render budget, a frame still fits in 16.7 ms. |
| Visible corrections (provisional) | After smoothing, the local kart jumps more than 0.5 m at most once per 10 s, at 150 ± 20 ms RTT with 2% loss. S1 and the netem gate set the final number. |
| False wrecks (provisional) | ≤ 1% of predicted wrecks are undone |
| Windows vs Linux | A Windows client on a Linux server: ≤ 1.5× a Linux client's correction rate (ADR-002) |
| RTT | Good ≤ 150 ms; playable ≤ 250 ms. Beyond that, input delay is added to cap the rollback depth. |

### Host loss and cheating

- **Host loss:** the 3-minute match ends with a clear message (v1).
- **Cheating:**
  - **On the dedicated server,** server authority plus validated, tick-tagged inputs remove speed, teleport and fire-rate cheats.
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
  - **netem soak:** 150 ± 20 ms with 2% loss, and 250 ms. Headless bot clients play against `kartrush-server`, and the gate checks that confirmed events agree across clients, plus correction rate, false wreck rate and worst-case bandwidth;
  - HillRush-style multi-instance play-tests.
- **The listen-server host plays with 0 ms latency and full authority.** That is acceptable among friends only.
