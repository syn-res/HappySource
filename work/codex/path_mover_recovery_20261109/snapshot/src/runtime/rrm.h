// .rrm model parser. Layout notes: docs/RRM_FORMAT.md (reference: work/claude/rrm.py).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "bres.h"

namespace hw {

struct Submesh {
    uint32_t material = 0;
    uint32_t indexStart = 0;
    uint32_t indexCount = 0;
};

struct Material {
    std::string name;
    std::string texture;  // authoring name, e.g. "cao_cracker.psd"
};

struct Model {
    std::string name;
    uint32_t vertexCount = 0;
    std::vector<uint32_t> indices;  // triangle list
    std::vector<float> positions;   // xyz
    std::vector<float> normals;     // xyz
    std::vector<float> uv0;         // uv
    std::vector<uint32_t> colors;   // RGBA8
    bool skinned = false;          // single skinned mesh (characters)
    uint32_t meshCount = 1;        // stage files chain many node-placed meshes
    std::vector<Submesh> submeshes;
    std::vector<Material> materials;
    float boundsMin[3] = {};
    float boundsMax[3] = {};
};

Model ParseRrm(const Bytes& data);  // throws std::runtime_error

}  // namespace hw
