#version 330 core
// Camera-facing billboards, one instance per particle (Gl.cpp VAO).
layout(location = 0) in vec2 aCorner;     // quad corner in [-1, 1]
layout(location = 3) in vec4 iPosSize;    // world centre, radius
layout(location = 4) in vec4 iColor;
layout(location = 5) in float iEmissive;

uniform mat4 viewProj;
uniform vec3 camRight;
uniform vec3 camUp;

out vec2 vCorner;
out vec4 vColor;
out float vEmissive;
out vec3 vWorldPos;

void main()
{
    vec3 world = iPosSize.xyz + (camRight * aCorner.x + camUp * aCorner.y) * iPosSize.w;
    vCorner = aCorner;
    vColor = iColor;
    vEmissive = iEmissive;
    vWorldPos = world;
    gl_Position = viewProj * vec4(world, 1.0);
}
