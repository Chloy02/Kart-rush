#version 330 core
in vec2 v;
out vec4 o;
void main() { o = vec4(v, 0.0, 1.0) * gl_ModelViewMatrix; }
