// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#version 330 core
// FXAA (Lottes' compact PC variant) on the scene texture. The same pass does the bilinear upscale when the scene is
// drawn below the window's size.
in vec2 fragTexCoord;
in vec4 fragColor;

uniform sampler2D texture0;
uniform vec2 rcpFrame; // 1 / the scene texture's size

out vec4 finalColor;

const float kReduceMin = 1.0 / 128.0;
const float kReduceMul = 1.0 / 8.0;
const float kSpanMax = 8.0;

float luma(vec3 c)
{
    return dot(c, vec3(0.299, 0.587, 0.114));
}

void main()
{
    vec2 uv = fragTexCoord;
    vec3 rgbNW = texture(texture0, uv + vec2(-1.0, -1.0) * rcpFrame).rgb;
    vec3 rgbNE = texture(texture0, uv + vec2(1.0, -1.0) * rcpFrame).rgb;
    vec3 rgbSW = texture(texture0, uv + vec2(-1.0, 1.0) * rcpFrame).rgb;
    vec3 rgbSE = texture(texture0, uv + vec2(1.0, 1.0) * rcpFrame).rgb;
    vec3 rgbM = texture(texture0, uv).rgb;
    float lNW = luma(rgbNW);
    float lNE = luma(rgbNE);
    float lSW = luma(rgbSW);
    float lSE = luma(rgbSE);
    float lM = luma(rgbM);
    float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
    float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));

    vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));
    float reduce = max((lNW + lNE + lSW + lSE) * (0.25 * kReduceMul), kReduceMin);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * rcpDirMin, vec2(-kSpanMax), vec2(kSpanMax)) * rcpFrame;

    vec3 rgbA = 0.5 * (texture(texture0, uv + dir * (1.0 / 3.0 - 0.5)).rgb +
                       texture(texture0, uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    vec3 rgbB = rgbA * 0.5 + 0.25 * (texture(texture0, uv - dir * 0.5).rgb +
                                     texture(texture0, uv + dir * 0.5).rgb);
    float lB = luma(rgbB);
    vec3 color = (lB < lMin || lB > lMax) ? rgbA : rgbB;
    finalColor = vec4(color, 1.0) * fragColor;
}
