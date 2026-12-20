// lighting_shaders.hlsl - screen-space ambient occlusion and sun contact
// shadows for lighting.cpp. Compiled ahead of time by
// scripts/build_lighting_shaders.bat into lighting_shaders.h (vs_3_0 / ps_3_0),
// so the client needs no D3DX.
//
// Everything works in the client's VIEW space: x right, y up, z forward
// (positive in front of the camera), rebuilt from the depth buffer with the
// client's own GL-style projection (see lighting.cpp: cProj, cDepth).
//
// Pass 0 (PS_ShadowSolid / PS_ShadowAlpha) is the sun shadow map: the frame's own
// opaque draws replayed by lighting.cpp with the game's vertex shaders and a
// light projection, depth only (alpha-tested ones clip on texture 0's alpha).
// Pass 1 (PS_Occlusion) runs at Resolution x the depth buffer into a small
// A8R8G8B8 target: R = ambient-occlusion multiplier, G = contact-shadow
// visibility (1 = lit). Pass 2 (PS_Composite) runs over the world viewport at
// full size, smooths the small target with a depth-aware 4x4 filter, looks the
// pixel up in the shadow map, and the blend state multiplies the scene by
// AO x sun (or, with Debug, writes a term as grey).

sampler2D sDepth  : register(s0);  // INTZ: the client's depth, 0..1, point
sampler2D sTerms  : register(s1);  // pass-1 output, point
sampler2D sShadow : register(s2);  // INTZ shadow atlas (cascades side by side), point
sampler2D sFar    : register(s3);  // INTZ far shadow map (ShadowQuality 2 and 3), point

float4 cDepthSize  : register(c0);  // w, h, 1/w, 1/h of the depth buffer
float4 cViewport   : register(c1);  // the world viewport: x, y, w, h (pixels)
float4 cProj       : register(c2);  // ndc.x = vx/vz * p0 + p8, ndc.y = vy/vz * p5 + p9: (p0, p5, p8, p9)
float4 cDepth      : register(c3);  // vz = B / (d - A): (A, B, far limit, low/full scale)
float4 cSun        : register(c4);  // toward the sun in view space (xyz), shadow strength (w; 0 = none)
float4 cRadii      : register(c5);  // AO radius, AO strength, shadow length, shadow thickness (yards)
float4 cFades      : register(c6);  // AO fade start, end; shadow fade start, end (yards from the camera)
float4 cLight      : register(c7);  // ambient luminance, direct luminance, debug mode, frame number
float4 cLowSize    : register(c8);  // w, h, 1/w, 1/h of the pass-1 target
float4 cCounts     : register(c9);  // AO samples, shadow steps, normal bias (yards), 0
// composite only: the shadow map
float4 cCasc[6]    : register(c10); // per cascade: atlas texel u, texel v, depth = dot(row, float4(view pos, 1))
float4 cShadow     : register(c16); // cascade split (view z), shadow distance, fade start, map on (0/1)
float4 cAtlas      : register(c17); // atlas w, h, 1/w, 1/h (a cascade is h x h, side by side)
float4 cShadowB    : register(c18); // texel size in yards for cascade 0, 1; depth bias for cascade 0, 1
float4 cShadowN    : register(c19); // normal offset (texels), cascade count, blend start (view z), side band (texels)

// composite only: soft shadows and the far map (ShadowQuality 2 and 3)
float4 cSoft       : register(c46); // penumbra taps (0 = the fixed 3x3 filter), widest radius (texels),
                                    // penumbra yards per yard from the caster, 0
float4 cFarCasc[3] : register(c47); // far map: texel u, texel v, depth = dot(row, float4(view pos, 1))
float4 cFar        : register(c50); // on (0/1), far distance (view z), far map side (texels), depth bias
float4 cFarB       : register(c51); // texel size (yards), the game's fog start, end (yards), 0
float4 cShadeAmb   : register(c60); // ambient colour (rgb, 0..1), per-channel shade on (w)
float4 cShadeDir   : register(c61); // direct (sun) colour (rgb, 0..1)

float4 cAlphaRef   : register(c0);  // PS_ShadowAlpha only: alpha reference (0..1) in x
sampler2D sCaster  : register(s0);  // PS_ShadowAlpha only: the draw's texture 0

// ------------------------------------------------------------------ helpers

float ViewZ(float d)
{
    return cDepth.y / (d - cDepth.x);
}

float DepthAt(float2 pixel)
{
    return tex2Dlod(sDepth, float4(pixel * cDepthSize.zw, 0, 0)).r;
}

float2 PixelToNdc(float2 pixel)
{
    return float2((pixel.x - cViewport.x) / cViewport.z * 2.0 - 1.0,
                  1.0 - (pixel.y - cViewport.y) / cViewport.w * 2.0);
}

float2 NdcToPixel(float2 ndc)
{
    return float2((ndc.x * 0.5 + 0.5) * cViewport.z + cViewport.x,
                  (0.5 - ndc.y * 0.5) * cViewport.w + cViewport.y);
}

float3 ViewAt(float2 pixel, float d)
{
    float z = ViewZ(d);
    float2 ndc = PixelToNdc(pixel);
    return float3((ndc.x - cProj.z) / cProj.x * z, (ndc.y - cProj.w) / cProj.y * z, z);
}

float2 ViewToPixel(float3 v)
{
    return NdcToPixel(float2(v.x / v.z * cProj.x + cProj.z, v.y / v.z * cProj.y + cProj.w));
}

bool InViewport(float2 pixel)
{
    return pixel.x >= cViewport.x && pixel.y >= cViewport.y &&
           pixel.x < cViewport.x + cViewport.z && pixel.y < cViewport.y + cViewport.w;
}

bool IsSky(float d)
{
    float z = ViewZ(d);
    return d >= 0.999999 || !(z > 0) || z > cDepth.z;
}

// Interleaved gradient noise (Jimenez 2014), stepped each frame so a still
// picture does not show a fixed pattern.
float Noise(float2 pixel)
{
    pixel += cLight.w * float2(5.588238, 5.588238);
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// The surface normal from the depth of the four neighbours, taking on each axis
// the side nearer in depth, so edges do not smear into the background.
// slope = how much view depth changes per pixel on this surface: a surface seen
// at a grazing angle changes a lot, and the depth buffer, sampled at texel
// centres, is off by up to about one pixel's worth - the bias must cover that or
// flat ground occludes and shadows itself in bands.
float3 NormalAt(float2 pixel, float3 p, out float slope)
{
    float3 l = ViewAt(pixel - float2(1, 0), DepthAt(pixel - float2(1, 0)));
    float3 r = ViewAt(pixel + float2(1, 0), DepthAt(pixel + float2(1, 0)));
    float3 u = ViewAt(pixel - float2(0, 1), DepthAt(pixel - float2(0, 1)));
    float3 b = ViewAt(pixel + float2(0, 1), DepthAt(pixel + float2(0, 1)));
    float3 dx = abs(r.z - p.z) < abs(p.z - l.z) ? r - p : p - l;
    float3 dy = abs(b.z - p.z) < abs(p.z - u.z) ? b - p : p - u;
    slope = max(abs(dx.z), abs(dy.z));
    float3 n = normalize(cross(dx, dy));
    return dot(n, p) > 0 ? -n : n;      // face the camera
}

// NormalAt's normal is one triangle's: on a low-poly model (a tauren's belly,
// a pauldron) every face got its own N.L, so the sun's shade stepped from face
// to face where the game's own lighting is smooth (per vertex). SmoothNormal
// measures the surface over cCounts.w yards instead of one pixel: steps to taps
// that far away on each side, along x / y and along both diagonals. As the
// pixel moves, those taps slide across the faces, so the normal turns smoothly
// over a face edge as a vertex normal does. A tap counts only while it lies near
// the pixel's own face plane (within about 20-37 degrees), so a box's corner, a
// silhouette or an object in front stays out; with neither side usable an axis
// takes the face plane's own step.
// How much a smoothing tap counts: it must lie near the face's own plane both
// in angle (within about 20-37 degrees) and in yards (full within 0.5 x the
// smoothing radius, none past 1 x: a tap one radius across a 30-45 degree
// crease is 0.15-0.2 yd off it), and it must be near in 3D (full within 2
// radii, none past 3). The angle alone was not enough (owner, 12-20, a
// "ghost" of an NPC's silhouette in its torchlight): at a grazing view a tap
// past a character's outline lands on its legs yards further along the floor,
// a vector almost in the floor's plane, so the floor's normal tilted in a band
// the shape of the character. The distance cut drops those; a cut on the
// plane distance alone tight enough to do it (0.3..0.6 x) left low-poly
// creases faceted again (owner, 1.00152).
float TapWeight(float3 nf, float3 a, float radius)
{
    float off = abs(dot(nf, a));
    float len = sqrt(max(dot(a, a), 1e-8));
    return saturate((0.6 - off / len) * 4) *
           saturate((radius - off) / (0.5 * radius)) *
           saturate((3 * radius - len) / radius);
}

float3 SmoothTangent(float2 pixel, float3 p, float3 nf, float2 o)
{
    float2 pa = pixel + o, pb = pixel - o;
    float da = DepthAt(pa), db = DepthAt(pb);
    float3 a = ViewAt(pa, da) - p, b = p - ViewAt(pb, db);
    float wa = (InViewport(pa) && !IsSky(da)) ? TapWeight(nf, a, cCounts.w) : 0;
    float wb = (InViewport(pb) && !IsSky(db)) ? TapWeight(nf, b, cCounts.w) : 0;
    // the face plane's own step to the same pixel
    float2 ndc = PixelToNdc(pa);
    float3 ray = float3((ndc.x - cProj.z) / cProj.x, (ndc.y - cProj.w) / cProj.y, 1.0);
    float rn = dot(nf, ray);
    float3 t = abs(rn) > 1e-5 ? ray * (dot(nf, p) / rn) - p : a;
    float sw = wa + wb;
    float3 s = sw > 1e-4 ? (a * wa + b * wb) / sw : t;
    return lerp(t, s, saturate(sw));
}

float3 SmoothNormal(float2 pixel, float3 p, float3 nf)
{
    float px = cCounts.w * cProj.x * 0.5 * cViewport.z / p.z;   // the radius in pixels
    if (cCounts.w <= 0 || px < 1.5)
        return nf;
    px = min(px, 48.0);
    float pd = px * 0.70710678;
    float3 sx = SmoothTangent(pixel, p, nf, float2(px, 0));
    float3 sy = SmoothTangent(pixel, p, nf, float2(0, px));
    float3 s1 = SmoothTangent(pixel, p, nf, float2(pd, pd));
    float3 s2 = SmoothTangent(pixel, p, nf, float2(pd, -pd));
    float3 n1 = cross(sx, sy), n2 = cross(s1, s2);
    n1 *= dot(n1, nf) < 0 ? -1 : 1;
    n2 *= dot(n2, nf) < 0 ? -1 : 1;
    float3 n = n1 * rsqrt(max(dot(n1, n1), 1e-20)) + n2 * rsqrt(max(dot(n2, n2), 1e-20));
    // never past the camera-facing side, never far from the face itself
    return dot(n, n) > 1e-8 && dot(normalize(n), nf) > 0.5 ? normalize(n) : nf;
}

float3 SurfaceNormal(float2 pixel, float3 p, out float slope)
{
    return SmoothNormal(pixel, p, NormalAt(pixel, p, slope));
}

// The texture's own bumps on that normal, where normalmaps.cpp's G-buffer has
// them (rg = the height's slope along screen x / y * 0.25 + 0.5, a = written):
// the same surface-gradient bump as materials.cpp's pass, with the pixel's
// neighbours taken on the plane of n through p (no more depth reads).
sampler2D sGbuf : register(s7);
float4 cGbuf    : register(c53);  // G-buffer on, strength, fade start, 1 / (fade end - fade start)

float3 ViewRay(float2 pixel)
{
    float2 ndc = PixelToNdc(pixel);
    return float3((ndc.x - cProj.z) / cProj.x, (ndc.y - cProj.w) / cProj.y, 1.0);
}

float3 DetailNormal(float2 pixel, float3 p, float3 n)
{
    if (cGbuf.x < 0.5)
        return n;
    float4 g = tex2Dlod(sGbuf, float4(pixel * cDepthSize.zw, 0, 0));
    float fade = saturate(1.0 - (p.z - cGbuf.z) * cGbuf.w);
    if (g.a < 0.5 || fade <= 0)
        return n;
    float np = dot(n, p);
    float3 rx = ViewRay(pixel + float2(1, 0)), ry = ViewRay(pixel + float2(0, 1));
    float dx = dot(n, rx), dy = dot(n, ry);
    if (abs(dx) < 1e-4 || abs(dy) < 1e-4)
        return n;                       // seen edge on
    float3 dPdx = rx * (np / dx) - p;
    float3 dPdy = ry * (np / dy) - p;
    float2 q = (g.xy - 0.5) * 4.0;
    float hx = q.x * length(dPdx), hy = q.y * length(dPdy);
    float3 r1 = cross(dPdy, n), r2 = cross(n, dPdx);
    float det = dot(dPdx, r1);
    float3 grad = sign(det) * (hx * r1 + hy * r2) * cGbuf.y * fade;
    float gl = length(grad), lim = abs(det) * 1.5;
    if (gl > lim) grad *= lim / gl;     // no steeper than about 56 degrees
    return abs(det) > 1e-12 ? normalize(abs(det) * n - grad) : n;
}

// The full-size depth texel a small-target texel stands for. Its centre, not
// (low + 0.5) / scale: at scale 0.5 that lands exactly on a boundary between two
// depth texels, point sampling flips between them as the floats round, and the
// position rebuilt from the "wrong" one drew lines across flat ground.
float2 LowToFull(float2 lowTexel)
{
    return floor((lowTexel + 0.5) / cDepth.w) + 0.5;
}

// ------------------------------------------------------------------ shaders

float4 VS(float4 pos : POSITION) : POSITION
{
    return pos;
}

float4 PS_Occlusion(float2 vpos : VPOS) : COLOR
{
    float2 pixel = LowToFull(vpos);
    if (!InViewport(pixel))
        return float4(1, 1, 1, 1);
    float d = DepthAt(pixel);
    if (IsSky(d))
        return float4(1, 1, 1, 1);

    float3 p = ViewAt(pixel, d);
    float slope;
    float3 n = NormalAt(pixel, p, slope);   // the face: a tilted normal would sink AO samples into it
    // the sample's own pixel is up to ~half a pixel off on each axis, the depth
    // it reads another half: about two pixels of slope, plus a little per yard
    float surfaceBias = 0.02 + p.z * 0.001 + slope * 2.0;
    float noise = Noise(vpos);

    // --- ambient occlusion: a normal-oriented hemisphere of samples
    float ao = 1;
    float aoFade = 1 - smoothstep(cFades.x, cFades.y, p.z);
    if (cRadii.y > 0 && aoFade > 0) {
        float3 t = normalize(cross(n, abs(n.y) < 0.99 ? float3(0, 1, 0) : float3(1, 0, 0)));
        float3 bt = cross(n, t);
        float count = max(cCounts.x, 1);
        float occluded = 0;
        [loop] for (float i = 0; i < count; i += 1) {
            float h = lerp(0.2, 1.0, (i + 0.5) / count);       // height along the normal
            float ring = sqrt(saturate(1 - h * h));
            float a = i * 2.3999632 + noise * 6.2831853;       // golden angle spiral
            float s = frac(i * 0.618034 + noise);
            s = lerp(0.15, 1.0, s * s);
            float3 dir = (t * cos(a) + bt * sin(a)) * ring + n * h;
            float3 q = p + dir * (cRadii.x * s);
            if (q.z <= 0.05)
                continue;
            float2 qp = ViewToPixel(q);
            if (!InViewport(qp))
                continue;
            float qd = DepthAt(qp);
            if (IsSky(qd))
                continue;
            float sceneZ = ViewZ(qd);
            if (sceneZ < q.z - surfaceBias)
                occluded += smoothstep(0, 1, cRadii.x / abs(p.z - sceneZ));
        }
        ao = lerp(1, saturate(1 - occluded / count), cRadii.y * aoFade);
    }

    // --- sun contact shadow: march toward the sun through the depth buffer
    // (cRadii.z yards: the full shadow length without the shadow map, a short
    // reach for small detail with it)
    float sun = 1;
    float hit = 0;
    float ndl = dot(n, cSun.xyz);
    float shadowFade = 1 - smoothstep(cFades.z, cFades.w, p.z);
    if (cSun.w > 0 && ndl > 0.02 && shadowFade > 0 && cRadii.z > 0) {
        float steps = max(cCounts.y, 1);
        float3 stepVec = cSun.xyz * (cRadii.z / steps);
        float3 start = p + n * (cCounts.z * (1 + p.z * 0.01));
        // No value is assigned on a path that leaves the loop: a march written
        // with `hit = ...; break;` lost the hit (offline test, 2026-12-19), so the
        // loop only sets `done` and breaks at the top of the next step.
        float done = 0;
        [loop] for (float j = 0; j < steps; j += 1) {
            if (done > 0)
                break;
            float3 q = start + stepVec * (j + noise);
            float2 qp = ViewToPixel(q);
            if (q.z <= 0.05 || !InViewport(qp)) {
                done = 1;
            } else {
                float qd = DepthAt(qp);
                float delta = q.z - ViewZ(qd);
                if (!IsSky(qd) && delta > surfaceBias && delta < cRadii.w) {
                    // fade a hit near the screen edge, where the caster may be cut off
                    float2 edge = min(qp - cViewport.xy, cViewport.xy + cViewport.zw - qp) / (0.05 * cViewport.zw);
                    hit = saturate(min(edge.x, edge.y));
                    done = 1;
                }
            }
        }
        sun = 1 - hit * shadowFade;
    }

    // G: contact-shadow visibility (1 = lit). B, A: diagnostics only (N.L and
    // the march hit), read by the offline test
    return float4(ao, sun, saturate(ndl), hit);
}

// One cascade of the shadow map: a 3 x 3-texel tent filter (16 texels, each
// compared, weighted 1-f, 1, 1, f per axis). Texel i holds the depth the
// rasteriser sampled at atlas coordinate i (D3D9 samples pixels at integer
// positions), so t needs no half-texel shift. inside = 0 off the cascade's edge.
float SampleCascade(float3 p, float4 rowU, float4 rowV, float4 rowD, float lo, float bias, out float inside,
                    out float edge)
{
    float4 p1 = float4(p, 1);
    float2 t = float2(dot(rowU, p1), dot(rowV, p1));
    float depth = dot(rowD, p1) - bias;
    float size = cAtlas.y;
    inside = (t.x >= lo + 1 && t.x <= lo + size - 2 && t.y >= 1 && t.y <= size - 2 && depth < 1) ? 1 : 0;
    edge = min(min(t.x - lo, lo + size - t.x), min(t.y, size - t.y));   // texels to its nearest side
    float2 b = floor(t);
    float2 f = t - b;
    float vis = 0;
    [loop] for (int y = 0; y < 4; ++y) {
        float wy = y == 0 ? 1 - f.y : (y == 3 ? f.y : 1);
        [unroll] for (int x = 0; x < 4; ++x) {
            float wx = x == 0 ? 1 - f.x : (x == 3 ? f.x : 1);
            float2 tx = clamp(b + float2(x - 1, y - 1), float2(lo, 0), float2(lo + size - 1, size - 1));
            float s = tex2Dlod(sShadow, float4((tx + 0.5) * cAtlas.zw, 0, 0)).r;
            vis += (depth <= s ? 1.0 : 0.0) * wx * wy;
        }
    }
    return vis / 9;
}

// --- soft shadows (PCSS): the penumbra widens with the distance from the caster
// to the surface it falls on. A blocker search gives that distance, then a disk
// of 2x2 compare-and-blend taps of that radius. The disk is turned by a fixed
// per-pixel noise (no temporal filter here, so it must not move). Every tap's
// reference depth follows the receiver's own plane (grad, depth per texel), so a
// wide radius does not shadow sloping ground.
float AtlasDepth(float2 tx, float lo, float size)
{
    tx = clamp(tx, float2(lo, 0), float2(lo + size - 1, size - 1));
    return tex2Dlod(sShadow, float4((tx + 0.5) * cAtlas.zw, 0, 0)).r;
}

float SoftFilter(float2 t, float depth, float2 grad, float lo, float size, float radiusPerDepth, float2 pixel,
                 float tight)
{
    float rot = frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715)))) * 6.2831853;
    float widest = cSoft.y;
    float sum = 0, n = 0;
    [unroll] for (int i = 0; i < 9; ++i) {
        float a = i * 2.3999632 + rot;
        float2 off = i == 0 ? float2(0, 0) : float2(cos(a), sin(a)) * (sqrt(i / 8.0) * widest);
        float2 tx = floor(t + off + 0.5);
        float tilt = dot(grad, tx - t);
        float s = AtlasDepth(tx, lo, size);
        float hit = s < depth + tilt ? 1 : 0;
        sum += (s - tilt) * hit;
        n += hit;
    }
    if (n < 0.5)
        return tight;       // no caster near: the fixed filter has this pixel right
    if (n > 8.5 && tight <= 0)
        return 0;           // casters all round and the middle dark: the umbra
    float radius = clamp((depth - sum / n) * radiusPerDepth, 1.0, widest);
    float taps = max(cSoft.x, 4);
    float vis = 0;
    [loop] for (float j = 0; j < taps; j += 1) {
        float a = j * 2.3999632 + rot;
        float2 at = t + float2(cos(a), sin(a)) * (sqrt((j + 0.5) / taps) * radius);
        float2 b = floor(at);
        float2 f = at - b;
        float ref = depth + dot(grad, at - t);
        float4 s = float4(AtlasDepth(b, lo, size), AtlasDepth(b + float2(1, 0), lo, size),
                          AtlasDepth(b + float2(0, 1), lo, size), AtlasDepth(b + float2(1, 1), lo, size));
        float4 c = step(ref, s);
        vis += lerp(lerp(c.x, c.y, f.x), lerp(c.z, c.w, f.x), f.y);
    }
    return vis / taps;
}

// The far map: the same 3 x 3-texel tent as a cascade (its texels are half a
// yard wide, soft enough by themselves). Lit off the map's edge.
float SampleFar(float3 p)
{
    float4 p1 = float4(p, 1);
    float2 t = float2(dot(cFarCasc[0], p1), dot(cFarCasc[1], p1));
    float depth = dot(cFarCasc[2], p1) - cFar.w;
    float size = cFar.z;
    if (!(t.x >= 1 && t.x <= size - 2 && t.y >= 1 && t.y <= size - 2 && depth < 1))
        return 1;
    float2 b = floor(t);
    float2 f = t - b;
    float vis = 0;
    [loop] for (int y = 0; y < 4; ++y) {
        float wy = y == 0 ? 1 - f.y : (y == 3 ? f.y : 1);
        [unroll] for (int x = 0; x < 4; ++x) {
            float wx = x == 0 ? 1 - f.x : (x == 3 ? f.x : 1);
            float s = tex2Dlod(sFar, float4((b + float2(x - 1, y - 1) + 0.5) / size, 0, 0)).r;
            vis += (depth <= s ? 1.0 : 0.0) * wx * wy;
        }
    }
    return vis / 9;
}

// A cascade's answer: the 3 x 3 tent, or the soft filter around it.
float CascadeVisibility(float3 p, float3 n, float4 rowU, float4 rowV, float4 rowD, float lo, float bias,
                        float texelYards, float2 pixel, out float inside, out float edge)
{
    float tight = SampleCascade(p, rowU, rowV, rowD, lo, bias, inside, edge);
    if (cSoft.x <= 0 || inside <= 0)
        return tight;
    float4 p1 = float4(p, 1);
    float2 t = float2(dot(rowU, p1), dot(rowV, p1));
    float perYard = length(rowD.xyz);
    float nd = dot(n, rowD.xyz);
    nd = nd < 0 ? min(nd, -0.15 * perYard) : max(nd, 0.15 * perYard);
    float2 grad = -float2(dot(n, rowU.xyz) / dot(rowU.xyz, rowU.xyz), dot(n, rowV.xyz) / dot(rowV.xyz, rowV.xyz)) *
                  (perYard * perYard / nd);
    float most = 2.5 * texelYards * perYard;
    grad = clamp(grad, -most, most);
    return SoftFilter(t, dot(rowD, p1) - bias, grad, lo, cAtlas.y,
                      cSoft.z / max(perYard * texelYards, 1e-9), pixel, tight);
}

// Sun visibility from the shadow map (1 = lit). The near cascade answers up to
// the split and the far one beyond it; between the blend start and the split
// (and within a band of texels from the near cascade's sides) the two are
// mixed, so the sharper near shadows give way to the far ones gradually rather
// than at a line. Faded to lit towards the shadow distance. The point is
// pushed off its surface by about a texel along the normal, so a surface does
// not shadow itself.
float CascadesVisibility(float3 p, float3 n, float2 pixel)
{
    if (p.z >= cShadow.y)
        return 1;
    bool two = cShadowN.y > 1.5;
    float nearVis = 1, farVis = 1;
    float farW = two ? 1 : 0;            // how much the far cascade counts
    float inside = 0, edge = 0;
    if (p.z < cShadow.x || !two) {
        nearVis = CascadeVisibility(p + n * (cShadowB.x * cShadowN.x), n, cCasc[0], cCasc[1], cCasc[2], 0,
                                    cShadowB.z, cShadowB.x, pixel, inside, edge);
        if (inside <= 0)
            farW = 1;
        else if (two)
            farW = max(smoothstep(cShadowN.z, cShadow.x, p.z), 1 - saturate((edge - 2) / cShadowN.w));
        else
            farW = 0;
    }
    if (two && farW > 0) {
        farVis = CascadeVisibility(p + n * (cShadowB.y * cShadowN.x), n, cCasc[3], cCasc[4], cCasc[5], cAtlas.y,
                                   cShadowB.w, cShadowB.y, pixel, inside, edge);
        if (inside <= 0)
            farVis = 1;
    }
    return lerp(nearVis, farVis, farW);
}

// The cascades, handing over to the far map (or to lit) at their far end. The
// far map's shadows fade out with the game's fog, which the pass would otherwise
// darken, and towards the far distance.
// How much of a pixel is the game's fog (0 clear .. 1 all fog), by distance like
// the client's linear fog (water_shaders.hlsl reads it the same way). Every pass
// here works on the frame after the game fogged it, so whatever it darkens or
// adds is held to the surface's share: a shadowed tent 150 yd into Ashenvale's
// haze keeps the haze's colour instead of going black (the per-channel shade
// would otherwise multiply the orange fog by a blue ambient's ratio).
float FogShare(float3 p)
{
    return cFarB.z > cFarB.y ? saturate((length(p) - cFarB.y) / (cFarB.z - cFarB.y)) : 0;
}

float MapVisibility(float3 p, float3 n, float2 pixel)
{
    bool farOn = cFar.x > 0;
    if (cShadow.w <= 0 || p.z >= (farOn ? max(cFar.y, cShadow.y) : cShadow.y))
        return 1;
    float vis = CascadesVisibility(p, n, pixel);
    float w = smoothstep(cShadow.z, cShadow.y, p.z);
    if (w <= 0)
        return vis;
    float beyond = 1;
    if (farOn && p.z < cFar.y) {
        float keep = 1 - smoothstep(cFar.y * 0.85, cFar.y, p.z);   // the fog: FogShare in the composite
        beyond = lerp(1, SampleFar(p + n * (cFarB.x * cShadowN.x)), keep);
    }
    return lerp(vis, beyond, w);
}

// The pass-1 terms (AO, contact shadow) at a full-size pixel: the 4x4
// small-target texels around it, weighted by depth likeness.
float2 FilteredTerms(float2 pixel, float z)
{
    float2 lowPos = pixel * cDepth.w - 0.5;
    float2 base = floor(lowPos) - 1;
    float2 sum = 0;
    float weight = 0;
    float tolerance = z * 0.03 + 0.05;
    [loop] for (int y = 0; y < 4; ++y) {
        [unroll] for (int x = 0; x < 4; ++x) {
            float2 texel = base + float2(x, y);
            float2 tapPixel = LowToFull(texel);
            float tapD = DepthAt(tapPixel);
            float2 off = abs(texel - lowPos);
            float w = saturate(1.5 - off.x * 0.5) * saturate(1.5 - off.y * 0.5);
            w *= IsSky(tapD) ? 0 : exp(-abs(ViewZ(tapD) - z) / tolerance);
            sum += tex2Dlod(sTerms, float4((texel + 0.5) * cLowSize.zw, 0, 0)).rg * w;
            weight += w;
        }
    }
    return weight > 1e-4 ? sum / weight : float2(1, 1);
}

// How much the composite darkened this pixel's sun light, per colour channel:
// 1 in the sun, the ambient's share of the light where the shadow map or the
// contact march says shadow (the same factor PS_Composite multiplies the frame
// by, without the AO). Per channel as the client lights a vertex,
// saturate(ambient + direct x N.L) lit and the ambient alone in shadow, so shade
// keeps the ambient's hue (bluish under an orange sun), like WoW Forever
// (docs/FOREVER_SUN_SHADOWS.md); a channel the sun had already clipped to 1
// darkens only as far as the ambient. cShadeAmb.w = 0: the grey luminance ratio.
float3 SunFactor(float3 p, float3 n, float2 vpos, float contact, out float mapVis)
{
    mapVis = 1;
    float ndl = dot(n, cSun.xyz);
    if (cSun.w <= 0 || ndl <= 0.02)
        return 1;
    mapVis = MapVisibility(p, n, vpos);
    float vis = min(mapVis, contact);
    float3 ratio;
    if (cShadeAmb.w > 0) {
        float3 amb = saturate(cShadeAmb.rgb);
        float3 lit = saturate(cShadeAmb.rgb + cShadeDir.rgb * ndl);
        ratio = float3(lit.r > 1e-4 ? amb.r / lit.r : 1, lit.g > 1e-4 ? amb.g / lit.g : 1,
                       lit.b > 1e-4 ? amb.b / lit.b : 1);
    } else {
        float lit = cLight.x + cLight.y * ndl;
        ratio = lit > 1e-4 ? cLight.x / lit : 1;
    }
    return lerp(1, ratio, cSun.w * (1 - vis));
}

float4 PS_Composite(float2 vpos : VPOS) : COLOR
{
    float2 pixel = vpos + 0.5;
    float d = DepthAt(pixel);
    if (IsSky(d))
        return float4(1, 1, 1, 1);
    float z = ViewZ(d);
    float2 terms = FilteredTerms(pixel, z);

    // the sun: the shadow map and the contact march, whichever is darker. In
    // shadow the direct light goes and the ambient stays; a surface turned away
    // from the sun is already lit by ambient alone, so it is left as it is.
    float3 p = ViewAt(pixel, d);
    float slope;
    float3 n = SurfaceNormal(pixel, p, slope);
    float mapVis;
    float3 sun = SunFactor(p, n, vpos, terms.g, mapVis);

    float debug = cLight.z;
    float sunGrey = dot(sun, float3(0.2126, 0.7152, 0.0722));
    float3 value = debug == 1 ? terms.r : debug == 2 ? sunGrey : debug == 4 ? mapVis : terms.r * sun;
    if (debug == 0)
        value = lerp(value, 1, FogShare(p));     // the fog's share of the pixel stays as the game drew it
    // a pixel left (almost) as it is is not written: the occlusion query around
    // this draw then counts the pixels the pass darkens
    if (debug == 0)
        clip(0.99 - min(value.r, min(value.g, value.b)));
    return float4(value, 1);
}

// Counting pass over the pass-1 target (colour writes off, inside an occlusion
// query): a texel passes when dot(terms, cCountSel) < cCountSel.w, e.g. the
// contact march's hits (G) or dark ambient occlusion (R).
float4 cCountSel : register(c20);

float4 PS_Count(float2 vpos : VPOS) : COLOR
{
    float4 t = tex2Dlod(sTerms, float4((vpos + 0.5) * cLowSize.zw, 0, 0));
    clip(cCountSel.w - dot(t.rgb, cCountSel.rgb));
    return 0;
}

// ------------------------------------------------------------ shadow casters

float4 PS_ShadowSolid() : COLOR
{
    return 0;
}

float4 PS_ShadowAlpha(float2 uv : TEXCOORD0) : COLOR
{
    clip(tex2D(sCaster, uv).a - cAlphaRef.x);
    return 0;
}

// Terrain from the sun's side (lighting.cpp "terrain from the sun's side"): a
// tile's triangles in tile-local yards, cTerrW = the columns of tile -> the
// cascade's clip (row vectors), drawn with PS_ShadowSolid.
float4 cTerrW[4] : register(c0);

float4 VS_ShadowTerrain(float3 p : POSITION) : POSITION
{
    float4 v = float4(p, 1);
    return float4(dot(v, cTerrW[0]), dot(v, cTerrW[1]), dot(v, cTerrW[2]), dot(v, cTerrW[3]));
}

// ------------------------------------------------------------- point lights
//
// Pass 3 (PS_PointLights): the frame's point lights (torches, braziers, lamps,
// glowing gear: every point light in the game's scene, one list a frame, read
// by lighting.cpp from the engine's light grid and map lights) lit per pixel
// over the world viewport. The blend state is DESTCOLOR, ONE: frame += frame x
// gain, gain = sum of light x N.L x falloff, scaled by cPointHead.z, which
// turns the frame's colour back into a surface colour (frame / (ambient + half
// the direct light)), so a torch at night lights the ground as much as it does
// at noon would. Lights come per screen tile, 8 a draw, scissored to the tile
// run and its lights. Falloff as in WoW Forever: full strength out to the
// light's attenuation start, a smoothstep down to 0 at its end (the radius);
// flat near the light, so nothing blows up close to it. The gain is divided by
// what the composite took off this pixel's sunlight (SunFactor): a torch lights
// the ground in the sun's shadow as much as the ground beside it, so the shadow
// of whoever stands by it does not show up as a dark copy of them in its light.
// (The composite's terms and maps are still bound: pass 3 follows pass 2.)
float4 cPointHead     : register(c21);   // 0, strength, colour-to-surface gain, debug (1 = gain as grey)
float4 cPointPos[8]   : register(c22);   // view position (yards), end (radius; 0 = an empty slot)
float4 cPointCol[8]   : register(c30);   // colour
float4 cPointAtt[8]   : register(c38);   // attenuation start, end (yards)

float4 PS_PointLights(float2 vpos : VPOS) : COLOR
{
    float2 pixel = vpos + 0.5;
    float d = DepthAt(pixel);
    if (IsSky(d))
        return float4(0, 0, 0, 1);
    float3 p = ViewAt(pixel, d);
    float slope;
    float3 n0 = SurfaceNormal(pixel, p, slope);
    float3 n = DetailNormal(pixel, p, n0);
    float3 sum = 0;
    [unroll] for (int i = 0; i < 8; ++i) {
        float4 lp = cPointPos[i];
        float3 l = lp.xyz - p;
        float dist2 = dot(l, l);
        if (dist2 < lp.w * lp.w) {
            float dist = sqrt(dist2);
            float2 att = cPointAtt[i].xy;
            float t = saturate((dist - att.x) / max(att.y - att.x, 1e-3));
            float fall = 1 - t * t * (3 - 2 * t);
            // N.L, softened: the normal rebuilt from depth is noisy at edges,
            // and a light right on a surface should still reach it
            float ndl = saturate(dot(n, l / max(dist, 1e-3)) * 0.85 + 0.15);
            sum += cPointCol[i].rgb * (fall * ndl);
        }
    }
    float mapVis;
    float3 shade = SunFactor(p, n0, vpos, FilteredTerms(pixel, p.z).g, mapVis);
    float3 gain = min(sum * cPointHead.y * cPointHead.z / max(shade, 0.15), 4) * (1 - FogShare(p));
    if (cPointHead.w > 0)
        return float4(saturate(gain * 0.25), 1);
    clip(max(gain.r, max(gain.g, gain.b)) - 0.002);
    return float4(gain, 1);
}

// --------------------------------------------------------------- bounce light
//
// Screen-space global illumination ([Lighting] GI, centurionGI). PS_GI, at the
// pass-1 size: each pixel gathers the light leaving what it can see around it
// within cGI.x yards: samples of the finished frame's copy, weighted by how far
// above the pixel's surface they stand (a flat floor takes nothing from
// itself) and by distance. No visibility test. PS_GIComposite, full size:
// smooths that with a depth-aware 4 x 4 filter (the sample pattern repeats every
// 4 x 4 texels, so the filter takes it out) and adds frame x gain, where gain
// turns the gathered light into light on this surface (the frame's colour over
// ambient + half the direct light is the surface's own colour).
float4 cGI : register(c52);     // radius (yards), samples, strength / (ambient + half direct), debug (1 = grey view)
float4 cGICap : register(c54);  // x: brightest a sample may be, in frame colour (glowing pixels: see PS_GI)

// Off-screen bounce ([Lighting] GIOffscreen): a reflective shadow map read from
// the near cascade of the sun shadow map, which the game's own shadow scene drew
// from the sun's side (casters behind the camera included). Every texel there is
// a sunlit surface; its position comes back from its depth (cRsmInv: atlas u, v,
// depth -> view), its normal from its neighbours' depths. Samples fall evenly
// over a disc of the gather's radius across the sun's view, as the screen
// gather's fall over one across the camera's, and each counts the way a screen
// sample does (the colour the surface would show x how far above the pixel's
// surface it stands x distance), times how much it faces the pixel: so a sunlit
// wall lights the ground near it the same whether the camera sees the wall or
// not. Its colour: a stand-in albedo (the map holds depth only) x (ambient +
// sun x N.L). Texels the camera sees within reach are left to the screen gather,
// so nothing counts twice.
float4 cRsm       : register(c55);  // on (0/1), samples, 0, 0
float4 cRsmInv[3] : register(c56);  // view x, y, z = dot(row, float4(u, v, depth, 1)) (cascade 0)
float4 cRsmSun    : register(c59);  // stand-in albedo x sun colour (rgb; 0 = no sun), x ambient (w)

float3 RsmPos(float2 tx, float s)
{
    float4 q = float4(tx, s, 1);
    return float3(dot(cRsmInv[0], q), dot(cRsmInv[1], q), dot(cRsmInv[2], q));
}

float3 RsmGather(float3 p, float3 n, float radius, float2 vpos, float turn, float jitter)
{
    float size = cAtlas.y;
    float4 p1 = float4(p, 1);
    float2 t = float2(dot(cCasc[0], p1), dot(cCasc[1], p1));
    if (t.x < 2 || t.y < 2 || t.x > size - 3 || t.y > size - 3)
        return 0;
    float reachT = radius / max(cShadowB.x, 1e-4);           // the radius in texels
    float count = max(cRsm.y, 2);
    float3 sum = 0;
    [loop] for (float i = 0; i < count; i += 1) {
        float a = i * 2.3999632 + turn * 6.2831853 + 1.0;
        float r = sqrt((i + jitter) / count);
        float2 tx = floor(t + float2(cos(a), sin(a)) * r * reachT);
        if (tx.x < 1 || tx.y < 1 || tx.x > size - 2 || tx.y > size - 2)
            continue;
        float s = tex2Dlod(sShadow, float4((tx + 0.5) * cAtlas.zw, 0, 0)).r;
        if (s >= 0.99999)
            continue;                                         // nothing drawn there
        float3 x = RsmPos(tx, s);
        float3 v = x - p;
        float d2 = dot(v, v);
        if (d2 > radius * radius)
            continue;
        // seen by the camera within reach: the screen-space gather has it
        if (x.z > 0.3) {
            float2 q = ViewToPixel(x);
            if (InViewport(q) && abs(ViewZ(DepthAt(q)) - x.z) < x.z * 0.02 + 0.3)
                continue;
        }
        // its normal from the neighbours on each axis, the side nearer in depth
        float su = tex2Dlod(sShadow, float4((tx + float2(1.5, 0.5)) * cAtlas.zw, 0, 0)).r;
        float sv = tex2Dlod(sShadow, float4((tx + float2(0.5, 1.5)) * cAtlas.zw, 0, 0)).r;
        float su2 = tex2Dlod(sShadow, float4((tx + float2(-0.5, 0.5)) * cAtlas.zw, 0, 0)).r;
        float sv2 = tex2Dlod(sShadow, float4((tx + float2(0.5, -0.5)) * cAtlas.zw, 0, 0)).r;
        float3 du = abs(su - s) <= abs(s - su2) ? RsmPos(tx + float2(1, 0), su) - x : x - RsmPos(tx - float2(1, 0), su2);
        float3 dv = abs(sv - s) <= abs(s - sv2) ? RsmPos(tx + float2(0, 1), sv) - x : x - RsmPos(tx - float2(0, 1), sv2);
        float3 nt = normalize(cross(du, dv));
        nt *= dot(nt, cSun.xyz) < 0 ? -1 : 1;                 // it faces the sun: the sun sees it
        float rd = rsqrt(max(d2, 1e-4));
        float w = saturate(dot(n, v) * rd - 0.1) * saturate(-dot(nt, v) * rd) * saturate(1 - d2 / (radius * radius));
        sum += (cRsmSun.rgb * saturate(dot(nt, cSun.xyz)) + cRsmSun.w) * w;
    }
    return sum / count * 2.0;                                 // as the screen gather
}

float4 PS_GI(float2 vpos : VPOS) : COLOR
{
    float2 pixel = LowToFull(vpos);
    if (!InViewport(pixel))
        return float4(0, 0, 0, 1);
    float d = DepthAt(pixel);
    if (IsSky(d))
        return float4(0, 0, 0, 1);
    float3 p = ViewAt(pixel, d);
    if (p.z >= cFades.y)
        return float4(0, 0, 0, 1);
    float slope;
    float3 n = DetailNormal(pixel, p, SurfaceNormal(pixel, p, slope));
    float radius = cGI.x;
    float reach = clamp(radius / p.z * cProj.y * 0.5 * cViewport.w, 4.0, 0.3 * cViewport.w);
    float2 cell = fmod(floor(vpos), 4.0);
    float turn = (cell.x + cell.y * 4.0) / 16.0;             // one of 16 turns, by position
    float jitter = frac(cell.x * 0.25 + cell.y * 0.5 + 0.125);
    float count = max(cGI.y, 4);
    float3 sum = 0;
    [loop] for (float i = 0; i < count; i += 1) {
        float a = i * 2.3999632 + turn * 6.2831853;
        float r = sqrt((i + jitter) / count);
        float2 q = floor(pixel + float2(cos(a), sin(a)) * max(r * reach, 2.0)) + 0.5;
        if (!InViewport(q))
            continue;
        float qd = DepthAt(q);
        if (IsSky(qd))
            continue;
        float3 v = ViewAt(q, qd) - p;
        float dist2 = dot(v, v);
        float facing = dot(n, v) / sqrt(max(dist2, 1e-4));
        float w = saturate(facing - 0.1) * saturate(1 - dist2 / (radius * radius));
        // A sample brighter than a lit surface can be is glowing (a soul well's
        // top, fel fire, runes): it is held to that level, so a glow does not
        // light its surroundings only while it is on screen. Its own point
        // light, if it has one, does that from every angle.
        float3 c = tex2Dlod(sTerms, float4(q * cDepthSize.zw, 0, 0)).rgb;
        float top = max(c.r, max(c.g, c.b));
        sum += c * (min(1, cGICap.x / max(top, 1e-4)) * w);
    }
    float3 gi = sum / count * 2.0;                            // x 2: a half-filled hemisphere reads as 1
    if (cRsm.x > 0 && cShadow.w > 0 && p.z < cShadow.x)       // off-screen bounce: near cascade only
        gi += RsmGather(p, n, radius, vpos, turn, jitter) * (1 - smoothstep(cShadow.x * 0.8, cShadow.x, p.z));
    float fade = 1 - smoothstep(cFades.x, cFades.y, p.z);
    return float4(saturate(gi * fade), 1);
}

float4 PS_GIComposite(float2 vpos : VPOS) : COLOR
{
    float2 pixel = vpos + 0.5;
    float d = DepthAt(pixel);
    if (IsSky(d))
        return float4(0, 0, 0, 1);
    float z = ViewZ(d);
    float2 base = floor(pixel * cDepth.w - 0.5) - 1;
    float3 sum = 0;
    float weight = 0;
    float tolerance = z * 0.03 + 0.05;
    [loop] for (int y = 0; y < 4; ++y) {
        [unroll] for (int x = 0; x < 4; ++x) {
            float2 texel = base + float2(x, y);
            float tapD = DepthAt(LowToFull(texel));
            float w = IsSky(tapD) ? 0 : exp(-abs(ViewZ(tapD) - z) / tolerance);
            sum += tex2Dlod(sTerms, float4((texel + 0.5) * cLowSize.zw, 0, 0)).rgb * w;
            weight += w;
        }
    }
    float3 gi = weight > 1e-4 ? sum / weight : 0;
    if (cGI.w > 0)
        return float4(gi, 1);
    float3 gain = min(gi * cGI.z, 1.5) * (1 - FogShare(ViewAt(pixel, d)));
    clip(max(gain.r, max(gain.g, gain.b)) - 0.003);
    return float4(gain, 1);
}
