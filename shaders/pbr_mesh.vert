#version 450 core

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aTexCoord;
layout(location = 3) in vec4 aTangent;

uniform mat4 uViewProj;
uniform mat4 uModel;
uniform mat3 uNormalMatrix;
uniform mat4 uLightViewProj;

out vec3 vWorldPos;
out vec3 vNormal;
out vec3 vTangent;
out vec3 vBitangent;
out vec2 vTexCoord;
out vec4 vLightSpacePos;

void main() {
    vec4 worldPos = uModel * vec4(aPosition, 1.0);
    vec3 N = normalize(uNormalMatrix * aNormal);
    vec3 rawT = mat3(uModel) * aTangent.xyz;
    vec3 T = rawT - dot(rawT, N) * N;
    float tLen = length(T);
    if (tLen > 0.0001) {
        T /= tLen;
    } else {
        vec3 upVec = abs(N.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        T = normalize(cross(upVec, N));
    }
    vec3 B = cross(N, T) * aTangent.w;

    vWorldPos = worldPos.xyz;
    vNormal = N;
    vTangent = T;
    vBitangent = B;
    vTexCoord = aTexCoord;
    vLightSpacePos = uLightViewProj * worldPos;
    gl_Position = uViewProj * worldPos;
}
