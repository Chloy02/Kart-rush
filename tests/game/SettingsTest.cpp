// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// settings.cfg (M6 D20, D25): its text, the tolerant parser, the name rule, and loading and saving. Files go only to a
// temporary directory, never the player's real ones (rule P12).
#include "game/save/Settings.hpp"

#include <chrono>
#include <cstdint>
#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;
using kr::game::Bindable;
using kr::game::defaultBindings;
using kr::game::KeyCode;
using kr::game::loadSettings;
using kr::game::parseSettings;
using kr::game::sanitizeName;
using kr::game::saveSettings;
using kr::game::serializeSettings;
using kr::game::Settings;

namespace {

// raylib's key codes, written out because tests may not include raylib (rule P6).
constexpr KeyCode kKeyI = 73, kKeyJ = 74, kKeyK = 75, kKeyL = 76, kKeyEscape = 256;

// A fresh directory under the system's temporary directory, removed with everything in it when the object dies.
class TempDir {
  public:
    TempDir()
    {
        auto ticks = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        for (int attempt = 0; attempt < 100; ++attempt, ++ticks) {
            fs::path candidate = fs::temp_directory_path() / ("kr-settings-" + std::to_string(ticks));
            std::error_code error;
            if (fs::create_directory(candidate, error)) {
                root_ = std::move(candidate);
                return;
            }
        }
        FAIL("could not create a temporary directory");
    }
    ~TempDir()
    {
        std::error_code error;
        fs::remove_all(root_, error);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const fs::path& root() const { return root_; }

  private:
    fs::path root_;
};

KeyCode key(const Settings& s, Bindable action, int slot)
{
    return s.bindings.keys[static_cast<size_t>(action)][static_cast<size_t>(slot)];
}

void checkSame(const Settings& a, const Settings& b)
{
    CHECK(a.fullscreen == b.fullscreen);
    CHECK(a.vsync == b.vsync);
    CHECK(a.renderScale == b.renderScale);
    CHECK(a.reducedMotion == b.reducedMotion);
    CHECK(a.volumeMaster == b.volumeMaster);
    CHECK(a.volumeEffects == b.volumeEffects);
    CHECK(a.volumeMusic == b.volumeMusic);
    CHECK(a.name == b.name);
    CHECK(a.bindings.keys == b.bindings.keys);
}

Settings changed()
{
    Settings s;
    s.fullscreen = true;
    s.vsync = false;
    s.renderScale = 0.55f;
    s.reducedMotion = true;
    s.volumeMaster = 0;
    s.volumeEffects = 35;
    s.volumeMusic = 100;
    s.name = "Zoe = Fast";
    s.bindings.keys[static_cast<size_t>(Bindable::Throttle)] = {kKeyI, 0};
    s.bindings.keys[static_cast<size_t>(Bindable::Fire)] = {kKeyJ, kKeyK};
    return s;
}

} // namespace

TEST_SUITE("game/settings") {

TEST_CASE("the defaults' text is D20's key = value format")
{
    CHECK(serializeSettings(Settings{}) == "version = 1\n"
                                           "fullscreen = false\n"
                                           "vsync = true\n"
                                           "render_scale = 1.00\n"
                                           "reduced_motion = false\n"
                                           "volume_master = 80\n"
                                           "volume_effects = 100\n"
                                           "volume_music = 70\n"
                                           "name = Player\n"
                                           "bind_throttle = 87 265\n"
                                           "bind_brake = 83 264\n"
                                           "bind_steer_left = 65 263\n"
                                           "bind_steer_right = 68 262\n"
                                           "bind_fire = 32 0\n"
                                           "bind_pause = 256 80\n");
}

TEST_CASE("settings round-trip through their text, with no problems")
{
    std::vector<std::string> problems;
    checkSame(parseSettings(serializeSettings(changed()), &problems), changed());
    CHECK(problems.empty());
    checkSame(parseSettings(serializeSettings(Settings{}), &problems), Settings{});
    CHECK(problems.empty());
}

TEST_CASE("reduced_motion round-trips and defaults to false")
{
    CHECK_FALSE(Settings{}.reducedMotion);
    CHECK_FALSE(parseSettings("version = 1\n").reducedMotion);
    CHECK(parseSettings("reduced_motion = true\n").reducedMotion);
    Settings on;
    on.reducedMotion = true;
    std::vector<std::string> problems;
    CHECK(parseSettings(serializeSettings(on), &problems).reducedMotion);
    CHECK(problems.empty());
    CHECK_FALSE(parseSettings("reduced_motion = yes\n", &problems).reducedMotion);
    CHECK(problems.size() == 1);
}

TEST_CASE("an unknown key is ignored, and a bad value keeps its default with one problem")
{
    std::vector<std::string> problems;
    const Settings s =
        parseSettings("version = 1\nwidescreen = yes\nrender_scale = banana\nvolume_music = 40\n", &problems);
    CHECK(s.renderScale == 1.0f);
    CHECK(s.volumeMusic == 40);
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("render_scale") != std::string::npos);
}

TEST_CASE("out-of-range and malformed values keep their defaults, one problem each")
{
    std::vector<std::string> problems;
    const Settings s = parseSettings("fullscreen = maybe\nvsync = 1\nrender_scale = 0.4\nvolume_master = 101\n"
                                     "volume_effects = -1\nvolume_music = 50%\nbind_brake = 83\nno equals sign here\n",
                                     &problems);
    checkSame(s, Settings{});
    CHECK(problems.size() == 8);
}

TEST_CASE("the render scale snaps to its 0.05 steps")
{
    CHECK(parseSettings("render_scale = 0.73").renderScale == 0.75f);
    CHECK(parseSettings("render_scale = 0.5").renderScale == 0.5f);
    CHECK(parseSettings("render_scale = 0.55").renderScale == 0.55f);
}

TEST_CASE("the parser takes comments, blank lines, spaces, tabs and CRLF line ends, and the last of a repeated key")
{
    std::vector<std::string> problems;
    const Settings s =
        parseSettings("# mine\r\n\r\n\tvolume_master=10\r\n  volume_master  =  20  \r\nvsync = false", &problems);
    CHECK(problems.empty());
    CHECK(s.volumeMaster == 20);
    CHECK_FALSE(s.vsync);
}

TEST_CASE("a reserved key in a binding gives that action its default keys")
{
    std::vector<std::string> problems;
    const Settings s = parseSettings("bind_throttle = 300 74\n" // F11
                                     "bind_fire = 256 0\nbind_steer_left = 75 76\n",
                                     &problems);
    CHECK(s.bindings.keys[static_cast<size_t>(Bindable::Throttle)] ==
          defaultBindings().keys[static_cast<size_t>(Bindable::Throttle)]);
    CHECK(s.bindings.keys[static_cast<size_t>(Bindable::Fire)] ==
          defaultBindings().keys[static_cast<size_t>(Bindable::Fire)]);
    CHECK(key(s, Bindable::SteerLeft, 0) == kKeyK); // a free key is taken
    CHECK(key(s, Bindable::SteerLeft, 1) == kKeyL);
    CHECK(problems.size() == 2);
}

TEST_CASE("Q and Enter, hard-wired in a match (quit, play again), are reserved: such a binding gives the defaults")
{
    std::vector<std::string> problems;
    const Settings s = parseSettings("bind_pause = 81 80\nbind_fire = 257 0\n", &problems); // Q, Enter
    CHECK(s.bindings.keys == defaultBindings().keys);
    CHECK(problems.size() == 2);
}

TEST_CASE("Escape stays bindable where the defaults have it: Pause")
{
    std::vector<std::string> problems;
    const Settings s = parseSettings("bind_pause = 80 256\n", &problems);
    CHECK(problems.empty());
    CHECK(key(s, Bindable::Pause, 0) == 80);
    CHECK(key(s, Bindable::Pause, 1) == kKeyEscape);
}

TEST_CASE("a key code outside raylib's range is refused")
{
    std::vector<std::string> problems;
    const Settings s = parseSettings("bind_brake = 9999 0\nbind_steer_right = -5 0\n", &problems);
    checkSame(s, Settings{});
    CHECK(problems.size() == 2);
}

TEST_CASE("sanitizeName trims, drops what the HUD font lacks, caps at 16 and never gives an empty name (D25)")
{
    CHECK(sanitizeName("  Zed  ") == "Zed");
    CHECK(sanitizeName("a|b") == "ab");
    CHECK(sanitizeName("Zo\xc3\xab\tRacer\n") == "ZoRacer");
    CHECK(sanitizeName("ABCDEFGHIJKLMNOPQRST") == "ABCDEFGHIJKLMNOP");
    CHECK(sanitizeName("ABCDEFGHIJKLMNO Z") == "ABCDEFGHIJKLMNO"); // the cap leaves no trailing space
    CHECK(sanitizeName("~ !\"#$%&'()*+,-.") == "~ !\"#$%&'()*+,-.");
    CHECK(sanitizeName("") == "Player");
    CHECK(sanitizeName("   ") == "Player");
    CHECK(sanitizeName("|||") == "Player");
}

TEST_CASE("the name in the file goes through sanitizeName")
{
    CHECK(parseSettings("name =    Speedy|Gonzo   \n").name == "SpeedyGonzo");
    CHECK(parseSettings("name =\n").name == "Player");
}

TEST_CASE("loadSettings gives the defaults for a missing file")
{
    const TempDir dir;
    checkSame(loadSettings(dir.root() / "settings.cfg").settings, Settings{});
}

TEST_CASE("saveSettings writes a file that loadSettings reads back, making its directory")
{
    const TempDir dir;
    const fs::path file = dir.root() / "config" / "kartrush" / "settings.cfg";
    REQUIRE(saveSettings(file, changed()));
    checkSame(loadSettings(file).settings, changed());
    std::ifstream in(file, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(text == serializeSettings(changed()));
}

TEST_CASE("saveSettings reports a file it cannot write")
{
    const TempDir dir;
    const fs::path blocker = dir.root() / "not-a-directory";
    std::ofstream(blocker) << "x";
    CHECK_FALSE(saveSettings(blocker / "settings.cfg", Settings{}));
}

TEST_CASE("M7: a settings file that cannot be read gives the defaults and is not writable; a missing or good one is")
{
    const TempDir dir;
    const fs::path file = dir.root() / "settings.cfg";
    CHECK(loadSettings(file).writable); // missing: the first run
    REQUIRE(saveSettings(file, changed()));
    CHECK(loadSettings(file).writable);
    fs::permissions(file, fs::perms::none);
    if (std::ifstream(file).is_open()) { // root, or Windows: mode 000 still reads
        MESSAGE("skipped: this user can read a mode-000 file");
        return;
    }
    const auto loaded = loadSettings(file);
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
    CHECK_FALSE(loaded.writable);
    checkSame(loaded.settings, Settings{});
    checkSame(loadSettings(file).settings, changed()); // the file itself was left alone
}

} // TEST_SUITE("game/settings")
