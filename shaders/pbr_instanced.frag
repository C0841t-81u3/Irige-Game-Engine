#version 450 core

#include "irige_atmosphere.glsl"
#include "irige_csm_pbr.glsl"

in vec3 vWorldPos;
in vec3 vNormal;
in vec4 vColorRoughness;

out vec4 FragColor;

void main() {
    vec3 N = normalize(vNormal);
    vec3 albedo = clamp(vColorRoughness.rgb, vec3(0.02), vec3(0.98));
    float roughness = clamp(vColorRoughness.a, 0.15, 0.98);
    float metallic = 0.08;

    vec3 finalColor = evaluatePbrSurface(vWorldPos, N, N, albedo, roughness, metallic);
    FragColor = vec4(finalColor, 1.0);
}
