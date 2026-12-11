#include "hem13/ui/SoftRaster.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

#include "stb_image.h"
#include "stb_image_write.h"

namespace hem13::ui {
namespace {
inline int ch(std::uint32_t p, int i) { return static_cast<int>((p >> (8 * i)) & 0xFFu); }
inline std::uint32_t pack(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(std::clamp(r, 0, 255)) | (static_cast<std::uint32_t>(std::clamp(g, 0, 255)) << 8) |
           (static_cast<std::uint32_t>(std::clamp(b, 0, 255)) << 16) | (static_cast<std::uint32_t>(std::clamp(a, 0, 255)) << 24);
}
inline std::uint32_t over(std::uint32_t src, std::uint32_t dst) {   // premultiplied source-over
    const int a = ch(src, 3);
    if (a == 255) return src;
    if (a == 0 && (src & 0x00FFFFFFu) == 0) return dst;
    const int ia = 255 - a;
    return pack(ch(src, 0) + (ch(dst, 0) * ia + 127) / 255, ch(src, 1) + (ch(dst, 1) * ia + 127) / 255,
                ch(src, 2) + (ch(dst, 2) * ia + 127) / 255, a + (ch(dst, 3) * ia + 127) / 255);
}
inline std::uint32_t modulate(std::uint32_t p, std::uint32_t t) {
    if (t == 0xFFFFFFFFu) return p;
    return pack(ch(p, 0) * ch(t, 0) / 255, ch(p, 1) * ch(t, 1) / 255, ch(p, 2) * ch(t, 2) / 255, ch(p, 3) * ch(t, 3) / 255);
}
inline std::uint32_t scaleAlpha(std::uint32_t p, float k) {
    if (k >= 1.0f) return p;
    const int m = static_cast<int>(k * 256.0f);
    return pack(ch(p, 0) * m >> 8, ch(p, 1) * m >> 8, ch(p, 2) * m >> 8, ch(p, 3) * m >> 8);
}
std::uint32_t bilinear(const Image& im, float u, float v) {    // u,v in pixels (centre-based)
    u -= 0.5f; v -= 0.5f;
    const int x0 = static_cast<int>(std::floor(u)), y0 = static_cast<int>(std::floor(v));
    const float fx = u - static_cast<float>(x0), fy = v - static_cast<float>(y0);
    auto at = [&](int x, int y) -> std::uint32_t {
        if (x < 0 || y < 0 || x >= im.w || y >= im.h) return 0u;
        return im.px[static_cast<std::size_t>(y) * im.w + x];
    };
    const std::uint32_t a = at(x0, y0), b = at(x0 + 1, y0), c = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
    int out[4];
    for (int i = 0; i < 4; ++i) {
        const float top = static_cast<float>(ch(a, i)) + (static_cast<float>(ch(b, i)) - static_cast<float>(ch(a, i))) * fx;
        const float bot = static_cast<float>(ch(c, i)) + (static_cast<float>(ch(d, i)) - static_cast<float>(ch(c, i))) * fx;
        out[i] = static_cast<int>(top + (bot - top) * fy + 0.5f);
    }
    return pack(out[0], out[1], out[2], out[3]);
}
} // namespace

bool loadPng(const std::string& path, Image& out, bool premul, bool despill, std::string* err) {
    int w = 0, h = 0, n = 0;
    unsigned char* data = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (!data) { if (err) *err = std::string("cannot load ") + path + ": " + (stbi_failure_reason() ? stbi_failure_reason() : "?"); return false; }
    out.w = w; out.h = h; out.px.resize(static_cast<std::size_t>(w) * h);
    for (std::size_t i = 0; i < out.px.size(); ++i) {
        int r = data[4 * i], g = data[4 * i + 1], b = data[4 * i + 2], a = data[4 * i + 3];
        if (despill && a > 0) {   // green-screen spill suppression on keyed edges
            const int lim = std::max(r, b);
            if (g > lim) g = lim + (a == 255 ? (g - lim) / 4 : 0);
        }
        if (premul) { r = r * a / 255; g = g * a / 255; b = b * a / 255; }
        out.px[i] = pack(r, g, b, a);
    }
    stbi_image_free(data);
    return true;
}

bool savePng(const std::string& path, const Image& img, std::string* err) {
    std::vector<unsigned char> rgba(img.px.size() * 4);
    for (std::size_t i = 0; i < img.px.size(); ++i) {   // un-premultiply for a standard PNG
        const std::uint32_t p = img.px[i];
        const int a = ch(p, 3);
        for (int c = 0; c < 3; ++c) rgba[4 * i + c] = static_cast<unsigned char>(a ? std::min(255, ch(p, c) * 255 / a) : 0);
        rgba[4 * i + 3] = static_cast<unsigned char>(a);
    }
    if (!stbi_write_png(path.c_str(), img.w, img.h, 4, rgba.data(), img.w * 4)) { if (err) *err = "cannot write " + path; return false; }
    return true;
}

Image downscale(const Image& src, int w, int h) {
    Image d; d.w = w; d.h = h; d.px.resize(static_cast<std::size_t>(w) * h);
    const double fx = static_cast<double>(src.w) / w, fy = static_cast<double>(src.h) / h;
    for (int y = 0; y < h; ++y) {
        const int y0 = static_cast<int>(y * fy), y1 = std::max(y0 + 1, static_cast<int>((y + 1) * fy));
        for (int x = 0; x < w; ++x) {
            const int x0 = static_cast<int>(x * fx), x1 = std::max(x0 + 1, static_cast<int>((x + 1) * fx));
            std::uint32_t acc[4] = {0, 0, 0, 0}, cnt = 0;
            for (int yy = y0; yy < std::min(y1, src.h); ++yy)
                for (int xx = x0; xx < std::min(x1, src.w); ++xx) {
                    const std::uint32_t p = src.px[static_cast<std::size_t>(yy) * src.w + xx];
                    for (int c = 0; c < 4; ++c) acc[c] += static_cast<std::uint32_t>(ch(p, c));
                    ++cnt;
                }
            if (!cnt) cnt = 1;
            d.px[static_cast<std::size_t>(y) * w + x] = pack(static_cast<int>(acc[0] / cnt), static_cast<int>(acc[1] / cnt),
                                                             static_cast<int>(acc[2] / cnt), static_cast<int>(acc[3] / cnt));
        }
    }
    return d;
}

bool Atlas::load(const std::string& sheetPng, std::string* err) {
    Image sheet;
    if (!loadPng(sheetPng, sheet, true, true, err)) return false;
    buildFromImage(std::move(sheet));
    return true;
}

void Atlas::buildFromImage(Image sheet) {
    mips_.clear();
    mips_.push_back(std::move(sheet));
    for (int l = 1; l < 4; ++l) {
        const Image& p = mips_.back();
        mips_.push_back(downscale(p, std::max(1, p.w / 2), std::max(1, p.h / 2)));
    }
}

void SoftRaster::setBackground(const Image& face, int outW, int outH) {
    bg_ = (face.w == outW && face.h == outH) ? face : downscale(face, outW, outH);
    fb_ = bg_;
    sx_ = static_cast<float>(outW) / static_cast<float>(kFaceW);
    sy_ = static_cast<float>(outH) / static_cast<float>(kFaceH);
}

void SoftRaster::beginFrame() { fb_.px = bg_.px; }

void SoftRaster::drawSolid(const Instance& in) {
    const float x0 = in.x * sx_, y0 = in.y * sy_, x1 = (in.x + in.w) * sx_, y1 = (in.y + in.h) * sy_;
    const int ix0 = std::max(0, static_cast<int>(std::floor(x0))), iy0 = std::max(0, static_cast<int>(std::floor(y0)));
    const int ix1 = std::min(fb_.w, static_cast<int>(std::ceil(x1))), iy1 = std::min(fb_.h, static_cast<int>(std::ceil(y1)));
    for (int y = iy0; y < iy1; ++y) {
        const float cy = std::min(y1, static_cast<float>(y + 1)) - std::max(y0, static_cast<float>(y));
        for (int x = ix0; x < ix1; ++x) {
            const float cx = std::min(x1, static_cast<float>(x + 1)) - std::max(x0, static_cast<float>(x));
            const float cov = std::clamp(cx * cy, 0.0f, 1.0f);
            auto& d = fb_.px[static_cast<std::size_t>(y) * fb_.w + x];
            d = over(scaleAlpha(in.tint, cov), d);
        }
    }
}

void SoftRaster::drawSegments(const Instance& in) {
    const int n = std::max(1, in.segments);
    const float gap = 0.18f;
    const int lit = static_cast<int>(std::lround(std::clamp(in.fill, 0.0f, 1.0f) * n));
    for (int i = 0; i < n; ++i) {
        const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(n);
        Instance s; s.kind = InstKind::Solid;
        const std::uint32_t on = t >= in.highAt ? in.colHigh : (t >= in.midAt ? in.colMid : in.colLow);
        s.tint = i < lit ? on : in.colOff;
        if (in.vertical) {
            const float seg = in.h / static_cast<float>(n);
            s.x = in.x; s.w = in.w; s.h = seg * (1.0f - gap); s.y = in.y + in.h - seg * static_cast<float>(i + 1) + seg * gap * 0.5f;
        } else {
            const float seg = in.w / static_cast<float>(n);
            s.y = in.y; s.h = in.h; s.w = seg * (1.0f - gap); s.x = in.x + seg * static_cast<float>(i) + seg * gap * 0.5f;
        }
        drawSolid(s);
    }
}

void SoftRaster::draw(const Atlas& atlas, const Instance& in) {
    if (in.kind == InstKind::Solid) { drawSolid(in); return; }
    if (in.kind == InstKind::Segments) { drawSegments(in); return; }
    if (in.sprite < 0 || in.sprite >= kNumSprites || !atlas.ok()) return;
    const SpriteDef& sp = kSprites[in.sprite];
    // dest geometry in framebuffer pixels
    const float dw = in.w * sx_, dh = in.h * sy_;
    const float px = (in.x + in.w * in.pivotX) * sx_, py = (in.y + in.h * in.pivotY) * sy_;
    const float minif = std::max(static_cast<float>(sp.w) / std::max(dw, 1.0f), static_cast<float>(sp.h) / std::max(dh, 1.0f));
    int lvl = 0;
    while (lvl + 1 < atlas.levels() && minif >= static_cast<float>(2 << lvl)) ++lvl;
    const Image& src = atlas.level(lvl);
    const float ls = 1.0f / static_cast<float>(1 << lvl);
    const float ca = std::cos(in.angle), sa = std::sin(in.angle);
    // bounding box of the rotated rect
    const float rx[4] = {in.x * sx_, (in.x + in.w) * sx_, (in.x + in.w) * sx_, in.x * sx_};
    const float ry[4] = {in.y * sy_, in.y * sy_, (in.y + in.h) * sy_, (in.y + in.h) * sy_};
    float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (int i = 0; i < 4; ++i) {
        const float dx = rx[i] - px, dy = ry[i] - py;
        const float X = px + dx * ca - dy * sa, Y = py + dx * sa + dy * ca;
        bx0 = std::min(bx0, X); by0 = std::min(by0, Y); bx1 = std::max(bx1, X); by1 = std::max(by1, Y);
    }
    const int ix0 = std::max(0, static_cast<int>(std::floor(bx0))), iy0 = std::max(0, static_cast<int>(std::floor(by0)));
    const int ix1 = std::min(fb_.w, static_cast<int>(std::ceil(bx1)) + 1), iy1 = std::min(fb_.h, static_cast<int>(std::ceil(by1)) + 1);
    const float x0 = in.x * sx_, y0 = in.y * sy_;
    for (int y = iy0; y < iy1; ++y) {
        for (int x = ix0; x < ix1; ++x) {
            // inverse rotate the pixel centre into the unrotated dest rect
            const float dx = static_cast<float>(x) + 0.5f - px, dy = static_cast<float>(y) + 0.5f - py;
            const float ux = px + dx * ca + dy * sa - x0, uy = py - dx * sa + dy * ca - y0;
            if (ux < -0.5f || uy < -0.5f || ux > dw + 0.5f || uy > dh + 0.5f) continue;
            float u = ux / dw, v = uy / dh;
            if (in.flipY) v = 1.0f - v;
            const float su = (static_cast<float>(sp.x) + u * static_cast<float>(sp.w)) * ls;
            const float sv = (static_cast<float>(sp.y) + v * static_cast<float>(sp.h)) * ls;
            // clamp sampling to the sprite's own crop so neighbours never bleed in
            const float cu = std::clamp(su, (static_cast<float>(sp.x) + 0.5f) * ls, (static_cast<float>(sp.x + sp.w) - 0.5f) * ls);
            const float cv = std::clamp(sv, (static_cast<float>(sp.y) + 0.5f) * ls, (static_cast<float>(sp.y + sp.h) - 0.5f) * ls);
            std::uint32_t s = bilinear(src, cu, cv);
            if (!(s >> 24)) continue;
            s = modulate(s, in.tint);
            auto& d = fb_.px[static_cast<std::size_t>(y) * fb_.w + x];
            d = over(s, d);
        }
    }
}

} // namespace hem13::ui
