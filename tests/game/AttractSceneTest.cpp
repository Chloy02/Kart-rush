// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// v1.1 Task 2: the title's attract match is not a real match (review focus 5). In virtual time, headless: update()
// only, as draw() needs a window. A test has no SfxBank (App::sfx() is null until run()), so "no sound" is held by the
// scene never asking App for one; what is tested here is everything a test can see.
#include "game/screens/AttractScene.hpp"

#include "core/Pose.hpp"
#include "core/Vec3.hpp"
#include "game/app/App.hpp"
#include "game/app/ChaseCamera.hpp"
#include "game/app/InputMap.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/app/LocalMatch.hpp"
#include "game/render/KartMesh.hpp"
#include "game/save/Cosmetics.hpp"
#include "game/save/Profile.hpp"
#include "game/save/Settings.hpp"
#include "game/screens/PracticeScreen.hpp"
#include "game/ui/HudLayout.hpp"
#include "game/ui/Menu.hpp"
#include "game/ui/MenuFlow.hpp"
#include "net/client/PredictedClient.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/world/Arenas.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <doctest/doctest.h>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace kr;
using namespace kr::game;

namespace {

LaunchOptions virtualTime()
{
    LaunchOptions o;
    o.fixedStep = true;
    return o;
}

#ifndef _WIN32
// XDG_DATA_HOME, where App::saveProfile writes, pointed at an empty directory of its own while it lives.
class ScopedDataHome {
  public:
    ScopedDataHome() : dir_(std::filesystem::temp_directory_path() / "kr-attract-test")
    {
        std::filesystem::remove_all(dir_);
        std::filesystem::create_directories(dir_);
        if (const char* old = std::getenv("XDG_DATA_HOME")) {
            old_ = old;
        }
        ::setenv("XDG_DATA_HOME", dir_.c_str(), 1);
    }
    ~ScopedDataHome()
    {
        if (old_) {
            ::setenv("XDG_DATA_HOME", old_->c_str(), 1);
        } else {
            ::unsetenv("XDG_DATA_HOME");
        }
        std::filesystem::remove_all(dir_);
    }
    ScopedDataHome(const ScopedDataHome&) = delete;
    ScopedDataHome& operator=(const ScopedDataHome&) = delete;
    [[nodiscard]] bool empty() const { return std::filesystem::is_empty(dir_); }

  private:
    std::filesystem::path dir_;
    std::optional<std::string> old_;
};
#endif

// Where `p` lands on screen for `view` at `aspect`, as normalised device coordinates (x right, y up, -1 to 1), and
// its depth in front of the eye.
struct Projected {
    float x, y, depth;
};
Projected project(const CameraView& view, float aspect, core::Vec3 p)
{
    const core::Vec3 forward = core::normalized(view.target - view.eye);
    const core::Vec3 right = core::normalized(core::cross(forward, view.up));
    const core::Vec3 up = core::cross(right, forward);
    const core::Vec3 d = p - view.eye;
    const float depth = core::dot(d, forward);
    const float tanHalf = std::tan(view.fovyDegrees * 0.5f * 3.14159265f / 180.0f);
    return {core::dot(d, right) / (depth * tanHalf * aspect), core::dot(d, up) / (depth * tanHalf), depth};
}

} // namespace

TEST_SUITE("game/attract") {
TEST_CASE("seeds pick arenas from the non-Proving-Grounds set, each round's differs from the one before, and every "
          "such arena comes up")
{
    std::set<sim::ArenaId> seen;
    for (uint64_t seed = 0; seed < 64; ++seed) {
        const sim::ArenaId arena = attractArena(seed);
        CHECK(arena != sim::ArenaId::ProvingGrounds);
        CHECK(static_cast<int>(arena) < sim::kArenaCount);
        if (sim::kArenaCount > 2) {
            CHECK(attractArena(seed + 1) != arena);
        }
        seen.insert(arena);
    }
    CHECK(seen.size() == static_cast<size_t>(sim::kArenaCount - 1));
    App app(virtualTime());
    CHECK(AttractScene(app, 5).arena() == attractArena(5));
}

TEST_CASE(
    "the attract match never awards XP, saves the profile, counts stats or reaches a results screen over 10 "
    "simulated minutes: it restarts on another arena before each end, at the dark of a fade, or in a cut with the "
    "camera held still under reduced motion")
{
#ifndef _WIN32
    const ScopedDataHome dataHome;
#endif
    App app(virtualTime());
    app.profile() = Profile{1234, 5, 6, 7, KartLook{1, 1, 1, 0}};
    const Profile before = app.profile();
    AttractScene scene(app, 11);
    sim::ArenaId arena = scene.arena();
    int restarts = 0, notPlaying = 0, sameArena = 0, faded = 0, cut = 0, darkFrames = 0, heldMoved = 0;
    for (int frame = 0; frame < 10 * 60 * sim::kTickHz; ++frame) {
        const bool reduced = restarts >= 2; // the first two changes fade, the rest cut
        app.settings().reducedMotion = reduced;
        const CameraView lastView = scene.view();
        scene.update(1.0f / 60.0f);
        const net::PredictedClient& client = scene.match().client();
        notPlaying += matchPhase(client.predicted(), client.rules()) != MatchPhase::Playing ? 1 : 0;
        darkFrames += scene.darkness() > 0.0f ? 1 : 0;
        if (scene.arena() != arena) {
            ++restarts;
            sameArena += scene.arena() == arena ? 1 : 0;
            faded += !reduced && scene.darkness() > 0.85f ? 1 : 0;
            cut += reduced && scene.darkness() == 0.0f ? 1 : 0;
            arena = scene.arena();
        } else if (reduced) {
            heldMoved += scene.view().eye == lastView.eye && scene.view().target == lastView.target ? 0 : 1;
        }
    }
    CHECK(notPlaying == 0);
    CHECK(restarts >= 3); // 180 s matches, each left 30 s before its end
    CHECK(sameArena == 0);
    CHECK(faded == 2);
    CHECK(cut == restarts - 2);
    CHECK(darkFrames > 0);
    CHECK(darkFrames <= 2 * 20); // 300 ms each, about 18 frames: back to clear after
    CHECK(heldMoved == 0);
    CHECK(app.profile().xp == before.xp);
    CHECK(app.profile().matches == before.matches);
    CHECK(app.profile().kills == before.kills);
    CHECK(app.profile().wins == before.wins);
    CHECK(app.profile().look == before.look);
    CHECK(app.screen() == nullptr);
#ifndef _WIN32
    CHECK(dataHome.empty()); // no profile.sav written
#endif
}

TEST_CASE("input to the app is not routed to the attract match: your seat is a bot, and drives the same with keys "
          "held as without")
{
    const auto run = [](bool keysHeld) {
        App app(virtualTime());
        app.input().setExclusiveVirtual(true);
        for (const Key k : {Key::W, Key::A, Key::Space, Key::Enter}) {
            app.input().setVirtualKey(k, keysHeld);
        }
        AttractScene scene(app, 3);
        const sim::WorldState* first = nullptr;
        std::array<core::Vec3, sim::kMaxKarts> start{};
        for (int frame = 0; frame < 10 * sim::kTickHz; ++frame) {
            app.input().update();
            scene.update(1.0f / 60.0f);
            if (first == nullptr && scene.match().client().synced()) {
                first = &scene.match().client().predicted();
                start[0] = first->karts[0].position;
            }
        }
        const sim::WorldState& w = scene.match().client().predicted();
        std::array<core::Vec3, sim::kMaxKarts> at{};
        for (size_t seat = 0; seat < at.size(); ++seat) {
            at[seat] = w.karts[seat].position;
        }
        CHECK(w.karts[0].active != 0);
        CHECK(core::length(at[0] - start[0]) > 5.0f); // seat 0 drove itself
        return at;
    };
    const std::array<core::Vec3, sim::kMaxKarts> idle = run(false), pressed = run(true);
    for (size_t seat = 0; seat < idle.size(); ++seat) {
        CAPTURE(seat);
        CHECK(idle[seat] == pressed[seat]);
    }
}

TEST_CASE("your kart on its pedestal stays whole right of the frame's middle and below it, however it turns, and "
          "clear of every menu page's rectangles at 1920 x 1080, 1280 x 720 and 1024 x 768")
{
    std::vector<MeshData> meshes{pedestalMesh()}; // and one kart per topper, the tallest part of a kart
    for (const Cosmetic& c : cosmetics()) {
        if (c.slot == CosmeticSlot::Topper) {
            meshes.push_back(buildKartMesh(sim::HandlingDef{}, 0, KartLook{0, c.index, 0, 0}));
        }
    }
    std::array<CameraView, 2> views; // from low and to the side; and the orbit's own height, 0.6 radii up
    views[0].eye = {30.0f, 18.0f, -40.0f};
    views[1].eye = {0.0f, 27.0f, 45.0f};
    const MenuFlow flow(Settings{}, Profile{});
    for (const auto& [w, h] : {std::pair{1920, 1080}, std::pair{1280, 720}, std::pair{1024, 768}}) {
        const float aspect = static_cast<float>(w) / static_cast<float>(h);
        std::vector<UiRect> menu; // every page's, as drawn
        for (int page = 0; page < static_cast<int>(MenuPage::Count); ++page) {
            const MenuLayout l = layoutMenu(flow.menu(static_cast<MenuPage>(page)), w, h, menuScale(w, h));
            menu.insert(menu.end(), l.items.begin(), l.items.end());
            menu.insert(menu.end(), l.cards.begin(), l.cards.end());
            menu.insert(menu.end(), {l.title, l.profileChip, l.promptBar});
        }
        for (const CameraView& view : views) {
            for (int step = 0; step < 16; ++step) {
                CAPTURE(w);
                CAPTURE(view.eye);
                CAPTURE(step);
                const core::Pose pose = turntablePose(view, aspect, static_cast<float>(step) * 0.4f);
                const Projected centre = project(view, aspect, pose.position);
                CHECK(centre.x > 0.25f);
                CHECK(centre.y < 0.0f);
                float minX = 1, maxX = -1, minY = 1, maxY = -1, nearest = 1e9f;
                for (const MeshData& mesh : meshes) {
                    for (const Vertex& v : mesh.vertices) {
                        const Projected p = project(view, aspect, core::apply(pose, v.position));
                        minX = std::min(minX, p.x);
                        maxX = std::max(maxX, p.x);
                        minY = std::min(minY, p.y);
                        maxY = std::max(maxY, p.y);
                        nearest = std::min(nearest, p.depth);
                    }
                }
                CHECK(minX > 0.0f);
                CHECK(maxX < 0.95f);
                CHECK(minY > -0.9f);
                CHECK(maxY < 0.2f);
                CHECK(nearest > 2.0f); // in front of the near plane, by far
                // In pixels, y down.
                const auto fw = static_cast<float>(w), fh = static_cast<float>(h);
                const UiRect kart{(minX + 1.0f) * 0.5f * fw, (1.0f - maxY) * 0.5f * fh, (maxX - minX) * 0.5f * fw,
                                  (maxY - minY) * 0.5f * fh};
                for (const UiRect& r : menu) {
                    CAPTURE(r.x);
                    CAPTURE(r.y);
                    CHECK_FALSE(
                        (kart.x < r.x + r.w && r.x < kart.x + kart.w && kart.y < r.y + r.h && r.y < kart.y + kart.h));
                }
            }
        }
    }
}
} // TEST_SUITE("game/attract")
