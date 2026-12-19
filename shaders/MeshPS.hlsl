// =============================================================================
// MeshPS.hlsl
//   地面と剣のピクセルシェーダー。
//   出力は HDR (16bit 浮動小数点) テクスチャなので、1.0 を超える明るさをそのまま書き込める。
//   刃・宝石・魔法陣の自己発光は 1.0 を大きく超える値にしてあり、これがブルームの光源になる。
// =============================================================================
#include "MeshCommon.hlsli"

static const float3 kMoonLightColor = float3(0.30, 0.34, 0.48);
static const float3 kSkyAmbient = float3(0.090, 0.090, 0.150);      // 上 (夜空) からの環境光
static const float3 kGroundAmbient = float3(0.015, 0.015, 0.022);   // 下 (地面) からの環境光
static const float3 kRimColor = float3(0.20, 0.24, 0.38);           // 輪郭に映り込む夜空の光
static const float3 kFogColor = float3(0.040, 0.030, 0.075);        // 夜空の地平線の色と合わせる

// Blinn-Phong の拡散反射 + 鏡面反射
float3 Shade(float3 N, float3 V, float3 L, float3 lightColor, float3 albedo)
{
    float ndl = saturate(dot(N, L));
    float3 H = normalize(L + V);
    float specular = pow(saturate(dot(N, H)), g_material.x) * g_material.y;
    return lightColor * (albedo + specular) * ndl;
}

// 刃が周囲を照らす光。刃に沿って並べた 4 つの点光源で、細長い光源を近似する
float3 BladeLight(float3 P, float3 N, float3 V, float3 albedo)
{
    float3 result = 0.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float3 lightPos = lerp(g_bladeBase, g_bladeTip, (i + 0.5) / 4.0);
        float3 toLight = lightPos - P;
        float distSq = dot(toLight, toLight);
        float3 L = toLight * rsqrt(max(distSq, 1e-6));
        float attenuation = 1.0 / (1.0 + 3.0 * distSq);
        result += Shade(N, V, L, g_bladeLightColor * attenuation, albedo);
    }
    return result * (g_glowPulse / 4.0);
}

// 刃: 中心線 (鎬) ほど強く光り、根元から先端へ光の波が流れる
float BladePattern(float3 p)
{
    float v = saturate(p.y / g_bladeLength);   // 0 = 根元, 1 = 先端
    float core = exp(-abs(p.x) * 40.0);
    float wave = pow(saturate(0.5 + 0.5 * sin(v * 24.0 - g_time * 4.0)), 8.0);
    float tip = smoothstep(0.85, 1.0, v);
    return 0.45 + 1.1 * core + 0.8 * wave * (0.4 + core) + 0.6 * tip;
}

// 宝石: 視線に向いた面ほど明るく、ゆっくり脈打つ
float GemPattern(float3 N, float3 V)
{
    float facing = pow(saturate(dot(N, V)), 3.0);
    return 0.55 + 0.6 * facing + 0.15 * sin(g_time * 3.1);
}

// 線までの距離から、アンチエイリアスのかかった 0～1 の線の濃さを求める
float LineMask(float distance, float halfWidth, float aa)
{
    return 1.0 - smoothstep(halfWidth - aa, halfWidth + aa, abs(distance));
}

// 円に内接する六芒星 (正三角形 2 つ)。
// 中心から radius/2 離れた直線 6 本を 60 度ずつ回して並べ、円の内側だけを残すと六芒星になる
float Hexagram(float2 p, float radius, float halfWidth, float aa)
{
    float result = 0.0;
    [unroll]
    for (int k = 0; k < 6; ++k)
    {
        float angle = k * (PI / 3.0);
        float2 n = float2(cos(angle), sin(angle));
        result = max(result, LineMask(dot(p, n) - radius * 0.5, halfWidth, aa));
    }
    return result * step(length(p), radius);
}

// 地面: albedo に石畳の模様を掛け、魔法陣の明るさ (0～1) を返す
float GroundPattern(float3 worldPos, float aa, inout float3 albedo)
{
    // 石畳
    float2 tileCoord = worldPos.xz * 0.9;
    int2 tile = int2(floor(tileCoord));
    float2 f = abs(frac(tileCoord) - 0.5);
    float grout = smoothstep(0.45, 0.49, max(f.x, f.y));
    float variation = 0.75 + 0.5 * Hash01(HashCell(int3(tile, 17)));
    albedo *= variation * (1.0 - 0.7 * grout);

    // 魔法陣 (剣の真下で、ゆっくり回転する)
    float2 p = worldPos.xz;
    float r = length(p);
    float spin = g_time * 0.15;
    float s = sin(spin);
    float c = cos(spin);
    float2 q = float2(c * p.x - s * p.y, s * p.x + c * p.y);

    float rings = LineMask(r - 1.60, 0.020, aa) + LineMask(r - 1.42, 0.012, aa) + LineMask(r - 0.55, 0.010, aa);
    float angle = atan2(q.y, q.x);
    float tickDistance = (frac(angle / (2.0 * PI) * 36.0) - 0.5) * (2.0 * PI * r / 36.0);
    float ticks = LineMask(tickDistance, 0.012, aa) * step(1.44, r) * step(r, 1.58);
    float star = Hexagram(q, 1.42, 0.010, aa);
    return saturate(rings + ticks + star);
}

float4 main(MeshVSOut input) : SV_Target
{
    float3 N = normalize(input.normal);
    float3 V = normalize(g_cameraPos - input.worldPos);
    float3 albedo = g_baseColor.rgb;
    float3 emissive = g_emissive.rgb;

    // 魔法陣の線のアンチエイリアス幅 (1 ピクセルに相当する距離)。微分は分岐の外で求める
    float groundAA = max(fwidth(length(input.worldPos.xz)), 1e-4);

    uint pattern = (uint)g_material.z;
    if (pattern == PATTERN_BLADE)
    {
        emissive *= BladePattern(input.localPos);
    }
    else if (pattern == PATTERN_GEM)
    {
        emissive *= GemPattern(N, V);
    }
    else if (pattern == PATTERN_GROUND)
    {
        emissive *= GroundPattern(input.worldPos, groundAA, albedo);
    }

    float3 color = albedo * lerp(kGroundAmbient, kSkyAmbient, N.y * 0.5 + 0.5);
    color += Shade(N, V, kMoonDirection, kMoonLightColor, albedo);
    color += BladeLight(input.worldPos, N, V, albedo);
    // 視線とすれすれの面に夜空が映り込む (フレネル反射の簡易版)。金属ほど強い
    color += kRimColor * (pow(1.0 - saturate(dot(N, V)), 4.0) * g_material.y);

    // 自己発光。ここで 1.0 を超える値を出しておくことが、後でブルームとしてにじむ光の源になる
    color += emissive * g_glowPulse;

    // 遠くの地面を夜空の色になじませる
    float distance = length(g_cameraPos - input.worldPos);
    float fog = 1.0 - exp(-max(distance - 8.0, 0.0) * 0.08);
    color = lerp(color, kFogColor, fog);

    return float4(color, 1.0);
}
