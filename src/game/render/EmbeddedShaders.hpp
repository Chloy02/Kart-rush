// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The shaders in assets/shaders, compiled into the game at build time by cmake/EmbedFiles.cmake, so that adding one
// never touches CMake: the game looks each up by its file name.
#pragma once

#include <optional>
#include <string_view>

namespace kr::game {

// The text of assets/shaders/<fileName> ("lit.frag"); nullopt if there is no such shader. The generated table is
// constexpr, so it adds no dynamic initialiser (M0 R14's init-order gate).
[[nodiscard]] std::optional<std::string_view> embeddedShader(std::string_view fileName);

} // namespace kr::game
