// materials_shaders.hlsl - per-pixel material lighting for materials.cpp:
// surface detail (bumps) and a specular sheen on the solid world, from the
// frame's own colour and depth. Compiled ahead of time by
// scripts/build_materials_shaders.bat into materials_shaders.h (vs_3_0 / ps_3_0).
//
// Space: the client's VIEW space as lighting_shaders.hlsl uses it: x right,
// y up, z forward (positive in front of the camera), rebuilt from the INTZ
// depth with the client's GL-style projection.
//
// PS_Material, once per world pixel (the sky is left alone):
//   1. the surface: view position from the depth here and at the four
//      neighbours; per screen axis the neighbour with the smaller depth step
//      gives the surface step (dPdx, dPdy), so silhouettes never mix two
//      surfaces; their cross product is the geometric normal N.
//   2. height from luma: h = BumpScale * log(luma) of the frame's colour copy.
//      The log makes the lighting the game already put into the colour (a
//      smooth multiplier) drop out of the gradient: what is left is the
//      texture's own detail (mortar between bricks, bark, cobbles, scales).
//      The same one-sided neighbours give dh/dx, dh/dy.
//   3. the bumped normal N' (Mikkelsen's surface-gradient bump mapping, with
//      the screen steps as the surface derivatives): resolution independent,
//      the height is in yards.
//   4. diffuse: the game's lighting stays as it is (smooth, per vertex); the
//      pixel is scaled by (amb + dir N'.L) / (amb + dir N.L), so only the
//      detail's own light and shade is added, and a flat texture is untouched.
//   5. specular: normalised Blinn-Phong on N' with Schlick's Fresnel, in the
//      direct light's colour. Roughness from the detail's local contrast
//      (busy texture = rough, smooth texture = glossy).
// Both fade out with distance (FadeStart..FadeEnd yd), where a pixel covers
// many texels and the detail would only shimmer.

sampler2D sDepth : register(s0);    // INTZ, point
sampler2D sColor : register(s1);    // the frame's colour as drawn so far, point

float4 cViewport : register(c0);    // world viewport x, y, w, h (pixels)
float4 cTarget   : register(c1);    // 1/w, 1/h of the depth / colour textures, 0, 0
float4 cProj     : register(c2);    // ndc.x = vx/vz * p0 + p8, ndc.y = vy/vz * p5 + p9: (p0, p5, p8, p9)
float4 cDepth    : register(c3);    // vz = B / (d - A): (A, B, far limit, 0)
float4 cLight    : register(c4);    // toward the light, view (xyz); specular weight (w)
float4 cLightCol : register(c5);    // the direct light colour (rgb), its luminance (w)
float4 cAmbient  : register(c6);    // the ambient colour (rgb), its luminance (w)
float4 cMat      : register(c7);    // bump height (yd per unit log luma), shine, fade start, 1/(fade end - start)
float4 cMat2     : register(c8);    // roughness scale, max diffuse gain, debug view (0 off, 1 normal, 2 specular, 3 roughness), 0

float4 VS(float4 pos : POSITION) : POSITION
{
    return float4(pos.xy, 0.5, 1.0);
}

static const float kSky = 1.0e6;

float ViewZ(float2 pixel)
{
    float d = tex2Dlod(sDepth, float4(pixel * cTarget.xy, 0, 0)).r;
    float z = cDepth.y / (d - cDepth.x);
    return (d >= 0.999999 || !(z > 0.0) || z > cDepth.z) ? kSky : z;
}

float3 ViewPos(float2 pixel, float z)
{
    float2 ndc = float2((pixel.x - cViewport.x) / cViewport.z * 2.0 - 1.0,
                        1.0 - (pixel.y - cViewport.y) / cViewport.w * 2.0);
    return float3((ndc.x - cProj.z) / cProj.x * z, (ndc.y - cProj.w) / cProj.y * z, z);
}

float Height(float3 c)
{
    float l = dot(c, float3(0.299, 0.587, 0.114));
    return log(l + 0.02);
}

float4 PS_Material(float2 vpos : VPOS) : COLOR
{
    float2 p = vpos + 0.5;
    float4 base = tex2Dlod(sColor, float4(p * cTarget.xy, 0, 0));
    float z = ViewZ(p);
    clip(kSky * 0.5 - z);                       // the sky stays as the game drew it

    float3 P = ViewPos(p, z);
    float zl = ViewZ(p - float2(1, 0)), zr = ViewZ(p + float2(1, 0));
    float zu = ViewZ(p - float2(0, 1)), zd = ViewZ(p + float2(0, 1));
    float4 cl = tex2Dlod(sColor, float4((p - float2(1, 0)) * cTarget.xy, 0, 0));
    float4 cr = tex2Dlod(sColor, float4((p + float2(1, 0)) * cTarget.xy, 0, 0));
    float4 cu = tex2Dlod(sColor, float4((p - float2(0, 1)) * cTarget.xy, 0, 0));
    float4 cd = tex2Dlod(sColor, float4((p + float2(0, 1)) * cTarget.xy, 0, 0));
    float h = Height(base.rgb);

    // one-sided steps toward the neighbour on the same surface
    bool right = abs(zr - z) <= abs(z - zl);
    bool down  = abs(zd - z) <= abs(z - zu);
    float3 dPdx = right ? ViewPos(p + float2(1, 0), zr) - P : P - ViewPos(p - float2(1, 0), zl);
    float3 dPdy = down  ? ViewPos(p + float2(0, 1), zd) - P : P - ViewPos(p - float2(0, 1), zu);
    float hx = right ? Height(cr.rgb) - h : h - Height(cl.rgb);
    float hy = down  ? Height(cd.rgb) - h : h - Height(cu.rgb);
    // an edge on both sides (a thin rail, a leaf seen edge on): no detail there
    float edgeX = min(abs(zr - z), abs(z - zl)) / z;
    float edgeY = min(abs(zd - z), abs(z - zu)) / z;
    float keep = saturate(1.0 - max(edgeX, edgeY) * 20.0);

    float3 N = normalize(cross(dPdy, dPdx));
    if (dot(N, P) > 0) N = -N;                  // toward the camera

    // fade with distance
    float fade = saturate(1.0 - (z - cMat.z) * cMat.w) * keep;

    // Mikkelsen: surface gradient from the screen-space derivatives
    float3 r1 = cross(dPdy, N);
    float3 r2 = cross(N, dPdx);
    float det = dot(dPdx, r1);
    float3 grad = sign(det) * (hx * r1 + hy * r2) * cMat.x * fade;
    float gl = length(grad), lim = abs(det) * 1.5;
    if (gl > lim) grad *= lim / gl;             // no steeper than about 56 degrees
    float3 Nb = normalize(abs(det) * N - grad);
    if (!(abs(det) > 1e-12)) Nb = N;

    // diffuse: only the detail's own light and shade
    float3 L = cLight.xyz;
    float nl0 = saturate(dot(N, L)), nl1 = saturate(dot(Nb, L));
    float a = cAmbient.w, d = cLightCol.w;
    float gain = (a + d * nl1) / max(a + d * nl0, 0.02);
    gain = clamp(gain, 1.0 / cMat2.y, cMat2.y);

    // roughness from the detail's local contrast
    float hl = Height(cl.rgb), hr = Height(cr.rgb), hu = Height(cu.rgb), hd = Height(cd.rgb);
    float mean = (h + hl + hr + hu + hd) * 0.2;
    float var = ((h - mean) * (h - mean) + (hl - mean) * (hl - mean) + (hr - mean) * (hr - mean) +
                 (hu - mean) * (hu - mean) + (hd - mean) * (hd - mean)) * 0.2;
    float rough = saturate(sqrt(var) * cMat2.x);
    float power = exp2(lerp(6.0, 3.0, rough));  // 64 (glossy) .. 8 (rough)

    // specular: normalised Blinn-Phong, Schlick's Fresnel (F0 = 0.04)
    float3 V = normalize(-P);
    float3 H = normalize(L + V);
    float nh = saturate(dot(Nb, H)), vh = saturate(dot(V, H));
    float fres = 0.04 + 0.96 * pow(1.0 - vh, 5.0);
    float lum = dot(base.rgb, float3(0.299, 0.587, 0.114));
    float spec = (power + 8.0) / 25.1327 * pow(nh, power) * fres * nl1 * (1.0 - 0.7 * rough) *
                 saturate(lum * 2.0 + 0.25) * cMat.y * cLight.w * saturate(1.0 - (z - cMat.z) * cMat.w);
    if (nl0 <= 0.0 && dot(N, L) < -0.1) spec = 0;   // the surface faces away from the light
    float3 add = cLightCol.rgb * spec;

    float3 outc = base.rgb * gain + add;
    if (cMat2.z > 0.5) {
        if (cMat2.z < 1.5)      outc = Nb * 0.5 + 0.5;
        else if (cMat2.z < 2.5) outc = add;
        else                    outc = float3(rough, rough, rough);
    }
    return float4(outc, base.a);
}
