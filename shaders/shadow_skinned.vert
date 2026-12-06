#version 450 core

layout(location = 0) in vec3 aPosition;
layout(location = 4) in uvec4 aJoints;
layout(location = 5) in vec4 aWeights;

layout(std430, binding = 1) readonly buffer BonePaletteBuffer {
    mat4 uBones[];
};

uniform mat4 uLightViewProj;
uniform mat4 uModel;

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
    vec4 worldPos = uModel * (skinMat * vec4(aPosition, 1.0));
    gl_Position = uLightViewProj * worldPos;
}
