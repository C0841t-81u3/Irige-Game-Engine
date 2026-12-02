#version 450 core
#extension GL_ARB_shader_draw_parameters : require

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;

struct InstanceData {
    mat4 model;
    vec4 colorRoughness;
};

layout(std430, binding = 0) readonly buffer InstanceBuffer {
    InstanceData instances[];
};

uniform mat4 uViewProj;

out vec3 vWorldPos;
out vec3 vNormal;
out vec4 vColorRoughness;

void main() {
    uint idx = uint(gl_BaseInstanceARB + gl_InstanceID);
    InstanceData inst = instances[idx];
    vec4 worldPos = inst.model * vec4(aPosition, 1.0);
    vWorldPos = worldPos.xyz;
    vNormal = normalize(mat3(inst.model) * aNormal);
    vColorRoughness = inst.colorRoughness;
    gl_Position = uViewProj * worldPos;
}
