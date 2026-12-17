// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/LaunchOptions.hpp"

#include "game/render/Renderer.hpp"
#include "net/model/Wire.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <system_error>

namespace kr::game {

namespace {

// The whole of `text` as an integer: "12x" or "" is not one.
bool parseWhole(std::string_view text, int& value)
{
    const char* const end = text.data() + text.size();
    const auto [stop, status] = std::from_chars(text.data(), end, value);
    return status == std::errc{} && stop == end;
}

// The whole of `text` as a decimal such as "0.75". strtof, because libstdc++'s floating-point from_chars is not on
// every target we build for (net/tools/SimMatch.cpp); the leading digit keeps out the spaces, signs, "nan" and "inf"
// that strtof would read.
bool parseDecimal(std::string_view text, float& value)
{
    const std::string copy(text); // strtof needs the terminating null
    char* stop = nullptr;
    value = std::strtof(copy.c_str(), &stop);
    return !copy.empty() && copy[0] >= '0' && copy[0] <= '9' && stop == copy.c_str() + copy.size();
}

// --join's ADDRESS[:PORT]: the address into joinAddress and its port, 1 to 65535, if any, into port (so it beats
// --port); false if it is malformed.
bool parseJoin(std::string_view value, LaunchOptions& out)
{
    const size_t colon = value.find(':');
    int port = out.port;
    if (colon != std::string_view::npos && (!parseWhole(value.substr(colon + 1), port) || port < 1 || port > 65535)) {
        return false;
    }
    const std::string_view address = value.substr(0, colon);
    if (address.empty()) {
        return false;
    }
    out.joinAddress = address;
    out.port = static_cast<uint16_t>(port);
    return true;
}

// Reads the value of `option` into `out`; false if it is not a valid one.
bool parseValue(std::string_view option, std::string_view value, LaunchOptions& out)
{
    if (option == "--size") {
        const size_t x = value.find('x');
        int width = 0, height = 0;
        if (x == std::string_view::npos || !parseWhole(value.substr(0, x), width) ||
            !parseWhole(value.substr(x + 1), height) || width <= 0 || height <= 0) {
            return false;
        }
        out.width = width;
        out.height = height;
    } else if (option == "--render-scale") {
        float scale = 0.0f;
        if (!parseDecimal(value, scale) || scale < 0.25f || scale > 1.0f) {
            return false;
        }
        out.renderScale = scale;
    } else if (option == "--karts") {
        int karts = 0;
        if (!parseWhole(value, karts) || karts < 1 || karts > 8) {
            return false;
        }
        out.karts = karts;
    } else if (option == "--frames") {
        int frames = 0;
        if (!parseWhole(value, frames) || frames < 0) {
            return false;
        }
        out.maxFrames = frames;
    } else if (option == "--seconds") {
        float seconds = 0.0f;
        if (!parseDecimal(value, seconds) || seconds > 86400.0f) {
            return false;
        }
        out.seconds = seconds;
    } else if (option == "--match-seconds") {
        int seconds = 0;
        if (!parseWhole(value, seconds) || seconds < 10 || seconds > 600) {
            return false;
        }
        out.matchSeconds = seconds;
    } else if (option == "--bot-skill") {
        const std::optional<sim::BotLevel> level = sim::parseBotLevel(value);
        if (!level) {
            return false;
        }
        out.botLevel = *level;
    } else if (option == "--port") {
        int port = 0;
        if (!parseWhole(value, port) || port < 0 || port > 65535) {
            return false;
        }
        out.port = static_cast<uint16_t>(port);
    } else if (option == "--name") {
        if (value.size() > net::kNameBytes) {
            return false;
        }
        out.name = value;
    } else if (option == "--password") {
        if (value.size() > net::kPasswordBytes) {
            return false;
        }
        out.password = value;
    } else if (option == "--arena") {
        out.arena = sim::parseArenaName(value);
        return out.arena.has_value();
    } else if (option == "--bind") {
        out.bind = value;
    } else if (option == "--script") {
        out.script = value;
    } else if (option == "--telemetry") {
        out.telemetry = value;
    } else if (option == "--frame-report") {
        out.frameReport = value;
    } else {
        out.screenshotDir = value;
    }
    return true;
}

} // namespace

ParseStatus parseLaunchOptions(std::span<const std::string_view> args, LaunchOptions& out, std::string& error)
{
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--help") {
            return ParseStatus::Help;
        }
        if (arg == "--fullscreen") {
            out.fullscreen = true;
        } else if (arg == "--fixed-step") {
            out.fixedStep = true;
        } else if (arg == "--gl-debug") {
            out.glDebug = true;
        } else if (arg == "--no-vsync") {
            out.vsync = false;
        } else if (arg == "--autodrive") {
            out.autodrive = true;
        } else if (arg == "--no-audio") {
            out.noAudio = true;
        } else if (arg == "--armed-karts") {
            out.armedKarts = true;
            out.scriptedKarts = true; // only the scripted karts are armed (M4 D13)
        } else if (arg == "--scripted-karts") {
            out.scriptedKarts = true;
        } else if (arg == "--practice") {
            out.practice = true;
        } else if (arg == "--host") {
            out.host = true;
        } else if (arg == "--join") {
            out.join = true;
            if (i + 1 < args.size() && !args[i + 1].starts_with('-')) { // optional: not when another option is next
                out.joinAddress = args[++i];                            // split after the loop, whatever --port says
            }
        } else if (arg == "--size" || arg == "--render-scale" || arg == "--karts" || arg == "--frames" ||
                   arg == "--seconds" || arg == "--script" || arg == "--telemetry" || arg == "--screenshot-dir" ||
                   arg == "--frame-report" || arg == "--match-seconds" || arg == "--bot-skill" || arg == "--port" ||
                   arg == "--name" || arg == "--password" || arg == "--bind" || arg == "--arena") {
            if (i + 1 == args.size()) {
                error = std::string(arg) + " needs a value";
                return ParseStatus::Error;
            }
            const std::string_view value = args[++i];
            if (!parseValue(arg, value, out)) {
                error = arg == "--password" // a password never reaches a log, even a bad one (M5 review)
                            ? "--password is too long: at most " + std::to_string(net::kPasswordBytes) + " bytes"
                            : std::string(arg) + " '" + std::string(value) + "' is out of range or malformed";
                return ParseStatus::Error;
            }
        } else {
            error = (arg.starts_with('-') ? "unknown option " : "unexpected argument ") + std::string(arg);
            return ParseStatus::Error;
        }
    }
    if (const std::string address = out.joinAddress; !address.empty() && !parseJoin(address, out)) {
        error = "--join '" + address + "' is not ADDRESS or ADDRESS:PORT with a port of 1 to 65535";
        return ParseStatus::Error;
    }
    // D21: a host runs on the wall clock, as its room does; and it hosts or joins, not both.
    if (out.host && (out.fixedStep || out.join)) {
        error = out.join ? "--host and --join cannot go together" : "--host needs real time: not with --fixed-step";
        return ParseStatus::Error;
    }
    return ParseStatus::Run;
}

RenderSettings renderSettingsFrom(const LaunchOptions& o)
{
    RenderSettings s;
    s.renderScale = o.renderScale;
    return s;
}

uint64_t frameLimit(const LaunchOptions& o)
{
    uint64_t limit = static_cast<uint64_t>(o.maxFrames);
    if (o.fixedStep && o.seconds > 0.0f) {
        const auto frames = static_cast<uint64_t>(std::max(1LL, std::llround(static_cast<double>(o.seconds) * 60.0)));
        limit = limit == 0 ? frames : std::min(limit, frames);
    }
    return limit;
}

std::string_view launchOptionsHelp()
{
    return "Game options (without a headless mode, the game opens its window):\n"
           "  --size WxH            play in a window of W x H pixels (default: 80% of the monitor at 16:9)\n"
           "  --fullscreen          play fullscreen; F11 or Alt + Enter switch at any time\n"
           "  --render-scale S      draw the 3D scene at S times the window's resolution, 0.25 to 1.0 (default 1.0)\n"
           "  --karts N             you and N - 1 opponents, 1 to 8 (default 8)\n"
           "  --bot-skill LEVEL     the opponents' level: easy, normal or hard (default normal)\n"
           "  --match-seconds N     the match's length in seconds, 10 to 600 (default 180)\n"
           "  --practice            start practice at once, without the title\n"
           "  --arena NAME          practice on proving-grounds, lava-isle, sky-docks or lock-yard\n"
           "                        (default lava-isle)\n"
           "  --no-audio            play without sound\n"
           "  --no-vsync            do not wait for the display's refresh, and set no frame-rate target\n"
           "  --gl-debug            log the OpenGL driver's debug messages\n"
           "\n"
           "Online (the game's port is UDP 47831, LAN discovery UDP 47830):\n"
           "  --host                host a match: R readies you in its lobby, 1 to 5 change its settings\n"
           "  --join [ADDRESS[:PORT]]\n"
           "                        join the match at ADDRESS; without one, pick a match on the LAN\n"
           "  --name NAME           your name in the lobby, at most 16 characters (default PLAYER)\n"
           "  --port N              the port to host on, 0 for any free one, or to join (default 47831)\n"
           "  --password P          the match's password, at most 32 characters (default none)\n"
           "  --bind ADDR           the address to host on (default 0.0.0.0, every interface); with a loopback\n"
           "                        address such as 127.0.0.1, LAN discovery stays on this machine\n"
           "\n"
           "Testing options:\n"
           "  --fixed-step          virtual time: one tick per frame, the server inline\n"
           "  --frames N            quit after N frames\n"
           "  --seconds N           quit after N seconds (N x 60 frames with --fixed-step); N may be a decimal\n"
           "  --autodrive           a scripted driver steers your kart\n"
           "  --scripted-karts      M3's idle scripted karts as the opponents, instead of bots\n"
           "  --armed-karts         scripted karts (as --scripted-karts) that tap fire every 90 ticks\n"
           "  --script FILE         run an automation script, one command to a line: wait N, wait-synced N, press "
           "KEY,\n"
           "                        release KEY, tap KEY [N], screenshot NAME, log TEXT, quit\n"
           "  --telemetry FILE      write one JSON line per frame, then a summary line\n"
           "  --screenshot-dir DIR  where screenshots go (default: screenshots/ in the data directory)\n"
           "  --frame-report FILE   write the frame times, the GPU times and the settings as JSON when the run ends\n";
}

} // namespace kr::game
