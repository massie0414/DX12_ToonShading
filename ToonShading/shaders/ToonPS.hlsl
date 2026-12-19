// ---------------------------------------------------------------------------
// ToonPS.hlsl - トゥーンシェーディング本体のピクセルシェーダー
//
//   1. Half-Lambert で求めた明るさを g_bands 段階に量子化 (セルシェーディング)
//   2. Blinn-Phong の鏡面反射をしきい値で二値化した「ハイライト」
//   3. 視線と法線の角度から求める「リムライト」
//
//   段差の境界は fwidth() を使って 1px 程度だけ補間し、ジャギーを抑えている。
// ---------------------------------------------------------------------------
#include "Common.hlsli"

// 0..1 の値 x を steps 段階に量子化する (境界はアンチエイリアス)
float Quantize(float x, float steps)
{
    float s     = x * steps;
    float band  = floor(s);
    float f     = frac(s);
    float w     = max(fwidth(s), 1e-4f);
    float blend = smoothstep(1.0f - w, 1.0f, f);   // 次の段へ滑らかに移行
    return saturate((band + blend) / (steps - 1.0f));
}

// しきい値 t で二値化する (境界はアンチエイリアス)
float AAStep(float t, float x)
{
    float w = max(fwidth(x), 1e-4f);
    return smoothstep(t - w, t + w, x);
}

float4 main(ToonVSOutput input) : SV_TARGET
{
    float3 N = normalize(input.normal);
    float3 L = normalize(g_lightDir);
    float3 V = normalize(g_cameraPos - input.worldPos);
    float3 H = normalize(L + V);

    float NdotL = dot(N, L);

    // --- 拡散反射: Half-Lambert を段階化 --------------------------------
    float halfLambert = NdotL * 0.5f + 0.5f;
    float steps       = max(g_bands, 2.0f);
    float toon        = Quantize(halfLambert, steps);

    float3 diffuse = lerp(g_shadeColor.rgb, g_baseColor.rgb, toon) * g_lightColor.rgb;

    // --- 鏡面反射: 二値化したハイライト ---------------------------------
    float specular = pow(saturate(dot(N, H)), 48.0f);
    specular = AAStep(g_specularSize, specular) * step(0.0f, NdotL) * g_specularScale;

    // --- リムライト: 輪郭付近を明るく (光の当たる側を強めに) -----------
    float rim = 1.0f - saturate(dot(N, V));
    rim = AAStep(g_rimThreshold, rim) * saturate(halfLambert + 0.2f) * g_rimStrength * g_rimScale;

    float3 color = diffuse
                 + g_ambientColor.rgb * g_baseColor.rgb
                 + specular * g_lightColor.rgb * 0.6f
                 + rim * g_lightColor.rgb;

    return float4(saturate(color), 1.0f);
}
