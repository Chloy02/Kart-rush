// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#version 330 core
// Props in the shadow pass, with depth.frag: lit_instanced.vert's placement, and the light's viewProj.
in vec3 vertexPosition;
layout(location = 6) in vec4 instancePosScale;
layout(location = 7) in vec2 instanceSinCos;

uniform mat4 viewProj;

void main()
{
    float s = instanceSinCos.x, c = instanceSinCos.y;
    vec3 p = vertexPosition * instancePosScale.w;
    gl_Position = viewProj * vec4(instancePosScale.xyz + vec3(c * p.x + s * p.z, p.y, c * p.z - s * p.x), 1.0);
}
