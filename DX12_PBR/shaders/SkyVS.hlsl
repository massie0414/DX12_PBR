// =============================================================================
// SkyVS.hlsl : 画面全体を覆う三角形を生成する (頂点バッファ不要)
// =============================================================================
struct VSOutput
{
    float4 position : SV_Position;
    float2 ndc      : TEXCOORD0;
};

VSOutput main(uint vertexId : SV_VertexID)
{
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    VSOutput output;
    output.ndc      = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    output.position = float4(output.ndc, 1.0f, 1.0f); // 遠クリップ面
    return output;
}
