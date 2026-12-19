// =============================================================================
// Mesh.h : 球メッシュの生成
// =============================================================================
#pragma once

#include <DirectXMath.h>
#include <cmath>
#include <cstdint>
#include <vector>

struct Vertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
};

struct MeshData
{
    std::vector<Vertex>   vertices;
    std::vector<uint32_t> indices;
};

// 半径 radius の UV 球を生成する (時計回りが表面)
inline MeshData CreateSphere(float radius, uint32_t slices, uint32_t stacks)
{
    using namespace DirectX;
    MeshData mesh;

    for (uint32_t stack = 0; stack <= stacks; ++stack)
    {
        const float phi = XM_PI * static_cast<float>(stack) / static_cast<float>(stacks); // 0 (上) .. PI (下)
        const float y = std::cos(phi);
        const float r = std::sin(phi);

        for (uint32_t slice = 0; slice <= slices; ++slice)
        {
            const float theta = XM_2PI * static_cast<float>(slice) / static_cast<float>(slices);
            const XMFLOAT3 n(r * std::cos(theta), y, r * std::sin(theta));

            Vertex v;
            v.normal = n;
            v.position = XMFLOAT3(n.x * radius, n.y * radius, n.z * radius);
            mesh.vertices.push_back(v);
        }
    }

    const uint32_t ring = slices + 1;
    for (uint32_t stack = 0; stack < stacks; ++stack)
    {
        for (uint32_t slice = 0; slice < slices; ++slice)
        {
            const uint32_t i0 = stack * ring + slice;
            const uint32_t i1 = i0 + 1;
            const uint32_t i2 = i0 + ring;
            const uint32_t i3 = i2 + 1;

            mesh.indices.push_back(i0);
            mesh.indices.push_back(i1);
            mesh.indices.push_back(i2);

            mesh.indices.push_back(i1);
            mesh.indices.push_back(i3);
            mesh.indices.push_back(i2);
        }
    }

    return mesh;
}
