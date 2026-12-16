// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// profile.sav (M6 D21). The text, one "key = value" a line, the checksum last:
//   version = 1
//   xp = 1250                      unsigned 32-bit totals: xp, matches, kills, wins
//   paint = 4                      the look (D23): paint, topper, wheels
//   checksum = b0906a9b00776e39    FNV-1a 64 of every byte before this line, 16 lowercase hex digits
// A missing key takes its default (an older save). A newer version is known by its version line alone, damaged or
// not, so that nothing here ever writes over it.
#include "game/save/Profile.hpp"

#include "core/Hash.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "game/save/KeyValueText.hpp"
#include "game/save/Progression.hpp"

#include <cinttypes>
#include <cstdio>
#include <optional>
#include <system_error>
#include <utility>

namespace kr::game {

namespace fs = std::filesystem;

namespace {

std::string checksumLine(std::string_view body)
{
    char line[40];
    std::snprintf(line, sizeof line, "checksum = %016" PRIx64 "\n", core::fnv1a64Text(body));
    return line;
}

fs::path withSuffix(const fs::path& file, const std::string& suffix)
{
    fs::path p = file;
    p += suffix;
    return p;
}

// What one file holds. `version` is read even when the rest is damaged; `problem` is the first thing wrong, if any.
struct Parsed {
    Profile profile;
    int version = 0;
    std::string problem;
};

// Reads `value` into the field `key` names; false for a value it cannot take. An unknown key is ignored (true).
bool apply(Profile& p, int& version, std::string_view key, std::string_view value)
{
    if (key == "version") {
        return kv::parseWhole(value, version);
    }
    if (key == "xp") {
        return kv::parseWhole(value, p.xp);
    }
    if (key == "matches") {
        return kv::parseWhole(value, p.matches);
    }
    if (key == "kills") {
        return kv::parseWhole(value, p.kills);
    }
    if (key == "wins") {
        return kv::parseWhole(value, p.wins);
    }
    if (key == "paint") {
        return kv::parseWhole(value, p.look.paint);
    }
    if (key == "topper") {
        return kv::parseWhole(value, p.look.topper);
    }
    if (key == "wheels") {
        return kv::parseWhole(value, p.look.wheels);
    }
    return true;
}

Parsed parse(std::string_view text)
{
    Parsed r;
    const auto fail = [&r](std::string why) {
        if (r.problem.empty()) {
            r.problem = std::move(why);
        }
    };
    // The last line, "\n" included, is the checksum of everything before it. A truncated file fails here too.
    size_t lastLine = 0;
    if (text.size() >= 2) {
        const size_t newline = text.rfind('\n', text.size() - 2);
        lastLine = newline == std::string_view::npos ? 0 : newline + 1;
    }
    const std::string_view body = text.substr(0, lastLine);
    if (text.substr(lastLine) != checksumLine(body)) {
        fail("its checksum does not match");
    }
    kv::forEachLine(body, [&](int number, std::string_view line) {
        const auto pair = kv::splitKeyValue(line);
        if (!pair || !apply(r.profile, r.version, pair->first, pair->second)) {
            fail("line " + std::to_string(number) + " cannot be read");
        }
    });
    if (r.version < 1) {
        fail("it has no valid version");
    }
    return r;
}

// A newer file is never judged by this build's rules, only kept away from.
bool usable(const Parsed& p)
{
    return p.problem.empty() || p.version > kProfileVersion;
}

// A usable file's result: `status`, or Newer, which is played in memory and never saved over. The look is cut back to
// what the profile's level has unlocked (D23), whatever the file says.
LoadResult result(const fs::path& from, const Parsed& parsed, LoadStatus status, std::string detail)
{
    Profile p = parsed.profile;
    p.look = clampLook(p.look, levelForXp(p.xp));
    if (parsed.version > kProfileVersion) {
        return {p, LoadStatus::Newer, false,
                kv::shown(from) + " is version " + std::to_string(parsed.version) + ", newer than this build's " +
                    std::to_string(kProfileVersion) + "; it is played in memory and never saved over"};
    }
    return {p, status, true, std::move(detail)};
}

// The first of "<file>.corrupt", "<file>.corrupt.2", ... that does not exist yet, so no quarantined file is replaced.
std::optional<fs::path> freeQuarantineName(const fs::path& file)
{
    for (int n = 1; n <= 100; ++n) {
        const fs::path candidate = withSuffix(file, n == 1 ? std::string(".corrupt") : ".corrupt." + std::to_string(n));
        std::error_code error;
        if (!fs::exists(candidate, error) && !error) {
            return candidate;
        }
    }
    return std::nullopt;
}

} // namespace

std::string serializeProfile(const Profile& p)
{
    std::string body = "version = " + std::to_string(kProfileVersion) + "\n";
    body += "xp = " + std::to_string(p.xp) + "\n";
    body += "matches = " + std::to_string(p.matches) + "\n";
    body += "kills = " + std::to_string(p.kills) + "\n";
    body += "wins = " + std::to_string(p.wins) + "\n";
    body += "paint = " + std::to_string(p.look.paint) + "\n";
    body += "topper = " + std::to_string(p.look.topper) + "\n";
    body += "wheels = " + std::to_string(p.look.wheels) + "\n";
    return body + checksumLine(body);
}

LoadResult loadProfile(const fs::path& file)
{
    std::error_code error;
    if (!fs::exists(file, error)) {
        if (!error) {
            return {}; // Fresh
        }
        return {Profile{}, LoadStatus::Fresh, false,
                kv::shown(file) + " cannot be looked at (" + error.message() + "); this session is not saved"};
    }
    // A file that is there but cannot be read (EACCES, EIO, a sharing violation) is not damage (D21): it is never
    // moved aside, and this session is not saved, so no save buries it.
    const std::optional<std::string> text = kv::readFile(file);
    if (!text) {
        return {Profile{}, LoadStatus::Fresh, false, kv::shown(file) + " cannot be read; this session is not saved"};
    }
    const Parsed current = parse(*text);
    if (usable(current)) {
        return result(file, current, LoadStatus::Loaded, {});
    }
    const std::string why = kv::shown(file) + ": " + current.problem;

    // The damaged file stays where it is: the next save replaces it, and never copies it over this good backup.
    const fs::path backup = withSuffix(file, ".bak");
    if (const std::optional<std::string> bytes = kv::readFile(backup)) {
        if (const Parsed b = parse(*bytes); usable(b)) {
            return result(backup, b, LoadStatus::RestoredBackup, why + "; using " + kv::shown(backup));
        }
    } else if (fs::exists(backup, error) || error) {
        return {Profile{}, LoadStatus::Corrupt, false,
                why + "; " + kv::shown(backup) +
                    " cannot be read, so neither is touched and this session is not saved"};
    }

    if (const std::optional<fs::path> quarantine = freeQuarantineName(file)) {
        fs::rename(file, *quarantine, error);
        if (!error) {
            return {Profile{}, LoadStatus::Corrupt, true,
                    why + ", and there is no good backup; moved it to " + kv::shown(*quarantine) +
                        " and started afresh"};
        }
    }
    // It could not be moved aside, so a save would destroy it: play this session unsaved instead.
    return {Profile{}, LoadStatus::Corrupt, false,
            why + ", and there is no good backup; it could not be moved aside, so this session is not saved"};
}

bool saveProfile(const fs::path& file, const Profile& p)
{
    const auto refuse = [&file](const char* why) {
        KR_LOG_ERROR("not saving the profile to %s: %s", kv::shown(file).c_str(), why);
        return false;
    };
    std::error_code error;
    if (fs::exists(file, error)) {
        const std::optional<std::string> current = kv::readFile(file);
        if (!current) {
            return refuse("the file there cannot be read, so it cannot be kept as the backup");
        }
        const Parsed parsed = parse(*current);
        if (parsed.version > kProfileVersion) {
            return refuse("the file there is from a newer version of the game");
        }
        // Only a good file becomes the backup, so a damaged one never replaces a good backup.
        std::string why;
        if (parsed.problem.empty() && !core::writeFileAtomically(withSuffix(file, ".bak"), *current, &why)) {
            KR_LOG_WARN("cannot keep the previous profile as %s.bak: %s", kv::shown(file).c_str(), why.c_str());
        }
    }
    kv::makeParentDirectory(file);
    std::string why;
    if (!core::writeFileAtomically(file, serializeProfile(p), &why)) {
        KR_LOG_ERROR("cannot save the profile to %s: %s", kv::shown(file).c_str(), why.c_str());
        return false;
    }
    return true;
}

} // namespace kr::game
