// Bot navigation meshes (.spd with "navm" magic; format: docs/COLLISION_FORMAT.md) and A* paths.
#pragma once

#include <DirectXMath.h>

#include <vector>

#include "bres.h"

namespace hw {

class NavMesh {
public:
    void Load(const Bytes& spd);  // throws std::runtime_error
    size_t TriangleCount() const { return tris_.size(); }
    size_t ExternalLinks() const { return external_; }
    int Nearest(float x, float z) const;  // triangle whose centroid is nearest in XZ, -1 if empty
    int Nearest(DirectX::XMFLOAT3 p) const;  // nearest centroid in 3D (separates floors and ramparts)
    // Centroid path from the triangle nearest a to the one nearest b (3D); empty when unreachable.
    std::vector<DirectX::XMFLOAT3> Path(DirectX::XMFLOAT3 a, DirectX::XMFLOAT3 b) const;
    // Floor height under (x, z): the triangle containing it in XZ whose height is nearest nearY; false if none.
    bool HeightAt(float x, float z, float nearY, float& y) const;

private:
    struct Tri {
        DirectX::XMFLOAT3 v[3], centre;
        std::vector<int> next;  // internal neighbours (external links are counted, not followed)
    };
    std::vector<Tri> tris_;
    size_t external_ = 0;
};

}  // namespace hw
