// =============================================================================
// MeshCommon.hlsli
//   地面と剣の描画 (MeshVS / MeshPS) で共有する定義。
// =============================================================================
#ifndef MESH_COMMON_HLSLI
#define MESH_COMMON_HLSLI

#include "Common.hlsli"

// C++ の ObjectConstants (src/ShaderConstants.h) と同じ並び。ルート定数として描画ごとに渡される
cbuffer ObjectConstants : register(b0)
{
    float4x4 g_world;
    float4   g_baseColor;   // rgb: 反射色 (アルベド)
    float4   g_emissive;    // rgb: 自己発光色 (HDR なので 1.0 を超えてよい)
    float4   g_material;    // x: 鏡面反射の鋭さ, y: 鏡面反射の強さ, z: 模様の種類
};

// 模様の種類 (C++ の SurfacePattern と一致させる)
static const uint PATTERN_NONE   = 0;
static const uint PATTERN_BLADE  = 1;
static const uint PATTERN_GEM    = 2;
static const uint PATTERN_GROUND = 3;

struct MeshVSOut
{
    float4 position : SV_Position;
    float3 worldPos : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float3 localPos : TEXCOORD2;   // モデル空間の位置 (刃の模様の計算に使う)
};

#endif // MESH_COMMON_HLSLI
