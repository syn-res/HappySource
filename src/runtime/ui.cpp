#include "ui.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace hw {
namespace {

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string(what) + " failed");
}

D2D1_COLOR_F Rgb(uint32_t rgb, float a = 1) {
    return D2D1::ColorF(((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, a);
}

// BC1-3 colour block: two RGB565 endpoints and 2-bit indices.
void ColorBlock(const uint8_t* b, bool bc1, uint8_t out[16][4]) {
    uint16_t c0 = uint16_t(b[0] | b[1] << 8), c1 = uint16_t(b[2] | b[3] << 8);
    uint8_t pal[4][4];
    auto expand = [](uint16_t c, uint8_t* p) {
        p[0] = uint8_t(((c >> 11) & 31) * 255 / 31);
        p[1] = uint8_t(((c >> 5) & 63) * 255 / 63);
        p[2] = uint8_t((c & 31) * 255 / 31);
        p[3] = 255;
    };
    expand(c0, pal[0]);
    expand(c1, pal[1]);
    for (int i = 0; i < 3; ++i) {
        if (c0 > c1 || !bc1) {
            pal[2][i] = uint8_t((2 * pal[0][i] + pal[1][i]) / 3);
            pal[3][i] = uint8_t((pal[0][i] + 2 * pal[1][i]) / 3);
        } else {
            pal[2][i] = uint8_t((pal[0][i] + pal[1][i]) / 2);
            pal[3][i] = 0;
        }
    }
    pal[2][3] = 255;
    pal[3][3] = (c0 > c1 || !bc1) ? 255 : 0;
    uint32_t idx = uint32_t(b[4] | b[5] << 8 | b[6] << 16 | b[7] << 24);
    for (int p = 0; p < 16; ++p) std::memcpy(out[p], pal[(idx >> (2 * p)) & 3], 4);
}

}  // namespace

DdsImage DecodeToBgra(const DdsImage& in) {
    const auto& mip = in.mips.front();
    DdsImage out;
    out.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    out.width = mip.width;
    out.height = mip.height;
    out.mips.push_back({mip.width, mip.height, mip.width * 4, 0});
    out.pixels.assign(size_t{mip.width} * mip.height * 4, 0);
    auto put = [&](uint32_t x, uint32_t y, const uint8_t rgba[4]) {
        if (x >= mip.width || y >= mip.height) return;
        uint8_t* p = &out.pixels[(size_t{y} * mip.width + x) * 4];
        const unsigned a = rgba[3];  // premultiply for Direct2D
        p[0] = uint8_t(rgba[2] * a / 255);
        p[1] = uint8_t(rgba[1] * a / 255);
        p[2] = uint8_t(rgba[0] * a / 255);
        p[3] = uint8_t(a);
    };
    const uint8_t* src = in.pixels.data() + mip.offset;
    if (in.format == DXGI_FORMAT_B8G8R8A8_UNORM || in.format == DXGI_FORMAT_R8G8B8A8_UNORM) {
        bool bgra = in.format == DXGI_FORMAT_B8G8R8A8_UNORM;
        for (uint32_t y = 0; y < mip.height; ++y)
            for (uint32_t x = 0; x < mip.width; ++x) {
                const uint8_t* s = src + size_t{y} * mip.rowPitch + 4 * x;
                uint8_t rgba[4] = {bgra ? s[2] : s[0], s[1], bgra ? s[0] : s[2], s[3]};
                put(x, y, rgba);
            }
        return out;
    }
    const bool bc1 = in.format == DXGI_FORMAT_BC1_UNORM;
    const uint32_t blockBytes = bc1 ? 8 : 16;
    for (uint32_t by = 0; by < (mip.height + 3) / 4; ++by)
        for (uint32_t bx = 0; bx < (mip.width + 3) / 4; ++bx) {
            const uint8_t* b = src + size_t{by} * mip.rowPitch + size_t{bx} * blockBytes;
            uint8_t px[16][4];
            ColorBlock(bc1 ? b : b + 8, bc1, px);
            if (in.format == DXGI_FORMAT_BC2_UNORM) {
                for (int p = 0; p < 16; ++p) px[p][3] = uint8_t(((b[p / 2] >> (4 * (p & 1))) & 15) * 17);
            } else if (in.format == DXGI_FORMAT_BC3_UNORM) {
                uint8_t a[8] = {b[0], b[1]};
                for (int i = 2; i < 8; ++i)
                    a[i] = b[0] > b[1] ? uint8_t(((8 - i) * b[0] + (i - 1) * b[1]) / 7)
                           : i < 6     ? uint8_t(((6 - i) * b[0] + (i - 1) * b[1]) / 5)
                                       : uint8_t(i == 6 ? 0 : 255);
                uint64_t bits = 0;
                for (int i = 0; i < 6; ++i) bits |= uint64_t(b[2 + i]) << (8 * i);
                for (int p = 0; p < 16; ++p) px[p][3] = a[(bits >> (3 * p)) & 7];
            }
            for (int p = 0; p < 16; ++p) put(bx * 4 + p % 4, by * 4 + p / 4, px[p]);
        }
    return out;
}

void Ui::Init() {
    Check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf()), "D2D1CreateFactory");
    Check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                              reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())),
          "DWriteCreateFactory");
}

void Ui::Attach(IDXGISwapChain* swap) {
    ComPtr<IDXGISurface> surface;
    Check(swap->GetBuffer(0, IID_PPV_ARGS(&surface)), "GetBuffer(DXGI surface)");
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    Check(d2d_->CreateDxgiSurfaceRenderTarget(surface.Get(), &props, &rt_), "CreateDxgiSurfaceRenderTarget");
    bitmaps_.clear();
    dc_.Reset();
    rt_.As(&dc_);  // Direct2D 1.1 device context (Windows 8+): effects for filters / blend modes
    layers_.clear();
}

void Ui::Detach() {
    bitmaps_.clear();
    layers_.clear();
    dc_.Reset();
    movieCache_.clear();
    glyphs_.clear();
    rt_.Reset();
}

void Ui::SetImage(const std::string& id, const DdsImage& image, bool keyBlack) {
    DdsImage bgra = DecodeToBgra(image);
    if (keyBlack)  // e.g. now_pict*: the tilted photo sits on opaque black
        for (size_t i = 0; i < bgra.pixels.size(); i += 4)
            if (bgra.pixels[i] < 6 && bgra.pixels[i + 1] < 6 && bgra.pixels[i + 2] < 6)
                std::memset(&bgra.pixels[i], 0, 4);
    images_[id] = std::move(bgra);
    bitmaps_.erase(id);
}

ID2D1Bitmap* Ui::Bitmap(const std::string& id) {
    if (auto it = bitmaps_.find(id); it != bitmaps_.end()) return it->second.Get();
    auto img = images_.find(id);
    if (img == images_.end() || !rt_) return nullptr;
    ComPtr<ID2D1Bitmap> bmp;
    auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    Check(rt_->CreateBitmap(D2D1::SizeU(img->second.width, img->second.height), img->second.pixels.data(),
                            img->second.width * 4, &props, &bmp),
          "CreateBitmap");
    return (bitmaps_[id] = bmp).Get();
}

std::wstring Ui::FontFor(const std::string& lang) {
    if (lang == "jp") return L"Yu Gothic UI";
    if (lang == "kr") return L"Malgun Gothic";
    if (lang == "ch") return L"Microsoft JhengHei UI";
    return L"Segoe UI";
}

void Ui::DrawRich(const std::wstring& markup, const std::wstring& font, float size, D2D1_RECT_F box,
                  D2D1_COLOR_F color, DWRITE_TEXT_ALIGNMENT align) {
    auto runs = ParseMarkup(markup);
    std::wstring text;
    for (const auto& r : runs) text += r.text;
    ComPtr<IDWriteTextFormat> format;
    Check(dwrite_->CreateTextFormat(font.c_str(), nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                    DWRITE_FONT_STRETCH_NORMAL, size, L"", &format),
          "CreateTextFormat");
    format->SetTextAlignment(align);
    ComPtr<IDWriteTextLayout> layout;
    Check(dwrite_->CreateTextLayout(text.c_str(), UINT32(text.size()), format.Get(), box.right - box.left,
                                    box.bottom - box.top, &layout),
          "CreateTextLayout");
    UINT32 pos = 0;
    std::vector<ComPtr<ID2D1SolidColorBrush>> keep;
    for (const auto& r : runs) {
        DWRITE_TEXT_RANGE range{pos, UINT32(r.text.size())};
        if (r.color) {
            ComPtr<ID2D1SolidColorBrush> b;
            rt_->CreateSolidColorBrush(Rgb(r.color), &b);
            layout->SetDrawingEffect(b.Get(), range);
            keep.push_back(b);
        }
        if (r.size > 0) layout->SetFontSize(size * r.size / 18.0f, range);  // markup sizes assume an 18px base
        pos += range.length;
    }
    ComPtr<ID2D1SolidColorBrush> shadow, brush;
    rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.6f), &shadow);
    rt_->CreateSolidColorBrush(color, &brush);
    rt_->DrawTextLayout(D2D1::Point2F(box.left + 2, box.top + 2), layout.Get(), shadow.Get());
    rt_->DrawTextLayout(D2D1::Point2F(box.left, box.top), layout.Get(), brush.Get());
}

void Ui::DrawLoading(const StringTable& strings, const std::string& lang, const std::wstring& tipText, float seconds) {
    if (!rt_) return;
    const D2D1_SIZE_F sz = rt_->GetSize();
    const float s = sz.height / 720.0f;  // layout authored for 1280x720
    rt_->BeginDraw();
    ComPtr<ID2D1GradientStopCollection> stops;
    D2D1_GRADIENT_STOP gs[2] = {{0, Rgb(0x1b2a3a)}, {1, Rgb(0x05070a)}};
    rt_->CreateGradientStopCollection(gs, 2, &stops);
    ComPtr<ID2D1LinearGradientBrush> bg;
    rt_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, sz.height)),
                                   stops.Get(), &bg);
    rt_->FillRectangle(D2D1::RectF(0, 0, sz.width, sz.height), bg.Get());

    if (ID2D1Bitmap* photo = Bitmap("photo")) {  // tilted gameplay photo from UI_common
        float side = 470 * s, x = sz.width * 0.5f - side * 0.5f, y = 40 * s;
        rt_->DrawBitmap(photo, D2D1::RectF(x, y, x + side, y + side), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    const std::wstring font = FontFor(lang);
    // Tip panel
    ComPtr<ID2D1SolidColorBrush> panel, edge;
    rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.55f), &panel);
    rt_->CreateSolidColorBrush(Rgb(0xf08020), &edge);
    D2D1_RECT_F box = D2D1::RectF(140 * s, 540 * s, sz.width - 140 * s, 650 * s);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(box, 10 * s, 10 * s), panel.Get());
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(box, 10 * s, 10 * s), edge.Get(), 2 * s);
    if (!tipText.empty())
        DrawRich(tipText, font, 20 * s, D2D1::RectF(box.left + 24 * s, box.top + 16 * s, box.right - 24 * s, box.bottom),
                 Rgb(0xffffff), DWRITE_TEXT_ALIGNMENT_LEADING);
    // "Loading..." with the dots animated
    std::wstring label = strings.Get("TXCDI00002");
    if (label.size() > 3 && label.compare(label.size() - 3, 3, L"...") == 0) {  // languages using "..."
        while (!label.empty() && label.back() == L'.') label.pop_back();
        label.append(size_t(seconds * 2) % 4, L'.');
    }
    DrawRich(label, font, 30 * s, D2D1::RectF(sz.width - 420 * s, 664 * s, sz.width - 40 * s, 710 * s),
             Rgb(0xffd040), DWRITE_TEXT_ALIGNMENT_TRAILING);
    Check(rt_->EndDraw(), "EndDraw");
}

// Overhead names (OBSERVED in Revival: own name yellow, allies blue, enemies red above the head, a small HP bar above
// a damaged fighter's name; work/claude/goal/clone/rv_s4.png, rv_r5.png). The native renderer, font and exact sizes
// are not recovered: Segoe UI semibold 14 px (at 720p) with a dark shadow, bar 44 x 5 (rebuild policy).
// Lightning Strike marker: the blast radius (H_lightning_strike radius_ 480) as a ring on the ground with a small centre
// mark. The native marker's art is not in the data (no cursor effect in PlayerEffectParam): a yellow-white ring is an
// ESTIMATE of its look.
void Ui::DrawGroundMarker(const std::vector<D2D1_POINT_2F>& ring, D2D1_POINT_2F centre, uint32_t color) {
    if (!rt_ || ring.size() < 3) return;
    ComPtr<ID2D1Factory> factory;
    rt_->GetFactory(&factory);
    ComPtr<ID2D1PathGeometry> path;
    if (FAILED(factory->CreatePathGeometry(&path))) return;
    ComPtr<ID2D1GeometrySink> sink;
    path->Open(&sink);
    sink->BeginFigure(ring[0], D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLines(ring.data() + 1, UINT32(ring.size() - 1));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    rt_->BeginDraw();
    ComPtr<ID2D1SolidColorBrush> fill, edge, glow;
    const float r = ((color >> 16) & 255) / 255.0f, g = ((color >> 8) & 255) / 255.0f, b = (color & 255) / 255.0f;
    rt_->CreateSolidColorBrush(D2D1::ColorF(r, g, b, 0.18f), &fill);
    rt_->CreateSolidColorBrush(D2D1::ColorF(std::min(1.0f, r + 0.1f), std::min(1.0f, g + 0.1f), std::min(1.0f, b + 0.1f), 0.95f), &edge);
    rt_->CreateSolidColorBrush(D2D1::ColorF(r, g, b, 0.45f), &glow);
    rt_->FillGeometry(path.Get(), fill.Get());
    rt_->DrawGeometry(path.Get(), glow.Get(), 7);
    rt_->DrawGeometry(path.Get(), edge.Get(), 2.5f);
    rt_->FillEllipse(D2D1::Ellipse(centre, 5, 3), edge.Get());
    Check(rt_->EndDraw(), "EndDraw");
}

void Ui::DrawNameTags(const std::vector<NameTag>& tags) {
    if (!rt_ || tags.empty()) return;
    const D2D1_SIZE_F sz = rt_->GetSize();
    const float k = sz.height / 720.0f;
    rt_->BeginDraw();
    ComPtr<ID2D1SolidColorBrush> back, fill, frame;
    rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.55f), &back);
    rt_->CreateSolidColorBrush(Rgb(0xf05a28), &fill);
    rt_->CreateSolidColorBrush(D2D1::ColorF(0.85f, 0.85f, 0.85f, 0.9f), &frame);
    for (const NameTag& t : tags) {
        const float w = 240 * k, h = 22 * k;
        DrawRich(t.name, L"Segoe UI", 14 * k, D2D1::RectF(t.x - w / 2, t.y - h, t.x + w / 2, t.y), Rgb(t.color),
                 DWRITE_TEXT_ALIGNMENT_CENTER);
        if (t.hp >= 0) {
            const float bw = 44 * k, bh = 5 * k, by = t.y - h - bh - 2 * k;
            const D2D1_RECT_F r = D2D1::RectF(t.x - bw / 2, by, t.x + bw / 2, by + bh);
            rt_->FillRectangle(r, back.Get());
            rt_->FillRectangle(D2D1::RectF(r.left, r.top, r.left + bw * std::clamp(t.hp, 0.0f, 1.0f), r.bottom), fill.Get());
            rt_->DrawRectangle(r, frame.Get(), 1);
        }
    }
    Check(rt_->EndDraw(), "EndDraw");
}

void Ui::DrawPlay(const std::wstring& status, const std::wstring& center, const std::vector<MapMarker>& markers) {
    if (!rt_) return;
    const D2D1_SIZE_F sz = rt_->GetSize();
    rt_->BeginDraw();
    if (ID2D1Bitmap* map = minimapInMovie_ ? nullptr : Bitmap("minimap")) {
        // Show the central 60% of the 1024x1024 minimap (the island incl. both castles); markers outside are clipped.
        constexpr float lo = 0.2f, span = 0.6f;
        float side = std::min(sz.width, sz.height) * 0.36f, x0 = sz.width - side - 12, y0 = 100;
        const bool circle = mapR_ > 0;  // inside the original HUD's map frame (ours: its rotation / zoom open)
        if (circle) {
            const float k = sz.height / 720.0f;
            side = 2 * mapR_ * k, x0 = mapCx_ * k - mapR_ * k, y0 = mapCy_ * k - mapR_ * k;
        }
        const D2D1_RECT_F dst = D2D1::RectF(x0, y0, x0 + side, y0 + side);
        const D2D1_SIZE_F b = map->GetSize();
        ComPtr<ID2D1EllipseGeometry> round;
        ComPtr<ID2D1Layer> layer;
        if (circle) {
            ComPtr<ID2D1Factory> factory;
            rt_->GetFactory(&factory);
            factory->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(x0 + side / 2, y0 + side / 2), side / 2, side / 2),
                                           &round);
            rt_->CreateLayer(&layer);
            rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), round.Get()), layer.Get());
        }
        rt_->PushAxisAlignedClip(dst, D2D1_ANTIALIAS_MODE_ALIASED);
        // Image uv -> screen: the fixed island view, or the player-centred rotated view (circle mode only).
        const bool view = circle && viewSpan_ > 0;
        const float cx = x0 + side / 2, cy = y0 + side / 2;
        auto toScreen = [&](float u, float v) {
            if (!view) return D2D1::Point2F(x0 + (u - lo) / span * side, y0 + (v - lo) / span * side);
            const float dx = (u - viewU_) / viewSpan_ * side, dy = (v - viewV_) / viewSpan_ * side;
            const float c = std::cos(viewAngle_), s = std::sin(viewAngle_);
            return D2D1::Point2F(cx + dx * c - dy * s, cy + dx * s + dy * c);
        };
        if (view) {
            D2D1_MATRIX_3X2_F saved;
            rt_->GetTransform(&saved);
            const D2D1_MATRIX_3X2_F m = D2D1::Matrix3x2F::Translation(-viewU_ * b.width, -viewV_ * b.height) *
                                        D2D1::Matrix3x2F::Scale(side / (viewSpan_ * b.width), side / (viewSpan_ * b.height)) *
                                        D2D1::Matrix3x2F::Rotation(viewAngle_ * 57.29578f) * D2D1::Matrix3x2F::Translation(cx, cy);
            rt_->SetTransform(m * saved);
            rt_->DrawBitmap(map, D2D1::RectF(0, 0, b.width, b.height), 0.9f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            rt_->SetTransform(saved);
        } else {
            rt_->DrawBitmap(map, dst, 0.9f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                            D2D1::RectF(b.width * lo, b.height * lo, b.width * (lo + span), b.height * (lo + span)));
        }
        for (const auto& m : markers) {
            const D2D1_POINT_2F pt = toScreen(m.u, m.v);
            const float px = pt.x, py = pt.y;
            ComPtr<ID2D1SolidColorBrush> fill, rim;
            rt_->CreateSolidColorBrush(Rgb(m.color), &fill);
            rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.8f), &rim);
            const D2D1_ELLIPSE e = D2D1::Ellipse(D2D1::Point2F(px, py), m.radius, m.radius);
            rt_->FillEllipse(e, fill.Get());
            rt_->DrawEllipse(e, rim.Get(), 1);
        }
        rt_->PopAxisAlignedClip();
        if (circle) {
            rt_->PopLayer();  // the HUD movie's own frame surrounds it
        } else {
            ComPtr<ID2D1SolidColorBrush> edge;
            rt_->CreateSolidColorBrush(Rgb(0xf08020), &edge);
            rt_->DrawRectangle(dst, edge.Get(), 2);
        }
    }
    DrawRich(status, L"Segoe UI", 15, D2D1::RectF(12, 8, sz.width - 12, 90), Rgb(0xffffff),
             DWRITE_TEXT_ALIGNMENT_LEADING);
    if (!center.empty()) {
        D2D1_RECT_F box = D2D1::RectF(sz.width * 0.5f - 230, sz.height * 0.5f - 120, sz.width * 0.5f + 230,
                                      sz.height * 0.5f + 120);
        ComPtr<ID2D1SolidColorBrush> panel, edge;
        rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.6f), &panel);
        rt_->CreateSolidColorBrush(Rgb(0xf08020), &edge);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(box, 10, 10), panel.Get());
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(box, 10, 10), edge.Get(), 2);
        DrawRich(center, L"Segoe UI", 20, D2D1::RectF(box.left + 24, box.top + 16, box.right - 24, box.bottom - 8),
                 Rgb(0xffffff), DWRITE_TEXT_ALIGNMENT_LEADING);
    }
    Check(rt_->EndDraw(), "EndDraw");
}

void Ui::DrawTitle(const std::wstring& menu, const std::wstring& footer) {
    if (!rt_) return;
    const D2D1_SIZE_F sz = rt_->GetSize();
    const float s = sz.height / 720.0f;  // layout authored for 1280x720 (new layout; art from UI_crosstitle/UI_Logo)
    rt_->BeginDraw();
    rt_->Clear(Rgb(0x0b1420));
    if (ID2D1Bitmap* bg = Bitmap("title_bg")) {  // crosstitle_I1A 2048x1024: fill, keep aspect
        const D2D1_SIZE_F b = bg->GetSize();
        const float k = std::max(sz.width / b.width, sz.height / b.height);
        const float w = b.width * k, h = b.height * k;
        rt_->DrawBitmap(bg, D2D1::RectF((sz.width - w) / 2, (sz.height - h) / 2, (sz.width + w) / 2, (sz.height + h) / 2),
                        1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    if (ID2D1Bitmap* logo = Bitmap("logo")) {  // Logo_I4 1024x256
        const float w = 640 * s, h = 160 * s;
        rt_->DrawBitmap(logo, D2D1::RectF((sz.width - w) / 2, 30 * s, (sz.width + w) / 2, 30 * s + h), 1.0f,
                        D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    ComPtr<ID2D1SolidColorBrush> panel, edge;
    rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.6f), &panel);
    rt_->CreateSolidColorBrush(Rgb(0xf08020), &edge);
    D2D1_RECT_F box = D2D1::RectF(sz.width / 2 - 300 * s, 330 * s, sz.width / 2 + 300 * s, 600 * s);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(box, 12 * s, 12 * s), panel.Get());
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(box, 12 * s, 12 * s), edge.Get(), 2 * s);
    DrawRich(menu, L"Segoe UI", 26 * s, D2D1::RectF(box.left + 30 * s, box.top + 20 * s, box.right - 30 * s, box.bottom),
             Rgb(0xffffff), DWRITE_TEXT_ALIGNMENT_LEADING);
    DrawRich(footer, L"Segoe UI", 16 * s, D2D1::RectF(20 * s, sz.height - 40 * s, sz.width - 20 * s, sz.height - 8 * s),
             Rgb(0xd0d0d0), DWRITE_TEXT_ALIGNMENT_CENTER);
    Check(rt_->EndDraw(), "EndDraw");
}

void Ui::DrawStatus(const std::wstring& text) {
    if (!rt_) return;
    rt_->BeginDraw();
    DrawRich(text, L"Segoe UI", 15, D2D1::RectF(12, 8, rt_->GetSize().width - 12, 60), Rgb(0xffffff),
             DWRITE_TEXT_ALIGNMENT_LEADING);
    Check(rt_->EndDraw(), "EndDraw");
}

}  // namespace hw
