#version 330 core
// Static arena chunks and karts, drawn through raylib's DrawMesh. raylib binds
// these attribute names to its fixed locations and fills mvp/matModel/matNormal.
in vec3 vertexPosition;
in vec3 vertexNormal;
in vec4 vertexColor;

uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;
uniform mat4 lightVP;
uniform float shadowNormalOffset;

out vec3 vWorldPos;
out vec3 vNormal;
out vec4 vColor;
out vec4 vShadowPos;

void main()
{
    vec4 world = matModel * vec4(vertexPosition, 1.0);
    vec3 n = normalize(mat3(matNormal) * vertexNormal);
    vWorldPos = world.xyz;
    vNormal = n;
    vColor = vertexColor;
    // Normal offset keeps lit faces from self-shadowing (acne).
    vShadowPos = lightVP * vec4(world.xyz + n * shadowNormalOffset, 1.0);
    gl_Position = mvp * vec4(vertexPosition, 1.0);
}
