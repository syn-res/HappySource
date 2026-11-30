// BFBR resource decoding (format: COORDINATION.md / bfbr_decode.py), so the runtime reads Data/ directly.
#pragma once

#include "bres.h"

namespace hw {

struct BfbrResult {
    Bytes data;
    bool recoveredAdler = false;  // known Adler-32 trailer anomaly (132 corpus files)
};

// Validates framing, padding, SHA-256, zlib header 78 9c, complete raw DEFLATE, the
// 4-byte trailer boundary and the declared length. An Adler mismatch is accepted
// only after all of those checks pass, matching bfbr_decode.py --recover-adler.
BfbrResult DecodeBfbr(const Bytes& file);  // throws std::runtime_error

// Raw DEFLATE (RFC 1951). Sets consumed to the bytes read; output must equal expected.
Bytes Inflate(const uint8_t* src, size_t size, size_t expected, size_t& consumed);

// Reads a file and decodes it when it starts with "BFBR"; plain files pass through.
Bytes ReadResource(const std::filesystem::path& path);

}  // namespace hw
