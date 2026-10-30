#version 330 core
// Puffy smoke/fire: a disc shaded as a sphere (cartoon puff), premultiplied alpha.
in vec2 vCorner;
in vec4 vColor;
in float vEmissive;
in vec3 vWorldPos;

uniform vec3 camRight;
uniform vec3 camUp;
uniform vec3 camForward;
uniform vec3 sunDir;
uniform vec3 sunColor;
uniform vec3 skyColor;
uniform vec3 groundColor;
uniform vec3 fogColor;
uniform vec2 fogRange;
uniform vec3 cameraPos;

out vec4 finalColor;

void main()
{
    float r2 = dot(vCorner, vCorner);
    if (r2 > 1.0) discard;
    vec3 n = normalize(camRight * vCorner.x + camUp * vCorner.y - camForward * sqrt(1.0 - r2));
    float sun = max(dot(n, -sunDir), 0.0);
    vec3 ambient = mix(groundColor, skyColor, n.y * 0.5 + 0.5);
    vec3 color = vColor.rgb * mix(ambient + sunColor * sun, vec3(1.5), vEmissive);
    color = mix(color, fogColor, smoothstep(fogRange.x, fogRange.y, length(vWorldPos - cameraPos)));
    float alpha = vColor.a * (1.0 - smoothstep(0.6, 1.0, sqrt(r2)));
    finalColor = vec4(color * alpha, alpha);
}
