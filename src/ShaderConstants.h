// =============================================================================
// ShaderConstants.h
//   シェーダーに渡す定数の C++ 側の定義。
//   HLSL の cbuffer と「同じ並び・同じサイズ」になるようにしている。
//   (float3 の直後に float を 1 つ置くと、HLSL の 16 バイト境界のパッキングと一致する)
//   行列は DirectXMath (行ベクトル) の行列を転置して格納し、HLSL 側では mul(v, M) で使う。
// =============================================================================
#pragma once

#include <DirectXMath.h>
#include <cstdint>

// Common.hlsli : cbuffer FrameConstants : register(b1)  -- 1 フレームに 1 回更新
struct FrameConstants
{
    DirectX::XMFLOAT4X4 viewProj;
    DirectX::XMFLOAT4X4 invViewProj;
    DirectX::XMFLOAT4X4 swordWorld;
    DirectX::XMFLOAT3 cameraPos;       float time;
    DirectX::XMFLOAT3 cameraRight;     float glowPulse;     // 魔力の明滅 (1.0 前後)
    DirectX::XMFLOAT3 cameraUp;        float bladeLength;
    DirectX::XMFLOAT3 bladeBase;       float padding0;      // 刃の根元 (ワールド座標)
    DirectX::XMFLOAT3 bladeTip;        float padding1;      // 刃の先端 (ワールド座標)
    DirectX::XMFLOAT3 bladeLightColor; float padding2;      // 刃が周囲を照らす光の色
};

// MeshCommon.hlsli : cbuffer ObjectConstants : register(b0)  -- ルート定数で描画ごとに渡す
struct ObjectConstants
{
    DirectX::XMFLOAT4X4 world;
    DirectX::XMFLOAT4 baseColor;   // rgb: 反射色 (アルベド)
    DirectX::XMFLOAT4 emissive;    // rgb: 自己発光色。HDR なので 1.0 を超えてよい
    DirectX::XMFLOAT4 material;    // x: 鏡面反射の鋭さ, y: 鏡面反射の強さ, z: 模様の種類 (SurfacePattern)
};

// PostCommon.hlsli : cbuffer PostConstants : register(b0)  -- ルート定数でパスごとに渡す
struct PostConstants
{
    DirectX::XMFLOAT2 srcTexelSize;    // 入力テクスチャ t0 の 1 テクセルの大きさ (1/幅, 1/高さ)
    DirectX::XMFLOAT2 blurDirection;   // ぼかす方向 (1,0)=横 / (0,1)=縦
    float threshold;                   // 抽出のしきい値
    float knee;                        // しきい値付近をなめらかにつなぐ幅 (soft knee)
    float bloomScale;                  // 合成時にブルームへ掛ける倍率
    float exposure;                    // 露出
    DirectX::XMFLOAT2 bloomTexelSize;  // ブルームテクスチャ t1 の 1 テクセルの大きさ
    uint32_t displayMode;              // 表示モード (DisplayMode)
    float splitPosition;               // 左右比較モードの境界 (0～1)
};

// メッシュの表面の模様 (MeshCommon.hlsli の PATTERN_* と一致させる)
enum SurfacePattern : uint32_t
{
    SurfacePattern_None = 0,
    SurfacePattern_Blade = 1,    // 刃: 中心ほど強く光り、光の波が流れる
    SurfacePattern_Gem = 2,      // 宝石: 視線に向いた面がきらめく
    SurfacePattern_Ground = 3,   // 地面: 石畳と光る魔法陣
};

static_assert(sizeof(FrameConstants) == 18 * 16, "FrameConstants must match the HLSL cbuffer layout");
static_assert(sizeof(ObjectConstants) == 28 * 4, "ObjectConstants must match the HLSL cbuffer layout");
static_assert(sizeof(PostConstants) == 12 * 4, "PostConstants must match the HLSL cbuffer layout");
