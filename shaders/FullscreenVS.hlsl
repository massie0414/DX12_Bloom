// =============================================================================
// FullscreenVS.hlsl
//   頂点バッファを使わず、画面全体を覆う大きな三角形を 1 枚描く。
//   C++ 側は DrawInstanced(3, 1, 0, 0) を呼ぶだけ。夜空とブルームの全パスで使う。
// =============================================================================
#include "Common.hlsli"

FullscreenVSOut main(uint vertexId : SV_VertexID)
{
    FullscreenVSOut output;
    // vertexId 0, 1, 2 → uv (0,0), (2,0), (0,2)。画面 (uv 0～1) をすっぽり覆う
    output.uv = float2((vertexId << 1) & 2, vertexId & 2);
    output.position = float4(output.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return output;
}
