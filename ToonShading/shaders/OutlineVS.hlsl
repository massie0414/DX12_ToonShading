// ---------------------------------------------------------------------------
// OutlineVS.hlsl - 背面法 (Inverted Hull) による輪郭線の頂点シェーダー
//
//   頂点を法線方向へ押し出したメッシュを「表面カリング」で描画すると、
//   元のメッシュからはみ出した裏面だけが見え、それが輪郭線になる。
//
//   押し出しはクリップ空間で行い、カメラとの距離に関係なく
//   画面上でほぼ一定のピクセル幅 (g_outlineWidth) になるようにしている。
//   また、立方体のように法線が分割されたメッシュでも輪郭が割れないよう、
//   頂点ごとに平均化した smoothNormal を使用する。
// ---------------------------------------------------------------------------
#include "Common.hlsli"

float4 main(VSInput input) : SV_POSITION
{
    float4 worldPos = mul(float4(input.position, 1.0f), g_world);
    float4 clipPos  = mul(worldPos, g_viewProj);

    float3 worldNormal = normalize(mul(input.smoothNormal, (float3x3)g_worldInvTranspose));
    float2 clipNormal  = mul(float4(worldNormal, 0.0f), g_viewProj).xy;

    float len = length(clipNormal);
    if (len > 1e-5f)
    {
        // ピクセル単位の幅を NDC (-1..1) の幅に変換し、w を掛けて透視除算を打ち消す
        float2 offset = (clipNormal / len) * (g_outlineWidth * g_outlineScale) * 2.0f / g_screenSize;
        clipPos.xy += offset * clipPos.w;
    }

    return clipPos;
}
