// =============================================================================
// SceneMesh.cpp
//   ローポリゴンの剣と地面を三角形リストとして生成する。
//   面ごとに法線を持たせ、カクッとしたフラットシェーディングの見た目にしている。
// =============================================================================
#include "SceneMesh.h"

#include <cmath>
#include <initializer_list>
#include <utility>

using namespace DirectX;

namespace
{
    class MeshBuilder
    {
    public:
        explicit MeshBuilder(std::vector<MeshVertex>& vertices) : m_vertices(vertices) {}

        // 凸形状の部品の追加を始める。interior には部品の内側にある点を渡す。
        // AddTriangle は、法線が interior の反対側 (外側) を向くように頂点の順番を自動でそろえる。
        void BeginPart(const XMFLOAT3& interior)
        {
            m_interior = interior;
            m_partStart = static_cast<uint32_t>(m_vertices.size());
        }

        MeshPart EndPart() const
        {
            return { m_partStart, static_cast<uint32_t>(m_vertices.size()) - m_partStart };
        }

        void AddTriangle(const XMFLOAT3& a, const XMFLOAT3& b, const XMFLOAT3& c)
        {
            const XMVECTOR pa = XMLoadFloat3(&a);
            XMVECTOR pb = XMLoadFloat3(&b);
            XMVECTOR pc = XMLoadFloat3(&c);
            XMVECTOR normal = XMVector3Cross(XMVectorSubtract(pb, pa), XMVectorSubtract(pc, pa));

            const XMVECTOR outward = XMVectorSubtract(pa, XMLoadFloat3(&m_interior));
            if (XMVectorGetX(XMVector3Dot(normal, outward)) < 0.0f)
            {
                // Direct3D の既定では「画面上で時計回り」の三角形が表面になる。
                // 左手座標系では cross(b - a, c - a) が手前を向く並びが時計回りなので、逆向きなら入れ替える。
                std::swap(pb, pc);
                normal = XMVectorNegate(normal);
            }
            normal = XMVector3Normalize(normal);

            Push(pa, normal);
            Push(pb, normal);
            Push(pc, normal);
        }

        // a → b → c → d と外周をたどる四角形
        void AddQuad(const XMFLOAT3& a, const XMFLOAT3& b, const XMFLOAT3& c, const XMFLOAT3& d)
        {
            AddTriangle(a, b, c);
            AddTriangle(a, c, d);
        }

    private:
        void Push(FXMVECTOR position, FXMVECTOR normal)
        {
            MeshVertex vertex = {};
            XMStoreFloat3(&vertex.position, position);
            XMStoreFloat3(&vertex.normal, normal);
            m_vertices.push_back(vertex);
        }

        std::vector<MeshVertex>& m_vertices;
        XMFLOAT3 m_interior = {};
        uint32_t m_partStart = 0;
    };

    // 刃: 菱形の断面を持つ細長い形。根元から 80% の位置で先端に向かってすぼまる
    MeshPart AddBlade(MeshBuilder& builder, float length)
    {
        builder.BeginPart({ 0.0f, length * 0.5f, 0.0f });

        struct Section
        {
            float y;
            float halfWidth;
            float halfThickness;
        };
        const Section base = { -0.03f, 0.105f, 0.028f };            // 根元 (つばの中に少し埋める)
        const Section shoulder = { length * 0.80f, 0.092f, 0.024f };  // ここから先端に向けて細くなる
        const XMFLOAT3 tip = { 0.0f, length, 0.0f };

        // 断面の 4 頂点: 刃 (左) → 鎬 (表) → 刃 (右) → 鎬 (裏)
        auto makeRing = [](const Section& s, XMFLOAT3 (&out)[4]) {
            out[0] = { -s.halfWidth, s.y, 0.0f };
            out[1] = { 0.0f, s.y, s.halfThickness };
            out[2] = { s.halfWidth, s.y, 0.0f };
            out[3] = { 0.0f, s.y, -s.halfThickness };
        };
        XMFLOAT3 lower[4];
        XMFLOAT3 upper[4];
        makeRing(base, lower);
        makeRing(shoulder, upper);

        for (int k = 0; k < 4; ++k)
        {
            const int next = (k + 1) % 4;
            builder.AddQuad(lower[k], lower[next], upper[next], upper[k]);
            builder.AddTriangle(upper[k], upper[next], tip);
        }
        builder.AddQuad(lower[0], lower[1], lower[2], lower[3]);   // 底面 (つばに隠れる)

        return builder.EndPart();
    }

    // 6 頂点の八面体。各軸方向の半径を変えて、つば・宝石・柄頭に使う
    MeshPart AddOctahedron(MeshBuilder& builder, const XMFLOAT3& center, const XMFLOAT3& radius)
    {
        builder.BeginPart(center);

        const XMFLOAT3 px = { center.x + radius.x, center.y, center.z };
        const XMFLOAT3 nx = { center.x - radius.x, center.y, center.z };
        const XMFLOAT3 py = { center.x, center.y + radius.y, center.z };
        const XMFLOAT3 ny = { center.x, center.y - radius.y, center.z };
        const XMFLOAT3 pz = { center.x, center.y, center.z + radius.z };
        const XMFLOAT3 nz = { center.x, center.y, center.z - radius.z };

        for (const XMFLOAT3* x : { &px, &nx })
        {
            for (const XMFLOAT3* y : { &py, &ny })
            {
                for (const XMFLOAT3* z : { &pz, &nz })
                {
                    builder.AddTriangle(*x, *y, *z);
                }
            }
        }
        return builder.EndPart();
    }

    // y 軸に沿った角柱 (柄)
    MeshPart AddPrism(MeshBuilder& builder, int sides, float radius, float yTop, float yBottom)
    {
        builder.BeginPart({ 0.0f, (yTop + yBottom) * 0.5f, 0.0f });

        const XMFLOAT3 topCenter = { 0.0f, yTop, 0.0f };
        const XMFLOAT3 bottomCenter = { 0.0f, yBottom, 0.0f };
        for (int i = 0; i < sides; ++i)
        {
            const float a0 = XM_2PI * static_cast<float>(i) / static_cast<float>(sides);
            const float a1 = XM_2PI * static_cast<float>(i + 1) / static_cast<float>(sides);
            const XMFLOAT3 top0 = { radius * std::cos(a0), yTop, radius * std::sin(a0) };
            const XMFLOAT3 top1 = { radius * std::cos(a1), yTop, radius * std::sin(a1) };
            const XMFLOAT3 bottom0 = { top0.x, yBottom, top0.z };
            const XMFLOAT3 bottom1 = { top1.x, yBottom, top1.z };

            builder.AddQuad(top0, top1, bottom1, bottom0);
            builder.AddTriangle(topCenter, top0, top1);
            builder.AddTriangle(bottomCenter, bottom1, bottom0);
        }
        return builder.EndPart();
    }

    // y=0 の大きな正方形
    MeshPart AddGround(MeshBuilder& builder, float halfSize)
    {
        builder.BeginPart({ 0.0f, -1.0f, 0.0f });
        builder.AddQuad({ -halfSize, 0.0f, -halfSize },
                        { halfSize, 0.0f, -halfSize },
                        { halfSize, 0.0f, halfSize },
                        { -halfSize, 0.0f, halfSize });
        return builder.EndPart();
    }
}

SceneMeshData BuildSceneMesh(float bladeLength)
{
    SceneMeshData data;
    MeshBuilder builder(data.vertices);

    data.parts.blade = AddBlade(builder, bladeLength);
    data.parts.guard = AddOctahedron(builder, { 0.0f, 0.0f, 0.0f }, { 0.36f, 0.05f, 0.075f });
    data.parts.gem = AddOctahedron(builder, { 0.0f, 0.0f, 0.0f }, { 0.065f, 0.085f, 0.12f });
    data.parts.grip = AddPrism(builder, 8, 0.032f, -0.03f, -0.50f);
    data.parts.pommel = AddOctahedron(builder, { 0.0f, -0.56f, 0.0f }, { 0.06f, 0.075f, 0.06f });
    data.parts.ground = AddGround(builder, 100.0f);

    return data;
}
