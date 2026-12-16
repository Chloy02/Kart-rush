// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The player's profile (M6 D21): profile.sav in core::userDataDir(), "key = value" text with "version = 1", ending in
// "checksum = <FNV-1a 64 of every earlier byte, 16 hex digits>" (core/Hash.hpp). A save keeps the previous file as
// profile.sav.bak and then writes through core::writeFileAtomically (rule P12). Nothing here ever deletes a file.
#pragma once

#include "game/save/Cosmetics.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace kr::game {

inline constexpr int kProfileVersion = 1;

struct Profile {
    uint32_t xp = 0, matches = 0, kills = 0, wins = 0;
    KartLook look{};
};

// Fresh: no file, or one that cannot be read (left alone, and not writable). Loaded: read as it was (a missing key
// takes its default). RestoredBackup: the file was damaged and profile.sav.bak was good. Corrupt: neither was usable;
// the file is renamed profile.sav.corrupt and play starts fresh. Newer: a version this build does not know, played in
// memory and never overwritten.
enum class LoadStatus : uint8_t { Fresh, Loaded, RestoredBackup, Corrupt, Newer };

struct LoadResult {
    Profile profile;
    LoadStatus status = LoadStatus::Fresh;
    bool writable = true; // false for Newer or a file that cannot be read: the caller must not save over it
    std::string detail;   // for the log: what was wrong, if anything
};

[[nodiscard]] std::string serializeProfile(const Profile& p); // ends "checksum = <16 hex>\n"
[[nodiscard]] LoadResult loadProfile(const std::filesystem::path& file);
// Copies the current file to "<file>.bak", then writes atomically; false if the profile was not written.
[[nodiscard]] bool saveProfile(const std::filesystem::path& file, const Profile& p);

} // namespace kr::game
