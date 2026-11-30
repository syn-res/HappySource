// Localized UI strings from the game's .lng tables (format: docs/RRM_FORMAT.md, ".lng").
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "bres.h"

namespace hw {

// Language slots as named in Data/langbres*: en, jp, fr, gr (German), it, kr, sp, ch, pt.
class StringTable {
public:
    // Loads langbres/Dict_<lang>.bres then langbresPollux/plxDict_<lang>.bres (later wins).
    void Load(const std::filesystem::path& dataDir, const std::string& lang);
    void AddLng(const Bytes& lng);
    const std::wstring* Find(const std::string& key) const;
    std::wstring Get(const std::string& key) const;  // "[key]" when missing
    std::vector<std::string> KeysWithPrefix(const std::string& prefix) const;
    size_t Size() const { return map_.size(); }

private:
    std::unordered_map<std::string, std::wstring> map_;
};

// A run of text with the style set by the game's <font color size> markup.
struct TextRun {
    std::wstring text;
    uint32_t color = 0;  // 0xRRGGBB; 0 means default
    float size = 0;      // 0 means default
};

std::vector<TextRun> ParseMarkup(const std::wstring& s);

}  // namespace hw
