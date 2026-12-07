#version 450 core

#include "irige_atmosphere.glsl"
#include "irige_csm_pbr.glsl"

in vec3 vWorldPos;
in vec3 vNormal;
in vec3 vBiome;

out vec4 FragColor;

void main() {
    vec3 N = normalize(vNormal);

    // Subtle procedural micro-variation so large slopes feel tactile without extra textures
    float micro = 0.92 + 0.08 * sin(vWorldPos.x * 0.45) * cos(vWorldPos.z * 0.45);

    // Linear-space alpine terrain material palette:
    //   x: alpine meadow grass, y: highland ochre earth, z: basalt rock cliff
    vec3 grassAlbedo  = vec3(0.11, 0.19, 0.07) * micro;
    vec3 soilAlbedo   = vec3(0.32, 0.19, 0.10) * micro;
    vec3 basaltAlbedo = vec3(0.14, 0.12, 0.11) * micro;

    vec3 albedo = grassAlbedo * vBiome.x + soilAlbedo * vBiome.y + basaltAlbedo * vBiome.z;
    float roughness = clamp(0.86 * vBiome.x + 0.92 * vBiome.y + 0.62 * vBiome.z, 0.25, 0.98);
    float metallic = 0.02 * vBiome.z;

    vec3 finalColor = evaluatePbrSurface(vWorldPos, N, N, albedo, roughness, metallic);
    FragColor = vec4(finalColor, 1.0);
}
