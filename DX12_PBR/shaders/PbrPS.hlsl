// =============================================================================
// PbrPS.hlsl : Cook-Torrance (GGX) によるメタリック/ラフネス PBR ピクセルシェーダー
// =============================================================================
#include "Common.hlsli"

struct PSInput
{
    float4 position : SV_Position;
    float3 worldPos : WORLDPOS;
    float3 normal   : NORMAL;
};

float4 main(PSInput input) : SV_Target
{
    // 発光オブジェクト (ライトの位置表示用) はライティングしない
    if (g_Emissive > 0.0f)
    {
        return float4(ToneMapACES(g_Albedo * g_Emissive * g_Exposure), 1.0f);
    }

    float3 N = normalize(input.normal);
    float3 V = normalize(g_CameraPos - input.worldPos);

    float3 albedo    = g_Albedo;
    float  metallic  = saturate(g_Metallic);
    float  roughness = clamp(g_Roughness, 0.04f, 1.0f);

    // 非金属は F0 = 0.04、金属はアルベドを F0 として使う
    float3 F0 = lerp(0.04f.xxx, albedo, metallic);

    float3 Lo = 0.0f;

    // --- 平行光源 (太陽) ---
    Lo += EvaluateLight(N, V, -g_SunDirection, g_SunColor, albedo, metallic, roughness, F0);

    // --- 点光源 (逆二乗減衰) ---
    [unroll]
    for (uint i = 0; i < MAX_POINT_LIGHTS; ++i)
    {
        if (i >= g_PointLightCount) break;

        float3 toLight  = g_PointLightPos[i].xyz - input.worldPos;
        float  dist2    = max(dot(toLight, toLight), 1e-4f);
        float3 L        = toLight * rsqrt(dist2);
        float3 radiance = g_PointLightColor[i].rgb / dist2;

        Lo += EvaluateLight(N, V, L, radiance, albedo, metallic, roughness, F0);
    }

    // --- 環境光 (IBL の近似 : 手続き的な空 + 解析的な事前積分 BRDF) ---
    float  NdotV = max(dot(N, V), 1e-4f);
    float3 F     = FresnelSchlickRoughness(NdotV, F0, roughness);
    float3 kD    = (1.0f - F) * (1.0f - metallic);

    float3 irradiance  = SkyIrradiance(N);
    float3 diffuseIBL  = kD * irradiance * albedo;

    float3 R           = reflect(-V, N);
    float3 prefiltered = SkyPrefiltered(R, N, roughness);
    float3 specularIBL = prefiltered * EnvBRDFApprox(F0, roughness, NdotV);

    float3 ambient = (diffuseIBL + specularIBL) * g_AO * g_AmbientIntensity;

    float3 color = (ambient + Lo) * g_Exposure;
    return float4(ToneMapACES(color), 1.0f);
}
