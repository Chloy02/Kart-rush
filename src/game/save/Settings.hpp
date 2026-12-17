// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The player's settings (M6 D20, D25): settings.cfg in core::userConfigDir(), "key = value" text with "version = 1",
// written only through core::writeFileAtomically (rule P12). The parser is tolerant: an unknown key is ignored, and a
// bad value takes its default and is reported. The command line overrides the file.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace kr::game {

// raylib's key codes (KEY_W and so on), the platform's own values, stored as they are (D20). 0 is no key.
using KeyCode = int16_t;

// The keyboard actions a player can rebind, two keys each. The pad is shown, not rebound.
enum class Bindable : uint8_t { Throttle, Brake, SteerLeft, SteerRight, Fire, Pause, Count };

struct Bindings {
    std::array<std::array<KeyCode, 2>, static_cast<size_t>(Bindable::Count)> keys{}; // 0: unbound
};

// Today's keys (InputMap's mapDrive and its Pause): W/Up, S/Down, A/Left, D/Right, Space/none, Escape/P.
[[nodiscard]] Bindings defaultBindings();
// The keys no action may be bound to: Escape (Pause's default keeps it), F11 (fullscreen), F12 (screenshot), and Q and
// Enter (a match's quit and play again).
[[nodiscard]] bool reservedKey(KeyCode k);

struct Settings {
    bool fullscreen = false, vsync = true;
    float renderScale = 1.0f;   // 0.5 to 1.0, in steps of 0.05
    bool reducedMotion = false; // v1.1: no menu slides, breathing or camera orbit; plain fades instead
    int volumeMaster = 80, volumeEffects = 100, volumeMusic = 70; // 0 to 100
    std::string name = "Player";                                  // sanitizeName's
    Bindings bindings = defaultBindings();
};

[[nodiscard]] std::string serializeSettings(const Settings& s);
// Never fails: what cannot be read keeps its default, with one line in `problems` (if given) for each such value.
[[nodiscard]] Settings parseSettings(std::string_view text, std::vector<std::string>* problems = nullptr);
// 1 to 16 characters of the HUD font's set (0x20 to 0x7E without '|'), trimmed; "Player" if nothing is left (D25).
[[nodiscard]] std::string sanitizeName(std::string_view raw);
struct SettingsLoad {
    Settings settings;
    bool writable = true; // false: the file is there but cannot be read; the caller must not save over it (M7)
};
// The defaults when the file is missing or unreadable.
[[nodiscard]] SettingsLoad loadSettings(const std::filesystem::path& file);
// Through core::writeFileAtomically; false if the file was not written.
[[nodiscard]] bool saveSettings(const std::filesystem::path& file, const Settings& s);

} // namespace kr::game
