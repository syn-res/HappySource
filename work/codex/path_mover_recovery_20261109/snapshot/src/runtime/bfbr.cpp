#include "bfbr.h"

#include <windows.h>
#include <bcrypt.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace hw {
namespace {

#include "blowfish_tables.inc"

class Blowfish {
public:
    explicit Blowfish(const char* key) {
        std::memcpy(p_, kBlowfishP, sizeof(p_));
        std::memcpy(s_, kBlowfishS, sizeof(s_));
        size_t len = std::strlen(key), k = 0;
        for (auto& p : p_) {
            uint32_t v = 0;
            for (int j = 0; j < 4; ++j) v = (v << 8) | uint8_t(key[k++ % len]);
            p ^= v;
        }
        uint32_t l = 0, r = 0;
        for (int i = 0; i < 18; i += 2) {
            Encrypt(l, r);
            p_[i] = l;
            p_[i + 1] = r;
        }
        for (auto& box : s_)
            for (int i = 0; i < 256; i += 2) {
                Encrypt(l, r);
                box[i] = l;
                box[i + 1] = r;
            }
    }
    void Encrypt(uint32_t& l, uint32_t& r) const {
        for (int i = 0; i < 16; ++i) {
            l ^= p_[i];
            r ^= F(l);
            std::swap(l, r);
        }
        std::swap(l, r);
        r ^= p_[16];
        l ^= p_[17];
    }
    void Decrypt(uint32_t& l, uint32_t& r) const {
        for (int i = 17; i > 1; --i) {
            l ^= p_[i];
            r ^= F(l);
            std::swap(l, r);
        }
        std::swap(l, r);
        r ^= p_[1];
        l ^= p_[0];
    }

private:
    uint32_t F(uint32_t x) const {
        return ((s_[0][x >> 24] + s_[1][(x >> 16) & 255]) ^ s_[2][(x >> 8) & 255]) + s_[3][x & 255];
    }
    uint32_t p_[18];
    uint32_t s_[4][256];
};

const Blowfish& Cipher() {
    static const Blowfish bf("04B915BA43FEB5B6");  // ASCII key, not hex-decoded
    return bf;
}

void Sha256(const uint8_t* data, size_t size, uint8_t out[32]) {
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(data), ULONG(size), out, 32) != 0)
        throw std::runtime_error("BFBR: SHA-256 failed");
}

uint32_t Adler32(const Bytes& d) {
    uint32_t a = 1, b = 0;
    size_t i = 0;
    while (i < d.size()) {
        size_t end = std::min(d.size(), i + 5552);
        for (; i < end; ++i) {
            a += d[i];
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return (b << 16) | a;
}

// --- Raw DEFLATE decoder (canonical Huffman, after RFC 1951) ---
class Inflater {
public:
    Inflater(const uint8_t* src, size_t size, size_t expected) : src_(src), size_(size), expected_(expected) {
        out_.reserve(expected);
    }
    Bytes Run(size_t& consumed) {
        bool last;
        do {
            last = Bits(1);
            switch (Bits(2)) {
                case 0: Stored(); break;
                case 1: Fixed(); break;
                case 2: Dynamic(); break;
                default: Fail("invalid block type");
            }
        } while (!last);
        consumed = pos_;
        return std::move(out_);
    }

private:
    struct Huffman {
        uint16_t count[16] = {};
        uint16_t symbol[288] = {};
    };
    [[noreturn]] static void Fail(const char* why) { throw std::runtime_error(std::string("BFBR: DEFLATE ") + why); }
    uint32_t Bits(int n) {
        while (bitCount_ < n) {
            if (pos_ >= size_) Fail("truncated");
            bitBuf_ |= uint32_t(src_[pos_++]) << bitCount_;
            bitCount_ += 8;
        }
        uint32_t v = bitBuf_ & ((1u << n) - 1);
        bitBuf_ >>= n;
        bitCount_ -= n;
        return v;
    }
    void Put(uint8_t b) {
        if (out_.size() >= expected_) Fail("output exceeds declared length");
        out_.push_back(b);
    }
    static void Build(Huffman& h, const uint8_t* lengths, int n) {
        std::memset(h.count, 0, sizeof(h.count));
        for (int i = 0; i < n; ++i) h.count[lengths[i]]++;
        h.count[0] = 0;
        uint16_t offs[16] = {};
        for (int i = 1; i < 16; ++i) offs[i] = offs[i - 1] + h.count[i - 1];
        for (int i = 0; i < n; ++i)
            if (lengths[i]) h.symbol[offs[lengths[i]]++] = uint16_t(i);
    }
    int Decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= int(Bits(1));
            int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        Fail("bad Huffman code");
    }
    void Stored() {
        bitBuf_ = 0;
        bitCount_ = 0;
        if (pos_ + 4 > size_) Fail("truncated stored block");
        uint16_t len = uint16_t(src_[pos_] | src_[pos_ + 1] << 8);
        uint16_t nlen = uint16_t(src_[pos_ + 2] | src_[pos_ + 3] << 8);
        pos_ += 4;
        if (uint16_t(~nlen) != len || pos_ + len > size_) Fail("bad stored block");
        for (int i = 0; i < len; ++i) Put(src_[pos_++]);
    }
    void Codes(const Huffman& lit, const Huffman& dist) {
        static const uint16_t lbase[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                         35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const uint8_t lext[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                       3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const uint16_t dbase[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                         193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                         6145, 8193, 12289, 16385, 24577};
        static const uint8_t dext[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                       6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int sym = Decode(lit);
            if (sym < 256) {
                Put(uint8_t(sym));
            } else if (sym == 256) {
                return;
            } else {
                sym -= 257;
                if (sym >= 29) Fail("bad length symbol");
                size_t len = lbase[sym] + Bits(lext[sym]);
                int ds = Decode(dist);
                if (ds >= 30) Fail("bad distance symbol");
                size_t d = dbase[ds] + Bits(dext[ds]);
                if (d > out_.size()) Fail("distance too far back");
                for (size_t i = 0; i < len; ++i) Put(out_[out_.size() - d]);
            }
        }
    }
    void Fixed() {
        static Huffman lit, dist;
        static bool built = false;
        if (!built) {
            uint8_t l[288];
            for (int i = 0; i < 144; ++i) l[i] = 8;
            for (int i = 144; i < 256; ++i) l[i] = 9;
            for (int i = 256; i < 280; ++i) l[i] = 7;
            for (int i = 280; i < 288; ++i) l[i] = 8;
            Build(lit, l, 288);
            uint8_t d[30];
            std::memset(d, 5, sizeof(d));
            Build(dist, d, 30);
            built = true;
        }
        Codes(lit, dist);
    }
    void Dynamic() {
        static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        int nlen = int(Bits(5)) + 257, ndist = int(Bits(5)) + 1, ncode = int(Bits(4)) + 4;
        if (nlen > 286 || ndist > 30) Fail("bad code counts");
        uint8_t lengths[320] = {};
        for (int i = 0; i < ncode; ++i) lengths[order[i]] = uint8_t(Bits(3));
        Huffman lencode;
        Build(lencode, lengths, 19);
        int index = 0;
        std::memset(lengths, 0, sizeof(lengths));
        while (index < nlen + ndist) {
            int sym = Decode(lencode);
            if (sym < 16) {
                lengths[index++] = uint8_t(sym);
                continue;
            }
            uint8_t len = 0;
            int rep;
            if (sym == 16) {
                if (index == 0) Fail("repeat with no previous length");
                len = lengths[index - 1];
                rep = 3 + int(Bits(2));
            } else if (sym == 17) {
                rep = 3 + int(Bits(3));
            } else {
                rep = 11 + int(Bits(7));
            }
            if (index + rep > nlen + ndist) Fail("too many lengths");
            while (rep--) lengths[index++] = len;
        }
        if (lengths[256] == 0) Fail("no end-of-block code");
        Huffman lit, dist;
        Build(lit, lengths, nlen);
        Build(dist, lengths + nlen, ndist);
        Codes(lit, dist);
    }

    const uint8_t* src_;
    size_t size_, expected_, pos_ = 0;
    uint32_t bitBuf_ = 0;
    int bitCount_ = 0;
    Bytes out_;
};

uint32_t LE32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

}  // namespace

Bytes Inflate(const uint8_t* src, size_t size, size_t expected, size_t& consumed) {
    Bytes out = Inflater(src, size, expected).Run(consumed);
    if (out.size() != expected) throw std::runtime_error("BFBR: ZRES decompressed length mismatch");
    return out;
}

BfbrResult DecodeBfbr(const Bytes& file) {
    if (file.size() < 4 || std::memcmp(file.data(), "BFBR", 4) != 0)
        throw std::runtime_error("BFBR: missing header");
    const size_t n = file.size() - 4;
    if (n == 0 || n % 8) throw std::runtime_error("BFBR: invalid ciphertext length");
    Bytes plain(file.begin() + 4, file.end());
    const Blowfish& bf = Cipher();
    for (size_t i = 0; i < n; i += 8) {  // word-swapped Blowfish = little-endian halves
        uint32_t l = LE32(&plain[i]), r = LE32(&plain[i + 4]);
        bf.Decrypt(l, r);
        std::memcpy(&plain[i], &l, 4);
        std::memcpy(&plain[i + 4], &r, 4);
    }
    if (plain.size() < 36) throw std::runtime_error("BFBR: truncated metadata");
    const uint64_t size = LE32(plain.data()), end = 36 + size;
    if (end > plain.size() || plain.size() - end > 7) throw std::runtime_error("BFBR: invalid body length");
    for (size_t i = size_t(end); i < plain.size(); ++i)
        if (plain[i]) throw std::runtime_error("BFBR: nonzero padding");
    const uint8_t* body = plain.data() + 36;
    uint8_t digest[32];
    Sha256(body, size_t(size), digest);
    if (std::memcmp(digest, plain.data() + 4, 32) != 0) throw std::runtime_error("BFBR: SHA-256 mismatch");

    BfbrResult result;
    if (size >= 4 && std::memcmp(body, "ZRES", 4) == 0) {
        if (size < 10) throw std::runtime_error("BFBR: truncated ZRES header");
        const uint32_t expected = LE32(body + 4);
        const uint8_t* stream = body + 8;
        const size_t streamSize = size_t(size) - 8;
        if (stream[0] != 0x78 || stream[1] != 0x9C) throw std::runtime_error("BFBR: expected zlib header 789c");
        size_t consumed = 0;
        result.data = Inflate(stream + 2, streamSize - 2, expected, consumed);
        if (streamSize - 2 - consumed != 4) throw std::runtime_error("BFBR: expected exactly four Adler bytes");
        const uint8_t* t = stream + 2 + consumed;
        const uint32_t stored = uint32_t(t[0]) << 24 | uint32_t(t[1]) << 16 | uint32_t(t[2]) << 8 | t[3];
        result.recoveredAdler = stored != Adler32(result.data);
    } else {
        result.data.assign(body, body + size);
    }
    return result;
}

void Sha256Hex(const Bytes& data, char out[65]) {
    uint8_t d[32];
    Sha256(data.data(), data.size(), d);
    for (int i = 0; i < 32; ++i) std::snprintf(out + 2 * i, 3, "%02x", d[i]);
}

Bytes ReadResource(const std::filesystem::path& path) {
    Bytes raw = ReadFile(path);
    if (raw.size() >= 4 && std::memcmp(raw.data(), "BFBR", 4) == 0) return DecodeBfbr(raw).data;
    return raw;
}

}  // namespace hw
