// .gfx effects (docs/GFX_FORMAT.md): parser for the node tree and its class records, and a CPU particle player.
// The record structure, node tree and curve format are LITERAL (native loader 0x7A9160 and data); what each
// class field means is INFERRED from the data (no names exist in the files or the exe), so the player is an
// approximation labelled as such in docs/FIDELITY_LEDGER.md "Effects".
#pragma once

#include <DirectXMath.h>

#include <array>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "bres.h"

namespace hw {

struct GfxValue {
    enum class Kind { None, Int, Float, Curve, String } kind = Kind::None;
    int i = 0;
    float f = 0;                              // Float, or the Curve's base value
    int mode = 0;                             // Curve mode
    std::vector<std::array<float, 3>> keys;   // Curve keys: interpolation, time (frames), value
    std::string s;                            // String (UTF-16 path reduced to ASCII)
    float At(float frame) const;              // number at a time; curves interpolate their keys
};

enum GfxClass {
    kGenerator, kEmitter, kTranslate, kRotate, kScale, kClip, kNormal, kVertexColor, kVertexColorTail, kRenderState,
    kTextureFile, kMaterial, kSpriteAnim, kTextureAnim, kSpriteSetting, kLineSetting, kModelSetting, kGfxClassCount
};

struct GfxNode {
    std::string name;  // UTF-16 name reduced to ASCII ('?' for other characters)
    int childCount = 0, kind = 0, parent = -1;
    std::array<std::vector<GfxValue>, kGfxClassCount> cls;  // empty = class absent
    bool Has(GfxClass c) const { return !cls[c].empty(); }
    float F(GfxClass c, size_t field, float frame = 0, float fallback = 0) const;
};

struct GfxEffect {
    std::string label;
    std::vector<GfxNode> nodes;  // depth first; nodes[0] is the root
    // Throws std::runtime_error on malformed data.
    static GfxEffect Parse(const Bytes& data, const std::string& label);
    float Length() const;  // frames until every node has finished (generator start + duration + life)
};

struct GfxSprite {
    DirectX::XMFLOAT3 pos;
    float size = 1, rotation = 0;  // world units, radians
    DirectX::XMFLOAT4 color = {1, 1, 1, 1};
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    std::string texture;           // basename, e.g. ef_kumoW.dds
    bool additive = false;
};

// One playing effect. Time advances at 30 frames per second (INFERRED, the action-script rate) x timeScale.
class GfxInstance {
public:
    GfxInstance(const GfxEffect& fx, DirectX::XMFLOAT3 origin, float yaw, float scale, float timeScale, uint32_t seed);
    void Update(float dt);
    bool Done() const { return frame_ > length_; }
    void AppendSprites(std::vector<GfxSprite>& out) const;
    DirectX::XMFLOAT3 origin;

private:
    struct Particle {
        int node = 0;
        float age = 0, life = 1;
        DirectX::XMFLOAT3 pos, dir;
        float speed = 0, rot = 0, spin = 0, colorJitter = 0;
    };
    void Emit(int node, int count);
    DirectX::XMFLOAT3 NodeOffset(int node) const;

    const GfxEffect* fx_;
    float yaw_, scale_, timeScale_, frame_ = 0, length_ = 0;
    std::vector<float> nextEmit_;
    std::vector<Particle> particles_;
    std::mt19937 rng_;
};

}  // namespace hw
