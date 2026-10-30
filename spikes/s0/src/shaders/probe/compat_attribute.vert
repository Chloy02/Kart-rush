#version 330 core
attribute vec3 p;
void main() { gl_Position = vec4(p, 1.0); }
