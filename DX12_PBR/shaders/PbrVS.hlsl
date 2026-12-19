// =============================================================================
// PbrVS.hlsl : PBR メッシュ用頂点シェーダー
// =============================================================================
#include "Common.hlsli"

struct VSInput
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
};

struct VSOutput
{
    float4 position : SV_Position;
    float3 worldPos : WORLDPOS;
    float3 normal   : NORMAL;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    float4 worldPos = mul(float4(input.position, 1.0f), g_World);
    output.worldPos = worldPos.xyz;
    output.position = mul(worldPos, g_ViewProj);
    // 一様スケールのみを想定しているので、ワールド行列の 3x3 部分で法線を変換する
    output.normal   = mul(input.normal, (float3x3)g_World);
    return output;
}
