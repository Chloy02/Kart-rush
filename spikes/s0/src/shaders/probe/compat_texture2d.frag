#version 330 core
uniform sampler2D t;
out vec4 o;
void main() { o = texture2D(t, vec2(0.5)); }
