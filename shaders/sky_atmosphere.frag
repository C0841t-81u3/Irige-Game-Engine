#version 450 core

#include "irige_atmosphere.glsl"

in vec2 vNdc;

uniform mat4 uInvViewProj;
uniform vec3 uCameraPos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform float uSkyTurbidity;
uniform float uAtmosphereDensity;
uniform float uFogDensity;

out vec4 FragColor;

void main() {
    vec4 worldFar = uInvViewProj * vec4(vNdc, 1.0, 1.0);
    float safeW = (worldFar.w >= 0.0) ? max(worldFar.w, 0.00001) : min(worldFar.w, -0.00001);
    vec3 rayDir = normalize(worldFar.xyz / safeW - uCameraPos);

    vec3 sky = computeAtmosphereRadiance(
        rayDir, uSunDir, uSunColor, uSkyTurbidity, uAtmosphereDensity, true);

    // Subtle horizon mist tie-in when fog density is elevated
    if (uFogDensity > 0.0001) {
        float horizonMist = exp(-abs(rayDir.y) * 14.0) * clamp(uFogDensity * 60.0, 0.0, 0.35);
        vec3 horizonFog = computeHorizonFogColor(
            rayDir, uSunDir, uSunColor, uSkyTurbidity, uAtmosphereDensity);
        sky = mix(sky, horizonFog, horizonMist);
    }

    FragColor = vec4(acesToneMap(sky), 1.0);
}
