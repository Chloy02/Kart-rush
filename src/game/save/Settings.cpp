// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// settings.cfg (M6 D20, D25). The text, one "key = value" a line:
//   version = 1
//   fullscreen = false          true or false
//   vsync = true
//   render_scale = 1.00         0.5 to 1.0, snapped to steps of 0.05
//   reduced_motion = false      true or false (v1.1)
//   volume_master = 80          0 to 100, and volume_effects, volume_music
//   name = Player               sanitizeName's
//   bind_throttle = 87 265      two raylib key codes, 0 for none; and bind_brake, bind_steer_left, bind_steer_right,
//                               bind_fire, bind_pause
// Blank lines and lines starting with '#' are skipped, and the last of a repeated key wins.
#include "game/save/Settings.hpp"

#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "game/save/KeyValueText.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <raylib.h>
#include <utility>

namespace kr::game {

namespace {

constexpr size_t kBindables = static_cast<size_t>(Bindable::Count);
constexpr std::array<std::string_view, kBindables> kBindKeys{"bind_throttle",    "bind_brake", "bind_steer_left",
                                                             "bind_steer_right", "bind_fire",  "bind_pause"};

bool parseBool(std::string_view text, bool& value)
{
    if (text != "true" && text != "false") {
        return false;
    }
    value = text == "true";
    return true;
}

bool parseVolume(std::string_view text, int& value)
{
    int parsed = 0;
    if (!kv::parseWhole(text, parsed) || parsed < 0 || parsed > 100) {
        return false;
    }
    value = parsed;
    return true;
}

// strtof, as LaunchOptions does (libstdc++'s floating-point from_chars is not on every target); the leading digit keeps
// out the spaces, signs, "nan" and "inf" that strtof would read.
bool parseRenderScale(std::string_view text, float& value)
{
    const std::string copy(text); // strtof needs the terminating null
    char* stop = nullptr;
    const float parsed = std::strtof(copy.c_str(), &stop);
    if (copy.empty() || copy[0] < '0' || copy[0] > '9' || stop != copy.c_str() + copy.size() || parsed < 0.5f ||
        parsed > 1.0f) {
        return false;
    }
    value = static_cast<float>(std::lround(parsed * 20.0f)) / 20.0f; // n / 20 is the float nearest to the step
    return true;
}

// Two key codes in raylib's range. A reserved key is refused unless the action's defaults hold it (Escape, for Pause).
bool parseBinding(std::string_view text, Bindable action, std::array<KeyCode, 2>& value)
{
    const std::array<KeyCode, 2> defaults = defaultBindings().keys[static_cast<size_t>(action)];
    const size_t space = text.find_first_of(" \t");
    if (space == std::string_view::npos) {
        return false;
    }
    std::array<KeyCode, 2> keys{};
    if (!kv::parseWhole(text.substr(0, space), keys[0]) || !kv::parseWhole(kv::trim(text.substr(space)), keys[1])) {
        return false;
    }
    for (const KeyCode k : keys) {
        if (k < 0 || k > KEY_KB_MENU || (reservedKey(k) && k != defaults[0] && k != defaults[1])) {
            return false;
        }
    }
    value = keys;
    return true;
}

// Reads `value` into the field `key` names; false for a value it cannot take. An unknown key is ignored (true).
bool apply(Settings& s, std::string_view key, std::string_view value)
{
    if (key == "fullscreen") {
        return parseBool(value, s.fullscreen);
    }
    if (key == "vsync") {
        return parseBool(value, s.vsync);
    }
    if (key == "render_scale") {
        return parseRenderScale(value, s.renderScale);
    }
    if (key == "reduced_motion") {
        return parseBool(value, s.reducedMotion);
    }
    if (key == "volume_master") {
        return parseVolume(value, s.volumeMaster);
    }
    if (key == "volume_effects") {
        return parseVolume(value, s.volumeEffects);
    }
    if (key == "volume_music") {
        return parseVolume(value, s.volumeMusic);
    }
    if (key == "name") {
        s.name = sanitizeName(value);
        return true;
    }
    for (size_t i = 0; i < kBindables; ++i) {
        if (key == kBindKeys[i]) {
            return parseBinding(value, static_cast<Bindable>(i), s.bindings.keys[i]);
        }
    }
    return true; // "version" (only 1 exists) and keys this build does not know
}

} // namespace

Bindings defaultBindings()
{
    Bindings b;
    const auto bind = [&b](Bindable action, KeyboardKey first, KeyboardKey second) {
        b.keys[static_cast<size_t>(action)] = {static_cast<KeyCode>(first), static_cast<KeyCode>(second)};
    };
    bind(Bindable::Throttle, KEY_W, KEY_UP);
    bind(Bindable::Brake, KEY_S, KEY_DOWN);
    bind(Bindable::SteerLeft, KEY_A, KEY_LEFT);
    bind(Bindable::SteerRight, KEY_D, KEY_RIGHT);
    bind(Bindable::Fire, KEY_SPACE, KEY_NULL);
    bind(Bindable::Pause, KEY_ESCAPE, KEY_P);
    return b;
}

bool reservedKey(KeyCode k)
{
    return k == KEY_ESCAPE || k == KEY_F11 || k == KEY_F12 || k == KEY_Q || k == KEY_ENTER;
}

std::string serializeSettings(const Settings& s)
{
    const auto flag = [](bool b) { return std::string(b ? "true\n" : "false\n"); };
    char scale[32];
    std::snprintf(scale, sizeof scale, "%.2f", static_cast<double>(s.renderScale));
    std::string text = "version = 1\n";
    text += "fullscreen = " + flag(s.fullscreen);
    text += "vsync = " + flag(s.vsync);
    text += "render_scale = " + std::string(scale) + "\n";
    text += "reduced_motion = " + flag(s.reducedMotion);
    text += "volume_master = " + std::to_string(s.volumeMaster) + "\n";
    text += "volume_effects = " + std::to_string(s.volumeEffects) + "\n";
    text += "volume_music = " + std::to_string(s.volumeMusic) + "\n";
    text += "name = " + sanitizeName(s.name) + "\n"; // never a line break or an empty name in the file
    for (size_t i = 0; i < kBindables; ++i) {
        text += std::string(kBindKeys[i]) + " = " + std::to_string(s.bindings.keys[i][0]) + " " +
                std::to_string(s.bindings.keys[i][1]) + "\n";
    }
    return text;
}

Settings parseSettings(std::string_view text, std::vector<std::string>* problems)
{
    Settings s;
    const auto problem = [problems](int line, const std::string& what) {
        if (problems != nullptr) {
            problems->push_back("line " + std::to_string(line) + ": " + what);
        }
    };
    kv::forEachLine(text, [&](int number, std::string_view line) {
        line = kv::trim(line);
        if (line.empty() || line.front() == '#') {
            return;
        }
        const auto pair = kv::splitKeyValue(line);
        if (!pair) {
            problem(number, "not \"key = value\"; skipped");
        } else if (!apply(s, pair->first, pair->second)) {
            problem(number, std::string(pair->first) + " = " + std::string(pair->second) +
                                " is not a value it can take; kept the default");
        }
    });
    return s;
}

std::string sanitizeName(std::string_view raw)
{
    constexpr size_t kMaxLength = 16;
    std::string kept;
    for (const char c : raw) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0x20 && byte <= 0x7E && c != '|') {
            kept += c;
        }
    }
    const std::string_view name = kv::trim(kv::trim(kept).substr(0, kMaxLength));
    return name.empty() ? Settings{}.name : std::string(name);
}

SettingsLoad loadSettings(const std::filesystem::path& file)
{
    const std::optional<std::string> text = kv::readFile(file);
    if (!text) {
        std::error_code error;
        if (std::filesystem::exists(file, error) || error) { // there, but unreadable: never saved over (M7)
            KR_LOG_WARN("%s cannot be read; using the default settings, and not saving over it",
                        kv::shown(file).c_str());
            return {.settings = {}, .writable = false};
        }
        return {}; // a missing file is just the first run
    }
    std::vector<std::string> problems;
    Settings s = parseSettings(*text, &problems);
    for (const std::string& p : problems) {
        KR_LOG_WARN("%s, %s", kv::shown(file).c_str(), p.c_str());
    }
    return {.settings = std::move(s)};
}

bool saveSettings(const std::filesystem::path& file, const Settings& s)
{
    kv::makeParentDirectory(file);
    std::string error;
    if (!core::writeFileAtomically(file, serializeSettings(s), &error)) {
        KR_LOG_ERROR("cannot save the settings to %s: %s", kv::shown(file).c_str(), error.c_str());
        return false;
    }
    return true;
}

} // namespace kr::game
