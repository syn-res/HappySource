// Stage collision from .ccp files (format: docs/COLLISION_FORMAT.md) and a simple character controller.
#pragma once

#include <DirectXMath.h>

#include <unordered_map>
#include <vector>

#include "bres.h"

namespace hw {

class CollisionWorld {
public:
    // Adds a .ccp mesh, optionally placed by a world transform (gimmick collision). Throws std::runtime_error.
    void AddCcp(const Bytes& ccp, DirectX::FXMMATRIX world = DirectX::XMMatrixIdentity());
    void Build();                   // call after adding all files
    size_t TriangleCount() const { return tris_.size(); }
    void Clear();

    // Highest walkable surface at (x, z) at or below yTop; false when there is none.
    bool GroundY(float x, float z, float yTop, float& y) const;
    // Pushes a vertical capsule (feet at pos) out of steep triangles; returns the corrected position.
    DirectX::XMFLOAT3 Slide(DirectX::XMFLOAT3 pos, float radius, float stepHeight, float height) const;
    // Walkable point nearest to (x, z), searched on a spiral; false if none within maxRadius.
    bool FindSpawn(float x, float z, float maxRadius, DirectX::XMFLOAT3& out) const;

private:
    struct Tri {
        DirectX::XMFLOAT3 a, b, c, n;
    };
    template <typename F>
    void ForCells(float x0, float z0, float x1, float z1, F&& f) const;
    static long long Key(int ix, int iz) { return (long long(ix) << 32) ^ (unsigned)iz; }

    std::vector<Tri> tris_;
    std::unordered_map<long long, std::vector<int>> grid_;
    float cell_ = 512.0f;
    mutable std::vector<int> stamp_;  // visit marks so triangles spanning cells are tested once
    mutable int stampValue_ = 0;
};

}  // namespace hw
