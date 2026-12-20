// sky_common.hlsli - the sky colour along a direction (the zone's bands plus the
// sun's glow), shared by sky_shaders.hlsl (the sky and its aerial perspective)
// and fogtail_shaders.hlsl (the same haze on transparent draws). The includer
// declares cSun, cTop, cMiddle, cBand1, cBand2, cSmog, cHorizon, cSunCol and
// cHalo with the meanings sky_shaders.hlsl gives them.

// ------------------------------------------------------------------ the sky
// The zone's bands by elevation e (sin of the angle above the horizon), as the
// stock dome lays them out; below the horizon, the fog colour.
float3 Bands(float e)
{
    float t = saturate(e);
    float3 c = lerp(cHorizon.rgb, cSmog.rgb, smoothstep(0.0, 0.035, t));
    c = lerp(c, cBand2.rgb, smoothstep(0.03, 0.10, t));
    c = lerp(c, cBand1.rgb, smoothstep(0.09, 0.25, t));
    c = lerp(c, cMiddle.rgb, smoothstep(0.22, 0.50, t));
    c = lerp(c, cTop.rgb, smoothstep(0.45, 1.00, t));
    return c;
}

// Henyey-Greenstein phase, scaled so its peak stays near 1 for g = 0.8.
float Phase(float cosT, float g)
{
    float g2 = g * g;
    float d = 1.0 + g2 - 2.0 * g * cosT;
    return (1.0 - g2) / (d * sqrt(d)) * ((1.0 - g) * (1.0 - g) / (1.0 + g));
}

// What the atmosphere adds to the bands along direction d: the glow around the
// sun, a brighter horizon by day, and a warm band toward a low sun.
float3 Glow(float3 d)
{
    float cosT = dot(d, cSun.xyz);
    float e = max(d.z, 0.0);
    float up = cSun.w;
    float sunElev = cSun.z;
    float3 glow = cHalo.rgb * (Phase(cosT, 0.88) * 0.30 + Phase(cosT, 0.35) * 0.10) * up;
    float lum = dot(cSunCol.rgb, float3(0.3, 0.5, 0.2));
    glow += cHorizon.rgb * exp(-e * 9.0) * 0.12 * up;
    float low = saturate(1.0 - abs(sunElev) * 3.5) * up;
    float side = pow(saturate(cosT * 0.5 + 0.5), 3.0);
    glow += float3(1.0, 0.48, 0.18) * lum * low * side * exp(-e * 5.0) * 0.45;
    return glow * cSmog.w;
}

float3 SkyColour(float3 d)
{
    return Bands(d.z) + Glow(d);
}
