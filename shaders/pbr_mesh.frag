#version 450 core

#include "irige_atmosphere.glsl"
#include "irige_csm_pbr.glsl"

in vec3 vWorldPos;
in vec3 vNormal;
in vec3 vTangent;
in vec3 vBitangent;
in vec2 vTexCoord;

uniform sampler2D uAlbedoMap;
uniform sampler2D uNormalMap;
uniform sampler2D uMetallicRoughnessMap;

uniform vec4 uAlbedoTint;
uniform float uMetallicFactor;
uniform float uRoughnessFactor;

out vec4 FragColor;

void main() {
    vec3 geomN = normalize(vNormal);
    vec3 mapSample = texture(uNormalMap, vTexCoord).xyz * 2.0 - 1.0;
    mat3 TBN = mat3(normalize(vTangent), normalize(vBitangent), geomN);
    vec3 N = length(mapSample) > 0.001 ? normalize(TBN * normalize(mapSample)) : geomN;

    vec4 albedoSample = texture(uAlbedoMap, vTexCoord) * uAlbedoTint;
    vec3 albedo = clamp(albedoSample.rgb, vec3(0.02), vec3(0.98));

    vec4 mrSample = texture(uMetallicRoughnessMap, vTexCoord);
    float roughness = clamp(mrSample.g * uRoughnessFactor, 0.08, 0.99);
    float metallic  = clamp(mrSample.b * uMetallicFactor, 0.0, 1.0);

    vec3 finalColor = evaluatePbrSurface(vWorldPos, N, geomN, albedo, roughness, metallic);
    FragColor = vec4(finalColor, 1.0);
}
