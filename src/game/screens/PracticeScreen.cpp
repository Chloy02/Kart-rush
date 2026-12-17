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
#include "game/save/Cosmetics.hpp"
#include "game/save/Profile.hpp"
#include "game/screens/Screens.hpp"
#include "game/ui/Hud.hpp"
#include "game/ui/HudLayout.hpp"
#include "game/ui/KeyNames.hpp"
#include "net/client/PredictedClient.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/Arenas.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <limits>
#include <raylib.h>
#include <set>
#include <system_error>
#include <utility>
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
constexpr float kEngineGain = 0.5f;     // an engine at full loudness, under the effects bus
constexpr float kMaxSpeedRatio = 1.5f;  // Overdrive's top speed is 1.45 times the plain one
constexpr int kTopLevel = 20;           // clampLook at the top level drops only values the catalogue does not have
constexpr float kEngineSeconds = 1.0f / 120.0f; // the engines are updated at most 120 times a second (review M2)

// Your look in practice: the profile's, as far as your level unlocks it (D23).
KartLook ownLook(const Profile& p)
{
    return clampLook(p.look, levelForXp(p.xp));
}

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

// This frame's menu move from the Menu actions' edges, the first wins (TitleScreen's, without its text fields).
MenuNav menuNav(const Input& in)
{
    constexpr std::array<std::pair<Action, MenuNav>, 6> kMoves{{{Action::MenuUp, MenuNav::Up},
                                                                {Action::MenuDown, MenuNav::Down},
                                                                {Action::MenuLeft, MenuNav::Left},
                                                                {Action::MenuRight, MenuNav::Right},
                                                                {Action::MenuSelect, MenuNav::Select},
                                                                {Action::MenuBack, MenuNav::Back}}};
    for (const auto& [action, nav] : kMoves) {
        if (in.pressed(action)) {
            return nav;
        }
    }
    return MenuNav::None;
}

MenuLayout layoutOf(const Menu& m)
{
    const int w = GetScreenWidth(), h = GetScreenHeight();
    return layoutMenu(m, w, h, menuScale(w, h));
}

// Your level and the way through it, as the title's profile chip has them (Progression: level L starts at 50 L (L - 1)
// XP); 1 at the top level.
struct LevelProgress {
    int level;
    float fraction;
    std::string text;
};
LevelProgress levelProgress(uint32_t xp)
{
    const int level = levelForXp(xp);
    if (level == levelForXp(std::numeric_limits<uint32_t>::max())) {
        return {level, 1.0f, "Top level"};
    }
    const auto start = [](int l) { return 50u * static_cast<uint32_t>(l) * static_cast<uint32_t>(l - 1); };
    const uint32_t into = xp - start(level), span = start(level + 1) - start(level);
    return {level, static_cast<float>(into) / static_cast<float>(span),
            std::to_string(into) + " / " + std::to_string(span) + " XP"};
}

// The Controls page's card: the bound keys (keyName) and the pad's fixed buttons.
std::vector<ControlRow> controlRows(const Bindings& b)
{
    const auto keys = [&b](Bindable a) {
        std::vector<std::string> out;
        for (const KeyCode k : b.keys[static_cast<size_t>(a)]) {
            if (k > 0) {
                out.emplace_back(keyName(k));
            }
        }
        return out;
    };
    return {{"Throttle", keys(Bindable::Throttle), {"RT"}},
            {"Brake / reverse", keys(Bindable::Brake), {"LT"}},
            {"Steer left", keys(Bindable::SteerLeft), {"L stick"}},
            {"Steer right", keys(Bindable::SteerRight), {"L stick"}},
            {"Fire", keys(Bindable::Fire), {"A", "RB"}},
            {"Pause", keys(Bindable::Pause), {"Start"}},
            {"Fullscreen", {"F11"}, {}},
            {"Screenshot", {"F12"}, {}}};
}

constexpr const char* kResume = "Resume";
constexpr const char* kControls = "Controls";
constexpr const char* kPlayAgain = "Play again";
constexpr const char* kBack = "Back";

} // namespace

Menu matchMenu(MatchMenu page, bool online, bool toTitle)
{
    Menu m;
    switch (page) {
    case MatchMenu::Pause:
        m.title = "PAUSED";
        m.items = {{.label = kResume, .style = ItemStyle::Primary},
                   {.label = kControls},
                   {.label = toTitle ? "Quit to title" : "Quit"}};
        break;
    case MatchMenu::Controls:
        m.title = "CONTROLS";
        m.items = {{.label = kBack}};
        break;
    case MatchMenu::Results:
        m.title = kResultsTitle;
        if (!online) {
            m.items.push_back({.label = kPlayAgain, .style = ItemStyle::Primary});
        }
        m.items.push_back({.label = toTitle ? "Back to title" : "Quit"});
        break;
    case MatchMenu::None:
        break;
    }
    return m;
}

MatchMenuAct matchMenuAct(MatchMenu page, const Menu& m, MenuOutcome outcome)
{
    if (outcome == MenuOutcome::Back) {
        return page == MatchMenu::Pause      ? MatchMenuAct::Resume
               : page == MatchMenu::Controls ? MatchMenuAct::CloseControls
                                             : MatchMenuAct::None;
    }
    if (outcome != MenuOutcome::Selected || m.focus < 0 || static_cast<size_t>(m.focus) >= m.items.size()) {
        return MatchMenuAct::None;
    }
    const std::string& label = m.items[static_cast<size_t>(m.focus)].label;
    return label == kResume      ? MatchMenuAct::Resume
           : label == kControls  ? MatchMenuAct::OpenControls
           : label == kBack      ? MatchMenuAct::CloseControls
           : label == kPlayAgain ? MatchMenuAct::PlayAgain
                                 : MatchMenuAct::Quit; // "Quit", "Quit to title", "Back to title"
}

MatchPhase matchPhase(const sim::WorldState& predicted, const sim::MatchRules& rules)
{
    if (!sim::matchOver(predicted, rules)) {
        return MatchPhase::Playing;
    }
    return predicted.tick - rules.matchTicks < kWinnerTicks ? MatchPhase::Ended : MatchPhase::Results;
}

MusicTrack matchMusic(sim::ArenaId arena, const sim::WorldState& predicted, const sim::MatchRules& rules)
{
    if (matchPhase(predicted, rules) == MatchPhase::Results) {
        return MusicTrack::Menu;
    }
    const bool finalMinute = rules.combat && predicted.tick + kFinalMinuteTicks >= rules.matchTicks;
    return finalMinute ? MusicTrack::FinalMinute : arenaTrack(arena);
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
    case CueKind::ShellLob:
        return {std::nullopt, SfxId::ShellLob};
    case CueKind::ShellBlast:
        return {Burst::ShellBlast, SfxId::ShellBlast};
    case CueKind::FrostShot:
        return {std::nullopt, SfxId::FrostShot};
    case CueKind::FrostHit:
        return {Burst::FrostHit, std::nullopt};
    case CueKind::Freeze:
        return {std::nullopt, SfxId::Freeze};
    case CueKind::Shatter:
        return {Burst::Shatter, SfxId::Shatter};
    case CueKind::OverdriveOn:
        return {Burst::OverdriveOn, SfxId::OverdriveOn};
    case CueKind::SentryDeploy:
        return {Burst::SentryDeploy, SfxId::SentryDeploy};
    case CueKind::SentryTracer:
        return {std::nullopt, SfxId::SentryRound};
    case CueKind::PadLaunch:
        return {Burst::PadLaunch, SfxId::PadLaunch};
    case CueKind::Teleport:
        return {Burst::Teleport, SfxId::Teleport};
    case CueKind::LavaSink:
        return {Burst::LavaSplash, SfxId::LavaHiss};
    case CueKind::Fade:
        break;
    }
    return {};
}

EngineVoice engineVoice(const sim::KartState& k, float topSpeed, SfxMix mix, std::optional<int8_t> ownThrottle)
{
    if (k.active == 0 || k.life != sim::LifeState::Driving || !(topSpeed > 0.0f)) {
        return {}; // gain 0
    }
    const float load = ownThrottle ? static_cast<float>(std::abs(*ownThrottle)) / 127.0f : 0.0f;
    EngineVoice v;
    v.rate = 0.6f + 1.2f * std::min(length(k.velocity) / topSpeed, kMaxSpeedRatio) + 0.15f * load;
    v.gain = std::min(kEngineGain * mix.volume * (ownThrottle ? 0.7f + 0.6f * load : 1.0f), 1.0f);
    v.pan = mix.pan;
    return v;
}

MatchResult matchResult(std::span<const sim::StandingRow> standings, uint8_t ownSeat, int kills)
{
    const auto own = std::find_if(standings.begin(), standings.end(),
                                  [ownSeat](const sim::StandingRow& r) { return r.seat == ownSeat; });
    return {.kills = kills, .finished = true, .won = own != standings.end() && own->rank == 1};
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
    Round(const LocalMatchConfig& cfg, const sim::ArenaFeatures& features) : match(cfg), feed(features) {}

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
    bool xpAwarded = false;            // M6 D22: once, at the results
    int kills = 0;                     // your confirmed kills, for the XP
    int xpGained = 0;                  // the XP awarded at the results
    // The telemetry's counts.
    int plays = 0, confirms = 0, cancels = 0, cancelThenPlay = 0, entities = 0, pickups = 0, wrecks = 0, respawns = 0;

    void count(const net::LedgerAction& a, uint8_t ownSeat)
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
            kills += a.event.kind == sim::EventKind::KartWrecked && a.event.seatB == ownSeat && a.event.seatA != ownSeat
                         ? 1
                         : 0;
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
    : app_(app), config_(first), online_(first.online != nullptr), ownSeat_(online_ ? first.start.seat : 0)
{
    const sim::ArenaDef arena = arenaOf(first); // online, StartMatch's
    const auto arenaId = online_ ? static_cast<sim::ArenaId>(first.start.arenaId) : first.arena;
    arenaName_ = arena.name;
    arena_ = arenaId;
    features_ = arena.features;
    round_ = std::make_unique<Round>(first, features_);
    spawns_ = arena.spawns;
    lootPoints_ = arena.lootPoints;
    const sim::HandlingDef handling{}; // the match's: ClientConfig's and MatchConfig's default
    topSpeed_ = handling.topSpeed;
    std::vector<MeshData> karts;
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        // A look from the network is clamped before it indexes the catalogue (D23); the default look is the old mesh.
        karts.push_back(buildKartMesh(handling, seat, clampLook(first.looks[seat], kTopLevel)));
    }
    std::string error;
    if (!app_.renderer().init(renderSettingsFrom(app_.options()), buildArenaVisual(arena), karts, error)) {
        app_.fail("the renderer could not start: " + error); // logs it; run() shows it and exits 4
    }
}

PracticeScreen::~PracticeScreen()
{
    if (SfxBank* const sfx = app_.sfx(); sfx != nullptr) {
        for (uint8_t seat = 0; seat < kEngineVoices; ++seat) {
            sfx->setEngine(seat, {}); // the engines stop with the match
        }
    }
}

void PracticeScreen::update(float dtSeconds)
{
    if (left_) {
        return;
    }
    Input& input = app_.input();
    const auto down = [&input](Key k) { return input.state().keys[static_cast<size_t>(k)]; };
    const bool enter = down(Key::Enter);
    syncMenu();
    if (shown_ == MatchMenu::None) {
        if (input.pressed(Action::Pause)) {
            paused_ = true;
        }
    } else {
        MenuNav nav = menuNav(input);
        if (nav == MenuNav::Select && enter &&
            !playAgainPressed(true, enter, enterHeld_, down(Key::LeftAlt) || down(Key::RightAlt))) {
            nav = MenuNav::None; // Alt let go while Enter is still down: no press (review M1)
        }
        const MenuOutcome keys = navigate(menu_, nav);
        const DeviceState& d = input.state();
        const MenuOutcome mouse =
            point(menu_, layoutOf(menu_), {d.mouseX, d.mouseY, d.mouseMoved, d.mouseLeft}, pointer_);
        MatchMenuAct a = matchMenuAct(shown_, menu_, keys);
        a = a != MatchMenuAct::None ? a : matchMenuAct(shown_, menu_, mouse);
        if (a == MatchMenuAct::None && paused_ && nav != MenuNav::Back && input.pressed(Action::Pause)) {
            a = MatchMenuAct::Resume; // P or the pad's Start, as they paused (Esc is Back, above)
        }
        if (input.pressed(Action::Quit)) {
            a = MatchMenuAct::Quit; // Q, as before the menus
        }
        if (SfxBank* const sfx = app_.sfx(); sfx != nullptr) {
            const bool moved = keys == MenuOutcome::Moved || mouse == MenuOutcome::Moved;
            if (a != MatchMenuAct::None || moved) {
                sfx->play(a == MatchMenuAct::None                                         ? SfxId::UiMove
                          : a == MatchMenuAct::Resume || a == MatchMenuAct::CloseControls ? SfxId::UiBack
                                                                                          : SfxId::UiSelect,
                          0.5f, 1.0f);
            }
        }
        act(a);
        if (left_) {
            return;
        }
    }
    enterHeld_ = enter;
    const sim::InputCmd drive = input.drive();
    throttle_ = paused_ ? int8_t{0} : drive.throttle;
    const bool fireHeld = !paused_ && (drive.buttons & sim::kFireHeld) != 0;
    fireHeldSeconds_ = fireHeld ? fireHeldSeconds_ + dtSeconds : 0.0f;
    // Paused, your kart gets neutral input and the match runs on, as online (D5).
    round_->match.setLocalInput(paused_ ? sim::InputCmd{} : drive);
    round_->match.pump();
    present(dtSeconds);
    syncMenu();
    stepMotion(motion_, menu_, dtSeconds);
}

void PracticeScreen::syncMenu()
{
    paused_ = paused_ && !hud_.results; // the results take over from a pause
    const MatchMenu want = hud_.results ? MatchMenu::Results
                           : !paused_   ? MatchMenu::None
                           : controls_  ? MatchMenu::Controls
                                        : MatchMenu::Pause;
    if (want == shown_) {
        return;
    }
    const Menu old = std::exchange(menu_, matchMenu(want, online_, quitsToTitle(app_.options())));
    if (shown_ == MatchMenu::None) {
        motion_ = {};
    } else {
        changePage(motion_, old, layoutOf(old));
    }
    pointer_ = {};
    shown_ = want;
}

void PracticeScreen::act(MatchMenuAct a)
{
    switch (a) {
    case MatchMenuAct::Resume:
        paused_ = controls_ = false;
        app_.input().swallowHeldFire(); // Space or the pad's A resumed: no shot
        break;
    case MatchMenuAct::OpenControls:
    case MatchMenuAct::CloseControls:
        controls_ = a == MatchMenuAct::OpenControls;
        break;
    case MatchMenuAct::PlayAgain:
        if (!online_) {
            playAgain();
        }
        break;
    case MatchMenuAct::Quit:
        quit();
        break;
    case MatchMenuAct::None:
        break;
    }
}

void PracticeScreen::playAgain()
{
    round_.reset(); // the old match's server thread is joined before the new one starts
    LocalMatchConfig next = config_;
    next.matchSeed = ++matchNumber_;
    round_ = std::make_unique<Round>(next, features_);
    paused_ = controls_ = false;
    app_.input().swallowHeldFire();
}

void PracticeScreen::quit()
{
    if (quitsToTitle(app_.options())) { // online, the title replaces OnlineScreen, which holds this one
        app_.setScreen(makeTitleScreen(app_));
        left_ = true;
        return;
    }
    app_.quit();
}

MenuChrome PracticeScreen::chrome() const
{
    const LevelProgress p = levelProgress(app_.profile().xp);
    MenuChrome c;
    c.player = app_.settings().name;
    c.level = p.level;
    c.xp = p.fraction;
    c.xpText = p.text;
    c.gamepad = app_.input().lastDevice() == Device::Gamepad;
    c.reducedMotion = app_.settings().reducedMotion;
    return c;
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
        r.count(a, ownSeat_);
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
        if (cue.kind == CueKind::Tracer || cue.kind == CueKind::SentryTracer) {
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
    const MusicTrack music = matchMusic(arena_, world, rules);
    if (sfx != nullptr && music_ != music) {
        sfx->setMusic(music);
        music_ = music;
    }
    engineSeconds_ += dtSeconds;
    if (sfx != nullptr && engineSeconds_ >= kEngineSeconds) { // 8 posts each: a fast frame rate would fill the queue
        engineSeconds_ = 0.0f;
        for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            const std::optional<int8_t> load = seat == ownSeat_ ? std::optional<int8_t>(throttle_) : std::nullopt;
            sfx->setEngine(seat,
                           engineVoice(world.karts[seat], topSpeed_, mixFor(view_, seats[seat].pose.position), load));
        }
    }
    // M6 D22: the match's XP, once, at the results, into the profile, which is saved (App::saveProfile: only when it
    // may be written).
    if (phase == MatchPhase::Results && !r.xpAwarded) {
        r.xpAwarded = true;
        const MatchResult result = matchResult(standings, ownSeat_, r.kills);
        Profile& profile = app_.profile();
        r.xpGained = matchXp(result);
        profile.xp += static_cast<uint32_t>(r.xpGained);
        profile.matches += 1;
        profile.kills += static_cast<uint32_t>(std::max(result.kills, 0));
        profile.wins += result.won ? 1u : 0u;
        app_.saveProfile();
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
    hud_.arena = arena_;
    hud_.view = view_;
    hud_.gamepad = app_.input().lastDevice() == Device::Gamepad;
    const KeyCode fire = app_.settings().bindings.keys[static_cast<size_t>(Bindable::Fire)][0];
    hud_.fireKey = hud_.gamepad ? "A" : fire > 0 ? std::string(keyName(fire)) : std::string();
    if (hud_.weapon == sim::WeaponKind::Boomer && fireHeldSeconds_ > 0.0f) { // the charge while fire is held
        hud_.charge = chargeFraction(static_cast<uint32_t>(fireHeldSeconds_ * static_cast<float>(sim::kTickHz)));
    }
}

void PracticeScreen::draw()
{
    if (left_) {
        ClearBackground(Color{18, 16, 30, 255}); // the title has initialised the renderer with its own scene
        return;
    }
    // Minimised, raylib keeps the last size (its framebuffer callback ignores 0 x 0), so 0 x 0 is passed here, which
    // the renderer skips (review m1).
    const bool hidden = IsWindowMinimized();
    app_.renderer().drawWorld(list_, view_, hidden ? 0 : GetRenderWidth(), hidden ? 0 : GetRenderHeight());
    const int w = GetScreenWidth(), h = GetScreenHeight();
    if (shown_ == MatchMenu::None) {
        drawHud(hud_, w, h);
        return;
    }
    DrawRectangle(0, 0, w, h, Color{8, 10, 26, 150}); // the match, dimmed, without its HUD, under the menu
    drawMenu(menu_, layoutOf(menu_), motion_, chrome());
    if (shown_ == MatchMenu::Results) {
        const LevelProgress p = levelProgress(app_.profile().xp);
        drawResultsCard(hud_, round_->xpGained, p.level, p.fraction, w, h);
    } else if (shown_ == MatchMenu::Controls) {
        drawControlsCard(controlRows(app_.settings().bindings), w, h);
    }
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
           ",\"presented_differs\":" + boolean(&client.presented() != &client.predicted()) + ",\"arena\":\"" +
           arenaName_ + "\"}";
}

std::string PracticeScreen::finish()
{
    LocalMatch& match = round_->match;
    match.stop();
    const sim::SpawnPoint& spawn = spawns_[ownSeat_];
    // The Status chip at the final size, the one drawHud uses (on X11 the framebuffer's), rounded inwards and inset by
    // 2 px, and v1.2 by its rounded ends (a pill: half its height): its pixels are the HUD's alone, so
    // test-offscreen.sh compares them exactly across render scales.
    const UiRect panel = hudPanel(HudPanel::Status, GetScreenWidth(), GetScreenHeight());
    const int left = static_cast<int>(std::ceil(panel.x + panel.h / 2.0f)) + 2;
    const int top = static_cast<int>(std::ceil(panel.y)) + 2;
    const int right = static_cast<int>(std::floor(panel.x + panel.w - panel.h / 2.0f)) - 2;
    const int bottom = static_cast<int>(std::floor(panel.y + panel.h)) - 2;
    return "{\"client_owner_thread_violations\":" + std::to_string(match.clientOwnerThreadViolations()) +
           ",\"server_owner_thread_violations\":" + std::to_string(match.serverOwnerThreadViolations()) +
           ",\"spawn\":[" + number(spawn.ground.x) + "," + number(spawn.ground.z) + "," + number(spawn.yawRad) +
           "],\"hud_status_panel\":[" + std::to_string(left) + "," + std::to_string(top) + "," +
           std::to_string(right - left) + "," + std::to_string(bottom - top) + "],\"arena\":\"" + arenaName_ + "\"}";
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
    LocalMatchConfig cfg = matchConfigFrom(app.options());
    cfg.looks[0] = ownLook(app.profile());
    return std::make_unique<PracticeScreen>(app, std::move(cfg));
}

std::unique_ptr<Screen> makePracticeScreen(App& app, const PracticeSetup& setup)
{
    return std::make_unique<PracticeScreen>(app, matchConfigFrom(app.options(), setup, ownLook(app.profile())));
}

} // namespace kr::game
