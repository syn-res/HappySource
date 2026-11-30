// Rebuilt UI layer (replaces Scaleform): Direct2D/DirectWrite drawn over the 3D view, using
// the game's own UI textures and localized strings. Layouts are new; see docs/UI_REBUILD.md.
#pragma once

#include <d2d1.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "dds.h"
#include "sgfx.h"
#include "sgfx_player.h"
#include "strings.h"

namespace hw {

using Microsoft::WRL::ComPtr;

DdsImage DecodeToBgra(const DdsImage& image);  // top mip, premultiplied B8G8R8A8

class Ui {
public:
    void Init();
    void Attach(IDXGISwapChain* swap);  // call after (re)creating the back buffer
    void Detach();                      // call before ResizeBuffers
    void SetImage(const std::string& id, const DdsImage& image, bool keyBlack = false);
    // Draws the "Now Loading" screen: photo, animated label and a gameplay tip.
    // tipText: the tip with [action] tokens already expanded to key names (KeyBindings::Expand).
    void DrawLoading(const StringTable& strings, const std::string& lang, const std::wstring& tipText, float seconds);
    // Title screen: UI_crosstitle background ("title_bg"), UI_Logo ("logo"), a menu panel and a footer line.
    void DrawTitle(const std::wstring& menu, const std::wstring& footer);
    // Small status overlay for the model viewer.
    void DrawStatus(const std::wstring& text);
    // Minimap marker: map pixel position (0..1 of the "minimap" image), colour 0xRRGGBB, radius in screen pixels.
    struct MapMarker {
        float u, v;
        unsigned color;
        float radius;
    };
    // Play mode: multi-line status at the top, optional centred panel (respawn menu), and the stage minimap
    // ("minimap" image) with markers in the top-right corner when the image is set.
    struct NameTag {          // overhead fighter label at a screen point (bottom centre of the name)
        float x = 0, y = 0;
        std::wstring name;
        uint32_t color = 0xffffff;
        float hp = -1;        // HP fraction for the bar above the name; < 0 = no bar
    };
    void DrawNameTags(const std::vector<NameTag>& tags);
    // An area-spell marker on the ground: the projected blast ring and its centre (screen pixels).
    void DrawGroundMarker(const std::vector<D2D1_POINT_2F>& ring, D2D1_POINT_2F centre, uint32_t color = 0xfff0a0);
    void DrawPlay(const std::wstring& status, const std::wstring& center, const std::vector<MapMarker>& markers = {});
    // Minimap inside a circle (the original HUD's map frame), in 1280x720 stage pixels; radius <= 0 = our square.
    void SetMinimapCircle(float cx, float cy, float r) { mapCx_ = cx, mapCy_ = cy, mapR_ = r; }
    void SetMinimapInMovie(bool on) { minimapInMovie_ = on; }  // the HUD movie draws the map and its icons
    // The original's player-centred, heading-rotated map (contract: BD8696.. flag 0 inserts -heading before the stage
    // affine; zoom = a scale ratio): centre (0..1 of the image), rotation (radians, screen clockwise) and the image
    // span shown across the circle's diameter. span <= 0 = the fixed whole-island view.
    void SetMinimapView(float cu, float cv, float angle, float span) { viewU_ = cu, viewV_ = cv, viewAngle_ = angle, viewSpan_ = span; }
    float mapCx_ = 0, mapCy_ = 0, mapR_ = 0;
    float viewU_ = 0.5f, viewV_ = 0.5f, viewAngle_ = 0, viewSpan_ = 0;  // SetMinimapView
    bool minimapInMovie_ = false;
    // Original GFx movies (sgfx.h), drawn by our own renderer (sgfx_draw.cpp) over the whole target.
    struct MovieState {
        const std::map<std::string, DdsImage>* atlases = nullptr;  // decoded (DecodeToBgra) DDS files by name
        std::map<std::string, int> frames;           // instance path (a.b.c) -> frame shown (default 0)
        std::map<std::string, std::wstring> text;    // instance path or variable name -> text (markup)
        std::set<std::string> hidden;                // instance paths not drawn
        const StringTable* strings = nullptr;        // GFx translation: text "$KEY" / "#KEY" -> localized string
        std::function<std::wstring(const std::wstring&)> expand;  // PC [action] tokens -> key names (KeyBindings)
        // $KEY translation override (KeyBindings::CustomizeText): true + text when the key is resolved natively.
        std::function<bool(const std::string&, std::wstring&)> translate;
        // <img src='name'> in text: exported symbols of a glyph library movie (UI_keyhelp2 keyhelp2.sgfx), with
        // keyboard aliases (button_a -> key_enter ...) applied when no pad is connected.
        const SgfxMovie* glyphs = nullptr;
        const std::map<std::string, DdsImage>* glyphAtlases = nullptr;
        std::map<std::string, std::string> glyphAlias;
        // The game's fonts by name (Font_<lang>.sgfx DefineFont3: "FOT-ComicReggae Std B", "FOT-Rowdy Std EB").
        // A text field whose font (or imported $Font placeholder) has this name is drawn with its glyph outlines.
        const std::map<std::string, const SgfxFont*>* fontLibrary = nullptr;
    };
    void DrawMovie(const SgfxMovie& movie, const MovieState& state, int frame);
    void DrawPlayer(const SgfxPlayer& player, const MovieState& state);  // live instance tree (sgfx_player.h)
    // An image under a movie, at a rectangle in that movie's stage units (the native's 3D previews behind menus).
    void DrawUnderlay(const SgfxMovie& movie, const DdsImage& image, const std::string& key, D2D1_RECT_F rect);
    // Shown size (pixels) of a text field's text in its original font (TextField.textWidth/textHeight); false when
    // no original font resolves.
    static bool MeasureText(const SgfxMovie& movie, const SgfxText& t, const std::wstring* runtimeText,
                            const MovieState& state, float& width, float& height);

private:
    ID2D1Bitmap* Bitmap(const std::string& id);
    void DrawRich(const std::wstring& markup, const std::wstring& font, float size, D2D1_RECT_F box,
                  D2D1_COLOR_F color, DWRITE_TEXT_ALIGNMENT align);
    static std::wstring FontFor(const std::string& lang);
    struct MovieCache {
        std::map<uint16_t, std::vector<ComPtr<ID2D1PathGeometry>>> geometry;  // per shape, one per fill
        std::map<uint16_t, ComPtr<ID2D1Bitmap>> bitmaps;                     // per (sub-)image id
        std::map<uint16_t, std::vector<uint8_t>> pixels;                     // their premultiplied BGRA pixels
        std::map<std::string, ComPtr<ID2D1Bitmap>> tinted;                   // colour-transformed copies
    };
    std::map<const SgfxMovie*, MovieCache> movieCache_;
    const std::vector<ComPtr<ID2D1PathGeometry>>& MovieGeometry(const SgfxMovie& movie, uint16_t id,
                                                                const SgfxShape& shape);
    void MovieShape(const SgfxMovie& movie, uint16_t id, const SgfxShape& shape, const D2D1_MATRIX_3X2_F& world,
                    const SgfxCxform& cx, const std::map<std::string, DdsImage>& atlases,
                    const std::vector<ComPtr<ID2D1PathGeometry>>* geomOverride = nullptr);
    std::vector<ComPtr<ID2D1PathGeometry>> BuildGeometry(const SgfxShape& shape);
    ID2D1Bitmap* MovieBitmap(const SgfxMovie& movie, uint16_t id, const std::map<std::string, DdsImage>& atlases);
    // Movie units per bitmap pixel of MovieBitmap(id): the image's declared size over its DDS size (1 when equal).
    D2D1_SIZE_F MovieBitmapScale(const SgfxMovie& movie, uint16_t id, const std::map<std::string, DdsImage>& atlases) const;
    ID2D1Bitmap* MovieBitmapTinted(const SgfxMovie& movie, uint16_t id, const std::map<std::string, DdsImage>& atlases,
                                   const SgfxCxform& cx);
    void MovieText(const SgfxText& t, const D2D1_MATRIX_3X2_F& world, const SgfxCxform& cx, const MovieState& state,
                   const std::string& path, const std::wstring* runtimeText = nullptr, const SgfxMovie* movie = nullptr);
    // Original-font text: our own layout over DefineFont3 outlines (advances, kerning, wrap, alignment, inline glyphs).
    struct InlineGlyph {
        ID2D1Bitmap* bitmap;
        float width, height, baseline;
        float hspace = 0;  // twips on each side
    };
    void GlyphText(const SgfxFont& font, const SgfxText& t, const std::wstring& plain, const std::vector<TextRun>& runs,
                   const std::vector<InlineGlyph>& inlines, float size, const D2D1_MATRIX_3X2_F& world, const SgfxCxform& cx);
    ID2D1PathGeometry* GlyphGeometry(const SgfxFont& font, int glyph);
    std::map<std::pair<const SgfxFont*, int>, ComPtr<ID2D1PathGeometry>> glyphGeometry_;
    void PlayerInstance(const SgfxPlayer& player, const SgfxInstance& inst, const SgfxMatrix& parent,
                        const SgfxCxform& pcx, const D2D1_MATRIX_3X2_F& view, const MovieState& state);
    void PlayerContent(const SgfxPlayer& player, const SgfxInstance& e, const SgfxMatrix& m, const SgfxCxform& cx,
                       const D2D1_MATRIX_3X2_F& view, const MovieState& state);
    // Filters (drop shadow / glow / blur) and the add blend mode: the instance is drawn into an offscreen layer and
    // composited through Direct2D effects (needs the render target's ID2D1DeviceContext; skipped without it).
    void PlayerEffects(const SgfxPlayer& player, const SgfxInstance& e, const SgfxMatrix& m, const SgfxCxform& cx,
                       const D2D1_MATRIX_3X2_F& view, const MovieState& state);
    ComPtr<ID2D1DeviceContext> dc_;
    std::vector<ComPtr<ID2D1Bitmap1>> layers_;  // offscreen layers, reused each frame
    size_t layersUsed_ = 0;
public:
    size_t blendsDrawn_ = 0;  // backdrop blends composited (multiply / screen / overlay ...), for logs and tests
    size_t filtersDrawn_ = 0; // filters applied (all kinds), for logs and tests
    std::map<std::string, Microsoft::WRL::ComPtr<ID2D1Bitmap>> looseBitmaps_;  // loadMovie images by atlas key
    size_t scale9BitmapShapes_ = 0;  // bitmap-filled shapes drawn nine-sliced (per cell), for logs and tests
    size_t scale9OutlineShapes_ = 0;  // vector shapes drawn nine-sliced (outline mapping)
    size_t tintedBitmaps_ = 0;        // bitmap fills drawn through a colour transform (CPU tint)
private:
    void MovieTimeline(const SgfxMovie& movie, const SgfxSprite& s, int frame, const SgfxMatrix& parent,
                       const SgfxCxform& pcx, const D2D1_MATRIX_3X2_F& view, const MovieState& state,
                       const std::string& path, int depthLimit);

    // A glyph library symbol rendered to a bitmap (2x its stage size); bounds receives its twips rectangle.
    ID2D1Bitmap* Glyph(const std::string& name, const MovieState& state, SgfxRect& bounds);
    bool SymbolBounds(const SgfxMovie& movie, uint16_t id, SgfxRect& out);
    std::map<std::string, std::pair<ComPtr<ID2D1Bitmap>, SgfxRect>> glyphs_;

    ComPtr<ID2D1Factory> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1RenderTarget> rt_;
    std::map<std::string, DdsImage> images_;            // decoded pixels, kept for re-attach
    std::map<std::string, ComPtr<ID2D1Bitmap>> bitmaps_;  // per render target
};

}  // namespace hw
