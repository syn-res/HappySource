// Direct2D drawing of GFx movies (sgfx.h): display lists evaluated per timeline frame, shapes as path geometries
// with solid / gradient / atlas-bitmap fills, clip layers, and edit text through DirectWrite.
// Also: original fonts (DefineFont3), colour transforms on bitmaps, all eight SWF filters (drop shadow, glow, blur,
// bevel, gradient glow, gradient bevel, convolution, colour matrix; inner / knockout / full variants) and the add
// blend mode (Direct2D effects), backdrop blends, nine-slice grids (vector outlines and bitmap fills), imported
// symbols (sgfx_link.h). The 1.70 movies place only drop shadows (--sgfx-check); the others are checked on a
// synthetic movie (test_ui_all_swf_filters_and_blends).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <regex>
#include <stdexcept>

#include "sgfx.h"
#include "strings.h"
#include "ui.h"

#include <d2d1effects.h>

namespace hw {
namespace {

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string(what) + " failed");
}

D2D1_MATRIX_3X2_F ToD2D(const SgfxMatrix& m) { return D2D1::Matrix3x2F(m.a, m.b, m.c, m.d, m.tx, m.ty); }

D2D1_COLOR_F Color(uint32_t argb, const SgfxCxform& cx) {
    const float c[4] = {float((argb >> 16) & 0xFF), float((argb >> 8) & 0xFF), float(argb & 0xFF), float(argb >> 24)};
    float o[4];
    for (int i = 0; i < 4; ++i) o[i] = std::clamp((c[i] * cx.mult[i] + cx.add[i]) / 255.0f, 0.0f, 1.0f);
    return D2D1::ColorF(o[0], o[1], o[2], o[3]);
}

struct Entry {
    uint16_t character = 0;
    SgfxMatrix matrix;
    SgfxCxform cxform;
    std::string name;
    int clipDepth = 0;
    bool visible = true;
};

// Display list of a timeline at frame (0-based): replays the place/remove ops of frames 0..frame.
std::map<int, Entry> DisplayList(const SgfxSprite& s, int frame) {
    std::map<int, Entry> list;
    for (int f = 0; f <= frame && f < int(s.frames.size()); ++f)
        for (const SgfxPlace& p : s.frames[f].ops) {
            if (p.remove) {
                list.erase(p.depth);
                continue;
            }
            auto it = list.find(p.depth);
            if (!p.move || it == list.end()) {
                if (!p.hasChar) continue;
                Entry e;
                e.character = p.character;
                if (p.hasMatrix) e.matrix = p.matrix;
                if (p.hasCxform) e.cxform = p.cxform;
                if (p.hasName) e.name = p.name;
                if (p.hasClip) e.clipDepth = p.clipDepth;
                e.visible = p.visible;
                list[p.depth] = e;
                continue;
            }
            Entry& e = it->second;
            if (p.hasChar) e.character = p.character;
            if (p.hasMatrix) e.matrix = p.matrix;
            if (p.hasCxform) e.cxform = p.cxform;
            if (p.hasName) e.name = p.name;
            if (p.hasClip) e.clipDepth = p.clipDepth;
        }
    return list;
}

// <img src='name' width='w' height='h' vspace='v'> in translated text: a key glyph drawn inline (DirectWrite inline
// object). Sizes are movie pixels; the text layout works in twips.
struct ImgTag {
    std::string src;
    float width = 0, height = 0, vspace = 0;
    float hspace = 8;  // Flash default: 8 px of space on each side of an inline image
};

std::wstring ExtractImgs(const std::wstring& text, std::vector<ImgTag>& out) {
    static const std::wregex tag(LR"(<img\s+([^>]*)>)", std::regex::icase);
    static const std::wregex attr(LR"((\w+)\s*=\s*['"]([^'"]*)['"])");
    std::wstring result;
    auto begin = std::wsregex_iterator(text.begin(), text.end(), tag);
    size_t last = 0;
    for (auto it = begin; it != std::wsregex_iterator(); ++it) {
        result += text.substr(last, size_t(it->position()) - last);
        last = size_t(it->position() + it->length());
        ImgTag t;
        const std::wstring attrs = (*it)[1].str();
        for (auto a = std::wsregex_iterator(attrs.begin(), attrs.end(), attr); a != std::wsregex_iterator(); ++a) {
            const std::wstring k = (*a)[1].str(), v = (*a)[2].str();
            if (k == L"src")
                for (wchar_t ch : v) t.src += char(ch & 0x7F);
            else if (k == L"width") t.width = float(_wtof(v.c_str()));
            else if (k == L"height") t.height = float(_wtof(v.c_str()));
            else if (k == L"vspace") t.vspace = float(_wtof(v.c_str()));
            else if (k == L"hspace") t.hspace = float(_wtof(v.c_str()));
        }
        out.push_back(t);
        result += L'\xFFFC';
    }
    result += text.substr(last);
    return result;
}

class GlyphInline : public IDWriteInlineObject {
public:
    GlyphInline(ID2D1RenderTarget* rt, ID2D1Bitmap* bmp, float w, float h, float baseline, float opacity)
        : rt_(rt), bmp_(bmp), w_(w), h_(h), baseline_(baseline), opacity_(opacity) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteInlineObject)) {
            *out = static_cast<IDWriteInlineObject*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --ref_;
        if (!r) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Draw(void*, IDWriteTextRenderer*, FLOAT x, FLOAT y, BOOL, BOOL, IUnknown*) override {
        if (bmp_) rt_->DrawBitmap(bmp_, D2D1::RectF(x, y, x + w_, y + h_), opacity_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* m) override {
        m->width = w_, m->height = h_, m->baseline = baseline_, m->supportsSideways = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* o) override {
        *o = {};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before, DWRITE_BREAK_CONDITION* after) override {
        *before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

private:
    ULONG ref_ = 1;
    ID2D1RenderTarget* rt_;
    ID2D1Bitmap* bmp_;
    float w_, h_, baseline_, opacity_;
};

// SWF edit-text HTML to the runtime's markup: keep <font color/size> (sizes in pixels -> twips), drop the rest.
std::wstring HtmlToMarkup(const std::string& html, float& sizeOut) {
    std::string s = html;
    std::smatch m;
    if (std::regex_search(s, m, std::regex(R"(size=\"(\d+)\")"))) sizeOut = std::stof(m[1]) * 20;
    s = std::regex_replace(s, std::regex(R"(<(/?)(p|br|b|i|u|textformat|li)[^>]*>)"), "");
    s = std::regex_replace(s, std::regex(R"( (face|size|letterSpacing|kerning)=\"[^\"]*\")"), "");
    s = std::regex_replace(s, std::regex("&lt;"), "<");
    s = std::regex_replace(s, std::regex("&gt;"), ">");
    s = std::regex_replace(s, std::regex("&amp;"), "&");
    std::wstring w;
    for (unsigned char ch : s) w += wchar_t(ch);  // movie strings are ASCII / Latin-1 placeholders
    return w;
}

}  // namespace

const std::vector<ComPtr<ID2D1PathGeometry>>& Ui::MovieGeometry(const SgfxMovie& movie, uint16_t id,
                                                                const SgfxShape& shape) {
    auto& geoms = movieCache_[&movie].geometry[id];
    if (geoms.empty()) geoms = BuildGeometry(shape);
    return geoms;
}

std::vector<ComPtr<ID2D1PathGeometry>> Ui::BuildGeometry(const SgfxShape& shape) {
    std::vector<ComPtr<ID2D1PathGeometry>> geoms;
    {
        for (const auto& contours : shape.contours) {
            ComPtr<ID2D1PathGeometry> g;
            Check(d2d_->CreatePathGeometry(&g), "CreatePathGeometry");
            ComPtr<ID2D1GeometrySink> sink;
            Check(g->Open(&sink), "Open");
            sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
            for (const auto& c : contours) {
                if (c.empty()) continue;
                sink->BeginFigure(D2D1::Point2F(c[0].x0, c[0].y0), D2D1_FIGURE_BEGIN_FILLED);
                for (const auto& e : c) {
                    if (e.curved)
                        sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(e.cx, e.cy), D2D1::Point2F(e.x1, e.y1)));
                    else
                        sink->AddLine(D2D1::Point2F(e.x1, e.y1));
                }
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            }
            sink->Close();
            geoms.push_back(g);
        }
    }
    return geoms;
}

void Ui::MovieShape(const SgfxMovie& movie, uint16_t id, const SgfxShape& shape, const D2D1_MATRIX_3X2_F& world,
                    const SgfxCxform& cx, const std::map<std::string, DdsImage>& atlases,
                    const std::vector<ComPtr<ID2D1PathGeometry>>* geomOverride) {
    const auto& geoms = geomOverride ? *geomOverride : MovieGeometry(movie, id, shape);
    rt_->SetTransform(world);
    for (size_t f = 0; f < shape.fills.size() && f < geoms.size(); ++f) {
        if (shape.contours[f].empty()) continue;
        const SgfxFill& fill = shape.fills[f];
        ComPtr<ID2D1Brush> brush;
        if (fill.kind == SgfxFill::Kind::Solid) {
            ComPtr<ID2D1SolidColorBrush> b;
            rt_->CreateSolidColorBrush(Color(fill.rgba, cx), &b);
            brush = b;
        } else if (fill.kind == SgfxFill::Kind::Bitmap) {
            static const bool kTints = !std::getenv("HW_NO_CXFORM");  // env: untinted bitmaps (comparison runs)
            const bool tint = kTints && (std::fabs(cx.mult[0] - 1) > 0.004f || std::fabs(cx.mult[1] - 1) > 0.004f ||
                                         std::fabs(cx.mult[2] - 1) > 0.004f || cx.add[0] != 0 || cx.add[1] != 0 ||
                                         cx.add[2] != 0);
            if (tint) ++tintedBitmaps_;
            ID2D1Bitmap* bmp = tint ? MovieBitmapTinted(movie, fill.bitmap, atlases, cx) : MovieBitmap(movie, fill.bitmap, atlases);
            if (!bmp) continue;
            ComPtr<ID2D1BitmapBrush> b;
            const auto mode = fill.clipped ? D2D1_EXTEND_MODE_CLAMP : D2D1_EXTEND_MODE_WRAP;
            const D2D1_SIZE_F px = MovieBitmapScale(movie, fill.bitmap, atlases);
            rt_->CreateBitmapBrush(bmp,
                                   D2D1::BitmapBrushProperties(mode, mode,
                                                               fill.smooth ? D2D1_BITMAP_INTERPOLATION_MODE_LINEAR
                                                                           : D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR),
                                   D2D1::BrushProperties(std::clamp(cx.mult[3], 0.0f, 1.0f),
                                                         D2D1::Matrix3x2F::Scale(px.width, px.height) * ToD2D(fill.matrix)),
                                   &b);
            brush = b;
        } else if (fill.kind == SgfxFill::Kind::LinearGradient || fill.kind == SgfxFill::Kind::RadialGradient) {
            std::vector<D2D1_GRADIENT_STOP> stops;
            for (const auto& [ratio, rgba] : fill.stops) stops.push_back({ratio, Color(rgba, cx)});
            if (stops.empty()) continue;
            ComPtr<ID2D1GradientStopCollection> coll;
            rt_->CreateGradientStopCollection(stops.data(), UINT32(stops.size()), &coll);
            // SWF gradients live in a square of +-16384 twips, placed by the fill matrix.
            if (fill.kind == SgfxFill::Kind::LinearGradient) {
                ComPtr<ID2D1LinearGradientBrush> b;
                rt_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(-16384, 0), D2D1::Point2F(16384, 0)),
                    D2D1::BrushProperties(1, ToD2D(fill.matrix)), coll.Get(), &b);
                brush = b;
            } else {
                ComPtr<ID2D1RadialGradientBrush> b;
                rt_->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 0), 16384, 16384),
                    D2D1::BrushProperties(1, ToD2D(fill.matrix)), coll.Get(), &b);
                brush = b;
            }
        }
        if (brush) rt_->FillGeometry(geoms[f].Get(), brush.Get());
    }
}

// A (sub-)image under a colour transform with RGB terms: Flash applies channel * mult + add before compositing.
// The tinted copy is computed on the CPU from the premultiplied pixels (add scaled by alpha) and cached per
// quantized transform; alpha stays with the brush opacity.
ID2D1Bitmap* Ui::MovieBitmapTinted(const SgfxMovie& movie, uint16_t id, const std::map<std::string, DdsImage>& atlases,
                                   const SgfxCxform& cx) {
    auto& cache = movieCache_[&movie];
    char key[96];
    std::snprintf(key, sizeof(key), "%u:%d:%d:%d:%d:%d:%d", id, int(std::lround(cx.mult[0] * 128)),
                  int(std::lround(cx.mult[1] * 128)), int(std::lround(cx.mult[2] * 128)), int(std::lround(cx.add[0])),
                  int(std::lround(cx.add[1])), int(std::lround(cx.add[2])));
    if (auto it = cache.tinted.find(key); it != cache.tinted.end()) return it->second.Get();
    if (cache.tinted.size() > 1024) cache.tinted.clear();  // animated tints: keep the cache bounded
    ID2D1Bitmap* base = MovieBitmap(movie, id, atlases);
    if (!base) return nullptr;
    const auto& px = cache.pixels[id];
    const auto size = base->GetPixelSize();
    std::vector<uint8_t> out(px.size());
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        const float a = px[i + 3] / 255.0f;
        for (int c = 0; c < 3; ++c) {  // BGRA bytes; cxform channels are RGB
            const int ch = 2 - c;
            out[i + size_t(c)] = uint8_t(std::clamp(px[i + size_t(c)] * cx.mult[ch] + cx.add[ch] * a, 0.0f, float(px[i + 3])));
        }
        out[i + 3] = px[i + 3];
    }
    ComPtr<ID2D1Bitmap> bmp;
    auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    Check(rt_->CreateBitmap(size, out.data(), size.width * 4, &props, &bmp), "CreateBitmap");
    return (cache.tinted[key] = bmp).Get();
}

// A DefineExternalImage2 image can be stored at another size than the movie declares (UI_menu_bg: 2048x1024 DDS
// for smaller declared images); bitmap fill matrices are in declared pixels, so the brush is scaled by this ratio.
D2D1_SIZE_F Ui::MovieBitmapScale(const SgfxMovie& movie, uint16_t id, const std::map<std::string, DdsImage>& atlases) const {
    uint16_t image = id;
    if (auto s = movie.subImages.find(id); s != movie.subImages.end()) image = s->second.image;
    auto im = movie.images.find(image);
    if (im == movie.images.end()) return {1, 1};
    auto atlas = atlases.find(im->second.file);
    if (atlas == atlases.end() || !im->second.width || !im->second.height) return {1, 1};
    return {float(im->second.width) / float(atlas->second.width), float(im->second.height) / float(atlas->second.height)};
}

ID2D1Bitmap* Ui::MovieBitmap(const SgfxMovie& movie, uint16_t id, const std::map<std::string, DdsImage>& atlases) {
    auto& cache = movieCache_[&movie];
    if (auto it = cache.bitmaps.find(id); it != cache.bitmaps.end()) return it->second.Get();
    const SgfxImage* img = nullptr;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (auto s = movie.subImages.find(id); s != movie.subImages.end()) {
        auto im = movie.images.find(s->second.image);
        if (im == movie.images.end()) return nullptr;
        img = &im->second;
        x0 = s->second.x0, y0 = s->second.y0, x1 = s->second.x1, y1 = s->second.y1;
    } else if (auto im = movie.images.find(id); im != movie.images.end()) {
        img = &im->second;
    }
    if (!img) return nullptr;
    auto atlas = atlases.find(img->file);
    if (atlas == atlases.end()) return nullptr;
    const DdsImage& a = atlas->second;
    if (x1 <= x0 || y1 <= y0) x0 = y0 = 0, x1 = int(a.width), y1 = int(a.height);
    // The atlas may be stored at a different size than the movie's target size: scale the rectangle.
    const float sx = img->width ? float(a.width) / img->width : 1, sy = img->height ? float(a.height) / img->height : 1;
    const int px0 = std::clamp(int(x0 * sx), 0, int(a.width)), px1 = std::clamp(int(x1 * sx), 0, int(a.width));
    const int py0 = std::clamp(int(y0 * sy), 0, int(a.height)), py1 = std::clamp(int(y1 * sy), 0, int(a.height));
    if (px1 <= px0 || py1 <= py0) return nullptr;
    std::vector<uint8_t> crop(size_t(px1 - px0) * (py1 - py0) * 4);
    for (int y = py0; y < py1; ++y)
        std::memcpy(&crop[size_t(y - py0) * (px1 - px0) * 4], &a.pixels[(size_t(y) * a.width + px0) * 4], size_t(px1 - px0) * 4);
    ComPtr<ID2D1Bitmap> bmp;
    auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    Check(rt_->CreateBitmap(D2D1::SizeU(px1 - px0, py1 - py0), crop.data(), (px1 - px0) * 4, &props, &bmp), "CreateBitmap");
    cache.pixels[id] = std::move(crop);  // for colour-transformed copies
    return (cache.bitmaps[id] = bmp).Get();
}

namespace {

// Text as shown: translated ($KEY / #KEY), [action] tokens expanded, <img> tags taken out, markup runs, and the
// original font if one resolves. Shared by drawing and by TextField.textWidth (MeasureText).
struct PreparedText {
    std::wstring plain;
    std::vector<TextRun> runs;
    std::vector<ImgTag> imgs;
    const SgfxFont* font = nullptr;
    float size = 0;
};

PreparedText PrepareText(const SgfxText& t, const Ui::MovieState& state, const std::string& path,
                         const std::wstring* runtimeText, const SgfxMovie* movie) {
    PreparedText p;
    const auto& vars = state.text;
    std::wstring text;
    float size = t.height;
    auto v = vars.find(path);
    std::string face;  // <font face="$CommicRaggae">: the run's font, an exported (imported) font symbol
    if (t.html) {
        std::smatch fm;
        if (std::regex_search(t.text, fm, std::regex(R"(face=\"([^\"]+)\")"))) face = fm[1];
    }
    if (runtimeText) text = *runtimeText;
    else if (v != vars.end()) text = v->second;
    else if (!t.variable.empty() && vars.count(t.variable)) text = vars.at(t.variable);
    else text = t.html ? HtmlToMarkup(t.text, size) : std::wstring(t.text.begin(), t.text.end());
    if (t.html && runtimeText) {  // a script-set text keeps the field's own HTML size (HtmlToMarkup of the initial text)
        float s = size;
        HtmlToMarkup(t.text, s);
        size = s;
    }
    // The original font: face export or the field's font id -> font record -> full glyph set by name (Font_<lang>).
    const SgfxFont* font = nullptr;
    if (movie) {
        if (!face.empty())
            if (auto e = movie->exports.find(face); e != movie->exports.end())
                if (auto fo = movie->fonts.find(e->second); fo != movie->fonts.end()) font = &fo->second;
        if (!font)
            if (auto fo = movie->fonts.find(t.font); fo != movie->fonts.end()) font = &fo->second;
        if (font && state.fontLibrary)
            if (auto lib = state.fontLibrary->find(font->name); lib != state.fontLibrary->end()) font = lib->second;
        if (font && font->glyphs.empty()) font = nullptr;
    }
    // Scaleform translation: a field whose text is "$KEY" shows the localized string KEY (the game's
    // Dict_<lang> tables, e.g. $TXMMA00001 -> "Main Menu").
    // The key may sit inside HTML markup (<font ...>$KEY</font>), so every $KEY token is translated.
    // "#KEY" is the same lookup; those strings carry <img src='button_*'> key glyphs (key help, TXCKH*).
    if (state.strings) {
        std::wstring out;
        for (size_t i = 0; i < text.size();) {
            if ((text[i] == L'$' || text[i] == L'#') && i + 1 < text.size() && iswalnum(text[i + 1])) {
                size_t j = i + 1;
                std::string key;
                while (j < text.size() && (iswalnum(text[j]) || text[j] == L'_')) key += char(text[j++]);
                if (std::wstring native; state.translate && state.translate(key, native)) {
                    out += native;
                    i = j;
                    continue;
                }
                if (const std::wstring* localized = state.strings->Find(key)) {
                    std::wstring s = *localized;
                    // "#KEY,arg1,arg2...": the rest of the field are arguments for %1%, %2%... (Item_Equipment
                    // maxLvText: "#TXMIR00030," + level -> "(MAX %1%)" with the level).
                    if (text[i] == L'#' && j < text.size() && text[j] == L',') {
                        std::vector<std::wstring> args;
                        for (size_t k = j + 1;;) {
                            const size_t c = text.find(L',', k);
                            args.push_back(text.substr(k, c == std::wstring::npos ? std::wstring::npos : c - k));
                            if (c == std::wstring::npos) break;
                            k = c + 1;
                        }
                        for (size_t n = 0; n < args.size(); ++n) {
                            const std::wstring tag = L"%" + std::to_wstring(n + 1) + L"%";
                            for (size_t at; (at = s.find(tag)) != std::wstring::npos;) s.replace(at, tag.size(), args[n]);
                        }
                        j = text.size();
                    }
                    out += s;
                    i = j;
                    continue;
                }
            }
            out += text[i++];
        }
        text = out;
    }
    if (state.expand) text = state.expand(text);  // [mapMenu] -> [ M ] (PC key names)
    if (text.find(L"<img") != std::wstring::npos || text.find(L"<IMG") != std::wstring::npos) text = ExtractImgs(text, p.imgs);
    if (text.empty()) return p;
    p.runs = ParseMarkup(text);
    for (const auto& r : p.runs) p.plain += r.text;
    p.font = font;
    p.size = size;
    return p;
}

}  // namespace

bool Ui::MeasureText(const SgfxMovie& movie, const SgfxText& t, const std::wstring* runtimeText, const MovieState& state,
                     float& width, float& height) {
    const PreparedText p = PrepareText(t, state, "", runtimeText, &movie);
    width = height = 0;
    if (p.plain.empty()) return true;
    if (!p.font) return false;
    const SgfxFont& f = *p.font;
    const float s = p.size / f.emSize;
    float x = 0, lineH = ((f.ascent > 0 ? f.ascent : f.emSize * 0.8f) + (f.descent > 0 ? f.descent : f.emSize * 0.2f)) * s;
    int lines = 1;
    size_t img = 0;
    for (wchar_t ch : p.plain) {
        if (ch == L'\n' || ch == L'\r') {
            ++lines, x = 0;
            continue;
        }
        if (ch == L'\xFFFC' && img < p.imgs.size()) {
            x += p.imgs[img++].width * 20;  // textWidth counts the image, not its hspace (matches the clone layout)
        } else if (auto g = f.index.find(uint16_t(ch)); g != f.index.end() && size_t(g->second) < f.advances.size()) {
            x += f.advances[size_t(g->second)] * s;
        }
        width = std::max(width, x);
    }
    width /= 20, height = (lines * lineH + (lines - 1) * t.leading) / 20;  // twips -> pixels
    return true;
}

void Ui::MovieText(const SgfxText& t, const D2D1_MATRIX_3X2_F& world, const SgfxCxform& cx, const MovieState& state,
                   const std::string& path, const std::wstring* runtimeText, const SgfxMovie* movie) {
    PreparedText p = PrepareText(t, state, path, runtimeText, movie);
    if (p.plain.empty()) return;
    const std::vector<TextRun>& runs = p.runs;
    const std::wstring& plain = p.plain;
    const std::vector<ImgTag>& imgs = p.imgs;
    const SgfxFont* font = p.font;
    const float size = p.size;
    if (font) {
        std::vector<InlineGlyph> inl;
        for (const ImgTag& tag : imgs) {
            SgfxRect gb;
            ID2D1Bitmap* bmp = Glyph(tag.src, state, gb);
            float gw = tag.width * 20, gh = tag.height * 20;  // movie pixels -> twips
            if (bmp && (gw <= 0 || gh <= 0)) gw = gb.xmax - gb.xmin, gh = gb.ymax - gb.ymin;
            if (gw <= 0 || gh <= 0) gw = gh = size;
            inl.push_back({bmp, gw, gh, gh + tag.vspace * 20, tag.hspace * 20});
        }
        GlyphText(*font, t, plain, runs, inl, size, world, cx);
        return;
    }
    ComPtr<IDWriteTextFormat> format;
    Check(dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                    DWRITE_FONT_STRETCH_NORMAL, std::max(20.0f, size * 0.85f), L"", &format),
          "CreateTextFormat");
    format->SetTextAlignment(t.align == 1 ? DWRITE_TEXT_ALIGNMENT_TRAILING
                             : t.align == 2 ? DWRITE_TEXT_ALIGNMENT_CENTER
                                            : DWRITE_TEXT_ALIGNMENT_LEADING);
    format->SetWordWrapping(t.wordWrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    const float w = t.bounds.xmax - t.bounds.xmin, h = t.bounds.ymax - t.bounds.ymin;
    ComPtr<IDWriteTextLayout> layout;
    Check(dwrite_->CreateTextLayout(plain.c_str(), UINT32(plain.size()), format.Get(), std::max(w, 1.0f),
                                    std::max(h, 1.0f), &layout),
          "CreateTextLayout");
    std::vector<ComPtr<ID2D1SolidColorBrush>> keep;
    UINT32 pos = 0;
    for (const auto& r : runs) {
        if (r.color) {
            ComPtr<ID2D1SolidColorBrush> b;
            rt_->CreateSolidColorBrush(Color(0xFF000000u | r.color, cx), &b);
            layout->SetDrawingEffect(b.Get(), DWRITE_TEXT_RANGE{pos, UINT32(r.text.size())});
            keep.push_back(b);
        }
        pos += UINT32(r.text.size());
    }
    // Key glyphs: each U+FFFC from ExtractImgs becomes an inline bitmap of the named library symbol.
    std::vector<ComPtr<GlyphInline>> inlines;
    for (size_t i = 0, k = 0; i < plain.size() && k < imgs.size(); ++i) {
        if (plain[i] != L'\xFFFC') continue;
        const ImgTag& tag = imgs[k++];
        SgfxRect gb;
        ID2D1Bitmap* bmp = Glyph(tag.src, state, gb);
        float gw = tag.width * 20, gh = tag.height * 20;  // movie pixels -> twips
        if (bmp && (gw <= 0 || gh <= 0)) gw = gb.xmax - gb.xmin, gh = gb.ymax - gb.ymin;
        if (gw <= 0 || gh <= 0) gw = gh = size;
        // vspace shifts the image against the baseline (negative: the image hangs below it)
        ComPtr<GlyphInline> obj;
        obj.Attach(new GlyphInline(rt_.Get(), bmp, gw, gh, gh + tag.vspace * 20, Color(0xFFFFFFFF, cx).a));
        layout->SetInlineObject(obj.Get(), DWRITE_TEXT_RANGE{UINT32(i), 1});
        inlines.push_back(obj);
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    rt_->CreateSolidColorBrush(Color(t.rgba, cx), &brush);
    rt_->SetTransform(world);
    rt_->DrawTextLayout(D2D1::Point2F(t.bounds.xmin + 40, t.bounds.ymin + 40), layout.Get(), brush.Get());
}

ID2D1PathGeometry* Ui::GlyphGeometry(const SgfxFont& font, int glyph) {
    auto key = std::make_pair(&font, glyph);
    if (auto it = glyphGeometry_.find(key); it != glyphGeometry_.end()) return it->second.Get();
    const SgfxShape sh = SgfxGlyphShape(font.glyphs[size_t(glyph)]);
    ComPtr<ID2D1PathGeometry> g;
    Check(d2d_->CreatePathGeometry(&g), "CreatePathGeometry");
    ComPtr<ID2D1GeometrySink> sink;
    Check(g->Open(&sink), "Open");
    sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
    for (const auto& c : sh.contours.empty() ? std::vector<std::vector<SgfxEdge>>{} : sh.contours[0]) {
        if (c.empty()) continue;
        sink->BeginFigure(D2D1::Point2F(c[0].x0, c[0].y0), D2D1_FIGURE_BEGIN_FILLED);
        for (const auto& e : c) {
            if (e.curved) sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(e.cx, e.cy), D2D1::Point2F(e.x1, e.y1)));
            else sink->AddLine(D2D1::Point2F(e.x1, e.y1));
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    }
    sink->Close();
    return (glyphGeometry_[key] = g).Get();
}

// Text in an original font. Flash edit-text layout: 2 px gutter, margins and indent, line height = ascent + descent +
// the field's leading, word wrap at spaces when the field wraps, left/right/centre alignment, kerning pairs.
void Ui::GlyphText(const SgfxFont& font, const SgfxText& t, const std::wstring& plain, const std::vector<TextRun>& runs,
                   const std::vector<InlineGlyph>& inlines, float size, const D2D1_MATRIX_3X2_F& world, const SgfxCxform& cx) {
    struct Item {
        int glyph = -1, inl = -1;
        float x = 0, advance = 0, size = 0;
        uint32_t color = 0;
        wchar_t ch = 0;
    };
    std::vector<std::vector<Item>> lines(1);
    const float left = t.bounds.xmin + 40 + t.leftMargin, right = t.bounds.xmax - 40 - t.rightMargin;
    const float width = std::max(right - left, 1.0f);
    float x = t.indent;
    size_t runIdx = 0, runPos = 0, inlIdx = 0;
    uint16_t prev = 0;
    for (wchar_t ch : plain) {
        while (runIdx < runs.size() && runPos >= runs[runIdx].text.size()) ++runIdx, runPos = 0;
        const TextRun* run = runIdx < runs.size() ? &runs[runIdx] : nullptr;
        ++runPos;
        if (ch == L'\n' || ch == L'\r') {
            lines.emplace_back();
            x = 0, prev = 0;
            continue;
        }
        Item it;
        it.ch = ch;
        it.size = run && run->size > 0 ? run->size : size;
        it.color = run && run->color ? (0xFF000000u | run->color) : t.rgba;
        const float scale = it.size / font.emSize;
        if (ch == L'\xFFFC' && inlIdx < inlines.size()) {
            it.inl = int(inlIdx++);
            it.advance = inlines[size_t(it.inl)].width + 2 * inlines[size_t(it.inl)].hspace;
        } else {
            auto g = font.index.find(uint16_t(ch));
            if (g == font.index.end()) g = font.index.find(uint16_t('?'));
            if (g != font.index.end()) {
                it.glyph = g->second;
                it.advance = (size_t(g->second) < font.advances.size() ? font.advances[size_t(g->second)] : font.emSize * 0.5f) * scale;
            } else {
                it.advance = it.size * 0.3f;
            }
            if (prev)
                if (auto k = font.kerning.find(uint32_t(prev) << 16 | uint16_t(ch)); k != font.kerning.end()) x += k->second * scale;
            prev = uint16_t(ch);
        }
        it.x = x;
        x += it.advance;
        lines.back().push_back(it);
        if (t.wordWrap && x > width && lines.back().size() > 1) {  // move the last word to a new line
            auto& line = lines.back();
            size_t cut = line.size();
            while (cut > 0 && line[cut - 1].ch != L' ') --cut;
            if (cut == 0) cut = line.size() - 1;
            std::vector<Item> rest(line.begin() + std::ptrdiff_t(cut), line.end());
            line.resize(cut);
            while (!line.empty() && line.back().ch == L' ') line.pop_back();
            float shift = rest.empty() ? 0 : rest.front().x;
            for (auto& r : rest) r.x -= shift;
            x = rest.empty() ? 0 : rest.back().x + rest.back().advance;
            lines.push_back(std::move(rest));
        }
    }
    float y = t.bounds.ymin + 40;
    ComPtr<ID2D1SolidColorBrush> brush;
    rt_->CreateSolidColorBrush(Color(t.rgba, cx), &brush);
    for (const auto& line : lines) {
        float maxSize = size, lineW = 0;
        for (const auto& it : line) maxSize = std::max(maxSize, it.size), lineW = std::max(lineW, it.x + it.advance);
        const float s = maxSize / font.emSize;
        float ascent = (font.ascent > 0 ? font.ascent : font.emSize * 0.8f) * s;
        const float descent = (font.descent > 0 ? font.descent : font.emSize * 0.2f) * s;
        // An inline image taller than the font raises the line: the baseline moves down to fit it (Flash line
        // metrics; key-help caps are 36 px with vspace -8, so the text sits lower, as in Happy Clone).
        for (const auto& it : line)
            if (it.inl >= 0) ascent = std::max(ascent, inlines[size_t(it.inl)].baseline);
        float x0 = left;
        if (t.align == 1) x0 = right - lineW;
        else if (t.align == 2) x0 = left + (width - lineW) / 2;
        const float baseline = y + ascent;
        for (const auto& it : line) {
            if (it.inl >= 0) {
                const InlineGlyph& g = inlines[size_t(it.inl)];
                if (g.bitmap) {
                    rt_->SetTransform(world);
                    const float top = baseline - g.baseline;
                    // Both hspace margins before the image: Happy Clone draws key help as "  [cap]Label" (the label
                    // touches its cap, the gap precedes the cap); the advance is unchanged.
                    const float gx = x0 + it.x + 2 * g.hspace;
                    rt_->DrawBitmap(g.bitmap, D2D1::RectF(gx, top, gx + g.width, top + g.height), Color(0xFFFFFFFF, cx).a);
                }
                continue;
            }
            if (it.glyph < 0) continue;
            ID2D1PathGeometry* geom = GlyphGeometry(font, it.glyph);
            const float gs = it.size / font.emSize;
            rt_->SetTransform(D2D1::Matrix3x2F::Scale(gs, gs) * D2D1::Matrix3x2F::Translation(x0 + it.x, baseline) * world);
            brush->SetColor(Color(it.color, cx));
            rt_->FillGeometry(geom, brush.Get());
        }
        y += ascent + descent + t.leading;
    }
}

bool Ui::SymbolBounds(const SgfxMovie& movie, uint16_t id, SgfxRect& out) {
    if (auto sh = movie.shapes.find(id); sh != movie.shapes.end()) {
        out = sh->second.bounds;
        return true;
    }
    if (auto tx = movie.texts.find(id); tx != movie.texts.end()) {
        out = tx->second.bounds;
        return true;
    }
    auto sp = movie.sprites.find(id);
    if (sp == movie.sprites.end()) return false;
    bool any = false;
    for (const auto& [depth, e] : DisplayList(sp->second, 0)) {
        SgfxRect b;
        if (e.clipDepth || !SymbolBounds(movie, e.character, b)) continue;
        const float xs[2] = {b.xmin, b.xmax}, ys[2] = {b.ymin, b.ymax};
        for (float x : xs)
            for (float y : ys) {
                const float px = e.matrix.a * x + e.matrix.c * y + e.matrix.tx, py = e.matrix.b * x + e.matrix.d * y + e.matrix.ty;
                if (!any) out = {px, py, px, py}, any = true;
                out.xmin = std::min(out.xmin, px), out.xmax = std::max(out.xmax, px);
                out.ymin = std::min(out.ymin, py), out.ymax = std::max(out.ymax, py);
            }
    }
    return any;
}

ID2D1Bitmap* Ui::Glyph(const std::string& name, const MovieState& state, SgfxRect& bounds) {
    if (!state.glyphs || !state.glyphAtlases) return nullptr;
    std::string sym = name;
    if (auto a = state.glyphAlias.find(name); a != state.glyphAlias.end()) sym = a->second;
    if (auto c = glyphs_.find(sym); c != glyphs_.end()) {
        bounds = c->second.second;
        return c->second.first.Get();
    }
    auto ex = state.glyphs->exports.find(sym);
    SgfxRect b;
    // keyhelp2 exports its key glyphs as bitmaps (GFx sub-images of key_z.dds / external images): use them as is.
    if (ex != state.glyphs->exports.end() &&
        (state.glyphs->subImages.count(ex->second) || state.glyphs->images.count(ex->second))) {
        ID2D1Bitmap* bmp = MovieBitmap(*state.glyphs, ex->second, *state.glyphAtlases);
        if (bmp) {
            const auto px = bmp->GetPixelSize();
            b = {0, 0, float(px.width) * 20, float(px.height) * 20};
        }
        glyphs_[sym] = {bmp, b};
        bounds = b;
        return bmp;
    }
    if (ex == state.glyphs->exports.end() || !SymbolBounds(*state.glyphs, ex->second, b) || b.xmax <= b.xmin) {
        glyphs_[sym] = {nullptr, {}};
        return nullptr;
    }
    const float scale = 2.0f / 20;  // twice the movie's pixel size
    ComPtr<ID2D1BitmapRenderTarget> brt;
    if (FAILED(rt_->CreateCompatibleRenderTarget(D2D1::SizeF((b.xmax - b.xmin) * scale, (b.ymax - b.ymin) * scale), &brt)))
        return nullptr;
    MovieState gs;
    gs.atlases = state.glyphAtlases;
    gs.strings = state.strings;
    ComPtr<ID2D1RenderTarget> saved = rt_;
    rt_ = brt;
    brt->BeginDraw();
    brt->Clear(D2D1::ColorF(0, 0, 0, 0));
    const D2D1_MATRIX_3X2_F view = D2D1::Matrix3x2F::Translation(-b.xmin, -b.ymin) * D2D1::Matrix3x2F::Scale(scale, scale);
    const SgfxMovie& gm = *state.glyphs;
    if (auto sh = gm.shapes.find(ex->second); sh != gm.shapes.end())
        MovieShape(gm, ex->second, sh->second, view, SgfxCxform{}, *state.glyphAtlases);
    else if (auto sp = gm.sprites.find(ex->second); sp != gm.sprites.end())
        MovieTimeline(gm, sp->second, 0, SgfxMatrix{}, SgfxCxform{}, view, gs, sym, 0);
    brt->EndDraw();
    rt_ = saved;
    ComPtr<ID2D1Bitmap> bmp;
    brt->GetBitmap(&bmp);
    glyphs_[sym] = {bmp, b};
    bounds = b;
    return bmp.Get();
}

void Ui::MovieTimeline(const SgfxMovie& movie, const SgfxSprite& s, int frame, const SgfxMatrix& parent,
                       const SgfxCxform& pcx, const D2D1_MATRIX_3X2_F& view, const MovieState& state,
                       const std::string& path, int depthLimit) {
    const auto list = DisplayList(s, frame);
    std::vector<std::pair<int, ComPtr<ID2D1Layer>>> clips;  // open clip layers: (last clipped depth, layer)
    for (const auto& [depth, e] : list) {
        while (!clips.empty() && depth > clips.back().first) {
            rt_->PopLayer();
            clips.pop_back();
        }
        if (depthLimit > 0 && depth > depthLimit) break;
        const std::string name = path.empty() ? e.name : (e.name.empty() ? path : path + "." + e.name);
        if (state.hidden.count(name)) continue;
        const SgfxMatrix m = parent * e.matrix;
        const SgfxCxform cx = pcx * e.cxform;
        const D2D1_MATRIX_3X2_F world = ToD2D(m) * view;
        if (e.clipDepth > 0) {  // mask for depths (depth, clipDepth]
            auto sh = movie.shapes.find(e.character);
            const std::vector<ComPtr<ID2D1PathGeometry>> none;
            const auto& geoms = sh != movie.shapes.end() ? MovieGeometry(movie, e.character, sh->second) : none;
            if (!geoms.empty()) {
                ComPtr<ID2D1Layer> layer;
                rt_->CreateLayer(&layer);
                rt_->SetTransform(D2D1::Matrix3x2F::Identity());
                ComPtr<ID2D1TransformedGeometry> tg;
                d2d_->CreateTransformedGeometry(geoms[0].Get(), world, &tg);
                rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), tg.Get()), layer.Get());
                clips.push_back({e.clipDepth, layer});
            }
            continue;
        }
        if (!e.visible || cx.mult[3] <= 0.001f) continue;
        if (auto sh = movie.shapes.find(e.character); sh != movie.shapes.end()) {
            MovieShape(movie, e.character, sh->second, world, cx, *state.atlases);
        } else if (auto sp = movie.sprites.find(e.character); sp != movie.sprites.end()) {
            int childFrame = 0;
            if (auto f = state.frames.find(name); f != state.frames.end()) childFrame = f->second;
            MovieTimeline(movie, sp->second, childFrame, m, cx, view, state, name, 0);
        } else if (auto tx = movie.texts.find(e.character); tx != movie.texts.end()) {
            MovieText(tx->second, world, cx, state, name, nullptr, &movie);
        }
    }
    while (!clips.empty()) {
        rt_->PopLayer();
        clips.pop_back();
    }
}

void Ui::PlayerInstance(const SgfxPlayer& player, const SgfxInstance& clip, const SgfxMatrix& parent,
                        const SgfxCxform& pcx, const D2D1_MATRIX_3X2_F& view, const MovieState& state) {
    const SgfxMovie& movie = player.movie();
    // DefineScalingGrid (nine-slice): a scaled sprite with a grid keeps its corners at their authored size; edges
    // stretch along one axis and the centre along both. Applied to the sprite's own shapes, in its local space.
    const SgfxRect* grid = nullptr;
    SgfxRect gb;  // the sprite's shape bounds (local)
    float gsx = 1, gsy = 1;
    if (auto g = movie.scalingGrids.find(clip.character); g != movie.scalingGrids.end() && clip.sprite) {
        gsx = std::hypot(clip.matrix.a, clip.matrix.b), gsy = std::hypot(clip.matrix.c, clip.matrix.d);
        bool any = false;
        for (const auto& [d, ch] : clip.children) {
            if (ch->kind != SgfxInstance::Kind::Shape) continue;
            const SgfxRect& b = movie.shapes.at(ch->character).bounds;
            const float xs[2] = {b.xmin, b.xmax}, ys[2] = {b.ymin, b.ymax};
            for (float x : xs)
                for (float y : ys) {
                    const SgfxMatrix& cm = ch->matrix;
                    const float px = cm.a * x + cm.c * y + cm.tx, py = cm.b * x + cm.d * y + cm.ty;
                    if (!any) gb = {px, py, px, py}, any = true;
                    gb.xmin = std::min(gb.xmin, px), gb.xmax = std::max(gb.xmax, px);
                    gb.ymin = std::min(gb.ymin, py), gb.ymax = std::max(gb.ymax, py);
                }
        }
        if (any && gsx > 0.001f && gsy > 0.001f && (std::fabs(gsx - 1) > 0.01f || std::fabs(gsy - 1) > 0.01f)) grid = &g->second;
    }
    auto slice = [&](float v, float lo, float glo, float ghi, float hi, float s) {
        if (v <= glo) return lo + (v - lo) / s;
        if (v >= ghi) return hi - (hi - v) / s;
        const float a = lo + (glo - lo) / s, b = hi - (hi - ghi) / s;
        return ghi > glo ? a + (v - glo) / (ghi - glo) * (b - a) : v;
    };
    std::vector<std::pair<int, ComPtr<ID2D1Layer>>> clips;  // open clip layers: (last clipped depth, layer)
    for (const auto& [depth, child] : clip.children) {
        const SgfxInstance& e = *child;
        while (!clips.empty() && depth > clips.back().first) {
            rt_->PopLayer();
            clips.pop_back();
        }
        const SgfxMatrix m = parent * e.matrix;
        const SgfxCxform cx = pcx * e.cxform;
        const D2D1_MATRIX_3X2_F world = ToD2D(m) * view;
        const SgfxShape* gridShape = grid && e.kind == SgfxInstance::Kind::Shape && !e.clipDepth && e.visible
                                         ? &movie.shapes.at(e.character) : nullptr;
        static const bool kScale9Bitmaps = !std::getenv("HW_NO_SCALE9_BITMAP");  // env: old path (comparison runs)
        if (gridShape && kScale9Bitmaps && std::any_of(gridShape->fills.begin(), gridShape->fills.end(),
                                     [](const SgfxFill& f) { return f.kind == SgfxFill::Kind::Bitmap; })) {
            // Bitmap fills: inside each of the nine grid cells the slice mapping is a per-axis scale + offset, so
            // the unmodified shape (fill matrix included) is drawn once per cell with that cell's transform,
            // clipped to the cell's destination rectangle in sprite space. Clips are aliased, so cells meet
            // without seams. A rotated sprite clips to the cells' bounding boxes (approximation).
            if (cx.mult[3] > 0.001f && !state.hidden.count(e.Path())) {
                ++scale9BitmapShapes_;
                if (std::getenv("HW_SCALE9_LOG")) {
                    std::printf("scale9 %s char %u shape %u: bounds %.0f %.0f %.0f %.0f grid %.0f %.0f %.0f %.0f scale %.3f %.3f fills",
                                clip.Path().c_str(), clip.character, e.character, gb.xmin, gb.ymin, gb.xmax, gb.ymax,
                                grid->xmin, grid->ymin, grid->xmax, grid->ymax, gsx, gsy);
                    for (const SgfxFill& f : gridShape->fills) {
                        std::string file = "?";
                        if (auto s = movie.subImages.find(f.bitmap); s != movie.subImages.end()) {
                            if (auto im = movie.images.find(s->second.image); im != movie.images.end())
                                file = im->second.file + " sub " + std::to_string(s->second.x0) + "," +
                                       std::to_string(s->second.y0) + "-" + std::to_string(s->second.x1) + "," +
                                       std::to_string(s->second.y1);
                        } else if (auto im = movie.images.find(f.bitmap); im != movie.images.end()) {
                            file = im->second.file;
                        }
                        std::printf(" %d(bmp %u %s m %.3f %.3f %.3f %.3f)", int(f.kind), f.bitmap, file.c_str(), f.matrix.a,
                                    f.matrix.d, f.matrix.tx, f.matrix.ty);
                    }
                    std::printf(" child m %.3f %.3f %.0f %.0f\n", e.matrix.a, e.matrix.d, e.matrix.tx, e.matrix.ty);
                }
                const float xs[4] = {gb.xmin, std::clamp(grid->xmin, gb.xmin, gb.xmax),
                                     std::clamp(grid->xmax, gb.xmin, gb.xmax), gb.xmax};
                const float ys[4] = {gb.ymin, std::clamp(grid->ymin, gb.ymin, gb.ymax),
                                     std::clamp(grid->ymax, gb.ymin, gb.ymax), gb.ymax};
                const D2D1_MATRIX_3X2_F spriteWorld = ToD2D(parent) * view;
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j) {
                        if (xs[i + 1] - xs[i] < 0.01f || ys[j + 1] - ys[j] < 0.01f) continue;
                        const float x0 = slice(xs[i], gb.xmin, grid->xmin, grid->xmax, gb.xmax, gsx);
                        const float x1 = slice(xs[i + 1], gb.xmin, grid->xmin, grid->xmax, gb.xmax, gsx);
                        const float y0 = slice(ys[j], gb.ymin, grid->ymin, grid->ymax, gb.ymax, gsy);
                        const float y1 = slice(ys[j + 1], gb.ymin, grid->ymin, grid->ymax, gb.ymax, gsy);
                        if (x1 - x0 < 0.01f || y1 - y0 < 0.01f) continue;
                        SgfxMatrix cell;  // sprite space: source cell -> its sliced destination
                        cell.a = (x1 - x0) / (xs[i + 1] - xs[i]), cell.d = (y1 - y0) / (ys[j + 1] - ys[j]);
                        cell.tx = x0 - xs[i] * cell.a, cell.ty = y0 - ys[j] * cell.d;
                        rt_->SetTransform(spriteWorld);
                        rt_->PushAxisAlignedClip(D2D1::RectF(x0, y0, x1, y1), D2D1_ANTIALIAS_MODE_ALIASED);
                        MovieShape(movie, e.character, *gridShape, ToD2D(parent * cell * e.matrix) * view, cx,
                                   *state.atlases);
                        rt_->PopAxisAlignedClip();
                    }
            }
            continue;
        }
        if (gridShape) {
            // Map each point: shape space -> sprite space (child matrix) -> nine-slice -> back to shape space.
            const SgfxMatrix& cm = e.matrix;
            const float det = cm.a * cm.d - cm.b * cm.c;
            if (std::fabs(det) > 1e-6f) {
                SgfxShape s = movie.shapes.at(e.character);
                auto map = [&](float& x, float& y) {
                    const float qx = slice(cm.a * x + cm.c * y + cm.tx, gb.xmin, grid->xmin, grid->xmax, gb.xmax, gsx);
                    const float qy = slice(cm.b * x + cm.d * y + cm.ty, gb.ymin, grid->ymin, grid->ymax, gb.ymax, gsy);
                    const float dx = qx - cm.tx, dy = qy - cm.ty;
                    x = (cm.d * dx - cm.c * dy) / det, y = (-cm.b * dx + cm.a * dy) / det;
                };
                for (auto& fillContours : s.contours)
                    for (auto& c : fillContours)
                        for (auto& edge : c) map(edge.x0, edge.y0), map(edge.cx, edge.cy), map(edge.x1, edge.y1);
                const auto geoms = BuildGeometry(s);
                if (cx.mult[3] > 0.001f && !state.hidden.count(e.Path()))
                    MovieShape(movie, e.character, s, world, cx, *state.atlases, &geoms), ++scale9OutlineShapes_;
                continue;
            }
        }
        if (e.clipDepth > 0) {  // mask for depths (depth, clipDepth]
            auto sh = movie.shapes.find(e.character);
            const std::vector<ComPtr<ID2D1PathGeometry>> none;
            const auto& geoms = sh != movie.shapes.end() ? MovieGeometry(movie, e.character, sh->second) : none;
            if (!geoms.empty()) {
                ComPtr<ID2D1Layer> layer;
                rt_->CreateLayer(&layer);
                rt_->SetTransform(D2D1::Matrix3x2F::Identity());
                ComPtr<ID2D1TransformedGeometry> tg;
                d2d_->CreateTransformedGeometry(geoms[0].Get(), world, &tg);
                rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), tg.Get()), layer.Get());
                clips.push_back({e.clipDepth, layer});
            }
            continue;
        }
        if (!e.visible || cx.mult[3] <= 0.001f || state.hidden.count(e.Path())) continue;
        const bool special = e.blend == 3 || e.blend == 4 || e.blend == 5 || e.blend == 6 || e.blend == 7 ||
                             e.blend == 8 || e.blend == 9 || e.blend == 13 || e.blend == 14;
        static const bool noFilters = std::getenv("HW_NO_FILTERS") != nullptr;  // comparison runs: filters skipped
        if (dc_ && ((!e.filters.empty() && !noFilters) || special)) PlayerEffects(player, e, m, cx, view, state);
        else PlayerContent(player, e, m, cx, view, state);
    }
    while (!clips.empty()) {
        rt_->PopLayer();
        clips.pop_back();
    }
}

void Ui::PlayerContent(const SgfxPlayer& player, const SgfxInstance& e, const SgfxMatrix& m, const SgfxCxform& cx,
                       const D2D1_MATRIX_3X2_F& view, const MovieState& state) {
    const SgfxMovie& movie = player.movie();
    const D2D1_MATRIX_3X2_F world = ToD2D(m) * view;
    switch (e.kind) {
        case SgfxInstance::Kind::Shape:
            MovieShape(movie, e.character, movie.shapes.at(e.character), world, cx, *state.atlases);
            break;
        case SgfxInstance::Kind::Sprite:
            if (!e.loadedImage.empty()) {  // loadMovie content replaces the clip's own
                if (auto it = state.atlases->find(e.loadedImage); it != state.atlases->end() && e.loadedW > 0 && e.loadedH > 0) {
                    auto& bmp = looseBitmaps_[e.loadedImage];
                    if (!bmp) {
                        const DdsImage& im = it->second;
                        auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                        // DecodeToBgra output: premultiplied B8G8R8A8.
                        rt_->CreateBitmap(D2D1::SizeU(im.width, im.height), im.pixels.data(), im.width * 4, &props, &bmp);
                    }
                    if (bmp) {
                        ComPtr<ID2D1Layer> layer;
                        if (e.loadedClip[2] > 0) {  // circle in root space -> device through the view
                            ComPtr<ID2D1EllipseGeometry> disc;
                            d2d_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(e.loadedClip[0], e.loadedClip[1]),
                                                                      e.loadedClip[2], e.loadedClip[2]), &disc);
                            rt_->CreateLayer(&layer);
                            rt_->SetTransform(view);
                            rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), disc.Get()), layer.Get());
                        }
                        rt_->SetTransform(world);
                        rt_->DrawBitmap(bmp.Get(), D2D1::RectF(0, 0, e.loadedW, e.loadedH), cx.mult[3],
                                        D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        if (layer) rt_->PopLayer();
                    }
                }
                break;
            }
            PlayerInstance(player, e, m, cx, view, state);
            break;
        case SgfxInstance::Kind::Text: {
            const SgfxText& def = movie.texts.at(e.character);
            if (e.hasTextBounds || e.alignOverride >= 0) {  // a script-resized box (_width / _height) or setTextFormat align
                SgfxText t = def;
                if (e.hasTextBounds) t.bounds = e.textBounds;
                if (e.alignOverride >= 0) t.align = e.alignOverride;
                MovieText(t, world, cx, state, e.Path(), e.textSet ? &e.text : nullptr, &movie);
            } else {
                MovieText(def, world, cx, state, e.Path(), e.textSet ? &e.text : nullptr, &movie);
            }
            break;
        }
        default: break;
    }
}

void Ui::PlayerEffects(const SgfxPlayer& player, const SgfxInstance& e, const SgfxMatrix& m, const SgfxCxform& cx,
                       const D2D1_MATRIX_3X2_F& view, const MovieState& state) {
    const D2D1_SIZE_U px = dc_->GetPixelSize();
    if (layersUsed_ == layers_.size()) {
        ComPtr<ID2D1Bitmap1> b;
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(dc_->CreateBitmap(px, nullptr, 0, &props, &b))) {
            PlayerContent(player, e, m, cx, view, state);
            return;
        }
        layers_.push_back(b);
    }
    ID2D1Bitmap1* layer = layers_[layersUsed_++].Get();
    ComPtr<ID2D1Image> target;
    dc_->GetTarget(&target);
    D2D1_MATRIX_3X2_F saved;
    dc_->GetTransform(&saved);
    dc_->SetTarget(layer);
    dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
    PlayerContent(player, e, m, cx, view, state);
    dc_->SetTarget(target.Get());
    // Movie pixels -> device pixels (the view scales twips by scale / 20).
    const float unit = std::hypot(view._11, view._12) * 20;
    ComPtr<ID2D1Image> img = layer;
    // Effect graph helpers. Inputs / outputs are images in device pixels.
    auto effect = [&](REFCLSID id) {
        ComPtr<ID2D1Effect> fx;
        return SUCCEEDED(dc_->CreateEffect(id, &fx)) ? fx : nullptr;
    };
    auto out = [](const ComPtr<ID2D1Effect>& fx) {
        ComPtr<ID2D1Image> o;
        fx->GetOutput(&o);
        return o;
    };
    auto colorMatrix = [&](const ComPtr<ID2D1Image>& in, const D2D1_MATRIX_5X4_F& cm, bool straight) {
        auto fx = effect(CLSID_D2D1ColorMatrix);
        if (!fx || !in) return in;
        fx->SetInput(0, in.Get());
        fx->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, cm);
        fx->SetValue(D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT, TRUE);
        if (straight) fx->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE, D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT);
        return out(fx);
    };
    // The source's alpha, blurred, in one colour, alpha scaled by Flash strength.
    auto shadowOf = [&](const ComPtr<ID2D1Image>& in, uint32_t rgba, float sigma, float strength) {
        auto fx = effect(CLSID_D2D1Shadow);
        if (!fx || !in) return ComPtr<ID2D1Image>();
        const D2D1_COLOR_F c = Color(rgba, SgfxCxform{});
        fx->SetInput(0, in.Get());
        fx->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, std::max(0.01f, sigma));
        fx->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(c.r, c.g, c.b, c.a));
        return colorMatrix(out(fx), D2D1::Matrix5x4F(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, std::max(0.0f, strength), 0, 0, 0, 0),
                           false);
    };
    auto shift = [&](const ComPtr<ID2D1Image>& in, float dx, float dy) {
        auto fx = effect(CLSID_D2D12DAffineTransform);
        if (!fx || !in) return in;
        fx->SetInput(0, in.Get());
        fx->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, D2D1::Matrix3x2F::Translation(dx, dy));
        return out(fx);
    };
    auto composite = [&](const ComPtr<ID2D1Image>& dst, const ComPtr<ID2D1Image>& src, D2D1_COMPOSITE_MODE mode) {
        auto fx = effect(CLSID_D2D1Composite);
        if (!fx || !dst || !src) return dst ? dst : src;
        fx->SetInput(0, dst.Get());
        fx->SetInput(1, src.Get());
        fx->SetValue(D2D1_COMPOSITE_PROP_MODE, mode);
        return out(fx);
    };
    // Alpha inverted (the outside of the shape), for inner shadows / glows / bevels.
    auto inverse = [&](const ComPtr<ID2D1Image>& in) {
        return colorMatrix(in, D2D1::Matrix5x4F(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 1), false);
    };
    // Inner part: the outside's shadow shifted by (dx, dy), kept only where the source is.
    auto innerPart = [&](uint32_t rgba, float sigma, float strength, float dx, float dy) {
        return composite(img, shift(shadowOf(inverse(img), rgba, sigma, strength), dx, dy), D2D1_COMPOSITE_MODE_SOURCE_IN);
    };
    // Gradient map (gradient glow / bevel): a value 0..1, carried in a white mask's alpha, indexes the gradient
    // (colours at ratios 0..255). The value is first made opaque grey (r = g = b = value, a = 1) so the table lookups
    // never see a premultiplied / transparent pixel; colour and alpha are looked up separately and recombined with
    // destination-in (colour x gradient alpha: premultiplied output).
    auto gradientMap = [&](const ComPtr<ID2D1Image>& mask, const SgfxFilter& f) {
        auto colorFx = effect(CLSID_D2D1TableTransfer), alphaFx = effect(CLSID_D2D1TableTransfer);
        if (!colorFx || !alphaFx || !mask || f.colors.empty()) return mask;
        float tab[4][256], ones[256], zeros[256];
        for (int v = 0; v < 256; ++v) {
            ones[v] = 1, zeros[v] = 0;
            size_t k = 0;
            while (k + 1 < f.ratios.size() && f.ratios[k + 1] < v) ++k;
            const size_t k1 = std::min(k + 1, f.colors.size() - 1);
            const uint32_t a = f.colors[k], b = f.colors[k1];
            const float r0 = f.ratios[k], r1 = f.ratios[std::min(k1, f.ratios.size() - 1)];
            const float t = r1 > r0 ? std::clamp((v - r0) / (r1 - r0), 0.0f, 1.0f) : 0.0f;
            for (int ch = 0; ch < 4; ++ch) {  // r g b a from 0xAARRGGBB
                const int sh = ch == 3 ? 24 : 16 - ch * 8;
                tab[ch][v] = (float((a >> sh) & 0xFF) * (1 - t) + float((b >> sh) & 0xFF) * t) / 255.0f;
            }
        }
        const ComPtr<ID2D1Image> grey =  // premultiplied (v, v, v, v) -> (v, v, v, 1)
            colorMatrix(mask, D2D1::Matrix5x4F(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 1), false);
        auto table = [&](ID2D1Effect* fx, const float* r, const float* g, const float* b) {
            fx->SetInput(0, grey.Get());
            fx->SetValue(D2D1_TABLETRANSFER_PROP_RED_TABLE, reinterpret_cast<const BYTE*>(r), UINT32(256 * sizeof(float)));
            fx->SetValue(D2D1_TABLETRANSFER_PROP_GREEN_TABLE, reinterpret_cast<const BYTE*>(g), UINT32(256 * sizeof(float)));
            fx->SetValue(D2D1_TABLETRANSFER_PROP_BLUE_TABLE, reinterpret_cast<const BYTE*>(b), UINT32(256 * sizeof(float)));
            fx->SetValue(D2D1_TABLETRANSFER_PROP_ALPHA_TABLE, reinterpret_cast<const BYTE*>(ones), UINT32(sizeof(ones)));
            fx->SetValue(D2D1_TABLETRANSFER_PROP_CLAMP_OUTPUT, TRUE);
        };
        table(colorFx.Get(), tab[0], tab[1], tab[2]);  // opaque gradient colour
        table(alphaFx.Get(), tab[3], zeros, zeros);    // gradient alpha in red
        const ComPtr<ID2D1Image> alpha =  // (A, 0, 0, 1) -> (0, 0, 0, A)
            colorMatrix(out(alphaFx), D2D1::Matrix5x4F(0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0), false);
        return composite(out(colorFx), alpha, D2D1_COMPOSITE_MODE_DESTINATION_IN);
    };
    for (const SgfxFilter& f : e.filters) {
        if (std::getenv("HW_NO_FILTERS")) break;
        const float sigma = std::max(0.0f, (f.blurX + f.blurY) * 0.5f * unit) / 3.0f;
        const float d = f.distance * unit, dx = d * std::cos(f.angle), dy = d * std::sin(f.angle);
        ++filtersDrawn_;
        switch (f.kind) {
            case SgfxFilter::Kind::Blur: {
                auto fx = effect(CLSID_D2D1GaussianBlur);
                if (!fx) break;
                fx->SetInput(0, img.Get());
                fx->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, sigma);
                img = out(fx);
                break;
            }
            case SgfxFilter::Kind::DropShadow:
            case SgfxFilter::Kind::Glow: {
                const bool drop = f.kind == SgfxFilter::Kind::DropShadow;
                const float ox = drop ? dx : 0, oy = drop ? dy : 0;
                if (f.inner) {  // the outside's shadow inside the shape, over it
                    const ComPtr<ID2D1Image> part = innerPart(f.rgba, sigma, f.strength, ox, oy);
                    img = f.knockout ? part : composite(img, part, D2D1_COMPOSITE_MODE_SOURCE_OVER);
                } else {
                    const ComPtr<ID2D1Image> sh = shift(shadowOf(img, f.rgba, sigma, f.strength), ox, oy);
                    img = f.knockout ? composite(sh, img, D2D1_COMPOSITE_MODE_DESTINATION_OUT)
                                     : composite(sh, img, D2D1_COMPOSITE_MODE_SOURCE_OVER);  // shadow under the source
                }
                break;
            }
            case SgfxFilter::Kind::GradientGlow: {  // a glow whose mask value picks a gradient colour
                const ComPtr<ID2D1Image> mask = f.inner ? innerPart(0xFFFFFFFF, sigma, f.strength, dx, dy)
                                                        : shift(shadowOf(img, 0xFFFFFFFF, sigma, f.strength), dx, dy);
                const ComPtr<ID2D1Image> glow = gradientMap(mask, f);
                if (f.knockout) img = f.inner ? glow : composite(glow, img, D2D1_COMPOSITE_MODE_DESTINATION_OUT);
                else img = f.inner ? composite(img, glow, D2D1_COMPOSITE_MODE_SOURCE_OVER)
                                   : composite(glow, img, D2D1_COMPOSITE_MODE_SOURCE_OVER);
                break;
            }
            case SgfxFilter::Kind::GradientBevel: {
                // The bevel value (highlight minus shadow, centred on ratio 128: 0 = full shadow, 255 = full highlight)
                // indexes the gradient. Highlight / shadow masks as in the bevel below, in white; ArithmeticComposite
                // (0.5 H - 0.5 S + 0.5 on every channel) carries the value into the gradient map.
                if (f.colors.empty()) break;
                const uint32_t white = 0xFFFFFFFF;
                ComPtr<ID2D1Image> hl, sh;
                if (f.inner) {
                    hl = innerPart(white, sigma, f.strength, dx, dy), sh = innerPart(white, sigma, f.strength, -dx, -dy);
                } else {  // outer / full: the shape's shadows both ways (full keeps the inside too)
                    hl = shift(shadowOf(img, white, sigma, f.strength), -dx, -dy), sh = shift(shadowOf(img, white, sigma, f.strength), dx, dy);
                    if (f.onTop) {
                        hl = composite(hl, innerPart(white, sigma, f.strength, dx, dy), D2D1_COMPOSITE_MODE_SOURCE_OVER);
                        sh = composite(sh, innerPart(white, sigma, f.strength, -dx, -dy), D2D1_COMPOSITE_MODE_SOURCE_OVER);
                    }
                }
                auto ar = effect(CLSID_D2D1ArithmeticComposite);
                if (!ar || !hl || !sh) break;
                ar->SetInput(0, hl.Get());
                ar->SetInput(1, sh.Get());
                ar->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS, D2D1::Vector4F(0, 0.5f, -0.5f, 0.5f));
                ar->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_CLAMP_OUTPUT, TRUE);
                ComPtr<ID2D1Image> bevel = gradientMap(out(ar), f);
                // Region: inner = inside the shape, outer = outside it, full = both.
                if (f.inner) bevel = composite(img, bevel, D2D1_COMPOSITE_MODE_SOURCE_IN);
                else if (!f.onTop) bevel = composite(bevel, img, D2D1_COMPOSITE_MODE_DESTINATION_OUT);
                if (f.knockout) img = f.inner ? bevel : composite(bevel, img, D2D1_COMPOSITE_MODE_DESTINATION_OUT);
                else img = f.inner || f.onTop ? composite(img, bevel, D2D1_COMPOSITE_MODE_SOURCE_OVER)
                                              : composite(bevel, img, D2D1_COMPOSITE_MODE_SOURCE_OVER);
                break;
            }
            case SgfxFilter::Kind::Bevel: {
                // Highlight towards -angle, shadow towards +angle (Flash default 45 deg: lit from the top left).
                const uint32_t shc = f.rgba, hlc = f.highlight;
                ComPtr<ID2D1Image> parts, outer;
                if (f.inner || f.onTop)  // inner edges (onTop = "full": inner and outer)
                    parts = composite(innerPart(hlc, sigma, f.strength, dx, dy), innerPart(shc, sigma, f.strength, -dx, -dy),
                                      D2D1_COMPOSITE_MODE_SOURCE_OVER);
                if (!f.inner || f.onTop)
                    outer = composite(shift(shadowOf(img, shc, sigma, f.strength), dx, dy),
                                      shift(shadowOf(img, hlc, sigma, f.strength), -dx, -dy), D2D1_COMPOSITE_MODE_SOURCE_OVER);
                if (f.knockout) {
                    ComPtr<ID2D1Image> o = outer ? composite(outer, img, D2D1_COMPOSITE_MODE_DESTINATION_OUT) : nullptr;
                    img = o && parts ? composite(o, parts, D2D1_COMPOSITE_MODE_SOURCE_OVER) : (o ? o : parts);
                } else {
                    if (outer) img = composite(outer, img, D2D1_COMPOSITE_MODE_SOURCE_OVER);
                    if (parts) img = composite(img, parts, D2D1_COMPOSITE_MODE_SOURCE_OVER);
                }
                break;
            }
            case SgfxFilter::Kind::ColorMatrix: {  // Flash rows R G B A over (r g b a 1), offsets in 0..255
                if (f.matrix.size() < 20) break;
                D2D1_MATRIX_5X4_F cm;
                for (int col = 0; col < 4; ++col) {
                    for (int row = 0; row < 4; ++row) cm.m[row][col] = f.matrix[size_t(col * 5 + row)];
                    cm.m[4][col] = f.matrix[size_t(col * 5 + 4)] / 255.0f;
                }
                img = colorMatrix(img, cm, true);
                break;
            }
            case SgfxFilter::Kind::Convolution: {
                auto fx = effect(CLSID_D2D1ConvolveMatrix);
                if (!fx || f.matrixX <= 0 || f.matrixY <= 0 || int(f.matrix.size()) < f.matrixX * f.matrixY) break;
                // Flash applies the kernel as written (correlation); Direct2D (like SVG) rotates it: pass it reversed.
                std::vector<float> k(f.matrix.rbegin(), f.matrix.rend());
                fx->SetInput(0, img.Get());
                fx->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_SIZE_X, UINT32(f.matrixX));
                fx->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_SIZE_Y, UINT32(f.matrixY));
                fx->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_MATRIX, reinterpret_cast<const BYTE*>(k.data()),
                             UINT32(k.size() * sizeof(float)));
                fx->SetValue(D2D1_CONVOLVEMATRIX_PROP_DIVISOR, f.divisor != 0 ? f.divisor : 1.0f);
                fx->SetValue(D2D1_CONVOLVEMATRIX_PROP_BIAS, f.bias / 255.0f);
                fx->SetValue(D2D1_CONVOLVEMATRIX_PROP_PRESERVE_ALPHA, BOOL(f.preserveAlpha));
                fx->SetValue(D2D1_CONVOLVEMATRIX_PROP_BORDER_MODE, f.clamp ? D2D1_BORDER_MODE_HARD : D2D1_BORDER_MODE_SOFT);
                fx->SetValue(D2D1_CONVOLVEMATRIX_PROP_CLAMP_OUTPUT, TRUE);
                img = out(fx);
                break;
            }
        }
    }
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    // SWF blend modes that need the backdrop: 3 multiply, 4 screen, 5 lighten, 6 darken, 7 difference, 9 subtract,
    // 13 overlay, 14 hardlight -> Direct2D Blend effect (input 0 backdrop, input 1 source) over a copy of the target.
    D2D1_BLEND_MODE mode = D2D1_BLEND_MODE_MULTIPLY;
    bool backdrop = !std::getenv("HW_NO_BLEND");  // the env switch draws plain source-over (comparison runs)
    switch (e.blend) {
        case 3: mode = D2D1_BLEND_MODE_MULTIPLY; break;
        case 4: mode = D2D1_BLEND_MODE_SCREEN; break;
        case 5: mode = D2D1_BLEND_MODE_LIGHTEN; break;
        case 6: mode = D2D1_BLEND_MODE_DARKEN; break;
        case 7: mode = D2D1_BLEND_MODE_DIFFERENCE; break;
        case 9: mode = D2D1_BLEND_MODE_SUBTRACT; break;
        case 13: mode = D2D1_BLEND_MODE_OVERLAY; break;
        case 14: mode = D2D1_BLEND_MODE_HARD_LIGHT; break;
        default: backdrop = false; break;
    }
    ComPtr<ID2D1Bitmap1> targetBitmap;
    ComPtr<ID2D1Bitmap1> copy;
    ComPtr<ID2D1Effect> blend;
    if (backdrop && SUCCEEDED(target.As(&targetBitmap))) {
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        dc_->Flush();
        if (SUCCEEDED(dc_->CreateBitmap(px, nullptr, 0, &props, &copy)) && SUCCEEDED(copy->CopyFromBitmap(nullptr, targetBitmap.Get(), nullptr)) &&
            SUCCEEDED(dc_->CreateEffect(CLSID_D2D1Blend, &blend))) {
            blend->SetInput(0, copy.Get());
            blend->SetInput(1, img.Get());
            blend->SetValue(D2D1_BLEND_PROP_MODE, mode);
            ++blendsDrawn_;
            dc_->DrawImage(blend.Get(), D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_COPY);
            dc_->SetTransform(saved);
            return;
        }
    }
    dc_->DrawImage(img.Get(), D2D1_INTERPOLATION_MODE_LINEAR,
                   e.blend == 8 ? D2D1_COMPOSITE_MODE_PLUS : D2D1_COMPOSITE_MODE_SOURCE_OVER);
    dc_->SetTransform(saved);
}

void Ui::DrawPlayer(const SgfxPlayer& player, const MovieState& state) {
    if (!rt_) return;
    const SgfxMovie& movie = player.movie();
    const auto size = rt_->GetSize();
    const float sw = (movie.stage.xmax - movie.stage.xmin), sh = (movie.stage.ymax - movie.stage.ymin);
    const float scale = std::min(size.width / std::max(sw, 1.0f), size.height / std::max(sh, 1.0f));
    const D2D1_MATRIX_3X2_F view = D2D1::Matrix3x2F::Translation(-movie.stage.xmin, -movie.stage.ymin) *
                                   D2D1::Matrix3x2F::Scale(scale, scale) *
                                   D2D1::Matrix3x2F::Translation((size.width - sw * scale) / 2, (size.height - sh * scale) / 2);
    rt_->BeginDraw();
    layersUsed_ = 0;
    const SgfxInstance& root = player.Root();
    PlayerInstance(player, root, root.matrix, root.cxform, view, state);
    rt_->SetTransform(D2D1::Matrix3x2F::Identity());
    if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) movieCache_.clear();
}

void Ui::DrawUnderlay(const SgfxMovie& movie, const DdsImage& image, const std::string& key, D2D1_RECT_F rect) {
    if (!rt_ || image.width == 0) return;
    const auto size = rt_->GetSize();
    const float sw = (movie.stage.xmax - movie.stage.xmin), sh = (movie.stage.ymax - movie.stage.ymin);
    const float scale = std::min(size.width / std::max(sw, 1.0f), size.height / std::max(sh, 1.0f));
    const D2D1_MATRIX_3X2_F view = D2D1::Matrix3x2F::Translation(-movie.stage.xmin, -movie.stage.ymin) *
                                   D2D1::Matrix3x2F::Scale(scale, scale) *
                                   D2D1::Matrix3x2F::Translation((size.width - sw * scale) / 2, (size.height - sh * scale) / 2);
    rt_->BeginDraw();
    auto& bmp = looseBitmaps_[key];
    if (!bmp) {
        auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        rt_->CreateBitmap(D2D1::SizeU(image.width, image.height), image.pixels.data(), image.width * 4, &props, &bmp);
    }
    if (bmp) {
        rt_->SetTransform(view);
        rt_->DrawBitmap(bmp.Get(), rect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    rt_->SetTransform(D2D1::Matrix3x2F::Identity());
    if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) movieCache_.clear();
}

void Ui::DrawMovie(const SgfxMovie& movie, const MovieState& state, int frame) {
    if (!rt_) return;
    const auto size = rt_->GetSize();
    const float sw = (movie.stage.xmax - movie.stage.xmin), sh = (movie.stage.ymax - movie.stage.ymin);
    const float scale = std::min(size.width / std::max(sw, 1.0f), size.height / std::max(sh, 1.0f));
    const D2D1_MATRIX_3X2_F view = D2D1::Matrix3x2F::Translation(-movie.stage.xmin, -movie.stage.ymin) *
                                   D2D1::Matrix3x2F::Scale(scale, scale) *
                                   D2D1::Matrix3x2F::Translation((size.width - sw * scale) / 2, (size.height - sh * scale) / 2);
    rt_->BeginDraw();
    MovieTimeline(movie, movie.root, frame, SgfxMatrix{}, SgfxCxform{}, view, state, "", 0);
    rt_->SetTransform(D2D1::Matrix3x2F::Identity());
    const HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) movieCache_.clear();
}

}  // namespace hw
