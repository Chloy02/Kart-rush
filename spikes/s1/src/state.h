// Spike S1 - plain simulation state (ADR-002 rule 1, ADR-003 "Kart state").
// Fixed-width fields, fixed-capacity arrays, no padding, no heap. Hash the serialised form.
#pragma once

#include "common.h"

namespace s1 {

constexpr int kMaxKarts = 8;
constexpr int kMaxEntities = 64;
constexpr int kNumWheels = 4;

// ~4 bytes on the wire (ADR-004). steer/throttle in [-127, 127]; throttle < 0 = brake / reverse.
struct InputCmd {
    int8_t steer = 0;
    int8_t throttle = 0;
    uint8_t buttons = 0;
    uint8_t pad = 0;
};
static_assert(sizeof(InputCmd) == 4);

enum KartFlags : uint32_t {
    kWheel0 = 1u << 0, kWheel1 = 1u << 1, kWheel2 = 1u << 2, kWheel3 = 1u << 3,
    kGrounded = 1u << 4,      // >= 2 wheels in contact
    kWallContact = 1u << 5,   // chassis touched a wall this tick
    kChassisGround = 1u << 6, // chassis bottomed on a floor this tick
    kBumped = 1u << 7,        // received a scripted bump this tick
};

enum class Life : int32_t { Driving = 0, Wrecked = 1 };

struct KartState {
    float pos[3];      // chassis centre, world (m)
    float rot[4];      // orientation quaternion (x, y, z, w)
    float vel[3];      // linear velocity (m/s)
    float angVel[3];   // angular velocity, world frame (rad/s)
    float susp[4];     // suspension compression per wheel at end of last tick (m)
    uint32_t flags;    // KartFlags
    int32_t airTicks;  // consecutive ticks without wheel contact
    int32_t wallTicks; // consecutive ticks in wall contact
    int32_t landingTicks; // forgiving-landing assist remaining
    int32_t boostTicks, stunTicks, freezeTicks, invulnTicks, respawnTicks;
    int32_t health, weapon, ammo, charge, weaponCooldown;
    int32_t lastAttacker, lastAttackTick;
    int32_t life;      // Life
    int32_t surface;
    int32_t active;    // slot in use
};
static_assert(sizeof(KartState) == 36 * 4, "KartState must have no padding");

enum class EntityKind : int32_t { None = 0, Rocket = 1, Bouncer = 2 };

struct EntityState {
    float pos[3];
    float vel[3];
    float radius;
    uint32_t id;       // (owner seat << 24) | (spawn tick & 0xFFFF) << 8 | slot-within-tick (ADR-004)
    int32_t owner;
    int32_t kind;      // EntityKind
    int32_t ticksLeft;
    int32_t active;
    int32_t bounces;
    int32_t damage;
};
static_assert(sizeof(EntityState) == 14 * 4, "EntityState must have no padding");

struct WorldState {
    int32_t tick;
    int32_t numKarts;
    uint32_t rng;
    int32_t entityHits;                       // cumulative swept entity-vs-kart hits (diagnostic, hashed)
    KartState karts[kMaxKarts];
    EntityState ents[kMaxEntities];
    uint8_t pairCooldown[kMaxKarts][kMaxKarts]; // bump cooldown per kart pair, symmetric (ticks)
};
static_assert(sizeof(WorldState) == 16 + kMaxKarts * sizeof(KartState) + kMaxEntities * sizeof(EntityState) + 64,
              "WorldState must have no padding");

// ---- Handling: one table, data not code (ADR-003). Start values from ADR-003, tuned in S1. ----
struct HandlingDef {
    // Speed
    float topSpeed = 20.0f;          // m/s
    float boostTopSpeed = 25.0f;     // buff speed, used by the 25 m/s scenarios
    float reverseFrac = 0.6f;        // reverse cap as fraction of top speed
    float accel0 = 21.0f;            // m/s^2 at standstill; a(v) = accel0 * (1 - (v/top)^2) -> 0..95% in ~1.75 s
    float brakeDecel = 30.0f;
    float coastDecel = 2.0f;         // rolling resistance
    float dragCoeff = 0.0075f;       // a = c * v^2 (3 m/s^2 at 20 m/s), compensated by drive below top speed
    float hardSpeedClamp = 40.0f;    // planar safety clamp, 2x top speed (well above the 1.25x pile-up criterion)
    float maxFallSpeed = 40.0f;
    float gravity = 9.81f * 1.75f;   // ADR-003: 1.5-2x

    // Suspension (ADR-003: 2-4 Hz, damping ratio 0.5-0.8)
    float springHz = 3.0f;
    float dampingRatio = 0.7f;       // bump (compression) stroke
    float reboundRatio = 0.7f;       // rebound (extension) stroke
    float restLength = 0.35f;        // hardpoint to wheel centre at full extension
    float wheelRadius = 0.30f;
    float maxCompression = 0.30f;
    float hardpointX = 0.40f, hardpointY = 0.0f, hardpointZ = 0.70f; // must lie INSIDE the chassis capsule
    float probeExtra = 0.60f;        // extra probe length for pull-to-ground

    // Chassis (capsule along local Z) and inertia per unit mass (box 1.2 x 0.5 x 2.0 m)
    float chassisRadius = 0.45f;
    float chassisHalfLen = 0.55f;    // segment half length -> total length 2.0 m
    float inertiaX = 0.354f, inertiaY = 0.453f, inertiaZ = 0.141f;

    // Steering: turn radius by |forward speed| (starts from SuperTuxKart-like values)
    float steerSpeeds[6] = {0.0f, 5.0f, 10.0f, 15.0f, 20.0f, 25.0f};
    float steerRadius[6] = {2.5f, 3.5f, 5.5f, 8.0f, 10.5f, 13.5f};
    float steerResponse = 14.0f;     // 1/s, yaw-rate approach rate

    // Lateral grip over slip ratio side / (side + forward) (Rocket League's formula)
    float slipX[5] = {0.0f, 0.15f, 0.35f, 0.6f, 1.0f};
    float gripY[5] = {1.0f, 0.95f, 0.70f, 0.45f, 0.35f};
    float maxLateralAccel = 34.0f;   // m/s^2 at grip 1.0
    float throttleGripLoss = 0.25f;  // grip x (1 - loss * throttle): rewards W-tapping
    float downforce = 0.25f;         // m/s^2 per m/s forward speed while grounded

    // Ground alignment stabiliser and air control
    float alignStiffness = 40.0f;    // rad/s^2 per rad, while grounded (on top of springs)
    float alignDamping = 6.0f;
    float airRightStiffness = 18.0f; // self-righting in air
    float airRightDamping = 3.0f;
    float airTiltLimit = 1.0472f;    // 60 deg pitch/roll limit in air
    float pullToGround = 14.0f;      // m/s^2 when barely airborne (ground within probeExtra)
    float angularDamping = 1.5f;     // 1/s
    float landingKeep = 0.0f;        // fraction of pitch/roll rate kept on landing (forgiving landings)
    int32_t landingMinAirTicks = 6;  // airtime that arms the landing assist
    int32_t landingAssistTicks = 15; // 0.25 s: cap rebound speed along the ground normal
    float landingMaxRebound = 0.5f;  // m/s

    // Walls: zero tangential friction, small speed penalty, push-away
    float wallPenalty = 0.10f;       // tangential speed lost per hard impact (scaled by impact speed / 10)
    float wallPushAway = 0.15f;      // m/s of push-away per m/s of impact speed
    float wallPushMax = 2.0f;

    // Kart vs kart
    int32_t jacobiIterations = 4;
    float bumpMinClosing = 1.5f;     // m/s
    int32_t bumpCooldownTicks = 15;  // 0.25 s
    float bumpKickBase = 2.0f;       // m/s added along the horizontal normal (split between the two karts)
    float bumpKickGain = 0.10f;      // m/s per m/s closing speed
    float bumpKickMax = 5.0f;
    float restitutionLow = 0.55f;    // at closing <= restitutionV0
    float restitutionHigh = 0.10f;   // at closing >= restitutionV1
    float restitutionV0 = 4.0f;
    float restitutionV1 = 30.0f;
    float separationSlop = 0.002f;   // m

    // Entities
    float projectileGravity = 0.0f;

    // Sweep A configuration (CharacterVirtual::mMaxNumHits); lowered only to probe the overflow path.
    int32_t cvMaxHits = 256;
    float cvPredictive = 0.1f;   // CharacterVirtual mPredictiveContactDistance (Jolt default 0.1)
    float cvPadding = 0.02f;     // CharacterVirtual mCharacterPadding (Jolt default 0.02)
};

} // namespace s1
