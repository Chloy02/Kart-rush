// Recast/Detour check: build a single-tile navmesh from the terrain triangles, load it
// into Detour and run findNearestPoly + findPath.
#include "s0.hpp"

#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <Recast.h>

#include <cstdio>

namespace s0 {

namespace {

// Centre of polygon p of a Recast poly mesh, in world units.
void polyCentre(const rcPolyMesh& pm, int p, float out[3]) {
    const unsigned short* poly = &pm.polys[p * 2 * pm.nvp];
    float sum[3] = {0, 0, 0};
    int count = 0;
    for (int k = 0; k < pm.nvp && poly[k] != RC_MESH_NULL_IDX; ++k, ++count) {
        const unsigned short* v = &pm.verts[poly[k] * 3];
        sum[0] += pm.bmin[0] + float(v[0]) * pm.cs;
        sum[1] += pm.bmin[1] + float(v[1]) * pm.ch;
        sum[2] += pm.bmin[2] + float(v[2]) * pm.cs;
    }
    for (int a = 0; a < 3; ++a) out[a] = sum[a] / float(count);
}

}  // namespace

int runNavCheck(const TriMesh& mesh) {
    rcContext ctx(false);
    rcConfig cfg{};
    cfg.cs = 0.3f;
    cfg.ch = 0.2f;
    cfg.walkableSlopeAngle = 45.0f;
    cfg.walkableHeight = 10;  // 2.0 m
    cfg.walkableClimb = 4;    // 0.8 m
    cfg.walkableRadius = 2;   // 0.6 m
    cfg.maxEdgeLen = 40;
    cfg.maxSimplificationError = 1.3f;
    cfg.minRegionArea = 64;
    cfg.mergeRegionArea = 400;
    cfg.maxVertsPerPoly = 6;
    cfg.detailSampleDist = 1.8f;
    cfg.detailSampleMaxError = 0.2f;

    const float* verts = mesh.verts.data();
    const int nverts = mesh.vertexCount();
    const int* tris = mesh.tris.data();
    const int ntris = mesh.triangleCount();
    rcCalcBounds(verts, nverts, cfg.bmin, cfg.bmax);
    rcCalcGridSize(cfg.bmin, cfg.bmax, cfg.cs, &cfg.width, &cfg.height);

    rcHeightfield* hf = rcAllocHeightfield();
    rcCompactHeightfield* chf = rcAllocCompactHeightfield();
    rcContourSet* cset = rcAllocContourSet();
    rcPolyMesh* pm = rcAllocPolyMesh();
    rcPolyMeshDetail* dm = rcAllocPolyMeshDetail();
    std::vector<unsigned char> areas(size_t(ntris), 0);

    const char* failed = nullptr;
    if (!rcCreateHeightfield(&ctx, *hf, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch))
        failed = "rcCreateHeightfield";
    if (!failed) {
        rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, verts, nverts, tris, ntris, areas.data());
        if (!rcRasterizeTriangles(&ctx, verts, nverts, tris, areas.data(), ntris, *hf, cfg.walkableClimb))
            failed = "rcRasterizeTriangles";
    }
    if (!failed) {
        rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *hf);
        rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *hf);
        rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *hf);
        if (!rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *hf, *chf))
            failed = "rcBuildCompactHeightfield";
    }
    if (!failed && !rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf)) failed = "rcErodeWalkableArea";
    if (!failed && !rcBuildDistanceField(&ctx, *chf)) failed = "rcBuildDistanceField";
    if (!failed && !rcBuildRegions(&ctx, *chf, 0, cfg.minRegionArea, cfg.mergeRegionArea)) failed = "rcBuildRegions";
    if (!failed && !rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset))
        failed = "rcBuildContours";
    if (!failed && !rcBuildPolyMesh(&ctx, *cset, cfg.maxVertsPerPoly, *pm)) failed = "rcBuildPolyMesh";
    if (!failed && !rcBuildPolyMeshDetail(&ctx, *pm, *chf, cfg.detailSampleDist, cfg.detailSampleMaxError, *dm))
        failed = "rcBuildPolyMeshDetail";
    if (!failed && pm->npolys == 0) failed = "zero polygons";

    int result = 0;
    if (failed) {
        std::printf("nav: FAIL %s\n", failed);
        result = 1;
    } else {
        // Recast output is integer voxel data: hash it to compare platforms.
        Fnv1a64 h;
        h.bytes(pm->verts, size_t(pm->nverts) * 3 * sizeof(unsigned short));
        h.bytes(pm->polys, size_t(pm->npolys) * 2 * size_t(pm->nvp) * sizeof(unsigned short));
        std::printf("nav: grid=%dx%d walkable_tris=%d polys=%d verts=%d detail_tris=%d polymesh_hash=0x%016llx\n",
                    cfg.width, cfg.height, [&] { int w = 0; for (unsigned char a : areas) w += a ? 1 : 0; return w; }(),
                    pm->npolys, pm->nverts, dm->ntris, (unsigned long long)h.h);

        for (int i = 0; i < pm->npolys; ++i) pm->flags[i] = (pm->areas[i] == RC_WALKABLE_AREA) ? 1 : 0;
        dtNavMeshCreateParams params{};
        params.verts = pm->verts;
        params.vertCount = pm->nverts;
        params.polys = pm->polys;
        params.polyAreas = pm->areas;
        params.polyFlags = pm->flags;
        params.polyCount = pm->npolys;
        params.nvp = pm->nvp;
        params.detailMeshes = dm->meshes;
        params.detailVerts = dm->verts;
        params.detailVertsCount = dm->nverts;
        params.detailTris = dm->tris;
        params.detailTriCount = dm->ntris;
        params.walkableHeight = 2.0f;
        params.walkableRadius = 0.6f;
        params.walkableClimb = 0.8f;
        rcVcopy(params.bmin, pm->bmin);
        rcVcopy(params.bmax, pm->bmax);
        params.cs = cfg.cs;
        params.ch = cfg.ch;
        params.buildBvTree = true;

        unsigned char* data = nullptr;
        int dataSize = 0;
        dtNavMesh* nav = dtAllocNavMesh();
        dtNavMeshQuery* q = dtAllocNavMeshQuery();
        if (!dtCreateNavMeshData(&params, &data, &dataSize)) {
            std::printf("nav: FAIL dtCreateNavMeshData\n");
            result = 1;
        } else if (dtStatusFailed(nav->init(data, dataSize, DT_TILE_FREE_DATA))) {
            dtFree(data);
            std::printf("nav: FAIL dtNavMesh::init\n");
            result = 1;
        } else if (dtStatusFailed(q->init(nav, 2048))) {
            std::printf("nav: FAIL dtNavMeshQuery::init\n");
            result = 1;
        } else {
            dtQueryFilter filter;
            filter.setIncludeFlags(1);
            const float ext[3] = {2.0f, 4.0f, 2.0f};
            float a[3], b[3], pa[3], pb[3];
            polyCentre(*pm, 0, a);
            polyCentre(*pm, pm->npolys - 1, b);
            dtPolyRef ra = 0, rb = 0;
            q->findNearestPoly(a, ext, &filter, &ra, pa);
            q->findNearestPoly(b, ext, &filter, &rb, pb);
            dtPolyRef path[512];
            int npath = 0;
            const dtStatus st = (ra && rb) ? q->findPath(ra, rb, pa, pb, &filter, path, &npath, 512) : DT_FAILURE;
            std::printf("nav: navmesh_bytes=%d findNearestPoly=%s findPath=%s%s path_polys=%d\n", dataSize,
                        (ra && rb) ? "ok" : "FAIL", dtStatusSucceed(st) ? "ok" : "FAIL",
                        dtStatusDetail(st, DT_PARTIAL_RESULT) ? "(partial)" : "", npath);
            if (!ra || !rb || dtStatusFailed(st) || npath == 0) result = 1;
        }
        dtFreeNavMeshQuery(q);
        dtFreeNavMesh(nav);
    }
    rcFreePolyMeshDetail(dm);
    rcFreePolyMesh(pm);
    rcFreeContourSet(cset);
    rcFreeCompactHeightfield(chf);
    rcFreeHeightField(hf);
    return result;
}

}  // namespace s0
