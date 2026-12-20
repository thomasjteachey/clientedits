// water_shaders.hlsl - the water pass (water.cpp). Compiled by
// scripts\build_water_shaders.bat into water_shaders.h (vs_3_0 / ps_3_0).
//
// Inputs, all the back buffer's size:
//   sScene   the frame just before the first liquid draw (what lies under and
//            around the water), linear
//   sStock   the frame after the client's own liquid (its tint, texture,
//            animation: the identity of each liquid), point
//   sOpaque  R32F: the depth buffer before the liquid (0..1, as drawn), point
//   sWater   INTZ: that depth with the liquid surfaces drawn into it, point
//   sMask    A8R8G8B8 cleared to white; a liquid draw zeroes its class channel:
//            r = water (lakes, rivers, WMO pools), g = ocean, b = magma / slime
//   sWave    our tiling wave texture: xy = surface slope (0.5 bias), b = foam
//            noise; wraps, mipmapped
// The view is the client's: x right, y up, z forward (yards), camera at 0.

sampler2D sScene  : register(s0);
sampler2D sStock  : register(s1);
sampler2D sOpaque : register(s2);
sampler2D sWater  : register(s3);
sampler2D sMask   : register(s4);
sampler2D sWave   : register(s5);

float4 cSize     : register(c0);   // w, h, 1/w, 1/h
float4 cViewport : register(c1);   // the world viewport: x, y, w, h (pixels)
float4 cProj     : register(c2);   // ndc.x = vx/vz * p0 + p8, ndc.y = vy/vz * p5 + p9
float4 cDepth    : register(c3);   // vz = B / (d - A): A, B, far limit, 0
float4 cV2W[3]   : register(c4);   // view -> world rows: world.i = dot(cV2W[i], float4(v, 1))
float4 cW2V[3]   : register(c7);   // world -> view rotation rows (xyz)
float4 cSun      : register(c10);  // toward the sun in view space, glint strength (0 = night / indoors)
float4 cSunCol   : register(c11);  // direct light colour, time in seconds
float4 cOpt      : register(c12);  // reflections 0/1, wave strength, fade start, fade end (yards)
float4 cAmb      : register(c13);  // ambient light colour, debug view (0 off, 1 mask, 2 thickness)

// ------------------------------------------------------------------ helpers

float ViewZ(float d)
{
    return cDepth.y / (d - cDepth.x);
}

bool IsSky(float d)
{
    float z = ViewZ(d);
    return d >= 0.999999 || !(z > 0) || z > cDepth.z;
}

float2 PixelToNdc(float2 px)
{
    return float2((px.x - cViewport.x) / cViewport.z * 2.0 - 1.0,
                  1.0 - (px.y - cViewport.y) / cViewport.w * 2.0);
}

float2 NdcToPixel(float2 ndc)
{
    return float2((ndc.x * 0.5 + 0.5) * cViewport.z + cViewport.x,
                  (0.5 - ndc.y * 0.5) * cViewport.w + cViewport.y);
}

float3 ViewAt(float2 px, float d)
{
    float z = ViewZ(d);
    float2 ndc = PixelToNdc(px);
    return float3((ndc.x - cProj.z) / cProj.x * z, (ndc.y - cProj.w) / cProj.y * z, z);
}

float2 ViewToPixel(float3 v)
{
    return NdcToPixel(float2(v.x / v.z * cProj.x + cProj.z, v.y / v.z * cProj.y + cProj.w));
}

bool InViewport(float2 px)
{
    return px.x >= cViewport.x && px.y >= cViewport.y &&
           px.x < cViewport.x + cViewport.z && px.y < cViewport.y + cViewport.w;
}

float3 Scene(float2 px)  { return tex2Dlod(sScene, float4(px * cSize.zw, 0, 0)).rgb; }
float  Opaque(float2 px) { return tex2Dlod(sOpaque, float4(px * cSize.zw, 0, 0)).r; }

float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }

// The sky's colour for reflections that leave the screen: the sky pixels along
// the top of the view; none there (looking down), the light's colours.
float3 SkyColour(float3 stock)
{
    float3 acc = 0;
    float n = 0;
    [unroll] for (int i = 0; i < 8; ++i) {
        float2 p = float2(cViewport.x + (i + 0.5) / 8.0 * cViewport.z, cViewport.y + 0.04 * cViewport.w);
        float w = IsSky(Opaque(p)) ? 1.0 : 0.0;
        acc += Scene(p) * w;
        n += w;
    }
    float3 light = saturate(cAmb.rgb * 0.8 + cSunCol.rgb * 0.5);
    return n > 0 ? acc / n : lerp(stock, light, 0.5);
}

// ------------------------------------------------------------------ shaders

float4 VS(float4 pos : POSITION) : POSITION
{
    return pos;
}

// The depth before the liquid: into R32F (for sOpaque) and as depth into our
// own INTZ buffer, which the liquid draws are then drawn into.
struct DepthOut { float4 c : COLOR0; float d : DEPTH; };
DepthOut PS_CopyDepth(float2 vpos : VPOS)
{
    DepthOut o;
    float d = tex2Dlod(sScene, float4((vpos + 0.5) * cSize.zw, 0, 0)).r;   // s0 = the game's INTZ here
    o.c = float4(d, d, d, d);
    o.d = d;
    return o;
}

float4 PS_Water(float2 vpos : VPOS) : COLOR
{
    float2 px = vpos + 0.5;
    float2 uv = px * cSize.zw;
    float3 m = tex2Dlod(sMask, float4(uv, 0, 0)).rgb;
    float magma = step(m.b, 0.5);
    float ocean = step(m.g, 0.5) * (1 - magma);
    float lake  = step(m.r, 0.5) * (1 - magma) * (1 - ocean);
    clip(magma + ocean + lake - 0.5);

    float dW = tex2Dlod(sWater, float4(uv, 0, 0)).r;
    float dO = Opaque(px);
    float3 stock = tex2Dlod(sStock, float4(uv, 0, 0)).rgb;
    float3 under = Scene(px);
    float3 pW = ViewAt(px, dW);
    bool skyBehind = IsSky(dO);
    float3 pO = ViewAt(px, dO);
    float3 upV = float3(cW2V[0].z, cW2V[1].z, cW2V[2].z);
    float thick = skyBehind ? 1000.0 : max(length(pO) - length(pW), 0.0);    // along the view ray
    float vert  = skyBehind ? 1000.0 : max(dot(upV, pW - pO), 0.0);         // straight down
    float dist = pW.z;

    // waves: two layers of the slope texture drifting apart, in world xy
    float3 wp = float3(dot(cV2W[0], float4(pW, 1)), dot(cV2W[1], float4(pW, 1)), dot(cV2W[2], float4(pW, 1)));
    float t = cSunCol.w;
    float4 wa = tex2D(sWave, wp.xy * (1.0 / 14.0) + t * float2(0.020, 0.012));
    float4 wb = tex2D(sWave, wp.xy * (1.0 / 5.3) + t * float2(-0.031, 0.024));
    float4 wf = tex2D(sWave, wp.xy * 0.45 + t * float2(0.045, 0.028));
    float amp = cOpt.y * (ocean > 0.5 ? 1.25 : magma > 0.5 ? 0.25 : 0.9) * saturate(1.4 - dist / 350.0);
    float2 slope = ((wa.xy * 2 - 1) * 0.6 + (wb.xy * 2 - 1) * 0.4) * amp;
    float3 nw = normalize(float3(-slope, 1));
    float3 n = normalize(float3(dot(cW2V[0].xyz, nw), dot(cW2V[1].xyz, nw), dot(cW2V[2].xyz, nw)));
    float3 V = normalize(-pW);
    if (dot(n, V) < 0.02) n = normalize(n + V * (0.02 - dot(n, V)));   // never face away

    // refraction: what lies under the surface, bent by the waves (never
    // something above the water: then straight through)
    float2 bend = slope * 45.0 * (cSize.y / 1080.0) * saturate(vert / 1.5) / max(1.0, dist / 25.0);
    float2 rp = px + bend * (1 - magma);
    float zr = ViewZ(Opaque(rp));
    rp = (zr > pW.z || IsSky(Opaque(rp))) ? rp : px;
    float3 refr = Scene(rp);

    // depth colour: clear in the shallows, the liquid's own colour (the
    // client's, as it drew it) in the deep
    float l = Luma(stock);
    float3 tint = lerp(float3(1, 1, 1), stock / max(l, 0.04), 0.45);
    float absorb = ocean > 0.5 ? 0.09 : 0.2;
    float deep = 1 - exp(-thick * absorb);
    float3 body = magma > 0.5 ? stock : lerp(refr * tint, stock, saturate(deep * 1.08));

    // reflection: march the reflected ray through the depth buffer; off the
    // screen or unfound, the sky
    float3 R = reflect(-V, n);
    float3 sky = SkyColour(stock);
    float3 refl = sky;
    if (cOpt.x > 0.5 && magma < 0.5 && R.z > -0.5) {
        float s = 0.35 + dist * 0.01;
        float travelled = 0;
        [loop] for (int i = 0; i < 22; ++i) {
            travelled += s;
            float3 q = pW + R * travelled;
            if (q.z < 0.3) break;
            float2 qp = ViewToPixel(q);
            if (!InViewport(qp)) break;
            float dq = Opaque(qp);
            float zq = ViewZ(dq);
            if (!IsSky(dq) && q.z > zq && q.z - zq < s * 1.5 + 0.6) {
                float2 e = min(qp - cViewport.xy, cViewport.xy + cViewport.zw - qp) / (0.08 * cViewport.zw);
                refl = lerp(sky, Scene(qp), saturate(min(e.x, e.y)));
                break;
            }
            s *= 1.22;
        }
    }
    float NdotV = saturate(dot(n, V));
    float F = 0.02 + 0.98 * pow(1 - NdotV, 5);
    float reflW = magma > 0.5 ? F * 0.15 : F * (ocean > 0.5 ? 0.9 : 0.8);
    float3 col = lerp(body, refl, reflW);

    // the sun's glint
    float3 H = normalize(cSun.xyz + V);
    float glint = magma > 0.5 ? pow(saturate(dot(n, H)), 60) * 0.25 : pow(saturate(dot(n, H)), 450) * 2.2;
    col += glint * cSun.w * cSunCol.rgb;

    // foam along the shore, broken up by the noise, lit by the zone's light
    float shore = 1 - saturate(vert / (ocean > 0.5 ? 1.1 : 0.7));
    float foam = saturate((shore * (0.55 + 0.9 * wf.b) - 0.55) * 3.0) * (1 - magma) * 0.75;
    float3 light = saturate(cAmb.rgb + cSunCol.rgb * 0.7);
    col = lerp(col, light * 0.95, foam);

    // a soft edge where the surface meets the shore
    float edge = saturate(vert / (magma > 0.5 ? 0.12 : 0.2));
    col = lerp(under, col, edge);

    // far water goes back to the client's own (its fog is in it)
    col = lerp(col, stock, smoothstep(cOpt.z, cOpt.w, dist));

    if (cAmb.w > 0.5)
        col = cAmb.w > 1.5 ? float3(saturate(thick / 10.0), saturate(vert / 3.0), foam)
                           : float3(lake, ocean, magma);
    return float4(col, 1);
}
