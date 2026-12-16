// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/Gl.hpp"

#include "core/Log.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <utility>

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
using GLbitfield = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLboolean = unsigned char;
using GLubyte = unsigned char;
using GLfloat = float;
using GLdouble = double;
using GLuint64 = uint64_t;
using GLchar = char;
using GLsizeiptr = std::ptrdiff_t;
using GLintptr = std::ptrdiff_t;

constexpr GLenum GL_NO_ERROR = 0;
constexpr GLenum GL_NONE = 0;
constexpr GLboolean GL_FALSE = 0;
constexpr GLboolean GL_TRUE = 1;
constexpr GLenum GL_TRIANGLES = 0x0004;
constexpr GLbitfield GL_DEPTH_BUFFER_BIT = 0x00000100;
constexpr GLenum GL_LEQUAL = 0x0203;
constexpr GLenum GL_DEPTH_TEST = 0x0B71;
constexpr GLenum GL_TEXTURE_2D = 0x0DE1;
constexpr GLenum GL_TEXTURE_BORDER_COLOR = 0x1004;
constexpr GLenum GL_UNSIGNED_BYTE = 0x1401;
constexpr GLenum GL_UNSIGNED_SHORT = 0x1403;
constexpr GLenum GL_UNSIGNED_INT = 0x1405;
constexpr GLenum GL_FLOAT = 0x1406;
constexpr GLenum GL_DEPTH_COMPONENT = 0x1902;
constexpr GLenum GL_VENDOR = 0x1F00;
constexpr GLenum GL_RENDERER = 0x1F01;
constexpr GLenum GL_VERSION = 0x1F02;
constexpr GLenum GL_EXTENSIONS = 0x1F03;
constexpr GLenum GL_LINEAR = 0x2601;
constexpr GLenum GL_TEXTURE_MAG_FILTER = 0x2800;
constexpr GLenum GL_TEXTURE_MIN_FILTER = 0x2801;
constexpr GLenum GL_TEXTURE_WRAP_S = 0x2802;
constexpr GLenum GL_TEXTURE_WRAP_T = 0x2803;
constexpr GLenum GL_POLYGON_OFFSET_FILL = 0x8037;
constexpr GLenum GL_CLAMP_TO_BORDER = 0x812D;
constexpr GLenum GL_DEPTH_COMPONENT24 = 0x81A6;
constexpr GLenum GL_NUM_EXTENSIONS = 0x821D;
constexpr GLenum GL_DEBUG_OUTPUT_SYNCHRONOUS = 0x8242;
constexpr GLenum GL_DEBUG_SEVERITY_NOTIFICATION = 0x826B;
constexpr GLenum GL_TEXTURE0 = 0x84C0;
constexpr GLenum GL_TEXTURE_COMPARE_MODE = 0x884C;
constexpr GLenum GL_TEXTURE_COMPARE_FUNC = 0x884D;
constexpr GLenum GL_COMPARE_REF_TO_TEXTURE = 0x884E;
constexpr GLenum GL_QUERY_COUNTER_BITS = 0x8864;
constexpr GLenum GL_QUERY_RESULT = 0x8866;
constexpr GLenum GL_QUERY_RESULT_AVAILABLE = 0x8867;
constexpr GLenum GL_ARRAY_BUFFER = 0x8892;
constexpr GLenum GL_STREAM_DRAW = 0x88E0;
constexpr GLenum GL_STATIC_DRAW = 0x88E4;
constexpr GLenum GL_SHADING_LANGUAGE_VERSION = 0x8B8C;
constexpr GLenum GL_FRAMEBUFFER_COMPLETE = 0x8CD5;
constexpr GLenum GL_DEPTH_ATTACHMENT = 0x8D00;
constexpr GLenum GL_FRAMEBUFFER = 0x8D40;
constexpr GLenum GL_TIMESTAMP = 0x8E28;
constexpr GLenum GL_DEBUG_OUTPUT = 0x92E0;

using DebugProc = void(KR_APIENTRY*)(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length,
                                     const GLchar* message, const void* user);

struct Api {
    GLenum(KR_APIENTRY* GetError)();
    const GLubyte*(KR_APIENTRY* GetString)(GLenum);
    const GLubyte*(KR_APIENTRY* GetStringi)(GLenum, GLuint);
    void(KR_APIENTRY* GetIntegerv)(GLenum, GLint*);
    void(KR_APIENTRY* Enable)(GLenum);
    void(KR_APIENTRY* Disable)(GLenum);
    void(KR_APIENTRY* Viewport)(GLint, GLint, GLsizei, GLsizei);
    void(KR_APIENTRY* Clear)(GLbitfield);
    void(KR_APIENTRY* ClearDepth)(GLdouble);
    void(KR_APIENTRY* DepthMask)(GLboolean);
    void(KR_APIENTRY* PolygonOffset)(GLfloat, GLfloat);
    void(KR_APIENTRY* DrawBuffer)(GLenum);
    void(KR_APIENTRY* ReadBuffer)(GLenum);
    void(KR_APIENTRY* GenTextures)(GLsizei, GLuint*);
    void(KR_APIENTRY* DeleteTextures)(GLsizei, const GLuint*);
    void(KR_APIENTRY* BindTexture)(GLenum, GLuint);
    void(KR_APIENTRY* ActiveTexture)(GLenum);
    void(KR_APIENTRY* TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
    void(KR_APIENTRY* TexParameteri)(GLenum, GLenum, GLint);
    void(KR_APIENTRY* TexParameterfv)(GLenum, GLenum, const GLfloat*);
    void(KR_APIENTRY* GenFramebuffers)(GLsizei, GLuint*);
    void(KR_APIENTRY* DeleteFramebuffers)(GLsizei, const GLuint*);
    void(KR_APIENTRY* BindFramebuffer)(GLenum, GLuint);
    void(KR_APIENTRY* FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum(KR_APIENTRY* CheckFramebufferStatus)(GLenum);
    void(KR_APIENTRY* GenQueries)(GLsizei, GLuint*);
    void(KR_APIENTRY* DeleteQueries)(GLsizei, const GLuint*);
    void(KR_APIENTRY* QueryCounter)(GLuint, GLenum);
    void(KR_APIENTRY* GetQueryiv)(GLenum, GLenum, GLint*);
    void(KR_APIENTRY* GetQueryObjectiv)(GLuint, GLenum, GLint*);
    void(KR_APIENTRY* GetQueryObjectui64v)(GLuint, GLenum, GLuint64*);
    void(KR_APIENTRY* GenVertexArrays)(GLsizei, GLuint*);
    void(KR_APIENTRY* DeleteVertexArrays)(GLsizei, const GLuint*);
    void(KR_APIENTRY* BindVertexArray)(GLuint);
    void(KR_APIENTRY* GenBuffers)(GLsizei, GLuint*);
    void(KR_APIENTRY* DeleteBuffers)(GLsizei, const GLuint*);
    void(KR_APIENTRY* BindBuffer)(GLenum, GLuint);
    void(KR_APIENTRY* BufferData)(GLenum, GLsizeiptr, const void*, GLenum);
    void(KR_APIENTRY* BufferSubData)(GLenum, GLintptr, GLsizeiptr, const void*);
    void(KR_APIENTRY* VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
    void(KR_APIENTRY* EnableVertexAttribArray)(GLuint);
    void(KR_APIENTRY* DrawArrays)(GLenum, GLint, GLsizei);
    void(KR_APIENTRY* VertexAttribDivisor)(GLuint, GLuint);
    void(KR_APIENTRY* DrawElementsInstanced)(GLenum, GLsizei, GLenum, const void*, GLsizei);
    void(KR_APIENTRY* UseProgram)(GLuint);
};

Api g{};
Info g_info;
ProcLoader g_loader = nullptr;
int g_debugMessages = 0;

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

bool hasExtension(const char* name)
{
    GLint count = 0;
    g.GetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
        const GLubyte* e = g.GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i));
        if (e != nullptr && std::strcmp(reinterpret_cast<const char*>(e), name) == 0) {
            return true;
        }
    }
    return false;
}

void KR_APIENTRY debugMessage(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei /*length*/,
                              const GLchar* message, const void* /*user*/)
{
    // Capped, so that a call made every frame cannot flood the log.
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION || g_debugMessages >= 40) {
        return;
    }
    ++g_debugMessages;
    KR_LOG_WARN("GL debug [source 0x%X, type 0x%X, id %u, severity 0x%X]: %s", source, type, id, severity, message);
}

// The attributes of the buffer bound to GL_ARRAY_BUFFER, into the bound vertex array, read once per vertex (divisor 0)
// or once per instance (1).
void setAttribs(std::span<const VertexAttrib> attribs, int stride, GLuint divisor)
{
    for (const VertexAttrib& a : attribs) {
        // The offset into the bound buffer, passed as a pointer: GL's own convention.
        const void* offset = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(a.offset));
        g.VertexAttribPointer(a.location, a.components, a.normalizedBytes ? GL_UNSIGNED_BYTE : GL_FLOAT,
                              a.normalizedBytes ? GL_TRUE : GL_FALSE, stride, offset);
        g.EnableVertexAttribArray(a.location);
        g.VertexAttribDivisor(a.location, divisor);
    }
}

} // namespace

bool init(ProcLoader loader, std::string& error)
{
    std::string missing;
    load(loader, g.GetError, "glGetError", missing);
    load(loader, g.GetString, "glGetString", missing);
    load(loader, g.GetStringi, "glGetStringi", missing);
    load(loader, g.GetIntegerv, "glGetIntegerv", missing);
    load(loader, g.Enable, "glEnable", missing);
    load(loader, g.Disable, "glDisable", missing);
    load(loader, g.Viewport, "glViewport", missing);
    load(loader, g.Clear, "glClear", missing);
    load(loader, g.ClearDepth, "glClearDepth", missing);
    load(loader, g.DepthMask, "glDepthMask", missing);
    load(loader, g.PolygonOffset, "glPolygonOffset", missing);
    load(loader, g.DrawBuffer, "glDrawBuffer", missing);
    load(loader, g.ReadBuffer, "glReadBuffer", missing);
    load(loader, g.GenTextures, "glGenTextures", missing);
    load(loader, g.DeleteTextures, "glDeleteTextures", missing);
    load(loader, g.BindTexture, "glBindTexture", missing);
    load(loader, g.ActiveTexture, "glActiveTexture", missing);
    load(loader, g.TexImage2D, "glTexImage2D", missing);
    load(loader, g.TexParameteri, "glTexParameteri", missing);
    load(loader, g.TexParameterfv, "glTexParameterfv", missing);
    load(loader, g.GenFramebuffers, "glGenFramebuffers", missing);
    load(loader, g.DeleteFramebuffers, "glDeleteFramebuffers", missing);
    load(loader, g.BindFramebuffer, "glBindFramebuffer", missing);
    load(loader, g.FramebufferTexture2D, "glFramebufferTexture2D", missing);
    load(loader, g.CheckFramebufferStatus, "glCheckFramebufferStatus", missing);
    load(loader, g.GenQueries, "glGenQueries", missing);
    load(loader, g.DeleteQueries, "glDeleteQueries", missing);
    load(loader, g.QueryCounter, "glQueryCounter", missing);
    load(loader, g.GetQueryiv, "glGetQueryiv", missing);
    load(loader, g.GetQueryObjectiv, "glGetQueryObjectiv", missing);
    load(loader, g.GetQueryObjectui64v, "glGetQueryObjectui64v", missing);
    load(loader, g.GenVertexArrays, "glGenVertexArrays", missing);
    load(loader, g.DeleteVertexArrays, "glDeleteVertexArrays", missing);
    load(loader, g.BindVertexArray, "glBindVertexArray", missing);
    load(loader, g.GenBuffers, "glGenBuffers", missing);
    load(loader, g.DeleteBuffers, "glDeleteBuffers", missing);
    load(loader, g.BindBuffer, "glBindBuffer", missing);
    load(loader, g.BufferData, "glBufferData", missing);
    load(loader, g.BufferSubData, "glBufferSubData", missing);
    load(loader, g.VertexAttribPointer, "glVertexAttribPointer", missing);
    load(loader, g.EnableVertexAttribArray, "glEnableVertexAttribArray", missing);
    load(loader, g.DrawArrays, "glDrawArrays", missing);
    load(loader, g.VertexAttribDivisor, "glVertexAttribDivisor", missing);
    load(loader, g.DrawElementsInstanced, "glDrawElementsInstanced", missing);
    load(loader, g.UseProgram, "glUseProgram", missing);
    if (!missing.empty()) {
        g = {};
        error = "missing GL entry points: " + missing;
        return false;
    }
    g_loader = loader;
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
    // KHR_debug is core only from 4.3: a 3.3 context has it as an extension, if at all. GLX hands out an address for
    // any name, so the extension list, not the address, says whether the call is real.
    if (g_loader == nullptr || !hasExtension("GL_KHR_debug")) {
        return false;
    }
    void(KR_APIENTRY * setCallback)(DebugProc, const void*) = nullptr;
    std::string missing;
    load(g_loader, setCallback, "glDebugMessageCallback", missing);
    if (setCallback == nullptr) {
        return false;
    }
    g.Enable(GL_DEBUG_OUTPUT);
    g.Enable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
    setCallback(debugMessage, nullptr);
    drainErrors();
    return true;
}

void bindTexture2D(int unit, unsigned texture)
{
    g.ActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
    g.BindTexture(GL_TEXTURE_2D, texture);
    g.ActiveTexture(GL_TEXTURE0);
}

bool createShadowMap(ShadowMap& out, int size, std::string& error)
{
    out = {};
    out.size = size;
    g.GenTextures(1, &out.texture);
    g.BindTexture(GL_TEXTURE_2D, out.texture);
    g.TexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_DEPTH_COMPONENT24), size, size, 0, GL_DEPTH_COMPONENT,
                 GL_UNSIGNED_INT, nullptr);
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, static_cast<GLint>(GL_LINEAR));
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, static_cast<GLint>(GL_LINEAR));
    // Load-bearing: the box covers only the camera's surroundings, and beyond it everything must be lit.
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, static_cast<GLint>(GL_CLAMP_TO_BORDER));
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, static_cast<GLint>(GL_CLAMP_TO_BORDER));
    const std::array<GLfloat, 4> farDepth{1.0f, 1.0f, 1.0f, 1.0f};
    g.TexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, farDepth.data());
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, static_cast<GLint>(GL_COMPARE_REF_TO_TEXTURE));
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, static_cast<GLint>(GL_LEQUAL));
    g.BindTexture(GL_TEXTURE_2D, 0);

    g.GenFramebuffers(1, &out.fbo);
    g.BindFramebuffer(GL_FRAMEBUFFER, out.fbo);
    g.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, out.texture, 0);
    g.DrawBuffer(GL_NONE); // no colour: a 3.3 framebuffer is otherwise incomplete
    g.ReadBuffer(GL_NONE);
    const GLenum status = g.CheckFramebufferStatus(GL_FRAMEBUFFER);
    g.BindFramebuffer(GL_FRAMEBUFFER, 0); // drawWorld runs with the default framebuffer bound
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        error = "the shadow framebuffer (" + std::to_string(size) + " square) is incomplete, status " +
                std::to_string(status);
        destroyShadowMap(out);
        return false;
    }
    return true;
}

void destroyShadowMap(ShadowMap& map)
{
    if (map.fbo != 0) {
        g.DeleteFramebuffers(1, &map.fbo);
    }
    if (map.texture != 0) {
        g.DeleteTextures(1, &map.texture);
    }
    map = {};
}

void beginShadowPass(const ShadowMap& map)
{
    g.BindFramebuffer(GL_FRAMEBUFFER, map.fbo);
    g.Viewport(0, 0, map.size, map.size);
    g.DepthMask(GL_TRUE);
    g.ClearDepth(1.0);
    g.Clear(GL_DEPTH_BUFFER_BIT);
    g.Enable(GL_DEPTH_TEST);
    g.Enable(GL_POLYGON_OFFSET_FILL);
    g.PolygonOffset(2.0f, 4.0f);
}

void endShadowPass(int viewportWidth, int viewportHeight)
{
    g.Disable(GL_POLYGON_OFFSET_FILL);
    g.PolygonOffset(0.0f, 0.0f);
    g.BindFramebuffer(GL_FRAMEBUFFER, 0);
    g.Viewport(0, 0, viewportWidth, viewportHeight);
}

void createStreamBuffer(StreamBuffer& out, int stride, int capacity, std::span<const VertexAttrib> attribs)
{
    out = {};
    out.stride = stride;
    out.capacity = capacity;
    g.GenVertexArrays(1, &out.vao);
    g.BindVertexArray(out.vao);
    g.GenBuffers(1, &out.vbo);
    g.BindBuffer(GL_ARRAY_BUFFER, out.vbo);
    g.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(stride) * capacity, nullptr, GL_STREAM_DRAW);
    setAttribs(attribs, stride, 0);
    g.BindVertexArray(0); // raylib binds its own before each draw, and must find none of ours
    g.BindBuffer(GL_ARRAY_BUFFER, 0);
}

void destroyStreamBuffer(StreamBuffer& buffer)
{
    if (buffer.vao != 0) {
        g.DeleteVertexArrays(1, &buffer.vao);
    }
    if (buffer.vbo != 0) {
        g.DeleteBuffers(1, &buffer.vbo);
    }
    buffer = {};
}

void drawStream(const StreamBuffer& buffer, const void* vertices, int count, unsigned program)
{
    count = std::min(count, buffer.capacity);
    if (buffer.vao == 0 || count <= 0) {
        return;
    }
    g.BindBuffer(GL_ARRAY_BUFFER, buffer.vbo);
    g.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(buffer.stride) * buffer.capacity, nullptr, GL_STREAM_DRAW);
    g.BufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(buffer.stride) * count, vertices);
    g.UseProgram(program);
    g.BindVertexArray(buffer.vao);
    g.DrawArrays(GL_TRIANGLES, 0, count);
    g.BindVertexArray(0);
    g.UseProgram(0); // rlgl binds its current shader again before its next draw
    g.BindBuffer(GL_ARRAY_BUFFER, 0);
}

void createInstanceBuffer(InstanceBuffer& out, unsigned vao, const void* instances, int stride, int count,
                          std::span<const VertexAttrib> attribs)
{
    out = {};
    out.count = std::max(count, 0);
    g.BindVertexArray(vao);
    g.GenBuffers(1, &out.vbo);
    g.BindBuffer(GL_ARRAY_BUFFER, out.vbo);
    g.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(stride) * out.count, instances, GL_STATIC_DRAW);
    setAttribs(attribs, stride, 1);
    g.BindVertexArray(0); // first, so that unbinding the buffer below leaves the vertex array's attributes alone
    g.BindBuffer(GL_ARRAY_BUFFER, 0);
}

void destroyInstanceBuffer(InstanceBuffer& buffer)
{
    if (buffer.vbo != 0) {
        g.DeleteBuffers(1, &buffer.vbo);
    }
    buffer = {};
}

void drawInstanced(unsigned vao, int indexCount, const InstanceBuffer& instances, unsigned program)
{
    if (vao == 0 || instances.vbo == 0 || instances.count <= 0 || indexCount <= 0) {
        return;
    }
    g.UseProgram(program);
    g.BindVertexArray(vao);
    g.DrawElementsInstanced(GL_TRIANGLES, indexCount, GL_UNSIGNED_SHORT, nullptr, instances.count);
    g.BindVertexArray(0);
    g.UseProgram(0); // rlgl binds its current shader again before its next draw
}

bool GpuTimer::init(int marks)
{
    shutdown();
    marks_ = marks < 2 ? 2 : (marks > kMaxMarks ? kMaxMarks : marks);
    ok_ = g.GenQueries != nullptr && g_info.timestampBits > 0;
    if (!ok_) {
        return false;
    }
    for (Slot& slot : slots_) {
        slot = {};
        g.GenQueries(marks_, slot.queries.data());
    }
    return true;
}

void GpuTimer::shutdown()
{
    if (!ok_) {
        return;
    }
    for (Slot& slot : slots_) {
        g.DeleteQueries(marks_, slot.queries.data());
        slot = {};
    }
    results_.clear();
    current_ = -1;
    ok_ = false;
}

void GpuTimer::retire(Slot& slot)
{
    if (!slot.pending) {
        return;
    }
    slot.pending = false;
    // Timestamps complete in order, so the last one being there means they all are.
    GLint available = 0;
    g.GetQueryObjectiv(slot.queries[marks_ - 1], GL_QUERY_RESULT_AVAILABLE, &available);
    if (available == 0) {
        return; // dropped rather than waited for
    }
    std::array<GLuint64, kMaxMarks> t{};
    for (int i = 0; i < marks_; ++i) {
        g.GetQueryObjectui64v(slot.queries[i], GL_QUERY_RESULT, &t[i]);
    }
    Result r;
    r.frame = slot.frame;
    for (int i = 0; i + 1 < marks_; ++i) {
        r.intervalMs[i] = static_cast<double>(t[i + 1] - t[i]) * 1e-6;
    }
    r.totalMs = static_cast<double>(t[marks_ - 1] - t[0]) * 1e-6;
    results_.push_back(r);
}

void GpuTimer::beginFrame(uint64_t frame)
{
    if (!ok_) {
        return;
    }
    current_ = static_cast<int>(frame % kRing);
    Slot& slot = slots_[current_];
    retire(slot); // kRing frames old
    slot.frame = frame;
    slot.made = 0;
}

void GpuTimer::mark(int index)
{
    if (!ok_ || current_ < 0 || index < 0 || index >= marks_) {
        return;
    }
    Slot& slot = slots_[current_];
    g.QueryCounter(slot.queries[index], GL_TIMESTAMP);
    slot.made |= 1u << index;
}

void GpuTimer::endFrame()
{
    if (!ok_ || current_ < 0) {
        return;
    }
    Slot& slot = slots_[current_];
    // A frame that skipped a mark (nothing drawn: a minimised window) has queries that were never issued.
    slot.pending = slot.made == (1u << marks_) - 1;
    current_ = -1;
}

std::vector<GpuTimer::Result> GpuTimer::take()
{
    return std::exchange(results_, {});
}

} // namespace kr::game::gl
