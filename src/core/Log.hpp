// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Logging for the whole game. Every message goes through logMessage to one sink, so that the game can show, store or
// capture it the same way everywhere, and a test can read what the code under test reported.
#pragma once

#include <string_view>

namespace kr::core {

enum class LogLevel { Debug, Info, Warn, Error };

// Receives each message that passes the minimum level: the formatted text without a line end. `message` is only valid
// during the call, so a sink that keeps it must copy it. A sink may be called from any thread that logs, and with no
// lock held, so it must cope with that itself.
using LogSink = void (*)(LogLevel, std::string_view message);

// Installs `sink`. nullptr selects the default sink, which writes each message to standard error as one line, such as
// "[INFO] loaded" ("[DEBUG]", "[WARN]" and "[ERROR]" tag the other levels).
void setLogSink(LogSink sink);

// Messages below `level` are dropped, before they are formatted. The default is Info. Like the sink, it may be changed
// while other threads log.
void setMinLogLevel(LogLevel level);

// Formats like printf and delivers the result to the sink; a message of any length arrives whole.
#ifdef _WIN32
// MinGW: check formats against the C99 printf we build with (__USE_MINGW_ANSI_STDIO), not the C runtime's own.
void logMessage(LogLevel level, const char* fmt, ...) __attribute__((format(gnu_printf, 2, 3)));
#else
void logMessage(LogLevel level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
#endif

} // namespace kr::core

// What the rest of the code calls: KR_LOG_INFO("loaded %d karts", count). The format string is checked against its
// arguments at compile time. The KR_ prefix keeps these names apart from raylib.h's global TraceLogLevel enumerators
// (LOG_DEBUG, LOG_INFO, LOG_WARNING, LOG_ERROR), which every game file sees beside this header (ADR-001).
#define KR_LOG_DEBUG(...) ::kr::core::logMessage(::kr::core::LogLevel::Debug, __VA_ARGS__)
#define KR_LOG_INFO(...) ::kr::core::logMessage(::kr::core::LogLevel::Info, __VA_ARGS__)
#define KR_LOG_WARN(...) ::kr::core::logMessage(::kr::core::LogLevel::Warn, __VA_ARGS__)
#define KR_LOG_ERROR(...) ::kr::core::logMessage(::kr::core::LogLevel::Error, __VA_ARGS__)
