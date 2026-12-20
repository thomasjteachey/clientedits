// atmosphere_shaders.hlsl - height fog and the depth copy soft particles read,
// for atmosphere.cpp. Compiled ahead of time by scripts/build_atmosphere_shaders.bat
// into atmosphere_shaders.h (vs_3_0 / ps_3_0), so the client needs no D3DX.
//
// Everything works in the client's VIEW space as lighting_shaders.hlsl does:
// x right, y up, z forward (positive in front of the camera), rebuilt from the
// depth with the client's GL-style projection.
//
// PS_Depth  INTZ depth (0..1) -> linear view z (yards) into an R32F target: what
//           the soft particles compare their own depth with (the depth buffer
//           itself stays bound while they draw, so it is never sampled then).
// PS_Fog    height fog over the solid world: an exponential fog whose density
//           falls with world height, integrated along the view ray; the blend
//           state mixes the game's own fog colour in by the result.

sampler2D sDepth : register(s0);    // PS_Depth: INTZ, point. PS_Fog: the R32F view z, point

float4 cViewport : register(c0);    // world viewport x, y, w, h (pixels)
float4 cTarget   : register(c1);    // 1/w, 1/h of the sampled texture, 0, 0
float4 cProj     : register(c2);    // ndc.x = vx/vz * p0 + p8, ndc.y = vy/vz * p5 + p9: (p0, p5, p8, p9)
float4 cDepth    : register(c3);    // vz = B / (d - A): (A, B, far limit, 0)
float4 cWorldZ   : register(c4);    // world z of a view point = dot(cWorldZ.xyz, v) + cWorldZ.w (camera-relative: w = 0)
float4 cFog      : register(c5);    // density at the camera (1/yd), 1/falloff (1/yd), start (yd), max opacity
float4 cFogColor : register(c6);    // the game's fog colour (rgb), overall weight (w)

float4 VS(float4 pos : POSITION) : POSITION
{
    return float4(pos.xy, 0.5, 1.0);
}

float4 PS_Depth(float2 vpos : VPOS) : COLOR
{
    float d = tex2Dlod(sDepth, float4((vpos + 0.5) * cTarget.xy, 0, 0)).r;
    float z = cDepth.y / (d - cDepth.x);
    if (d >= 0.999999 || !(z > 0.0) || z > cDepth.z)
        z = 1.0e6;                  // sky / nothing drawn: no particle meets it
    return float4(z, z, z, z);
}

float4 PS_Fog(float2 vpos : VPOS) : COLOR
{
    float2 pixel = vpos + 0.5;
    float z = tex2Dlod(sDepth, float4(pixel * cTarget.xy, 0, 0)).r;
    if (z >= 1.0e5)
        return float4(0, 0, 0, 0);  // the sky keeps the game's own fog / horizon
    float2 ndc = float2((pixel.x - cViewport.x) / cViewport.z * 2.0 - 1.0,
                        1.0 - (pixel.y - cViewport.y) / cViewport.w * 2.0);
    float3 v = float3((ndc.x - cProj.z) / cProj.x * z, (ndc.y - cProj.w) / cProj.y * z, z);
    float dist = length(v);
    float dz = dot(cWorldZ.xyz, v);          // height of the point above the camera (yards)
    // optical depth of exp(-h / falloff) fog from the camera to the point:
    // density at the camera * distance * (1 - e^-k) / k, k = dz / falloff
    float k = dz * cFog.y;
    float shape = abs(k) > 1.0e-3 ? (1.0 - exp(-k)) / k : 1.0 - 0.5 * k;
    float path = max(dist - cFog.z, 0.0);
    float od = cFog.x * path * shape;
    float a = (1.0 - exp(-od)) * cFog.w * cFogColor.w;
    return float4(cFogColor.rgb, saturate(a));
}

// ------------------------------------------------------------------ ground mist
// PS_Mist  a thin layer of mist lying on the ground round the player, after the
//          height fog: its density falls off within a couple of yards above the
//          player's feet and drifts in slow world-space wisps. Each view ray is
//          marched only through the part of it inside the layer and within
//          reach of the player, so the sky (looking down over it) and the far
//          distance get none. The blend state mixes the colour in by alpha.
float4 cMistV2W[3] : register(c5);  // world.i = dot(row.xyz, view) + w (w = camera world position)
float4 cMistAt     : register(c8);  // the player's feet (world xyz), time (s)
float4 cMist       : register(c9);  // density at the feet (1/yd), 1/falloff (1/yd), reach (yd), most it covers
float4 cMistColor  : register(c10); // colour (rgb), overall weight (w)

static const int   kMistSteps = 12;

float MistHash(float2 p)
{
    p = frac(p * float2(0.1031, 0.1137));
    p += dot(p, p.yx + 19.19);
    return frac((p.x + p.y) * p.x);
}

float MistNoise(float2 p)
{
    float2 i = floor(p), f = p - i;
    f = f * f * (3 - 2 * f);
    return lerp(lerp(MistHash(i), MistHash(i + float2(1, 0)), f.x),
                lerp(MistHash(i + float2(0, 1)), MistHash(i + float2(1, 1)), f.x), f.y);
}

float MistBayer2(float2 p) { p = floor(p); return frac(p.x * 0.5 + p.y * p.y * 0.75); }

float4 PS_Mist(float2 vpos : VPOS) : COLOR
{
    float2 pixel = vpos + 0.5;
    float z = min(tex2Dlod(sDepth, float4(pixel * cTarget.xy, 0, 0)).r, 1.0e5);
    float2 ndc = float2((pixel.x - cViewport.x) / cViewport.z * 2.0 - 1.0,
                        1.0 - (pixel.y - cViewport.y) / cViewport.w * 2.0);
    float3 ray = float3((ndc.x - cProj.z) / cProj.x, (ndc.y - cProj.w) / cProj.y, 1);
    float3 dw = float3(dot(cMistV2W[0].xyz, ray), dot(cMistV2W[1].xyz, ray), dot(cMistV2W[2].xyz, ray));
    float3 cam = float3(cMistV2W[0].w, cMistV2W[1].w, cMistV2W[2].w);
    float len = length(dw);
    // the ray in world space relative to the player's feet, by view z
    float3 o = cam - cMistAt.xyz;
    float top = 4.5 / cMist.y;                       // above this the layer is all but gone
    float reach = cMist.z;
    // view z where the ray is inside the layer: h(t) = o.z + dw.z * t <= top
    float t0 = 0, t1 = min(z, (length(o) + reach) / len);
    if (abs(dw.z) > 1.0e-4) {
        float tTop = (top - o.z) / dw.z;
        if (dw.z < 0) t0 = max(t0, tTop); else t1 = min(t1, tTop);
    } else if (o.z > top) {
        t1 = 0;
    }
    if (t1 <= t0)
        return float4(0, 0, 0, 0);
    float ds = (t1 - t0) / kMistSteps;
    float jitter = MistBayer2(vpos) * 0.5 + 0.25;
    float od = 0;
    float2 wind = float2(0.55, 0.3) * cMistAt.w;
    [loop] for (int i = 0; i < kMistSteps; ++i) {
        float t = t0 + (i + jitter) * ds;
        float3 p = o + dw * t;
        // below the ground the player stands on (a dip, a ditch) it thins out slowly
        float h = p.z >= 0 ? p.z : -p.z * 0.3;
        float flat = length(p.xy);
        float near = saturate((t * len - 2.0) / 6.0);               // not right in the lens
        float around = 1.0 - smoothstep(reach * 0.45, reach, flat);   // round the player
        float2 wp = (p.xy + cMistAt.xy) * 0.09 + wind * 0.09;
        float wisp = MistNoise(wp) * 0.6 + MistNoise(wp * 2.7 + 13.1) * 0.4;
        // wisps lift the layer's top a little and thin it in between
        float lift = 0.6 + 0.8 * wisp;
        float dens = cMist.x * exp(-h * cMist.y / lift) * (0.35 + 0.9 * wisp) * near * around;
        od += dens * ds * len;
    }
    float a = (1.0 - exp(-od)) * cMist.w * cMistColor.w;
    return float4(cMistColor.rgb, saturate(a));
}

// ------------------------------------------------------------------ volumetrics
// PS_Volume     half size: the air along each view ray. Sunlight scattered
//               toward the eye wherever the sun shadow atlas (lighting.cpp's,
//               the same texels the ground is shadowed with) says the air is
//               lit, so trees, towers and ridges cut it into shafts; and the
//               point lights' glow, each integrated exactly along the ray
//               through its sphere. rgb = the light added, a = the view z.
// PS_VolComposite full size: a depth-aware 4 x 4 filter of that (the march's
//               jitter pattern is 4 x 4), screen-blended over the frame.
sampler2D sShadow : register(s1);   // PS_Volume: the INTZ shadow atlas, point
sampler2D sVolume : register(s1);   // PS_VolComposite: PS_Volume's output, point

float4 cVol      : register(c7);    // density (1/yd), 1/falloff, fog base height relative to the camera, march distance
float4 cVol2     : register(c8);    // sun weight (0: no shafts), anisotropy, density left high up (0..1), cascade split (view z)
float4 cSunDir   : register(c9);    // toward the sun, view (xyz), point glow gain (w)
float4 cSunCol   : register(c10);   // the game's direct light colour (rgb), shadow map distance (w)
float4 cAtlas    : register(c11);   // 1/w, 1/h of the atlas, cascade size (texels), cascade count
float4 cLights   : register(c12);   // bias cascade 0, bias cascade 1, light count, sun phase gain
float4 cCasc[6]  : register(c13);   // per cascade: atlas texel u, v, depth = dot(row, float4(view pos, 1))
float4 cLow      : register(c19);   // PS_VolComposite: 1/w, 1/h of the volume target, strength, 0
float4 cLightPos[16] : register(c20);   // view position (yards), radius
float4 cLightCol[16] : register(c36);   // colour

static const int   kSteps    = 32;
static const float kFarZ     = 60000.0;
static const float kGlowCore = 0.7;     // yards: a light is not a point to the haze

float Bayer2(float2 p) { p = floor(p); return frac(p.x * 0.5 + p.y * p.y * 0.75); }
float Bayer4(float2 p) { return Bayer2(p * 0.5) * 0.25 + Bayer2(p); }

float4 PS_Volume(float2 vpos : VPOS) : COLOR
{
    float2 full = floor(vpos) * 2.0 + 0.5;            // the full pixel this texel stands for
    float2 uv = (full - cViewport.xy) / cViewport.zw;
    if (any(uv < 0) || any(uv > 1))
        return float4(0, 0, 0, kFarZ);
    float z = min(tex2Dlod(sDepth, float4(full * cTarget.xy, 0, 0)).r, kFarZ);
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float3 ray = float3((ndc.x - cProj.z) / cProj.x, (ndc.y - cProj.w) / cProj.y, 1);
    float len = length(ray);
    float3 dir = ray / len;
    float3 light = 0;

    if (cVol2.x > 0) {
        float zEnd = min(z, cVol.w);
        float jitter = Bayer4(vpos) + 1.0 / 32.0;
        float od = 0, lit = 0;
        [loop] for (int i = 0; i < kSteps; ++i) {
            float s = (i + jitter) / kSteps;
            float zi = zEnd * (0.5 * s + 0.5 * s * s);          // finer near the camera
            float ds = zEnd * (0.5 + s) / kSteps * len;
            float4 p = float4(ray * zi, 1);
            float above = max(dot(cWorldZ.xyz, p.xyz) - cVol.z, 0.0);
            float dens = cVol.x * (cVol2.z + (1.0 - cVol2.z) * exp(-above * cVol.y)) * ds;
            float vis = 1;
            if (zi < cSunCol.w) {
                bool far = cAtlas.w > 1.5 && zi >= cVol2.w;
                float u = far ? dot(cCasc[3], p) : dot(cCasc[0], p);
                float v = far ? dot(cCasc[4], p) : dot(cCasc[1], p);
                float d = far ? dot(cCasc[5], p) - cLights.y : dot(cCasc[2], p) - cLights.x;
                float lo = far ? cAtlas.z : 0.0;
                if (u >= lo && u < lo + cAtlas.z - 1 && v >= 0 && v < cAtlas.z - 1 && d < 1)
                    vis = d <= tex2Dlod(sShadow, float4((float2(u, v) + 0.5) * cAtlas.xy, 0, 0)).r ? 1.0 : 0.0;
            }
            lit += dens * vis * exp(-(od + 0.5 * dens));
            od += dens;
        }
        // Henyey-Greenstein relative to isotropic: the glow sits around the sun
        float g = cVol2.y, c = dot(dir, cSunDir.xyz);
        float phase = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * c, 0.01), 1.5);
        light += cSunCol.rgb * min(phase * cLights.w, 1.5) * lit * cVol2.x;
    }

    float tMax = min(z * len, 2000.0);
    int count = (int)cLights.z;
    [loop] for (int k = 0; k < 16; ++k) {
        if (k >= count)
            break;
        float3 L = cLightPos[k].xyz;
        float r2 = cLightPos[k].w * cLightPos[k].w;
        float tc = dot(L, dir);                          // the ray's closest approach
        float perp2 = max(dot(L, L) - tc * tc, 0.0);
        if (perp2 >= r2)
            continue;
        float half_ = sqrt(r2 - perp2);
        float a = max(tc - half_, 0.0), b = min(tc + half_, tMax);
        if (b <= a)
            continue;
        float h = sqrt(perp2 + kGlowCore * kGlowCore);
        float window = 1.0 - perp2 / r2;
        float glow = (atan((b - tc) / h) - atan((a - tc) / h)) / h;
        light += cLightCol[k].rgb * glow * window * window * cSunDir.w;
    }
    return float4(light, z);
}

float4 PS_VolComposite(float2 vpos : VPOS) : COLOR
{
    float2 pixel = vpos + 0.5;
    float z = min(tex2Dlod(sDepth, float4(pixel * cTarget.xy, 0, 0)).r, kFarZ);
    float2 base = floor(floor(vpos) * 0.5) - 1;        // texel t stands for full pixel 2t
    float3 sum = 0;
    float weight = 0;
    float tolerance = z * 0.05 + 0.3;
    [unroll] for (int y = 0; y < 4; ++y) {
        [unroll] for (int x = 0; x < 4; ++x) {
            float4 s = tex2Dlod(sVolume, float4((base + float2(x, y) + 0.5) * cLow.xy, 0, 0));
            float w = exp(-abs(s.a - z) / tolerance) + 1.0e-5;
            sum += s.rgb * w;
            weight += w;
        }
    }
    return float4(saturate(sum / weight * cLow.z), 1);
}

// ------------------------------------------------------------------ weather
// PS_Wet      over the solid world before the fog, while or shortly after it
//             rains: up-facing outdoor surfaces (normal from the depth)
//             darken, gather puddles, mirror the sky and what stands by them
//             (a short march through the depth), and rain drops ring on them.
// VS_Precip / PS_Precip  our own rain streaks and snow flakes, on top of the
//             client's: a box of particles that repeats around the camera in
//             world space, hidden behind geometry by the depth copy.
sampler2D sScene : register(s1);    // PS_Wet: the frame so far, linear

float4 cWetV2W[3] : register(c7);   // PS_Wet: world.i = dot(row.xyz, view); w = camera world position
float4 cWet       : register(c10);  // wetness 0..1, rain intensity now, time (s), strength
float4 cSkyCol    : register(c11);  // what puddles mirror where the screen has nothing
float4 cSunLight  : register(c12);  // direct light colour

float3 WetViewAt(float2 px)
{
    float z = tex2Dlod(sDepth, float4(px * cTarget.xy, 0, 0)).r;
    float2 ndc = float2((px.x - cViewport.x) / cViewport.z * 2.0 - 1.0,
                        1.0 - (px.y - cViewport.y) / cViewport.w * 2.0);
    return float3((ndc.x - cProj.z) / cProj.x * z, (ndc.y - cProj.w) / cProj.y * z, z);
}

float Hash(float2 p)
{
    p = frac(p * float2(0.1031, 0.1137));
    p += dot(p, p.yx + 19.19);
    return frac((p.x + p.y) * p.x);
}

float Noise(float2 p)
{
    float2 i = floor(p), f = p - i;
    f = f * f * (3 - 2 * f);
    return lerp(lerp(Hash(i), Hash(i + float2(1, 0)), f.x),
                lerp(Hash(i + float2(0, 1)), Hash(i + float2(1, 1)), f.x), f.y);
}

// One layer of drop rings on the ground: a drop per cell, each cell on its own
// clock. Returns the ring's slope (xy) and its bright crest (z).
float3 Drops(float2 wp, float t, float cell, float seed)
{
    float2 q = wp / cell;
    float2 id = floor(q) + seed;
    float phase = t * 1.6 + Hash(id) * 7.0;
    float cycle = floor(phase), age = phase - cycle;
    float keep = step(Hash(id + cycle * 0.31), cWet.y);     // fewer drops in light rain
    float2 centre = 0.25 + 0.5 * float2(Hash(id + cycle), Hash(id.yx + cycle * 1.7));
    float2 d = frac(q) - centre;
    float len = length(d);
    float x = (len - age * 0.24) * cell;
    float ring = sin(x * 60.0) * exp(-x * x * 500.0) * (1 - age) * (1 - age);
    float splash = saturate(1.0 - len * cell / 0.035) * saturate(1.0 - age * 6.0);
    return float3(d / max(len, 0.001) * ring, saturate(ring) * 0.5 + splash) * keep;
}

float4 PS_Wet(float2 vpos : VPOS) : COLOR
{
    float2 px = vpos + 0.5;
    float3 p = WetViewAt(px);
    float3 base = tex2Dlod(sScene, float4(px * cTarget.xy, 0, 0)).rgb;
    if (p.z >= 150.0)
        return float4(base, 1);
    float3 xa = WetViewAt(px + float2(1, 0)) - p, xb = p - WetViewAt(px - float2(1, 0));
    float3 ya = WetViewAt(px + float2(0, 1)) - p, yb = p - WetViewAt(px - float2(0, 1));
    float3 n = normalize(cross(abs(xa.z) < abs(xb.z) ? xa : xb, abs(ya.z) < abs(yb.z) ? ya : yb));
    if (dot(n, p) > 0)
        n = -n;
    float3 nw = float3(dot(cWetV2W[0].xyz, n), dot(cWetV2W[1].xyz, n), dot(cWetV2W[2].xyz, n));
    float3 rel = float3(dot(cWetV2W[0].xyz, p), dot(cWetV2W[1].xyz, p), dot(cWetV2W[2].xyz, p));
    float2 wp = rel.xy + float2(cWetV2W[0].w, cWetV2W[1].w);
    float up = smoothstep(0.75, 0.95, nw.z);
    float wet = cWet.x * cWet.w * saturate((150.0 - p.z) / 60.0);
    float dist = length(p);

    // puddles: the low spots of a slow noise, spreading as it keeps raining
    float low = Noise(wp * 0.17) * 0.65 + Noise(wp * 0.53) * 0.35;
    float puddle = smoothstep(0.72 - 0.2 * cWet.x, 0.80 - 0.2 * cWet.x, low) * smoothstep(0.93, 0.99, nw.z);

    float2 slope = 0;
    float crest = 0;
    if (cWet.y > 0.02 && up > 0 && dist < 40.0) {
        float3 a = Drops(wp, cWet.z, 0.55, 0.0), b = Drops(wp + 0.31, cWet.z + 0.43, 0.83, 17.0);
        float fade = saturate((40.0 - dist) / 15.0) * up;
        slope = (a.xy + b.xy) * fade;
        crest = (a.z + b.z) * fade;
    }

    // wet things are darker and a little richer
    float soak = saturate(wet * (0.45 + 0.55 * up));
    float lum = dot(base, float3(0.299, 0.587, 0.114));
    float3 col = lerp(float3(lum, lum, lum), base, 1.0 + 0.25 * soak) * (1.0 - 0.32 * soak);

    float shine = wet * up * (0.25 + 0.75 * puddle);
    if (shine > 0.005) {
        // the reflecting normal: flat in a puddle, the ground's own elsewhere
        float3 rw = normalize(lerp(nw, float3(0, 0, 1), puddle) + float3(slope * 0.7, 0));
        float3 rn = cWetV2W[0].xyz * rw.x + cWetV2W[1].xyz * rw.y + cWetV2W[2].xyz * rw.z;
        float3 V = -p / max(dist, 0.001);
        float3 R = reflect(-V, rn);
        float F = 0.04 + 0.96 * pow(1.0 - saturate(dot(rn, V)), 5);
        float3 refl = cSkyCol.rgb;
        float s = 0.3 + dist * 0.02, travelled = 0;
        [loop] for (int i = 0; i < 16; ++i) {
            travelled += s;
            float3 q = p + R * travelled;
            if (q.z < 0.3)
                break;
            float2 ndc = float2(q.x / q.z * cProj.x + cProj.z, q.y / q.z * cProj.y + cProj.w);
            if (any(abs(ndc) > 1))
                break;
            float2 qp = float2((ndc.x * 0.5 + 0.5) * cViewport.z + cViewport.x,
                               (0.5 - ndc.y * 0.5) * cViewport.w + cViewport.y);
            float zq = tex2Dlod(sDepth, float4(qp * cTarget.xy, 0, 0)).r;
            if (zq < 1.0e5 && q.z > zq && q.z - zq < s * 1.5 + 0.6) {
                refl = lerp(refl, tex2Dlod(sScene, float4(qp * cTarget.xy, 0, 0)).rgb,
                            saturate((1.0 - max(abs(ndc.x), abs(ndc.y))) * 6.0));
                break;
            }
            s *= 1.25;
        }
        col = lerp(col, refl, saturate(F + 0.06 * puddle) * shine);
    }
    col += crest * wet * (cSkyCol.rgb * 0.5 + cSunLight.rgb * 0.2);
    return float4(col, 1);
}

// --- falling rain and snow. Vertex shader registers:
float4 cPW2V[3]  : register(c0);    // view.i = dot(cPW2V[i].xyz, world position relative to the camera)
float4 cPProj    : register(c3);    // p0, p5, p8, p9
float4 cPCam     : register(c4);    // camera world position, time (s)
float4 cPBox     : register(c5);    // the repeating box (yards), 1 = snow
float4 cPVel     : register(c6);    // velocity (yd/s), streak length (yards)
float4 cPSize    : register(c7);    // half width (yards), least half width per yard of distance
// pixel shader registers:
float4 cDropCol  : register(c0);    // colour, opacity
float4 cDropTgt  : register(c1);    // 1/w, 1/h of the depth copy, 1 = snow

struct PrecipOut { float4 pos : POSITION; float4 uv : TEXCOORD0; };

PrecipOut VS_Precip(float4 v : POSITION)        // xyz = seed 0..1, w = corner 0..3
{
    float2 corner = float2(fmod(v.w, 2.0), floor(v.w * 0.5)) * 2.0 - 1.0;
    float snow = cPBox.w, t = cPCam.w;
    float speed = 0.85 + 0.3 * frac(v.x * 13.7 + v.y * 7.1);
    float3 p = v.xyz * cPBox.xyz + cPVel.xyz * t * speed;
    if (snow > 0.5)
        p.xy += float2(sin(t * 1.3 + v.x * 40.0), cos(t * 1.1 + v.y * 40.0)) * 0.45;
    // wrap into the box centred on the camera (world-anchored: moving through it)
    float3 rel = (frac((p - cPCam.xyz) / cPBox.xyz + 0.5) - 0.5) * cPBox.xyz;
    float dist = max(length(rel), 0.01);
    float width = max(cPSize.x, dist * cPSize.y);
    float3 along, side;
    float halfLen;
    if (snow > 0.5) {
        float3 toCam = -rel / dist;
        side = normalize(cross(toCam, float3(0, 0, 1)) + float3(0.0001, 0, 0));
        along = cross(side, toCam);
        halfLen = width;
    } else {
        along = normalize(cPVel.xyz);
        side = normalize(cross(along, rel) + float3(0.0001, 0, 0));
        halfLen = cPVel.w * 0.5 * speed;
    }
    float3 w = rel + side * corner.x * width + along * corner.y * halfLen;
    float3 vp = float3(dot(cPW2V[0].xyz, w), dot(cPW2V[1].xyz, w), dot(cPW2V[2].xyz, w));
    PrecipOut o;
    o.pos = float4(vp.x * cPProj.x + vp.z * cPProj.z, vp.y * cPProj.y + vp.z * cPProj.w, vp.z * 0.5, vp.z);
    // fade out toward the box's sides and right at the lens
    float edge = saturate((1.0 - length(rel.xy) / (cPBox.x * 0.5)) * 3.0) * saturate((dist - 0.8) / 1.5);
    // wider than asked for, to stay a pixel wide far away: fainter instead
    float thin = saturate(cPSize.x / width * 1.6 + 0.35);
    o.uv = float4(corner, vp.z, edge * thin);
    return o;
}

float4 PS_Precip(float4 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR
{
    float scene = tex2Dlod(sDepth, float4((vpos + 0.5) * cDropTgt.xy, 0, 0)).r;
    float soft = saturate((scene - uv.z) * 2.0);
    float shape = cDropTgt.z > 0.5 ? saturate((1.0 - length(uv.xy)) * 2.0)
                                   : saturate(1.0 - uv.x * uv.x) * saturate((1.0 - abs(uv.y)) * 2.0);
    float a = cDropCol.a * soft * shape * uv.w;
    clip(a - 0.004);
    return float4(cDropCol.rgb, a);
}
