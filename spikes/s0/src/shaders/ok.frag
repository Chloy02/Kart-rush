#version 330 core
in vec3 vNormal;
uniform sampler2D uTex;
out vec4 fragColor;
void main() { fragColor = texture(uTex, vNormal.xy) * vec4(normalize(vNormal) * 0.5 + 0.5, 1.0); }
