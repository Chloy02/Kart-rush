// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where the game keeps a player's files, and how it writes them without ever leaving a half-written one. Nothing here
// creates a directory: these find places, and the caller makes them (std::filesystem::create_directories).
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace kr::core {

#ifndef _WIN32

// The environment the POSIX lookups read, handed in as a value so that tests can try every combination without
// touching the real environment. "Not set" (nullopt) is kept apart from "set to the empty string" so that
// currentPathsEnv reports what is there, though the lookups treat the two alike.
struct PathsEnv {
    std::optional<std::string> xdgDataHome;
    std::optional<std::string> xdgConfigHome;
    std::optional<std::string> home;
};

// The current process's XDG_DATA_HOME, XDG_CONFIG_HOME and HOME.
PathsEnv currentPathsEnv();

// The per-user directories, following the XDG Base Directory specification: "$XDG_DATA_HOME/kartrush" if that variable
// holds an absolute path, else "$HOME/.local/share/kartrush"; and for the configuration "$XDG_CONFIG_HOME/kartrush",
// else "$HOME/.config/kartrush". The specification says to ignore a variable that is empty or holds a relative path
// (which would otherwise put the player's files wherever the game was started), and HOME gets the same treatment. When
// HOME is no use either, the account's home directory comes from the passwd database. The result is empty if even that
// fails, as it does for a container run as a bare numeric uid; callers must check.
std::filesystem::path userDataDir(const PathsEnv& env);
std::filesystem::path userConfigDir(const PathsEnv& env);

#endif // !_WIN32

// The directory for this player's saves, for the platform the game runs on: the lookup above with the current
// environment on POSIX, and "KartRush" in the roaming application data folder (%APPDATA%) on Windows. The Windows
// folder comes from the shell's known-folder API, in UTF-16, so a profile name that is not ASCII is fine. Empty if it
// cannot be found.
std::filesystem::path userDataDir();
// The directory for this player's settings: the lookup above with the current environment on POSIX, and the same
// folder as userDataDir() on Windows. Empty if it cannot be found.
std::filesystem::path userConfigDir();

// Replaces the file at `path` with `bytes`, so that a crash or a full disk leaves the old file (or none), never half of
// the new one: the bytes are written to a new file in the same directory, flushed to disk, and then renamed over the
// target in one step. Returns false on any failure and throws nothing, and the result must be looked at: a save that
// failed silently is the bug this exists to avoid. Creates no directories, so the parent directory must exist, and it
// keeps no permissions or other attributes of a file it replaces. On Windows, a target that another program (a virus
// scanner, a backup tool) holds open for a moment is tried again, up to 10 times 20 ms apart. On failure, `error` (if
// not null) is set to the reason, for the log; the caller adds the path.
[[nodiscard]] bool writeFileAtomically(const std::filesystem::path& path, std::string_view bytes,
                                       std::string* error) noexcept;
[[nodiscard]] inline bool writeFileAtomically(const std::filesystem::path& path, std::string_view bytes) noexcept
{
    return writeFileAtomically(path, bytes, nullptr);
}

} // namespace kr::core
