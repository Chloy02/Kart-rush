#version 330 core
// Instanced shadow casters (same instance layout as lit_inst.vert).
layout(location = 0) in vec3 aPosition;
layout(location = 3) in vec4 iPosScale;
layout(location = 4) in vec4 iRotation;

uniform mat4 viewProj;  // the light's view-projection

vec3 rotate(vec4 q, vec3 v)
{
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

void main()
{
    vec3 world = iPosScale.xyz + rotate(iRotation, aPosition * iPosScale.w);
    gl_Position = viewProj * vec4(world, 1.0);
}
