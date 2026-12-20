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
