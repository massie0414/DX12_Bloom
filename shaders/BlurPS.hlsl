// =============================================================================
// BlurPS.hlsl   [ブルーム (3) ぼかし]
//   分離可能ガウスぼかし。g_blurDirection の方向 (横 or 縦) にだけぼかす。
//   2 次元のガウスぼかしは「横にぼかしてから縦にぼかす」2 回に分けられるので、
//   13x13 = 169 回の読み込みが 13 + 13 = 26 回で済む。
// =============================================================================
#include "PostCommon.hlsli"

static const int kRadius = 6;        // 中心から左右に 6 テクセル (合計 13 タップ)
static const float kSigma = 2.0;     // ガウス関数の標準偏差 [テクセル]

float4 main(FullscreenVSOut input) : SV_Target
{
    float2 stepUV = g_blurDirection * g_srcTexelSize;

    float3 sum = 0.0;
    float weightSum = 0.0;
    [unroll]
    for (int i = -kRadius; i <= kRadius; ++i)
    {
        // 重みは定数なので、ループ展開時にコンパイラが計算済みの値に置き換える
        float weight = exp(-(float)(i * i) / (2.0 * kSigma * kSigma));
        sum += g_texture0.SampleLevel(g_linearClamp, input.uv + stepUV * i, 0).rgb * weight;
        weightSum += weight;
    }
    return float4(sum / weightSum, 1.0);
}
