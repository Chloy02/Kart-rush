// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Paths.hpp"

#include "core/Version.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#ifndef _WIN32
#include <pwd.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using kr::core::writeFileAtomically;
using namespace std::string_literals;
#ifndef _WIN32
using kr::core::PathsEnv;
using kr::core::userConfigDir;
using kr::core::userDataDir;
#endif

namespace {

// A fresh directory under the system's temporary directory, removed with everything in it when the object dies. The
// name is not ASCII on purpose ("tëst", "Zoë"). On Windows such a path only survives if every step uses the
// wide-character APIs, and a user profile named like this is exactly what breaks a narrow one.
class TempDir {
  public:
    TempDir()
    {
        const fs::path parent = fs::temp_directory_path();
        auto ticks = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        // The clock makes the name unlikely to exist already; create_directory refuses an existing one, so a clash
        // just tries the next number.
        for (int attempt = 0; attempt < 100; ++attempt, ++ticks) {
            fs::path candidate = parent / fs::path(u8"kr-tëst-Zoë-");
            candidate += std::to_string(ticks);
            std::error_code error;
            if (fs::create_directory(candidate, error)) {
                root_ = std::move(candidate);
                return;
            }
        }
        FAIL("could not create a temporary directory under " << parent.string());
    }
    ~TempDir()
    {
        std::error_code error; // best effort: a failed removal must not throw out of a destructor
        fs::remove_all(root_, error);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const fs::path& root() const { return root_; }

  private:
    fs::path root_;
};

// The whole file as raw bytes (empty if it cannot be opened, so a test that needs the file to exist checks that
// first). Binary mode: on Windows, text mode would turn "\r\n" into "\n" and stop at the first Ctrl-Z, and the files
// written here are not text.
std::string readAll(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// How many entries a directory holds: after a write, the target and nothing else (no stray temporary file).
std::ptrdiff_t entryCount(const fs::path& directory)
{
    return std::distance(fs::directory_iterator(directory), fs::directory_iterator());
}

// Makes `directory` the working directory while it lives.
class ScopedWorkingDirectory {
  public:
    explicit ScopedWorkingDirectory(const fs::path& directory) : previous_(fs::current_path())
    {
        fs::current_path(directory);
    }
    ~ScopedWorkingDirectory()
    {
        std::error_code error;
        fs::current_path(previous_, error);
    }
    ScopedWorkingDirectory(const ScopedWorkingDirectory&) = delete;
    ScopedWorkingDirectory& operator=(const ScopedWorkingDirectory&) = delete;

  private:
    fs::path previous_;
};

#ifndef _WIN32
// Sets or removes an environment variable while it lives, then puts back what was there.
class ScopedEnv {
  public:
    ScopedEnv(const char* name, const char* value) : name_(name)
    {
        if (const char* old = std::getenv(name)) {
            old_ = old;
        }
        set(value);
    }
    ~ScopedEnv() { set(old_ ? old_->c_str() : nullptr); }
    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

  private:
    void set(const char* value) const
    {
        if (value != nullptr) {
            ::setenv(name_, value, 1);
        } else {
            ::unsetenv(name_);
        }
    }

    const char* name_;
    std::optional<std::string> old_;
};

// What the passwd database makes of `subdirectory`, the last resort when HOME is no use: a directory under the
// account's home, or nothing when there is no usable entry (a container run as a bare uid has none).
fs::path expectedFromPasswd(const char* subdirectory)
{
    const passwd* entry = ::getpwuid(::getuid());
    if (entry == nullptr || entry->pw_dir == nullptr || entry->pw_dir[0] != '/') {
        return {};
    }
    return fs::path(entry->pw_dir) / subdirectory / "kartrush";
}
#endif

} // namespace

TEST_SUITE("core/paths") {
#ifndef _WIN32

// The XDG Base Directory rules: a variable holding an empty or a relative path is ignored, and the default under
// HOME takes over. The two lookups share them and differ only in the variable and the default's name, so each rule
// is checked for both.

TEST_CASE("userDataDir follows the XDG rules")
{
    SUBCASE("an absolute XDG_DATA_HOME wins over HOME")
    {
        CHECK(userDataDir(PathsEnv{.xdgDataHome = "/x/data", .home = "/home/u"}) == fs::path("/x/data/kartrush"));
    }
    SUBCASE("an empty XDG_DATA_HOME is ignored")
    {
        CHECK(userDataDir(PathsEnv{.xdgDataHome = "", .home = "/home/u"}) == fs::path("/home/u/.local/share/kartrush"));
    }
    SUBCASE("a relative XDG_DATA_HOME is ignored")
    {
        CHECK(userDataDir(PathsEnv{.xdgDataHome = "rel/dir", .home = "/home/u"}) ==
              fs::path("/home/u/.local/share/kartrush"));
    }
    SUBCASE("an unset XDG_DATA_HOME falls back to HOME")
    {
        CHECK(userDataDir(PathsEnv{.home = "/home/u"}) == fs::path("/home/u/.local/share/kartrush"));
    }
    SUBCASE("XDG_CONFIG_HOME has no say in the data directory")
    {
        CHECK(userDataDir(PathsEnv{.xdgConfigHome = "/x/config", .home = "/home/u"}) ==
              fs::path("/home/u/.local/share/kartrush"));
    }
}

TEST_CASE("userConfigDir follows the XDG rules")
{
    SUBCASE("an absolute XDG_CONFIG_HOME wins over HOME")
    {
        CHECK(userConfigDir(PathsEnv{.xdgConfigHome = "/x/config", .home = "/home/u"}) ==
              fs::path("/x/config/kartrush"));
    }
    SUBCASE("an empty XDG_CONFIG_HOME is ignored")
    {
        CHECK(userConfigDir(PathsEnv{.xdgConfigHome = "", .home = "/home/u"}) == fs::path("/home/u/.config/kartrush"));
    }
    SUBCASE("a relative XDG_CONFIG_HOME is ignored")
    {
        CHECK(userConfigDir(PathsEnv{.xdgConfigHome = "rel/dir", .home = "/home/u"}) ==
              fs::path("/home/u/.config/kartrush"));
    }
    SUBCASE("an unset XDG_CONFIG_HOME falls back to HOME")
    {
        CHECK(userConfigDir(PathsEnv{.home = "/home/u"}) == fs::path("/home/u/.config/kartrush"));
    }
    SUBCASE("XDG_DATA_HOME has no say in the config directory")
    {
        CHECK(userConfigDir(PathsEnv{.xdgDataHome = "/x/data", .home = "/home/u"}) ==
              fs::path("/home/u/.config/kartrush"));
    }
}

TEST_CASE("an unusable HOME falls back to the passwd database")
{
    SUBCASE("HOME unset")
    {
        CHECK(userDataDir(PathsEnv{}) == expectedFromPasswd(".local/share"));
        CHECK(userConfigDir(PathsEnv{}) == expectedFromPasswd(".config"));
    }
    SUBCASE("HOME empty")
    {
        CHECK(userDataDir(PathsEnv{.home = ""}) == expectedFromPasswd(".local/share"));
        CHECK(userConfigDir(PathsEnv{.home = ""}) == expectedFromPasswd(".config"));
    }
    SUBCASE("HOME relative")
    {
        CHECK(userDataDir(PathsEnv{.home = "rel/home"}) == expectedFromPasswd(".local/share"));
        CHECK(userConfigDir(PathsEnv{.home = "rel/home"}) == expectedFromPasswd(".config"));
    }
}

TEST_CASE("currentPathsEnv reads XDG_DATA_HOME, XDG_CONFIG_HOME and HOME")
{
    SUBCASE("variables that are set, one of them empty")
    {
        const ScopedEnv data("XDG_DATA_HOME", "/x/data");
        const ScopedEnv config("XDG_CONFIG_HOME", "");
        const ScopedEnv home("HOME", "/home/u");

        const PathsEnv env = kr::core::currentPathsEnv();

        // "<unset>" can never be a value here, so a variable that was read as not set fails these checks and says
        // so.
        CHECK(env.xdgDataHome.value_or("<unset>") == "/x/data");
        CHECK(env.xdgConfigHome.value_or("<unset>").empty()); // set but empty is not the same as unset
        CHECK(env.home.value_or("<unset>") == "/home/u");
    }
    SUBCASE("variables that are not set")
    {
        const ScopedEnv data("XDG_DATA_HOME", nullptr);
        const ScopedEnv config("XDG_CONFIG_HOME", nullptr);
        const ScopedEnv home("HOME", nullptr);

        const PathsEnv env = kr::core::currentPathsEnv();

        CHECK_FALSE(env.xdgDataHome.has_value());
        CHECK_FALSE(env.xdgConfigHome.has_value());
        CHECK_FALSE(env.home.has_value());
    }
}

TEST_CASE("userDataDir without an argument uses the environment")
{
    const ScopedEnv data("XDG_DATA_HOME", "/x/data");
    CHECK(userDataDir() == fs::path("/x/data/kartrush"));
}

// No real directory is touched (rule P12): the variables name places that need not exist, and nothing is written.
TEST_CASE("userConfigDir without an argument uses the environment")
{
    SUBCASE("XDG_CONFIG_HOME when it is usable")
    {
        const ScopedEnv config("XDG_CONFIG_HOME", "/x/config");
        CHECK(userConfigDir() == fs::path("/x/config/kartrush"));
    }
    SUBCASE("else HOME/.config")
    {
        const ScopedEnv config("XDG_CONFIG_HOME", nullptr);
        const ScopedEnv home("HOME", "/home/u");
        CHECK(userConfigDir() == fs::path("/home/u/.config/kartrush"));
    }
}

#endif // !_WIN32

#ifdef _WIN32

TEST_CASE("userDataDir is the KartRush folder in the roaming application data")
{
    const fs::path dir = kr::core::userDataDir();

    REQUIRE_FALSE(dir.empty());
    CHECK(dir.is_absolute());
    // It ends with the one name CMakeLists.txt sets, "KartRush" (VersionTest.cpp checks that). Read back as a
    // narrow string, so that this does not use the narrow-to-wide conversion that made the path.
    CHECK(dir.filename().string() == kr::core::kProductFolder);
    // %APPDATA% is the same folder, read the way a user would; it is only compared when the session has it, and a
    // run that could not compare says so, so that a quiet record means it was compared.
    if (const wchar_t* appData = _wgetenv(L"APPDATA")) {
        CHECK(dir.parent_path() == fs::path(appData));
    } else {
        MESSAGE("APPDATA is not set in this session, so the known folder was not compared with it");
    }
}

TEST_CASE("userConfigDir is the data folder: Windows keeps settings beside the saves")
{
    CHECK(kr::core::userConfigDir() == kr::core::userDataDir());
}

#endif // _WIN32

TEST_CASE("writeFileAtomically writes into a directory whose name is not ASCII")
{
    const TempDir dir;
    // The file name goes beyond Latin-1 (Cyrillic, Han): a narrow call converts through the ANSI code page, which
    // on a Western Windows cannot hold these, so it would write a file named with question marks, or none at all.
    const fs::path target = dir.root() / fs::path(u8"sävé-Zoë-Ж-日本語.bin");
    // Bytes a text-mode write would damage: an embedded NUL, a CR LF pair, and bytes that are not UTF-8.
    const std::string bytes = "kart\0rush\r\n\xff\x80 end"s;

    REQUIRE(writeFileAtomically(target, bytes));

    REQUIRE(fs::is_regular_file(target));
    CHECK(readAll(target) == bytes);
    // The file is stored under the name asked for, not a mangled one.
    REQUIRE(entryCount(dir.root()) == 1);
    CHECK(fs::directory_iterator(dir.root())->path().filename() == target.filename());
}

TEST_CASE("writeFileAtomically replaces an existing file")
{
    const TempDir dir;
    const fs::path target = dir.root() / "save.dat";

    REQUIRE(writeFileAtomically(target, "the first version, which is the longer one"));
    REQUIRE(writeFileAtomically(target, "second"));
    CHECK(readAll(target) == "second"); // no tail of the longer first version

    REQUIRE(writeFileAtomically(target, "a third version that is longer again"));
    CHECK(readAll(target) == "a third version that is longer again");
}

TEST_CASE("writeFileAtomically leaves nothing behind but the target")
{
    const TempDir dir;
    const fs::path target = dir.root() / "save.dat";

    REQUIRE(writeFileAtomically(target, "one"));
    CHECK(entryCount(dir.root()) == 1);
    REQUIRE(writeFileAtomically(target, "two"));
    CHECK(entryCount(dir.root()) == 1);
}

// This is what makes the write atomic and not merely careful: the new bytes are built beside the target and swapped
// in, so a reader (or a crash) sees the old file or the new one, never a half-written mix. A file rewritten in
// place would show through every other name for it.
TEST_CASE("writeFileAtomically swaps the file in and does not rewrite it in place")
{
    const TempDir dir;
    const fs::path target = dir.root() / "save.dat";
    const fs::path alias = dir.root() / "alias.dat";
    REQUIRE(writeFileAtomically(target, "old"));
    std::error_code error;
    fs::create_hard_link(target, alias, error);
    if (error) { // the premise needs a file system with hard links, which not every temporary directory is
        MESSAGE("no hard links here, so this cannot show the file was not rewritten in place: " << error.message());
        return;
    }

    REQUIRE(writeFileAtomically(target, "new"));

    CHECK(readAll(target) == "new");
    CHECK(readAll(alias) == "old");
}

TEST_CASE("writeFileAtomically writes an empty file")
{
    const TempDir dir;
    const fs::path target = dir.root() / "empty.dat";

    REQUIRE(writeFileAtomically(target, ""));

    REQUIRE(fs::is_regular_file(target));
    CHECK(fs::file_size(target) == 0);
}

TEST_CASE("writeFileAtomically writes a large file whole")
{
    const TempDir dir;
    const fs::path target = dir.root() / "large.dat";
    std::string bytes(3 * 1024 * 1024 + 5, '\0'); // not a multiple of any block size
    for (size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<char>(i * 31u + (i >> 8u));
    }

    REQUIRE(writeFileAtomically(target, bytes));

    REQUIRE(fs::is_regular_file(target));
    const bool same = (readAll(target) == bytes); // a failed CHECK would print both 3 MiB strings
    CHECK(same);
}

TEST_CASE("writeFileAtomically accepts a bare file name relative to the working directory")
{
    const TempDir dir;
    const ScopedWorkingDirectory here(dir.root());

    REQUIRE(writeFileAtomically("bare.dat", "relative"));

    CHECK(readAll(dir.root() / "bare.dat") == "relative");
    CHECK(entryCount(dir.root()) == 1);
}

TEST_CASE("writeFileAtomically returns false, and throws nothing, when it cannot write")
{
    const TempDir dir;

    SUBCASE("the directory does not exist")
    {
        CHECK_FALSE(writeFileAtomically(dir.root() / "missing" / "save.dat", "x"));
        CHECK(entryCount(dir.root()) == 0);
    }
    SUBCASE("the target is a directory")
    {
        const fs::path target = dir.root() / "folder";
        REQUIRE(fs::create_directory(target));

        CHECK_FALSE(writeFileAtomically(target, "x"));

        CHECK(fs::is_directory(target));
        CHECK(entryCount(dir.root()) == 1); // the failed attempt cleaned up its temporary file
    }
    SUBCASE("there is no file name")
    {
        CHECK_FALSE(writeFileAtomically(fs::path(), "x"));
        CHECK_FALSE(writeFileAtomically(dir.root() / "folder" / "", "x"));
        CHECK(entryCount(dir.root()) == 0);
    }
}
TEST_CASE("writeFileAtomically gives the reason for a failure when asked")
{
    const TempDir dir;
    std::string why;

    SUBCASE("the directory does not exist")
    {
        CHECK_FALSE(writeFileAtomically(dir.root() / "missing" / "save.dat", "x", &why));
        CHECK_FALSE(why.empty());
        CHECK(entryCount(dir.root()) == 0);
    }
    SUBCASE("there is no file name")
    {
        CHECK_FALSE(writeFileAtomically(fs::path(), "x", &why));
        CHECK_FALSE(why.empty());
    }
    SUBCASE("a success writes the file, and a null reason is allowed")
    {
        REQUIRE(writeFileAtomically(dir.root() / "save.dat", "ok", nullptr));
        CHECK(readAll(dir.root() / "save.dat") == "ok");
    }
}
} // TEST_SUITE("core/paths")
