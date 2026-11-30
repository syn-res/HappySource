// BRES container reader. LoadBres accepts original BFBR files (decoded in bfbr.cpp) or plain BRES.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hw {

using Bytes = std::vector<uint8_t>;

struct BresEntry {
    std::string name;
    std::string cmd;  // loader category; empty when absent
    Bytes data;       // exact payload (PI size), padding removed
};

struct Bres {
    std::string assetName;
    std::vector<BresEntry> entries;

    const BresEntry* Find(const std::string& name) const;  // case-insensitive
};

Bytes ReadFile(const std::filesystem::path& path);
// Asset authoring (--data-overlay DIR): a file under `dataRoot` is read from DIR/<same relative path> instead when
// that file exists, so edited resources run without touching the original Data. Every override read is logged.
void SetDataOverlay(const std::filesystem::path& dataRoot, const std::filesystem::path& overlayRoot);
Bres ParseBres(const Bytes& data);  // throws std::runtime_error
Bres LoadBres(const std::filesystem::path& path);  // BFBR or plain
void Sha256Hex(const Bytes& data, char out[65]);

std::string Lower(std::string s);

}  // namespace hw
