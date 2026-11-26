// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#version 330 core
// Lambert sunlight, a hemisphere ambient term, a 4-tap PCF shadow and distance fog, on the vertex colours.
in vec3 vWorldPos;
in vec3 vNormal;
in vec4 vColor;
in vec4 vShadowPos;

uniform sampler2DShadow shadowMap; // texture unit 8; linear filtering makes each tap a 2x2 PCF
uniform vec3 sunDir;               // the way the light travels
uniform vec3 sunColor;
uniform vec3 skyColor;
uniform vec3 groundColor;
uniform vec3 fogColor;
uniform vec2 fogRange; // start and end, in metres from the camera
uniform vec3 cameraPos;
uniform float shadowTexel; // 1 / the shadow map's size

out vec4 finalColor;

float sampleShadow(vec3 p)
{
    float o = 0.75 * shadowTexel;
    float s = texture(shadowMap, vec3(p.xy + vec2(-o, -o), p.z));
    s += texture(shadowMap, vec3(p.xy + vec2(o, -o), p.z));
    s += texture(shadowMap, vec3(p.xy + vec2(-o, o), p.z));
    s += texture(shadowMap, vec3(p.xy + vec2(o, o), p.z));
    return s * 0.25;
}

void main()
{
    vec3 n = normalize(vNormal);
    vec3 p = vShadowPos.xyz / vShadowPos.w * 0.5 + 0.5;
    // Sampled unconditionally (uniform control flow), then ignored beyond the far plane. Beyond the box's sides the
    // sampler's border, depth 1.0, leaves everything lit.
    float shadow = mix(sampleShadow(p), 1.0, step(1.0, p.z));
    float sun = max(dot(n, -sunDir), 0.0);
    vec3 albedo = vColor.rgb;
    vec3 ambient = mix(groundColor, skyColor, n.y * 0.5 + 0.5);
    vec3 color = albedo * (ambient + sunColor * (sun * shadow));
    float fog = smoothstep(fogRange.x, fogRange.y, length(vWorldPos - cameraPos));
    finalColor = vec4(mix(color, fogColor, fog), 1.0);
}
