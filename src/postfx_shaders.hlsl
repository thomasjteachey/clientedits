// postfx_shaders.hlsl - the post-world image pass (postfx.cpp): edge
// anti-aliasing and contrast-limited sharpening in one full-screen draw, on a
// copy of the frame taken after the world (and the client's own full-screen
// glow) and before the UI. Compiled by scripts\build_postfx_shaders.bat into
// postfx_shaders.h.
//
// Anti-aliasing (the idea behind FXAA-class filters, written for this pass):
//   1. Luma contrast in the 4-neighbourhood; low contrast = no edge, leave it.
//   2. The edge runs horizontally or vertically, whichever 3x3 gradient is
//      stronger; the pixel's partner across the edge is the steeper side.
//   3. Walk along the edge both ways, sampling between the pixel and its
//      partner (bilinear = their average), until the average departs from the
//      edge's own; the nearer end tells how far the pixel sits along a stair
//      step, i.e. how much of its partner's colour it should take.
//   4. Lone bright/dark pixels (no long edge) get a 3x3 low-pass blend instead.
//   5. One bilinear tap, shifted toward the partner by that fraction.
// Sharpening: unsharp mask against the 4-neighbour average, full strength on
// faint detail and fading to nothing as the local contrast nears 0.5, with any
// overshoot held to half the local range (no halos); skipped on pixels the AA
// just softened.
//
// No `break` in the edge walk: fxc 10 cut the unrolled walk short with one
// (every walk stopped after its first step); the done flags gate it instead.

sampler2D Frame : register(s0);

float4 cTexel  : register(c0);   // 1/w, 1/h, w, h
float4 cParams : register(c1);   // x: AA on, y: sharpen amount, z: edge threshold, w: sub-pixel amount

struct VSOut { float4 pos : POSITION; float2 uv : TEXCOORD0; };

// Full-screen triangle; the vertex carries clip xy in .xy and uv in .zw (the
// C++ side bakes D3D9's half-texel offset into the positions).
VSOut VS(float4 p : POSITION)
{
    VSOut o;
    o.pos = float4(p.xy, 0.5, 1.0);
    o.uv = p.zw;
    return o;
}

float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float3 Tap(float2 uv) { return tex2Dlod(Frame, float4(uv, 0, 0)).rgb; }
float LumaAt(float2 uv) { return Luma(Tap(uv)); }

static const int   kSteps = 10;
static const float kStride[kSteps] = { 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 4.0, 8.0 };

float4 PS(float2 uv : TEXCOORD0) : COLOR
{
    float2 px = cTexel.xy;
    float3 cM = Tap(uv);
    float3 cN = Tap(uv + float2(0, -px.y));
    float3 cS = Tap(uv + float2(0,  px.y));
    float3 cW = Tap(uv + float2(-px.x, 0));
    float3 cE = Tap(uv + float2( px.x, 0));
    float lM = Luma(cM), lN = Luma(cN), lS = Luma(cS), lW = Luma(cW), lE = Luma(cE);

    float lMin = min(lM, min(min(lN, lS), min(lW, lE)));
    float lMax = max(lM, max(max(lN, lS), max(lW, lE)));
    float range = lMax - lMin;

    // ---- sharpening (also the result for every non-edge pixel): strongest
    // on faint texture detail, fading out as the local contrast nears 0.5, and
    // never more than half the local range past it - so no halos on edges.
    float3 avg4 = (cN + cS + cW + cE) * 0.25;
    float3 lo = min(min(min(cN, cS), min(cW, cE)), cM);
    float3 hi = max(max(max(cN, cS), max(cW, cE)), cM);
    float amp = cParams.y * saturate(1 - range * 2);
    float3 over = (hi - lo) * 0.5;
    float3 sharp = saturate(clamp(cM + (cM - avg4) * amp, lo - over, hi + over));

    bool edge = cParams.x > 0.5 && range >= max(cParams.z, lMax * 0.125);
    if (!edge)
        return float4(sharp, 1);

    float lNW = LumaAt(uv + float2(-px.x, -px.y));
    float lNE = LumaAt(uv + float2( px.x, -px.y));
    float lSW = LumaAt(uv + float2(-px.x,  px.y));
    float lSE = LumaAt(uv + float2( px.x,  px.y));

    // 2. orientation: second differences across rows vs across columns
    float acrossRows = abs(lNW - 2 * lN + lNE) + 2 * abs(lW - 2 * lM + lE) + abs(lSW - 2 * lS + lSE);
    float acrossCols = abs(lNW - 2 * lW + lSW) + 2 * abs(lN - 2 * lM + lS) + abs(lNE - 2 * lE + lSE);
    bool horizontal = acrossCols >= acrossRows;     // the edge line runs along x

    float lNeg = horizontal ? lN : lW;              // partner candidates
    float lPos = horizontal ? lS : lE;
    float gNeg = abs(lNeg - lM), gPos = abs(lPos - lM);
    bool towardNeg = gNeg >= gPos;
    float partner = towardNeg ? lNeg : lPos;
    float gradient = max(gNeg, gPos);

    float2 across = horizontal ? float2(0, px.y) : float2(px.x, 0);
    float2 along  = horizontal ? float2(px.x, 0) : float2(0, px.y);
    if (towardNeg) across = -across;

    // 3. walk along the edge, between the pixel and its partner
    float2 mid = uv + across * 0.5;
    float lEdge = (lM + partner) * 0.5;
    float limit = gradient * 0.25;
    float2 pA = mid - along, pB = mid + along;
    float dA = LumaAt(pA) - lEdge, dB = LumaAt(pB) - lEdge;
    bool doneA = abs(dA) >= limit, doneB = abs(dB) >= limit;
    [unroll] for (int i = 1; i < kSteps; ++i) {
        if (!doneA) { pA -= along * kStride[i]; dA = LumaAt(pA) - lEdge; doneA = abs(dA) >= limit; }
        if (!doneB) { pB += along * kStride[i]; dB = LumaAt(pB) - lEdge; doneB = abs(dB) >= limit; }
    }
    float distA = horizontal ? (uv.x - pA.x) : (uv.y - pA.y);
    float distB = horizontal ? (pB.x - uv.x) : (pB.y - uv.y);
    bool nearA = distA < distB;
    float dist = min(distA, distB);
    float span = distA + distB;
    // Only the end whose luma moved the same way as this pixel (relative to
    // the edge average) is the step this pixel belongs to.
    bool mSide = (lM - lEdge) < 0;
    bool endOk = ((nearA ? dA : dB) < 0) != mSide;
    float edgeBlend = endOk ? (0.5 - dist / span) : 0;

    // 4. sub-pixel: how far the pixel stands out of its 3x3 neighbourhood
    float l3 = (2 * (lN + lS + lW + lE) + (lNW + lNE + lSW + lSE)) / 12.0;
    float sub = saturate(abs(l3 - lM) / range);
    sub = smoothstep(0, 1, sub);
    float subBlend = sub * sub * cParams.w;

    float blend = max(edgeBlend, subBlend);
    return float4(Tap(uv + across * blend), 1);
}

// ===================================================================== grading
// The image half that runs before the anti-aliasing (postfx.cpp RunPass): bloom,
// auto exposure, colour grading and the filmic curve, all in one full-screen
// draw (PS_Grade) fed by a small bloom chain and a 1x1 exposure pair.
//
// The client draws an 8-bit, display-gamma frame, so there is no real HDR to
// tone map: the curve works on what is there. Linear = gamma 2.2. The bloom
// and the exposure can push linear values past 1; the shoulder rolls them off
// instead of clipping, and the contrast curve (a sigmoid around grey, in gamma
// space, on luminance so hues stay put) gives the toe and the punch.
//
// Exposure is transient only: display = scene * (now / adapted)^strength, so a
// scene the eye has settled into looks exactly as the artists lit it; walking
// into a cave starts too dark and opens up, walking out starts too bright.

sampler2D BloomTex : register(s1);
sampler2D LumNow   : register(s2);
sampler2D LumAdapt : register(s3);

float4 gFlags  : register(c0);   // x: tone curve on, y: grade strength (0 off), z: bloom gain (0 off), w: exposure on
float4 gAmb    : register(c1);   // the zone's ambient light as a tint (luminance 1)
float4 gDir    : register(c2);   // the zone's direct (sun/moon) light as a tint
float4 gTone   : register(c3);   // x: contrast power, y: shoulder knee (linear), z: exposure strength, w: log2 min exposure
float4 gTone2  : register(c4);   // x: log2 max exposure, y: brightness offset, z: contrast gain (1 = none)

static const float3 kLumaW = float3(0.2126, 0.7152, 0.0722);

float3 ToLin(float3 c) { return pow(max(c, 0), 2.2); }
float3 ToGamma(float3 c) { return pow(max(c, 0), 1.0 / 2.2); }

float4 PS_Grade(float2 uv : TEXCOORD0) : COLOR
{
    float3 lin = ToLin(tex2Dlod(Frame, float4(uv, 0, 0)).rgb);

    if (gFlags.z > 0)
        lin += tex2Dlod(BloomTex, float4(uv, 0, 0)).rgb * gFlags.z;

    if (gFlags.w > 0) {
        float now = tex2Dlod(LumNow, float4(0.5, 0.5, 0, 0)).r;
        float ad  = tex2Dlod(LumAdapt, float4(0.5, 0.5, 0, 0)).r;
        lin *= exp2(clamp((now - ad) * gTone.z, gTone.w, gTone2.x));
    }

    if (gFlags.y > 0) {
        // split toning from the zone's own light: shadows lean toward the
        // ambient colour, lit areas toward the sun's (Duskwood blue, Tanaris
        // gold), then a little vibrance on the duller colours
        float L = dot(lin, kLumaW);
        float3 tint = lerp(gAmb.rgb, gDir.rgb, smoothstep(0.03, 0.5, L));
        lin *= lerp(float3(1, 1, 1), tint, gFlags.y);
        float mx = max(lin.r, max(lin.g, lin.b)), mn = min(lin.r, min(lin.g, lin.b));
        float sat = (mx - mn) / max(mx, 1e-4);
        float L2 = dot(lin, kLumaW);
        lin = max(lerp(L2.xxx, lin, 1 + 0.35 * gFlags.y * (1 - sat)), 0);
    }

    float3 g;
    if (gFlags.x > 0) {
        // shoulder: soft roll-off above the knee, on luminance (hue kept), with
        // the brightest values drifting toward white as film does
        float L = dot(lin, kLumaW);
        float k = gTone.y;
        float Lr = L <= k ? L : k + (1 - k) * (1 - exp(-(L - k) / (1 - k)));
        lin *= L > 1e-5 ? Lr / L : 1;
        float m = max(lin.r, max(lin.g, lin.b));
        if (m > 1)
            lin = lerp(lin / m, float3(1, 1, 1), saturate(m - 1));
        g = ToGamma(lin);
        // contrast: a sigmoid around mid grey on luminance (0 and 1 stay put)
        float Lg = saturate(dot(g, kLumaW));
        float p = gTone.x;
        float a = pow(Lg, p), b = pow(1 - Lg, p);
        float Lc = a / max(a + b, 1e-5);
        g *= Lg > 1e-4 ? Lc / Lg : 1;
    } else {
        g = ToGamma(lin);
    }
    // the player's brightness and contrast, on the finished picture
    g = (saturate(g) - 0.5) * gTone2.z + 0.5 + gTone2.y;
    return float4(saturate(g), 1);
}

// ---------------------------------------------------------------- bloom chain
float4 cSrcTexel : register(c0);   // source 1/w, 1/h
float4 cBloom    : register(c1);   // x: threshold (linear), y: knee

// full frame -> half size: average of 4 taps, keep only what is over the threshold
float4 PS_Prefilter(float2 uv : TEXCOORD0) : COLOR
{
    float2 h = cSrcTexel.xy * 0.5;
    float3 c = tex2Dlod(Frame, float4(uv + float2(-h.x, -h.y), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2( h.x, -h.y), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2(-h.x,  h.y), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2( h.x,  h.y), 0, 0)).rgb;
    float3 lin = ToLin(c * 0.25);
    float br = max(lin.r, max(lin.g, lin.b));
    float knee = cBloom.y;
    float soft = clamp(br - cBloom.x + knee, 0, 2 * knee);
    soft = soft * soft / (4 * knee + 1e-4);
    float w = max(soft, br - cBloom.x) / max(br, 1e-4);
    return float4(lin * w, 1);
}

// one level down (dual filter): centre x4 + four diagonal taps
float4 PS_Down(float2 uv : TEXCOORD0) : COLOR
{
    float2 h = cSrcTexel.xy;
    float3 c = tex2Dlod(Frame, float4(uv, 0, 0)).rgb * 4 +
               tex2Dlod(Frame, float4(uv + float2(-h.x, -h.y), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2( h.x, -h.y), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2(-h.x,  h.y), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2( h.x,  h.y), 0, 0)).rgb;
    return float4(c / 8, 1);
}

// one level up (tent), added onto the level below by the blend state
float4 PS_Up(float2 uv : TEXCOORD0) : COLOR
{
    float2 h = cSrcTexel.xy;
    float3 c = tex2Dlod(Frame, float4(uv + float2(-2 * h.x, 0), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2( 2 * h.x, 0), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2(0, -2 * h.y), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2(0,  2 * h.y), 0, 0)).rgb +
              (tex2Dlod(Frame, float4(uv + float2(-h.x, -h.y), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2( h.x, -h.y), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2(-h.x,  h.y), 0, 0)).rgb +
               tex2Dlod(Frame, float4(uv + float2( h.x,  h.y), 0, 0)).rgb) * 2;
    return float4(c / 12, 1);
}

// --------------------------------------------------------------- exposure
float4 cAdapt : register(c0);   // x: seconds since last frame, y: darkening time, z: brightening time, w: history valid

// full frame -> 32x32 of log2 luminance (16 taps per cell)
float4 PS_Lum(float2 uv : TEXCOORD0) : COLOR
{
    float s = 0;
    [unroll] for (int y = 0; y < 4; ++y)
        [unroll] for (int x = 0; x < 4; ++x) {
            float2 o = (float2(x, y) - 1.5) * (1.0 / 128.0);
            s += log2(dot(ToLin(tex2Dlod(Frame, float4(uv + o, 0, 0)).rgb), kLumaW) + 0.002);
        }
    return float4(s / 16, 0, 0, 1);
}

// 32x32 -> 1x1, weighted toward the centre of the screen (where the eye is)
float4 PS_Avg(float2 uv : TEXCOORD0) : COLOR
{
    float s = 0, wsum = 0;
    [loop] for (int y = 0; y < 32; ++y)
        [loop] for (int x = 0; x < 32; ++x) {
            float2 p = (float2(x, y) + 0.5) / 32.0;
            float2 d = p - 0.5;
            float w = 1.25 - dot(d, d) * 2;
            s += tex2Dlod(Frame, float4(p, 0, 0)).r * w;
            wsum += w;
        }
    return float4(s / wsum, 0, 0, 1);
}

// the eye: move the adapted value toward the current one, slower into the dark
float4 PS_Adapt(float2 uv : TEXCOORD0) : COLOR
{
    float now = tex2Dlod(LumNow, float4(0.5, 0.5, 0, 0)).r;
    float prev = tex2Dlod(LumAdapt, float4(0.5, 0.5, 0, 0)).r;
    if (cAdapt.w < 0.5)
        return float4(now, 0, 0, 1);
    float tau = now < prev ? cAdapt.y : cAdapt.z;
    float a = 1 - exp(-cAdapt.x / max(tau, 0.01));
    return float4(lerp(prev, now, a), 0, 0, 1);
}

// ---------------------------------------------------------------- the outline
// The mask (outline.inl) is white, red = 0 where the target shows, green = 0
// where the mouseover unit does. A pixel outside both, within cStep of one,
// takes the line: warm gold for the target, pale blue-white for the mouseover.
float4 cStep : register(c0);   // the line's width in uv

float4 PS_Outline(float2 uv : TEXCOORD0) : COLOR
{
    static const float2 kDirs[8] = {
        float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1),
        float2(0.707, 0.707), float2(-0.707, 0.707), float2(0.707, -0.707), float2(-0.707, -0.707),
    };
    float2 here = 1 - tex2Dlod(Frame, float4(uv, 0, 0)).rg;
    float2 near_ = 0;
    [unroll] for (int i = 0; i < 8; ++i) {
        near_ = max(near_, 1 - tex2Dlod(Frame, float4(uv + kDirs[i] * cStep.xy, 0, 0)).rg);
        near_ = max(near_, 1 - tex2Dlod(Frame, float4(uv + kDirs[i] * cStep.xy * 0.5, 0, 0)).rg);
    }
    float2 edge = saturate(near_ - here);
    float3 col = edge.r >= edge.g ? float3(1.0, 0.78, 0.15) : float3(0.75, 0.9, 1.0);
    return float4(col, max(edge.r, edge.g) * 0.95);
}
