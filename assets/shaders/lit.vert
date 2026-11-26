// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#version 330 core
// Arena chunks and karts, drawn through raylib's DrawMesh, which binds these attribute names to its fixed locations and
// fills mvp, matModel and matNormal.
in vec3 vertexPosition;
in vec3 vertexNormal;
in vec4 vertexColor;

uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;
uniform mat4 lightVP;
uniform float shadowNormalOffset; // metres along the normal, about 1.5 shadow texels

out vec3 vWorldPos;
out vec3 vNormal;
out vec4 vColor;
out vec4 vShadowPos;

void main()
{
    vec4 world = matModel * vec4(vertexPosition, 1.0);
    vec3 n = normalize(mat3(matNormal) * vertexNormal);
    vWorldPos = world.xyz;
    vNormal = n;
    vColor = vertexColor;
    // The normal offset keeps lit faces from shadowing themselves (acne).
    vShadowPos = lightVP * vec4(world.xyz + n * shadowNormalOffset, 1.0);
    gl_Position = mvp * vec4(vertexPosition, 1.0);
}
