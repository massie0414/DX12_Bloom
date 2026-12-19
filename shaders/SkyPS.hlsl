// =============================================================================
// SkyPS.hlsl
//   夜空: グラデーション + 星 + 月。
//   月や一部の星は 1.0 を超える明るさにしてあり、ブルームで周りに光がにじむ。
// =============================================================================
#include "Common.hlsli"

float ValueNoise(float2 p)
{
    int2 cell = int2(floor(p));
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = Hash01(HashCell(int3(cell, 0)));
    float b = Hash01(HashCell(int3(cell + int2(1, 0), 0)));
    float c = Hash01(HashCell(int3(cell + int2(0, 1), 0)));
    float d = Hash01(HashCell(int3(cell + int2(1, 1), 0)));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// 方向ベクトルを 3D の格子に分け、ところどころの格子に星を 1 つ置く
float3 Stars(float3 dir)
{
    float3 p = dir * 160.0;
    int3 cell = int3(floor(p));
    uint h = HashCell(cell);

    float3 result = 0.0;
    if (Hash01(h) < 0.035)
    {
        float3 center = float3(Hash01(h ^ 0x68bc21ebu), Hash01(h ^ 0x02e5be93u), Hash01(h ^ 0x967a889bu)) * 0.6 + 0.2;
        float d = length(p - float3(cell) - center);
        float shape = saturate(1.0 - d * 4.0);
        shape *= shape;

        // ほとんどの星は暗く、ごく一部だけ 1.0 を超えるほど明るい
        float brightness = 0.25 + 2.2 * pow(Hash01(h ^ 0x5bd1e995u), 6.0);
        float twinkle = 0.75 + 0.25 * sin(g_time * (1.5 + 3.0 * Hash01(h + 7u)) + Hash01(h + 13u) * 50.0);
        float3 tint = lerp(float3(0.75, 0.85, 1.0), float3(1.0, 0.9, 0.75), Hash01(h + 29u));
        result = tint * (shape * brightness * twinkle);
    }
    return result;
}

float3 Moon(float3 dir)
{
    const float radius = 0.038;   // 角半径 [rad] (見栄えのため実際の月より大きい)
    float angle = acos(saturate(dot(dir, kMoonDirection)));

    float3 result = 0.0;
    if (angle < radius)
    {
        // 月面上の 2 次元座標を作り、ノイズで「海」(暗い模様) を描く
        float3 tangent = normalize(cross(kMoonDirection, float3(0.0, 1.0, 0.0)));
        float3 bitangent = cross(tangent, kMoonDirection);
        float2 q = float2(dot(dir, tangent), dot(dir, bitangent)) / radius;
        float maria = ValueNoise(q * 2.5 + 3.0) * 0.6 + ValueNoise(q * 6.0 + 11.0) * 0.4;
        float shade = lerp(1.0, 0.7, smoothstep(0.45, 0.7, maria));

        float edge = 1.0 - smoothstep(radius * 0.93, radius, angle);   // 縁をなめらかに
        float limb = 1.0 - 0.3 * pow(saturate(angle / radius), 2.0);   // 周辺をわずかに暗く
        result = float3(1.0, 0.94, 0.82) * (2.0 * shade * limb * edge);
    }
    return result;
}

float4 main(FullscreenVSOut input) : SV_Target
{
    // 画面上の位置から視線の方向を復元する (NDC の奥の面の点をワールド座標へ戻す)
    float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    float4 farPoint = mul(float4(ndc, 1.0, 1.0), g_invViewProj);
    float3 dir = normalize(farPoint.xyz / farPoint.w - g_cameraPos);

    float3 zenith = float3(0.004, 0.006, 0.018);
    float3 horizon = float3(0.040, 0.030, 0.075);   // MeshPS.hlsl の kFogColor と同じ
    float3 color = lerp(horizon, zenith, sqrt(saturate(dir.y)));

    if (dir.y > 0.0)
    {
        color += Stars(dir) * smoothstep(0.0, 0.08, dir.y);
        color += Moon(dir);
    }
    return float4(color, 1.0);
}
