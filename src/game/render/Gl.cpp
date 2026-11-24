// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/Gl.hpp"

// No system GL header: the few types, enums and entry points needed are declared here, so this file builds the same on
// Linux and MinGW (R1's Gl.cpp).
#if defined(_WIN32) && !defined(_WIN64)
#define KR_APIENTRY __stdcall
#else
#define KR_APIENTRY
#endif

namespace kr::game::gl {

namespace {

using GLenum = unsigned int;
using GLint = int;
using GLubyte = unsigned char;

constexpr GLenum GL_NO_ERROR = 0;
constexpr GLenum GL_VENDOR = 0x1F00;
constexpr GLenum GL_RENDERER = 0x1F01;
constexpr GLenum GL_VERSION = 0x1F02;
constexpr GLenum GL_QUERY_COUNTER_BITS = 0x8864;
constexpr GLenum GL_SHADING_LANGUAGE_VERSION = 0x8B8C;
constexpr GLenum GL_TIMESTAMP = 0x8E28;

struct Api {
    GLenum(KR_APIENTRY* GetError)();
    const GLubyte*(KR_APIENTRY* GetString)(GLenum);
    void(KR_APIENTRY* GetQueryiv)(GLenum, GLenum, GLint*);
};

Api g{};
Info g_info;

template <typename Fn> void load(ProcLoader loader, Fn& fn, const char* name, std::string& missing)
{
    // A cast from void (*)() is the sanctioned "any function" conversion.
    fn = reinterpret_cast<Fn>(loader(name));
    if (fn == nullptr) {
        missing += std::string(missing.empty() ? "" : ", ") + name;
    }
}

std::string text(GLenum name)
{
    const GLubyte* s = g.GetString(name);
    return s != nullptr ? reinterpret_cast<const char*>(s) : "";
}

} // namespace

bool init(ProcLoader loader, std::string& error)
{
    std::string missing;
    load(loader, g.GetError, "glGetError", missing);
    load(loader, g.GetString, "glGetString", missing);
    load(loader, g.GetQueryiv, "glGetQueryiv", missing);
    if (!missing.empty()) {
        g = {};
        error = "missing GL entry points: " + missing;
        return false;
    }
    g_info.vendor = text(GL_VENDOR);
    g_info.renderer = text(GL_RENDERER);
    g_info.version = text(GL_VERSION);
    g_info.glsl = text(GL_SHADING_LANGUAGE_VERSION);
    g.GetQueryiv(GL_TIMESTAMP, GL_QUERY_COUNTER_BITS, &g_info.timestampBits);
    drainErrors();
    return true;
}

const Info& info()
{
    return g_info;
}

int drainErrors(unsigned* firstCode)
{
    if (g.GetError == nullptr) {
        return 0;
    }
    int count = 0;
    // Bounded: a lost context can report an error on every call.
    for (GLenum e = g.GetError(); e != GL_NO_ERROR && count < 64; e = g.GetError()) {
        if (count == 0 && firstCode != nullptr) {
            *firstCode = e;
        }
        ++count;
    }
    return count;
}

bool enableDebugOutput()
{
    return false;
}

} // namespace kr::game::gl
