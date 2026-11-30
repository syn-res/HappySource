#include "gfx.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>

using namespace DirectX;

namespace hw {
namespace {

constexpr float kFramesPerSecond = 30;  // INFERRED: action scripts and curve key times run at 30 frames/s
constexpr float kUnit = 10;             // PLACEHOLDER: world units per effect unit (sizes, offsets, speeds)
constexpr float kMaxLength = 300;       // frames; looping effects are cut here (their stop is native)
constexpr float kDeg = 3.14159265f / 180;

uint32_t U32(const Bytes& d, size_t o) {
    if (o + 4 > d.size()) throw std::runtime_error("gfx: truncated");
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
std::string Ascii16(const Bytes& d, size_t o, size_t bytes) {
    std::string s;
    for (size_t i = 0; i + 1 < bytes && o + i + 1 < d.size(); i += 2) {
        const uint16_t c = uint16_t(d[o + i] | (d[o + i + 1] << 8));
        if (c == 0) break;
        s += c < 0x80 ? char(c) : '?';
    }
    return s;
}

}  // namespace

float GfxValue::At(float frame) const {
    switch (kind) {
        case Kind::Int: return float(i);
        case Kind::Float: return f;
        case Kind::Curve: {
            // mode 0 = the constant base value; otherwise the keys, interpolated linearly (INFERRED; the key's
            // interpolation flag 0/1 and its tangent words are not used).
            if (mode == 0 || keys.empty()) return f;
            if (frame <= keys.front()[1]) return keys.front()[2];
            for (size_t k = 1; k < keys.size(); ++k)
                if (frame <= keys[k][1]) {
                    const float t0 = keys[k - 1][1], t1 = keys[k][1];
                    const float a = t1 > t0 ? (frame - t0) / (t1 - t0) : 1;
                    return keys[k - 1][2] + (keys[k][2] - keys[k - 1][2]) * a;
                }
            return keys.back()[2];
        }
        default: return 0;
    }
}

float GfxNode::F(GfxClass c, size_t field, float frame, float fallback) const {
    return field < cls[c].size() && cls[c][field].kind != GfxValue::Kind::None ? cls[c][field].At(frame) : fallback;
}

GfxEffect GfxEffect::Parse(const Bytes& d, const std::string& label) {
    if (d.size() < 0x28 || U32(d, 4) != 20090327) throw std::runtime_error("gfx: bad header in " + label);
    const size_t end = U32(d, 36);
    struct Rec {
        size_t off, size;
        uint32_t type;
    };
    std::map<uint32_t, Rec> recs;  // by original address
    for (size_t off = 0x28; off + 12 <= end;) {
        const uint32_t size = U32(d, off), type = U32(d, off + 4), addr = U32(d, off + 8);
        if (size < 12) break;
        recs[addr] = {off, std::min<size_t>(size, end - off), type};
        off += size;
    }
    auto value = [&](uint32_t addr) {
        GfxValue v;
        auto it = recs.find(addr);
        if (it == recs.end()) return v;
        const Rec& r = it->second;
        if (r.type == 2 && r.size == 16) v.kind = GfxValue::Kind::Int, v.i = int(U32(d, r.off + 12));
        else if (r.type == 3 && r.size == 16) v.kind = GfxValue::Kind::Float, v.f = F32(d, r.off + 12);
        else if (r.type == 0 && r.size >= 24 && (r.size - 24) % 28 == 0) {
            // Animated value (serializer 0x7D0E00): mode, base value, key count, keys of 28 bytes.
            v.kind = GfxValue::Kind::Curve;
            v.mode = int(U32(d, r.off + 12));
            v.f = F32(d, r.off + 16);
            const uint32_t n = U32(d, r.off + 20);
            for (uint32_t k = 0; k < n && r.off + 24 + 28 * k + 12 <= r.off + r.size; ++k)
                v.keys.push_back({float(U32(d, r.off + 24 + 28 * k)), F32(d, r.off + 28 + 28 * k), F32(d, r.off + 32 + 28 * k)});
        } else if (r.type == 1) {
            // String record: u32 byte length, then UTF-16; the texture path's basename is what matters.
            v.kind = GfxValue::Kind::String;
            const std::string s = r.size > 16 ? Ascii16(d, r.off + 16, r.size - 16) : std::string();
            const size_t slash = s.find_last_of("\\/");
            v.s = slash == std::string::npos ? s : s.substr(slash + 1);
        }
        return v;
    };
    GfxEffect fx;
    fx.label = label;
    // Node tree (trailer): 120-byte nodes from header[9] - 4: five ints (ints[1] = child count, ints[2] = kind),
    // a 16-character name, 17 class slots (record addresses, 0 = none). Depth-first order.
    std::vector<int> stack, remaining;
    for (size_t pos = end - 4; pos + 120 <= d.size(); pos += 120) {
        GfxNode n;
        n.childCount = int(U32(d, pos + 4));
        n.kind = int(U32(d, pos + 8));
        n.name = Ascii16(d, pos + 20, 32);
        for (int c = 0; c < kGfxClassCount; ++c) {
            const uint32_t a = U32(d, pos + 52 + 4 * c);
            auto it = a ? recs.find(a) : recs.end();
            if (it == recs.end()) continue;
            const Rec& r = it->second;
            const uint32_t count = U32(d, r.off + 12);
            for (uint32_t k = 0; k < count && r.off + 16 + 4 * k + 4 <= r.off + r.size; ++k)
                n.cls[c].push_back(value(U32(d, r.off + 16 + 4 * k)));
        }
        while (!stack.empty() && remaining.back() == 0) stack.pop_back(), remaining.pop_back();
        if (!stack.empty()) {
            n.parent = stack.back();
            --remaining.back();
        }
        fx.nodes.push_back(std::move(n));
        if (fx.nodes.back().childCount > 0) {
            stack.push_back(int(fx.nodes.size() - 1));
            remaining.push_back(fx.nodes.back().childCount);
        }
    }
    if (fx.nodes.empty()) throw std::runtime_error("gfx: no nodes in " + label);
    return fx;
}

// Generator fields (INFERRED): 0 start frame, 1 emission duration, 2 interval, 3 count per emission, 4 particle
// life, 5 life spread.
float GfxEffect::Length() const {
    float len = 0;
    for (const auto& n : nodes) {
        if (!n.Has(kGenerator)) continue;
        len = std::max(len, n.F(kGenerator, 0) + n.F(kGenerator, 1) + n.F(kGenerator, 4) + n.F(kGenerator, 5));
    }
    return std::min(len, kMaxLength);
}

GfxInstance::GfxInstance(const GfxEffect& fx, XMFLOAT3 o, float yaw, float scale, float timeScale, uint32_t seed)
    : origin(o), fx_(&fx), yaw_(yaw), scale_(scale), timeScale_(timeScale), rng_(seed) {
    length_ = fx.Length();
    nextEmit_.assign(fx.nodes.size(), 0);
    for (size_t i = 0; i < fx.nodes.size(); ++i) nextEmit_[i] = fx.nodes[i].F(kGenerator, 0);
}

XMFLOAT3 GfxInstance::NodeOffset(int node) const {
    // Translate fields 0..2 (INFERRED: position offset) summed up the tree.
    XMFLOAT3 p = {0, 0, 0};
    for (int n = node; n >= 0; n = fx_->nodes[n].parent) {
        const GfxNode& g = fx_->nodes[n];
        p.x += g.F(kTranslate, 0), p.y += g.F(kTranslate, 1), p.z += g.F(kTranslate, 2);
    }
    return p;
}

void GfxInstance::Emit(int node, int count) {
    const GfxNode& n = fx_->nodes[node];
    std::uniform_real_distribution<float> u(0, 1);
    const XMFLOAT3 off = NodeOffset(node);
    const float s = std::sin(yaw_), c = std::cos(yaw_);
    for (int i = 0; i < count && particles_.size() < 2000; ++i) {
        Particle p;
        p.node = node;
        p.life = std::max(1.0f, n.F(kGenerator, 4, 0, 16) + u(rng_) * n.F(kGenerator, 5));
        // Emitter (INFERRED): 0..2 emission box size, 4 spread half-angle (degrees), 6 speed, 9 speed spread.
        const float bx = (u(rng_) - 0.5f) * n.F(kEmitter, 0), by = (u(rng_) - 0.5f) * n.F(kEmitter, 1),
                    bz = (u(rng_) - 0.5f) * n.F(kEmitter, 2);
        const float lx = off.x + bx, lz = off.z + bz;
        p.pos = {origin.x + (lx * c + lz * s) * kUnit * scale_, origin.y + (off.y + by) * kUnit * scale_,
                 origin.z + (-lx * s + lz * c) * kUnit * scale_};
        const float spread = std::min(180.0f, n.F(kEmitter, 4)) * kDeg;
        const float tilt = u(rng_) * spread, around = u(rng_) * 6.2831853f;
        p.dir = {std::sin(tilt) * std::cos(around), std::cos(tilt), std::sin(tilt) * std::sin(around)};
        p.speed = n.F(kEmitter, 6) + u(rng_) * n.F(kEmitter, 9);
        // Rotate (INFERRED): 6 initial angle spread (degrees), 12 spin (degrees per frame).
        p.rot = u(rng_) * n.F(kRotate, 6) * kDeg;
        p.spin = n.F(kRotate, 12) * kDeg;
        p.colorJitter = u(rng_);
        particles_.push_back(p);
    }
}

void GfxInstance::Update(float dt) {
    const float step = dt * kFramesPerSecond * timeScale_;
    const float before = frame_;
    frame_ += step;
    for (size_t i = 0; i < fx_->nodes.size(); ++i) {
        const GfxNode& n = fx_->nodes[i];
        if (n.kind != 2 || !n.Has(kGenerator)) continue;
        const float start = n.F(kGenerator, 0), dur = n.F(kGenerator, 1), interval = std::max(1.0f, n.F(kGenerator, 2));
        const int count = std::max(1, int(n.F(kGenerator, 3) + 0.5f));
        while (nextEmit_[i] <= frame_ && nextEmit_[i] <= start + dur && nextEmit_[i] >= before - 1e-3f) {
            Emit(int(i), count);
            nextEmit_[i] += dur > 0 ? interval : 1e9f;
        }
    }
    for (auto& p : particles_) {
        const GfxNode& n = fx_->nodes[p.node];
        // Emitter 8: speed multiplier curve; 13: added vertical velocity curve (INFERRED from falling debris).
        const float speedScale = n.Has(kEmitter) ? n.cls[kEmitter].size() > 8 && n.cls[kEmitter][8].kind == GfxValue::Kind::Curve
                                                        ? n.F(kEmitter, 8, p.age, 1)
                                                        : 1.0f
                                                 : 0.0f;
        const float v = p.speed * speedScale * kUnit * scale_ * step;
        const float rise = n.F(kEmitter, 13, p.age) * kUnit * scale_ * step;
        p.pos.x += p.dir.x * v;
        p.pos.y += p.dir.y * v + rise;
        p.pos.z += p.dir.z * v;
        p.rot += p.spin * step;
        p.age += step;
    }
    std::erase_if(particles_, [](const Particle& p) { return p.age >= p.life; });
}

void GfxInstance::AppendSprites(std::vector<GfxSprite>& out) const {
    for (const auto& p : particles_) {
        const GfxNode& n = fx_->nodes[p.node];
        GfxSprite s;
        s.pos = p.pos;
        // Scale 1: size curve (INFERRED), in effect units.
        s.size = std::max(0.0f, n.F(kScale, 1, p.age, 1)) * kUnit * scale_;
        s.rotation = p.rot;
        // VertexColor 1..3: RGB, 4: alpha, all 0..255 curves; Material 1..4 multiply them (INFERRED).
        auto ch = [&](size_t f, float def) { return std::clamp(n.F(kVertexColor, f, p.age, def) / 255.0f, 0.0f, 1.0f); };
        s.color = {ch(1, 255) * n.F(kMaterial, 1, p.age, 1), ch(2, 255) * n.F(kMaterial, 2, p.age, 1),
                   ch(3, 255) * n.F(kMaterial, 3, p.age, 1), ch(4, 255) * n.F(kMaterial, 4, p.age, 1)};
        if (s.color.w <= 0.004f || s.size <= 0) continue;
        // SpriteAnim 0/1: cell columns / rows; frames advance over the particle's life (INFERRED).
        const int cols = std::max(1, int(n.F(kSpriteAnim, 0, 0, 1))), rows = std::max(1, int(n.F(kSpriteAnim, 1, 0, 1)));
        const int cells = cols * rows;
        const int cell = cells > 1 ? std::min(cells - 1, int(p.age / p.life * cells)) : 0;
        s.u0 = float(cell % cols) / cols, s.u1 = s.u0 + 1.0f / cols;
        s.v0 = float(cell / cols) / rows, s.v1 = s.v0 + 1.0f / rows;
        if (n.Has(kTextureFile)) s.texture = n.cls[kTextureFile][0].s;
        // RenderState 7: blend (INFERRED: 2 = additive, otherwise alpha).
        s.additive = int(n.F(kRenderState, 7, 0, 1)) == 2;
        out.push_back(s);
    }
}

}  // namespace hw
