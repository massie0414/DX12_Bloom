// =============================================================================
// DownsamplePS.hlsl   [ブルーム (3) 縮小]
//   1 つ前の段のバッファを、半分の大きさのバッファへ縮小する。
// =============================================================================
#include "PostCommon.hlsli"

float4 main(FullscreenVSOut input) : SV_Target
{
    return float4(Downsample13(g_texture0, input.uv, g_srcTexelSize), 1.0);
}
