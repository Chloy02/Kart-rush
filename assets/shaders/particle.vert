// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#version 330 core
// The billboard batch (D17): particles, Stinger tracers and shield rings, built on the CPU in world space
// (render/Particles.hpp) and drawn from Gl.cpp's stream buffer, so all this does is project.
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aCorner; // -1 to 1 across a quad
layout(location = 2) in vec4 aColor;  // alpha: how emissive

uniform mat4 viewProj;

out vec3 vWorldPos;
out vec2 vCorner;
out vec4 vColor;

void main()
{
    vWorldPos = aPosition;
    vCorner = aCorner;
    vColor = aColor;
    gl_Position = viewProj * vec4(aPosition, 1.0);
}
