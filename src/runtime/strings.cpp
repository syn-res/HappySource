#include "strings.h"

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <stdexcept>

namespace hw {
namespace {

uint32_t U32(const Bytes& d, size_t off) {
    if (off + 4 > d.size()) throw std::runtime_error("lng: read past end");
    uint32_t v;
    std::memcpy(&v, d.data() + off, 4);
    return v;
}

// Reads attr="value" from a tag body such as: font color="#ff0000" size="18"
std::wstring Attr(const std::wstring& tag, const wchar_t* name) {
    std::wstring key = std::wstring(name) + L"=\"";
    size_t p = tag.find(key);
    if (p == std::wstring::npos) return {};
    p += key.size();
    size_t e = tag.find(L'"', p);
    return e == std::wstring::npos ? std::wstring{} : tag.substr(p, e - p);
}

}  // namespace

void StringTable::AddLng(const Bytes& d) {
    const uint32_t n = U32(d, 0x40);
    const size_t keys = 0x20 + size_t{U32(d, 0x44)}, vals = 0x20 + size_t{U32(d, 0x48)};
    if (0x50 + 8ull * n > keys || keys > vals || vals > d.size()) throw std::runtime_error("lng: bad header");
    for (uint32_t i = 0; i < n; ++i) {
        size_t k = keys + U32(d, 0x50 + 8 * i), v = vals + 2ull * U32(d, 0x54 + 8 * i);
        if (k >= vals || v >= d.size()) throw std::runtime_error("lng: offset out of range");
        const uint8_t* kp = d.data() + k;
        const uint8_t* kend = std::find(kp, d.data() + vals, uint8_t{0});
        std::wstring value;
        for (size_t p = v; p + 1 < d.size(); p += 2) {
            wchar_t ch = wchar_t(d[p] | d[p + 1] << 8);
            if (!ch) break;
            value.push_back(ch);
        }
        map_[std::string(kp, kend)] = std::move(value);
    }
}

void StringTable::Load(const std::filesystem::path& dataDir, const std::string& lang) {
    map_.clear();
    const std::filesystem::path files[] = {dataDir / "langbres" / ("Dict_" + lang + ".bres"),
                                           dataDir / "langbresPollux" / ("plxDict_" + lang + ".bres")};
    for (const auto& f : files) {
        Bres b = LoadBres(f);
        for (const auto& e : b.entries)
            if (Lower(std::filesystem::path(e.name).extension().string()) == ".lng") AddLng(e.data);
    }
}

const std::wstring* StringTable::Find(const std::string& key) const {
    auto it = map_.find(key);
    return it == map_.end() ? nullptr : &it->second;
}

std::wstring StringTable::Get(const std::string& key) const {
    if (auto* s = Find(key)) return *s;
    return L"[" + std::wstring(key.begin(), key.end()) + L"]";
}

std::vector<std::string> StringTable::KeysWithPrefix(const std::string& prefix) const {
    std::vector<std::string> out;
    for (const auto& [k, v] : map_)
        if (k.rfind(prefix, 0) == 0 && !v.empty()) out.push_back(k);
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<TextRun> ParseMarkup(const std::wstring& s) {
    std::vector<TextRun> runs;
    std::vector<TextRun> stack{TextRun{}};
    TextRun cur;
    auto flush = [&] {
        if (!cur.text.empty()) runs.push_back(cur);
        cur.text.clear();
    };
    for (size_t i = 0; i < s.size();) {
        if (s[i] == L'<') {
            size_t e = s.find(L'>', i);
            if (e == std::wstring::npos) break;
            std::wstring tag = s.substr(i + 1, e - i - 1);
            std::wstring lower = tag;
            std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
            if (lower.rfind(L"font", 0) == 0) {
                flush();
                TextRun next = stack.back();
                std::wstring color = Attr(lower, L"color"), size = Attr(lower, L"size");
                if (color.size() == 7 && color[0] == L'#') next.color = std::wcstoul(color.c_str() + 1, nullptr, 16);
                if (!size.empty()) next.size = std::wcstof(size.c_str(), nullptr);
                stack.push_back(next);
            } else if (lower == L"/font") {
                flush();
                if (stack.size() > 1) stack.pop_back();
            } else if (lower == L"br" || lower == L"br/") {
                cur.text.push_back(L'\n');
            }  // other tags are dropped
            cur.color = stack.back().color;
            cur.size = stack.back().size;
            i = e + 1;
        } else {
            cur.text.push_back(s[i++]);
        }
    }
    flush();
    return runs;
}

}  // namespace hw
