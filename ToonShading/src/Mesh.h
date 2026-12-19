// ---------------------------------------------------------------------------
// Mesh.h - 手続き的に生成する形状 (球・トーラス・立方体・平面)
//
// DirectX の既定は「時計回り = 表面」なので、各形状は外側から見て
// 時計回りになるようにインデックスを並べている。
// ---------------------------------------------------------------------------
#pragma once

#include <DirectXMath.h>
#include <cstdint>
#include <vector>

struct Vertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
    DirectX::XMFLOAT3 smoothNormal;   // 輪郭線の押し出しに使う平滑化法線
};

struct MeshData
{
    std::vector<Vertex>   vertices;
    std::vector<uint32_t> indices;
};

MeshData CreateSphere(float radius, uint32_t slices, uint32_t stacks);
MeshData CreateTorus(float majorRadius, float minorRadius, uint32_t ringSegments, uint32_t tubeSegments);
MeshData CreateCube(float size);
MeshData CreatePlane(float size);
