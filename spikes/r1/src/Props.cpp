#include "Props.hpp"

#include "Arena.hpp"
#include "Palette.hpp"
#include "Rng.hpp"

#include <raymath.h>

#include <cmath>

namespace r1 {

namespace {

PropInstance make(Vector3 p, float scale, Quaternion q, Color tint)
{
    return {p.x, p.y, p.z, scale, q.x, q.y, q.z, q.w, tint.r, tint.g, tint.b, tint.a};
}

} // namespace

const char* PropSet::name(int kind)
{
    static const char* const kNames[kPropKinds] = {"rocks", "crates", "barrels", "item_boxes"};
    return kNames[kind];
}

void PropSet::build(const Arena& arena)
{
    for (MeshBuilder& m : meshes) m = {};
    for (auto& v : instances) v.clear();

    // Meshes (unit scale; instances scale them).
    meshes[kPropRock].rock(MatrixScale(1.0f, 0.72f, 1.0f), 4242, 0.24f, {205, 200, 214, 255}, {238, 236, 244, 255});

    MeshBuilder& crate = meshes[kPropCrate];
    crate.bevelBox(MatrixIdentity(), {0.5f, 0.5f, 0.5f}, 0.07f, pal::kWoodA, shade(pal::kWoodA, 1.06f));
    for (int side = 0; side < 4; side++) {  // diagonal braces on the four sides
        const float yaw = static_cast<float>(side) * PI * 0.5f;
        const Matrix brace = MatrixMultiply(MatrixMultiply(MatrixMultiply(MatrixScale(0.06f, 0.6f, 0.03f), MatrixRotateZ(PI * 0.25f)),
                                                           MatrixTranslate(0.0f, 0.0f, 0.51f)),
                                            MatrixRotateY(yaw));
        crate.box(brace, pal::kWoodB, pal::kWoodB, false);
    }

    MeshBuilder& barrel = meshes[kPropBarrel];
    const Color stave = {250, 250, 250, 255}, hoop = {120, 116, 136, 255};
    barrel.prism(MatrixIdentity(), 12, 0.36f, 0.43f, 0.5f, stave, stave, false, false);
    barrel.prism(MatrixTranslate(0.0f, 0.5f, 0.0f), 12, 0.43f, 0.36f, 0.5f, stave, shade(stave, 0.86f), false, true);
    for (float y : {0.18f, 0.74f})
        barrel.prism(MatrixTranslate(0.0f, y, 0.0f), 12, 0.425f, 0.425f, 0.07f, hoop, hoop, false, false);

    MeshBuilder& box = meshes[kPropItemBox];
    const Color shell = {232, 232, 236, 255};
    box.bevelBox(MatrixIdentity(), {0.45f, 0.45f, 0.45f}, 0.09f, shell, shell);
    box.box(MatrixScale(0.47f, 0.47f, 0.1f), pal::kWhite, pal::kWhite, false);
    box.box(MatrixScale(0.1f, 0.47f, 0.47f), pal::kWhite, pal::kWhite, false);

    // Instances from the arena's placements.
    Rng rng(1357);
    for (const PropSpot& s : arena.rocks) {
        const Quaternion q = QuaternionFromEuler(rng.range(-0.25f, 0.25f), s.yaw, rng.range(-0.25f, 0.25f));
        const Color tint = mixColor(pal::kStoneA, pal::kStoneB, rng.uniform());
        instances[kPropRock].push_back(make(s.pos, s.scale, q, tint));
    }
    for (const PropSpot& s : arena.crates) {
        const Color tint = shade(pal::kWhite, rng.range(0.85f, 1.0f));
        instances[kPropCrate].push_back(make(s.pos, s.scale, QuaternionFromEuler(0.0f, s.yaw, 0.0f), tint));
    }
    for (const PropSpot& s : arena.barrels) {
        const Color tint = pal::kCandy[rng.irange(0, 7)];
        instances[kPropBarrel].push_back(make(s.pos, s.scale, QuaternionFromEuler(0.0f, s.yaw, 0.0f), tint));
    }
    phase_.clear();
    itemBase_.clear();
    for (const PropSpot& s : arena.itemBoxes) {
        phase_.push_back(rng.range(0.0f, 2.0f * PI));
        itemBase_.push_back(s.pos);
        instances[kPropItemBox].push_back(make(s.pos, 1.0f, QuaternionIdentity(), pal::kPink));
    }
    update(0.0f);
}

void PropSet::update(float time)
{
    std::vector<PropInstance>& boxes = instances[kPropItemBox];
    for (size_t i = 0; i < boxes.size(); i++) {
        const float ph = phase_[i];
        const Vector3 base = itemBase_[i];
        const Vector3 p = {base.x, base.y + 0.16f * std::sin(time * 2.3f + ph), base.z};
        const Quaternion q = QuaternionFromEuler(0.35f * std::sin(time * 1.1f + ph), time * 1.7f + ph, 0.35f);
        const Color tint = ColorFromHSV(std::fmod(ph * 57.0f + time * 45.0f, 360.0f), 0.62f, 1.0f);
        boxes[i] = make(p, 1.0f, q, tint);
    }
}

int PropSet::count() const
{
    int n = 0;
    for (const auto& v : instances) n += static_cast<int>(v.size());
    return n;
}

int PropSet::triangleCount() const
{
    int n = 0;
    for (int k = 0; k < kPropKinds; k++) n += meshes[k].triangleCount() * static_cast<int>(instances[k].size());
    return n;
}

} // namespace r1
