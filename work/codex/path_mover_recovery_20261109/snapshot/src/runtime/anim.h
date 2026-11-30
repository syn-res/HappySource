// Skeletons (from .rrm), animation clips (.rra) and CPU skinning. Format: docs/ANIMATION_FORMAT.md.
#pragma once

#include <DirectXMath.h>

#include <string>
#include <vector>

#include "bres.h"
#include "rrm.h"

namespace hw {

struct Joint {
    std::string name;
    DirectX::XMFLOAT3 t, s;
    DirectX::XMFLOAT4 r;  // quaternion
    int parent = -1;
};

struct Key {
    uint32_t frame;
    DirectX::XMFLOAT4 v;
};

struct Track {
    std::string joint;
    std::vector<Key> channel[3];  // translation, rotation, scale
};

struct Clip {
    std::string name;
    uint32_t frames = 0;
    std::vector<Track> tracks;
};

std::vector<Joint> ParseSkeleton(const Bytes& rrm);  // empty for static models
Clip ParseClip(const Bytes& rra);                    // throws std::runtime_error

class Skinner {
public:
    Skinner(const Model& model, const Bytes& rrm);
    bool Valid() const { return !joints_.empty() && !weights_.empty(); }
    size_t JointCount() const { return joints_.size(); }
    size_t BoundTracks(const Clip& clip) const;  // tracks whose joint exists in this skeleton
    // Poses the skeleton at frame (fractional, wrapped) and writes skinned positions/normals.
    // jointWorld (optional) receives each joint's model-space world matrix, for attaching rigid parts.
    void Pose(const Clip* clip, float frame, std::vector<float>& positions, std::vector<float>& normals,
              std::vector<DirectX::XMFLOAT4X4>* jointWorld = nullptr) const;
    int JointIndex(const std::string& name) const;  // -1 when absent
    // Model-space matrix for a rigid part (head, weapon, shield) attached to joint.
    DirectX::XMMATRIX Attach(int joint, const DirectX::XMFLOAT4X4& animWorld) const;

private:
    std::vector<Joint> joints_;
    std::vector<DirectX::XMFLOAT4X4> invRest_;
    std::vector<float> basePos_, baseNrm_, weights_;
    std::vector<uint8_t> bones_;
    std::vector<int> vertexPalette_;  // per vertex: 24-entry palette start in palettes_
    std::vector<int> palettes_;
};

}  // namespace hw
