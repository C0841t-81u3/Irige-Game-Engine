const float PI = 3.14159265359;

vec3 acesToneMap(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 computeAtmosphereRadiance(
    vec3 rawDir,
    vec3 sunDir,
    vec3 sunColor,
    float turbidity,
    float density,
    bool includeSunDisc) {
    vec3 V = normalize(rawDir);
    vec3 L = normalize(sunDir);

    float safeTurb = clamp(turbidity, 1.0, 12.0);
    float safeDens = clamp(density, 0.05, 4.0);
    float sunLuma = dot(sunColor, vec3(0.2126, 0.7152, 0.0722));
    float sunPower = clamp(max(max(sunColor.r, sunColor.g), sunColor.b) / 3.2, 0.0, 2.5);

    float sunElev = L.y;
    float dayFactor = smoothstep(-0.08, 0.16, sunElev) * clamp(sunPower, 0.0, 1.8);
    float twilightFactor = smoothstep(-0.18, 0.04, sunElev)
                         * (1.0 - smoothstep(0.04, 0.28, sunElev))
                         * clamp(sunPower, 0.0, 1.8);

    float mSun = 1.0 / (max(sunElev, 0.0) + 0.055);
    vec3 rayDirUp = normalize(vec3(V.x, max(V.y, 0.0), V.z));
    float mView = 1.0 / (max(rayDirUp.y, 0.0) + 0.085);

    vec3 betaR = vec3(0.16, 0.40, 0.96) * safeDens;
    vec3 betaM = vec3(0.032 * safeTurb * safeDens);
    vec3 sunTrans = exp(-(betaR * 0.45 + betaM * 0.65) * mSun);

    float cosTheta = clamp(dot(rayDirUp, L), -1.0, 1.0);
    float phaseR = 0.75 * (1.0 + cosTheta * cosTheta);
    float g = 0.76;
    float g2 = g * g;
    float denomM = max(pow(max(1.0 + g2 - 2.0 * g * cosTheta, 0.002), 1.5), 0.002);
    float phaseM = (1.0 - g2) / denomM;

    vec3 viewScatter = 1.0 - exp(-(betaR + betaM) * mView);
    vec3 denomTotal = max(betaR + betaM, vec3(0.001));
    vec3 neutralSolar = mix(vec3(sunLuma), sunColor, 0.25);

    vec3 rayleighScatter = (betaR * phaseR / denomTotal) * viewScatter * sunTrans * neutralSolar * 0.45;
    vec3 mieScatter = (betaM * phaseM * 0.35 / denomTotal) * viewScatter * sunTrans * sunColor * 0.45;

    vec3 zenithBase = vec3(0.11, 0.28, 0.72) * dayFactor + vec3(0.03, 0.05, 0.16) * twilightFactor;
    float warmHorizon = clamp(
        twilightFactor * 1.3 + (1.0 - smoothstep(0.05, 0.45, sunElev)) * 0.45, 0.0, 1.0);
    vec3 horizonHaze = mix(vec3(0.26, 0.42, 0.64), vec3(0.92, 0.40, 0.13), warmHorizon)
                     * (0.35 + 0.12 * safeTurb) * clamp(sunPower, 0.0, 1.5);
    float horizonMix = exp(-max(rayDirUp.y, 0.0) * (4.2 / max(safeDens, 0.25)));
    vec3 multiScatter = mix(zenithBase, horizonHaze, horizonMix);

    vec3 sky = rayleighScatter + mieScatter + multiScatter + vec3(0.012, 0.018, 0.032);

    if (includeSunDisc && sunPower > 0.001) {
        float cosFull = clamp(dot(V, L), -1.0, 1.0);
        float disc = smoothstep(0.99935, 0.99985, cosFull) * 18.0;
        float aureole = pow(max(cosFull, 0.0), 96.0) * 1.35;
        float horizonVis = smoothstep(-0.03, 0.025, V.y);
        vec3 discTint = sunTrans * max(sunColor, vec3(sunLuma * 0.5));
        sky += discTint * (disc + aureole) * horizonVis;
    }

    if (V.y < 0.0) {
        vec3 groundBounce = sky * vec3(0.32, 0.28, 0.24);
        sky = mix(sky, groundBounce, smoothstep(0.0, -0.25, V.y));
    }
    return sky;
}

vec3 computeHorizonFogColor(
    vec3 viewDir,
    vec3 sunDir,
    vec3 sunColor,
    float turbidity,
    float density) {
    vec3 v = normalize(viewDir);
    vec3 horizDir = normalize(vec3(v.x, max(v.y, 0.0) * 0.35, v.z));
    return computeAtmosphereRadiance(horizDir, sunDir, sunColor, turbidity, density, false);
}

vec3 computeSkyIrradiance(
    vec3 N,
    vec3 sunDir,
    vec3 sunColor,
    float turbidity,
    float density) {
    vec3 L = normalize(sunDir);
    vec3 horizDir = normalize(vec3(N.x, 0.04, N.z) + L * 0.25);
    vec3 zenithCol = computeAtmosphereRadiance(vec3(0.0, 1.0, 0.0), L, sunColor, turbidity, density, false);
    vec3 horizCol = computeAtmosphereRadiance(horizDir, L, sunColor, turbidity, density, false);
    vec3 skyAvg = mix(horizCol, zenithCol, 0.42) * 0.58;
    vec3 groundAvg = horizCol * vec3(0.28, 0.21, 0.15) * 0.52;
    float sunWrap = pow(clamp(dot(N, L) * 0.5 + 0.5, 0.0, 1.0), 2.0) * 0.14;
    return mix(groundAvg, skyAvg, clamp(N.y * 0.5 + 0.5, 0.0, 1.0)) + sunColor * sunWrap * 0.06;
}

vec3 computePrefilteredSky(
    vec3 R,
    float roughness,
    vec3 sunDir,
    vec3 sunColor,
    float turbidity,
    float density) {
    vec3 L = normalize(sunDir);
    float r2 = clamp(roughness * roughness, 0.002, 1.0);
    float softY = mix(0.02, 0.48, r2);
    vec3 sharpSky = computeAtmosphereRadiance(
        vec3(R.x, max(R.y, -softY * 0.2), R.z), L, sunColor, turbidity, density, false);
    vec3 diffuseAvg = computeSkyIrradiance(R, L, sunColor, turbidity, density);

    float specExp = mix(160.0, 3.0, r2);
    float specNorm = mix(0.95, 0.06, r2);
    float sunLobe = pow(max(dot(R, L), 0.0), specExp) * specNorm;
    float sunElevVis = smoothstep(-0.05, 0.15, L.y);
    vec3 sunReflect = sunColor * sunLobe * sunElevVis;

    vec3 envColor = mix(sharpSky, diffuseAvg, clamp(roughness * 0.88, 0.0, 0.92)) + sunReflect;
    if (R.y < 0.0) {
        vec3 groundEnv = diffuseAvg * vec3(0.55, 0.46, 0.38);
        envColor = mix(envColor, groundEnv, smoothstep(0.0, -softY - 0.12, R.y));
    }
    return envColor;
}
