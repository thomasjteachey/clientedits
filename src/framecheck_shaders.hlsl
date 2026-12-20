// framecheck_shaders.hlsl - the dark-pixel counter for framecheck.inl.
// Compiled ahead of time by scripts/build_framecheck_shaders.bat into
// framecheck_shaders.h (ps_2_0), so the client needs no D3DX.
//
// Drawn over a small copy of the finished frame inside an occlusion query:
// only the pixels darker than cThr.x survive, so the query counts them.

sampler2D Src : register(s0);
float4 cThr : register(c0);   // x: luminance (display gamma) under which a pixel counts as dark

float4 PS(float2 uv : TEXCOORD0) : COLOR
{
    float3 c = tex2D(Src, uv).rgb;
    clip(cThr.x - dot(c, float3(0.299, 0.587, 0.114)));
    return float4(0, 0, 0, 1);
}
