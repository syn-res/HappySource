#include "bres.h"

#include "bfbr.h"

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace hw {
namespace {

constexpr uint32_t kContainer = 0x80000000u;

struct Chunk {
    char tag[5] = {};
    const uint8_t* body = nullptr;
    uint32_t size = 0;
    bool container = false;
};

uint32_t U32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

std::vector<Chunk> Children(const uint8_t* p, uint32_t size) {
    std::vector<Chunk> out;
    uint32_t off = 0;
    while (off < size) {
        if (size - off < 8) throw std::runtime_error("BRES: trailing bytes in chunk");
        Chunk c;
        std::memcpy(c.tag, p + off, 4);
        uint32_t raw = U32(p + off + 4);
        c.size = raw & ~kContainer;
        c.container = (raw & kContainer) != 0;
        if (c.size > size - off - 8) throw std::runtime_error("BRES: chunk overruns parent");
        c.body = p + off + 8;
        out.push_back(c);
        off += 8 + c.size;
    }
    return out;
}

bool Is(const Chunk& c, const char* tag) { return std::memcmp(c.tag, tag, 4) == 0; }

// PS/PI payload: key NUL value. Returns the bytes after the key when it matches.
bool Prop(const Chunk& c, const char* key, const uint8_t*& value, uint32_t& len) {
    size_t klen = std::strlen(key);
    if (c.size < klen + 1 || std::memcmp(c.body, key, klen) != 0 || c.body[klen] != 0) return false;
    value = c.body + klen + 1;
    len = c.size - static_cast<uint32_t>(klen + 1);
    return true;
}

std::string CString(const uint8_t* p, uint32_t len) {
    const uint8_t* end = std::find(p, p + len, uint8_t{0});
    return std::string(p, end);
}

}  // namespace

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return s;
}

const BresEntry* Bres::Find(const std::string& name) const {
    std::string want = Lower(name);
    for (const auto& e : entries)
        if (Lower(e.name) == want) return &e;
    return nullptr;
}

namespace {
std::filesystem::path g_dataRoot, g_overlayRoot;
}  // namespace

void SetDataOverlay(const std::filesystem::path& dataRoot, const std::filesystem::path& overlayRoot) {
    std::error_code ec;
    g_dataRoot = std::filesystem::weakly_canonical(dataRoot, ec);
    g_overlayRoot = std::filesystem::weakly_canonical(overlayRoot, ec);
    std::printf("data overlay: %s over %s\n", g_overlayRoot.string().c_str(), g_dataRoot.string().c_str());
}

Bytes ReadFile(const std::filesystem::path& requested) {
    std::filesystem::path path = requested;
    if (!g_overlayRoot.empty()) {
        std::error_code ec;
        const std::filesystem::path full = std::filesystem::weakly_canonical(requested, ec);
        const std::filesystem::path rel = full.lexically_relative(g_dataRoot);
        if (!rel.empty() && *rel.begin() != "..") {
            const std::filesystem::path over = g_overlayRoot / rel;
            if (std::filesystem::is_regular_file(over, ec)) {
                std::printf("data overlay: %s\n", rel.generic_string().c_str());
                path = over;
            }
        }
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path.string());
    return Bytes(std::istreambuf_iterator<char>(f), {});
}

Bres ParseBres(const Bytes& data) {
    if (data.size() >= 4 && std::memcmp(data.data(), "BFBR", 4) == 0)
        throw std::runtime_error("BRES: data is still BFBR-encrypted");
    auto roots = Children(data.data(), static_cast<uint32_t>(data.size()));
    if (roots.size() != 1 || !Is(roots[0], "BRES") || !roots[0].container)
        throw std::runtime_error("BRES: expected a single BRES container");
    Bres out;
    for (const auto& top : Children(roots[0].body, roots[0].size)) {
        if (!Is(top, "ASET") || !top.container) continue;
        for (const auto& c : Children(top.body, top.size)) {
            const uint8_t* v;
            uint32_t n;
            if (Is(c, "PS  ") && Prop(c, "name", v, n)) out.assetName = CString(v, n);
            if (!Is(c, "FILE") || !c.container) continue;
            BresEntry e;
            uint32_t size = 0;
            const uint8_t* fb = nullptr;
            uint32_t fbSize = 0;
            for (const auto& f : Children(c.body, c.size)) {
                if (Is(f, "PI  ") && Prop(f, "size", v, n) && n >= 4) size = U32(v);
                else if (Is(f, "PS  ") && Prop(f, "name", v, n)) e.name = CString(v, n);
                else if (Is(f, "PS  ") && Prop(f, "cmd", v, n)) e.cmd = CString(v, n);
                else if (Is(f, "FB  ")) { fb = f.body; fbSize = f.size; }
            }
            if (!fb || size > fbSize) throw std::runtime_error("BRES: FILE without valid FB: " + e.name);
            e.data.assign(fb, fb + size);
            out.entries.push_back(std::move(e));
        }
    }
    return out;
}

Bres LoadBres(const std::filesystem::path& path) { return ParseBres(ReadResource(path)); }

}  // namespace hw
