#version 330 core
// Lambert sun + hemisphere ambient + PCF shadow + distance fog on vertex colours.
in vec3 vWorldPos;
in vec3 vNormal;
in vec4 vColor;
in vec4 vShadowPos;

uniform sampler2DShadow shadowMap;  // depth-compare sampler: GL_LINEAR gives 2x2 PCF per tap
uniform vec4 colDiffuse;            // raylib material tint (white for instanced draws)
uniform vec3 sunDir;                // direction the light travels
uniform vec3 sunColor;
uniform vec3 skyColor;
uniform vec3 groundColor;
uniform vec3 fogColor;
uniform vec2 fogRange;              // start, end in metres
uniform vec3 cameraPos;
uniform float emissive;
uniform float shadowTexel;          // 1 / shadow map size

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
    // Sample unconditionally (uniform control flow), then ignore beyond the far plane.
    float shadow = mix(sampleShadow(p), 1.0, step(1.0, p.z));
    float sun = max(dot(n, -sunDir), 0.0);
    vec3 albedo = vColor.rgb * colDiffuse.rgb;
    vec3 ambient = mix(groundColor, skyColor, n.y * 0.5 + 0.5);
    vec3 color = albedo * (ambient + sunColor * (sun * shadow)) + albedo * emissive;
    float fog = smoothstep(fogRange.x, fogRange.y, length(vWorldPos - cameraPos));
    finalColor = vec4(mix(color, fogColor, fog), 1.0);
}
