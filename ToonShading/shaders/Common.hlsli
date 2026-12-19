// ---------------------------------------------------------------------------
// Common.hlsli
//   全シェーダーで共有する定数バッファと頂点構造体の定義。
//   C++ 側の SceneConstants / ObjectConstants (main.cpp) とレイアウトを一致させること。
// ---------------------------------------------------------------------------

cbuffer SceneConstants : register(b0)
{
    float4x4 g_viewProj;        // ビュー × プロジェクション行列
    float3   g_lightDir;        // 「光源へ向かう」方向 (ワールド空間, 正規化済み)
    float    g_time;            // 経過時間 [秒]
    float3   g_cameraPos;       // カメラ位置 (ワールド空間)
    float    g_bands;           // 陰影の段階数 (2 以上)
    float4   g_lightColor;      // ライト色
    float4   g_ambientColor;    // 環境光色
    float4   g_outlineColor;    // 輪郭線の色
    float2   g_screenSize;      // 画面サイズ [px]
    float    g_outlineWidth;    // 輪郭線の太さ [px]
    float    g_specularSize;    // ハイライトのしきい値 (0..1, 大きいほど小さい)
    float    g_rimThreshold;    // リムライトのしきい値 (0..1)
    float    g_rimStrength;     // リムライトの強さ
    float2   g_scenePad;
};

cbuffer ObjectConstants : register(b1)
{
    float4x4 g_world;               // ワールド行列
    float4x4 g_worldInvTranspose;   // 法線変換用 (ワールド行列の逆転置)
    float4   g_baseColor;           // 明部の色
    float4   g_shadeColor;          // 暗部の色
    float    g_outlineScale;        // 輪郭線の太さの倍率 (0 で輪郭なし)
    float    g_specularScale;       // ハイライトの強さの倍率
    float    g_rimScale;            // リムライトの強さの倍率
    float    g_objectPad;
};

struct VSInput
{
    float3 position     : POSITION;
    float3 normal       : NORMAL;
    float3 smoothNormal : TEXCOORD0;    // 輪郭押し出し用の平滑化法線
};

struct ToonVSOutput
{
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float3 normal   : TEXCOORD1;
};
