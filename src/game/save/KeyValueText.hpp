// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What settings.cfg and profile.sav share (M6 D20, D21): reading a whole file, the pieces of a "key = value" line, and
// a path in the log. Internal to game/save.
#pragma once

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace kr::game::kv {

// The whole file, byte for byte (binary, so Windows keeps "\r\n" as it is); nullopt if it cannot be opened or read.
[[nodiscard]] inline std::optional<std::string> readFile(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return std::nullopt;
    }
    return bytes;
}

// `s` without leading and trailing spaces, tabs and carriage returns (a file edited on Windows).
[[nodiscard]] inline std::string_view trim(std::string_view s)
{
    const size_t first = s.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

// Calls visit(lineNumber, line) for each line of `text`, counted from 1, without its "\n".
template <class Visit> void forEachLine(std::string_view text, Visit&& visit)
{
    for (int number = 1; !text.empty(); ++number) {
        const size_t end = text.find('\n');
        visit(number, text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    }
}

// "key = value" split at the first '=', both sides trimmed; nullopt for a line with no '='.
[[nodiscard]] inline std::optional<std::pair<std::string_view, std::string_view>> splitKeyValue(std::string_view line)
{
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) {
        return std::nullopt;
    }
    return std::pair{trim(line.substr(0, eq)), trim(line.substr(eq + 1))};
}

// The whole of `text` as a decimal integer of `value`'s type: "12x", "", "-1" for an unsigned type, or a number out of
// its range is not one, and leaves `value` as it was.
template <class Int> [[nodiscard]] bool parseWhole(std::string_view text, Int& value)
{
    const char* const end = text.data() + text.size();
    Int parsed{};
    const auto [stop, status] = std::from_chars(text.data(), end, parsed);
    if (status != std::errc{} || stop != end) {
        return false;
    }
    value = parsed;
    return true;
}

// `path` as UTF-8 for the log. path::string() can throw on Windows for a name the narrow code page lacks.
[[nodiscard]] inline std::string shown(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

// Makes the directory `file` goes in, if it has one. A failure shows when the file is written.
inline void makeParentDirectory(const std::filesystem::path& file)
{
    if (file.has_parent_path()) {
        std::error_code ignored;
        std::filesystem::create_directories(file.parent_path(), ignored);
    }
}

} // namespace kr::game::kv
