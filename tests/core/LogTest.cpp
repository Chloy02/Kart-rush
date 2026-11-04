// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Log.hpp"

#include <cstddef>
#include <doctest/doctest.h>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <cstdio>
#include <unistd.h>
#endif

using kr::core::LogLevel;
using kr::core::setLogSink;
using kr::core::setMinLogLevel;

namespace {

struct Entry {
    LogLevel level;
    std::string message;
};

// A LogSink is a plain function pointer, so it cannot carry state: the sink below appends to this instead.
std::vector<Entry> captured;

void captureSink(LogLevel level, std::string_view message)
{
    captured.push_back({level, std::string(message)});
}

// Sends log output to captureSink for the life of one test case, with every level enabled. The logger is global state,
// so the destructor puts it back as the program starts it (default sink, minimum level Info) even if a check failed:
// no test case may depend on what an earlier one did.
class CaptureLog {
  public:
    CaptureLog()
    {
        captured.clear();
        setLogSink(&captureSink);
        setMinLogLevel(LogLevel::Debug);
    }
    ~CaptureLog()
    {
        setLogSink(nullptr);
        setMinLogLevel(LogLevel::Info);
    }
    CaptureLog(const CaptureLog&) = delete;
    CaptureLog& operator=(const CaptureLog&) = delete;
};

#ifndef _WIN32
// Points file descriptor 2 at a temporary file while it lives. The descriptor is swapped, not the stderr stream,
// because that is what the default sink writes to and what a terminal or a log file collects.
class StderrCapture {
  public:
    StderrCapture() : file_(std::tmpfile()), saved_(::dup(STDERR_FILENO))
    {
        REQUIRE(file_ != nullptr);
        REQUIRE(saved_ >= 0);
        std::fflush(stderr);
        REQUIRE(::dup2(::fileno(file_), STDERR_FILENO) >= 0);
    }
    ~StderrCapture()
    {
        restore();
        std::fclose(file_);
    }
    StderrCapture(const StderrCapture&) = delete;
    StderrCapture& operator=(const StderrCapture&) = delete;

    // Everything written to standard error so far. Read at explicit offsets, because the file's position is shared with
    // file descriptor 2, and the writes keep moving it.
    std::string text()
    {
        std::fflush(stderr);
        std::string text;
        char buffer[256];
        const int fd = ::fileno(file_);
        ssize_t count = 0;
        while ((count = ::pread(fd, buffer, sizeof buffer, static_cast<off_t>(text.size()))) > 0) {
            text.append(buffer, static_cast<size_t>(count));
        }
        return text;
    }

  private:
    void restore()
    {
        std::fflush(stderr);
        ::dup2(saved_, STDERR_FILENO);
        ::close(saved_);
    }

    std::FILE* file_;
    int saved_;
};
#endif

} // namespace

TEST_SUITE("core/log") {
TEST_CASE("KR_LOG_WARN formats its arguments and delivers the level with the text")
{
    const CaptureLog capture;

    KR_LOG_WARN("x=%d", 7);

    REQUIRE(captured.size() == 1);
    CHECK(captured[0].level == LogLevel::Warn);
    CHECK(captured[0].message == "x=7");
}

TEST_CASE("each log macro delivers its own level")
{
    const CaptureLog capture;

    KR_LOG_DEBUG("d");
    KR_LOG_INFO("i");
    KR_LOG_WARN("w");
    KR_LOG_ERROR("e");

    REQUIRE(captured.size() == 4);
    CHECK(captured[0].level == LogLevel::Debug);
    CHECK(captured[0].message == "d");
    CHECK(captured[1].level == LogLevel::Info);
    CHECK(captured[1].message == "i");
    CHECK(captured[2].level == LogLevel::Warn);
    CHECK(captured[2].message == "w");
    CHECK(captured[3].level == LogLevel::Error);
    CHECK(captured[3].message == "e");
}

TEST_CASE("printf conversions work, and a percent sign in an argument is not a conversion")
{
    const CaptureLog capture;

    KR_LOG_INFO("%s: %d%% of %5.2f", "load", 50, 3.14159);
    KR_LOG_INFO("%s", "100%d");

    REQUIRE(captured.size() == 2);
    CHECK(captured[0].message == "load: 50% of  3.14");
    CHECK(captured[1].message == "100%d");
}

TEST_CASE("messages below the minimum level are not delivered")
{
    const CaptureLog capture;

    SUBCASE("Error keeps only errors")
    {
        setMinLogLevel(LogLevel::Error);

        KR_LOG_DEBUG("a");
        KR_LOG_INFO("b");
        KR_LOG_WARN("c");
        CHECK(captured.empty());

        KR_LOG_ERROR("d");
        REQUIRE(captured.size() == 1);
        CHECK(captured[0].level == LogLevel::Error);
        CHECK(captured[0].message == "d");
    }
    SUBCASE("a message at the minimum level itself is delivered")
    {
        setMinLogLevel(LogLevel::Warn);

        KR_LOG_INFO("dropped");
        KR_LOG_WARN("kept");
        KR_LOG_ERROR("kept too");

        REQUIRE(captured.size() == 2);
        CHECK(captured[0].message == "kept");
        CHECK(captured[1].message == "kept too");
    }
    SUBCASE("the minimum can be lowered again")
    {
        setMinLogLevel(LogLevel::Error);
        KR_LOG_DEBUG("dropped");
        setMinLogLevel(LogLevel::Debug);
        KR_LOG_DEBUG("kept");

        REQUIRE(captured.size() == 1);
        CHECK(captured[0].message == "kept");
    }
}

TEST_CASE("messages of any length are delivered whole")
{
    const CaptureLog capture;

    // Sizes either side of the powers of two, where a fixed-size buffer inside the logger would run out, up to one
    // far beyond any buffer.
    const size_t lengths[] = {0,   1,   2,    63,   64,   65,   255,  256,  257,   511,
                              512, 513, 1023, 1024, 1025, 2047, 2048, 2049, 100000};
    for (const size_t length : lengths) {
        INFO("length " << length);
        const std::string text(length, 'a');
        captured.clear();

        KR_LOG_INFO("%s", text.c_str());

        REQUIRE(captured.size() == 1);
        CHECK(captured[0].message.size() == length);
        CHECK(captured[0].message == text);
    }
}

#ifndef _WIN32
TEST_CASE("a message that cannot be formatted is delivered with a note, not dropped")
{
    const CaptureLog capture;
    // %ls with a character the locale cannot encode is what makes vsnprintf fail. This program never calls
    // setlocale, so it runs in the "C" locale, where only ASCII can be encoded. A C library that copes with it has
    // nothing to test.
    char probe[16];
    if (std::snprintf(probe, sizeof probe, "%ls", L"\x1F600") >= 0) {
        MESSAGE("this C library encodes the character, so no message can fail to format here");
        return;
    }

    KR_LOG_WARN("%ls", L"\x1F600");

    REQUIRE(captured.size() == 1);
    CHECK(captured[0].level == LogLevel::Warn);
    CHECK(captured[0].message == "(could not format: %ls)");
}

TEST_CASE("the default sink writes [LEVEL] message lines to standard error")
{
    const CaptureLog capture;
    setLogSink(nullptr); // nullptr selects the default sink again, whatever was installed
    StderrCapture standardError;

    KR_LOG_DEBUG("d %d", 1);
    KR_LOG_INFO("hello");
    KR_LOG_WARN("w");
    KR_LOG_ERROR("e");

    CHECK(standardError.text() == "[DEBUG] d 1\n[INFO] hello\n[WARN] w\n[ERROR] e\n");
    CHECK(captured.empty()); // the sink installed by CaptureLog really was replaced
}
#endif
} // TEST_SUITE("core/log")
