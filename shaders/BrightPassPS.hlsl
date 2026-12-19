// =============================================================================
// BrightPassPS.hlsl   [ブルーム (2) 輝度抽出]
//   HDR シーン (フル解像度) から、しきい値を超える明るい部分だけを取り出して
//   1/2 解像度のバッファへ書き込む。
// =============================================================================
#include "PostCommon.hlsli"

// Karis average 用の重み: 明るいサンプルほど重みを小さくする。
// 1 ピクセルだけ極端に明るい点 (光の粒など) がそのまま大きな光の玉に広がり、
// フレームごとにチカチカする現象 (firefly) を抑える。
float KarisWeight(float3 color)
{
    return 1.0 / (1.0 + Brightness(color));
}

float4 main(FullscreenVSOut input) : SV_Target
{
    // 出力 1 ピクセル = 入力 2x2 ピクセル。
    // ±1 テクセルずらした 4 点をバイリニアで読むと、入力 4x4 ピクセルの平均になる。
    float2 o = g_srcTexelSize;
    float3 c0 = g_texture0.SampleLevel(g_linearClamp, input.uv + float2(-o.x, -o.y), 0).rgb;
    float3 c1 = g_texture0.SampleLevel(g_linearClamp, input.uv + float2( o.x, -o.y), 0).rgb;
    float3 c2 = g_texture0.SampleLevel(g_linearClamp, input.uv + float2(-o.x,  o.y), 0).rgb;
    float3 c3 = g_texture0.SampleLevel(g_linearClamp, input.uv + float2( o.x,  o.y), 0).rgb;

    float w0 = KarisWeight(c0);
    float w1 = KarisWeight(c1);
    float w2 = KarisWeight(c2);
    float w3 = KarisWeight(c3);
    float3 color = (c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3) / (w0 + w1 + w2 + w3);

    // しきい値を超えた分だけを残す
    return float4(BrightFilter(color), 1.0);
}
