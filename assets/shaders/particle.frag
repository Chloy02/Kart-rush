// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#version 330 core
// A round, opaque puff (no transparency pass): the quad outside the unit disc is cut away, and the rest is shaded as a
// ball facing the camera, under lit.frag's sun, sky and fog. Emissive ones glow instead.
in vec3 vWorldPos;
in vec2 vCorner;
in vec4 vColor;

uniform vec3 camRight;
uniform vec3 camUp;
uniform vec3 camForward;
uniform vec3 sunDir; // the way the light travels
uniform vec3 sunColor;
uniform vec3 skyColor;
uniform vec3 groundColor;
uniform vec3 fogColor;
uniform vec2 fogRange; // start and end, in metres from the camera
uniform vec3 cameraPos;

out vec4 finalColor;

void main()
{
    float r2 = dot(vCorner, vCorner);
    if (r2 > 1.0) {
        discard;
    }
    vec3 n = normalize(camRight * vCorner.x + camUp * vCorner.y - camForward * sqrt(1.0 - r2));
    float sun = max(dot(n, -sunDir), 0.0);
    vec3 ambient = mix(groundColor, skyColor, n.y * 0.5 + 0.5);
    vec3 color = vColor.rgb * mix(ambient + sunColor * sun, vec3(1.5), vColor.a);
    float fog = smoothstep(fogRange.x, fogRange.y, length(vWorldPos - cameraPos));
    finalColor = vec4(mix(color, fogColor, fog), 1.0);
}
