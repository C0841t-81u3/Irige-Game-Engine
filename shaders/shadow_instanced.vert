#version 450 core
#extension GL_ARB_shader_draw_parameters : require

layout(location = 0) in vec3 aPosition;

struct InstanceData {
    mat4 model;
    vec4 colorRoughness;
};

layout(std430, binding = 0) readonly buffer InstanceBuffer {
    InstanceData instances[];
};

uniform mat4 uLightViewProj;

void main() {
    uint idx = uint(gl_BaseInstanceARB + gl_InstanceID);
    InstanceData inst = instances[idx];
    gl_Position = uLightViewProj * inst.model * vec4(aPosition, 1.0);
}
