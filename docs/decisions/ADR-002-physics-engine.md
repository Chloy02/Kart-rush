# ADR-002: Jolt Physics 5.6.0 as the deterministic collision library, private to `sim`

## Status
**Accepted** on 2026-10-26. Spike S0 passed and the owner approved the direction.

What S0 showed:
- Jolt's 578 unit-test cases pass on Linux and on the MinGW build under Wine.
- Jolt's five published determinism hashes, including CharacterVirtual, reproduce on our MinGW cross-build.
- Our query hash is byte-identical on Linux and under Wine.

Evidence: `spikes/s0/logs/findings.txt`.

## Date
2026-10-23 (revised 2026-10-26 after adversarial review)

## Context

The game is 3D, and HillRush's Box2D is 2D-only.

**What the sim needs from a physics library:**
1. Collision against static, multi-level arenas: triangle meshes, ramps, walls.
2. Fast queries for wheel probes, chassis sweeps, projectiles against the arena, and line of sight. Results must come back in a **reproducible order**.
3. Support for the netcode (ADR-004). Clients restore and replay the world up to about 570 ticks per second at 250 ms RTT, so:
   - state must be cheap to copy;
   - stepping must give the same result for the same inputs;
   - Linux and Windows peers should agree as closely as possible.
4. The house build rules (ADR-005): vendored, CMake, MinGW cross-compile, glibc 2.28.

**What changed during research:** ADR-003 decides that **karts are moved by our own arcade integrator, not by a rigid-body solver**, as in the shipped kart games we studied ([research](../research/03-kart-physics-netcode-and-bots.md)). The library's job is therefore *collision geometry and queries*, plus a collide-and-slide helper. It is not dynamics.

Facts and sources: [tech evaluation](../research/02-tech-evaluation.md).

## Decision

Vendor **Jolt Physics v5.6.0** (MIT, released 2026-07-11; tag verified). Use it only from `src/sim/*.cpp`.

### What Jolt does for us, and what it doesn't

| Use | How |
|---|---|
| The arena's collision world | Static bodies only: a `MeshShape` for merged geometry, convex shapes for primitives. **Created in a fixed order**, so body IDs match on every machine. |
| Wheel probes, projectile-vs-arena sweeps, line of sight against the arena | `NarrowPhaseQuery`: ray casts, sphere and shape casts, `CollideShape` overlaps |
| Kart chassis collide-and-slide against the arena | **Our own `CastShape` loop.** S1 chose it: `CharacterVirtual` snagged on seams between separate bodies at Jolt's defaults (ADR-003). Jolt's character classes and character-vs-character collision are not used; kart-vs-kart contact is ours. |
| Seams between triangles | Active-edge threshold and enhanced internal-edge removal |
| **Not Jolt:** anything involving karts, projectiles, mines, turrets or loot boxes | Jolt's queries can't see these entities (they are plain structs, and Jolt's own casts don't hit `CharacterVirtual`). A small **entity-collision module** in `sim` handles them: brute force over the capped entity set (at most 64 live entities; caps and eviction in ADR-004), with swept capsule and sphere tests. Its results merge with Jolt's under the sort rule below, and its cost counts toward ADR-004's step budget. |
| **Not in v1:** moving hazards (crushers, platforms) | Their poses would live inside Jolt and break plain-struct rollback. If added later, each pose is a pure function of the tick, set at the start of every simulated and replayed tick, and covered by the rollback test. |

### Build settings (override Jolt's defaults)

| Setting | Value | Why |
|---|---|---|
| `CROSS_PLATFORM_DETERMINISTIC` | ON | Same bits on Linux and Windows for query and character maths. Costs about 8%, which is negligible here. (Jolt itself removes FMA in this mode.) |
| `USE_AVX`, `USE_AVX2`, `USE_AVX512`, `USE_FMADD`, `USE_F16C`, `USE_LZCNT`, `USE_TZCNT` | OFF | The **x86-64-v2 CPU baseline** (ADR-005) |
| `JPH_USE_VK`, `JPH_USE_DX12`, `JPH_USE_MTL`, `JPH_USE_CPU_COMPUTE` | OFF | GPU compute is unused, and these pull in platform SDKs |
| `ENABLE_ALL_WARNINGS` | OFF | It forces `-Werror` on third-party code; our warnings apply to our own code only |
| `INTERPROCEDURAL_OPTIMIZATION` | OFF | Reproducible builds; the same toolchain behaviour on GCC and MinGW |
| `DOUBLE_PRECISION` | OFF | Arenas are small (under about 200 m) |
| `GENERATE_DEBUG_SYMBOLS`, `PROFILER_IN_DEBUG_AND_RELEASE`, `DEBUG_RENDERER_IN_DEBUG_AND_RELEASE` | OFF (verified in M0: release `libJolt.a` went from 187 MB to 5.9 MB) | Jolt's "Release" otherwise ships `-g`, the profiler and the debug renderer |
| `ENABLE_INSTALL` | OFF | We vendor Jolt; its install rules are unused |

**Sanitizer builds:** Jolt is built without RTTI, so targets that use Jolt get `-fno-sanitize=vptr` (an INTERFACE flag on the Jolt target, only when `KR_SANITIZE` is on). The cost: UBSan's vptr check is off for `kr_sim`'s own code.

S0 confirmed:
- All of these option names exist verbatim in v5.6.0.
- The resulting flags are `-msse4.2 -mpopcnt -ffp-contract=off -O3 -fno-rtti -fno-exceptions`.
- No AVX, BMI, LZCNT or FMA instructions appear in any binary.

**Jolt's `-msse4.2 -mpopcnt` are PUBLIC flags,** so they apply to every target that links Jolt (ADR-005 handles the CPU check). Its `-ffp-contract=off` is not public, so our own targets set it themselves.

### Simulation rules

Each rule is enforced by a check, not by memory.

1. **Changing state is ours.**
   - Karts, projectiles, traps, loot boxes, health, timers and the RNG live in `sim` structs.
   - These use **fixed-width types and fixed-capacity arrays**: no `long` (32-bit on MinGW, 64-bit on Linux) and no heap containers.
   - Padding is ruled out: `static_assert` no padding, or zero-initialise.
   - A rollback copies those structs. **No Jolt state is involved,** because S1 adopted our own sweep. The rollback-equivalence test, run with a mispredicted client, stays a gate across Jolt upgrades.
2. **Sort keys are total orders.**
   - Casts: (fraction, BodyID, SubShapeID); entity hits use (fraction, entity id).
   - Overlaps: (BodyID, SubShapeID).
   - Why: Jolt's broadphase order is not deterministic, and narrow-phase results come back in any order.
3. **Maths whitelist** in `core` and `sim`:
   - Allowed: `+ − × ÷`, `sqrt`, `min`/`max`/`abs`/`floor`, and `core`'s own deterministic functions (sin, cos, atan2, exp, and so on, implemented with polynomials).
   - **No call into libm or the C runtime for transcendental functions.** Linux uses glibc's libm, which picks FMA variants at runtime. The Windows build links mingw-w64's `libmingwex` maths statically: S0 found its `cos` uses the x87 FPU, and the exe imports no maths from msvcrt. These implementations differ.
   - Enforced by an `nm -u` check:
     - **Our own `core` and `sim` objects must have zero hits** for `sin`, `cos`, `tan`, `exp`, `log`, `pow`, `atan2`, `acos`, `asin`, `tanh` and the like (S0: zero).
     - **Jolt objects may reference only an allowlist, keyed by object file.** `fmodf` in GearConstraint, PathConstraint, RackAndPinionConstraint, SkeletalAnimation, TrackedVehicleController and WheeledVehicleController: these are linked through `RegisterTypes` but never called by us, and C requires `fmodf` to be exact. `expf` and `powf` in `Hair.cpp.o` are allowlisted because Jolt compiles Hair unconditionally; the gate separately checks that no `JPH::Hair` symbol reaches our binaries.
     - The allowlist is re-checked on every Jolt upgrade.
     - Native dev builds on a newer host bind `fmodf` to a newer glibc symbol version (`GLIBC_2.38` on Ubuntu 24.04, seen in S1). Release binaries are linked in the AlmaLinux 8 container, so the glibc 2.28 check applies to those, as in HillRush.
     - A grep rule backs it up.
   - Compile flags: `-ffp-contract=off`, never `-ffast-math`. Timers are integer ticks.
4. **Floating-point state is pinned.** Every sim step begins by setting and asserting MXCSR on the thread running it: round-to-nearest, with flush-to-zero and denormals-are-zero fixed. On the client the sim thread also makes GL calls, and drivers can change these flags.
5. **Only id-ordered containers on outcome paths.**
   - Anything that affects an outcome iterates in id order: inputs, damage, pickups, events, seat assignment.
   - No pointer-keyed and no `unordered_*` containers there. HillRush's `std::map<ENetPeer*, …>` is fine for fanning out sends, but must never decide an outcome.
6. **Hash and compare the serialised state, not raw memory.**
7. **One thread per `Simulation` and per `PhysicsWorld`, and one match per server process.**
   - Each `Simulation` and its `PhysicsWorld` are built on the thread that steps them, and only that thread touches them.
   - M2's practice runs a server simulation (on `MatchServerThread`) and a client simulation (on the main thread) in one process, on two threads. That is why the rule is per simulation, not per process.
   - Queries need no job system. A dedicated server runs several matches as several processes on different ports.

### Determinism gates

The fixed checks:

| Gate | Kind |
|---|---|
| Same binary, same inputs → identical per-tick state hash | **Hard gate** |
| Rollback equivalence, including quantisation (ADR-004) | **Hard gate** |
| The `nm -u` maths check | **Hard gate** |
| **Linux build vs Windows build under Wine** | **Tracked metric**, not a release blocker. S0 found them identical, but on one CPU only; Wine runs the exe's own code, so this says nothing about other CPU vendors or real Windows. |
| **Real Windows** (manual, before each release, until a Windows runner exists) | **Tracked metric** |

**Why the cross-OS checks only track:** under ADR-004 the server is authoritative. A last-bit difference between Linux and Windows costs extra corrections, not a broken match. Its budget: a Windows client on a Linux server may show at most **1.5×** a Linux client's correction rate (ADR-004). More than that is a bug.

**Build fingerprint:** the network handshake carries one, computed by CMake at configure time (no git involved). It covers:
- the game version;
- a hash of the sources that define the simulation and the protocol: `src/core`, `src/sim` and `src/net`, with line endings normalised;
- the Jolt version and its determinism options;
- the arithmetic-affecting compiler flags, taken by whitelist.

It deliberately leaves out the compiler, the build type and the platform: a Windows client and a Linux server built from the same sources must match. Whether they then agree bit for bit is what the golden and determinism tests check. The compiler details go into a separate diagnostic string for logs (amended 2026-11-04, after the M1 Task 1a review).

Peers with different builds get a clear "different version" message. HillRush's hand-bumped protocol number alone doesn't guarantee identical builds.

## Alternatives considered

### Bullet 3.25
- **Pros:** proven (Rocket League and SuperTuxKart shipped on it); zlib licence.
- **Cons:** dormant since 2022, issue tracker closed; its CMake fails on CMake ≥ 4.0 without overrides.
- **Rejected:** a long-lived project shouldn't start on an unmaintained library.

### PhysX 5.12
- **Pros:** feature-rich; Apache-2.0 since 5.11.
- **Cons:**
  - Windows builds need **Visual Studio only**.
  - Linux needs glibc ≥ 2.31.
  - The build downloads binaries (packman).
- **Rejected:** fails three house rules.

### Box3D 0.1.0
- **Pros:** by Box2D's author; claims cross-platform determinism.
- **Cons:** its author calls it alpha.
- **Rejected for now:** on the watch list. Jolt is private to `sim/*.cpp`, so a later swap is contained.

### Our own BVH and triangle queries, no library
- **Pros:** no dependency.
- **Cons:** we would rewrite robust mesh casts, penetration recovery and seam handling that Jolt already has and tests.
- **Rejected:** scope for no player-visible gain.

## Consequences

**Good:**
- **One library everywhere:** the same query results on Linux, Windows and the dedicated server.
- **Rollback and snapshots operate on our own plain data.**
- **Deterministic replays and tests:** a bug is reproducible from an input log.
- **A fallback without a library change:** if the arcade integrator ever needs real rigid-body karts, Jolt provides them.

**Costs:**
- **Disciplined sim code:** whitelisted maths, sorted queries, id-ordered containers, fixed-width types, pinned MXCSR. Build checks and the hash gates enforce it.
- **We write our own deterministic maths functions** (or adapt Jolt's MIT-licensed coefficients, with notice) and the entity-collision module.
- **Deliberate upgrades:** Jolt changes 2–6 API items per minor release (5.6 changed friction). Every peer must run the same build, which the build fingerprint enforces.
