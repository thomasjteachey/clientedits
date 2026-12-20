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
//   sMask    A8R8G8B8 cleared to white, alpha 0; a liquid draw zeroes its class
//            channel and adds its own blend alpha to a (how much of the client's
//            water shows there: low where it lets a shallow beach show through);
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
float4 cDepth    : register(c3);   // vz = B / (d - A): A, B, far limit, 1 = the client's alpha is not in the mask
float4 cV2W[3]   : register(c4);   // view -> world rows: world.i = dot(cV2W[i], float4(v, 1))
float4 cW2V[3]   : register(c7);   // world -> view rotation rows (xyz)
float4 cSun      : register(c10);  // toward the sun in view space, glint strength (0 = night / indoors)
float4 cSunCol   : register(c11);  // direct light colour, time in seconds
float4 cOpt      : register(c12);  // reflections 0/1, wave strength, fade start, fade end (yards)
float4 cAmb      : register(c13);  // ambient light colour, debug view (0 off, 1 mask, 2 thickness)
float4 cMurk     : register(c14);  // PS_Under: the water's colour (the game's fog colour under water), caustics 0..2
float4 cCount    : register(c15);  // live ripples (x), PS_Under's absorption per yard (y), world fog start, end (zw, yards)
float4 cLiquid[4] : register(c16); // the zone's water colours: ocean shallow, deep, river shallow, deep;
                                   // cLiquid[0].w = 1 when read (0: the client's own colour stands in)
// ripples: xyz = where it was made, relative to the camera (z = the water's
// surface there); w = floor(strength * 100) * 4 + age in seconds
float4 cRipple[32] : register(c20);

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

// The wave layers' turns in world xy (23, -61 and 104 degrees)
float2 WaveA(float2 p) { return float2(dot(p, float2( 0.9205,  0.3907)), dot(p, float2(-0.3907,  0.9205))); }
float2 WaveB(float2 p) { return float2(dot(p, float2( 0.4848, -0.8746)), dot(p, float2( 0.8746,  0.4848))); }
float2 WaveC(float2 p) { return float2(dot(p, float2(-0.2419,  0.9703)), dot(p, float2(-0.9703, -0.2419))); }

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

// Expanding rings behind everything that moves in the water: a moving unit
// drops one every yard or so, so they overlap into a V-shaped wake; a still one
// sends out a faint ring now and then. rel = the surface point relative to the
// camera. Returns the extra surface slope (xy), the crest height (z) and foam (w).
float4 Ripples(float3 rel)
{
    float2 slope = 0;
    float crest = 0, foam = 0;
    int count = (int)cCount.x;
    [loop] for (int i = 0; i < 32; ++i) {
        if (i >= count)
            break;
        float3 d3 = rel - cRipple[i].xyz;
        if (abs(d3.z) > 0.8)
            continue;                                   // another water level
        float k = floor(cRipple[i].w / 4.0);
        float age = cRipple[i].w - k * 4.0, strength = k / 100.0;
        float d = length(d3.xy);
        float x = d - (0.3 + age * 2.0);                // from the ring
        float fade = saturate(1.0 - age / 2.5);
        foam += saturate(1.0 - d / (0.35 + age * 0.8)) * saturate(1.0 - age / 0.7) * saturate(strength * 2 - 0.8);
        if (abs(x) > 1.0)
            continue;
        float wave = sin(x * 7.0) * exp(-x * x * 3.5) * strength * fade * fade / (1.0 + d * 0.35);
        slope += d3.xy / max(d, 0.05) * wave;
        crest += wave;
    }
    return float4(slope * 1.4, crest, saturate(foam));
}

// The water, after WoW Forever's own liquid shader (docs/FOREVER_WATER.md):
//   normals    a fine pair of wave layers near the camera, a coarse pair far
//              out (fine weight 1 - min(0.2 + d / 1000, 1)), at the liquid's
//              own strength (Forever's LiquidType data: 0.2, then 0.2);
//   fresnel    fr = (1 - N.V)^2 drives everything below;
//   colour     the zone's shallow -> deep colour (and the light's shallow ->
//              deep opacity, 0.5 -> 1 river, 0.75 -> 1 ocean) laid over the
//              refraction;
//   refraction the floor, pushed by the normal as far as the water is deep
//              relative to its distance, never onto dry land;
//   shallows   the waves and the wakes die down toward the waterline
//              (Forever's 2977220);
//   reflection 0.1 + 0.5 fr of a reflection that is itself 60 % water colour;
//   sun        diffuse on the water's colour x 0.5 lake / 1 sea, and
//              pow(N.H, 90) plus a sheen on calm water, times fr, x 2.5 lake /
//              2 sea (Forever's LiquidType floats 14 and 15; the highlight
//              also x 0.5 for the specular colour we cannot see);
//   foam       none: Forever's Water and Ocean data set its strength to 0;
//   edge       the water fades in over the first 1.2 (0.2 + 0.5 fr) yd.
float4 PS_Water(float2 vpos : VPOS) : COLOR
{
    float2 px = vpos + 0.5;
    float2 uv = px * cSize.zw;
    float4 m = tex2Dlod(sMask, float4(uv, 0, 0));
    float magma = step(m.b, 0.5);
    float ocean = step(m.g, 0.5) * (1 - magma);
    float lake  = step(m.r, 0.5) * (1 - magma) * (1 - ocean);
    clip(magma + ocean + lake - 0.5);
    // where the client's own water lets the beach show through, it is beach to
    // the player: our water fades there too, and no waves or wakes run on it
    float cov = max(m.a, cDepth.w);
    float shore = magma > 0.5 ? 1.0 : smoothstep(0.05, 0.45, cov);

    float dW = tex2Dlod(sWater, float4(uv, 0, 0)).r;
    float dO = Opaque(px);
    float3 stock = tex2Dlod(sStock, float4(uv, 0, 0)).rgb;
    float3 under = Scene(px);
    float3 pW = ViewAt(px, dW);
    bool skyBehind = IsSky(dO);
    float3 pO = ViewAt(px, dO);
    float3 upV = float3(cW2V[0].z, cW2V[1].z, cW2V[2].z);
    float dz    = skyBehind ? 1000.0 : max(pO.z - pW.z, 0.0);              // view depth through the water
    float vert  = skyBehind ? 1000.0 : max(dot(upV, pW - pO), 0.0);         // straight down
    float dist = length(pW);
    float3 rel = float3(dot(cV2W[0].xyz, pW), dot(cV2W[1].xyz, pW), dot(cV2W[2].xyz, pW));
    float3 Vw = rel / max(dist, 0.001);                                      // camera -> water, world
    float sunUp = saturate(dot(cV2W[2].xyz, cSun.xyz));

    // waves: the slope texture in four layers, each turned its own way and at
    // lengths that never line up (no grid of sparkles); a fine pair rules near
    // the camera, a coarse pair far out, as Forever blends its two bump scales
    float3 wp = rel + float3(cV2W[0].w, cV2W[1].w, cV2W[2].w);
    float t = cSunCol.w;
    float4 wa = tex2D(sWave, WaveA(wp.xy) * (1.0 / 14.0) + t * float2(0.020, 0.012));
    float4 wb = tex2D(sWave, WaveB(wp.xy) * (1.0 / 5.3) + t * float2(-0.031, 0.024));
    float4 wc = tex2D(sWave, WaveC(wp.xy) * (1.0 / 41.0) + t * float2(0.007, -0.009));
    float4 wm = tex2D(sWave, wp.xy * (1.0 / 211.0) + t * float2(0.0011, 0.0007));
    float rough = 0.8 + 0.4 * wm.b;
    float2 fine   = ((wb.xy * 2 - 1) * 0.6 + (wa.xy * 2 - 1) * 0.4) * rough;
    float2 coarse = (wa.xy * 2 - 1) * 0.5 + (wc.xy * 2 - 1) * 0.5;
    // Forever weights its fine pair 1.4 and its coarse pair 2 (ours: 0.7 and 1
    // of a texture about half as steep as its bump pair, hence the 2)
    float2 slope = lerp(fine * 0.7, coarse, min(0.2 + dist * 0.001, 1.0)) * 2.0;
    // the wave strength is the liquid's own data, as in Forever: LiquidType
    // floats 11 and 9 (shader cb1[38].w then .y), 0.2 and 0.2 for Water and
    // Ocean alike: the slope scaled, made a normal, its xy scaled again. No
    // player setting. Magma and slime keep our gentle swell.
    if (magma > 0.5) {
        slope *= 0.25;
    } else {
        slope = normalize(float3(slope * 0.2, 1)).xy * 0.2;
    }
    // the waves die down in the shallows (Forever's 2977220 bends its normal
    // back to flat there): gone at the waterline, full height once the view
    // has gone (1 + fr0) yd through the water, more of it looking down
    float fr0 = 1 - saturate(dot(upV, normalize(-pW)));
    fr0 *= fr0;
    // ... and within the first 0.4 yd straight down whatever the view: from a
    // low camera the view depth grows long over a gentle beach, and the waves
    // came back a hand's depth from the waterline
    float calm = magma > 0.5 ? 1.0 : smoothstep(0.0, 1.0 + fr0, dz * (1 - Vw.z)) * smoothstep(0.0, 0.4, vert);
    calm *= shore;
    slope *= calm;
    float4 rip = float4(0, 0, 0, 0);
    if (cCount.x > 0.5 && magma < 0.5)
        // rings and churn only where the water has fully come in: in the thin
        // edge, where our water is still half see-through, a runner's chain of
        // white churn showed as a pale column on the sand
        rip = Ripples(rel) * calm * smoothstep(0.05, 0.5, vert)
            * smoothstep(0.6, 1.0, smoothstep(0.0, 1.2 * (0.2 + 0.5 * fr0), dz) * shore);
    slope += rip.xy;
    slope = normalize(float3(slope, 1)).xy;                                  // big slopes level off
    float3 nw = normalize(float3(-slope, 1));
    float3 n = normalize(float3(dot(cW2V[0].xyz, nw), dot(cW2V[1].xyz, nw), dot(cW2V[2].xyz, nw)));
    float3 V = normalize(-pW);
    if (dot(n, V) < 0.02) n = normalize(n + V * (0.02 - dot(n, V)));   // never face away

    // Forever's fresnel term (1 - N.V)^2, from the surface's own normal
    float fr = 1 - saturate(dot(n, V));
    fr *= fr;

    // the water's own colour: the zone's shallow colour turning to its deep
    // one with depth, and the light's opacity with it. Forever multiplies its
    // colour by ambient + sun; 3.3.5's light bands already change with the
    // time of day, so that would darken them twice (night water near black).
    // Without the zone's colours, the client's frame.
    float own = cLiquid[0].w;
    float depthK = 1 - exp(-vert * (ocean > 0.5 ? 0.12 : 0.25));
    float3 shallowC = ocean > 0.5 ? cLiquid[0].rgb : cLiquid[2].rgb;
    float3 deepC    = ocean > 0.5 ? cLiquid[1].rgb : cLiquid[3].rgb;
    float3 waterC = own > 0.5 ? lerp(shallowC, deepC, depthK) : stock;
    float opacity = lerp(ocean > 0.5 ? 0.75 : 0.5, 1.0, depthK);

    // refraction: the floor, pushed by the normal as far as the water is deep
    // for its distance (never to something above the water: then straight through)
    // (and only to what lies under the surface: a push onto the dry beach
    // would ripple the shore into the water's edge)
    float bendK = saturate(dz / max(pW.z, 0.1) * 100.0 * (1.2 - fr)) * calm;
    float2 rp = px + nw.xy * 0.1 * bendK * cViewport.w * (1 - magma);
    float dr = Opaque(rp);
    bool wet = IsSky(dr) || (ViewZ(dr) > pW.z && dot(upV, pW - ViewAt(rp, dr)) > 0.02);
    rp = (InViewport(rp) && wet) ? rp : px;
    float3 refr = Scene(rp);
    float3 body = magma > 0.5 ? stock : lerp(refr, waterC, opacity * (1 - 0.1 * fr));

    // reflection: march the reflected ray through the depth buffer; off the
    // screen, unfound or steeply up (Forever: only rays within 60 degrees of
    // level), the sky
    float3 R = reflect(-V, n);
    float Rup = dot(cV2W[2].xyz, R);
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
                float level = saturate((0.75 - Rup * Rup) / 0.75);
                refl = lerp(sky, Scene(qp), saturate(min(e.x, e.y)) * level);
                break;
            }
            s *= 1.22;
        }
    }
    float3 col;
    if (magma > 0.5) {
        col = lerp(body, refl, fr * 0.1);
    } else {
        refl = lerp(refl, waterC, 0.6);                       // Forever: reflections lean to the water's colour
        col = lerp(body, refl, 0.1 + 0.5 * fr);
        col += saturate(dot(nw, float3(dot(cV2W[0].xyz, cSun.xyz), dot(cV2W[1].xyz, cSun.xyz), sunUp)))
             * (ocean > 0.5 ? 1.0 : 0.5) * cSunCol.rgb * waterC * cSun.w;   // the sun on the water's own colour
                                                                         // (LiquidType float 14: 0.5 Water, 1 Ocean)
    }

    // the sun's highlight: broad (power 90) and strongest at grazing angles,
    // plus a sheen on calm stretches, at the liquid's own strength
    // (LiquidType float 15: 2.5 Water, 2 Ocean; Forever multiplies it by a
    // specular colour we cannot see, so ours keeps its old level at the sea:
    // x 0.5, and the lake 1.25 times the sea's, as in the data)
    float3 H = normalize(cSun.xyz + V);
    float glint = magma > 0.5 ? pow(saturate(dot(n, H)), 60) * 0.25
                              : (pow(saturate(dot(n, H)), 90) + max(nw.z - 0.8, 0)) * fr * (ocean > 0.5 ? 2.0 : 2.5) * 0.5;
    col += glint * cSun.w * cSunCol.rgb;

    // no shore foam: Forever adds foam over the band where the water is
    // shallower than 2.5 (0.2 + 0.5 fr) yd along the view, times LiquidType
    // float 1, which is 0 for Water and Ocean (Debug 2 still shows the band)
    float4 wf = tex2D(sWave, wp.xy * 0.45 + t * float2(0.045, 0.028) - slope * 0.15);
    float band = 1 - smoothstep(0.0, 2.5 * (0.2 + 0.5 * fr), dz * (1 - Vw.z));
    float3 light = saturate(cAmb.rgb + cSunCol.rgb * 0.6 * cSun.w);
    // ripple crests catch the light; the churn right behind a swimmer is white
    col += light * saturate(rip.z) * 0.22;
    col = lerp(col, light * 0.95, rip.w * (0.35 + 0.5 * wf.b));

    // the edge: the water fades in over the first 1.2 (0.2 + 0.5 fr) yd of depth
    float edge = magma > 0.5 ? saturate(vert / 0.12) : smoothstep(0.0, 1.2 * (0.2 + 0.5 * fr), dz) * shore;
    col = lerp(under, col, edge);

    // the world's fog over our own colours (the client's frame has it already)
    float fogK = saturate((dist - cCount.z) / max(cCount.w - cCount.z, 1.0));
    col = lerp(col, cMurk.rgb, fogK * own * (1 - magma));

    // far water goes back to the client's own (its fog is in it)
    col = lerp(col, stock, smoothstep(cOpt.z, cOpt.w, pW.z));

    if (cAmb.w > 2.5)
        col = float3(cov, shore, calm);
    else if (cAmb.w > 0.5)
        col = cAmb.w > 1.5 ? float3(saturate(dz / 10.0), saturate(vert / 3.0), saturate(band * (1 - magma)))
                           : float3(lake, ocean, magma);
    return float4(col, 1);
}

// ------------------------------------------------------------- under water
// The camera under water (the client's other liquid call, 0x4F91B0): over the
// whole world viewport.
//   the surface from below: inside Snell's window what is above (bent by the
//     waves, with the sun in it), outside it the dark of total reflection;
//   the floor and everything under the surface: caustics on what faces up, a
//     slight shimmer, and a depth haze toward the water's own colour (red gone
//     first).
float4 PS_Under(float2 vpos : VPOS) : COLOR
{
    float2 px = vpos + 0.5;
    clip(InViewport(px) ? 1 : -1);
    float2 uv = px * cSize.zw;
    float3 m = tex2Dlod(sMask, float4(uv, 0, 0)).rgb;
    bool surface = min(min(m.r, m.g), m.b) < 0.5;
    float t = cSunCol.w;
    float3 cam = float3(cV2W[0].w, cV2W[1].w, cV2W[2].w);
    float3 sunW = float3(dot(cV2W[0].xyz, cSun.xyz), dot(cV2W[1].xyz, cSun.xyz), dot(cV2W[2].xyz, cSun.xyz));
    float3 murk = cMurk.rgb;
    float3 col;
    float dist;

    if (surface) {
        float3 p = ViewAt(px, tex2Dlod(sWater, float4(uv, 0, 0)).r);
        dist = length(p);
        float3 rel = float3(dot(cV2W[0].xyz, p), dot(cV2W[1].xyz, p), dot(cV2W[2].xyz, p));
        float3 wp = rel + cam;
        float3 dir = rel / max(dist, 0.001);
        float4 wa = tex2D(sWave, WaveA(wp.xy) * (1.0 / 9.0) + t * float2(0.028, 0.017));
        float4 wb = tex2D(sWave, WaveB(wp.xy) * (1.0 / 3.7) + t * float2(-0.043, 0.033));
        float2 slope = ((wa.xy * 2 - 1) * 0.6 + (wb.xy * 2 - 1) * 0.4) * cOpt.y * saturate(1.4 - dist / 120.0);
        float3 n = normalize(float3(-slope * 1.3, 1));
        float window = smoothstep(0.56, 0.74, dot(dir, n));     // the critical angle: cos 48.6 deg = 0.66
        float2 bend = px + slope * 70.0 * (cSize.y / 1080.0);
        float3 above = lerp(Scene(InViewport(bend) ? bend : px), tex2Dlod(sStock, float4(uv, 0, 0)).rgb, 0.3);
        float glint = pow(saturate(dot(normalize(dir + float3(slope * 0.8, 0)), sunW)), 90);
        above += glint * cSun.w * cSunCol.rgb * 1.4;
        float3 inner = murk * 0.7 + tex2Dlod(sStock, float4(uv, 0, 0)).rgb * 0.15;
        col = lerp(inner, above, window);
        col += window * (1 - window) * cSunCol.rgb * 0.25;       // the bright rim of the window
    } else {
        float2 wob = float2(sin(px.y * 0.031 + t * 1.7), cos(px.x * 0.027 + t * 1.3)) * 1.6 * (cSize.y / 1080.0);
        float d = Opaque(px);
        bool sky = IsSky(d);
        float3 p = ViewAt(px, d);
        dist = sky ? 200.0 : length(p);
        float2 sp = InViewport(px + wob) ? px + wob * saturate(dist / 8.0) : px;
        col = tex2Dlod(sStock, float4(sp * cSize.zw, 0, 0)).rgb;
        if (!sky && cMurk.w > 0 && dist < 60.0) {
            // the surface normal from the depth's neighbours (the nearer of
            // each pair, so edges do not smear)
            float3 xa = ViewAt(px + float2(1, 0), Opaque(px + float2(1, 0))) - p;
            float3 xb = p - ViewAt(px - float2(1, 0), Opaque(px - float2(1, 0)));
            float3 ya = ViewAt(px + float2(0, 1), Opaque(px + float2(0, 1))) - p;
            float3 yb = p - ViewAt(px - float2(0, 1), Opaque(px - float2(0, 1)));
            float3 nv = normalize(cross(abs(xa.z) < abs(xb.z) ? xa : xb, abs(ya.z) < abs(yb.z) ? ya : yb));
            if (dot(nv, p) > 0)
                nv = -nv;                                        // toward the camera
            float up = dot(cV2W[2].xyz, nv);
            float3 wp = float3(dot(cV2W[0], float4(p, 1)), dot(cV2W[1], float4(p, 1)), dot(cV2W[2], float4(p, 1)));
            float2 cuv = wp.xy * 0.12 + wp.z * 0.05;
            float lod = saturate(dist / 45.0) * 3.0;
            float2 a = tex2Dlod(sWave, float4(cuv + t * float2(0.031, 0.017), 0, lod)).xy;
            float2 b = tex2Dlod(sWave, float4(cuv * 1.37 - t * float2(0.022, 0.033), 0, lod)).xy;
            float web = pow(saturate(1.0 - abs(a.x + a.y - b.x - b.y) * 1.7), 4);
            float atten = saturate(1.0 - dist / 60.0) * saturate(up * 1.6 - 0.2) * cSun.w * cMurk.w;
            col += (web - 0.18) * atten * (col * 0.45 + cSunCol.rgb * 0.035);
        }
    }
    float3 through = exp(-dist * cCount.y * float3(1.7, 1.0, 0.8));
    col = lerp(murk, col, through);
    return float4(col, 1);
}
