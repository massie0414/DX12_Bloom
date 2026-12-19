// =============================================================================
// PostCommon.hlsli
//   ブルーム (ポストエフェクト) の各パスで共有する定義とフィルター。
// =============================================================================
#ifndef POST_COMMON_HLSLI
#define POST_COMMON_HLSLI

#include "Common.hlsli"

// C++ の PostConstants (src/ShaderConstants.h) と同じ並び。ルート定数としてパスごとに渡される
cbuffer PostConstants : register(b0)
{
    float2 g_srcTexelSize;     // 入力テクスチャ t0 の 1 テクセルの大きさ (1/幅, 1/高さ)
    float2 g_blurDirection;    // ぼかす方向 (1,0)=横 / (0,1)=縦
    float  g_threshold;        // 抽出のしきい値
    float  g_knee;             // しきい値付近をなめらかにつなぐ幅 (soft knee)
    float  g_bloomScale;       // 合成時にブルームへ掛ける倍率
    float  g_exposure;         // 露出
    float2 g_bloomTexelSize;   // ブルームテクスチャ t1 の 1 テクセルの大きさ
    uint   g_displayMode;      // 表示モード
    float  g_splitPosition;    // 左右比較モードの境界 (0～1)
};

Texture2D<float4> g_texture0 : register(t0);
Texture2D<float4> g_texture1 : register(t1);

// 明るさの指標: RGB の最大値。色の濃い光 (青い刃など) も取りこぼさない
float Brightness(float3 color)
{
    return max(color.r, max(color.g, color.b));
}

// しきい値を超えた明るさだけを残す。
// しきい値ちょうどで急に切ると光の境目が目立つので、
// [threshold - knee, threshold + knee] の範囲を 2 次曲線でなめらかにつなぐ (soft knee)。
float3 BrightFilter(float3 color)
{
    float brightness = Brightness(color);
    float soft = clamp(brightness - g_threshold + g_knee, 0.0, 2.0 * g_knee);
    soft = soft * soft / (4.0 * g_knee + 1e-4);
    float contribution = max(soft, brightness - g_threshold) / max(brightness, 1e-4);
    return color * contribution;
}

// 13 タップの縮小フィルター
// (Jimenez, "Next Generation Post Processing in Call of Duty: Advanced Warfare", SIGGRAPH 2014)
// 単純な 2x2 平均よりもエイリアシング (ちらつき) が起きにくい。
float3 Downsample13(Texture2D<float4> tex, float2 uv, float2 texel)
{
    float3 a = tex.SampleLevel(g_linearClamp, uv + texel * float2(-2.0, -2.0), 0).rgb;
    float3 b = tex.SampleLevel(g_linearClamp, uv + texel * float2( 0.0, -2.0), 0).rgb;
    float3 c = tex.SampleLevel(g_linearClamp, uv + texel * float2( 2.0, -2.0), 0).rgb;
    float3 d = tex.SampleLevel(g_linearClamp, uv + texel * float2(-1.0, -1.0), 0).rgb;
    float3 e = tex.SampleLevel(g_linearClamp, uv + texel * float2( 1.0, -1.0), 0).rgb;
    float3 f = tex.SampleLevel(g_linearClamp, uv + texel * float2(-2.0,  0.0), 0).rgb;
    float3 g = tex.SampleLevel(g_linearClamp, uv, 0).rgb;
    float3 h = tex.SampleLevel(g_linearClamp, uv + texel * float2( 2.0,  0.0), 0).rgb;
    float3 i = tex.SampleLevel(g_linearClamp, uv + texel * float2(-1.0,  1.0), 0).rgb;
    float3 j = tex.SampleLevel(g_linearClamp, uv + texel * float2( 1.0,  1.0), 0).rgb;
    float3 k = tex.SampleLevel(g_linearClamp, uv + texel * float2(-2.0,  2.0), 0).rgb;
    float3 l = tex.SampleLevel(g_linearClamp, uv + texel * float2( 0.0,  2.0), 0).rgb;
    float3 m = tex.SampleLevel(g_linearClamp, uv + texel * float2( 2.0,  2.0), 0).rgb;

    // 中央の 4 点に合計 0.5、四隅の 2x2 ブロック 4 つに 0.125 ずつの重み
    float3 result = (d + e + i + j) * 0.125;
    result += (a + b + f + g) * 0.03125;
    result += (b + c + g + h) * 0.03125;
    result += (f + g + k + l) * 0.03125;
    result += (g + h + l + m) * 0.03125;
    return result;
}

// 3x3 のテントフィルターで拡大サンプリングする。
// 小さなバッファをそのまま引き伸ばすと出るブロック状のムラを防ぐ。
float3 SampleTent9(Texture2D<float4> tex, float2 uv, float2 texel)
{
    float4 d = texel.xyxy * float4(1.0, 1.0, -1.0, 0.0);
    float3 s;
    s  = tex.SampleLevel(g_linearClamp, uv - d.xy, 0).rgb;
    s += tex.SampleLevel(g_linearClamp, uv - d.wy, 0).rgb * 2.0;
    s += tex.SampleLevel(g_linearClamp, uv - d.zy, 0).rgb;
    s += tex.SampleLevel(g_linearClamp, uv + d.zw, 0).rgb * 2.0;
    s += tex.SampleLevel(g_linearClamp, uv, 0).rgb * 4.0;
    s += tex.SampleLevel(g_linearClamp, uv + d.xw, 0).rgb * 2.0;
    s += tex.SampleLevel(g_linearClamp, uv + d.zy, 0).rgb;
    s += tex.SampleLevel(g_linearClamp, uv + d.wy, 0).rgb * 2.0;
    s += tex.SampleLevel(g_linearClamp, uv + d.xy, 0).rgb;
    return s * (1.0 / 16.0);
}

// ACES Filmic トーンマッピングの近似式 (Krzysztof Narkowicz, "ACES Filmic Tone Mapping Curve", 2016)
// 0～∞ の HDR の明るさを、ディスプレイに表示できる 0～1 へなめらかに収める。
float3 ACESFilm(float3 x)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    x = max(x, 0.0);
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

#endif // POST_COMMON_HLSLI
