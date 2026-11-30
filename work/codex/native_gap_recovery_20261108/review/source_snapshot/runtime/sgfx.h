// Scaleform GFx movies (.sgfx): our own parser for the original UI files. They are SWF (Flash 10, ActionScript 2)
// with GFx extension tags (external DDS images, sub-images of texture atlases). No Scaleform code is used.
// Format notes: docs/UI_REBUILD.md "GFx movies".
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "bres.h"

namespace hw {

struct SgfxMatrix {  // x' = a*x + c*y + tx ; y' = b*x + d*y + ty (twips)
    float a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
    SgfxMatrix operator*(const SgfxMatrix& inner) const;  // this applied after inner
};

struct SgfxCxform {  // colour transform: channel * mult + add (add in 0..255)
    float mult[4] = {1, 1, 1, 1}, add[4] = {0, 0, 0, 0};  // r g b a
    SgfxCxform operator*(const SgfxCxform& inner) const;
};

struct SgfxRect {
    float xmin = 0, ymin = 0, xmax = 0, ymax = 0;  // twips
};

struct SgfxFill {
    enum class Kind { None, Solid, LinearGradient, RadialGradient, Bitmap } kind = Kind::None;
    uint32_t rgba = 0;        // Solid: 0xAARRGGBB
    uint16_t bitmap = 0;      // Bitmap: character id (sub-image or image)
    bool smooth = true, clipped = true;
    SgfxMatrix matrix;        // Bitmap / gradient space -> shape space
    std::vector<std::pair<float, uint32_t>> stops;  // gradient ratio 0..1, 0xAARRGGBB
};

struct SgfxEdge {
    float x0, y0, cx, cy, x1, y1;  // twips; cx/cy used when curved
    bool curved = false;
};

struct SgfxShape {
    SgfxRect bounds;
    std::vector<SgfxFill> fills;
    // One list of closed contours per fill (index into fills), already oriented and chained.
    std::vector<std::vector<std::vector<SgfxEdge>>> contours;
};

struct SgfxFilter {  // PlaceObject3 filter (all eight SWF filter types); blur sizes and distances in pixels
    enum class Kind { DropShadow, Glow, Blur, Bevel, GradientGlow, GradientBevel, Convolution, ColorMatrix };
    Kind kind = Kind::DropShadow;
    uint32_t rgba = 0xFF000000;       // 0xAARRGGBB: shadow / glow colour (bevel: the shadow colour)
    uint32_t highlight = 0xFFFFFFFF;  // bevel highlight colour
    float blurX = 0, blurY = 0, angle = 0, distance = 0, strength = 1;
    bool inner = false, knockout = false, onTop = false;
    int passes = 1;
    std::vector<uint32_t> colors;   // gradient glow / bevel: colours and ratios (0..255)
    std::vector<uint8_t> ratios;
    std::vector<float> matrix;      // colour matrix: 20 values (rows R G B A, offsets 0..255); convolution kernel
    int matrixX = 0, matrixY = 0;   // convolution kernel size
    float divisor = 1, bias = 0;    // convolution
    uint32_t defaultColor = 0;      // convolution edge colour
    bool clamp = true, preserveAlpha = true;
};

struct SgfxPlace {
    int depth = 0;
    bool remove = false, move = false;
    bool hasChar = false, hasMatrix = false, hasCxform = false, hasName = false, hasClip = false;
    uint16_t character = 0;
    SgfxMatrix matrix;
    SgfxCxform cxform;
    std::string name;
    int clipDepth = 0;
    int blend = 0;
    bool visible = true;
    std::vector<SgfxFilter> filters;
    // PlaceObject2/3 clip actions: (event flags, action bytes). Flags (SWF 6+): Load 0x1, EnterFrame 0x2,
    // Unload 0x4, ..., Initialize 0x200, Construct 0x40000. AS2 component parameters arrive as construct/initialize.
    std::vector<std::pair<uint32_t, Bytes>> clipActions;
};

struct SgfxFrame {
    std::vector<SgfxPlace> ops;
    std::vector<Bytes> actions;  // DoAction bytecode, in order
};

struct SgfxSprite {
    std::vector<SgfxFrame> frames;
    std::map<std::string, int> labels;  // frame label -> frame index
};

struct SgfxText {
    SgfxRect bounds;
    std::string text;      // initial text (HTML when html)
    std::string variable;
    uint32_t rgba = 0xFF000000;
    float height = 240;    // font height, twips
    int align = 0;         // 0 left, 1 right, 2 centre, 3 justify
    bool html = false, wordWrap = false, multiline = false;
    bool autoSize = false;  // DefineEditText AutoSize: the box fits its text, anchored by align
    uint16_t font = 0;
    float leftMargin = 0, rightMargin = 0, indent = 0, leading = 0;  // twips (EditText layout)
};

// DefineFont2/3: glyph outlines (decoded on demand by SgfxGlyphShape), code table and layout metrics. Units are font
// units: DefineFont3 uses a 1024 EM in twips (emSize 20480), DefineFont2 a 1024 EM (emSize 1024).
struct SgfxFont {
    std::string name;
    bool bold = false, italic = false;
    float emSize = 20480;
    float ascent = 0, descent = 0, leading = 0;
    std::vector<Bytes> glyphs;        // SHAPE records per glyph
    std::vector<uint16_t> codes;      // UCS-2 per glyph
    std::vector<float> advances;      // per glyph
    std::map<uint16_t, int> index;    // code -> glyph
    std::map<uint32_t, float> kerning;  // (left << 16 | right) -> adjustment
};
// The outline of one glyph as a single-fill shape (contours in font units).
struct SgfxShape;
SgfxShape SgfxGlyphShape(const Bytes& records);

// PlaceObject3 filter use across every movie parsed: SWF filter id (0 drop shadow, 1 blur, 2 glow, 3 bevel,
// 4 gradient glow, 5 convolution, 6 colour matrix, 7 gradient bevel) -> count; 100 = inner shadow / glow.
inline std::map<int, size_t> g_sgfxFilterUse;

struct SgfxImage {        // GFx DefineExternalImage2: a DDS file inside the movie's archive
    std::string name, file;
    int width = 0, height = 0;
};

struct SgfxSubImage {     // GFx DefineSubImage: pixel rectangle of an external image
    uint16_t image = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

class SgfxMovie {
public:
    // Parses a .sgfx (CFX/GFX/CWS/FWS). Throws std::runtime_error on malformed data.
    static SgfxMovie Parse(const Bytes& data, const std::string& name);

    std::string name;
    int version = 0;
    SgfxRect stage;
    float frameRate = 30;
    uint32_t background = 0xFFFFFFFF;
    SgfxSprite root;
    std::map<uint16_t, SgfxShape> shapes;
    std::map<uint16_t, SgfxSprite> sprites;
    std::map<uint16_t, SgfxText> texts;
    std::map<uint16_t, SgfxImage> images;
    std::map<uint16_t, SgfxSubImage> subImages;
    std::map<uint16_t, SgfxRect> scalingGrids;
    // Import slots that name a character already copied under another id (sgfx_link.cpp): slot -> canonical id.
    // Instances are created under the canonical id, so class bindings (registerClass) follow.
    std::map<uint16_t, uint16_t> aliases;
    std::map<uint16_t, SgfxFont> fonts;
    std::map<std::string, uint16_t> exports;
    struct Import {
        std::string url;
        std::map<uint16_t, std::string> symbols;  // local id -> exported name in url
    };
    std::vector<Import> imports;
    std::vector<Bytes> initActions;              // DoInitAction bytecode (class definitions)
    // Per initActions block: the export names its Object.registerClass calls refer to (an imported movie's own
    // names mapped to host ids, sgfx_link.h). Empty or missing = this movie's `exports`.
    std::vector<std::map<std::string, uint16_t>> initExports;
    std::map<std::string, size_t> tagCounts;     // census, for diagnostics
};

}  // namespace hw
