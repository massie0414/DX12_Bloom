// =============================================================================
// CompositePS.hlsl   [ブルーム (5) 合成]
//   元の HDR 画像 (t0) に、ぼかした光 (t1) を「加算」して、トーンマッピングで表示用の色にする。
//   出力先は sRGB フォーマットのバックバッファなので、ガンマ補正はハードウェアが行う。
// =============================================================================
#include "PostCommon.hlsli"

float4 main(FullscreenVSOut input) : SV_Target
{
    float3 scene = g_texture0.SampleLevel(g_linearClamp, input.uv, 0).rgb;
    float3 bloom = SampleTent9(g_texture1, input.uv, g_bloomTexelSize) * g_bloomScale;

    float3 color;
    switch (g_displayMode)
    {
    case 1:  // ブルームなし (元の画像)
        color = scene;
        break;
    case 2:  // 輝度抽出: しきい値を超えて取り出される部分
        color = BrightFilter(scene);
        break;
    case 3:  // ぼかした光: 元の画像に加算される成分
        color = bloom;
        break;
    case 4:  // 左右比較: 左 = なし / 右 = あり
        color = (input.uv.x < g_splitPosition) ? scene : scene + bloom;
        break;
    default: // 最終結果: 元の画像 + ぼかした光
        color = scene + bloom;
        break;
    }

    color = ACESFilm(color * g_exposure);

    // 左右比較モードの境界線
    if (g_displayMode == 4 && abs(input.uv.x - g_splitPosition) < g_srcTexelSize.x)
    {
        color = lerp(color, float3(1.0, 1.0, 1.0), 0.6);
    }

    return float4(color, 1.0);
}
