#version 450 core

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aTexCoord;
layout(location = 3) in vec4 aTangent;
layout(location = 4) in uvec4 aJoints;
layout(location = 5) in vec4 aWeights;

layout(std430, binding = 1) readonly buffer BonePaletteBuffer {
    mat4 uBones[];
};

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

mat4 computeSkinMatrix() {
    uint maxIdx = uint(max(uBones.length() - 1, 0));
    uvec4 j = min(aJoints, uvec4(maxIdx));
    vec4 w = max(aWeights, vec4(0.0));
    float wSum = w.x + w.y + w.z + w.w;
    if (wSum <= 0.0001) {
        return mat4(1.0);
    }
    w /= wSum;
    return w.x * uBones[j.x]
         + w.y * uBones[j.y]
         + w.z * uBones[j.z]
         + w.w * uBones[j.w];
}

void main() {
    mat4 skinMat = computeSkinMatrix();
    vec4 localPos = skinMat * vec4(aPosition, 1.0);
    vec4 worldPos = uModel * localPos;

    mat3 skinUpper = mat3(skinMat);
    vec3 skinnedN = skinUpper * aNormal;
    vec3 localN = (length(skinnedN) > 0.0001) ? normalize(skinnedN) : aNormal;
    vec3 N = normalize(uNormalMatrix * localN);

    vec3 skinnedT = skinUpper * aTangent.xyz;
    vec3 rawT = mat3(uModel) * skinnedT;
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
