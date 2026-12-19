// =============================================================================
// SceneMesh.h
//   魔法の剣と地面のポリゴンをプログラムで生成する。
// =============================================================================
#pragma once

#include <DirectXMath.h>

#include <cstdint>
#include <vector>

struct MeshVertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
};

// 1 本の頂点バッファの中で、ある部品が占める範囲
struct MeshPart
{
    uint32_t vertexStart = 0;
    uint32_t vertexCount = 0;
};

struct SceneParts
{
    MeshPart blade;    // 刃 (剣のローカル座標で y=0 が根元、y=bladeLength が先端)
    MeshPart guard;    // つば
    MeshPart gem;      // つばにはめ込んだ宝石
    MeshPart grip;     // 柄
    MeshPart pommel;   // 柄頭
    MeshPart ground;   // 地面 (y=0 の平面)
};

struct SceneMeshData
{
    std::vector<MeshVertex> vertices;   // 三角形リスト (インデックスなし)
    SceneParts parts;
};

SceneMeshData BuildSceneMesh(float bladeLength);
