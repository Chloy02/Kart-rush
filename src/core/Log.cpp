// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Log.hpp"

#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <string>

namespace kr::core {

namespace {

// Both can change while other threads log, so they are atomics: plain variables would be a data race. A function
// pointer and an enum are lock-free atomics that are set up at compile time, so logging also works from the static
// initialisers of other files, in whatever order those run.
std::atomic<LogSink> currentSink{nullptr}; // nullptr selects the default sink
std::atomic<LogLevel> minimumLevel{LogLevel::Info};

// Nearly every message fits here, so logging allocates nothing; a longer one is formatted into a string of its own.
constexpr std::size_t kStackBufferSize = 512;

const char* levelName(LogLevel level)
{
    switch (level) {
    case LogLevel::Debug:
        return "DEBUG";
    case LogLevel::Info:
        return "INFO";
    case LogLevel::Warn:
        return "WARN";
    case LogLevel::Error:
        return "ERROR";
    }
    return "?"; // a value that is not a level: the logger must not be what fails
}

void writeToStderr(LogLevel level, std::string_view message)
{
    // The line is built first and written with one call: stderr is unbuffered, so separate calls for the tag, the text
    // and the line end could interleave with another thread's line.
    std::string line;
    line.reserve(message.size() + 10);
    line += '[';
    line += levelName(level);
    line += "] ";
    line += message;
    line += '\n';
    std::fwrite(line.data(), 1, line.size(), stderr);
}

// Formats into `stack` when the result fits (the common case) and into `overflow` when it does not. The text it
// returns lives in whichever was used.
std::string_view formatMessage(char* stack, std::size_t stackSize, std::string& overflow, const char* fmt,
                               std::va_list args)
{
    // vsnprintf consumes the arguments, and a message that is too long for the stack buffer needs a second pass.
    std::va_list retry;
    va_copy(retry, args);
    const int length = std::vsnprintf(stack, stackSize, fmt, args);
    std::string_view text;
    if (length < 0) {
        // The only failure vsnprintf has is an encoding error (a %ls argument that is not valid text). Say so, with
        // the format that failed so the call can be found, rather than drop the message.
        overflow = std::string("(could not format: ") + fmt + ")";
        text = overflow;
    } else if (static_cast<std::size_t>(length) < stackSize) {
        text = std::string_view(stack, static_cast<std::size_t>(length));
    } else {
        overflow.resize(static_cast<std::size_t>(length) + 1); // room for the terminator vsnprintf always writes
        std::vsnprintf(overflow.data(), overflow.size(), fmt, retry);
        overflow.resize(static_cast<std::size_t>(length));
        text = overflow;
    }
    va_end(retry);
    return text;
}

} // namespace

void setLogSink(LogSink sink)
{
    currentSink.store(sink);
}

void setMinLogLevel(LogLevel level)
{
    minimumLevel.store(level);
}

void logMessage(LogLevel level, const char* fmt, ...)
{
    // Before any formatting, so that a message nobody will see costs next to nothing.
    if (level < minimumLevel.load()) {
        return;
    }

    char stack[kStackBufferSize];
    std::string overflow;
    std::va_list args;
    va_start(args, fmt);
    const std::string_view text = formatMessage(stack, sizeof stack, overflow, fmt, args);
    va_end(args);

    if (const LogSink sink = currentSink.load()) {
        sink(level, text);
    } else {
        writeToStderr(level, text);
    }
}

} // namespace kr::core
