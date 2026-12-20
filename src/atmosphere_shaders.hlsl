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
