#include "routegraph.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <queue>
#include <stdexcept>

namespace hw {

namespace {
uint32_t U32(const Bytes& d, size_t o) {
    if (o + 4 > d.size()) throw std::runtime_error("spd_: read past end");
    uint32_t v;
    std::memcpy(&v, d.data() + o, 4);
    return v;
}
float F32(const Bytes& d, size_t o) {
    const uint32_t u = U32(d, o);
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}
float DistXZ(DirectX::XMFLOAT3 a, DirectX::XMFLOAT3 b) { return std::hypot(a.x - b.x, a.z - b.z); }
}  // namespace

void RouteGraph::Load(const Bytes& d) {
    nodes_.clear(), edges_.clear();
    if (d.size() < 0x14 || std::memcmp(d.data(), "spd_", 4) != 0 || U32(d, 4) != 1)
        throw std::runtime_error("not a version-1 spd_ route graph");
    const uint32_t nn = U32(d, 8), ne = U32(d, 12);
    nodes_.resize(nn), edges_.resize(ne);
    for (uint32_t i = 0; i < nn; ++i) {
        const size_t o = U32(d, 0x14 + 4 * size_t(i));
        Node& n = nodes_[i];
        n.pos = {F32(d, o), F32(d, o + 4), F32(d, o + 8)};
        n.radius = F32(d, o + 12);
        n.tag = int(U32(d, o + 0x14));
        const uint32_t count = U32(d, o + 0x34), list = U32(d, o + 0x38);
        for (uint32_t k = 0; k < count; ++k) {
            const uint32_t e = U32(d, list + 4 * size_t(k));
            if (e >= ne) throw std::runtime_error("spd_: edge id out of range");
            n.edges.push_back(int(e));
        }
    }
    for (uint32_t i = 0; i < ne; ++i) {
        const size_t o = U32(d, 0x14 + 4 * size_t(nn) + 4 * size_t(i));
        Edge& e = edges_[i];
        e.a = int(U32(d, o)), e.b = int(U32(d, o + 4)), e.kind = int(U32(d, o + 8)), e.value = int(U32(d, o + 12));
        e.tag = int(U32(d, o + 0x10));
        const int override_ = int(U32(d, o + 0x14));
        if (override_ >= 0) e.value = override_;  // 43AFAF: the override replaces the value when >= 0
        if (e.a < 0 || e.b < 0 || size_t(e.a) >= nn || size_t(e.b) >= nn) throw std::runtime_error("spd_: node id out of range");
    }
}

bool RouteGraph::Blocked(int tag, int team) {  // 437AA0
    if (tag == -1) return true;
    if (tag == -2) return team == 0 || (team != 0 && team != 1);
    if (tag == -3) return team == 1 || (team != 0 && team != 1);
    return false;
}

int RouteGraph::NearestNode(DirectX::XMFLOAT3 p, int team) const {
    // 439E00: scan the edges, skip kind 1 and any value other than 0, measure the XZ distance to the segment.
    // Height (partly RECOVERED, docs/NATIVE_FOLLOWUP_2026-11-15.md section 5): 439E00 stores each candidate's Y
    // separation (454AF0) and 43AA40 picks between the endpoints by full 3D distance (454A00 flag 0). The native
    // ranking and its terrain check (403E90 / 41A3C0) are not ported: here candidates more than 400 above or below
    // rank after level ones (threshold ESTIMATE), so a bot on a ridge does not start from a node below a drop.
    float best = std::numeric_limits<float>::max();
    bool bestLevel = false;
    int node = -1;
    for (const Edge& e : edges_) {
        if (e.kind == 1 || e.value != 0 || Blocked(e.tag, team)) continue;
        const auto &a = nodes_[size_t(e.a)].pos, &b = nodes_[size_t(e.b)].pos;
        const float vx = b.x - a.x, vz = b.z - a.z, len2 = vx * vx + vz * vz;
        float t = len2 > 0 ? ((p.x - a.x) * vx + (p.z - a.z) * vz) / len2 : 0;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        const float d = std::hypot(a.x + vx * t - p.x, a.z + vz * t - p.z);
        const bool level = std::fabs(a.y + (b.y - a.y) * t - p.y) <= 400;
        if ((level && !bestLevel) || (level == bestLevel && d < best)) {
            best = d, bestLevel = level;
            auto d3 = [&](const DirectX::XMFLOAT3& q) { return std::hypot(q.x - p.x, q.y - p.y, q.z - p.z); };
            node = d3(a) <= d3(b) ? e.a : e.b;
        }
    }
    return node;
}

std::vector<int> RouteGraph::Route(DirectX::XMFLOAT3 from, DirectX::XMFLOAT3 to, int team) const {
    const int s = NearestNode(from, team), g = NearestNode(to, team);
    if (s < 0 || g < 0) return {};
    const size_t n = nodes_.size();
    std::vector<float> gs(n, std::numeric_limits<float>::max());
    std::vector<int> prev(n, -1);
    std::vector<char> closed(n, 0);
    using Item = std::pair<float, int>;  // (f, node)
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    gs[size_t(s)] = 0;
    open.push({DistXZ(nodes_[size_t(s)].pos, nodes_[size_t(g)].pos), s});
    while (!open.empty()) {
        const int cur = open.top().second;
        open.pop();
        if (closed[size_t(cur)]) continue;
        closed[size_t(cur)] = 1;
        if (cur == g) break;
        for (int ei : nodes_[size_t(cur)].edges) {
            const Edge& e = edges_[size_t(ei)];
            const bool forward = e.a == cur;
            const int next = forward ? e.b : e.a;
            if (forward && e.value == 2) continue;   // 43AFC9: first -> second blocked
            if (!forward && e.value == 1) continue;  // 43AFF3: second -> first blocked
            if (Blocked(e.tag, team) || Blocked(nodes_[size_t(next)].tag, team) || closed[size_t(next)]) continue;
            const float cost = gs[size_t(cur)] + DistXZ(nodes_[size_t(cur)].pos, nodes_[size_t(next)].pos);
            if (cost < gs[size_t(next)]) {
                gs[size_t(next)] = cost, prev[size_t(next)] = cur;
                open.push({cost + DistXZ(nodes_[size_t(next)].pos, nodes_[size_t(g)].pos), next});
            }
        }
    }
    if (!closed[size_t(g)]) return {};
    std::vector<int> path;
    for (int v = g; v >= 0; v = prev[size_t(v)]) path.insert(path.begin(), v);
    return path;
}

}  // namespace hw
