#include "dds.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace hw {
namespace {

uint32_t U32(const Bytes& d, size_t off) {
    uint32_t v;
    std::memcpy(&v, d.data() + off, 4);
    return v;
}

constexpr uint32_t FourCC(char a, char b, char c, char d) {
    return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 |
           uint32_t(uint8_t(d)) << 24;
}

}  // namespace

DdsImage ParseDds(const Bytes& d) {
    if (d.size() < 128 || std::memcmp(d.data(), "DDS ", 4) != 0) throw std::runtime_error("dds: bad header");
    DdsImage img;
    img.height = U32(d, 12);
    img.width = U32(d, 16);
    uint32_t mipCount = std::max(1u, U32(d, 28));
    uint32_t pfFlags = U32(d, 80), fourcc = U32(d, 84), bits = U32(d, 88);
    uint32_t rMask = U32(d, 92), aMask = U32(d, 104);
    // 11 corpus files store header size 24 instead of 124 but have a valid pixel format.
    if (U32(d, 4) != 124 && U32(d, 76) != 32) throw std::runtime_error("dds: bad header size");

    uint32_t blockBytes = 0, pixelBytes = 0;
    bool expandL8A8 = false;
    if (pfFlags & 0x4) {
        if (fourcc == FourCC('D', 'X', 'T', '1')) { img.format = DXGI_FORMAT_BC1_UNORM; blockBytes = 8; }
        else if (fourcc == FourCC('D', 'X', 'T', '3')) { img.format = DXGI_FORMAT_BC2_UNORM; blockBytes = 16; }
        else if (fourcc == FourCC('D', 'X', 'T', '5')) { img.format = DXGI_FORMAT_BC3_UNORM; blockBytes = 16; }
        else throw std::runtime_error("dds: unsupported FourCC");
    } else if (bits == 32 && rMask == 0x00FF0000) {
        img.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        pixelBytes = 4;
    } else if (bits == 16 && rMask == 0xFF && aMask == 0xFF00) {
        img.format = DXGI_FORMAT_R8G8B8A8_UNORM;
        pixelBytes = 2;
        expandL8A8 = true;
    } else {
        throw std::runtime_error("dds: unsupported pixel format");
    }

    size_t src = 128;
    uint32_t w = img.width, h = img.height;
    for (uint32_t level = 0; level < mipCount; ++level) {
        uint32_t pitch, rows;
        if (blockBytes) {
            pitch = std::max(1u, (w + 3) / 4) * blockBytes;
            rows = std::max(1u, (h + 3) / 4);
        } else {
            pitch = w * pixelBytes;
            rows = h;
        }
        size_t size = size_t{pitch} * rows;
        if (src + size > d.size()) break;  // keep the complete levels only
        DdsMip mip{w, h, expandL8A8 ? w * 4 : pitch, img.pixels.size()};
        if (expandL8A8) {
            for (size_t i = 0; i < size; i += 2) {
                uint8_t l = d[src + i], a = d[src + i + 1];
                img.pixels.insert(img.pixels.end(), {l, l, l, a});
            }
        } else {
            img.pixels.insert(img.pixels.end(), d.begin() + src, d.begin() + src + size);
        }
        img.mips.push_back(mip);
        src += size;
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
    }
    if (img.mips.empty()) throw std::runtime_error("dds: truncated pixel data");
    return img;
}

}  // namespace hw
