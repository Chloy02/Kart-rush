// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Windows half of core/Paths.hpp. Paths.cpp is the POSIX half. CMake builds every src/core/*.cpp on every
// platform, so each half wraps itself in a platform test and is an empty file where it does not apply.
//
// Every call here is a wide-character (UTF-16) one: the ...W functions, and std::filesystem::path in its native
// wchar_t form. A player's profile may well be named "Zoë" or in a script no ANSI code page holds, and the narrow
// calls (and getenv("APPDATA")) turn such a name into question marks. Nothing here converts between encodings by hand.
#include "core/Paths.hpp"
#include "core/Version.hpp"

#ifdef _WIN32

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <memory>

// CMake defines these only for kr_net. Without them <windows.h> defines min and max macros that break <algorithm>, and
// pulls in a good deal that is never used.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// The shell headers use the types <windows.h> declares, so they come after it.
#include <knownfolders.h>
#include <shlobj.h>

namespace kr::core {

namespace fs = std::filesystem;

namespace {

// The folder inside %APPDATA% is kProductFolder, which CMakeLists.txt sets (Version.hpp): Windows folders are
// capitalised and have no space, unlike the lower-case product id that names the POSIX directories. A path reads a
// narrow string in the current code page, so the name must be ASCII to come out the same on every machine. A rename
// to anything else stops the build here, instead of making a folder with a mangled name.
static_assert(std::all_of(kProductFolder.begin(), kProductFolder.end(),
                          [](char c) { return static_cast<unsigned char>(c) < 0x80; }),
              "KR_PRODUCT_FOLDER must be ASCII");

// Writes all of `bytes`. WriteFile counts in 32 bits, so a larger buffer goes out in pieces.
bool writeAll(HANDLE file, std::string_view bytes)
{
    constexpr std::size_t kPiece = 1u << 30u;
    while (!bytes.empty()) {
        const auto count = static_cast<DWORD>(std::min(bytes.size(), kPiece));
        DWORD written = 0;
        if (!WriteFile(file, bytes.data(), count, &written, nullptr) || written == 0) {
            return false;
        }
        bytes.remove_prefix(written);
    }
    return true;
}

// Creates a new file beside `target` and returns its handle (or INVALID_HANDLE_VALUE), and its path in `tmp`. The name
// carries the process id and a counter, and CREATE_NEW refuses a name that exists, so two writers never share a
// temporary file; a leftover of a crashed run with the same name just makes the next number be tried. No sharing is
// allowed, so nothing else can open the file half written.
HANDLE createTempFile(const fs::path& target, fs::path& tmp)
{
    static std::atomic<unsigned> counter{0};
    for (int attempt = 0; attempt < 100; ++attempt) {
        tmp = target;
        tmp += L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(counter.fetch_add(1));
        const HANDLE file =
            CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS) {
            return file;
        }
    }
    return INVALID_HANDLE_VALUE;
}

} // namespace

fs::path userDataDir()
{
    PWSTR roaming = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &roaming);
    // The shell allocates the string, and the caller frees it with CoTaskMemFree "whether SHGetKnownFolderPath
    // succeeds or not". Held by a unique_ptr so that no way out of here, even an exception, leaks it.
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owner(roaming, &CoTaskMemFree);
    if (FAILED(result) || roaming == nullptr) {
        return {};
    }
    return fs::path(roaming) / fs::path(kProductFolder);
}

bool writeFileAtomically(const fs::path& path, std::string_view bytes) noexcept
{
    try {
        if (!path.has_filename()) {
            return false;
        }
        // Everything that can allocate, and so throw, comes before the temporary file exists: after it there are only
        // system calls, so no way out can leave the file behind.
        fs::path tmp;
        const HANDLE file = createTempFile(path, tmp);
        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }

        // The data reaches the disk before the rename does, so a power cut cannot leave the new name pointing at a file
        // with nothing in it.
        const bool written = writeAll(file, bytes) && FlushFileBuffers(file);
        const bool closed = CloseHandle(file) != 0; // also after a failed write: the handle is ours to release
        // REPLACE_EXISTING swaps the file in as one step. WRITE_THROUGH makes the call return only once the move has
        // reached the disk, which is what fsync of the file and of its directory do on POSIX.
        if (!written || !closed ||
            !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tmp.c_str());
            return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace kr::core

#endif // _WIN32
