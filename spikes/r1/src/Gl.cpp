#include "Gl.hpp"

#include <cstdio>

// Deliberately no system GL header: the few types, enums and entry points we
// need are declared here, so this file builds the same on Linux and MinGW.
#if defined(_WIN32) && !defined(_WIN64)
#define R1_APIENTRY __stdcall
#else
#define R1_APIENTRY
#endif

namespace r1::gl {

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
using GLint64 = int64_t;
using GLuint64 = uint64_t;
using GLsizeiptr = std::ptrdiff_t;
using GLintptr = std::ptrdiff_t;

constexpr GLenum GL_NO_ERROR = 0;
constexpr GLenum GL_NONE = 0;
constexpr GLboolean GL_FALSE = 0;
constexpr GLboolean GL_TRUE = 1;
constexpr GLenum GL_TRIANGLES = 0x0004;
constexpr GLenum GL_LEQUAL = 0x0203;
constexpr GLenum GL_CULL_FACE = 0x0B44;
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
constexpr GLenum GL_LINEAR = 0x2601;
constexpr GLenum GL_TEXTURE_MAG_FILTER = 0x2800;
constexpr GLenum GL_TEXTURE_MIN_FILTER = 0x2801;
constexpr GLenum GL_TEXTURE_WRAP_S = 0x2802;
constexpr GLenum GL_TEXTURE_WRAP_T = 0x2803;
constexpr GLenum GL_POLYGON_OFFSET_FILL = 0x8037;
constexpr GLenum GL_CLAMP_TO_BORDER = 0x812D;
constexpr GLenum GL_DEPTH_COMPONENT24 = 0x81A6;
constexpr GLenum GL_TEXTURE0 = 0x84C0;
constexpr GLenum GL_QUERY_COUNTER_BITS = 0x8864;
constexpr GLenum GL_QUERY_RESULT = 0x8866;
constexpr GLenum GL_QUERY_RESULT_AVAILABLE = 0x8867;
constexpr GLenum GL_MAX_VERTEX_ATTRIBS = 0x8869;
constexpr GLenum GL_MAX_TEXTURE_IMAGE_UNITS = 0x8872;
constexpr GLenum GL_TEXTURE_COMPARE_MODE = 0x884C;
constexpr GLenum GL_TEXTURE_COMPARE_FUNC = 0x884D;
constexpr GLenum GL_COMPARE_REF_TO_TEXTURE = 0x884E;
constexpr GLenum GL_ARRAY_BUFFER = 0x8892;
constexpr GLenum GL_ELEMENT_ARRAY_BUFFER = 0x8893;
constexpr GLenum GL_STREAM_DRAW = 0x88E0;
constexpr GLenum GL_STATIC_DRAW = 0x88E4;
constexpr GLenum GL_SHADING_LANGUAGE_VERSION = 0x8B8C;
constexpr GLenum GL_FRAMEBUFFER_COMPLETE = 0x8CD5;
constexpr GLenum GL_FRAMEBUFFER_BINDING = 0x8CA6;
constexpr GLenum GL_DEPTH_ATTACHMENT = 0x8D00;
constexpr GLenum GL_FRAMEBUFFER = 0x8D40;
constexpr GLenum GL_TIMESTAMP = 0x8E28;
constexpr GLbitfield GL_DEPTH_BUFFER_BIT = 0x00000100;

struct Api {
    GLenum(R1_APIENTRY* GetError)();
    const GLubyte*(R1_APIENTRY* GetString)(GLenum);
    void(R1_APIENTRY* GetIntegerv)(GLenum, GLint*);
    void(R1_APIENTRY* Enable)(GLenum);
    void(R1_APIENTRY* Disable)(GLenum);
    void(R1_APIENTRY* Viewport)(GLint, GLint, GLsizei, GLsizei);
    void(R1_APIENTRY* Clear)(GLbitfield);
    void(R1_APIENTRY* ClearDepth)(GLdouble);
    void(R1_APIENTRY* DepthMask)(GLboolean);
    void(R1_APIENTRY* PolygonOffset)(GLfloat, GLfloat);
    void(R1_APIENTRY* DrawBuffer)(GLenum);
    void(R1_APIENTRY* ReadBuffer)(GLenum);
    void(R1_APIENTRY* GenTextures)(GLsizei, GLuint*);
    void(R1_APIENTRY* DeleteTextures)(GLsizei, const GLuint*);
    void(R1_APIENTRY* BindTexture)(GLenum, GLuint);
    void(R1_APIENTRY* ActiveTexture)(GLenum);
    void(R1_APIENTRY* TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
    void(R1_APIENTRY* TexParameteri)(GLenum, GLenum, GLint);
    void(R1_APIENTRY* TexParameterfv)(GLenum, GLenum, const GLfloat*);
    void(R1_APIENTRY* GenFramebuffers)(GLsizei, GLuint*);
    void(R1_APIENTRY* DeleteFramebuffers)(GLsizei, const GLuint*);
    void(R1_APIENTRY* BindFramebuffer)(GLenum, GLuint);
    void(R1_APIENTRY* FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum(R1_APIENTRY* CheckFramebufferStatus)(GLenum);
    void(R1_APIENTRY* GenBuffers)(GLsizei, GLuint*);
    void(R1_APIENTRY* DeleteBuffers)(GLsizei, const GLuint*);
    void(R1_APIENTRY* BindBuffer)(GLenum, GLuint);
    void(R1_APIENTRY* BufferData)(GLenum, GLsizeiptr, const void*, GLenum);
    void(R1_APIENTRY* BufferSubData)(GLenum, GLintptr, GLsizeiptr, const void*);
    void(R1_APIENTRY* GenVertexArrays)(GLsizei, GLuint*);
    void(R1_APIENTRY* DeleteVertexArrays)(GLsizei, const GLuint*);
    void(R1_APIENTRY* BindVertexArray)(GLuint);
    void(R1_APIENTRY* EnableVertexAttribArray)(GLuint);
    void(R1_APIENTRY* VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
    void(R1_APIENTRY* VertexAttribDivisor)(GLuint, GLuint);
    void(R1_APIENTRY* DrawElementsInstanced)(GLenum, GLsizei, GLenum, const void*, GLsizei);
    void(R1_APIENTRY* UseProgram)(GLuint);
    void(R1_APIENTRY* GenQueries)(GLsizei, GLuint*);
    void(R1_APIENTRY* DeleteQueries)(GLsizei, const GLuint*);
    void(R1_APIENTRY* QueryCounter)(GLuint, GLenum);
    void(R1_APIENTRY* GetQueryiv)(GLenum, GLenum, GLint*);
    void(R1_APIENTRY* GetQueryObjectiv)(GLuint, GLenum, GLint*);
    void(R1_APIENTRY* GetQueryObjectui64v)(GLuint, GLenum, GLuint64*);
};

Api g{};
Info g_info;
bool g_ready = false;

constexpr GLenum GL_DEBUG_OUTPUT = 0x92E0;
constexpr GLenum GL_DEBUG_OUTPUT_SYNCHRONOUS = 0x8242;
constexpr GLenum GL_DEBUG_SEVERITY_NOTIFICATION = 0x826B;
using DebugProc = void(R1_APIENTRY*)(GLenum, GLenum, GLuint, GLenum, GLsizei, const char*, const void*);
int g_debugMessages = 0;

void R1_APIENTRY debugCallback(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei, const char* message,
                               const void*)
{
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION || g_debugMessages >= 40) return;
    g_debugMessages++;
    std::fprintf(stderr, "GL debug [src 0x%X type 0x%X id %u sev 0x%X]: %s\n", source, type, id, severity, message);
}

template <typename Fn>
void load(ProcLoader loader, Fn& fn, const char* name, std::string& missing)
{
    // A cast from void(*)() is the sanctioned "any function" conversion.
    fn = reinterpret_cast<Fn>(loader(name));
    if (!fn) missing += std::string(missing.empty() ? "" : ", ") + name;
}

std::string str(GLenum name)
{
    const GLubyte* s = g.GetString(name);
    return s ? reinterpret_cast<const char*>(s) : "";
}

GLuint boundFramebuffer()
{
    GLint fbo = 0;
    g.GetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
    return static_cast<GLuint>(fbo);
}

void setAttribs(const std::vector<Attrib>& attribs, int stride, unsigned divisor)
{
    for (const Attrib& a : attribs) {
        const GLuint loc = static_cast<GLuint>(a.location);
        g.EnableVertexAttribArray(loc);
        g.VertexAttribPointer(loc, a.components, a.normalizedBytes ? GL_UNSIGNED_BYTE : GL_FLOAT,
                              a.normalizedBytes ? GL_TRUE : GL_FALSE, stride,
                              reinterpret_cast<const void*>(static_cast<uintptr_t>(a.offset)));
        g.VertexAttribDivisor(loc, divisor);
    }
}

} // namespace

bool init(ProcLoader loader, std::string& error)
{
    std::string missing;
    load(loader, g.GetError, "glGetError", missing);
    load(loader, g.GetString, "glGetString", missing);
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
    load(loader, g.GenBuffers, "glGenBuffers", missing);
    load(loader, g.DeleteBuffers, "glDeleteBuffers", missing);
    load(loader, g.BindBuffer, "glBindBuffer", missing);
    load(loader, g.BufferData, "glBufferData", missing);
    load(loader, g.BufferSubData, "glBufferSubData", missing);
    load(loader, g.GenVertexArrays, "glGenVertexArrays", missing);
    load(loader, g.DeleteVertexArrays, "glDeleteVertexArrays", missing);
    load(loader, g.BindVertexArray, "glBindVertexArray", missing);
    load(loader, g.EnableVertexAttribArray, "glEnableVertexAttribArray", missing);
    load(loader, g.VertexAttribPointer, "glVertexAttribPointer", missing);
    load(loader, g.VertexAttribDivisor, "glVertexAttribDivisor", missing);
    load(loader, g.DrawElementsInstanced, "glDrawElementsInstanced", missing);
    load(loader, g.UseProgram, "glUseProgram", missing);
    load(loader, g.GenQueries, "glGenQueries", missing);
    load(loader, g.DeleteQueries, "glDeleteQueries", missing);
    load(loader, g.QueryCounter, "glQueryCounter", missing);
    load(loader, g.GetQueryiv, "glGetQueryiv", missing);
    load(loader, g.GetQueryObjectiv, "glGetQueryObjectiv", missing);
    load(loader, g.GetQueryObjectui64v, "glGetQueryObjectui64v", missing);
    if (!missing.empty()) {
        error = "missing GL entry points: " + missing;
        return false;
    }

    g_info.vendor = str(GL_VENDOR);
    g_info.renderer = str(GL_RENDERER);
    g_info.version = str(GL_VERSION);
    g_info.glsl = str(GL_SHADING_LANGUAGE_VERSION);
    g.GetIntegerv(GL_MAX_VERTEX_ATTRIBS, &g_info.maxVertexAttribs);
    g.GetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &g_info.maxTextureUnits);
    g.GetQueryiv(GL_TIMESTAMP, GL_QUERY_COUNTER_BITS, &g_info.timestampBits);
    drainErrors();
    g_ready = true;
    return true;
}

const Info& info() { return g_info; }


bool enableDebugOutput(ProcLoader loader)
{
    // KHR_debug is core in 4.3; on a 3.3 context it is only there as an extension.
    void(R1_APIENTRY * callback)(DebugProc, const void*) = nullptr;
    callback = reinterpret_cast<decltype(callback)>(loader("glDebugMessageCallback"));
    if (!callback) return false;
    g.Enable(GL_DEBUG_OUTPUT);
    g.Enable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
    callback(debugCallback, nullptr);
    drainErrors();
    return true;
}

int drainErrors(unsigned* firstCode)
{
    if (!g.GetError) return 0;
    int count = 0;
    for (GLenum e = g.GetError(); e != GL_NO_ERROR && count < 64; e = g.GetError()) {
        if (count == 0 && firstCode) *firstCode = e;
        count++;
    }
    return count;
}

void bindTexture2D(int unit, unsigned texture)
{
    g.ActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
    g.BindTexture(GL_TEXTURE_2D, texture);
    g.ActiveTexture(GL_TEXTURE0);
}

// ---------------------------------------------------------------------------
// Shadow map
// ---------------------------------------------------------------------------

bool createShadowMap(ShadowMap& out, int size, std::string& error)
{
    out = {};
    out.size = size;
    g.GenTextures(1, &out.texture);
    g.BindTexture(GL_TEXTURE_2D, out.texture);
    g.TexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_DEPTH_COMPONENT24), size, size, 0, GL_DEPTH_COMPONENT,
                 GL_UNSIGNED_INT, nullptr);
    // LINEAR + compare mode = hardware percentage-closer filtering per tap.
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, static_cast<GLint>(GL_LINEAR));
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, static_cast<GLint>(GL_LINEAR));
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, static_cast<GLint>(GL_CLAMP_TO_BORDER));
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, static_cast<GLint>(GL_CLAMP_TO_BORDER));
    const GLfloat farDepth[4] = {1.0f, 1.0f, 1.0f, 1.0f};  // outside the map counts as lit
    g.TexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, farDepth);
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, static_cast<GLint>(GL_COMPARE_REF_TO_TEXTURE));
    g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, static_cast<GLint>(GL_LEQUAL));
    g.BindTexture(GL_TEXTURE_2D, 0);

    const GLuint previous = boundFramebuffer();
    g.GenFramebuffers(1, &out.fbo);
    g.BindFramebuffer(GL_FRAMEBUFFER, out.fbo);
    g.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, out.texture, 0);
    g.DrawBuffer(GL_NONE);
    g.ReadBuffer(GL_NONE);
    const GLenum status = g.CheckFramebufferStatus(GL_FRAMEBUFFER);
    g.BindFramebuffer(GL_FRAMEBUFFER, previous);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "shadow framebuffer incomplete (0x%04X)", status);
        error = buf;
        destroyShadowMap(out);
        return false;
    }
    return true;
}

void destroyShadowMap(ShadowMap& map)
{
    if (map.fbo) g.DeleteFramebuffers(1, &map.fbo);
    if (map.texture) g.DeleteTextures(1, &map.texture);
    map = {};
}

void beginShadowPass(const ShadowMap& map, float slopeBias, float constantBias)
{
    g.BindFramebuffer(GL_FRAMEBUFFER, map.fbo);
    g.Viewport(0, 0, map.size, map.size);
    g.DepthMask(GL_TRUE);
    g.ClearDepth(1.0);
    g.Clear(GL_DEPTH_BUFFER_BIT);
    g.Enable(GL_DEPTH_TEST);
    g.Enable(GL_POLYGON_OFFSET_FILL);
    g.PolygonOffset(slopeBias, constantBias);
}

void endShadowPass(unsigned restoreFbo, int viewportW, int viewportH)
{
    g.Disable(GL_POLYGON_OFFSET_FILL);
    g.PolygonOffset(0.0f, 0.0f);
    g.BindFramebuffer(GL_FRAMEBUFFER, restoreFbo);
    g.Viewport(0, 0, viewportW, viewportH);
}

// ---------------------------------------------------------------------------
// Instanced meshes
// ---------------------------------------------------------------------------

bool createInstancedMesh(InstancedMesh& out,
                         const void* vertices, int vertexCount, int vertexStride,
                         const std::vector<Attrib>& vertexAttribs,
                         const uint16_t* indices, int indexCount,
                         int instanceStride, int instanceCapacity,
                         const std::vector<Attrib>& instanceAttribs,
                         bool streamed, std::string& error)
{
    out = {};
    if (vertexCount <= 0 || vertexCount > 65535 || indexCount <= 0 || instanceCapacity <= 0) {
        error = "instanced mesh: bad sizes";
        return false;
    }
    out.vertexCount = vertexCount;
    out.indexCount = indexCount;
    out.instanceStride = instanceStride;
    out.instanceCapacity = instanceCapacity;
    out.streamed = streamed;

    g.GenVertexArrays(1, &out.vao);
    g.BindVertexArray(out.vao);

    g.GenBuffers(1, &out.vertexBuffer);
    g.BindBuffer(GL_ARRAY_BUFFER, out.vertexBuffer);
    g.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertexCount) * vertexStride, vertices, GL_STATIC_DRAW);
    setAttribs(vertexAttribs, vertexStride, 0);

    g.GenBuffers(1, &out.instanceBuffer);
    g.BindBuffer(GL_ARRAY_BUFFER, out.instanceBuffer);
    g.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(instanceCapacity) * instanceStride, nullptr,
                 streamed ? GL_STREAM_DRAW : GL_STATIC_DRAW);
    setAttribs(instanceAttribs, instanceStride, 1);

    g.GenBuffers(1, &out.indexBuffer);
    g.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.indexBuffer);  // recorded in the VAO
    g.BufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indexCount) * 2, indices, GL_STATIC_DRAW);

    g.BindVertexArray(0);
    g.BindBuffer(GL_ARRAY_BUFFER, 0);
    g.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    out.gpuBytes = static_cast<size_t>(vertexCount) * vertexStride + static_cast<size_t>(indexCount) * 2 +
                   static_cast<size_t>(instanceCapacity) * instanceStride;
    return true;
}

void uploadInstances(InstancedMesh& mesh, const void* data, int count)
{
    if (count > mesh.instanceCapacity) count = mesh.instanceCapacity;
    mesh.instanceCount = count;
    if (count <= 0) return;
    const GLsizeiptr bytes = static_cast<GLsizeiptr>(count) * mesh.instanceStride;
    g.BindBuffer(GL_ARRAY_BUFFER, mesh.instanceBuffer);
    if (mesh.streamed) {
        // Orphan: the driver hands us fresh storage while the GPU may still be
        // reading last frame's copy.
        g.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.instanceCapacity) * mesh.instanceStride, nullptr,
                     GL_STREAM_DRAW);
    }
    g.BufferSubData(GL_ARRAY_BUFFER, 0, bytes, data);
    g.BindBuffer(GL_ARRAY_BUFFER, 0);
}

void drawInstanced(const InstancedMesh& mesh, unsigned program)
{
    if (mesh.instanceCount <= 0) return;
    g.UseProgram(program);
    g.BindVertexArray(mesh.vao);
    g.DrawElementsInstanced(GL_TRIANGLES, mesh.indexCount, GL_UNSIGNED_SHORT, nullptr, mesh.instanceCount);
    g.BindVertexArray(0);
    g.UseProgram(0);
}

void destroyInstancedMesh(InstancedMesh& mesh)
{
    if (mesh.vao) g.DeleteVertexArrays(1, &mesh.vao);
    if (mesh.vertexBuffer) g.DeleteBuffers(1, &mesh.vertexBuffer);
    if (mesh.indexBuffer) g.DeleteBuffers(1, &mesh.indexBuffer);
    if (mesh.instanceBuffer) g.DeleteBuffers(1, &mesh.instanceBuffer);
    mesh = {};
}

// ---------------------------------------------------------------------------
// GPU timestamps
// ---------------------------------------------------------------------------

bool GpuTimer::init(int marksPerFrame)
{
    marks_ = marksPerFrame < 2 ? 2 : (marksPerFrame > kMaxMarks ? kMaxMarks : marksPerFrame);
    ok_ = g_ready && g_info.timestampBits > 0;
    if (!ok_) return false;
    for (Slot& s : slots_) {
        g.GenQueries(marks_, s.queries);
        s.pending = false;
    }
    return true;
}

void GpuTimer::shutdown()
{
    if (!ok_) return;
    for (Slot& s : slots_) g.DeleteQueries(marks_, s.queries);
    ok_ = false;
}

void GpuTimer::retire(Slot& slot)
{
    if (!slot.pending) return;
    GLuint64 t[kMaxMarks] = {};
    for (int i = 0; i < marks_; i++) g.GetQueryObjectui64v(slot.queries[i], GL_QUERY_RESULT, &t[i]);
    Result r;
    r.frame = slot.frame;
    for (int i = 0; i + 1 < marks_; i++) r.intervalMs[i] = static_cast<double>(t[i + 1] - t[i]) * 1e-6;
    r.totalMs = static_cast<double>(t[marks_ - 1] - t[0]) * 1e-6;
    results_.push_back(r);
    slot.pending = false;
}

void GpuTimer::beginFrame(uint64_t frame)
{
    if (!ok_) return;
    current_ = static_cast<int>(frame % kRing);
    Slot& slot = slots_[current_];
    retire(slot);  // kRing frames old: normally complete, so this does not stall
    slot.frame = frame;
}

void GpuTimer::mark(int index)
{
    if (!ok_ || current_ < 0 || index < 0 || index >= marks_) return;
    g.QueryCounter(slots_[current_].queries[index], GL_TIMESTAMP);
}

void GpuTimer::endFrame()
{
    if (!ok_ || current_ < 0) return;
    slots_[current_].pending = true;
    current_ = -1;
}

void GpuTimer::flush()
{
    if (!ok_) return;
    // Retire in frame order so results stay sorted.
    for (;;) {
        Slot* oldest = nullptr;
        for (Slot& s : slots_)
            if (s.pending && (!oldest || s.frame < oldest->frame)) oldest = &s;
        if (!oldest) break;
        retire(*oldest);
    }
}

} // namespace r1::gl
