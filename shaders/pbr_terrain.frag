#version 450 core

in vec3 vWorldPos;
in vec3 vNormal;
in vec3 vBiome;
in vec4 vLightSpacePos;

uniform sampler2DShadow uShadowMap;
uniform vec3 uCameraPos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform float uFogDensity;
uniform float uShadowEnabled;
uniform float uShadowBias;

out vec4 FragColor;

const float PI = 3.14159265359;

// GGX / Trowbridge-Reitz normal distribution
float distributionGGX(vec3 N, vec3 H, float roughness) {
    float a  = roughness * roughness;
    float a2 = a * a;
    float NdotH  = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom = NdotH2 * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denom * denom, 0.00001);
}

// Schlick-GGX geometry term
float geometrySchlickGGX(float NdotV, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / max(NdotV * (1.0 - k) + k, 0.00001);
}

float geometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    return geometrySchlickGGX(NdotV, roughness) * geometrySchlickGGX(NdotL, roughness);
}

vec3 fresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

float computeShadowFactor(vec4 lightSpacePos, vec3 N, vec3 L) {
    if (uShadowEnabled < 0.5) {
        return 1.0;
    }
    vec3 projCoords = lightSpacePos.xyz / max(lightSpacePos.w, 0.0001);
    projCoords = projCoords * 0.5 + 0.5;
    if (projCoords.z > 1.0 || projCoords.x < 0.0 || projCoords.x > 1.0 || projCoords.y < 0.0 || projCoords.y > 1.0) {
        return 1.0;
    }

    float NdotL = max(dot(N, L), 0.0);
    float bias = max(uShadowBias * (1.0 - NdotL) * 2.5, uShadowBias * 0.35);
    vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));

    float shadow = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec3 sampleCoord = vec3(projCoords.xy + vec2(x, y) * texelSize, projCoords.z - bias);
            shadow += texture(uShadowMap, sampleCoord);
        }
    }
    return shadow / 9.0;
}

// ACES filmic tone mapping
vec3 acesToneMap(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 N = normalize(vNormal);
    vec3 V = normalize(uCameraPos - vWorldPos);
    vec3 L = normalize(uSunDir);
    vec3 H = normalize(V + L);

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

    // Cook-Torrance specular + Lambert diffuse BRDF
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    float NDF = distributionGGX(N, H, roughness);
    float G   = geometrySmith(N, V, L, roughness);
    vec3  F   = fresnelSchlick(max(dot(H, V), 0.0), F0);

    vec3 numerator = NDF * G * F;
    float denom = 4.0 * max(dot(N, V), 0.0) * max(dot(N, L), 0.0) + 0.0001;
    vec3 specular = numerator / denom;

    vec3 kS = F;
    vec3 kD = (vec3(1.0) - kS) * (1.0 - metallic);
    float NdotL = max(dot(N, L), 0.0);
    float shadowFactor = computeShadowFactor(vLightSpacePos, N, L);

    vec3 directLo = (kD * albedo / PI + specular) * uSunColor * NdotL * shadowFactor;

    // Hemisphere ambient (cool alpine sky above, warm earth bounce below)
    vec3 skyAmbient    = vec3(0.20, 0.30, 0.44);
    vec3 groundAmbient = vec3(0.16, 0.11, 0.07);
    vec3 ambient = mix(groundAmbient, skyAmbient, N.y * 0.5 + 0.5) * albedo * 0.65;

    vec3 color = ambient + directLo;

    // Exponential atmospheric depth haze
    float dist = length(uCameraPos - vWorldPos);
    float fogFactor = 1.0 - exp(-pow(dist * uFogDensity, 1.5));
    vec3 fogColor = mix(vec3(0.45, 0.42, 0.38), vec3(0.24, 0.38, 0.56), clamp(V.y * 0.5 + 0.5, 0.0, 1.0));
    color = mix(color, fogColor, clamp(fogFactor, 0.0, 0.92));

    // Filmic tone map (GL_FRAMEBUFFER_SRGB handles linear -> sRGB output)
    FragColor = vec4(acesToneMap(color), 1.0);
}
