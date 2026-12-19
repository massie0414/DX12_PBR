// =============================================================================
// SkyPS.hlsl : 手続き的な空 (背景) を描画する
// =============================================================================
#include "Common.hlsli"

struct PSInput
{
    float4 position : SV_Position;
    float2 ndc      : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target
{
    // NDC から視線方向を復元する
    float4 world = mul(float4(input.ndc, 1.0f, 1.0f), g_InvViewProj);
    float3 dir   = normalize(world.xyz / world.w - g_CameraPos);

    float3 color = SkyColor(dir) * g_AmbientIntensity;

    // 太陽円盤
    float sun = saturate(dot(dir, -g_SunDirection));
    color += g_SunColor * (pow(sun, 2000.0f) * 20.0f + pow(sun, 64.0f) * 0.15f);

    return float4(ToneMapACES(color * g_Exposure), 1.0f);
}
