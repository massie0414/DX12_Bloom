// =============================================================================
// Common.hlsli
//   すべてのシェーダーで共有する定義。
//   レジスタの割り当ては C++ 側のルートシグネチャ (BloomApp::CreateRootSignature) と対応している。
//     b0     : ルート定数 (メッシュ = ObjectConstants / ポストエフェクト = PostConstants)
//     b1     : フレームごとの定数 (FrameConstants)
//     t0, t1 : 入力テクスチャ
//     s0     : バイリニア補間 + クランプのサンプラー
// =============================================================================
#ifndef COMMON_HLSLI
#define COMMON_HLSLI

// C++ の FrameConstants (src/ShaderConstants.h) と同じ並びにすること
cbuffer FrameConstants : register(b1)
{
    float4x4 g_viewProj;
    float4x4 g_invViewProj;
    float4x4 g_swordWorld;
    float3   g_cameraPos;
    float    g_time;
    float3   g_cameraRight;
    float    g_glowPulse;        // 魔力の明滅 (1.0 前後)
    float3   g_cameraUp;
    float    g_bladeLength;
    float3   g_bladeBase;        // 刃の根元 (ワールド座標)
    float    g_padding0;
    float3   g_bladeTip;         // 刃の先端 (ワールド座標)
    float    g_padding1;
    float3   g_bladeLightColor;  // 刃が周囲を照らす光の色
    float    g_padding2;
};

SamplerState g_linearClamp : register(s0);

static const float PI = 3.14159265;

// 月の方向 (夜空の描画とライティングで共有する)
static const float3 kMoonDirection = float3(-0.7629, 0.1424, -0.6307);

struct FullscreenVSOut
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

struct ParticleVSOut
{
    float4 position : SV_Position;
    float2 corner   : TEXCOORD0;   // 四角形の中の位置 (-1～1)
    float3 color    : COLOR0;      // HDR の色
};

// 整数ハッシュ (lowbias32)。シェーダー内で乱数の代わりに使う
uint HashUint(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// 0～1 の一様乱数
float Hash01(uint x)
{
    return float(HashUint(x) >> 8) * (1.0 / 16777216.0);
}

uint HashCell(int3 cell)
{
    return HashUint(asuint(cell.x) + HashUint(asuint(cell.y) + HashUint(asuint(cell.z))));
}

#endif // COMMON_HLSLI
