#pragma once

#include "Geometry.hpp"
#include "Path.hpp"

#include <raylib.h>

#include <vector>

namespace r1 {

// Static geometry is merged per material: one shader, different parameters.
// (Not named "Material": raylib's C types live in the global namespace, and a
// same-named r1 type silently changed Renderer's layout by include order.)
enum MaterialId : int { kMatGround, kMatWater, kMatStone, kMatWood, kMatFoliage, kMatPaint, kMatLava, kMatCount };

struct MaterialInfo {
    const char* name;
    float emissive;    // self-illumination added to the lit colour
    bool castsShadow;  // ground and water only receive
};
const MaterialInfo& materialInfo(int material);

struct ArenaChunk {
    Mesh mesh;
    int material;
};

// Content definitions shared by the meshes and by driveHeight(), as the
// game's sim and render would share them (ADR-001 "content defined in code").
struct RampDef {
    Vector2 foot;      // ground end
    Vector2 top;       // high end (for humps: the far ground end)
    float halfWidth;
    float height;
    bool hump;         // up then down (a kicker with its landing)
};

struct PropSpot {
    Vector3 pos;
    float yaw;
    float scale;
};

class Arena {
public:
    static constexpr float kPlateau = 37.0f;  // superellipse radius where the beach starts
    static constexpr float kShore = 46.0f;    // where the beach slope ends (under water)
    static constexpr float kBeachDrop = 2.4f;
    static constexpr float kWaterLevel = -1.6f;  // shoreline lands near radius 42 (~85 m island)
    static constexpr float kPlatformTop = 3.5f;
    static constexpr float kPlatformHalf = 10.0f;

    void build();
    void unload();

    float terrainHeight(float x, float z) const;
    float driveHeight(float x, float z) const;  // terrain, ramps and the fort top

    const std::vector<ArenaChunk>& chunks() const { return chunks_; }
    const std::vector<LoopPath>& lanes() const { return lanes_; }
    BoundingBox casterBounds() const { return casterBounds_; }
    int triangleCount() const;
    int vertexCount() const;
    int maxMeshVertices() const;
    int chunkCount(int material) const;
    int materialTriangles(int material) const { return matTriangles_[material]; }

    // Instanced prop placements and particle emitters (not in the static meshes).
    std::vector<PropSpot> rocks, crates, barrels, itemBoxes;
    std::vector<Vector3> smokeVents;
    std::vector<Vector3> fireVents;

private:
    void defineContent();
    void buildTerrain(MeshBuilder& ground, MeshBuilder& water);
    void buildFort(MeshBuilder* m);
    void buildRamps(MeshBuilder* m);
    void buildPools(MeshBuilder* m);
    void buildPerimeter(MeshBuilder* m);
    void buildNature(MeshBuilder* m);
    void placeProps(MeshBuilder* m);
    float flatMask(float x, float z) const;
    bool blocked(float x, float z, float laneClearance) const;

    std::vector<RampDef> ramps_;
    std::vector<Vector2> pools_;
    std::vector<LoopPath> lanes_;
    std::vector<ArenaChunk> chunks_;
    BoundingBox casterBounds_{};
    int matTriangles_[kMatCount] = {};
};

} // namespace r1
