// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/screens/PracticeScreen.hpp"

#include "core/Hash.hpp"
#include "core/Pose.hpp"
#include "core/Vec3.hpp"
#include "game/app/App.hpp"
#include "game/app/Input.hpp"
#include "game/app/InputMap.hpp"
#include "game/app/SeatName.hpp"
#include "game/audio/Sfx.hpp"
#include "game/render/ArenaMesh.hpp"
#include "game/render/KartMesh.hpp"
#include "game/render/MeshData.hpp"
#include "game/render/Renderer.hpp"
#include "game/screens/Screens.hpp"
#include "game/ui/Hud.hpp"
#include "game/ui/HudLayout.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/model/ArenaIds.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <raylib.h>
#include <set>
#include <system_error>
#include <vector>

namespace kr::game {

namespace {

// A number for the telemetry, in fixed notation through to_chars, never printf's %f (the same digits on Linux and
// MinGW); null if it is not finite, so that the line stays JSON.
std::string number(float value)
{
    std::array<char, 32> text{};
    const auto [end, status] =
        std::to_chars(text.data(), text.data() + text.size(), static_cast<double>(value), std::chars_format::fixed, 3);
    return status == std::errc{} && std::isfinite(value) ? std::string(text.data(), end) : "null";
}

const char* boolean(bool value)
{
    return value ? "true" : "false";
}

constexpr sim::Tick kSmokeTicks = 6;    // a wrecked kart's smoke: one puff every 0.1 s (wave-A contract notes)
constexpr float kTracerSeconds = 0.05f; // a Stinger tracer stays up for one round's 3 ticks, so the stream is unbroken

// D13's banner: the first row of the standings, or "DRAW" when the first place is shared.
std::string winnerText(std::span<const sim::StandingRow> standings, uint8_t ownSeat)
{
    if (standings.empty()) {
        return "";
    }
    if (standings.size() > 1 && standings[1].rank == standings[0].rank) {
        return "DRAW";
    }
    return standings[0].seat == ownSeat ? "YOU WIN" : seatName(standings[0].seat, ownSeat) + " WINS";
}

} // namespace

MatchPhase matchPhase(const sim::WorldState& predicted, const sim::MatchRules& rules)
{
    if (!sim::matchOver(predicted, rules)) {
        return MatchPhase::Playing;
    }
    return predicted.tick - rules.matchTicks < kWinnerTicks ? MatchPhase::Ended : MatchPhase::Results;
}

CueEffect cueEffect(CueKind kind)
{
    switch (kind) {
    case CueKind::Explosion:
        return {Burst::Explosion, SfxId::Explosion};
    case CueKind::MineBlast:
        return {Burst::MineBlast, SfxId::MineBlast};
    case CueKind::Wreck:
        return {Burst::Wreck, SfxId::Wreck};
    case CueKind::Pickup:
        return {Burst::Pickup, SfxId::Pickup};
    case CueKind::HitSpark:
        return {Burst::HitSpark, SfxId::Hit};
    case CueKind::Tracer:
        return {std::nullopt, SfxId::StingerRound};
    case CueKind::Respawn:
        return {Burst::Respawn, SfxId::Respawn};
    case CueKind::SpikeOn:
        return {Burst::SpikeOn, SfxId::SpikeOn};
    case CueKind::Launch:
        return {std::nullopt, SfxId::RocketLaunch};
    case CueKind::Drop:
        return {std::nullopt, SfxId::MineDrop};
    case CueKind::Fade:
        break;
    }
    return {};
}

uint32_t eventSeed(const sim::SimEvent& e)
{
    const uint64_t hash = core::fnv1a64(std::as_bytes(std::span{&e, 1})); // 12 bytes, no padding (Events.hpp)
    return static_cast<uint32_t>(hash ^ (hash >> 32));
}

uint8_t cameraSeat(MatchPhase phase, uint8_t ownSeat, std::optional<uint8_t> killer,
                   std::span<const sim::StandingRow> standings)
{
    if (phase != MatchPhase::Playing) {
        return standings.empty() ? ownSeat : standings.front().seat;
    }
    return killer.value_or(ownSeat);
}

bool playAgainPressed(bool results, bool enterDown, bool enterWasDown, bool altDown)
{
    return results && enterDown && !enterWasDown && !altDown;
}

HudModel matchHud(const sim::WorldState& predicted, const sim::MatchState& confirmed, const sim::MatchRules& rules,
                  uint8_t ownSeat, const MatchFeed& feed, std::span<const SeatPose, sim::kMaxKarts> drawn)
{
    const sim::KartState& own = predicted.karts[ownSeat];
    const MatchPhase phase = matchPhase(predicted, rules);
    HudModel m;
    m.match = rules.combat;
    m.ownSeat = ownSeat;
    m.health = own.health;
    m.ticksLeft = predicted.tick < rules.matchTicks ? rules.matchTicks - predicted.tick : 0;
    m.standings = sim::standings(confirmed, predicted.karts);
    m.weapon = static_cast<sim::WeaponKind>(own.weapon);
    m.ammo = own.ammo;
    m.weaponCooldown = own.weaponCooldown;
    for (const FeedLine& line : feed.killFeed()) {
        m.killFeed.push_back(line.text);
    }
    m.banner = phase == MatchPhase::Playing ? feed.banner() : winnerText(m.standings, ownSeat);
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        if (seat != ownSeat && drawn[seat].active) {
            m.tags.push_back({drawn[seat].pose.position, seat, predicted.karts[seat].health});
        }
    }
    m.wrecked = phase == MatchPhase::Playing && own.active != 0 && own.life == sim::LifeState::Wrecked;
    m.killer = feed.deathCameraSeat();
    m.respawnTicks = own.respawnTicks;
    m.results = phase == MatchPhase::Results;
    return m;
}

struct PracticeScreen::Round {
    explicit Round(const LocalMatchConfig& cfg) : match(cfg) {}

    struct LiveTracer {
        TracerDraw draw;
        float ageSeconds = 0;
    };

    LocalMatch match;
    MatchFeed feed;
    ParticleSystem particles;
    std::vector<LiveTracer> tracers;
    std::set<sim::SimEvent> cancelled; // every event the ledger cancelled, for cancel_then_play
    sim::Tick smokeTick = 0;           // the predicted tick of the last frame, for the smoke's cadence
    bool endSounded = false;           // MatchEnd has played
    // The telemetry's counts.
    int plays = 0, confirms = 0, cancels = 0, cancelThenPlay = 0, entities = 0, pickups = 0, wrecks = 0, respawns = 0;

    void count(const net::LedgerAction& a)
    {
        switch (a.kind) {
        case net::LedgerActionKind::Play:
            ++plays;
            cancelThenPlay += cancelled.contains(a.event) ? 1 : 0;
            break;
        case net::LedgerActionKind::Confirm:
            ++confirms;
            entities += a.event.kind == sim::EventKind::EntitySpawned ? 1 : 0;
            pickups += a.event.kind == sim::EventKind::LootPicked ? 1 : 0;
            wrecks += a.event.kind == sim::EventKind::KartWrecked ? 1 : 0;
            break;
        case net::LedgerActionKind::Cancel:
            ++cancels;
            cancelled.insert(a.event);
            break;
        }
    }
};

// The player's seat in practice is 0: the client takes the lowest free one, and the bots (or scripted karts) hold the
// rest (LocalMatch).
PracticeScreen::PracticeScreen(App& app, LocalMatchConfig first)
    : app_(app), online_(first.online != nullptr), ownSeat_(online_ ? first.start.seat : 0),
      round_(std::make_unique<Round>(first))
{
    // Online, StartMatch's arena: its decoder takes only ids in ArenaIds.
    const sim::ArenaDef arena = online_ ? net::arenaForId(first.start.arenaId).value() : sim::provingGrounds();
    spawns_ = arena.spawns;
    lootPoints_ = arena.lootPoints;
    const sim::HandlingDef handling{}; // the match's: ClientConfig's and MatchConfig's default
    std::vector<MeshData> karts;
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        karts.push_back(buildKartMesh(handling, seat));
    }
    std::string error;
    if (!app_.renderer().init(renderSettingsFrom(app_.options()), buildArenaVisual(arena), karts, error)) {
        app_.fail("the renderer could not start: " + error); // logs it; run() shows it and exits 4
    }
}

PracticeScreen::~PracticeScreen() = default;

void PracticeScreen::update(float dtSeconds)
{
    const Input& input = app_.input();
    if (input.pressed(Action::Pause)) {
        paused_ = !paused_;
    }
    const bool results = hud_.results; // the overlay as last drawn
    if ((paused_ || results) && input.pressed(Action::Quit)) {
        app_.quit();
    }
    const auto down = [&input](Key k) { return input.state().keys[static_cast<size_t>(k)]; };
    const bool enter = down(Key::Enter);
    if (!online_ && playAgainPressed(results, enter, enterHeld_, down(Key::LeftAlt) || down(Key::RightAlt))) {
        round_.reset(); // the old match's server thread is joined before the new one starts
        round_ = std::make_unique<Round>(matchConfigFrom(app_.options(), ++matchNumber_));
        paused_ = false;
    }
    enterHeld_ = enter;
    // Paused, your kart gets neutral input and the match runs on, as online (D5).
    round_->match.setLocalInput(paused_ ? sim::InputCmd{} : input.drive());
    round_->match.pump();
    present(dtSeconds);
}

void PracticeScreen::present(float dtSeconds)
{
    Round& r = *round_;
    // Between pumps (rule P5): each seat one tick behind the newest prediction, blended by how far the tick clock has
    // got through the current tick (D10).
    const net::PredictedClient& client = r.match.client();
    const sim::WorldState& world = client.presented(); // M5 D14: a kart with a tentative wreck held as it was
    const sim::MatchRules& rules = client.rules();
    const float alpha = client.renderAlpha(r.match.nowUs());
    std::array<SeatPose, sim::kMaxKarts> seats{};
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        seats[seat] = {world.karts[seat].active != 0, client.renderPose(seat, alpha)};
    }
    own_ = seats[ownSeat_];

    const std::span<const net::LedgerAction> actions = client.ledger().actions();
    for (const net::LedgerAction& a : actions) {
        r.count(a);
    }
    r.feed.update(client.predictedTick(), actions, world, ownSeat_, dtSeconds);

    // The camera follows your kart (your spawn point until it is in the match), your killer while you are wrecked, and
    // the winner once the match is over (D13).
    const MatchPhase phase = matchPhase(world, rules);
    const std::vector<sim::StandingRow> standings = sim::standings(client.confirmedMatch(), world.karts);
    const SeatPose& followed = seats[cameraSeat(phase, ownSeat_, r.feed.deathCameraSeat(), standings)];
    const sim::SpawnPoint& spawn = spawns_[ownSeat_];
    view_ = camera_.update(followed.active ? followed.pose : core::Pose{spawn.ground, sim::yawRotation(spawn.yawRad)},
                           dtSeconds);

    // The cues: particles, sounds (none when the run is silent: rule P9) and fades.
    SfxBank* const sfx = app_.sfx();
    for (const FeedCue& cue : r.feed.cues()) {
        r.respawns += cue.kind == CueKind::Respawn ? 1 : 0;
        if (cue.kind == CueKind::Fade) {
            r.particles.fade(eventSeed(cue.event));
            continue;
        }
        const CueEffect effect = cueEffect(cue.kind);
        if (effect.burst) {
            // A cue with no event (a spark, a respawn, the Spike Ring) is told apart by its tick, seat and kind.
            const sim::SimEvent key =
                cue.event.kind != sim::EventKind{}
                    ? cue.event
                    : sim::SimEvent{world.tick, {}, cue.seat, sim::kNoSeat, static_cast<uint8_t>(cue.kind), 0};
            r.particles.emit(*effect.burst, cue.position, eventSeed(key));
        }
        if (cue.kind == CueKind::Tracer) {
            r.tracers.push_back({{cue.position, cue.to, cue.seat}, 0.0f});
        }
        if (sfx != nullptr && effect.sound) {
            sfx->play(*effect.sound, mixFor(view_, cue.position));
        }
    }
    if (phase != MatchPhase::Playing && !r.endSounded) {
        r.endSounded = true;
        if (sfx != nullptr) {
            sfx->play(SfxId::MatchEnd, 0.5f, 1.0f);
        }
    }
    if (world.tick / kSmokeTicks != r.smokeTick / kSmokeTicks) { // wrecks trail smoke
        for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            if (seats[seat].active && world.karts[seat].life == sim::LifeState::Wrecked) {
                r.particles.emit(Burst::Smoke, seats[seat].pose.position,
                                 eventSeed({world.tick, {}, seat, sim::kNoSeat, 0xFF, 0}));
            }
        }
    }
    r.smokeTick = world.tick;
    r.particles.update(dtSeconds);
    for (Round::LiveTracer& t : r.tracers) {
        t.ageSeconds += dtSeconds;
    }
    std::erase_if(r.tracers, [](const Round::LiveTracer& t) { return t.ageSeconds > kTracerSeconds; });

    const std::span<const core::Vec3> loot =
        rules.combat ? std::span<const core::Vec3>(lootPoints_) : std::span<const core::Vec3>{};
    list_ = buildRenderList(seats, world, alpha, loot);
    for (const Round::LiveTracer& t : r.tracers) {
        list_.tracers.push_back(t.draw);
    }
    list_.particles = r.particles.particles();

    hud_ = matchHud(world, client.confirmedMatch(), rules, ownSeat_, r.feed, seats);
    hud_.fps = app_.fps();
    hud_.pingMs = client.stats().srttUs > 0 ? static_cast<int>(client.stats().srttUs / 1000) : -1;
    hud_.synced = client.synced();
    hud_.paused = paused_;
    hud_.view = view_;
}

void PracticeScreen::draw()
{
    // Minimised, raylib keeps the last size (its framebuffer callback ignores 0 x 0), so 0 x 0 is passed here, which
    // the renderer skips (review m1).
    const bool hidden = IsWindowMinimized();
    app_.renderer().drawWorld(list_, view_, hidden ? 0 : GetRenderWidth(), hidden ? 0 : GetRenderHeight());
    drawHud(hud_, GetScreenWidth(), GetScreenHeight());
}

std::string PracticeScreen::telemetry() const
{
    const Round& r = *round_;
    const net::PredictedClient& client = r.match.client();
    const sim::WorldState& world = client.predicted();
    int active = 0;
    for (const sim::KartState& kart : world.karts) {
        active += kart.active != 0 ? 1 : 0;
    }
    const sim::KartState& own = world.karts[ownSeat_];
    const net::ClientStats& stats = client.stats();
    const auto field = [](const char* name, int value) {
        return std::string(",\"") + name + "\":" + std::to_string(value);
    };
    return std::string("{\"synced\":") + boolean(client.synced()) + ",\"seat\":" + std::to_string(client.seat()) +
           ",\"tick\":" + std::to_string(client.predictedTick()) + ",\"active\":" + boolean(own.active != 0) +
           ",\"x\":" + number(own.position.x) + ",\"y\":" + number(own.position.y) +
           ",\"z\":" + number(own.position.z) + ",\"speed\":" + number(length(own.velocity)) + ",\"rendered\":[" +
           number(own_.pose.position.x) + "," + number(own_.pose.position.y) + "," + number(own_.pose.position.z) +
           "],\"karts_active\":" + std::to_string(active) + ",\"corrections\":" + std::to_string(stats.corrections) +
           ",\"resyncs\":" + std::to_string(stats.resyncs) + ",\"stalls\":" + std::to_string(stats.stalls) +
           field("health", own.health) + field("weapon", own.weapon) + field("ammo", own.ammo) +
           ",\"life\":" + (own.life == sim::LifeState::Wrecked ? "\"wrecked\"" : "\"driving\"") +
           field("score", client.confirmedMatch().seats[ownSeat_].score) + field("entities", r.entities) +
           field("pickups", r.pickups) + field("wrecks", r.wrecks) + field("respawns", r.respawns) +
           field("plays", r.plays) + field("confirms", r.confirms) + field("cancels", r.cancels) +
           field("cancel_then_play", r.cancelThenPlay) +
           ",\"match_over\":" + boolean(sim::matchOver(world, client.rules())) +
           ",\"results\":" + boolean(hud_.results) + ",\"match\":" + std::to_string(matchNumber_) +
           ",\"presented_differs\":" + boolean(&client.presented() != &client.predicted()) + "}";
}

std::string PracticeScreen::finish()
{
    LocalMatch& match = round_->match;
    match.stop();
    const sim::SpawnPoint& spawn = spawns_[ownSeat_];
    // The Status panel at the final size, the one drawHud uses (on X11 the framebuffer's), rounded inwards and inset by
    // 1 px: its pixels are the HUD's alone, so test-offscreen.sh compares them exactly across render scales.
    const UiRect panel = hudPanel(HudPanel::Status, GetScreenWidth(), GetScreenHeight());
    const int left = static_cast<int>(std::ceil(panel.x)) + 1;
    const int top = static_cast<int>(std::ceil(panel.y)) + 1;
    const int right = static_cast<int>(std::floor(panel.x + panel.w)) - 1;
    const int bottom = static_cast<int>(std::floor(panel.y + panel.h)) - 1;
    return "{\"client_owner_thread_violations\":" + std::to_string(match.clientOwnerThreadViolations()) +
           ",\"server_owner_thread_violations\":" + std::to_string(match.serverOwnerThreadViolations()) +
           ",\"spawn\":[" + number(spawn.ground.x) + "," + number(spawn.ground.z) + "," + number(spawn.yawRad) +
           "],\"hud_status_panel\":[" + std::to_string(left) + "," + std::to_string(top) + "," +
           std::to_string(right - left) + "," + std::to_string(bottom - top) + "]}";
}

bool PracticeScreen::ready() const
{
    return round_->match.client().synced();
}

const LocalMatch& PracticeScreen::match() const
{
    return round_->match;
}

std::unique_ptr<Screen> makePracticeScreen(App& app)
{
    return std::make_unique<PracticeScreen>(app, matchConfigFrom(app.options()));
}

// Task 17's stub, so that Task 18's title links: Task 19 builds the match from the setup.
std::unique_ptr<Screen> makePracticeScreen(App& app, const PracticeSetup& /*setup*/)
{
    return makePracticeScreen(app);
}

} // namespace kr::game
