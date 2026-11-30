#include "sgfx.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include "bfbr.h"

namespace hw {
namespace {

class Reader {
public:
    Reader(const uint8_t* p, size_t n) : p_(p), n_(n) {}
    size_t pos() const { return pos_; }
    size_t size() const { return n_; }
    bool done() const { return pos_ >= n_; }
    void Seek(size_t at) { Align(), pos_ = at; }
    void Need(size_t k) const {
        if (pos_ + k > n_) throw std::runtime_error("sgfx: truncated");
    }
    uint8_t U8() { Align(); Need(1); return p_[pos_++]; }
    uint16_t U16() { Align(); Need(2); uint16_t v = uint16_t(p_[pos_] | p_[pos_ + 1] << 8); pos_ += 2; return v; }
    int16_t S16() { return int16_t(U16()); }
    uint32_t U32() { Align(); Need(4); uint32_t v; std::memcpy(&v, p_ + pos_, 4); pos_ += 4; return v; }
    float F32() { uint32_t u = U32(); float f; std::memcpy(&f, &u, 4); return f; }
    std::string String() {  // zero-terminated
        Align();
        std::string s;
        while (pos_ < n_ && p_[pos_]) s += char(p_[pos_++]);
        if (pos_ < n_) ++pos_;
        return s;
    }
    std::string Pascal() {  // u8 length + chars
        const uint8_t len = U8();
        Need(len);
        std::string s(reinterpret_cast<const char*>(p_ + pos_), len);
        pos_ += len;
        return s;
    }
    Bytes Block(size_t len) { Align(); Need(len); Bytes b(p_ + pos_, p_ + pos_ + len); pos_ += len; return b; }
    uint32_t UB(int bits) {
        uint32_t v = 0;
        for (int i = 0; i < bits; ++i) {
            if (bit_ == 0) {
                Need(1);
                cur_ = p_[pos_++];
                bit_ = 8;
            }
            --bit_;
            v = (v << 1) | ((cur_ >> bit_) & 1);
        }
        return v;
    }
    int32_t SB(int bits) {
        if (bits == 0) return 0;
        uint32_t v = UB(bits);
        if (v & (1u << (bits - 1))) v |= ~0u << bits;
        return int32_t(v);
    }
    float FB(int bits) { return SB(bits) / 65536.0f; }
    void Align() { bit_ = 0; }

private:
    const uint8_t* p_;
    size_t n_, pos_ = 0;
    uint8_t cur_ = 0;
    int bit_ = 0;
};

SgfxRect Rect(Reader& r) {
    r.Align();
    const int n = int(r.UB(5));
    SgfxRect rc;
    rc.xmin = float(r.SB(n)), rc.xmax = float(r.SB(n)), rc.ymin = float(r.SB(n)), rc.ymax = float(r.SB(n));
    r.Align();
    return rc;
}

SgfxMatrix Matrix(Reader& r) {
    r.Align();
    SgfxMatrix m;
    if (r.UB(1)) {
        const int n = int(r.UB(5));
        m.a = r.FB(n), m.d = r.FB(n);
    }
    if (r.UB(1)) {
        const int n = int(r.UB(5));
        m.b = r.FB(n), m.c = r.FB(n);
    }
    const int n = int(r.UB(5));
    m.tx = float(r.SB(n)), m.ty = float(r.SB(n));
    r.Align();
    return m;
}

SgfxCxform Cxform(Reader& r, bool alpha) {
    r.Align();
    SgfxCxform cx;
    const bool hasAdd = r.UB(1), hasMult = r.UB(1);
    const int n = int(r.UB(4));
    const int channels = alpha ? 4 : 3;
    if (hasMult)
        for (int i = 0; i < channels; ++i) cx.mult[i] = r.SB(n) / 256.0f;
    if (hasAdd)
        for (int i = 0; i < channels; ++i) cx.add[i] = float(r.SB(n));
    r.Align();
    return cx;
}

uint32_t Rgb(Reader& r) {
    const uint32_t rr = r.U8(), g = r.U8(), b = r.U8();
    return 0xFF000000u | rr << 16 | g << 8 | b;
}
uint32_t Rgba(Reader& r) {
    const uint32_t rr = r.U8(), g = r.U8(), b = r.U8(), a = r.U8();
    return a << 24 | rr << 16 | g << 8 | b;
}

SgfxFill FillStyle(Reader& r, int shapeVersion) {
    SgfxFill f;
    const uint8_t type = r.U8();
    if (type == 0x00) {
        f.kind = SgfxFill::Kind::Solid;
        f.rgba = shapeVersion >= 3 ? Rgba(r) : Rgb(r);
    } else if (type == 0x10 || type == 0x12 || type == 0x13) {
        f.kind = type == 0x10 ? SgfxFill::Kind::LinearGradient : SgfxFill::Kind::RadialGradient;
        f.matrix = Matrix(r);
        const uint8_t head = r.U8();
        const int count = head & 0x0F;
        for (int i = 0; i < count; ++i) {
            const float ratio = r.U8() / 255.0f;
            f.stops.push_back({ratio, shapeVersion >= 3 ? Rgba(r) : Rgb(r)});
        }
        if (type == 0x13) r.U16();  // focal point (FIXED8)
    } else if (type >= 0x40 && type <= 0x43) {
        f.kind = SgfxFill::Kind::Bitmap;
        f.bitmap = r.U16();
        f.matrix = Matrix(r);
        f.clipped = type == 0x41 || type == 0x43;
        f.smooth = type == 0x40 || type == 0x41;
    } else {
        throw std::runtime_error("sgfx: unknown fill style type " + std::to_string(type));
    }
    return f;
}

void LineStyles(Reader& r, int shapeVersion) {  // parsed and dropped (the HUD art is filled shapes)
    uint32_t count = r.U8();
    if (count == 0xFF) count = r.U16();
    for (uint32_t i = 0; i < count; ++i) {
        r.U16();  // width
        if (shapeVersion == 4) {
            r.Align();
            r.UB(2);  // start cap
            const uint32_t join = r.UB(2);
            const bool hasFill = r.UB(1);
            r.UB(3);  // no h/v scale, pixel hinting
            r.UB(5);
            r.UB(1);  // no close
            r.UB(2);  // end cap
            r.Align();
            if (join == 2) r.U16();
            if (hasFill) FillStyle(r, shapeVersion);
            else Rgba(r);
        } else {
            shapeVersion >= 3 ? Rgba(r) : Rgb(r);
        }
    }
}

// Chains a fill's directed edges into closed contours by matching end and start points.
std::vector<std::vector<SgfxEdge>> Chain(std::vector<SgfxEdge> edges) {
    std::vector<std::vector<SgfxEdge>> out;
    std::vector<bool> used(edges.size(), false);
    auto same = [](float a, float b) { return std::fabs(a - b) < 0.5f; };
    for (size_t s = 0; s < edges.size(); ++s) {
        if (used[s]) continue;
        std::vector<SgfxEdge> loop{edges[s]};
        used[s] = true;
        for (bool grew = true; grew;) {
            grew = false;
            const SgfxEdge& tail = loop.back();
            if (same(tail.x1, loop.front().x0) && same(tail.y1, loop.front().y0) && loop.size() > 1) break;
            for (size_t k = 0; k < edges.size(); ++k)
                if (!used[k] && same(edges[k].x0, tail.x1) && same(edges[k].y0, tail.y1)) {
                    loop.push_back(edges[k]);
                    used[k] = true;
                    grew = true;
                    break;
                }
        }
        out.push_back(std::move(loop));
    }
    return out;
}

SgfxShape Shape(Reader& r, int version) {
    SgfxShape sh;
    sh.bounds = Rect(r);
    if (version == 4) {
        Rect(r);  // edge bounds
        r.U8();   // flags
    }
    auto readFills = [&](std::vector<SgfxFill>& fills) {
        uint32_t count = r.U8();
        if (count == 0xFF && version >= 2) count = r.U16();
        for (uint32_t i = 0; i < count; ++i) fills.push_back(FillStyle(r, version));
    };
    readFills(sh.fills);
    LineStyles(r, version);
    r.Align();
    int fillBits = int(r.UB(4)), lineBits = int(r.UB(4));
    size_t fillBase = 0;  // current style array starts at fills[fillBase]
    int fill0 = 0, fill1 = 0;
    float x = 0, y = 0;
    std::vector<std::vector<SgfxEdge>> perFill(sh.fills.size());
    auto add = [&](const SgfxEdge& e) {
        if (fillBase + std::max(fill0, fill1) > perFill.size()) throw std::runtime_error("sgfx: fill index out of range");
        if (fill1 > 0) perFill[fillBase + fill1 - 1].push_back(e);
        if (fill0 > 0) {
            SgfxEdge rev = e;
            std::swap(rev.x0, rev.x1), std::swap(rev.y0, rev.y1);
            perFill[fillBase + fill0 - 1].push_back(rev);
        }
    };
    for (;;) {
        if (r.UB(1) == 0) {  // style change or end
            const uint32_t flags = r.UB(5);
            if (flags == 0) break;
            if (flags & 0x01) {  // move to
                const int n = int(r.UB(5));
                x = float(r.SB(n)), y = float(r.SB(n));
            }
            if (flags & 0x02) fill0 = int(r.UB(fillBits));
            if (flags & 0x04) fill1 = int(r.UB(fillBits));
            if (flags & 0x08) r.UB(lineBits);
            if (flags & 0x10) {  // new styles (DefineShape2+)
                r.Align();
                fillBase = sh.fills.size();
                readFills(sh.fills);
                perFill.resize(sh.fills.size());
                LineStyles(r, version);
                r.Align();
                fillBits = int(r.UB(4)), lineBits = int(r.UB(4));
                fill0 = fill1 = 0;
            }
            continue;
        }
        SgfxEdge e{x, y, 0, 0, x, y, false};
        if (r.UB(1)) {  // straight
            const int n = int(r.UB(4)) + 2;
            if (r.UB(1)) {
                x += float(r.SB(n)), y += float(r.SB(n));
            } else if (r.UB(1)) {
                y += float(r.SB(n));
            } else {
                x += float(r.SB(n));
            }
        } else {  // quadratic curve
            const int n = int(r.UB(4)) + 2;
            e.curved = true;
            e.cx = x + float(r.SB(n)), e.cy = y + float(r.SB(n));
            x = e.cx + float(r.SB(n)), y = e.cy + float(r.SB(n));
        }
        e.x1 = x, e.y1 = y;
        add(e);
    }
    sh.contours.resize(sh.fills.size());
    for (size_t f = 0; f < perFill.size(); ++f) sh.contours[f] = Chain(std::move(perFill[f]));
    return sh;
}

// PlaceObject3 filters: drop shadow, blur and glow are kept (SgfxFilter); the others are skipped (counted by id
// in g_sgfxFilterUse for --sgfx-check, with 100 = inner drop shadow / glow, which the renderer does not draw).
void Filters(Reader& r, std::vector<SgfxFilter>& out) {
    const uint8_t count = r.U8();
    for (int i = 0; i < count; ++i) {
        const uint8_t id = r.U8();
        ++g_sgfxFilterUse[id];
        size_t skip = 0;
        auto fixed = [&]() { return float(int32_t(r.U32())) / 65536.0f; };
        switch (id) {
            case 0: case 2: {  // drop shadow / glow
                SgfxFilter f;
                f.kind = id == 0 ? SgfxFilter::Kind::DropShadow : SgfxFilter::Kind::Glow;
                f.rgba = Rgba(r);
                f.blurX = fixed(), f.blurY = fixed();
                if (id == 0) f.angle = fixed(), f.distance = fixed();
                f.strength = float(int16_t(r.U16())) / 256.0f;
                const uint8_t flags = r.U8();
                f.inner = flags & 0x80, f.knockout = flags & 0x40, f.passes = flags & 0x1F;
                if (f.inner) ++g_sgfxFilterUse[100];
                out.push_back(f);
                continue;
            }
            case 1: {  // blur
                SgfxFilter f;
                f.kind = SgfxFilter::Kind::Blur;
                f.blurX = fixed(), f.blurY = fixed();
                f.passes = r.U8() >> 3;
                out.push_back(f);
                continue;
            }
            case 3: {  // bevel: shadow colour, highlight colour, blur, angle, distance, strength, flags
                SgfxFilter f;
                f.kind = SgfxFilter::Kind::Bevel;
                f.rgba = Rgba(r), f.highlight = Rgba(r);
                f.blurX = fixed(), f.blurY = fixed(), f.angle = fixed(), f.distance = fixed();
                f.strength = float(int16_t(r.U16())) / 256.0f;
                const uint8_t flags = r.U8();
                f.inner = flags & 0x80, f.knockout = flags & 0x40, f.onTop = flags & 0x10, f.passes = flags & 0x0F;
                out.push_back(f);
                continue;
            }
            case 4: case 7: {  // gradient glow / bevel: colours, ratios, blur, angle, distance, strength, flags
                SgfxFilter f;
                f.kind = id == 4 ? SgfxFilter::Kind::GradientGlow : SgfxFilter::Kind::GradientBevel;
                const uint8_t n = r.U8();
                for (int k = 0; k < n; ++k) f.colors.push_back(Rgba(r));
                for (int k = 0; k < n; ++k) f.ratios.push_back(r.U8());
                f.blurX = fixed(), f.blurY = fixed(), f.angle = fixed(), f.distance = fixed();
                f.strength = float(int16_t(r.U16())) / 256.0f;
                const uint8_t flags = r.U8();
                f.inner = flags & 0x80, f.knockout = flags & 0x40, f.onTop = flags & 0x10, f.passes = flags & 0x0F;
                out.push_back(f);
                continue;
            }
            case 5: {  // convolution: size, divisor, bias, kernel (FLOAT), default colour, clamp / preserve alpha
                SgfxFilter f;
                f.kind = SgfxFilter::Kind::Convolution;
                f.matrixX = r.U8(), f.matrixY = r.U8();
                auto flt = [&]() { const uint32_t u = r.U32(); float v; std::memcpy(&v, &u, 4); return v; };
                f.divisor = flt(), f.bias = flt();
                for (int k = 0; k < f.matrixX * f.matrixY; ++k) f.matrix.push_back(flt());
                f.defaultColor = Rgba(r);
                const uint8_t flags = r.U8();
                f.clamp = flags & 0x02, f.preserveAlpha = flags & 0x01;
                out.push_back(f);
                continue;
            }
            case 6: {  // colour matrix: 20 FLOAT
                SgfxFilter f;
                f.kind = SgfxFilter::Kind::ColorMatrix;
                for (int k = 0; k < 20; ++k) {
                    const uint32_t u = r.U32();
                    float v;
                    std::memcpy(&v, &u, 4);
                    f.matrix.push_back(v);
                }
                out.push_back(f);
                continue;
            }
            default: throw std::runtime_error("sgfx: unknown filter " + std::to_string(id));
        }
        r.Block(skip);
    }
}

SgfxPlace Place(Reader& r, int code) {
    SgfxPlace p;
    const uint8_t f1 = r.U8();
    const uint8_t f2 = code == 70 ? r.U8() : 0;
    p.depth = r.U16();
    p.move = f1 & 0x01;
    if (code == 70 && ((f2 & 0x08) || ((f2 & 0x10) && (f1 & 0x02)))) r.String();  // class name
    if (f1 & 0x02) p.hasChar = true, p.character = r.U16();
    if (f1 & 0x04) p.hasMatrix = true, p.matrix = Matrix(r);
    if (f1 & 0x08) p.hasCxform = true, p.cxform = Cxform(r, true);
    if (f1 & 0x10) r.U16();  // ratio
    if (f1 & 0x20) p.hasName = true, p.name = r.String();
    if (f1 & 0x40) p.hasClip = true, p.clipDepth = r.U16();
    if (code == 70) {
        if (f2 & 0x01) Filters(r, p.filters);
        if (f2 & 0x02) p.blend = r.U8();
        if (f2 & 0x04) r.U8();  // cache as bitmap
        if (f2 & 0x20) p.visible = r.U8() != 0;
        if (f2 & 0x40) r.U32();  // opaque background
    }
    if (f1 & 0x80) {  // clip actions: reserved U16, all-event flags U32, records until a zero flag word (SWF 6+)
        r.U16();
        r.U32();
        for (;;) {
            const uint32_t flags = r.U32();
            if (!flags) break;
            uint32_t size = r.U32();
            if (flags & 0x20000) {  // KeyPress: a key code byte precedes the actions (counted in size)
                r.U8();
                if (size) --size;
            }
            p.clipActions.push_back({flags, r.Block(size)});
        }
    }
    return p;
}

SgfxText EditText(Reader& r) {
    SgfxText t;
    t.bounds = Rect(r);
    const uint8_t a = r.U8(), b = r.U8();
    const bool hasText = a & 0x80, hasColor = a & 0x04, hasMax = a & 0x02, hasFont = a & 0x01;
    t.wordWrap = a & 0x40, t.multiline = a & 0x20;
    const bool hasFontClass = b & 0x80, hasLayout = b & 0x20;
    t.html = b & 0x02;
    t.autoSize = b & 0x40;
    if (hasFont) t.font = r.U16();
    if (hasFontClass) r.String();
    if (hasFont || hasFontClass) t.height = r.U16();
    if (hasColor) t.rgba = Rgba(r);
    if (hasMax) r.U16();
    if (hasLayout) {
        t.align = r.U8();
        t.leftMargin = r.U16(), t.rightMargin = r.U16(), t.indent = r.U16(), t.leading = r.S16();
    }
    t.variable = r.String();
    if (hasText) t.text = r.String();
    return t;
}

const char* TagName(int code) {
    switch (code) {
        case 1: return "ShowFrame";
        case 2: case 22: case 32: case 83: return "DefineShape";
        case 12: return "DoAction";
        case 26: case 70: return "PlaceObject";
        case 28: return "RemoveObject2";
        case 37: return "DefineEditText";
        case 39: return "DefineSprite";
        case 43: return "FrameLabel";
        case 59: return "DoInitAction";
        case 1008: return "GFx_DefineSubImage";
        case 1009: return "GFx_DefineExternalImage2";
        default: return nullptr;
    }
}

// DefineFont2 (48) / DefineFont3 (75). Glyph SHAPE records are kept raw (SgfxGlyphShape decodes one on demand):
// the Font_<lang> movies hold ~7,850 glyphs per font.
SgfxFont Font(Reader& r, int code, size_t end) {
    SgfxFont f;
    const uint8_t flags = r.U8();
    const bool hasLayout = flags & 0x80, wideOffsets = flags & 0x08, wideCodes = flags & 0x04;
    f.italic = flags & 0x02, f.bold = flags & 0x01;
    r.U8();  // language
    f.name = r.Pascal();
    while (!f.name.empty() && f.name.back() == '\0') f.name.pop_back();
    f.emSize = code == 75 ? 20480.0f : 1024.0f;
    const uint16_t n = r.U16();
    const size_t tableStart = r.pos();
    std::vector<uint32_t> offsets(n + 1u);
    for (uint16_t i = 0; i <= n; ++i) offsets[i] = wideOffsets ? r.U32() : r.U16();  // last = code table offset
    for (uint16_t i = 0; i < n; ++i) {
        r.Seek(tableStart + offsets[i]);
        const size_t len = offsets[i + 1u] > offsets[i] ? offsets[i + 1u] - offsets[i] : 0;
        f.glyphs.push_back(r.Block(len));
    }
    r.Seek(tableStart + offsets[n]);
    for (uint16_t i = 0; i < n; ++i) {
        const uint16_t c = wideCodes ? r.U16() : r.U8();
        f.codes.push_back(c);
        f.index.emplace(c, i);
    }
    if (hasLayout && r.pos() < end) {
        f.ascent = r.U16(), f.descent = r.U16(), f.leading = r.S16();
        for (uint16_t i = 0; i < n; ++i) f.advances.push_back(r.S16());
        for (uint16_t i = 0; i < n; ++i) Rect(r);
        const uint16_t kerns = r.U16();
        for (uint16_t i = 0; i < kerns && r.pos() < end; ++i) {
            const uint16_t a = wideCodes ? r.U16() : r.U8(), b = wideCodes ? r.U16() : r.U8();
            f.kerning[uint32_t(a) << 16 | b] = r.S16();
        }
    }
    return f;
}

void Tags(Reader& r, size_t end, SgfxMovie& m, SgfxSprite& timeline, bool top) {
    timeline.frames.emplace_back();
    while (r.pos() < end) {
        const uint16_t cl = r.U16();
        const int code = cl >> 6;
        size_t len = cl & 0x3F;
        if (len == 0x3F) len = r.U32();
        const size_t start = r.pos(), next = start + len;
        if (next > end) throw std::runtime_error("sgfx: tag past end");
        const char* tn = TagName(code);
        ++m.tagCounts[tn ? tn : "tag" + std::to_string(code)];
        switch (code) {
            case 0: r.Seek(next); return;
            case 1: timeline.frames.emplace_back(); break;
            case 2: case 22: case 32: case 83: {
                const uint16_t id = r.U16();
                m.shapes[id] = Shape(r, code == 2 ? 1 : code == 22 ? 2 : code == 32 ? 3 : 4);
                break;
            }
            case 4: case 26: case 70: {
                if (code == 4) break;  // PlaceObject (v1): unused by GFx movies
                timeline.frames.back().ops.push_back(Place(r, code));
                break;
            }
            case 5: case 28: {
                SgfxPlace p;
                if (code == 5) r.U16();
                p.depth = r.U16();
                p.remove = true;
                timeline.frames.back().ops.push_back(p);
                break;
            }
            case 9: m.background = Rgb(r); break;
            case 12: timeline.frames.back().actions.push_back(r.Block(len)); break;
            case 37: {
                const uint16_t id = r.U16();
                m.texts[id] = EditText(r);
                break;
            }
            case 39: {
                const uint16_t id = r.U16();
                r.U16();  // frame count
                SgfxSprite sp;
                Tags(r, next, m, sp, false);
                if (!sp.frames.empty() && sp.frames.back().ops.empty() && sp.frames.back().actions.empty() &&
                    sp.frames.size() > 1)
                    sp.frames.pop_back();  // the empty frame after the last ShowFrame
                m.sprites[id] = std::move(sp);
                break;
            }
            case 43: timeline.labels[r.String()] = int(timeline.frames.size() - 1); break;
            case 48: case 75: {
                const uint16_t id = r.U16();
                m.fonts[id] = Font(r, code, next);
                break;
            }
            case 56: {
                const uint16_t n = r.U16();
                for (int i = 0; i < n; ++i) {
                    const uint16_t id = r.U16();
                    m.exports[r.String()] = id;
                }
                break;
            }
            case 57: case 71: {
                SgfxMovie::Import imp;
                imp.url = r.String();
                if (code == 71) r.U8(), r.U8();
                const uint16_t n = r.U16();
                for (int i = 0; i < n; ++i) {
                    const uint16_t id = r.U16();
                    imp.symbols[id] = r.String();
                }
                m.imports.push_back(std::move(imp));
                break;
            }
            case 59: {
                r.U16();  // sprite id
                m.initActions.push_back(r.Block(next - r.pos()));
                break;
            }
            case 78: {
                const uint16_t id = r.U16();
                m.scalingGrids[id] = Rect(r);
                break;
            }
            case 1008: {
                const uint16_t id = r.U16();
                SgfxSubImage s;
                s.image = r.U16();
                s.x0 = r.U16(), s.y0 = r.U16(), s.x1 = r.U16(), s.y1 = r.U16();
                m.subImages[id] = s;
                break;
            }
            case 1009: {
                const uint16_t id = r.U16();
                const uint16_t format = r.U16();
                r.U16();
                SgfxImage img;
                img.width = r.U16(), img.height = r.U16();
                // Format 0 records without a name are not images (e.g. 347x8 records); UI_menu2/result.sgfx has
                // format 0 records that do name their DDS file.
                if (format != 0 || r.pos() < next) {
                    img.name = r.Pascal();
                    img.file = r.Pascal();
                    m.images[id] = img;
                }
                break;
            }
            default: break;
        }
        r.Seek(next);
    }
    (void)top;
}

}  // namespace

// A glyph: SHAPE records (fill/line bit counts, then edges) whose fill style 1 is implied.
SgfxShape SgfxGlyphShape(const Bytes& records) {
    SgfxShape sh;
    sh.fills.resize(1);
    sh.fills[0].kind = SgfxFill::Kind::Solid;
    if (records.empty()) {
        sh.contours.resize(1);
        return sh;
    }
    Reader r(records.data(), records.size());
    const int fillBits = int(r.UB(4)), lineBits = int(r.UB(4));
    int fill0 = 0, fill1 = 0;
    float x = 0, y = 0;
    std::vector<SgfxEdge> edges;
    bool any = false;
    try {
        for (;;) {
            if (r.UB(1) == 0) {
                const uint32_t flags = r.UB(5);
                if (flags == 0) break;
                if (flags & 0x01) {
                    const int n = int(r.UB(5));
                    x = float(r.SB(n)), y = float(r.SB(n));
                }
                if (flags & 0x02) fill0 = int(r.UB(fillBits));
                if (flags & 0x04) fill1 = int(r.UB(fillBits));
                if (flags & 0x08) r.UB(lineBits);
                continue;
            }
            SgfxEdge e{x, y, 0, 0, x, y, false};
            if (r.UB(1)) {
                const int n = int(r.UB(4)) + 2;
                if (r.UB(1)) x += float(r.SB(n)), y += float(r.SB(n));
                else if (r.UB(1)) y += float(r.SB(n));
                else x += float(r.SB(n));
            } else {
                const int n = int(r.UB(4)) + 2;
                e.curved = true;
                e.cx = x + float(r.SB(n)), e.cy = y + float(r.SB(n));
                x = e.cx + float(r.SB(n)), y = e.cy + float(r.SB(n));
            }
            e.x1 = x, e.y1 = y;
            if (fill1) edges.push_back(e);
            if (fill0) {
                SgfxEdge rev = e;
                std::swap(rev.x0, rev.x1), std::swap(rev.y0, rev.y1);
                edges.push_back(rev);
            }
            if (!fill0 && !fill1) edges.push_back(e);  // glyphs often leave the implied style unset
            if (!any) sh.bounds = {std::min(e.x0, e.x1), std::min(e.y0, e.y1), std::max(e.x0, e.x1), std::max(e.y0, e.y1)}, any = true;
            sh.bounds.xmin = std::min({sh.bounds.xmin, e.x0, e.x1}), sh.bounds.xmax = std::max({sh.bounds.xmax, e.x0, e.x1});
            sh.bounds.ymin = std::min({sh.bounds.ymin, e.y0, e.y1}), sh.bounds.ymax = std::max({sh.bounds.ymax, e.y0, e.y1});
        }
    } catch (const std::exception&) {
        // a truncated glyph keeps the edges read so far
    }
    sh.contours.push_back(Chain(std::move(edges)));
    return sh;
}

SgfxMatrix SgfxMatrix::operator*(const SgfxMatrix& in) const {
    SgfxMatrix o;
    o.a = a * in.a + c * in.b;
    o.b = b * in.a + d * in.b;
    o.c = a * in.c + c * in.d;
    o.d = b * in.c + d * in.d;
    o.tx = a * in.tx + c * in.ty + tx;
    o.ty = b * in.tx + d * in.ty + ty;
    return o;
}

SgfxCxform SgfxCxform::operator*(const SgfxCxform& in) const {
    SgfxCxform o;
    for (int i = 0; i < 4; ++i) {
        o.mult[i] = mult[i] * in.mult[i];
        o.add[i] = add[i] * 1 + in.add[i] * mult[i];
    }
    return o;
}

SgfxMovie SgfxMovie::Parse(const Bytes& data, const std::string& name) {
    if (data.size() < 8) throw std::runtime_error("sgfx: too small: " + name);
    const std::string sig(data.begin(), data.begin() + 3);
    uint32_t length;
    std::memcpy(&length, data.data() + 4, 4);
    Bytes body;
    if (sig == "CFX" || sig == "CWS") {
        if (data.size() < 10) throw std::runtime_error("sgfx: bad header: " + name);
        size_t consumed = 0;
        body = Inflate(data.data() + 10, data.size() - 10, length - 8, consumed);  // skip the zlib header
    } else if (sig == "GFX" || sig == "FWS") {
        body.assign(data.begin() + 8, data.end());
    } else {
        throw std::runtime_error("sgfx: not a GFx movie: " + name);
    }
    SgfxMovie m;
    m.name = name;
    m.version = data[3];
    Reader r(body.data(), body.size());
    m.stage = Rect(r);
    const uint16_t rate = r.U16();
    m.frameRate = (rate >> 8) + (rate & 0xFF) / 256.0f;
    r.U16();  // frame count
    Tags(r, body.size(), m, m.root, true);
    return m;
}

}  // namespace hw
