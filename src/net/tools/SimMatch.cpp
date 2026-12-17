// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/tools/SimMatch.hpp"

#include "core/Log.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/tools/MatchAudit.hpp"
#include "net/tools/MatchHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/tools/BotHook.hpp"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <system_error>

namespace kr::net {

namespace {

constexpr std::string_view kUsage =
    "usage: kartrush --sim-match [OPTIONS]\n"
    "\n"
    "Runs a match over the loopback transport and prints its statistics as JSON. Exits 0 when every hard budget\n"
    "gate holds, 1 when one fails and 2 for a usage error.\n"
    "\n"
    "  --seconds N      match length in seconds (180)\n"
    "  --bots N         server-driven seats (0): scripted, or bots with --bot-skill\n"
    "  --clients N      predicted clients (8 minus --bots); --bots 8 is a server-side soak\n"
    "  --rtt-ms N       round-trip time (150): half each way\n"
    "  --jitter-ms N    jitter (20): +-half each way\n"
    "  --loss-pct N     packet loss each way, in percent (2)\n"
    "  --fire-every N   each seat taps fire every N ticks (120; 0 never; 15 is the sustained gate's cadence)\n"
    "  --realtime       the server on its own thread and the wall clock, not virtual time\n"
    "  --combat         v1's match: all 8 weapons from the loot boxes, wrecks and scores; virtual time only. The\n"
    "                   match ends 3 s before the run: the clock starts once all are seated, and the standings are\n"
    "                   judged 2 s after the end. The report's weapons_ok says whether all 8 were used\n"
    "  --seed N         the match and link seed (1)\n"
    "  --bot-skill L    the --bots seats are bots of level L, easy, normal or hard (M4), not scripted ones; needs\n"
    "                   --bots N >= 1, and not --realtime. --combat --bots 8 --bot-skill L is the bot soak\n"
    "  --arena NAME     the arena: proving-grounds (the default), lava-isle, sky-docks or lock-yard. The scripted\n"
    "                   seats know Proving Grounds only, so on another arena use bots: --bots 8 --bot-skill L\n";

// A whole number, all of the text: no sign other than the integer type allows, no trailing characters.
template <typename T> [[nodiscard]] bool parseInteger(std::string_view text, T& out)
{
    const char* const first = text.data();
    const char* const last = first + text.size();
    const auto [end, ec] = std::from_chars(first, last, out);
    return ec == std::errc{} && end == last;
}

// A decimal: digits with an optional fraction, such as "150" or "2.5". No sign, no exponent, and no "nan" or "inf",
// which std::from_chars would read; a value that is too large for a double comes out as infinity, which the range
// checks refuse. Written out because libstdc++'s floating-point from_chars is not on every target we build for.
template <typename T> [[nodiscard]] bool parseDecimal(std::string_view text, T& out)
{
    const auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
    double whole = 0, fraction = 0, scale = 1;
    size_t i = 0;
    for (; i < text.size() && isDigit(text[i]); ++i) {
        whole = whole * 10 + (text[i] - '0');
    }
    const bool hasWhole = i > 0;
    bool hasFraction = false;
    if (i < text.size() && text[i] == '.') {
        for (++i; i < text.size() && isDigit(text[i]); ++i) {
            fraction = fraction * 10 + (text[i] - '0');
            scale *= 10;
            hasFraction = true;
        }
        if (!hasFraction) {
            return false;
        }
    }
    if (!hasWhole || i != text.size()) {
        return false;
    }
    out = static_cast<T>(whole + fraction / scale);
    return true;
}

// With --combat the match ends this long before the run: the tick clock starts once every client is seated, a few
// hundred ms in, and the standings are judged kEventAuditHorizonTicks (2 s) after the end. 1 s covers the first.
constexpr double kCombatMarginSeconds = 1.0 + static_cast<double>(kEventAuditHorizonTicks) / sim::kTickHz;

} // namespace

std::optional<MatchRunOptions> parseSimMatchArgs(std::span<const std::string_view> args, std::string& error)
{
    double seconds = 180, rttMs = 150, jitterMs = 20, lossPct = 2;
    int bots = 0, fireEvery = 120;
    std::optional<int> clients;
    uint64_t seed = 1;
    bool realtime = false, combat = false;
    std::optional<sim::BotLevel> botLevel;
    uint8_t arenaId = 0;

    const auto fail = [&error](const std::string& message) -> std::optional<MatchRunOptions> {
        error = message;
        return std::nullopt;
    };
    for (size_t i = 0; i < args.size(); ++i) {
        std::string_view name = args[i];
        std::string_view value;
        const size_t equals = name.find('=');
        const bool inlineValue = equals != std::string_view::npos;
        if (inlineValue) {
            value = name.substr(equals + 1);
            name = name.substr(0, equals);
        }
        if (name == "--realtime" || name == "--combat") {
            if (inlineValue) {
                return fail(std::string(name) + " takes no value");
            }
            (name == "--realtime" ? realtime : combat) = true;
            continue;
        }
        const bool known = name == "--seconds" || name == "--bots" || name == "--clients" || name == "--rtt-ms" ||
                           name == "--jitter-ms" || name == "--loss-pct" || name == "--fire-every" ||
                           name == "--seed" || name == "--bot-skill" || name == "--arena";
        if (!known) {
            return fail("unknown option '" + std::string(args[i]) + "'");
        }
        if (!inlineValue) {
            if (i + 1 >= args.size()) {
                return fail(std::string(name) + " needs a value");
            }
            value = args[++i];
        }
        if (name == "--bot-skill") {
            botLevel = sim::parseBotLevel(value);
            if (!botLevel) {
                return fail("--bot-skill is easy, normal or hard, not '" + std::string(value) + "'");
            }
            continue;
        }
        if (name == "--arena") {
            const std::optional<uint8_t> id = arenaIdForName(value);
            if (!id) {
                return fail("--arena is proving-grounds, lava-isle, sky-docks or lock-yard, not '" +
                            std::string(value) + "'");
            }
            arenaId = *id;
            continue;
        }
        bool parsed = false;
        if (name == "--seconds") {
            parsed = parseDecimal(value, seconds);
        } else if (name == "--bots") {
            parsed = parseInteger(value, bots);
        } else if (name == "--clients") {
            int n = 0;
            parsed = parseInteger(value, n);
            clients = n;
        } else if (name == "--rtt-ms") {
            parsed = parseDecimal(value, rttMs);
        } else if (name == "--jitter-ms") {
            parsed = parseDecimal(value, jitterMs);
        } else if (name == "--loss-pct") {
            parsed = parseDecimal(value, lossPct);
        } else if (name == "--fire-every") {
            parsed = parseInteger(value, fireEvery);
        } else {
            parsed = parseInteger(value, seed);
        }
        if (!parsed) {
            return fail(std::string(name) + ": '" + std::string(value) + "' is not a number of the right kind");
        }
    }

    // Written so that anything but a number in range fails.
    if (!(seconds > 0 && seconds <= 86'400)) {
        return fail("--seconds must be above 0 and at most 86400");
    }
    if (bots < 0 || bots > 8) {
        return fail("--bots must be 0 to 8");
    }
    const int clientCount = clients.value_or(8 - bots);
    if (clientCount < 0 || clientCount + bots < 1 || clientCount + bots > 8) {
        return fail("--clients plus --bots must be 1 to 8 seats");
    }
    if (!(rttMs >= 0 && rttMs <= 2000) || !(jitterMs >= 0 && jitterMs <= 2000)) {
        return fail("--rtt-ms and --jitter-ms must be 0 to 2000");
    }
    if (!(lossPct >= 0 && lossPct <= 100)) {
        return fail("--loss-pct must be 0 to 100");
    }
    // 1 is no cadence: a press with no release before the next one.
    if (fireEvery != 0 && (fireEvery < 2 || fireEvery > 65'535)) {
        return fail("--fire-every must be 0 (never) or 2 to 65535");
    }

    if (combat && realtime) {
        return fail("--combat runs in virtual time only: not with --realtime");
    }
    if (botLevel && bots < 1) {
        return fail("--bot-skill needs --bots N >= 1: the bots are the server's seats");
    }
    if (botLevel && realtime) {
        return fail("--bot-skill runs in virtual time only: not with --realtime");
    }
    if (combat && !(seconds > kCombatMarginSeconds)) {
        return fail("--combat needs --seconds above 3: the match ends 3 s before the run");
    }

    // Half the round trip each way, and half the jitter either side of it; the loss in thousandths.
    const LinkConditions link{static_cast<uint32_t>(rttMs * 500.0 + 0.5), static_cast<uint32_t>(jitterMs * 500.0 + 0.5),
                              static_cast<uint16_t>(lossPct * 10.0 + 0.5), 0};
    MatchRunOptions o;
    o.clients = clientCount;
    o.serverSeats = bots;
    o.seconds = seconds;
    o.realtime = realtime;
    o.up = link;
    o.down = link;
    o.firePressEveryTicks = static_cast<uint16_t>(fireEvery);
    o.seed = seed;
    o.botLevel = botLevel;
    o.arenaId = arenaId;
    if (combat) {
        o.rules = sim::v1MatchRules(); // M6 Task 16: all 8 weapons; the match's length is the run's, below
        o.rules.matchTicks = static_cast<uint32_t>((seconds - kCombatMarginSeconds) * sim::kTickHz + 0.5);
    }
    return o;
}

int runSimMatchTo(std::span<const std::string_view> args, const TextSink& out, const sim::BotFactory& bots)
{
    for (const std::string_view arg : args) {
        if (arg == "--help" || arg == "-h") {
            out(kUsage);
            return 0;
        }
    }
    std::string error;
    std::optional<MatchRunOptions> options = parseSimMatchArgs(args, error);
    if (!options) {
        KR_LOG_ERROR("--sim-match: %s (try --sim-match --help)", error.c_str());
        return 2;
    }
    if (options->botLevel && !bots) {
        KR_LOG_ERROR("--sim-match: --bot-skill needs the game's bots, and this caller gave none");
        return 2;
    }
    options->bots = bots;
    const MatchRunReport report = runLoopbackMatch(*options);
    const std::string json = report.toJson();
    out(json);
    out("\n");
    if (!report.budgetsOk()) {
        KR_LOG_ERROR("--sim-match: a budget gate failed (budgets_ok is false)");
        return 1;
    }
    return 0;
}

int runSimMatch(std::span<const std::string_view> args, const sim::BotFactory& bots)
{
    return runSimMatchTo(
        args,
        [](std::string_view text) {
            std::fwrite(text.data(), 1, text.size(), stdout);
            std::fflush(stdout);
        },
        bots);
}

} // namespace kr::net
