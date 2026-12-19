// =============================================================================
// MeshVS.hlsl
//   地面と剣の頂点シェーダー。
// =============================================================================
#include "MeshCommon.hlsli"

struct MeshVSIn
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
};

MeshVSOut main(MeshVSIn input)
{
    MeshVSOut output;
    float4 worldPos = mul(float4(input.position, 1.0), g_world);
    output.position = mul(worldPos, g_viewProj);
    output.worldPos = worldPos.xyz;
    output.normal = mul(input.normal, (float3x3)g_world);   // 拡大縮小を含まない行列なのでそのまま使える
    output.localPos = input.position;
    return output;
}
