// =============================================================================
// Common.hlsli
//   PBR シェーダー共通の定数バッファ・ライティング関数
// =============================================================================
#ifndef COMMON_HLSLI
#define COMMON_HLSLI

static const float PI = 3.14159265359f;
static const uint  MAX_POINT_LIGHTS = 4;

// フレーム単位の定数 (C++ 側 FrameConstants とレイアウトを一致させること)
cbuffer FrameConstants : register(b0)
{
    float4x4 g_ViewProj;
    float4x4 g_InvViewProj;
    float3   g_CameraPos;
    float    g_Exposure;
    float3   g_SunDirection;      // 光が進む方向 (ワールド空間, 正規化済み)
    float    g_AmbientIntensity;
    float3   g_SunColor;          // 色 * 強度
    uint     g_PointLightCount;
    float4   g_PointLightPos[MAX_POINT_LIGHTS];   // xyz = 位置
    float4   g_PointLightColor[MAX_POINT_LIGHTS]; // rgb = 色 * 強度
};

// オブジェクト単位の定数 (ルート定数)
cbuffer ObjectConstants : register(b1)
{
    float4x4 g_World;
    float3   g_Albedo;
    float    g_Metallic;
    float    g_Roughness;
    float    g_AO;
    float    g_Emissive;
    float    g_Padding;
};

// -----------------------------------------------------------------------------
// 手続き的な空 (環境光) : 環境マップの代わりに使う
// -----------------------------------------------------------------------------
static const float3 SKY_ZENITH  = float3(0.18f, 0.36f, 0.80f);
static const float3 SKY_HORIZON = float3(0.80f, 0.85f, 0.95f);
static const float3 SKY_GROUND  = float3(0.20f, 0.17f, 0.14f);

float3 SkyColor(float3 dir)
{
    float  y     = dir.y;
    float3 upper = lerp(SKY_HORIZON, SKY_ZENITH, pow(saturate(y), 0.5f));
    float3 lower = lerp(SKY_HORIZON, SKY_GROUND, pow(saturate(-y), 0.35f));
    return (y >= 0.0f) ? upper : lower;
}

// 拡散反射用の放射照度 (法線方向の半球を大雑把に積分したもの)
float3 SkyIrradiance(float3 n)
{
    float3 skyAvg = lerp(SKY_HORIZON, SKY_ZENITH, 0.6f);
    return lerp(SKY_GROUND, skyAvg, saturate(n.y * 0.5f + 0.5f));
}

// 粗さに応じてぼかした鏡面反射用の環境光 (プレフィルタ済み環境マップの近似)
float3 SkyPrefiltered(float3 r, float3 n, float roughness)
{
    float3 sharp   = SkyColor(r);
    float3 blurred = SkyIrradiance(normalize(lerp(r, n, roughness)));
    return lerp(sharp, blurred, saturate(roughness * roughness * 1.5f + roughness * 0.3f));
}

// -----------------------------------------------------------------------------
// Cook-Torrance BRDF
// -----------------------------------------------------------------------------

// 法線分布関数 : GGX / Trowbridge-Reitz
float DistributionGGX(float NdotH, float roughness)
{
    float a  = roughness * roughness;
    float a2 = a * a;
    float d  = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    return a2 / max(PI * d * d, 1e-7f);
}

// 幾何減衰項 : Schlick-GGX (直接光用 k = (r+1)^2 / 8)
float GeometrySchlickGGX(float NdotX, float roughness)
{
    float r = roughness + 1.0f;
    float k = (r * r) / 8.0f;
    return NdotX / (NdotX * (1.0f - k) + k);
}

float GeometrySmith(float NdotV, float NdotL, float roughness)
{
    return GeometrySchlickGGX(NdotV, roughness) * GeometrySchlickGGX(NdotL, roughness);
}

// フレネル項 : Schlick 近似
float3 FresnelSchlick(float cosTheta, float3 F0)
{
    return F0 + (1.0f - F0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

// 環境光用 : 粗さを考慮した Schlick 近似
float3 FresnelSchlickRoughness(float cosTheta, float3 F0, float roughness)
{
    return F0 + (max((1.0f - roughness).xxx, F0) - F0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

// 事前積分 BRDF の解析近似 (Karis, "Physically Based Shading on Mobile")
float3 EnvBRDFApprox(float3 F0, float roughness, float NdotV)
{
    const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
    const float4 c1 = float4( 1.0f,  0.0425f,  1.040f, -0.040f);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28f * NdotV)) * r.x + r.y;
    float2 AB = float2(-1.04f, 1.04f) * a004 + r.zw;
    return F0 * AB.x + AB.y;
}

// 1 つのライトからの反射放射輝度を計算する
float3 EvaluateLight(float3 N, float3 V, float3 L, float3 radiance,
                     float3 albedo, float metallic, float roughness, float3 F0)
{
    float3 H = normalize(V + L);
    float NdotL = saturate(dot(N, L));
    float NdotV = max(dot(N, V), 1e-4f);
    float NdotH = saturate(dot(N, H));
    float HdotV = saturate(dot(H, V));

    float  D = DistributionGGX(NdotH, roughness);
    float  G = GeometrySmith(NdotV, NdotL, roughness);
    float3 F = FresnelSchlick(HdotV, F0);

    float3 specular = (D * G * F) / max(4.0f * NdotV * NdotL, 1e-4f);

    // エネルギー保存 : 鏡面反射しなかった分が拡散反射になる (金属は拡散反射なし)
    float3 kD = (1.0f - F) * (1.0f - metallic);
    float3 diffuse = kD * albedo / PI;

    return (diffuse + specular) * radiance * NdotL;
}

// -----------------------------------------------------------------------------
// トーンマッピング (ACES filmic 近似, Narkowicz 2015)
//   出力はリニア値。sRGB レンダーターゲットへの書き込み時にガンマ補正される。
// -----------------------------------------------------------------------------
float3 ToneMapACES(float3 x)
{
    const float a = 2.51f, b = 0.03f, c = 2.43f, d = 0.59f, e = 0.14f;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

#endif // COMMON_HLSLI
