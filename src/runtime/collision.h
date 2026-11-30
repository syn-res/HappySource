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
    void Bounds(float mn[3], float mx[3]) const {  // axis-aligned bounds of all triangles (debug traces)
        mn[0] = mn[1] = mn[2] = 1e30f; mx[0] = mx[1] = mx[2] = -1e30f;
        for (const Tri& t : tris_)
            for (const DirectX::XMFLOAT3* v : {&t.a, &t.b, &t.c}) {
                const float p[3] = {v->x, v->y, v->z};
                for (int i = 0; i < 3; ++i) mn[i] = p[i] < mn[i] ? p[i] : mn[i], mx[i] = p[i] > mx[i] ? p[i] : mx[i];
            }
    }
    void Clear();

    // Highest walkable surface at (x, z) at or below yTop; false when there is none.
    bool GroundY(float x, float z, float yTop, float& y) const;
    // Pushes a vertical capsule (feet at pos) out of steep triangles; returns the corrected position.
    DirectX::XMFLOAT3 Slide(DirectX::XMFLOAT3 pos, float radius, float stepHeight, float height) const;
    // First triangle hit along the segment from -> to (both sides): true with the fraction t in [0, 1].
    bool Raycast(const DirectX::XMFLOAT3& from, const DirectX::XMFLOAT3& to, float& t) const;
    // As Raycast, counting only wall triangles (|normal.y| < 0.6, the controller's non-floor faces).
    bool RaycastWalls(const DirectX::XMFLOAT3& from, const DirectX::XMFLOAT3& to, float& t) const;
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
