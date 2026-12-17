// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/screens/AttractScene.hpp"

#include "game/app/App.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/app/MatchFeed.hpp"
#include "game/render/KartMesh.hpp"
#include "game/render/MeshData.hpp"
#include "game/render/Particles.hpp"
#include "game/render/Renderer.hpp"
#include "game/save/Profile.hpp"
#include "game/save/Progression.hpp"
#include "game/screens/PracticeScreen.hpp"
#include "net/client/PredictedClient.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <raylib.h>
#include <rlgl.h>
#include <string>
#include <utility>
#include <vector>

namespace kr::game {

namespace {

constexpr float kOrbitSeconds = 40.0f;              // one turn of the camera
constexpr float kOrbitReach = 1.5f;                 // the orbit's radius, in play-area reaches
constexpr float kOrbitRise = 0.6f;                  // its height above the focus, in radii
constexpr float kFocusSeconds = 3.0f;               // the focus follows the karts' middle with this time constant
constexpr float kSpinRadPerSecond = 0.5f;           // the turntable
constexpr float kTracerSeconds = 0.05f;             // as practice's
constexpr sim::Tick kLeadTicks = 30 * sim::kTickHz; // the match restarts this long before its end
constexpr uint8_t kTurntableMesh = sim::kMaxKarts;  // the renderer's mesh after the 8 seats'
constexpr uint8_t kPedestalMesh = kTurntableMesh + 1;
constexpr float kSwitchFadeSeconds = 0.15f; // the arena change: this long to dark, the change, this long back
constexpr float kDegToRad = 3.14159265f / 180.0f;
constexpr float kTwoPi = 6.2831853f;

static_assert(static_cast<int>(sim::ArenaId::ProvingGrounds) == 0, "attractArena skips id 0");

[[nodiscard]] KartLook profileLook(const Profile& p)
{
    return clampLook(p.look, levelForXp(p.xp)); // as practice's: what your level unlocks
}

// The orbit: around focus at radius, kOrbitRise radii above it, looking at it.
[[nodiscard]] CameraView orbitView(core::Vec3 focus, float radius, float seconds)
{
    const float angle = 6.2831853f * std::fmod(seconds, kOrbitSeconds) / kOrbitSeconds;
    CameraView view;
    view.eye = focus + core::Vec3{std::sin(angle) * radius, kOrbitRise * radius, std::cos(angle) * radius};
    view.target = focus;
    return view;
}

// Where the karts play: the middle of the spawns and loot points, and how far the farthest of them is from it across
// the ground. Not the drawn bounds, which reach to the edges of Lava Isle's lava sea and Proving Grounds' field.
struct PlayArea {
    core::Vec3 middle;
    float reach = 0.0f;
};
[[nodiscard]] PlayArea playArea(const sim::ArenaDef& arena)
{
    std::vector<core::Vec3> points(arena.lootPoints);
    for (const sim::SpawnPoint& s : arena.spawns) {
        points.push_back(s.ground);
    }
    PlayArea area;
    for (const core::Vec3& p : points) {
        area.middle += p / static_cast<float>(points.size());
    }
    for (const core::Vec3& p : points) {
        area.reach = std::max(area.reach, std::hypot(p.x - area.middle.x, p.z - area.middle.z));
    }
    return area;
}

} // namespace

sim::ArenaId attractArena(uint64_t seed)
{
    return static_cast<sim::ArenaId>(1 + seed % static_cast<uint64_t>(sim::kArenaCount - 1));
}

core::Pose turntablePose(const CameraView& view, float aspect, float spinRad)
{
    constexpr float kDistance = 9.0f, kScreenX = 0.56f, kScreenY = -0.3f; // where on screen, as -1 to 1
    const core::Vec3 forward = core::normalized(view.target - view.eye);
    const core::Vec3 right = core::normalized(core::cross(forward, view.up));
    const core::Vec3 up = core::cross(right, forward);
    const float halfHeight = kDistance * std::tan(view.fovyDegrees * 0.5f * kDegToRad); // of the frame, at kDistance
    const core::Vec3 at =
        view.eye + forward * kDistance + right * (kScreenX * halfHeight * aspect) + up * (kScreenY * halfHeight);
    const float facing = std::atan2(-forward.x, -forward.z); // the kart's +Z towards the eye
    return {at, sim::yawRotation(facing + spinRad)};
}

MeshData pedestalMesh()
{
    constexpr int kSegments = 48;
    constexpr float kRadius = 1.45f, kDepth = 0.2f, kFoot = 0.94f; // the side slopes in to kFoot of the radius
    constexpr Rgba8 kShadow{18, 18, 28, 255}, kTop{66, 68, 92, 255}, kRim{232, 168, 56, 255}, kSide{34, 36, 52, 255};
    // Out from the middle, on the top: the kart's soft shadow fading into the top, then a gold band to the edge.
    constexpr std::array<std::pair<float, Rgba8>, 4> kRings{
        {{0.6f, kShadow}, {0.88f, kTop}, {0.92f, kRim}, {1.0f, kRim}}};
    const float top = -sim::rideHeight(sim::HandlingDef{}) - 0.02f; // just under the wheels
    const core::Vec3 up{0.0f, 1.0f, 0.0f};

    MeshData m;
    const auto ring = [&m](float radius, float y, Rgba8 color, auto normalAt) {
        const auto first = static_cast<int>(m.vertices.size());
        for (int i = 0; i < kSegments; ++i) {
            const float a = 6.2831853f * static_cast<float>(i) / kSegments;
            m.vertices.push_back({{radius * std::cos(a), y, radius * std::sin(a)}, normalAt(a), color});
        }
        return first;
    };
    // A triangle facing the way its first corner's normal does, whichever way round its corners come.
    const auto triangle = [&m](int a, int b, int c) {
        const std::vector<Vertex>& v = m.vertices;
        const core::Vec3 face = core::cross(v[b].position - v[a].position, v[c].position - v[a].position);
        const bool ccw = core::dot(face, v[a].normal) > 0.0f;
        m.indices.insert(m.indices.end(), {static_cast<uint16_t>(a), static_cast<uint16_t>(ccw ? b : c),
                                           static_cast<uint16_t>(ccw ? c : b)});
    };
    const auto band = [&triangle](int inner, int outer) {
        for (int i = 0; i < kSegments; ++i) {
            const int j = (i + 1) % kSegments;
            triangle(inner + i, inner + j, outer + j);
            triangle(inner + i, outer + j, outer + i);
        }
    };
    const auto flat = [up](float /*angle*/) { return up; };

    m.vertices.push_back({{0.0f, top, 0.0f}, up, kShadow}); // the middle, vertex 0
    int inner = ring(kRings[0].first * kRadius, top, kRings[0].second, flat);
    for (int i = 0; i < kSegments; ++i) {
        triangle(0, inner + i, inner + (i + 1) % kSegments);
    }
    for (size_t r = 1; r < kRings.size(); ++r) {
        const int outer = ring(kRings[r].first * kRadius, top, kRings[r].second, flat);
        band(inner, outer);
        inner = outer;
    }
    const auto outward = [](float a) { return core::normalized(core::Vec3{std::cos(a), 0.27f, std::sin(a)}); };
    const int sideTop = ring(kRadius, top, kSide, outward);
    band(sideTop, ring(kFoot * kRadius, top - kDepth, kSide, outward));
    return m;
}

struct AttractScene::Round {
    Round(const LocalMatchConfig& cfg, const sim::ArenaFeatures& features) : match(cfg), feed(features) {}

    struct LiveTracer {
        TracerDraw draw;
        float ageSeconds = 0;
    };

    LocalMatch match;
    MatchFeed feed;
    ParticleSystem particles;
    std::vector<LiveTracer> tracers;
};

AttractScene::AttractScene(App& app, uint64_t seed) : app_(app), seed_(seed), look_(profileLook(app.profile()))
{
    start();
    present(0.0f);
}

AttractScene::~AttractScene() = default;

const LocalMatch& AttractScene::match() const
{
    return round_->match;
}

void AttractScene::start()
{
    round_.reset(); // the old match's server thread is joined before the new one starts
    arena_ = attractArena(seed_ + roundNumber_);
    const sim::ArenaDef arena = sim::arenaDef(arena_);
    LocalMatchConfig cfg; // 8 karts, v1's rules, bots at normal
    cfg.arena = arena_;
    cfg.matchSeed = seed_ + roundNumber_ + 1;
    cfg.virtualTime = app_.options().fixedStep;
    cfg.botSeat0 = true;
    round_ = std::make_unique<Round>(cfg, arena.features);
    lootPoints_ = arena.lootPoints;
    visual_ = buildArenaVisual(arena);
    const PlayArea area = playArea(arena);
    orbitRadius_ = kOrbitReach * area.reach;
    focus_ = area.middle;
    arenaStale_ = true;
}

void AttractScene::update(float dtSeconds)
{
    const bool cut = app_.settings().reducedMotion; // no fade: the arena changes at once
    if (switchSeconds_ >= 0.0f) {
        switchSeconds_ += dtSeconds;
    }
    const net::PredictedClient& client = round_->match.client();
    if (client.predictedTick() + kLeadTicks >= client.rules().matchTicks) {
        switchSeconds_ = std::max(switchSeconds_, 0.0f);   // the fade to dark starts, if it had not
        if (cut || switchSeconds_ >= kSwitchFadeSeconds) { // at its darkest, which hides the rebuild's hitch
            ++roundNumber_;
            start();
        }
    }
    if (cut || switchSeconds_ >= 2.0f * kSwitchFadeSeconds) {
        switchSeconds_ = -1.0f;
    }
    round_->match.pump();
    present(dtSeconds);
}

void AttractScene::showLook(KartLook look)
{
    if (look != look_) {
        look_ = look;
        lookStale_ = true;
    }
}

float AttractScene::darkness() const
{
    if (switchSeconds_ < 0.0f) {
        return 0.0f;
    }
    return std::max(0.0f, 1.0f - std::abs(switchSeconds_ - kSwitchFadeSeconds) / kSwitchFadeSeconds);
}

// Between pumps (rule P5), as practice's present(), without the HUD, the sounds or the XP.
void AttractScene::present(float dtSeconds)
{
    Round& r = *round_;
    const net::PredictedClient& client = r.match.client();
    const sim::WorldState& world = client.presented();
    const float alpha = client.renderAlpha(r.match.nowUs());
    std::array<SeatPose, sim::kMaxKarts> seats{};
    core::Vec3 sum{};
    int driving = 0;
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        seats[seat] = {world.karts[seat].active != 0, client.renderPose(seat, alpha)};
        if (seats[seat].active && world.karts[seat].life == sim::LifeState::Driving) {
            sum += seats[seat].pose.position;
            ++driving;
        }
    }
    if (!app_.settings().reducedMotion) { // else the camera and the turntable hold still
        if (driving > 0) {
            focus_ += (sum / static_cast<float>(driving) - focus_) * (1.0f - std::exp(-dtSeconds / kFocusSeconds));
        }
        seconds_ = std::fmod(seconds_ + dtSeconds, kOrbitSeconds);
        spinRad_ = std::fmod(spinRad_ + kSpinRadPerSecond * dtSeconds, kTwoPi);
    }
    view_ = orbitView(focus_, orbitRadius_, seconds_);

    r.feed.update(client.predictedTick(), client.ledger().actions(), world, 0, dtSeconds);
    for (const FeedCue& cue : r.feed.cues()) {
        if (cue.kind == CueKind::Fade) {
            r.particles.fade(eventSeed(cue.event));
            continue;
        }
        if (const CueEffect effect = cueEffect(cue.kind); effect.burst) { // its sound is left out
            const sim::SimEvent key =
                cue.event.kind != sim::EventKind{}
                    ? cue.event
                    : sim::SimEvent{world.tick, {}, cue.seat, sim::kNoSeat, static_cast<uint8_t>(cue.kind), 0};
            r.particles.emit(*effect.burst, cue.position, eventSeed(key));
        }
        if (cue.kind == CueKind::Tracer || cue.kind == CueKind::SentryTracer) {
            r.tracers.push_back({{cue.position, cue.to, cue.seat}, 0.0f});
        }
    }
    r.particles.update(dtSeconds);
    for (Round::LiveTracer& t : r.tracers) {
        t.ageSeconds += dtSeconds;
    }
    std::erase_if(r.tracers, [](const Round::LiveTracer& t) { return t.ageSeconds > kTracerSeconds; });

    list_ = buildRenderList(seats, world, alpha, lootPoints_);
    for (const Round::LiveTracer& t : r.tracers) {
        list_.tracers.push_back(t.draw);
    }
    list_.particles = r.particles.particles();
    const core::Pose turntable = turntablePose(view_, aspect_, spinRad_);
    list_.karts.push_back(KartDraw{turntable, kTurntableMesh});
    list_.karts.push_back(KartDraw{turntable, kPedestalMesh});
}

void AttractScene::draw()
{
    const int w = GetRenderWidth(), h = GetRenderHeight();
    if (w > 0 && h > 0) {
        aspect_ = static_cast<float>(w) / static_cast<float>(h);
    }
    const sim::HandlingDef handling{}; // the match's
    std::string error;
    if (arenaStale_) {
        arenaStale_ = lookStale_ = false;
        std::vector<MeshData> karts;
        for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            karts.push_back(buildKartMesh(handling, seat)); // the bots wear the default look
        }
        karts.push_back(buildKartMesh(handling, 0, look_));
        karts.push_back(pedestalMesh());
        if (!app_.renderer().init(renderSettingsFrom(app_.options()), visual_, karts, error)) {
            app_.fail("the renderer could not start: " + error); // logs it; run() shows it and exits 4
        }
    } else if (lookStale_) {
        lookStale_ = false;
        if (!app_.renderer().replaceKartMesh(kTurntableMesh, buildKartMesh(handling, 0, look_), error)) {
            app_.fail("the turntable's kart could not be shown: " + error);
        }
    }
    const bool hidden = IsWindowMinimized(); // as practice's: the renderer skips 0 x 0
    app_.renderer().drawWorld(list_, view_, hidden ? 0 : w, hidden ? 0 : h);
    if (const float dark = darkness(); dark > 0.0f) {
        DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), Fade(Color{8, 10, 26, 255}, dark));
    }
}

ArenaPreviews::ArenaPreviews(App& app)
{
    const sim::HandlingDef handling{};
    std::vector<MeshData> karts;
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        karts.push_back(buildKartMesh(handling, seat));
    }
    RenderSettings settings = renderSettingsFrom(app.options());
    settings.renderScale = 2.0f; // supersampled: the post pass's bilinear halving averages each 2 x 2
    for (int id = 0; id < sim::kArenaCount; ++id) {
        const sim::ArenaDef arena = sim::arenaDef(static_cast<sim::ArenaId>(id));
        const ArenaVisual visual = buildArenaVisual(arena);
        std::string error;
        if (!app.renderer().init(settings, visual, karts, error)) {
            app.fail("the renderer could not start: " + error);
            return;
        }
        RenderList list;
        for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            const sim::SpawnPoint& s = arena.spawns[seat];
            list.karts.push_back(KartDraw{
                {s.ground + core::Vec3{0.0f, sim::rideHeight(handling), 0.0f}, sim::yawRotation(s.yawRad)}, seat});
        }
        for (const core::Vec3& p : arena.lootPoints) {
            list.loot.push_back(LootDraw{p + core::Vec3{0.0f, 0.9f, 0.0f}});
        }
        // From high up to the south-east, the whole play area in view.
        const PlayArea area = playArea(arena);
        CameraView view;
        view.eye = area.middle + core::Vec3{0.8f, 1.1f, 1.3f} * area.reach;
        view.target = area.middle;
        // Off screen, into a render texture of its own: the window may be covered or minimised (review, minor).
        const RenderTexture2D target = LoadRenderTexture(kWidth, kHeight);
        app.renderer().drawWorld(list, view, kWidth, kHeight, target.id);
        rlUnloadFramebuffer(target.id); // the framebuffer and its depth buffer go; the picture stays as a texture
        SetTextureFilter(target.texture, TEXTURE_FILTER_BILINEAR);
        textures_[static_cast<size_t>(id)] = target.texture.id;
    }
    app.renderer().shutdown(); // whoever draws next initialises it
}

ArenaPreviews::~ArenaPreviews()
{
    for (const unsigned id : textures_) {
        if (id != 0) {
            UnloadTexture(Texture2D{id, kWidth, kHeight, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8});
        }
    }
}

bool ArenaPreviews::draw(sim::ArenaId id, UiRect where, float alpha) const
{
    const auto index = static_cast<size_t>(id);
    if (index >= textures_.size() || textures_[index] == 0) {
        return false;
    }
    if (where.w <= 0.0f || where.h <= 0.0f) {
        return true; // nothing to fill
    }
    // The largest part of the picture with where's shape, from its middle; a negative height turns it upright.
    const auto w = static_cast<float>(kWidth), h = static_cast<float>(kHeight);
    const float scale = std::min(w / where.w, h / where.h);
    const Rectangle source{0.5f * (w - where.w * scale), 0.5f * (h - where.h * scale), where.w * scale,
                           -where.h * scale};
    const Texture2D texture{textures_[index], kWidth, kHeight, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    DrawTexturePro(texture, source, Rectangle{where.x, where.y, where.w, where.h}, Vector2{0.0f, 0.0f}, 0.0f,
                   Fade(WHITE, std::clamp(alpha, 0.0f, 1.0f)));
    return true;
}

} // namespace kr::game
