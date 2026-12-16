// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#version 330 core
// Props (M6 D9), with lit.frag: one instanced draw per kind. The mesh's attributes sit at raylib's locations, bound by
// name; Gl.cpp adds each instance's ground point and scale, and its yaw's sine and cosine, at 6 and 7 (divisor 1).
in vec3 vertexPosition;
in vec3 vertexNormal;
in vec4 vertexColor;
layout(location = 6) in vec4 instancePosScale;
layout(location = 7) in vec2 instanceSinCos;

uniform mat4 viewProj;
uniform mat4 lightVP;
uniform float shadowNormalOffset; // metres along the normal, about 1.5 shadow texels

out vec3 vWorldPos;
out vec3 vNormal;
out vec4 vColor;
out vec4 vShadowPos;

// About +Y by the yaw: +Z turns to (sin, 0, cos), as a kart's forward does.
vec3 turn(vec3 v)
{
    float s = instanceSinCos.x, c = instanceSinCos.y;
    return vec3(c * v.x + s * v.z, v.y, c * v.z - s * v.x);
}

void main()
{
    vec3 world = instancePosScale.xyz + turn(vertexPosition * instancePosScale.w);
    vec3 n = normalize(turn(vertexNormal)); // the scale is uniform, so the normal only turns
    vWorldPos = world;
    vNormal = n;
    vColor = vertexColor;
    vShadowPos = lightVP * vec4(world + n * shadowNormalOffset, 1.0);
    gl_Position = viewProj * vec4(world, 1.0);
}
