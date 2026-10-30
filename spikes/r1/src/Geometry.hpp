#pragma once

#include <raylib.h>

#include <cstdint>
#include <vector>

namespace r1 {

// Interleaved vertex as uploaded for instanced meshes (position, normal, RGBA8).
struct Vtx {
    Vector3 p;
    Vector3 n;
    Color c;
};
static_assert(sizeof(Vtx) == 28, "uploaded as-is");

// raylib's Mesh.indices are 16-bit, so no mesh may reach 65,536 vertices.
constexpr int kMaxMeshVertices = 65535;

// Low-poly geometry builder. Flat faces get their own vertices (faceted look);
// smooth shapes share vertices. Every primitive passes an "outward" direction
// and tri() fixes the winding to counter-clockwise from outside, because rlgl
// culls back faces and a wrong winding silently deletes faces.
class MeshBuilder {
public:
    std::vector<Vtx> verts;
    std::vector<uint32_t> idx;

    int triangleCount() const { return static_cast<int>(idx.size() / 3); }
    int vertexCount() const { return static_cast<int>(verts.size()); }

    void tri(Vector3 a, Vector3 b, Vector3 c, Color col, Vector3 outward);
    void quad(Vector3 a, Vector3 b, Vector3 c, Vector3 d, Color col, Vector3 outward);

    // Unit cube [-1,1]^3 transformed by m. `top` colours the +Y face.
    void box(const Matrix& m, Color side, Color top, bool skipBottom = true);
    // Box of half extents `half` with chamfered edges of size `bevel`, transformed by m.
    void bevelBox(const Matrix& m, Vector3 half, float bevel, Color side, Color top);
    // Frustum along +Y from y=0 (radius r0) to y=h (radius r1); r1 = 0 makes a cone.
    void prism(const Matrix& m, int segments, float r0, float r1, float h, Color side, Color cap,
               bool capBottom, bool capTop);
    // Wedge (ramp): footprint [-1,1] in X and Z, height 0 at z=-1 rising to 1 at z=+1.
    void wedge(const Matrix& m, Color side, Color top);
    // Smooth UV sphere of radius 1 transformed by m (soft shading for characters).
    void sphere(const Matrix& m, int segments, int rings, Color col);
    // Smooth torus around +Y (ring radius R, tube radius r) transformed by m.
    void torus(const Matrix& m, int major, int minor, float R, float r, Color col);
    // Faceted rock: jittered icosahedron subdivided once (80 faces), radius ~1.
    void rock(const Matrix& m, uint32_t seed, float jitter, Color a, Color b);
    // Appends another builder transformed by m.
    void append(const MeshBuilder& other, const Matrix& m);

private:
    uint32_t push(Vector3 p, Vector3 n, Color c);
};

// Transform helpers (raylib conventions: columns are axes).
Matrix trs(Vector3 t, float yaw, Vector3 scale);
Matrix trsq(Vector3 t, Quaternion q, Vector3 scale);
// Maps the unit prism (y in 0..1, radius 1) onto the segment a->b with radius r.
Matrix alongSegment(Vector3 a, Vector3 b, float r);

// Splits a builder into raylib meshes of at most kMaxMeshVertices vertices,
// keeping triangles whole, and uploads them (UploadMesh, static).
std::vector<Mesh> uploadChunked(const MeshBuilder& b);

// Flattens a small builder (< 65,536 vertices) for an instanced GPU mesh.
bool toInterleaved16(const MeshBuilder& b, std::vector<Vtx>& verts, std::vector<uint16_t>& idx);

// Candy palette helpers.
Color shade(Color c, float f);          // multiply RGB
Color mixColor(Color a, Color b, float t);

} // namespace r1
