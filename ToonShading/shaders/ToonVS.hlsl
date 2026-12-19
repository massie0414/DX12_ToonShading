// ---------------------------------------------------------------------------
// ToonVS.hlsl - トゥーンシェーディング本体の頂点シェーダー
// ---------------------------------------------------------------------------
#include "Common.hlsli"

ToonVSOutput main(VSInput input)
{
    ToonVSOutput output;

    float4 worldPos = mul(float4(input.position, 1.0f), g_world);
    output.position = mul(worldPos, g_viewProj);
    output.worldPos = worldPos.xyz;
    output.normal   = mul(input.normal, (float3x3)g_worldInvTranspose);

    return output;
}
