// Exercises raylib's 3D path. Without --run it only proves the link (GenMeshCube,
// LoadModelFromMesh and UploadMesh are referenced behind a runtime condition).
#include "raylib.h"
#include "rlgl.h"

#include <cstdio>
#include <cstring>

int main(int argc, char** argv) {
    const bool run = argc > 1 && std::strcmp(argv[1], "--run") == 0;
    if (!run) {
        std::printf("s0_raylib3d: raylib %s link-only OK (pass --run to render)\n", RAYLIB_VERSION);
        return 0;
    }
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(320, 240, "s0_raylib3d");
    if (!IsWindowReady()) return 2;

    Mesh cube = GenMeshCube(1.0f, 1.0f, 1.0f);  // uploads internally
    Model model = LoadModelFromMesh(cube);

    Mesh tri = {0};
    tri.vertexCount = 3;
    tri.triangleCount = 1;
    tri.vertices = static_cast<float*>(MemAlloc(9 * sizeof(float)));
    const float v[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    std::memcpy(tri.vertices, v, sizeof(v));
    UploadMesh(&tri, false);

    Camera3D cam = {{3.0f, 3.0f, 3.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 45.0f, CAMERA_PERSPECTIVE};
    for (int i = 0; i < 3; ++i) {
        BeginDrawing();
        ClearBackground(RAYWHITE);
        BeginMode3D(cam);
        DrawModel(model, {0.0f, 0.0f, 0.0f}, 1.0f, RED);
        EndMode3D();
        EndDrawing();
    }
    Image shot = LoadImageFromScreen();
    const Color centre = GetImageColor(shot, shot.width / 2, shot.height / 2);
    std::printf("s0_raylib3d: rlgl GL version enum=%d, vao=%u, centre pixel=%u,%u,%u (expect red-ish)\n",
                rlGetVersion(), model.meshes[0].vaoId, centre.r, centre.g, centre.b);
    UnloadImage(shot);
    UnloadMesh(tri);
    UnloadModel(model);
    CloseWindow();
    return 0;
}
