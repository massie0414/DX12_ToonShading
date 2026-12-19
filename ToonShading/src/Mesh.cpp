// ---------------------------------------------------------------------------
// Mesh.cpp - 手続き的形状の生成
// ---------------------------------------------------------------------------
#include "Mesh.h"

#include <cmath>

using namespace DirectX;

namespace
{
constexpr float kPi = 3.14159265358979f;

// 4 頂点の四角形 (左下 a, 右下 b, 左上 c, 右上 d) を時計回りの 2 三角形として追加
void AddQuad(std::vector<uint32_t>& indices, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    indices.insert(indices.end(), { a, c, d, a, d, b });
}

// 法線 n の面を追加する。faceUp は面を外から見たときの「上」方向。
void AddFace(MeshData& mesh, FXMVECTOR n, FXMVECTOR faceUp, float half, bool smoothFromPosition)
{
    // 左手座標系で、外から面を見たときの「右」方向 = up × forward (forward = -n)
    XMVECTOR right = XMVector3Cross(faceUp, XMVectorNegate(n));

    const auto base = static_cast<uint32_t>(mesh.vertices.size());
    const float sx[4] = { -1.0f, 1.0f, -1.0f, 1.0f };   // 左下, 右下, 左上, 右上
    const float sy[4] = { -1.0f, -1.0f, 1.0f, 1.0f };

    for (int k = 0; k < 4; ++k)
    {
        XMVECTOR p = XMVectorScale(XMVectorAdd(XMVectorAdd(n, XMVectorScale(right, sx[k])),
                                               XMVectorScale(faceUp, sy[k])), half);
        Vertex v{};
        XMStoreFloat3(&v.position, p);
        XMStoreFloat3(&v.normal, n);
        XMStoreFloat3(&v.smoothNormal, smoothFromPosition ? XMVector3Normalize(p) : n);
        mesh.vertices.push_back(v);
    }
    AddQuad(mesh.indices, base + 0, base + 1, base + 2, base + 3);
}
} // namespace

MeshData CreateSphere(float radius, uint32_t slices, uint32_t stacks)
{
    MeshData mesh;

    // i: 上 (φ=0) から下 (φ=π) へ, j: 経度方向 (θ)
    for (uint32_t i = 0; i <= stacks; ++i)
    {
        const float phi = kPi * static_cast<float>(i) / static_cast<float>(stacks);
        for (uint32_t j = 0; j <= slices; ++j)
        {
            const float theta = 2.0f * kPi * static_cast<float>(j) / static_cast<float>(slices);
            XMFLOAT3 n(std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta));
            mesh.vertices.push_back({ XMFLOAT3(n.x * radius, n.y * radius, n.z * radius), n, n });
        }
    }

    const uint32_t row = slices + 1;
    for (uint32_t i = 0; i < stacks; ++i)
    {
        for (uint32_t j = 0; j < slices; ++j)
        {
            // 外から見ると j 増加が右, i 増加が下
            const uint32_t topLeft     = i * row + j;
            const uint32_t topRight    = i * row + j + 1;
            const uint32_t bottomLeft  = (i + 1) * row + j;
            const uint32_t bottomRight = (i + 1) * row + j + 1;
            AddQuad(mesh.indices, bottomLeft, bottomRight, topLeft, topRight);
        }
    }
    return mesh;
}

MeshData CreateTorus(float majorRadius, float minorRadius, uint32_t ringSegments, uint32_t tubeSegments)
{
    MeshData mesh;

    // i: リング方向 (u), j: チューブ断面方向 (v)
    for (uint32_t i = 0; i <= ringSegments; ++i)
    {
        const float u = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(ringSegments);
        for (uint32_t j = 0; j <= tubeSegments; ++j)
        {
            const float v = 2.0f * kPi * static_cast<float>(j) / static_cast<float>(tubeSegments);
            const float r = majorRadius + minorRadius * std::cos(v);
            XMFLOAT3 p(r * std::cos(u), minorRadius * std::sin(v), r * std::sin(u));
            XMFLOAT3 n(std::cos(v) * std::cos(u), std::sin(v), std::cos(v) * std::sin(u));
            mesh.vertices.push_back({ p, n, n });
        }
    }

    const uint32_t row = tubeSegments + 1;
    for (uint32_t i = 0; i < ringSegments; ++i)
    {
        for (uint32_t j = 0; j < tubeSegments; ++j)
        {
            // 外から見ると i 増加が右, j 増加が上
            const uint32_t bottomLeft  = i * row + j;
            const uint32_t bottomRight = (i + 1) * row + j;
            const uint32_t topLeft     = i * row + j + 1;
            const uint32_t topRight    = (i + 1) * row + j + 1;
            AddQuad(mesh.indices, bottomLeft, bottomRight, topLeft, topRight);
        }
    }
    return mesh;
}

MeshData CreateCube(float size)
{
    MeshData mesh;
    const float half = size * 0.5f;
    const XMVECTOR up    = XMVectorSet(0, 1, 0, 0);
    const XMVECTOR front = XMVectorSet(0, 0, 1, 0);

    AddFace(mesh, XMVectorSet( 1, 0, 0, 0), up, half, true);
    AddFace(mesh, XMVectorSet(-1, 0, 0, 0), up, half, true);
    AddFace(mesh, XMVectorSet( 0, 0, 1, 0), up, half, true);
    AddFace(mesh, XMVectorSet( 0, 0,-1, 0), up, half, true);
    AddFace(mesh, XMVectorSet( 0, 1, 0, 0), front, half, true);
    AddFace(mesh, XMVectorSet( 0,-1, 0, 0), front, half, true);
    return mesh;
}

MeshData CreatePlane(float size)
{
    MeshData mesh;
    AddFace(mesh, XMVectorSet(0, 1, 0, 0), XMVectorSet(0, 0, 1, 0), size * 0.5f, false);

    // AddFace は法線方向へ half だけオフセットするので y = 0 に戻す
    for (auto& v : mesh.vertices) { v.position.y = 0.0f; }
    return mesh;
}
