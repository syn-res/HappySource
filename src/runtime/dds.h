// DDS reader for the formats in the corpus: DXT1/3/5, BGRA8 and L8A8 (expanded to RGBA8).
#pragma once

#include <dxgiformat.h>

#include <cstdint>
#include <vector>

#include "bres.h"

namespace hw {

struct DdsMip {
    uint32_t width, height, rowPitch;
    size_t offset;  // into DdsImage::pixels
};

struct DdsImage {
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t width = 0, height = 0;
    std::vector<DdsMip> mips;
    Bytes pixels;
};

DdsImage ParseDds(const Bytes& data);  // throws std::runtime_error

}  // namespace hw
