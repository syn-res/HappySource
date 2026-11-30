#include "rrm.h"

#include <DirectXMath.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace hw {
namespace {

constexpr uint32_t kMagic = 0x0132B421u;
constexpr uint32_t kSubmeshStride = 0xE0;
constexpr uint32_t kMaterialStride = 912;
constexpr uint32_t kNodeStride = 224;

using namespace DirectX;

// Vertex stream slots in the mesh block, starting at +0xa8.
enum Stream { kWeights, kBones, kNormal, kTangent, kColor, kUv0, kUv1, kStreamCount = 9 };

class Reader {
public:
    explicit Reader(const Bytes& d) : d_(d) {}
    uint32_t U32(uint64_t off) const {
        Need(off, 4);
        uint32_t v;
        std::memcpy(&v, d_.data() + off, 4);
        return v;
    }
    void Need(uint64_t off, uint64_t len) const {
        if (off + len > d_.size()) throw std::runtime_error("rrm: read past end of file");
    }
    template <typename T>
    std::vector<T> Array(uint64_t off, uint64_t count) const {
        Need(off, count * sizeof(T));
        std::vector<T> out(count);
        if (count) std::memcpy(out.data(), d_.data() + off, count * sizeof(T));
        return out;
    }
    std::string Str(uint64_t off, uint32_t max) const {
        Need(off, max);
        const uint8_t* p = d_.data() + off;
        return std::string(p, std::find(p, p + max, uint8_t{0}));
    }

private:
    const Bytes& d_;
};

}  // namespace

Model ParseRrm(const Bytes& data) {
    Reader r(data);
    if (r.U32(0) != kMagic || r.U32(0xA0) != kMagic) throw std::runtime_error("rrm: bad magic");
    if (r.U32(0x94) != data.size()) throw std::runtime_error("rrm: size field mismatch");
    const uint64_t m = r.U32(0x8C);
    auto rel = [&](uint32_t field) { return m + r.U32(m + field); };

    Model out;
    out.name = r.Str(m, 128);
    const uint64_t matOff = rel(0x80);
    const uint32_t matCount = r.U32(m + 0x84);
    if (matOff != r.U32(0xA8) || rel(0x98) != r.U32(0xB0) || rel(0xA0) != r.U32(0xB4))
        throw std::runtime_error("rrm: mesh offsets disagree with header");
    for (uint32_t i = 0; i < matCount; ++i) {
        uint64_t base = matOff + uint64_t{i} * kMaterialStride;
        r.Need(base, kMaterialStride);
        out.materials.push_back({r.Str(base, 128), r.Str(base + 128, 128)});
    }

    // Node table (stage objects): each mesh may be placed by a node's world transform.
    std::vector<XMMATRIX> nodeWorld;
    {
        const uint64_t nodeOff = r.U32(0x84);
        const uint32_t nodeCount = r.U32(0x88);
        std::vector<XMMATRIX> local(nodeCount);
        std::vector<int> parent(nodeCount);
        for (uint32_t i = 0; i < nodeCount; ++i) {
            uint64_t b = nodeOff + uint64_t{i} * kNodeStride;
            auto f = r.Array<float>(b + 128, 12);
            local[i] = XMMatrixScaling(f[8], f[9], f[10]) *
                       XMMatrixRotationQuaternion(XMVectorSet(f[4], f[5], f[6], f[7])) *
                       XMMatrixTranslation(f[0], f[1], f[2]);
            parent[i] = int32_t(r.U32(b + 176));
        }
        nodeWorld.resize(nodeCount);
        std::vector<int> state(nodeCount, 0);  // 0 todo, 1 in progress, 2 done
        auto solve = [&](auto&& self, uint32_t i) -> XMMATRIX {
            if (state[i] == 2) return nodeWorld[i];
            if (state[i] == 1) throw std::runtime_error("rrm: node parent cycle");
            state[i] = 1;
            XMMATRIX w = local[i];
            if (parent[i] >= 0 && uint32_t(parent[i]) < nodeCount) w = w * self(self, uint32_t(parent[i]));
            state[i] = 2;
            return nodeWorld[i] = w;
        };
        for (uint32_t i = 0; i < nodeCount; ++i) solve(solve, i);
    }

    // Mesh blocks are chained: +0xd4 is each block's size, +0xd8 its node (-1 = none).
    const uint32_t meshCount = r.U32(0x90);
    uint64_t mb = m;
    for (uint32_t mi = 0; mi < meshCount; ++mi) {
        auto mr = [&](uint32_t field) { return mb + r.U32(mb + field); };
        if (mr(0x80) != matOff || r.U32(mb + 0x84) != matCount) throw std::runtime_error("rrm: mesh material table differs");
        const uint64_t idxOff = mr(0x98), posOff = mr(0xA0), subOff = mr(0x90);
        const uint32_t subCount = r.U32(mb + 0x94), idxCount = r.U32(mb + 0x9C), vcount = r.U32(mb + 0xA4);
        if (idxCount % 3) throw std::runtime_error("rrm: index count is not a triangle list");
        const uint32_t base = out.vertexCount, indexBase = uint32_t(out.indices.size());

        auto idx = r.Array<uint32_t>(idxOff, idxCount);
        for (uint32_t i : idx) {
            if (i >= vcount) throw std::runtime_error("rrm: index out of range");
            out.indices.push_back(base + i);
        }
        auto pos = r.Array<float>(posOff, 3ull * vcount);
        uint32_t streams[kStreamCount];
        for (int i = 0; i < kStreamCount; ++i) streams[i] = r.U32(mb + 0xA8 + 4 * i);
        auto nrm = streams[kNormal] ? r.Array<float>(mb + streams[kNormal], 3ull * vcount) : std::vector<float>(3ull * vcount);
        auto uv = streams[kUv0] ? r.Array<float>(mb + streams[kUv0], 2ull * vcount) : std::vector<float>(2ull * vcount);
        auto col = streams[kColor] ? r.Array<uint32_t>(mb + streams[kColor], vcount)
                                   : std::vector<uint32_t>(vcount, 0xFFFFFFFFu);
        if (meshCount == 1) out.skinned = streams[kWeights] != 0 && streams[kBones] != 0;

        const int32_t node = int32_t(r.U32(mb + 0xD8));
        if (node >= 0 && size_t(node) < nodeWorld.size()) {
            const XMMATRIX& w = nodeWorld[size_t(node)];
            for (uint32_t v = 0; v < vcount; ++v) {
                XMFLOAT3 p, n;
                XMStoreFloat3(&p, XMVector3TransformCoord(XMVectorSet(pos[3 * v], pos[3 * v + 1], pos[3 * v + 2], 1), w));
                XMStoreFloat3(&n, XMVector3Normalize(XMVector3TransformNormal(
                                      XMVectorSet(nrm[3 * v], nrm[3 * v + 1], nrm[3 * v + 2], 0), w)));
                pos[3 * v] = p.x, pos[3 * v + 1] = p.y, pos[3 * v + 2] = p.z;
                nrm[3 * v] = n.x, nrm[3 * v + 1] = n.y, nrm[3 * v + 2] = n.z;
            }
        }
        out.positions.insert(out.positions.end(), pos.begin(), pos.end());
        out.normals.insert(out.normals.end(), nrm.begin(), nrm.end());
        out.uv0.insert(out.uv0.end(), uv.begin(), uv.end());
        out.colors.insert(out.colors.end(), col.begin(), col.end());
        out.vertexCount += vcount;

        uint32_t expected = 0;
        for (uint32_t i = 0; i < subCount; ++i) {
            uint64_t sb = subOff + uint64_t{i} * kSubmeshStride;
            Submesh s{r.U32(sb), r.U32(sb + 8), r.U32(sb + 12)};
            if (s.indexStart != expected || s.indexStart + s.indexCount > idxCount)
                throw std::runtime_error("rrm: submesh ranges are not contiguous");
            expected += s.indexCount;
            if (matCount) s.material = std::min(s.material, matCount - 1);
            s.indexStart += indexBase;
            out.submeshes.push_back(s);
        }
        if (expected != idxCount) throw std::runtime_error("rrm: submeshes do not cover all indices");
        const uint32_t size = r.U32(mb + 0xD4);
        if (mi + 1 < meshCount && size == 0) throw std::runtime_error("rrm: zero-size mesh block");
        mb += size;
    }
    out.meshCount = meshCount;

    for (int a = 0; a < 3; ++a) {
        out.boundsMin[a] = 1e30f;
        out.boundsMax[a] = -1e30f;
    }
    for (uint32_t v = 0; v < out.vertexCount; ++v)
        for (int a = 0; a < 3; ++a) {
            out.boundsMin[a] = std::min(out.boundsMin[a], out.positions[3 * v + a]);
            out.boundsMax[a] = std::max(out.boundsMax[a], out.positions[3 * v + a]);
        }
    return out;
}

}  // namespace hw
