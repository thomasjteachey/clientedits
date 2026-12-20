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
