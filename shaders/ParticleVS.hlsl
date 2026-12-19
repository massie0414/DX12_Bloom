// =============================================================================
// ParticleVS.hlsl
//   刃のまわりを舞う光の粒。
//   頂点バッファを使わず、インスタンス番号から乱数を作って位置を計算する。
//   C++ 側は DrawInstanced(6, 粒の数, 0, 0) を呼ぶだけ (1 粒 = 三角形 2 枚の四角形)。
// =============================================================================
#include "Common.hlsli"

static const float2 kCorners[6] =
{
    float2(-1.0, -1.0), float2(-1.0, 1.0), float2(1.0, 1.0),
    float2(-1.0, -1.0), float2(1.0, 1.0), float2(1.0, -1.0),
};

ParticleVSOut main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    uint seed = instanceId * 8u;
    float r0 = Hash01(seed + 0u);
    float r1 = Hash01(seed + 1u);
    float r2 = Hash01(seed + 2u);
    float r3 = Hash01(seed + 3u);
    float r4 = Hash01(seed + 4u);
    float r5 = Hash01(seed + 5u);
    float r6 = Hash01(seed + 6u);
    float r7 = Hash01(seed + 7u);

    // 寿命が来ると同じ乱数で生まれ直す (age: 0 = 発生, 1 = 消滅)
    float lifetime = lerp(1.6, 3.4, r0);
    float age = frac(g_time / lifetime + r1);

    // 剣のローカル空間で刃のまわりに発生させ、らせんを描いて広がりながら昇っていく
    float height = lerp(0.0, g_bladeLength, r2);
    float angle = r3 * 2.0 * PI + age * lerp(1.5, 3.5, r4);
    float radius = 0.05 + age * lerp(0.12, 0.45, r5);
    float3 local = float3(cos(angle) * radius, height, sin(angle) * radius);
    float3 world = mul(float4(local, 1.0), g_swordWorld).xyz;
    world.y += age * lerp(0.2, 0.8, r6);

    float fade = smoothstep(0.0, 0.12, age) * (1.0 - smoothstep(0.55, 1.0, age));
    float size = lerp(0.010, 0.030, r6 * r6);

    // カメラの右・上方向に広げて、常にカメラを向く四角形 (ビルボード) にする
    float2 corner = kCorners[vertexId];
    float3 position = world + (g_cameraRight * corner.x + g_cameraUp * corner.y) * size;

    ParticleVSOut output;
    output.position = mul(float4(position, 1.0), g_viewProj);
    output.corner = corner;

    // 大半は刃と同じ青白い光、一部は宝石と同じマゼンタ。どちらも 1.0 を超える HDR の色
    float3 color = (r7 < 0.15) ? float3(3.0, 0.45, 2.0) : float3(0.8, 2.2, 5.0);
    output.color = color * (lerp(0.4, 1.2, r1) * fade * g_glowPulse);
    return output;
}
