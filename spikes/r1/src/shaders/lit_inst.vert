#version 330 core
// Instanced props through our own VAO (Gl.cpp), so locations are explicit.
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec4 iPosScale;  // xyz position, w uniform scale
layout(location = 4) in vec4 iRotation;  // unit quaternion (xyz, w)
layout(location = 5) in vec4 iTint;      // multiplied into the vertex colour

uniform mat4 viewProj;
uniform mat4 lightVP;
uniform float shadowNormalOffset;

out vec3 vWorldPos;
out vec3 vNormal;
out vec4 vColor;
out vec4 vShadowPos;

vec3 rotate(vec4 q, vec3 v)
{
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

void main()
{
    vec3 world = iPosScale.xyz + rotate(iRotation, aPosition * iPosScale.w);
    vec3 n = normalize(rotate(iRotation, aNormal));
    vWorldPos = world;
    vNormal = n;
    vColor = aColor * iTint;
    vShadowPos = lightVP * vec4(world + n * shadowNormalOffset, 1.0);
    gl_Position = viewProj * vec4(world, 1.0);
}
