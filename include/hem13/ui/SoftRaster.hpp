// =============================================================================
//  HEM-13-CLEANER — ui/SoftRaster.hpp
//  Instanced-quad software rasterizer for the faceplate.
//
//  * Premultiplied-alpha RGBA8 everywhere (atlas, framebuffer, tints):
//        dst = src + dst * (1 - src.a)
//  * Each Instance is one quad: sprite UV rect from the manifest atlas, a
//    destination rect in faceplate pixels, rotation about a pivot (knob/needle
//    angle uniform), tint, vertical flip, or a procedural fill (meter fill /
//    segment count uniforms) or solid colour (text glyph quads).
//  * Bilinear sampling from a 4-level box-filtered mip chain (picked per quad
//    from the minification ratio) so large sprites scale down without aliasing.
//  The same Instance list is what a GPU backend would upload as an instance
//  buffer; the Win32 window blits this framebuffer directly.
// =============================================================================
#pragma once
#include "hem13/Manifest.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace hem13::ui {

struct Image {             // premultiplied RGBA8, row-major
    int w = 0, h = 0;
    std::vector<std::uint32_t> px;   // 0xAABBGGRR (little-endian RGBA bytes)
};

bool loadPng(const std::string& path, Image& out, bool premultiply, bool despillGreen, std::string* err = nullptr);
bool savePng(const std::string& path, const Image& img, std::string* err = nullptr);
Image downscale(const Image& src, int w, int h);   // area (box) filter, premultiplied-correct

inline constexpr std::uint32_t rgba(int r, int g, int b, int a) {   // straight -> premultiplied
    return static_cast<std::uint32_t>(r * a / 255) | (static_cast<std::uint32_t>(g * a / 255) << 8) |
           (static_cast<std::uint32_t>(b * a / 255) << 16) | (static_cast<std::uint32_t>(a) << 24);
}
// Locked HEM palette
inline constexpr std::uint32_t kObsidian = rgba(0x0B, 0x0D, 0x10, 255);
inline constexpr std::uint32_t kGunmetal = rgba(0x16, 0x1A, 0x20, 255);
inline constexpr std::uint32_t kTitanium = rgba(0x2A, 0x30, 0x3C, 255);
inline constexpr std::uint32_t kCyan = rgba(0x00, 0xF0, 0xFF, 255);
inline constexpr std::uint32_t kAmber = rgba(0xFF, 0x8C, 0x00, 255);
inline constexpr std::uint32_t kRed = rgba(0xFF, 0x2D, 0x2D, 255);
inline constexpr std::uint32_t kGreen = rgba(0x2E, 0xE6, 0x5A, 255);
inline constexpr std::uint32_t kWhite = rgba(0xFF, 0xFF, 0xFF, 255);
inline constexpr std::uint32_t kUnlit = rgba(0x30, 0x36, 0x40, 255);

enum class InstKind : std::uint8_t { Sprite, Solid, Segments };

struct Instance {
    InstKind kind = InstKind::Sprite;
    int sprite = kSprNone;
    float x = 0, y = 0, w = 0, h = 0;        // faceplate pixels
    float angle = 0;                          // radians, clockwise
    float pivotX = 0.5f, pivotY = 0.5f;       // relative to dest rect
    std::uint32_t tint = 0xFFFFFFFFu;         // premultiplied modulate
    bool flipY = false;
    // Segments uniforms
    int segments = 0;
    float fill = 0;                           // 0..1 lit fraction
    bool vertical = false;
    std::uint32_t colLow = kGreen, colMid = kAmber, colHigh = kRed, colOff = kUnlit;
    float midAt = 0.7f, highAt = 0.9f;
    int slot = -1;                            // manifest slot that produced it (debug / tests)
};

class Atlas {
public:
    bool load(const std::string& sheetPng, std::string* err = nullptr);
    void buildFromImage(Image sheet);
    const Image& level(int l) const { return mips_[l]; }
    int levels() const { return static_cast<int>(mips_.size()); }
    bool ok() const { return !mips_.empty(); }
private:
    std::vector<Image> mips_;
};

class SoftRaster {
public:
    // fb is sized to (outW, outH); faceplate is pre-scaled once.
    void setBackground(const Image& faceplate, int outW, int outH);
    void beginFrame();                                   // copy background into framebuffer
    void draw(const Atlas& atlas, const Instance& in);
    const Image& frame() const { return fb_; }
    float scale() const { return sx_; }
private:
    void drawSolid(const Instance& in);
    void drawSegments(const Instance& in);
    Image bg_, fb_;
    float sx_ = 1, sy_ = 1;
};

} // namespace hem13::ui
