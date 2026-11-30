#include "navmesh.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <queue>
#include <stdexcept>

using namespace DirectX;

namespace hw {
namespace {

uint32_t U32(const Bytes& d, size_t off) {
    if (off + 4 > d.size()) throw std::runtime_error("navm: read past end");
    uint32_t v;
    std::memcpy(&v, d.data() + off, 4);
    return v;
}

float Dist(const XMFLOAT3& a, const XMFLOAT3& b) {
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

}  // namespace

void NavMesh::Load(const Bytes& d) {
    if (d.size() < 12 || std::memcmp(d.data(), "navm", 4) != 0 || U32(d, 4) != 1)
        throw std::runtime_error("navm: bad header");
    const uint32_t n = U32(d, 8);
    tris_.assign(n, {});
    external_ = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const size_t off = U32(d, 12 + 4ull * i);
        const size_t expectedEnd = i + 1 < n ? U32(d, 12 + 4ull * (i + 1)) : d.size();
        Tri& t = tris_[i];
        for (int j = 0; j < 3; ++j) {
            if (off + 44 + 12 * j > d.size()) throw std::runtime_error("navm: record overruns file");
            std::memcpy(&t.v[j], d.data() + off + 32 + 12 * j, 12);
        }
        t.centre = {(t.v[0].x + t.v[1].x + t.v[2].x) / 3, (t.v[0].y + t.v[1].y + t.v[2].y) / 3,
                    (t.v[0].z + t.v[1].z + t.v[2].z) / 3};
        const uint32_t k = U32(d, off + 68);
        size_t end = off + 72 + 4ull * k;
        for (uint32_t j = 0; j < k; ++j) {
            const int32_t nb = int32_t(U32(d, off + 72 + 4ull * j));
            if (nb < 0) {
                ++external_;  // link outside this mesh
                continue;
            }
            if (uint32_t(nb) >= n || uint32_t(nb) == i) throw std::runtime_error("navm: bad neighbour");
            t.next.push_back(nb);
        }
        if (k == 0 && U32(d, end) == 0xFFFFFFFFu) end += 4;  // isolated triangle sentinel
        if (end != expectedEnd) throw std::runtime_error("navm: record size mismatch");
    }
}

int NavMesh::Nearest(float x, float z) const {
    int best = -1;
    float bestD = 0;
    for (size_t i = 0; i < tris_.size(); ++i) {
        float dx = tris_[i].centre.x - x, dz = tris_[i].centre.z - z, d = dx * dx + dz * dz;
        if (best < 0 || d < bestD) best = int(i), bestD = d;
    }
    return best;
}

int NavMesh::Nearest(XMFLOAT3 p) const {
    int best = -1;
    float bestD = 0;
    for (size_t i = 0; i < tris_.size(); ++i) {
        float d = Dist(tris_[i].centre, p);
        if (best < 0 || d < bestD) best = int(i), bestD = d;
    }
    return best;
}

std::vector<XMFLOAT3> NavMesh::Path(XMFLOAT3 a, XMFLOAT3 b) const {
    const int s = Nearest(a), g = Nearest(b);
    if (s < 0 || g < 0) return {};
    std::vector<float> cost(tris_.size(), 1e30f);
    std::vector<int> from(tris_.size(), -1);
    using Item = std::pair<float, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
    cost[s] = 0;
    open.push({Dist(tris_[s].centre, tris_[g].centre), s});
    while (!open.empty()) {
        auto [f, i] = open.top();
        open.pop();
        if (i == g) break;
        if (f - Dist(tris_[i].centre, tris_[g].centre) > cost[i] + 1e-3f) continue;  // stale entry
        for (int j : tris_[i].next) {
            float c = cost[i] + Dist(tris_[i].centre, tris_[j].centre);
            if (c < cost[j]) {
                cost[j] = c;
                from[j] = i;
                open.push({c + Dist(tris_[j].centre, tris_[g].centre), j});
            }
        }
    }
    if (s != g && from[g] < 0) return {};
    std::vector<XMFLOAT3> path;
    for (int i = g; i >= 0; i = from[i]) path.push_back(tris_[i].centre);
    std::reverse(path.begin(), path.end());
    return path;
}

bool NavMesh::HeightAt(float x, float z, float nearY, float& y) const {
    bool found = false;
    float best = 1e30f;
    for (const Tri& t : tris_) {
        const auto& a = t.v[0];
        const auto& b = t.v[1];
        const auto& c = t.v[2];
        const float d = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
        if (std::fabs(d) < 1e-6f) continue;
        const float w0 = ((b.z - c.z) * (x - c.x) + (c.x - b.x) * (z - c.z)) / d;
        const float w1 = ((c.z - a.z) * (x - c.x) + (a.x - c.x) * (z - c.z)) / d;
        const float w2 = 1 - w0 - w1;
        if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
        const float h = w0 * a.y + w1 * b.y + w2 * c.y;
        if (std::fabs(h - nearY) < best) best = std::fabs(h - nearY), y = h, found = true;
    }
    return found;
}

}  // namespace hw
