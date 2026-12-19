// =============================================================================
// ParticlePS.hlsl
//   光の粒: 中心ほど明るい丸い点 (加算合成で描かれる)。
// =============================================================================
#include "Common.hlsli"

float4 main(ParticleVSOut input) : SV_Target
{
    float falloff = saturate(1.0 - dot(input.corner, input.corner));
    falloff *= falloff;
    return float4(input.color * falloff, 0.0);
}
