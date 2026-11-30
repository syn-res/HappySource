#include "collision.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

using namespace DirectX;

namespace hw {
namespace {

constexpr float kWalkable = 0.6f;  // |normal.y| above this counts as floor

uint32_t U32(const Bytes& d, size_t off) {
    if (off + 4 > d.size()) throw std::runtime_error("ccp: read past end");
    uint32_t v;
    std::memcpy(&v, d.data() + off, 4);
    return v;
}

uint16_t U16(const Bytes& d, size_t off) {
    if (off + 2 > d.size()) throw std::runtime_error("ccp: read past end");
    return uint16_t(d[off] | d[off + 1] << 8);
}

XMVECTOR Load(const XMFLOAT3& v) { return XMLoadFloat3(&v); }

// Closest point on triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5).
XMVECTOR ClosestOnTriangle(XMVECTOR p, XMVECTOR a, XMVECTOR b, XMVECTOR c) {
    XMVECTOR ab = b - a, ac = c - a, ap = p - a;
    float d1 = XMVectorGetX(XMVector3Dot(ab, ap)), d2 = XMVectorGetX(XMVector3Dot(ac, ap));
    if (d1 <= 0 && d2 <= 0) return a;
    XMVECTOR bp = p - b;
    float d3 = XMVectorGetX(XMVector3Dot(ab, bp)), d4 = XMVectorGetX(XMVector3Dot(ac, bp));
    if (d3 >= 0 && d4 <= d3) return b;
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return a + ab * (d1 / (d1 - d3));
    XMVECTOR cp = p - c;
    float d5 = XMVectorGetX(XMVector3Dot(ab, cp)), d6 = XMVectorGetX(XMVector3Dot(ac, cp));
    if (d6 >= 0 && d5 <= d6) return c;
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return a + ac * (d2 / (d2 - d6));
    float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    float denom = 1.0f / (va + vb + vc);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

}  // namespace

void CollisionWorld::AddCcp(const Bytes& d, FXMMATRIX world) {
    if (d.size() < 16 || std::memcmp(d.data(), "CCP", 4) != 0) throw std::runtime_error("ccp: missing CCP header");
    if (U32(d, 8) != d.size()) throw std::runtime_error("ccp: total size mismatch");
    size_t off = U32(d, 4);
    while (off < d.size()) {
        if (std::memcmp(d.data() + off, "CCH", 4) != 0 || U32(d, off + 4) != 40)
            throw std::runtime_error("ccp: expected CCH");
        const size_t end = off + U32(d, off + 16);
        const uint16_t vcount = U16(d, off + 24), icount = U16(d, off + 28);
        if (U16(d, off + 26) != 12 || U16(d, off + 30) != 6 || icount % 3 || end > d.size() || end <= off)
            throw std::runtime_error("ccp: unexpected piece header");
        std::vector<XMFLOAT3> verts;
        std::vector<uint16_t> idx;
        for (size_t p = off + 40; p < end;) {
            const uint32_t size = U32(d, p + 4);
            if (size < 8 || p + size > end) throw std::runtime_error("ccp: bad chunk size");
            if (std::memcmp(d.data() + p, "CCV", 4) == 0) {
                if (size != 12 + 12u * vcount) throw std::runtime_error("ccp: vertex chunk size mismatch");
                verts.resize(vcount);
                std::memcpy(verts.data(), d.data() + p + 12, 12u * vcount);
                for (auto& v : verts) XMStoreFloat3(&v, XMVector3TransformCoord(XMLoadFloat3(&v), world));
            } else if (std::memcmp(d.data() + p, "CCI", 4) == 0) {
                if (size < 8 + 2u * icount) throw std::runtime_error("ccp: index chunk too small");
                for (uint16_t i = 0; i < icount; ++i) idx.push_back(U16(d, p + 8 + 2 * i));
            } else if (std::memcmp(d.data() + p, "CCB", 4) != 0) {
                throw std::runtime_error("ccp: unknown chunk");
            }
            p += size;
        }
        for (size_t i = 0; i + 2 < idx.size(); i += 3) {
            if (idx[i] >= verts.size() || idx[i + 1] >= verts.size() || idx[i + 2] >= verts.size())
                throw std::runtime_error("ccp: index out of range");
            Tri t{verts[idx[i]], verts[idx[i + 1]], verts[idx[i + 2]], {}};
            XMVECTOR n = XMVector3Cross(Load(t.b) - Load(t.a), Load(t.c) - Load(t.a));
            if (XMVectorGetX(XMVector3LengthSq(n)) < 1e-8f) continue;  // degenerate
            XMStoreFloat3(&t.n, XMVector3Normalize(n));
            tris_.push_back(t);
        }
        off = end;
    }
}

void CollisionWorld::Clear() {
    tris_.clear();
    grid_.clear();
    stamp_.clear();
}

void CollisionWorld::Build() {
    grid_.clear();
    for (int i = 0; i < int(tris_.size()); ++i) {
        const Tri& t = tris_[i];
        float x0 = std::min({t.a.x, t.b.x, t.c.x}), x1 = std::max({t.a.x, t.b.x, t.c.x});
        float z0 = std::min({t.a.z, t.b.z, t.c.z}), z1 = std::max({t.a.z, t.b.z, t.c.z});
        for (int ix = int(std::floor(x0 / cell_)); ix <= int(std::floor(x1 / cell_)); ++ix)
            for (int iz = int(std::floor(z0 / cell_)); iz <= int(std::floor(z1 / cell_)); ++iz)
                grid_[Key(ix, iz)].push_back(i);
    }
    stamp_.assign(tris_.size(), 0);
}

template <typename F>
void CollisionWorld::ForCells(float x0, float z0, float x1, float z1, F&& f) const {
    ++stampValue_;
    for (int ix = int(std::floor(x0 / cell_)); ix <= int(std::floor(x1 / cell_)); ++ix)
        for (int iz = int(std::floor(z0 / cell_)); iz <= int(std::floor(z1 / cell_)); ++iz) {
            auto it = grid_.find(Key(ix, iz));
            if (it == grid_.end()) continue;
            for (int i : it->second) {
                if (stamp_[i] == stampValue_) continue;
                stamp_[i] = stampValue_;
                f(tris_[i]);
            }
        }
}

bool CollisionWorld::Raycast(const XMFLOAT3& from, const XMFLOAT3& to, float& t) const {
    // Moller-Trumbore over the cells the segment's XZ box covers.
    const XMVECTOR o = XMLoadFloat3(&from), d = XMVectorSubtract(XMLoadFloat3(&to), o);
    float best = 2;
    ForCells(std::min(from.x, to.x), std::min(from.z, to.z), std::max(from.x, to.x), std::max(from.z, to.z), [&](const Tri& tr) {
        const XMVECTOR a = XMLoadFloat3(&tr.a), e1 = XMVectorSubtract(XMLoadFloat3(&tr.b), a),
                       e2 = XMVectorSubtract(XMLoadFloat3(&tr.c), a);
        const XMVECTOR p = XMVector3Cross(d, e2);
        const float det = XMVectorGetX(XMVector3Dot(e1, p));
        if (std::fabs(det) < 1e-6f) return;
        const float inv = 1.0f / det;
        const XMVECTOR s = XMVectorSubtract(o, a);
        const float u = XMVectorGetX(XMVector3Dot(s, p)) * inv;
        if (u < 0 || u > 1) return;
        const XMVECTOR q = XMVector3Cross(s, e1);
        const float v = XMVectorGetX(XMVector3Dot(d, q)) * inv;
        if (v < 0 || u + v > 1) return;
        const float hit = XMVectorGetX(XMVector3Dot(e2, q)) * inv;
        if (hit >= 0 && hit <= 1 && hit < best) best = hit;
    });
    if (best > 1) return false;
    t = best;
    return true;
}

bool CollisionWorld::RaycastWalls(const XMFLOAT3& from, const XMFLOAT3& to, float& t) const {
    // Moller-Trumbore over the cells the segment's XZ box covers.
    const XMVECTOR o = XMLoadFloat3(&from), d = XMVectorSubtract(XMLoadFloat3(&to), o);
    float best = 2;
    ForCells(std::min(from.x, to.x), std::min(from.z, to.z), std::max(from.x, to.x), std::max(from.z, to.z), [&](const Tri& tr) {
        if (std::fabs(tr.n.y) >= kWalkable) return;
        const XMVECTOR a = XMLoadFloat3(&tr.a), e1 = XMVectorSubtract(XMLoadFloat3(&tr.b), a),
                       e2 = XMVectorSubtract(XMLoadFloat3(&tr.c), a);
        const XMVECTOR p = XMVector3Cross(d, e2);
        const float det = XMVectorGetX(XMVector3Dot(e1, p));
        if (std::fabs(det) < 1e-6f) return;
        const float inv = 1.0f / det;
        const XMVECTOR s = XMVectorSubtract(o, a);
        const float u = XMVectorGetX(XMVector3Dot(s, p)) * inv;
        if (u < 0 || u > 1) return;
        const XMVECTOR q = XMVector3Cross(s, e1);
        const float v = XMVectorGetX(XMVector3Dot(d, q)) * inv;
        if (v < 0 || u + v > 1) return;
        const float hit = XMVectorGetX(XMVector3Dot(e2, q)) * inv;
        if (hit >= 0 && hit <= 1 && hit < best) best = hit;
    });
    if (best > 1) return false;
    t = best;
    return true;
}

bool CollisionWorld::GroundY(float x, float z, float yTop, float& y) const {
    bool found = false;
    ForCells(x, z, x, z, [&](const Tri& t) {
        if (std::fabs(t.n.y) < kWalkable) return;
        // Barycentric test of the vertical line through (x, z) in the XZ projection.
        float d = (t.b.z - t.c.z) * (t.a.x - t.c.x) + (t.c.x - t.b.x) * (t.a.z - t.c.z);
        if (std::fabs(d) < 1e-6f) return;
        float l1 = ((t.b.z - t.c.z) * (x - t.c.x) + (t.c.x - t.b.x) * (z - t.c.z)) / d;
        float l2 = ((t.c.z - t.a.z) * (x - t.c.x) + (t.a.x - t.c.x) * (z - t.c.z)) / d;
        float l3 = 1 - l1 - l2;
        if (l1 < -1e-4f || l2 < -1e-4f || l3 < -1e-4f) return;
        float hy = l1 * t.a.y + l2 * t.b.y + l3 * t.c.y;
        if (hy <= yTop && (!found || hy > y)) {
            y = hy;
            found = true;
        }
    });
    return found;
}

XMFLOAT3 CollisionWorld::Slide(XMFLOAT3 pos, float radius, float stepHeight, float height) const {
    // Test spheres along the capsule above the step height; push out horizontally from steep faces.
    for (int iter = 0; iter < 4; ++iter) {
        bool moved = false;
        for (float h = stepHeight + radius; h <= height - radius + 1e-3f; h += radius * 0.5f) {
            XMVECTOR c = XMVectorSet(pos.x, pos.y + h, pos.z, 0);
            ForCells(pos.x - radius, pos.z - radius, pos.x + radius, pos.z + radius, [&](const Tri& t) {
                if (std::fabs(t.n.y) >= kWalkable) return;
                XMVECTOR q = ClosestOnTriangle(c, Load(t.a), Load(t.b), Load(t.c));
                XMVECTOR delta = c - q;
                // Contact needs real 3D overlap; only then push out horizontally. (Testing the
                // horizontal distance alone let faces far above or below block, e.g. a gate arch.)
                if (XMVectorGetX(XMVector3Length(delta)) >= radius) return;
                delta = XMVectorSetY(delta, 0);
                float dist = XMVectorGetX(XMVector3Length(delta));
                if (dist < 1e-4f) return;
                XMVECTOR push = delta / dist * (radius - dist);
                pos.x += XMVectorGetX(push);
                pos.z += XMVectorGetZ(push);
                c = XMVectorSet(pos.x, pos.y + h, pos.z, 0);
                moved = true;
            });
        }
        if (!moved) break;
    }
    return pos;
}

bool CollisionWorld::FindSpawn(float x, float z, float maxRadius, XMFLOAT3& out) const {
    // First open, level spot on a spiral: ground under the point and around it within 8 units
    // of height, and no wall close enough to move a 60-unit-wide capsule.
    for (float r = 0; r <= maxRadius; r += 128) {
        int steps = std::max(1, int(r / 128) * 8);
        for (int s = 0; s < steps; ++s) {
            float a = 6.2831853f * s / steps, px = x + r * std::cos(a), pz = z + r * std::sin(a), y;
            if (!GroundY(px, pz, 1e9f, y)) continue;
            bool level = true;
            for (int k = 0; k < 8 && level; ++k) {
                float ka = 0.785398f * k, gy;
                level = GroundY(px + 60 * std::cos(ka), pz + 60 * std::sin(ka), y + 30, gy) && std::fabs(gy - y) < 8;
            }
            if (!level) continue;
            XMFLOAT3 p = Slide({px, y, pz}, 30, 20, 150);
            if (std::fabs(p.x - px) + std::fabs(p.z - pz) > 0.5f) continue;
            out = {px, y, pz};
            return true;
        }
    }
    return false;
}

}  // namespace hw
