#include "Karts.hpp"

#include "Arena.hpp"
#include "Geometry.hpp"
#include "Palette.hpp"

#include <raymath.h>

#include <algorithm>
#include <cmath>

namespace r1 {

namespace {

// Local kart frame: +Z forward, +Y up, +X left; wheels touch y = 0.
constexpr Vector3 kExhaustLocal[2] = {{0.2f, 0.7f, -1.36f}, {-0.2f, 0.7f, -1.36f}};

Matrix T(float x, float y, float z) { return MatrixTranslate(x, y, z); }
Matrix S(float s) { return MatrixScale(s, s, s); }
Matrix S3(float x, float y, float z) { return MatrixScale(x, y, z); }
Matrix mul(const Matrix& a, const Matrix& b) { return MatrixMultiply(a, b); }  // a first, then b

void buildDriver(MeshBuilder& b, int animal, Color fur, Color suit)
{
    const Color light = mixColor(fur, pal::kWhite, 0.55f);
    const Color ink = pal::kInk;
    // Body, head, muzzle, nose.
    b.sphere(mul(S3(0.3f, 0.33f, 0.26f), T(0.0f, 0.98f, -0.2f)), 10, 8, suit);
    b.sphere(mul(S(0.34f), T(0.0f, 1.52f, -0.12f)), 14, 10, fur);
    if (animal == 7) {  // duck: flat beak instead of a muzzle
        b.bevelBox(T(0.0f, 1.44f, 0.25f), {0.17f, 0.05f, 0.14f}, 0.03f, pal::kOrange, pal::kOrange);
    } else if (animal == 6) {  // pig: snout disc
        b.prism(mul(MatrixRotateX(PI * 0.5f), T(0.0f, 1.46f, 0.18f)), 10, 0.12f, 0.12f, 0.12f, light, shade(light, 0.85f), false, true);
    } else {
        b.sphere(mul(S3(0.16f, 0.12f, 0.1f), T(0.0f, 1.45f, 0.19f)), 10, 6, light);
        b.sphere(mul(S(0.05f), T(0.0f, 1.5f, 0.29f)), 6, 4, ink);
    }
    // Eyes (frogs keep theirs on top of the head).
    const float eyeY = animal == 3 ? 1.83f : 1.6f, eyeZ = animal == 3 ? 0.02f : 0.2f;
    for (float sx : {-1.0f, 1.0f}) {
        if (animal == 3) b.sphere(mul(S(0.13f), T(sx * 0.17f, 1.76f, 0.0f)), 10, 6, fur);
        if (animal == 5) b.sphere(mul(S3(0.1f, 0.12f, 0.05f), T(sx * 0.12f, 1.59f, 0.21f)), 8, 6, ink);  // panda patches
        b.sphere(mul(S(0.075f), T(sx * 0.12f, eyeY, eyeZ + (animal == 3 ? 0.08f : 0.0f))), 8, 6, pal::kWhite);
        b.sphere(mul(S(0.04f), T(sx * 0.12f, eyeY + 0.005f, eyeZ + (animal == 3 ? 0.14f : 0.065f))), 6, 4, ink);
    }
    // Ears.
    for (float sx : {-1.0f, 1.0f}) {
        switch (animal) {
        case 0:  // bear
        case 5:  // panda
            b.sphere(mul(S3(0.12f, 0.12f, 0.07f), T(sx * 0.25f, 1.8f, -0.15f)), 8, 6, animal == 5 ? ink : fur);
            break;
        case 1:  // bunny
            b.sphere(mul(mul(S3(0.07f, 0.3f, 0.05f), MatrixRotateZ(sx * -0.2f)), T(sx * 0.13f, 2.0f, -0.18f)), 8, 6, fur);
            break;
        case 2:  // cat
        case 4:  // fox
        case 6:  // pig
            b.prism(mul(MatrixRotateZ(sx * -0.35f), T(sx * 0.2f, 1.74f, -0.12f)), 5, animal == 4 ? 0.14f : 0.11f, 0.0f,
                    animal == 4 ? 0.32f : 0.24f, animal == 4 ? shade(fur, 0.8f) : fur, fur, true, false);
            break;
        default:
            break;
        }
    }
    // Arms reaching to the wheel, with gloves.
    for (float sx : {-1.0f, 1.0f}) {
        const Vector3 shoulder = {sx * 0.27f, 1.12f, -0.16f}, hand = {sx * 0.17f, 0.97f, 0.27f};
        b.prism(alongSegment(shoulder, hand, 0.07f), 6, 1.0f, 1.0f, 1.0f, suit, suit, false, false);
        b.sphere(mul(S(0.08f), T(hand.x, hand.y, hand.z)), 6, 4, pal::kWhite);
    }
}

void buildKart(MeshBuilder& b, int index)
{
    const Color body = pal::kCandy[index % 8];
    const Color accent = pal::kCandy[(index + 3) % 8];
    const Color dark = pal::kInk, chrome = {214, 220, 232, 255}, tyre = {58, 54, 70, 255};
    const Color furs[8] = {{170, 110, 70, 255}, {245, 240, 236, 255}, {255, 176, 90, 255}, {110, 210, 90, 255},
                           {255, 130, 50, 255}, {248, 248, 248, 255}, {255, 176, 196, 255}, {255, 236, 120, 255}};

    // Chassis.
    b.bevelBox(T(0.0f, 0.42f, 0.0f), {0.56f, 0.16f, 1.0f}, 0.07f, body, shade(body, 1.05f));
    b.bevelBox(T(0.0f, 0.4f, 1.12f), {0.42f, 0.13f, 0.22f}, 0.06f, body, accent);
    for (float sx : {-1.0f, 1.0f})
        b.bevelBox(T(sx * 0.66f, 0.42f, 0.05f), {0.13f, 0.13f, 0.55f}, 0.05f, accent, shade(accent, 1.08f));
    for (float z : {1.36f, -1.2f})
        b.prism(mul(MatrixRotateZ(-PI * 0.5f), T(-0.7f, 0.3f, z)), 10, 0.09f, 0.09f, 1.4f, chrome, chrome, true, true);
    // Engine, exhausts, spoiler.
    b.bevelBox(T(0.0f, 0.66f, -0.82f), {0.34f, 0.16f, 0.22f}, 0.05f, shade(dark, 1.6f), shade(dark, 1.9f));
    for (const Vector3& e : kExhaustLocal)
        b.prism(alongSegment({e.x, e.y, -1.0f}, e, 0.07f), 8, 1.0f, 1.15f, 1.0f, chrome, dark, false, true);
    for (float sx : {-1.0f, 1.0f}) b.box(mul(S3(0.04f, 0.18f, 0.06f), T(sx * 0.35f, 0.92f, -1.02f)), dark, dark);
    b.bevelBox(T(0.0f, 1.12f, -1.05f), {0.72f, 0.045f, 0.17f}, 0.03f, accent, shade(accent, 1.1f));
    // Seat.
    b.bevelBox(T(0.0f, 0.82f, -0.42f), {0.3f, 0.26f, 0.08f}, 0.05f, dark, dark);
    b.bevelBox(T(0.0f, 0.62f, -0.25f), {0.3f, 0.06f, 0.22f}, 0.04f, dark, dark);
    // Steering column and wheel, tilted toward the driver.
    const Matrix tilt = MatrixRotateX(-0.75f);
    b.prism(mul(tilt, T(0.0f, 0.6f, 0.6f)), 6, 0.035f, 0.035f, 0.42f, dark, dark, false, true);
    b.torus(mul(tilt, T(0.0f, 0.9f, 0.33f)), 12, 6, 0.19f, 0.035f, dark);
    // Wheels: chunky tyres (torus) with hubs.
    for (float sx : {-1.0f, 1.0f})
        for (float z : {0.82f, -0.8f}) {
            const float r = z > 0.0f ? 0.36f : 0.4f;
            const Matrix axle = mul(MatrixRotateZ(PI * 0.5f), T(sx * 0.8f, r, z));
            b.torus(axle, 14, 8, r - 0.12f, 0.12f, tyre);
            b.prism(mul(MatrixRotateZ(PI * 0.5f), T(sx * 0.8f + 0.13f, r, z)), 10, 0.17f, 0.17f, 0.26f, chrome, accent, true, true);
        }
    buildDriver(b, index % 8, furs[index % 8], accent);
}

} // namespace

void KartSet::build(const Arena& arena)
{
    unload();
    const float speeds[8] = {13.0f, 12.0f, 9.5f, 8.5f, 7.5f, 6.5f, 6.5f, 14.0f};
    for (int i = 0; i < 8; i++) {
        MeshBuilder b;
        buildKart(b, i);
        Kart k;
        const std::vector<Mesh> meshes = uploadChunked(b);  // a kart is far below 65,536 vertices
        k.mesh = meshes.front();
        for (size_t m = 1; m < meshes.size(); m++) UnloadMesh(meshes[m]);
        k.lane = i % static_cast<int>(arena.lanes().size());
        k.speed = speeds[i];
        k.offset = static_cast<float>(i) * 17.0f;
        karts.push_back(k);
    }
    update(arena, 0.0f);
}

void KartSet::update(const Arena& arena, float time)
{
    for (Kart& k : karts) {
        const LoopPath& lane = arena.lanes()[static_cast<size_t>(k.lane)];
        const float s = k.offset + k.speed * time;
        const Vector2 p = lane.at(s), ahead = lane.at(s + 0.6f), behind = lane.at(s - 0.6f);
        Vector2 dir = {ahead.x - behind.x, ahead.y - behind.y};
        const float len = std::max(1e-4f, std::hypot(dir.x, dir.y));
        dir = {dir.x / len, dir.y / len};
        const Vector2 left = {dir.y, -dir.x};
        auto ground = [&](float x, float z) { return Vector3{x, arena.driveHeight(x, z), z}; };
        // Pitch and roll from the four wheel contacts.
        const Vector3 front = ground(p.x + dir.x * 0.8f, p.y + dir.y * 0.8f);
        const Vector3 back = ground(p.x - dir.x * 0.8f, p.y - dir.y * 0.8f);
        const Vector3 l = ground(p.x + left.x * 0.8f, p.y + left.y * 0.8f);
        const Vector3 r = ground(p.x - left.x * 0.8f, p.y - left.y * 0.8f);
        const Vector3 fwd = Vector3Normalize(Vector3Subtract(front, back));
        const Vector3 side = Vector3Normalize(Vector3Subtract(l, r));
        const Vector3 up = Vector3Normalize(Vector3CrossProduct(fwd, side));
        const Vector3 lft = Vector3Normalize(Vector3CrossProduct(up, fwd));
        const float y = std::max(0.5f * (front.y + back.y), 0.5f * (l.y + r.y));
        k.position = {p.x, y, p.y};
        k.forward = fwd;
        Matrix m = MatrixIdentity();
        m.m0 = lft.x; m.m1 = lft.y; m.m2 = lft.z;
        m.m4 = up.x; m.m5 = up.y; m.m6 = up.z;
        m.m8 = fwd.x; m.m9 = fwd.y; m.m10 = fwd.z;
        m.m12 = k.position.x; m.m13 = k.position.y; m.m14 = k.position.z;
        k.transform = m;
        for (int e = 0; e < 2; e++) k.exhaust[e] = Vector3Transform(kExhaustLocal[e], m);
        k.wheelsRear[0] = Vector3Transform({0.8f, 0.05f, -0.8f}, m);
        k.wheelsRear[1] = Vector3Transform({-0.8f, 0.05f, -0.8f}, m);
    }
}

void KartSet::unload()
{
    for (Kart& k : karts) UnloadMesh(k.mesh);
    karts.clear();
}

int KartSet::triangleCount() const
{
    int n = 0;
    for (const Kart& k : karts) n += k.mesh.triangleCount;
    return n;
}

int KartSet::minTriangles() const
{
    int n = 1 << 30;
    for (const Kart& k : karts) n = std::min(n, k.mesh.triangleCount);
    return karts.empty() ? 0 : n;
}

int KartSet::maxTriangles() const
{
    int n = 0;
    for (const Kart& k : karts) n = std::max(n, k.mesh.triangleCount);
    return n;
}

} // namespace r1
