uniform sampler2DArrayShadow uShadowMapArray;
uniform sampler2D uBrdfLut;
uniform float uHasBrdfLut;

uniform mat4 uViewMatrix;
uniform mat4 uLightViewProjs[3];
uniform vec3 uCascadeSplits;

uniform vec3 uCameraPos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform float uFogDensity;
uniform float uSkyTurbidity;
uniform float uAtmosphereDensity;
uniform float uIblIntensity;
uniform float uShadowEnabled;
uniform float uShadowBias;
uniform int uShadowPcfRadius;
uniform float uDebugCascades;

float distributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom = NdotH2 * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denom * denom, 0.00001);
}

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

vec3 fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness) {
    return F0 + (max(vec3(1.0 - roughness), F0) - F0)
              * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

float sampleCascadePcf(int layer, vec3 worldPos, float NdotL) {
    vec4 lightSpacePos = uLightViewProjs[layer] * vec4(worldPos, 1.0);
    vec3 projCoords = lightSpacePos.xyz / max(lightSpacePos.w, 0.0001);
    projCoords = projCoords * 0.5 + 0.5;
    if (projCoords.z > 1.0 || projCoords.x < 0.0 || projCoords.x > 1.0 ||
        projCoords.y < 0.0 || projCoords.y > 1.0) {
        return 1.0;
    }

    float cascadeBiasScale = (layer == 0) ? 1.0 : ((layer == 1) ? 1.35 : 1.85);
    float bias = max(uShadowBias * (1.0 - NdotL) * 2.5, uShadowBias * 0.35) * cascadeBiasScale;
    vec2 texelSize = 1.0 / vec2(textureSize(uShadowMapArray, 0).xy);

    int pcfRadius = clamp(uShadowPcfRadius, 0, 2);
    if (pcfRadius == 0) {
        return texture(uShadowMapArray, vec4(projCoords.xy, float(layer), projCoords.z - bias));
    }

    float shadow = 0.0;
    float taps = 0.0;
    for (int y = -pcfRadius; y <= pcfRadius; ++y) {
        for (int x = -pcfRadius; x <= pcfRadius; ++x) {
            vec2 uv = projCoords.xy + vec2(float(x), float(y)) * texelSize;
            shadow += texture(uShadowMapArray, vec4(uv, float(layer), projCoords.z - bias));
            taps += 1.0;
        }
    }
    return shadow / max(taps, 1.0);
}

float computeCsmShadowFactor(
    vec3 worldPos,
    vec3 geomN,
    vec3 L,
    out int outCascade,
    out float outBlendT,
    out float outViewDepth) {
    outViewDepth = -(uViewMatrix * vec4(worldPos, 1.0)).z;
    if (outViewDepth < uCascadeSplits.x) {
        outCascade = 0;
    } else if (outViewDepth < uCascadeSplits.y) {
        outCascade = 1;
    } else {
        outCascade = 2;
    }
    outBlendT = 0.0;

    if (uShadowEnabled < 0.5 || outViewDepth > uCascadeSplits.z) {
        return 1.0;
    }

    float NdotL = max(dot(geomN, L), 0.0);
    float shadow = sampleCascadePcf(outCascade, worldPos, NdotL);

    if (outCascade < 2) {
        float prevSplit = (outCascade == 0) ? 0.0 : uCascadeSplits.x;
        float currSplit = (outCascade == 0) ? uCascadeSplits.x : uCascadeSplits.y;
        float blendBand = max((currSplit - prevSplit) * 0.15, 1.5);
        if (outViewDepth > currSplit - blendBand) {
            float nextShadow = sampleCascadePcf(outCascade + 1, worldPos, NdotL);
            outBlendT = smoothstep(currSplit - blendBand, currSplit, outViewDepth);
            shadow = mix(shadow, nextShadow, outBlendT);
        }
    } else {
        float fadeBand = max((uCascadeSplits.z - uCascadeSplits.y) * 0.15, 8.0);
        float farFade = smoothstep(uCascadeSplits.z - fadeBand, uCascadeSplits.z, outViewDepth);
        shadow = mix(shadow, 1.0, farFade);
    }
    return shadow;
}

vec3 cascadeDebugTintForIndex(int idx) {
    if (idx == 0) return vec3(0.22, 0.92, 0.34);
    if (idx == 1) return vec3(0.96, 0.84, 0.22);
    return vec3(0.94, 0.28, 0.24);
}

vec3 applyCascadeDebugTint(vec3 color, int cascadeIdx, float blendT, float viewDepth) {
    if (uDebugCascades < 0.5) {
        return color;
    }
    vec3 tint = cascadeDebugTintForIndex(cascadeIdx);
    if (cascadeIdx < 2 && blendT > 0.0) {
        tint = mix(tint, cascadeDebugTintForIndex(cascadeIdx + 1), blendT);
    }
    if (viewDepth > uCascadeSplits.z) {
        tint = vec3(0.45, 0.55, 0.85);
    }
    float lum = max(dot(color, vec3(0.2126, 0.7152, 0.0722)), 0.12);
    return mix(color, tint * lum * 1.45, 0.45);
}

vec3 evaluatePbrSurface(
    vec3 worldPos,
    vec3 N,
    vec3 geomN,
    vec3 albedo,
    float roughness,
    float metallic) {
    vec3 V = normalize(uCameraPos - worldPos);
    vec3 L = normalize(uSunDir);
    vec3 H = normalize(V + L);

    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    float NDF = distributionGGX(N, H, roughness);
    float G = geometrySmith(N, V, L, roughness);
    vec3 F = fresnelSchlick(max(dot(H, V), 0.0), F0);

    vec3 numerator = NDF * G * F;
    float denom = 4.0 * max(dot(N, V), 0.0) * max(dot(N, L), 0.0) + 0.0001;
    vec3 specular = numerator / denom;

    vec3 kS = F;
    vec3 kD = (vec3(1.0) - kS) * (1.0 - metallic);
    float NdotL = max(dot(N, L), 0.0);

    int cascadeIdx = 0;
    float blendT = 0.0;
    float viewDepth = 0.0;
    float shadowFactor = computeCsmShadowFactor(worldPos, geomN, L, cascadeIdx, blendT, viewDepth);

    vec3 directLo = (kD * albedo / PI + specular) * uSunColor * NdotL * shadowFactor;

    float NdotV = max(dot(N, V), 0.0);
    vec3 F_ibl = fresnelSchlickRoughness(NdotV, F0, roughness);
    vec3 kD_ibl = (vec3(1.0) - F_ibl) * (1.0 - metallic);
    vec3 irradiance = computeSkyIrradiance(N, L, uSunColor, uSkyTurbidity, uAtmosphereDensity);
    vec3 diffuseIbl = irradiance * albedo;

    vec3 R = reflect(-V, N);
    vec3 prefiltered = computePrefilteredSky(R, roughness, L, uSunColor, uSkyTurbidity, uAtmosphereDensity);
    vec2 envBrdf = (uHasBrdfLut > 0.5)
        ? texture(uBrdfLut, clamp(vec2(NdotV, roughness), vec2(0.004), vec2(0.996))).rg
        : vec2(0.75 * (1.0 - roughness * 0.4), 0.04);
    vec3 specularIbl = prefiltered * (F_ibl * envBrdf.x + envBrdf.y);

    vec3 ambient = (kD_ibl * diffuseIbl + specularIbl) * max(uIblIntensity, 0.0);
    vec3 color = ambient + directLo;

    color = applyCascadeDebugTint(color, cascadeIdx, blendT, viewDepth);

    float dist = length(uCameraPos - worldPos);
    float fogFactor = 1.0 - exp(-pow(dist * uFogDensity, 1.5));
    vec3 viewRay = normalize(worldPos - uCameraPos);
    vec3 fogColor = computeHorizonFogColor(viewRay, L, uSunColor, uSkyTurbidity, uAtmosphereDensity);
    color = mix(color, fogColor, clamp(fogFactor, 0.0, 0.96));

    return acesToneMap(color);
}
