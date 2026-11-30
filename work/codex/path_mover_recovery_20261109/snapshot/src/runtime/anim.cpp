#include "anim.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

using namespace DirectX;

namespace hw {
namespace {

constexpr uint32_t kClipMagic = 0x013290DDu;
constexpr uint32_t kJointStride = 224, kTrackStride = 160, kKeyStride = 20, kSubmeshStride = 0xE0;
constexpr int kPaletteSize = 24;

uint32_t U32(const Bytes& d, size_t off) {
    if (off + 4 > d.size()) throw std::runtime_error("anim: read past end");
    uint32_t v;
    std::memcpy(&v, d.data() + off, 4);
    return v;
}

float F32(const Bytes& d, size_t off) {
    uint32_t v = U32(d, off);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

std::string Str(const Bytes& d, size_t off, size_t max) {
    if (off + max > d.size()) throw std::runtime_error("anim: read past end");
    const uint8_t* p = d.data() + off;
    return std::string(p, std::find(p, p + max, uint8_t{0}));
}

XMMATRIX Local(XMVECTOR t, XMVECTOR r, XMVECTOR s) {
    return XMMatrixScalingFromVector(s) * XMMatrixRotationQuaternion(r) * XMMatrixTranslationFromVector(t);
}

// Samples a channel at a fractional frame; returns false when the channel has no keys.
bool Sample(const std::vector<Key>& keys, float frame, bool rotation, XMVECTOR& out) {
    if (keys.empty()) return false;
    if (frame <= keys.front().frame || keys.size() == 1) {
        out = XMLoadFloat4(&keys.front().v);
        return true;
    }
    if (frame >= keys.back().frame) {
        out = XMLoadFloat4(&keys.back().v);
        return true;
    }
    auto next = std::upper_bound(keys.begin(), keys.end(), frame,
                                 [](float f, const Key& k) { return f < float(k.frame); });
    auto prev = next - 1;
    float t = (frame - prev->frame) / float(next->frame - prev->frame);
    XMVECTOR a = XMLoadFloat4(&prev->v), b = XMLoadFloat4(&next->v);
    out = rotation ? XMQuaternionSlerp(a, b, t) : XMVectorLerp(a, b, t);
    return true;
}

std::vector<XMMATRIX> WorldPose(const std::vector<Joint>& joints, const Clip* clip, float frame) {
    std::vector<const Track*> byJoint(joints.size(), nullptr);
    if (clip)
        for (const auto& tr : clip->tracks)
            for (size_t j = 0; j < joints.size(); ++j)
                if (joints[j].name == tr.joint) byJoint[j] = &tr;
    std::vector<XMMATRIX> world(joints.size());
    std::vector<bool> done(joints.size(), false);
    // Parents can follow children in the table, so resolve each chain on demand.
    auto solve = [&](auto&& self, size_t j) -> XMMATRIX {
        if (done[j]) return world[j];
        const Joint& jt = joints[j];
        XMVECTOR t = XMLoadFloat3(&jt.t), r = XMLoadFloat4(&jt.r), s = XMLoadFloat3(&jt.s), v;
        if (const Track* tr = byJoint[j]) {
            if (Sample(tr->channel[0], frame, false, v)) t = v;
            if (Sample(tr->channel[1], frame, true, v)) r = XMQuaternionNormalize(v);
            if (Sample(tr->channel[2], frame, false, v)) s = v;
        }
        XMMATRIX m = Local(t, r, s);
        if (jt.parent >= 0 && size_t(jt.parent) < joints.size() && size_t(jt.parent) != j)
            m = m * self(self, size_t(jt.parent));
        world[j] = m;
        done[j] = true;
        return m;
    };
    for (size_t j = 0; j < joints.size(); ++j) solve(solve, j);
    return world;
}

}  // namespace

std::vector<Joint> ParseSkeleton(const Bytes& d) {
    const size_t mesh = U32(d, 0x8C);
    const size_t skel = U32(d, 0xAC);
    const uint32_t count = U32(d, mesh + 0x8C);
    std::vector<Joint> joints;
    if (!skel || !count) return joints;
    if (mesh + U32(d, mesh + 0x88) != skel) throw std::runtime_error("anim: skeleton offsets disagree");
    for (uint32_t i = 0; i < count; ++i) {
        size_t b = skel + size_t{i} * kJointStride;
        Joint j;
        j.name = Str(d, b, 128);
        j.t = {F32(d, b + 128), F32(d, b + 132), F32(d, b + 136)};
        j.r = {F32(d, b + 144), F32(d, b + 148), F32(d, b + 152), F32(d, b + 156)};
        j.s = {F32(d, b + 160), F32(d, b + 164), F32(d, b + 168)};
        j.parent = int32_t(U32(d, b + 176));
        if (j.parent >= int(count)) throw std::runtime_error("anim: parent index out of range");
        joints.push_back(j);
    }
    return joints;
}

Clip ParseClip(const Bytes& d) {
    if (U32(d, 0) != kClipMagic || U32(d, 4) != 0x20 || U32(d, 8) != 1)
        throw std::runtime_error("anim: not a single-clip animation");
    constexpr size_t base = 0x20;
    Clip clip;
    clip.name = Str(d, 0x20, 128);
    uint32_t toff = U32(d, 0xA0), tcount = U32(d, 0xA4), koff = U32(d, 0xA8);
    clip.frames = U32(d, 0xB0);
    if (U32(d, 0xAC) != tcount || base + U32(d, 0xB4) != d.size())
        throw std::runtime_error("anim: bad clip header");
    for (uint32_t i = 0; i < tcount; ++i) {
        size_t b = base + toff + size_t{i} * kTrackStride;
        Track tr;
        tr.joint = Str(d, b, 128);
        for (int c = 0; c < 3; ++c) {
            uint32_t first = U32(d, b + 128 + 8 * c), n = U32(d, b + 132 + 8 * c);
            for (uint32_t k = first; k < first + n; ++k) {
                size_t kb = base + koff + size_t{k} * kKeyStride;
                Key key{U32(d, kb), {F32(d, kb + 4), F32(d, kb + 8), F32(d, kb + 12), F32(d, kb + 16)}};
                if (!tr.channel[c].empty() && key.frame <= tr.channel[c].back().frame)
                    throw std::runtime_error("anim: key frames not increasing");
                tr.channel[c].push_back(key);
            }
        }
        clip.tracks.push_back(std::move(tr));
    }
    return clip;
}

Skinner::Skinner(const Model& model, const Bytes& rrm) {
    if (!model.skinned) return;
    joints_ = ParseSkeleton(rrm);
    if (joints_.empty()) return;
    const size_t mesh = U32(rrm, 0x8C);
    const uint32_t n = model.vertexCount;
    auto streamAt = [&](int slot) { return mesh + U32(rrm, mesh + 0xA8 + 4 * slot); };
    const size_t wOff = streamAt(0), bOff = streamAt(1);
    if (wOff + 16ull * n > rrm.size() || bOff + 4ull * n > rrm.size())
        throw std::runtime_error("anim: skin streams overrun file");
    weights_.resize(4ull * n);
    std::memcpy(weights_.data(), rrm.data() + wOff, 16ull * n);
    bones_.assign(rrm.begin() + bOff, rrm.begin() + bOff + 4ull * n);
    basePos_ = model.positions;
    baseNrm_ = model.normals;
    baseNrm_.resize(3ull * n, 0.0f);

    // Each submesh carries a 24-entry palette mapping vertex bone ids to joints.
    const size_t subOff = mesh + U32(rrm, mesh + 0x90);
    vertexPalette_.assign(n, 0);
    for (size_t s = 0; s < model.submeshes.size(); ++s) {
        size_t b = subOff + s * kSubmeshStride + 16;
        int start = int(palettes_.size());
        for (int i = 0; i < kPaletteSize; ++i) palettes_.push_back(int32_t(U32(rrm, b + 4 * i)));
        const auto& sm = model.submeshes[s];
        for (uint32_t i = sm.indexStart; i < sm.indexStart + sm.indexCount; ++i)
            vertexPalette_[model.indices[i]] = start;
    }
    auto rest = WorldPose(joints_, nullptr, 0);
    invRest_.resize(joints_.size());
    for (size_t j = 0; j < joints_.size(); ++j)
        XMStoreFloat4x4(&invRest_[j], XMMatrixInverse(nullptr, rest[j]));
}

size_t Skinner::BoundTracks(const Clip& clip) const {
    size_t n = 0;
    for (const auto& tr : clip.tracks)
        n += std::any_of(joints_.begin(), joints_.end(), [&](const Joint& j) { return j.name == tr.joint; });
    return n;
}

XMMATRIX Skinner::Attach(int joint, const XMFLOAT4X4& animWorld) const {
    // Rigid parts are modelled upright in character space with their origin at the joint, so
    // remove the joint's bind-pose rotation and keep only its animated change and position.
    XMMATRIX bind = XMMatrixInverse(nullptr, XMLoadFloat4x4(&invRest_[size_t(joint)]));
    bind.r[3] = XMVectorSet(0, 0, 0, 1);
    return XMMatrixInverse(nullptr, bind) * XMLoadFloat4x4(&animWorld);
}

int Skinner::JointIndex(const std::string& name) const {
    for (size_t j = 0; j < joints_.size(); ++j)
        if (joints_[j].name == name) return int(j);
    return -1;
}

void Skinner::Pose(const Clip* clip, float frame, std::vector<float>& positions, std::vector<float>& normals,
                   std::vector<XMFLOAT4X4>* jointWorld) const {
    if (clip && clip->frames > 1) frame = std::fmod(std::max(frame, 0.0f), float(clip->frames - 1));
    auto world = WorldPose(joints_, clip, frame);
    if (jointWorld) {
        jointWorld->resize(world.size());
        for (size_t j = 0; j < world.size(); ++j) XMStoreFloat4x4(&(*jointWorld)[j], world[j]);
    }
    std::vector<XMMATRIX> skin(joints_.size());
    for (size_t j = 0; j < joints_.size(); ++j) skin[j] = XMLoadFloat4x4(&invRest_[j]) * world[j];
    const size_t n = basePos_.size() / 3;
    positions.resize(3 * n);
    normals.resize(3 * n);
    for (size_t v = 0; v < n; ++v) {
        XMVECTOR p = XMVectorSet(basePos_[3 * v], basePos_[3 * v + 1], basePos_[3 * v + 2], 1);
        XMVECTOR q = XMVectorSet(baseNrm_[3 * v], baseNrm_[3 * v + 1], baseNrm_[3 * v + 2], 0);
        XMVECTOR po = XMVectorZero(), no = XMVectorZero();
        float total = 0;
        for (int i = 0; i < 4; ++i) {
            float w = weights_[4 * v + i];
            if (w <= 0) continue;
            int id = bones_[4 * v + i];
            int joint = id < kPaletteSize ? palettes_[vertexPalette_[v] + id] : -1;
            if (joint < 0 || size_t(joint) >= skin.size()) continue;
            po += XMVector4Transform(p, skin[joint]) * w;
            no += XMVector4Transform(q, skin[joint]) * w;
            total += w;
        }
        if (total <= 0) {
            po = p;
            no = q;
        } else {
            po /= total;
        }
        XMFLOAT3 a, b;
        XMStoreFloat3(&a, po);
        XMStoreFloat3(&b, XMVector3Normalize(no));
        positions[3 * v] = a.x;
        positions[3 * v + 1] = a.y;
        positions[3 * v + 2] = a.z;
        normals[3 * v] = b.x;
        normals[3 * v + 1] = b.y;
        normals[3 * v + 2] = b.z;
    }
}

}  // namespace hw
