// sky_shaders.hlsl - the Forever-style sky for sky.cpp: one full-screen pass over
// the world viewport after the solid world (and lighting.cpp's pass), before
// the height fog, water and particles. Compiled ahead of time by
// scripts/build_sky_shaders.bat into sky_shaders.h (vs_3_0 / ps_3_0).
//
// Each pixel's view ray is rebuilt from the INTZ depth with the client's
// GL-style projection (as atmosphere_shaders.hlsl does) and turned into a world
// direction (WoW: z up) with the view matrix's rows.
//
// Where nothing was drawn (the sky):
//   the zone's own sky bands (Light.dbc / LightIntBand: horizon = the game's fog
//   colour, then smog, band 2, band 1, middle, top) laid out by elevation as
//   the stock dome lays them, plus a scattering glow around the sun (a
//   Henyey-Greenstein lobe in the zone's sun-halo colour), a brighter horizon
//   and a warm band toward a low sun; the sun and moon discs; two cloud layers
//   (soft cumulus lit from the sun's side, and thin high streaks) drifting with
//   time; at night a star field, as bright as the game's own stars (their alpha
//   byte), behind the clouds and the moon. Under an M2 skybox (LightSkybox.dbc)
//   the skybox stays: only the glow is added.
// Where something was drawn (aerial perspective):
//   the same sky colour (without clouds) along that ray, mixed in by distance,
//   so far terrain fades into the sky behind it, sun side warmest.
//
// Output is premultiplied: the blend is ONE, INVSRCALPHA.

sampler2D sDepth : register(s0);    // INTZ, point

float4 cViewport : register(c0);    // world viewport x, y, w, h (pixels)
float4 cTarget   : register(c1);    // 1/w, 1/h of the depth texture, time (s), 0
float4 cProj     : register(c2);    // (p0, p5, p8, p9)
float4 cDepth    : register(c3);    // vz = B / (d - A): (A, B, far limit, 0)
float4 cRowX     : register(c4);    // world x of a view vector = dot(cRowX.xyz, v)
float4 cRowY     : register(c5);
float4 cRowZ     : register(c6);
float4 cSun      : register(c7);    // toward the visible sun (world, unit), w: sun up 0..1
float4 cMoon     : register(c8);    // toward the moon (world, unit), w: moon weight 0..1
float4 cTop      : register(c9);    // sky top colour, w: sky replacement weight (0: keep the stock sky)
float4 cMiddle   : register(c10);   // sky middle colour, w: cloud cover (0: no clouds)
float4 cBand1    : register(c11);   // band 1 colour, w: haze max (0: no haze)
float4 cBand2    : register(c12);   // band 2 colour, w: haze per yard
float4 cSmog     : register(c13);   // smog colour, w: glow strength
float4 cHorizon  : register(c14);   // the game's fog colour, w: sun/moon discs on
float4 cSunCol   : register(c15);   // sun colour, w: night 0..1
float4 cHalo     : register(c16);   // sun halo colour, w: stars 0..1 (the game's star alpha)
float4 cDirect   : register(c17);   // the game's direct light colour
float4 cAmbient  : register(c18);   // the game's ambient light colour

float4 VS(float4 pos : POSITION) : POSITION
{
    return float4(pos.xy, 0.5, 1.0);
}

// ------------------------------------------------------------------ noise
float Hash(float2 p)
{
    float3 p3 = frac(p.xyx * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float Hash3(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}

float Noise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = Hash(i);
    float b = Hash(i + float2(1, 0));
    float c = Hash(i + float2(0, 1));
    float d = Hash(i + float2(1, 1));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float Fbm(float2 p, int octaves)
{
    float sum = 0.0, amp = 0.5, norm = 0.0;
    [loop] for (int i = 0; i < octaves; ++i) {
        sum += Noise(p) * amp;
        norm += amp;
        p = float2(p.x * 1.6 - p.y * 1.2, p.x * 1.2 + p.y * 1.6) + 7.31;   // rotate + scale 2x
        amp *= 0.5;
    }
    return sum / norm;
}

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

// Two cloud layers over direction d (d.z > 0): rgb colour, a coverage.
float4 Clouds(float3 d, float3 sky)
{
    float cover = cMiddle.w;
    float time = cTarget.z;
    float2 uv = d.xy / (d.z + 0.12) * 1.4;
    float2 wind = float2(0.010, 0.004) * time;

    // cumulus: fbm thresholded by the cover, lit by how much cloud lies toward the sun
    float2 p = uv + wind;
    float n = Fbm(p * 1.1, 5);
    float edge = lerp(0.70, 0.32, cover);  // fbm sits mostly in 0.3..0.7
    float dens = saturate((n - edge) / 0.16);
    float2 toSun = cSun.xy / max(length(cSun.xy), 1e-3) * 0.10;
    float n2 = Fbm((p + toSun) * 1.1, 3);
    float occl = saturate((n2 - edge) / 0.16);
    float light = 1.0 - occl * 0.65;
    float cosT = dot(d, cSun.xyz);
    float3 lit = cDirect.rgb * 0.85 + cAmbient.rgb * 0.55 + sky * 0.25;
    float3 dark = cAmbient.rgb * 0.75 + sky * 0.35;
    float3 col = lerp(dark, lit, light);
    // silver lining toward the sun, where the cloud is thin
    col += cHalo.rgb * Phase(cosT, 0.6) * (1.0 - dens) * 0.6 * cSun.w;

    // cirrus: stretched streaks, high and thin
    float2 q = float2(uv.x * 0.35 + uv.y * 0.12, uv.y * 1.1 - uv.x * 0.30) + wind * 1.7;
    float c = Fbm(q * float2(0.6, 2.4), 3);
    float cir = saturate((c - 0.58) * 2.2) * 0.35 * saturate(cover * 2.0);
    float3 cirCol = lerp(sky, cDirect.rgb + cAmbient.rgb * 0.5, 0.6);

    // into the horizon haze as the layer recedes
    float fade = saturate(d.z * 5.0);
    float far = 1.0 - saturate(d.z * 2.5);
    col = lerp(col, cHorizon.rgb, far * 0.55);
    cirCol = lerp(cirCol, cHorizon.rgb, far * 0.55);

    float a1 = dens * 0.92 * fade;
    float a2 = cir * fade * (1.0 - a1);
    float3 rgb = (col * a1 + cirCol * a2) / max(a1 + a2, 1e-4);
    return float4(rgb, saturate(a1 + a2));
}

// A star field over direction d: one candidate star per cell of a cube-map grid
// (uniform over the sphere: a cell keeps its star with odds by its solid
// angle). px is the angular size of a pixel, so a star stays about a pixel wide
// at any resolution. rgb, already weighted by brightness.
float3 Stars(float3 d, float px)
{
    float3 a = abs(d);
    float2 uv;
    float face;
    if (a.z >= a.x && a.z >= a.y) { uv = d.xy / a.z; face = d.z > 0.0 ? 0.0 : 1.0; }
    else if (a.x >= a.y)          { uv = d.yz / a.x; face = d.x > 0.0 ? 2.0 : 3.0; }
    else                          { uv = d.xz / a.y; face = d.y > 0.0 ? 4.0 : 5.0; }
    const float N = 160.0;                  // cells across a face (~0.6 degrees each at its centre)
    float2 g = (uv * 0.5 + 0.5) * N;
    float2 cell = floor(g);
    float3 key = float3(cell, face * 157.0 + 3.0);
    float r2 = dot(uv, uv);
    float area = pow(1.0 + r2, -1.5);       // a cell's solid angle against one at the face centre
    if (Hash3(key) > 0.30 * area)
        return float3(0, 0, 0);
    float2 pos = 0.2 + 0.6 * float2(Hash3(key + 11.3), Hash3(key + 27.9));
    float ang = length(g - cell - pos) * 2.0 / N / (1.0 + r2);   // uv offset -> radians (about)
    float mag = Hash3(key + 5.1);
    float bright = 0.18 + 0.55 * mag * mag + 1.6 * pow(mag, 12.0);   // many faint, a few bright
    float twinkle = 0.85 + 0.15 * sin(cTarget.z * (1.3 + 2.1 * mag) + mag * 40.0);
    float s = max(px, 2e-4) * (0.65 + 0.45 * mag);
    float core = exp(-(ang * ang) / (s * s));
    float3 tint = lerp(float3(1.0, 0.86, 0.72), float3(0.78, 0.87, 1.0), Hash3(key + 3.3));
    tint = lerp(float3(1, 1, 1), tint, 0.6);
    return tint * bright * twinkle * core;
}

float Disc(float cosT, float cosR, float soft)
{
    return smoothstep(cosR - soft, cosR + soft * 0.2, cosT);
}

float4 PS_Sky(float2 vpos : VPOS) : COLOR
{
    float2 uv = (vpos + 0.5) * cTarget.xy;
    float d = tex2Dlod(sDepth, float4(uv, 0, 0)).r;
    float2 ndc = float2((vpos.x + 0.5 - cViewport.x) / cViewport.z * 2.0 - 1.0,
                        1.0 - (vpos.y + 0.5 - cViewport.y) / cViewport.w * 2.0);
    float3 v = float3((ndc.x - cProj.z) / cProj.x, (ndc.y - cProj.w) / cProj.y, 1.0);
    float3 w = float3(dot(cRowX.xyz, v), dot(cRowY.xyz, v), dot(cRowZ.xyz, v));
    float3 dir = normalize(w);
    float z = cDepth.y / (d - cDepth.x);
    bool sky = d >= 0.999999 || !(z > 0.0) || z > cDepth.z;

    if (!sky) {
        // aerial perspective: far geometry fades into the sky behind it
        float hazeMax = cBand1.w;
        if (hazeMax <= 0.0)
            return float4(0, 0, 0, 0);
        float dist = z * length(v);
        float a = hazeMax * (1.0 - exp(-dist * cBand2.w));
        float3 hd = normalize(float3(dir.xy, max(dir.z, 0.0) * 0.5 + 1e-3));
        return float4(SkyColour(hd) * a, a);
    }

    float replace = cTop.w;
    float3 glow = Glow(dir);
    if (replace <= 0.0)
        return float4(glow * 0.6, 0.0);         // a skybox (or no sky): keep it, add the glow

    float3 col = Bands(dir.z) + glow;
    float cloudA = 0.0;
    if (dir.z > 0.0 && cMiddle.w > 0.0) {
        float4 cl = Clouds(dir, col);
        col = lerp(col, cl.rgb, cl.a);
        cloudA = cl.a;
    }
    float starA = cHalo.w;
    if (starA > 0.0 && dir.z > -0.02) {
        // a pixel's angular size (vertical, at the screen centre)
        float px = 2.0 / (cViewport.w * cProj.y);
        float skyLum = dot(col, float3(0.3, 0.5, 0.2));
        float vis = starA * (1.0 - cloudA) * saturate(dir.z * 8.0 + 0.16) * saturate(1.3 - skyLum * 2.5);
        if (vis > 0.0)
            col += Stars(dir, px) * vis;
    }
    if (cHorizon.w > 0.0) {
        float cosS = dot(dir, cSun.xyz);
        float sun = Disc(cosS, 0.99955, 0.00025) * cSun.w * (1.0 - cloudA * 0.9);
        col += cSunCol.rgb * sun * 2.0 + cHalo.rgb * Disc(cosS, 0.9990, 0.0010) * 0.20 * cSun.w * (1.0 - cloudA);
        float cosM = dot(dir, cMoon.xyz);
        float moon = Disc(cosM, 0.99965, 0.00012) * cMoon.w * (1.0 - cloudA * 0.9);
        float3 mp = dir - cMoon.xyz;
        float spots = Fbm(mp.xy * 300.0 + 3.0, 3);
        col = lerp(col, float3(0.86, 0.88, 0.94) * (0.80 + 0.25 * spots), moon);
        col += float3(0.45, 0.50, 0.60) * Phase(cosM, 0.85) * 0.25 * cMoon.w;
    }
    col = saturate(col);
    return float4(col * replace, replace);
}
