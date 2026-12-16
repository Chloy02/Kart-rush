// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's screens, made through these functions so that App needs none of their headers.
#pragma once

#include "game/app/PracticeSetup.hpp"
#include "game/app/Screen.hpp"
#include "game/save/Cosmetics.hpp"

#include <memory>
#include <string>

namespace kr::game {

class App;
struct LaunchOptions;

// Practice from App's options alone (--karts, --bot-skill, ...).
[[nodiscard]] std::unique_ptr<Screen> makePracticeScreen(App& app);
// M6 D24: practice as the setup page chose it, App's options giving the rest (--fixed-step, --autodrive, ...). Task 19
// fills it; until then it is makePracticeScreen(app), the setup ignored.
[[nodiscard]] std::unique_ptr<Screen> makePracticeScreen(App& app, const PracticeSetup& setup);
// M6 D24: the title and every menu under it (MenuFlow's pages: practice setup, settings, garage, credits), in
// TitleScreen.cpp. App opens it unless --practice, --host or --join is given.
[[nodiscard]] std::unique_ptr<Screen> makeTitleScreen(App& app);
// Whether Q at the results or the pause, or in the online screens, goes back to the title rather than quitting: only in
// a run that began at the title. --practice, --host and --join skip it, and a --script or --autodrive run's scripts end
// with Q, so those quit.
[[nodiscard]] bool quitsToTitle(const LaunchOptions& o);

// What opens an online screen: --host or --join, or the title's Host and Join.
struct OnlineChoice {
    bool host = false;       // host a match; else join joinAddress, or with none list the LAN's rooms
    std::string joinAddress; // without its port: App's options give that (--port, --join's ADDRESS:PORT)
    std::string name;        // the lobby's name, at most net::kNameBytes; the server sanitises it (M5 D9)
    KartLook look{};         // sent in Join (M6 D17); the default is today's kart
};
// M5 D21 and M6 D24: OnlineScreen.hpp, with App's options for the rest (the port, the password, the bind address, the
// match's length, the bots' level and --autodrive).
[[nodiscard]] std::unique_ptr<Screen> makeOnlineScreen(App& app, OnlineChoice choice);

} // namespace kr::game
