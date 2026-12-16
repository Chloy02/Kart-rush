// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// profile.sav (M6 D21): the versioned, checksummed save, and what loading makes of a missing, damaged, old or newer
// file. The fixtures in tests/fixtures/save are copied into a temporary directory first, because loading may rename
// the file it reads; nothing here touches the player's real directories (rule P12).
#include "game/save/Profile.hpp"

#include "core/Hash.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#ifndef KR_FIXTURE_DIR
#error "KR_FIXTURE_DIR is set by CMakeLists.txt for kr_tests: the tests/fixtures directory itself"
#endif

namespace fs = std::filesystem;
using kr::game::KartLook;
using kr::game::loadProfile;
using kr::game::LoadStatus;
using kr::game::Profile;
using kr::game::saveProfile;
using kr::game::serializeProfile;

namespace {

// A fresh directory under the system's temporary directory, removed with everything in it when the object dies.
class TempDir {
  public:
    TempDir()
    {
        auto ticks = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        for (int attempt = 0; attempt < 100; ++attempt, ++ticks) {
            fs::path candidate = fs::temp_directory_path() / ("kr-profile-" + std::to_string(ticks));
            std::error_code error;
            if (fs::create_directory(candidate, error)) {
                root_ = std::move(candidate);
                return;
            }
        }
        FAIL("could not create a temporary directory");
    }
    ~TempDir()
    {
        std::error_code error;
        fs::remove_all(root_, error);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const fs::path& root() const { return root_; }
    fs::path file() const { return root_ / "profile.sav"; }
    fs::path backup() const { return root_ / "profile.sav.bak"; }
    fs::path quarantine() const { return root_ / "profile.sav.corrupt"; }

  private:
    fs::path root_;
};

std::string readAll(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeAll(const fs::path& path, const std::string& bytes)
{
    std::ofstream(path, std::ios::binary) << bytes;
}

std::string fixture(const char* name)
{
    const std::string bytes = readAll(fs::path(KR_FIXTURE_DIR) / "save" / name);
    REQUIRE_FALSE(bytes.empty());
    return bytes;
}

// The profile in profile-v1.sav.
Profile v1Profile()
{
    return {.xp = 1250, .matches = 14, .kills = 23, .wins = 3, .look = {4, 2, 1, 0}};
}

void checkSame(const Profile& a, const Profile& b)
{
    CHECK(a.xp == b.xp);
    CHECK(a.matches == b.matches);
    CHECK(a.kills == b.kills);
    CHECK(a.wins == b.wins);
    CHECK(a.look == b.look);
}

// `body` signed as D21 says, for cases no fixture covers.
std::string signedText(const std::string& body)
{
    char checksum[40];
    std::snprintf(checksum, sizeof checksum, "checksum = %016llx\n",
                  static_cast<unsigned long long>(kr::core::fnv1a64Text(body)));
    return body + checksum;
}

} // namespace

TEST_SUITE("game/profile") {

TEST_CASE("serializeProfile writes D21's format: the v1 fixture, byte for byte")
{
    CHECK(serializeProfile(v1Profile()) == fixture("profile-v1.sav"));
}

TEST_CASE("a profile round-trips through saveProfile and loadProfile")
{
    const TempDir dir;
    REQUIRE(saveProfile(dir.file(), v1Profile()));
    const auto loaded = loadProfile(dir.file());
    CHECK(loaded.status == LoadStatus::Loaded);
    CHECK(loaded.writable);
    checkSame(loaded.profile, v1Profile());
}

TEST_CASE("a missing file is a fresh profile")
{
    const TempDir dir;
    const auto loaded = loadProfile(dir.file());
    CHECK(loaded.status == LoadStatus::Fresh);
    CHECK(loaded.writable);
    checkSame(loaded.profile, Profile{});
}

TEST_CASE("the v1 fixture loads as it is")
{
    const TempDir dir;
    writeAll(dir.file(), fixture("profile-v1.sav"));
    const auto loaded = loadProfile(dir.file());
    CHECK(loaded.status == LoadStatus::Loaded);
    checkSame(loaded.profile, v1Profile());
}

TEST_CASE("a damaged file with a good backup restores the backup and leaves both files in place")
{
    for (const char* damaged : {"profile-flipped-byte.sav", "profile-truncated.sav"}) {
        CAPTURE(damaged);
        const TempDir dir;
        writeAll(dir.file(), fixture(damaged));
        writeAll(dir.backup(), fixture("profile-v1.sav"));
        const auto loaded = loadProfile(dir.file());
        CHECK(loaded.status == LoadStatus::RestoredBackup);
        CHECK(loaded.writable);
        CHECK_FALSE(loaded.detail.empty());
        checkSame(loaded.profile, v1Profile());
        CHECK(readAll(dir.file()) == fixture(damaged));
        CHECK(readAll(dir.backup()) == fixture("profile-v1.sav"));
    }
}

TEST_CASE("a damaged file with no good backup is renamed .corrupt, and play starts fresh")
{
    for (const char* damaged : {"profile-flipped-byte.sav", "profile-truncated.sav"}) {
        for (const bool badBackup : {false, true}) {
            CAPTURE(damaged);
            CAPTURE(badBackup);
            const TempDir dir;
            writeAll(dir.file(), fixture(damaged));
            if (badBackup) {
                writeAll(dir.backup(), fixture("profile-truncated.sav"));
            }
            const auto loaded = loadProfile(dir.file());
            CHECK(loaded.status == LoadStatus::Corrupt);
            CHECK(loaded.writable);
            CHECK_FALSE(loaded.detail.empty());
            checkSame(loaded.profile, Profile{});
            CHECK_FALSE(fs::exists(dir.file()));
            CHECK(readAll(dir.quarantine()) == fixture(damaged));
        }
    }
}

TEST_CASE("quarantine never replaces an earlier .corrupt file")
{
    const TempDir dir;
    writeAll(dir.quarantine(), "an earlier one");
    writeAll(dir.file(), fixture("profile-flipped-byte.sav"));
    CHECK(loadProfile(dir.file()).status == LoadStatus::Corrupt);
    CHECK(readAll(dir.quarantine()) == "an earlier one");
    CHECK(readAll(dir.root() / "profile.sav.corrupt.2") == fixture("profile-flipped-byte.sav"));
}

TEST_CASE("a value that cannot be read, under a good checksum, is damage too")
{
    for (const char* body : {"version = 1\nxp = -5\n", "version = 1\nxp = 4294967296\n", "version = 1\npaint = 256\n",
                             "version = 1\nxp = 12abc\n", "xp = 10\n", "version = 0\n", "version = 1\nxp 10\n"}) {
        CAPTURE(body);
        const TempDir dir;
        writeAll(dir.file(), signedText(body));
        CHECK(loadProfile(dir.file()).status == LoadStatus::Corrupt);
    }
}

TEST_CASE("a missing key takes its default (an older save)")
{
    const TempDir dir;
    writeAll(dir.file(), fixture("profile-key-missing.sav"));
    const auto loaded = loadProfile(dir.file());
    CHECK(loaded.status == LoadStatus::Loaded);
    checkSame(loaded.profile, Profile{.xp = 300, .matches = 2});
}

TEST_CASE("a look the profile's level has not unlocked loads as the default look")
{
    const TempDir dir;
    writeAll(dir.file(), serializeProfile({.xp = 0, .look = {9, 3, 2, 0}}));
    const auto loaded = loadProfile(dir.file());
    CHECK(loaded.status == LoadStatus::Loaded);
    CHECK(loaded.profile.look == KartLook{});
}

TEST_CASE("a newer version is played in memory, not writable, and saveProfile refuses to replace it")
{
    const TempDir dir;
    writeAll(dir.file(), fixture("profile-v2.sav"));
    const auto loaded = loadProfile(dir.file());
    CHECK(loaded.status == LoadStatus::Newer);
    CHECK_FALSE(loaded.writable); // App never calls saveProfile then
    CHECK(loaded.profile.xp == 5000);
    CHECK(loaded.profile.wins == 12);
    CHECK_FALSE(saveProfile(dir.file(), Profile{})); // and if it did, the file stays as it is
    CHECK(readAll(dir.file()) == fixture("profile-v2.sav"));
    CHECK_FALSE(fs::exists(dir.backup()));
}

TEST_CASE("a newer version is never overwritten, even when damaged")
{
    std::string damaged = fixture("profile-v2.sav");
    damaged[damaged.find("5000")] = '6';
    const TempDir dir;
    writeAll(dir.file(), damaged);
    const auto loaded = loadProfile(dir.file());
    CHECK(loaded.status == LoadStatus::Newer);
    CHECK_FALSE(loaded.writable);
    CHECK(readAll(dir.file()) == damaged);
}

TEST_CASE("a file that cannot be read is not damage: nothing is moved, and the session is not saved")
{
    const std::string good = fixture("profile-v1.sav");
    const std::string damaged = fixture("profile-flipped-byte.sav");
    // The profile itself unreadable; then a damaged profile whose good backup is unreadable.
    for (const bool lockBackup : {false, true}) {
        CAPTURE(lockBackup);
        const TempDir dir;
        writeAll(dir.file(), lockBackup ? damaged : good);
        if (lockBackup) {
            writeAll(dir.backup(), good);
        }
        const fs::path locked = lockBackup ? dir.backup() : dir.file();
        fs::permissions(locked, fs::perms::none);
        if (std::ifstream(locked).is_open()) { // root, or Windows: mode 000 still reads
            MESSAGE("skipped: this user can read a mode-000 file");
            return;
        }
        const auto loaded = loadProfile(dir.file());
        std::error_code moved; // set if loading renamed the file away
        fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_write, moved);
        CHECK(loaded.status == (lockBackup ? LoadStatus::Corrupt : LoadStatus::Fresh));
        CHECK_FALSE(loaded.writable);
        CHECK_FALSE(loaded.detail.empty());
        checkSame(loaded.profile, Profile{});
        CHECK_FALSE(fs::exists(dir.quarantine()));
        CHECK(readAll(dir.file()) == (lockBackup ? damaged : good));
        if (lockBackup) {
            CHECK(readAll(dir.backup()) == good);
        }
    }
}

TEST_CASE("a save keeps the previous file as .bak")
{
    const TempDir dir;
    const Profile first{.xp = 100, .matches = 1};
    const Profile second{.xp = 180, .matches = 2, .kills = 3};
    REQUIRE(saveProfile(dir.file(), first));
    CHECK_FALSE(fs::exists(dir.backup()));
    REQUIRE(saveProfile(dir.file(), second));
    CHECK(readAll(dir.backup()) == serializeProfile(first));
    CHECK(readAll(dir.file()) == serializeProfile(second));
    checkSame(loadProfile(dir.file()).profile, second);
}

TEST_CASE("a save never puts a damaged file in place of a good backup")
{
    const TempDir dir;
    writeAll(dir.file(), fixture("profile-flipped-byte.sav"));
    writeAll(dir.backup(), fixture("profile-v1.sav"));
    const auto loaded = loadProfile(dir.file());
    REQUIRE(loaded.status == LoadStatus::RestoredBackup);
    REQUIRE(saveProfile(dir.file(), loaded.profile));
    CHECK(readAll(dir.backup()) == fixture("profile-v1.sav"));
    CHECK(loadProfile(dir.file()).status == LoadStatus::Loaded);
}

TEST_CASE("saveProfile makes the profile's directory, and reports a file it cannot write")
{
    const TempDir dir;
    const fs::path nested = dir.root() / "share" / "kartrush" / "profile.sav";
    REQUIRE(saveProfile(nested, v1Profile()));
    CHECK(loadProfile(nested).status == LoadStatus::Loaded);

    const fs::path blocker = dir.root() / "not-a-directory";
    writeAll(blocker, "x");
    CHECK_FALSE(saveProfile(blocker / "profile.sav", v1Profile()));
}

} // TEST_SUITE("game/profile")
