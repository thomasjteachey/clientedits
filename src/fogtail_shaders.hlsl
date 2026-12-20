// fogtail_shaders.hlsl - the air in front of a TRANSPARENT draw, for atmosphere.cpp.
// Compiled ahead of time by scripts/build_atmosphere_shaders.bat into
// atmosphere_shaders.h (ps_3_0). It is never bound as a shader of its own:
// atmosphere.cpp splices its byte code onto the end of the game's own pixel
// shaders (registers renumbered into the free ones), for the draws of the
// game's transparent model passes (0x823CB0 passes 1 and 2) and particles.
//
// Why: the sky's aerial perspective (sky.cpp), the height fog and the sun
// shafts (atmosphere.cpp) are full-screen passes at the 0x4F9138 frame hook,
// between the solid world and the transparent half. A see-through unit, a
// spell effect or a particle is drawn after them, so without this it keeps its
// full colour while everything around it sits in the haze.
//
// Each of those passes is an affine change of the colour under it (a lerp, a
// premultiplied mix, a screen blend), so the whole chain is
//     colour * T + S
// per channel, with T and S worked out here for this fragment's own distance,
// in the order the frame runs them: sky haze, height fog, shafts. The ground
// mist is left out (it only lies round the player's feet, inside the 20 yd the
// height fog never touches either).
//
// INPUTS (the splice maps them; the semantics only name them)
//   col   TEXCOORD14  the game shader's output colour (a temp register)
//   clip  TEXCOORD15  the clip position the patched vertex shader passes on
//                     (GL-style: w = view z in yards), as for soft particles
// OUTPUT oC0: rgb = n + (col - n) * T + S * (k0 + ka * col.a), a = col.a,
//   with n, k0, ka set per draw from its blend state: alpha blend (0, 1, 0),
//   premultiplied (0, 0, 1), additive (0, 0, 0), modulate (1 or 0.5, 0, 0).
//
// Branch-free on purpose: no flow control, loops or bool / int constants, so
// the splice only has temps, constants, the two inputs and one sampler to map.

float4 cProj     : register(c0);    // (p0, p5, p8, p9): ndc.x = vx/vz * p0 + p8, ndc.y = vy/vz * p5 + p9
float4 cWorldZ   : register(c1);    // world z of a view vector = dot(cWorldZ.xyz, v)
float4 cFog      : register(c2);    // height fog: density at the camera (1/yd), 1/falloff, start (yd), max
float4 cFogColor : register(c3);    // the game's fog colour (rgb), weight (w; 0 = no height fog)
float4 cRowX     : register(c4);    // world direction of a view vector: dot(cRowX.xyz, v) ...
float4 cRowY     : register(c5);
float4 cRowZ     : register(c6);
// c7..c16 exactly as sky_shaders.hlsl has them (sky.cpp hands them over)
float4 cSun      : register(c7);
float4 cMoon     : register(c8);
float4 cTop      : register(c9);
float4 cMiddle   : register(c10);
float4 cBand1    : register(c11);   // w: haze max (0 = no sky haze)
float4 cBand2    : register(c12);   // w: haze per yard
float4 cSmog     : register(c13);
float4 cHorizon  : register(c14);
float4 cSunCol   : register(c15);
float4 cHalo     : register(c16);
float4 cVolUV    : register(c17);   // uv of the shaft texture = ndc * xy + zw
float4 cVolK     : register(c18);   // shaft strength (0 = none this frame), march distance (yd), 0, 0
float4 cOutN     : register(c19);   // n: the colour that draws nothing in this blend (rgb)
float4 cOutK     : register(c20);   // k0, ka: how much of S this blend lets through

sampler2D sVolume : register(s0);   // PS_Volume's half-size target: light (rgb), view z (a); point

#include "sky_common.hlsli"

float4 PS_FogTail(float4 col : TEXCOORD14, float4 clip : TEXCOORD15) : COLOR
{
    float z = max(clip.w, 1.0e-3);
    float2 ndc = clip.xy / z;
    float3 ray = float3((ndc.x - cProj.z) / cProj.x, (ndc.y - cProj.w) / cProj.y, 1.0);
    float3 v = ray * z;
    float dist = length(v);
    float3 T = 1.0, S = 0.0;

    // sky.cpp's aerial perspective: premultiplied, out = dst * (1 - a) + sky * a
    float3 w = float3(dot(cRowX.xyz, ray), dot(cRowY.xyz, ray), dot(cRowZ.xyz, ray));
    float3 dir = normalize(w);
    float ah = cBand1.w * (1.0 - exp(-dist * cBand2.w));
    float3 hd = normalize(float3(dir.xy, max(dir.z, 0.0) * 0.5 + 1e-3));
    float3 sky = SkyColour(hd);
    T *= 1.0 - ah;
    S = S * (1.0 - ah) + sky * ah;

    // the height fog (atmosphere_shaders.hlsl PS_Fog): out = dst * (1 - a) + fog * a
    float k = dot(cWorldZ.xyz, v) * cFog.y;
    float kk = abs(k) > 1.0e-3 ? k : 1.0e-3;
    float shape = abs(k) > 1.0e-3 ? (1.0 - exp(-kk)) / kk : 1.0 - 0.5 * k;
    float od = cFog.x * max(dist - cFog.z, 0.0) * shape;
    float af = saturate((1.0 - exp(-od)) * cFog.w * cFogColor.w);
    T *= 1.0 - af;
    S = S * (1.0 - af) + cFogColor.rgb * af;

    // the shafts (PS_VolComposite): a screen blend, out = dst * (1 - L) + L. The
    // texture holds the light gathered up to the scene behind (or the march's
    // end); this fragment stands in front of it, so it gets its share.
    float4 vol = tex2Dlod(sVolume, float4(ndc * cVolUV.xy + cVolUV.zw, 0, 0));
    float reach = max(min(vol.a, cVolK.y), 1.0);
    float3 L = saturate(vol.rgb * cVolK.x) * saturate(z / reach);
    T *= 1.0 - L;
    S = S * (1.0 - L) + L;

    float3 rgb = cOutN.rgb + (col.rgb - cOutN.rgb) * T + S * (cOutK.x + cOutK.y * col.a);
    return float4(rgb, col.a);
}
