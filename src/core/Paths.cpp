// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The POSIX half of core/Paths.hpp. PathsWindows.cpp is the Windows half. CMake builds every src/core/*.cpp on every
// platform, so each half wraps itself in a platform test and is an empty file where it does not apply.
#include "core/Paths.hpp"

#ifndef _WIN32

#include "core/Version.hpp"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <fcntl.h>
#include <pwd.h>
#include <sys/types.h>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace kr::core {

namespace fs = std::filesystem;

namespace {

// A value from the environment that can be a base directory: set and absolute. The XDG specification says to ignore a
// variable that holds a relative path, because the player's files would then land wherever the game happened to be
// started. An empty value is not absolute either, so it is ignored by the same test, as if it were unset.
std::optional<fs::path> usableBase(const std::optional<std::string>& value)
{
    if (!value) {
        return std::nullopt;
    }
    fs::path base(*value);
    if (!base.is_absolute()) {
        return std::nullopt;
    }
    return base;
}

// The home directory the passwd database lists for the current user. The environment can lack HOME (a service, a
// stripped-down launcher), but the account still has a home.
std::optional<std::string> passwdHome()
{
    // The reentrant lookup, as the plain getpwuid hands out a buffer that any other thread's lookup overwrites.
    // ERANGE means the entry did not fit: try again with a bigger buffer, up to a limit no real entry reaches.
    constexpr std::size_t kLimit = 1u << 20u;
    std::vector<char> buffer(1024);
    for (;;) {
        passwd entry;
        passwd* found = nullptr;
        const int error = ::getpwuid_r(::getuid(), &entry, buffer.data(), buffer.size(), &found);
        if (error == ERANGE && buffer.size() < kLimit) {
            buffer.resize(buffer.size() * 4);
            continue;
        }
        // No entry is not an error for getpwuid_r: it returns 0 with `found` null, as for a bare numeric uid.
        if (error != 0 || found == nullptr || found->pw_dir == nullptr) {
            return std::nullopt;
        }
        return std::string(found->pw_dir);
    }
}

// "<xdg>/kartrush" when the XDG variable is usable, else "<home>/<defaultUnderHome>/kartrush" with HOME or, failing
// that, the passwd home; empty if there is none.
fs::path appDir(const std::optional<std::string>& xdgVariable, const std::optional<std::string>& home,
                const char* defaultUnderHome)
{
    if (const std::optional<fs::path> base = usableBase(xdgVariable)) {
        return *base / kProductId;
    }
    std::optional<fs::path> homeDir = usableBase(home);
    if (!homeDir) {
        homeDir = usableBase(passwdHome());
    }
    if (!homeDir) {
        return {};
    }
    return *homeDir / defaultUnderHome / kProductId;
}

std::optional<std::string> environmentVariable(const char* name)
{
    const char* value = std::getenv(name);
    if (value == nullptr) {
        return std::nullopt;
    }
    return std::string(value);
}

// Writes all of `bytes`: write(2) may take only part of them, or be cut short by a signal.
bool writeAll(int fd, std::string_view bytes)
{
    while (!bytes.empty()) {
        const ssize_t written = ::write(fd, bytes.data(), bytes.size());
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written <= 0) { // 0 for a non-empty write would loop for ever
            return false;
        }
        bytes.remove_prefix(static_cast<std::size_t>(written));
    }
    return true;
}

// Creates a new file beside `target` and returns its descriptor (or -1), and its path in `tmp`. The name carries the
// process id and a counter, and the file must not exist yet (O_EXCL), so two writers never share a temporary file; a
// leftover of a crashed run that has the same name just makes the next number be tried. It is created with 0666, which
// the process's umask cuts down as for any file the game makes.
int createTempFile(const fs::path& target, fs::path& tmp)
{
    static std::atomic<unsigned> counter{0};
    for (int attempt = 0; attempt < 100; ++attempt) {
        tmp = target;
        tmp += ".tmp." + std::to_string(::getpid()) + "." + std::to_string(counter.fetch_add(1));
        const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (fd >= 0 || errno != EEXIST) {
            return fd;
        }
    }
    return -1;
}

// Flushes the directory itself, so that the rename survives a power cut as well. Best effort: the swap is done by now,
// and a failure here must not turn a successful write into a false.
void syncDirectory(const fs::path& directory)
{
    const int fd = ::open(directory.empty() ? "." : directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) {
        ::fsync(fd);
        ::close(fd);
    }
}

// Sets *error, if asked for, to `what` and the system's words for errno `code` (none for 0). Never throws: the caller
// is noexcept, and a reason that cannot be built is left out.
void explain(std::string* error, const char* what, int code = 0) noexcept
{
    if (error == nullptr) {
        return;
    }
    try {
        *error = what;
        if (code != 0) {
            *error += ": " + std::generic_category().message(code);
        }
    } catch (...) {
    }
}

} // namespace

PathsEnv currentPathsEnv()
{
    return {environmentVariable("XDG_DATA_HOME"), environmentVariable("XDG_CONFIG_HOME"), environmentVariable("HOME")};
}

fs::path userDataDir(const PathsEnv& env)
{
    return appDir(env.xdgDataHome, env.home, ".local/share");
}

fs::path userConfigDir(const PathsEnv& env)
{
    return appDir(env.xdgConfigHome, env.home, ".config");
}

fs::path userDataDir()
{
    return userDataDir(currentPathsEnv());
}

fs::path userConfigDir()
{
    return userConfigDir(currentPathsEnv());
}

bool writeFileAtomically(const fs::path& path, std::string_view bytes, std::string* error) noexcept
{
    try {
        if (!path.has_filename()) {
            explain(error, "the path names no file");
            return false;
        }
        // Everything that can allocate, and so throw, comes before the temporary file exists: after it there are only
        // system calls (explain() throws nothing), so no way out can leave the file behind.
        const fs::path directory = path.parent_path();
        fs::path tmp;
        const int fd = createTempFile(path, tmp);
        if (fd < 0) {
            explain(error, "cannot create a temporary file beside it", errno);
            return false;
        }

        // The data reaches the disk before the rename does. Otherwise a power cut could leave the new name pointing at
        // a file with nothing in it, which is the very thing this function exists to prevent. errno is read straight
        // after the call that failed, before anything else can change it.
        const char* failed = nullptr;
        int code = 0;
        if (!writeAll(fd, bytes) || ::fsync(fd) != 0) {
            failed = "cannot write the temporary file";
            code = errno;
        }
        if (::close(fd) != 0 && failed == nullptr) { // also after a failed write: the descriptor is ours to release
            failed = "cannot close the temporary file";
            code = errno;
        }
        if (failed == nullptr && ::rename(tmp.c_str(), path.c_str()) != 0) {
            failed = "cannot rename the temporary file over it";
            code = errno;
        }
        if (failed != nullptr) {
            ::unlink(tmp.c_str());
            explain(error, failed, code);
            return false;
        }
        syncDirectory(directory);
        return true;
    } catch (...) {
        explain(error, "out of memory");
        return false;
    }
}

} // namespace kr::core

#endif // !_WIN32
