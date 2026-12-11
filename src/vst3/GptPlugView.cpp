// =============================================================================
//  HEM-13-CLEANER (GPT version) - plug-in editor (see GptPlugView.hpp)
// =============================================================================
#ifdef _WIN32
#include "GptPlugView.hpp"
#include "GptVst3.hpp"

#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <string>

using namespace Steinberg;

namespace hemgpt {
namespace {
using namespace Gdiplus;

constexpr UINT_PTR kTimer = 1;
constexpr int kStatusH = 24;
constexpr int kDefaultW = 1254, kDefaultH = 706 + kStatusH;   // 75 % of the 1672 x 941 plate
constexpr wchar_t kClassName[] = L"HEM13CleanerGptPlugView";

std::wstring ww(std::string_view x) { return {x.begin(), x.end()}; }

std::filesystem::path resourceDir() {
    HMODULE mod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&resourceDir), &mod);
    wchar_t buf[32768]{};
    const DWORD n = GetModuleFileNameW(mod, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0 || n >= std::size(buf)) return {};
    // <bundle>.vst3/Contents/x86_64-win/<name>.vst3  ->  <bundle>.vst3/Contents/Resources
    return std::filesystem::path(buf).parent_path().parent_path() / L"Resources";
}

int gdiplusUsers = 0;
ULONG_PTR gdiplusToken = 0;
bool gdiplusAcquire() {
    if (gdiplusUsers++ == 0) {
        GdiplusStartupInput input;
        if (GdiplusStartup(&gdiplusToken, &input, nullptr) != Ok) { gdiplusUsers = 0; return false; }
    }
    return true;
}
void gdiplusRelease() {
    if (gdiplusUsers > 0 && --gdiplusUsers == 0) GdiplusShutdown(gdiplusToken);
}

} // namespace

struct GptViewImpl {
    GptEffect& fx;
    HWND hwnd = nullptr;
    std::unique_ptr<Bitmap> plate, atlas;
    hem::Meters meters{};
    unsigned selected = 0;
    int hover = -1, drag = -1, startY = 0;
    float initial = 0;
    float scale = 1, ox = 0, oy = 0;

    explicit GptViewImpl(GptEffect& f) : fx(f) {}

    RectF rect(const hem::Slot& s) const {
        return {ox + scale * static_cast<float>(s.x), oy + scale * static_cast<float>(s.y),
                scale * static_cast<float>(s.w), scale * static_cast<float>(s.h)};
    }
    int hit(int px, int py) const {
        for (unsigned i = 0; i < hem::slots.size(); ++i) {
            const auto r = rect(hem::slots[i]);
            const float fx2 = static_cast<float>(px), fy2 = static_cast<float>(py);
            if (fx2 >= r.X && fx2 < r.GetRight() && fy2 >= r.Y && fy2 < r.GetBottom()) return static_cast<int>(i);
        }
        return -1;
    }
    unsigned stemFor(unsigned slot) const { return isPerStem(slot) ? selected : 0; }
    float value(unsigned slot) const { return fx.edit().get(slot, selected); }

    void text(Graphics& g, const std::wstring& s, RectF r, float size, Color c, bool vertical = false) {
        FontFamily family(L"Segoe UI");
        Font font(&family, std::clamp(size, 7.f, 17.f), FontStyleRegular, UnitPixel);
        SolidBrush ink(c);
        StringFormat fmt;
        fmt.SetAlignment(StringAlignmentCenter);
        fmt.SetLineAlignment(StringAlignmentCenter);
        fmt.SetTrimming(StringTrimmingEllipsisCharacter);
        if (vertical) {
            const auto state = g.Save();
            g.TranslateTransform(r.X + r.Width * .5f, r.Y + r.Height * .5f);
            g.RotateTransform(-90.f);
            g.DrawString(s.c_str(), -1, &font, RectF(-r.Height * .5f, -r.Width * .5f, r.Height, r.Width), &fmt, &ink);
            g.Restore(state);
        } else {
            g.DrawString(s.c_str(), -1, &font, r, &fmt, &ink);
        }
    }
    void sprite(Graphics& g, std::string_view id, RectF box, float angle = 0, float brightness = 1.f) {
        if (!atlas) return;
        for (const auto& a : hem::sprites) {
            if (a.id != id) continue;
            const auto state = g.Save();
            g.TranslateTransform(box.X + box.Width * .5f, box.Y + box.Height * .5f);
            g.RotateTransform(angle);
            RectF r(-box.Width * .5f, -box.Height * .5f, box.Width, box.Height);
            ImageAttributes attr;
            if (brightness != 1.f) {
                const ColorMatrix m{{{brightness, 0, 0, 0, 0}, {0, brightness, 0, 0, 0}, {0, 0, brightness, 0, 0},
                                     {0, 0, 0, 1, 0}, {0, 0, 0, 0, 1}}};
                attr.SetColorMatrix(&m);
            }
            g.DrawImage(atlas.get(), r, static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.w),
                        static_cast<float>(a.h), UnitPixel, brightness == 1.f ? nullptr : &attr);
            g.Restore(state);
            break;
        }
    }
    void fill(Graphics& g, RectF r, Color c) { SolidBrush b(c); g.FillRectangle(&b, r); }
    void drawMeter(Graphics& g, const hem::Slot& s, RectF r, float q) {
        sprite(g, s.sprite, r);
        const bool vert = s.sprite == "meter_v";
        const bool phase = s.sprite == "correlation";
        r.Inflate(-r.Width * .12f, -r.Height * .18f);
        if (phase) {
            if (meters.valid[selected]) {
                const float x = r.X + (std::clamp(q, -1.f, 1.f) + 1.f) * .5f * r.Width;
                fill(g, {x - 1, r.Y, 2, r.Height}, Color(255, 236, 184, 72));
            }
            return;
        }
        const int n = vert ? 11 : s.sprite == "meter_gr" ? 8 : 12;
        const int count = static_cast<int>(std::ceil(std::clamp(q, 0.f, 1.f) * static_cast<float>(n)));
        for (int i = 0; i < count; ++i) {
            const auto color = i < n * 2 / 3 ? Color(255, 54, 214, 230) : i < n - 1 ? Color(255, 255, 180, 55) : Color(255, 241, 93, 60);
            const float fi = static_cast<float>(i), fn = static_cast<float>(n);
            if (vert) { const float h = r.Height / fn; fill(g, {r.X, r.GetBottom() - (fi + 1) * h, r.Width, h * .58f}, color); }
            else { const float w = r.Width / fn; fill(g, {r.X + fi * w, r.Y, w * .66f, r.Height}, color); }
        }
    }
    float readDisplay(unsigned id) const {
        if (id < kCleanupBegin) return meters.level[id / hem::stemSlots];
        const auto s = hem::slots[id].id;
        if (s == "mcra.reduction") return meters.reduction[selected][0];
        if (s == "deess.reduction") return meters.reduction[selected][1];
        if (s == "limiter.reduction") return meters.reduction[selected][2];
        const auto a = meters.sensors[selected];
        if (s == "sensor.noise.meter") return a[0] <= 0 ? 0 : std::clamp((80 + 20 * std::log10(a[0])) / 80, 0.f, 1.f);
        if (s == "sensor.echo.meter") return a[1] / 2000;
        if (s == "sensor.shimmer.meter") return a[2];
        if (s == "sensor.phase.meter") return a[3];
        if (s == "sensor.click.meter") return a[4];
        return 0;
    }
    static float angle(float v, const hem::Slot& s) {
        if (v == s.neutral) return 0;
        return v < s.neutral ? -130 * (s.neutral - v) / (s.neutral - s.min) : 130 * (v - s.neutral) / (s.max - s.neutral);
    }

    void paint(HDC dc) {
        RECT rc;
        GetClientRect(hwnd, &rc);
        const int w = rc.right - rc.left, h = rc.bottom - rc.top;
        if (w <= 0 || h <= kStatusH) return;
        Bitmap buffer(w, h, PixelFormat32bppPARGB);
        Graphics g(&buffer);
        g.Clear(Color(255, 8, 8, 10));
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        const float fw = static_cast<float>(w), fh = static_cast<float>(h - kStatusH);
        scale = std::min(fw / hem::plateWidth, fh / hem::plateHeight);
        ox = (fw - scale * hem::plateWidth) * .5f;
        oy = (fh - scale * hem::plateHeight) * .5f;
        if (plate) g.DrawImage(plate.get(), RectF(ox, oy, scale * hem::plateWidth, scale * hem::plateHeight));
        else text(g, L"Faceplate art missing from the plug-in bundle (Contents\\Resources).", {0, 0, fw, fh}, 16, Color(255, 241, 93, 60));

        for (unsigned i = 0; i < hem::slots.size(); ++i) {
            const auto& s = hem::slots[i];
            const auto b = rect(s);
            const float v = value(i);
            if (s.kind == "knob") sprite(g, s.sprite, b, angle(v, s));
            else if (s.kind == "toggle") {
                sprite(g, s.sprite, b, v > .5f && s.sprite == "toggle" ? 180.f : 0.f);
                if (v > .5f) { Pen line(Color(255, 48, 213, 233), 1.f); g.DrawRectangle(&line, b); }
            } else if (s.kind == "meter") drawMeter(g, s, b, readDisplay(i));
            else if (s.kind == "vu") {
                const float m = meters.master[s.id == "master.vu_left" ? 0 : 1];
                sprite(g, "vu", b, 0.f, m > 0.f ? 1.f : .43f);
                RectF p = b;
                p.Width = b.Width * .60f; p.Height = b.Height * .09f;
                const auto state = g.Save();
                const float px = b.X + b.Width * .50f, py = b.Y + b.Height * .86f;
                g.TranslateTransform(px, py);
                g.RotateTransform(-40 + 75 * std::clamp(m, 0.f, 1.f));
                g.TranslateTransform(-px, -py);
                p.X = px - p.Width; p.Y = py - p.Height * .5f;
                sprite(g, "needle", p);
                g.Restore(state);
                sprite(g, "pivot", {px - 1.8f, py - 1.8f, 3.6f, 3.6f});
            } else if (s.kind == "advisor") {
                text(g, ww(hem::advisorText(meters.advice)), b, scale * 11.5f, Color(255, 218, 229, 234));
            } else if (s.kind == "input") {
                const unsigned ch = i / hem::stemSlots;
                wchar_t label[24];
                std::swprintf(label, 24, L"STEM %02u", ch + 1);
                text(g, label, b, scale * 10.f, Color(255, 152, 227, 239), true);
                if (ch == selected) { Pen p(Color(255, 28, 148, 167), 1.f); g.DrawRectangle(&p, b); }
            } else if (s.kind == "select") {
                text(g, hem::presetNames[static_cast<unsigned>(std::clamp(v, 0.f, 2.f))], b, scale * 10.f, Color(255, 205, 218, 225), true);
            } else if (s.kind == "value") {
                const float a = fx.edit().get(static_cast<unsigned>(hem::slotIndex("notch.frequency")), selected);
                if (a != s.neutral) text(g, std::to_wstring(static_cast<int>(a)), b, scale * 11.f, Color(255, 157, 222, 236));
            }
        }
        wchar_t stemLabel[64];
        std::swprintf(stemLabel, 64, L"Editing stem %02u.  ", selected + 1);
        std::wstring status = std::wstring(stemLabel) +
            L"Click a stem's black slot to pick which stem the cleanup knobs edit.  Drag or wheel a knob; right-click resets.";
        if (hover >= 0) {
            const auto& s = hem::slots[static_cast<unsigned>(hover)];
            if (s.kind == "knob") {
                wchar_t num[64]{};
                std::swprintf(num, 64, L"%.2f", static_cast<double>(value(static_cast<unsigned>(hover))));
                status = std::wstring(stemLabel) + ww(s.id) + L": " + num + L" " + ww(s.unit) + L"    |    drag or mouse wheel; right-click to reset";
            } else if (s.kind == "select") {
                status = std::wstring(stemLabel) + L"Click to cycle this stem's NEUTRAL, VOCAL or REPAIR preset.";
            }
        }
        text(g, status, {5, static_cast<float>(h - kStatusH), fw - 10, static_cast<float>(kStatusH - 1)}, 12, Color(255, 210, 219, 224));
        Graphics target(dc);
        target.DrawImage(&buffer, 0, 0);
    }

    void click(int x, int y, bool right) {
        const int k = hit(x, y);
        if (k < 0) return;
        const unsigned id = static_cast<unsigned>(k);
        const auto& s = hem::slots[id];
        if (id < kCleanupBegin) { selected = id / hem::stemSlots; fx.selectStem(selected); }
        if (s.kind == "select") {
            const unsigned v = right ? 0u : (static_cast<unsigned>(value(id)) + 1u) % 3u;
            fx.applyPreset(selected, v);
        } else if (s.kind == "toggle") {
            fx.setValue(id, stemFor(id), right ? s.neutral : 1 - value(id));
        } else if (s.kind == "knob") {
            if (right) fx.setValue(id, stemFor(id), s.neutral);
            else {
                drag = k; startY = y; initial = value(id);
                fx.beginGesture(id, stemFor(id));
                SetCapture(hwnd);
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void endDrag() {
        if (drag < 0) return;
        const unsigned id = static_cast<unsigned>(drag);
        drag = -1;
        fx.endGesture(id, stemFor(id));
    }

    LRESULT message(UINT m, WPARAM w, LPARAM l) {
        switch (m) {
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: InvalidateRect(hwnd, nullptr, FALSE); return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_TIMER:
            if (w == kTimer) { meters = fx.latestMeters(); InvalidateRect(hwnd, nullptr, FALSE); }
            return 0;
        case WM_MOUSEMOVE: {
            hover = hit(GET_X_LPARAM(l), GET_Y_LPARAM(l));
            if (drag >= 0 && (w & MK_LBUTTON)) {
                const unsigned id = static_cast<unsigned>(drag);
                const auto& s = hem::slots[id];
                const float v = initial + static_cast<float>(startY - GET_Y_LPARAM(l)) * (s.max - s.min) / 150.f;
                fx.performGesture(id, stemFor(id), std::clamp(v, s.min, s.max));
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(hwnd, &pt);
            const int k = hit(pt.x, pt.y);
            if (k >= 0 && hem::slots[static_cast<unsigned>(k)].kind == "knob") {
                const unsigned id = static_cast<unsigned>(k);
                const auto& s = hem::slots[id];
                const float v = value(id) + (s.max - s.min) * static_cast<float>(GET_WHEEL_DELTA_WPARAM(w)) / 12000.f;
                fx.setValue(id, stemFor(id), std::clamp(v, s.min, s.max));
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONDOWN: SetFocus(hwnd); click(GET_X_LPARAM(l), GET_Y_LPARAM(l), false); return 0;
        case WM_RBUTTONDOWN: click(GET_X_LPARAM(l), GET_Y_LPARAM(l), true); return 0;
        case WM_LBUTTONUP: if (drag >= 0) ReleaseCapture(); endDrag(); return 0;
        case WM_CAPTURECHANGED: endDrag(); return 0;
        default: break;
        }
        return DefWindowProcW(hwnd, m, w, l);
    }

    static LRESULT CALLBACK route(HWND h, UINT m, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<GptViewImpl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (m == WM_NCCREATE) {
            self = static_cast<GptViewImpl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return self ? self->message(m, w, l) : DefWindowProcW(h, m, w, l);
    }
};

GptPlugView::GptPlugView(GptEffect& fx) : CPluginView(nullptr), fx_(fx) {
    ViewRect r(0, 0, kDefaultW, kDefaultH);
    setRect(r);
}

GptPlugView::~GptPlugView() {
    if (impl_) removed();
}

tresult PLUGIN_API GptPlugView::isPlatformTypeSupported(FIDString type) {
    return type && std::strcmp(type, kPlatformTypeHWND) == 0 ? kResultTrue : kResultFalse;
}

tresult PLUGIN_API GptPlugView::attached(void* parent, FIDString type) {
    if (isPlatformTypeSupported(type) != kResultTrue || !parent) return kResultFalse;
    if (impl_) return kResultFalse;
    if (!gdiplusAcquire()) return kResultFalse;
    impl_ = new GptViewImpl(fx_);
    const auto dir = resourceDir();
    impl_->plate = std::make_unique<Bitmap>((dir / L"faceplate.png").c_str());
    impl_->atlas = std::make_unique<Bitmap>((dir / L"control_atlas.png").c_str());
    if (impl_->plate->GetLastStatus() != Ok) impl_->plate.reset();
    if (impl_->atlas->GetLastStatus() != Ok) impl_->atlas.reset();

    HINSTANCE inst = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&GptViewImpl::route), &inst);
    WNDCLASSW c{};
    c.lpfnWndProc = GptViewImpl::route;
    c.hInstance = inst;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpszClassName = kClassName;
    if (!RegisterClassW(&c) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        delete impl_; impl_ = nullptr; gdiplusRelease();
        return kResultFalse;
    }
    const ViewRect r = getRect();
    HWND hwnd = CreateWindowExW(0, kClassName, L"HEM-13-CLEANER GPT", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                0, 0, r.getWidth(), r.getHeight(), static_cast<HWND>(parent), nullptr, inst, impl_);
    if (!hwnd) {
        delete impl_; impl_ = nullptr; gdiplusRelease();
        return kResultFalse;
    }
    SetTimer(hwnd, kTimer, 40, nullptr);
    return CPluginView::attached(parent, type);
}

tresult PLUGIN_API GptPlugView::removed() {
    if (impl_) {
        if (impl_->hwnd) {
            KillTimer(impl_->hwnd, kTimer);
            impl_->endDrag();
            SetWindowLongPtrW(impl_->hwnd, GWLP_USERDATA, 0);
            DestroyWindow(impl_->hwnd);
        }
        impl_->plate.reset();
        impl_->atlas.reset();
        delete impl_;
        impl_ = nullptr;
        gdiplusRelease();
    }
    return CPluginView::removed();
}

tresult PLUGIN_API GptPlugView::onSize(ViewRect* newSize) {
    if (newSize && impl_ && impl_->hwnd)
        SetWindowPos(impl_->hwnd, nullptr, 0, 0, newSize->getWidth(), newSize->getHeight(), SWP_NOZORDER | SWP_NOMOVE);
    return CPluginView::onSize(newSize);
}

tresult PLUGIN_API GptPlugView::checkSizeConstraint(ViewRect* rect) {
    if (!rect) return kResultFalse;
    rect->right = rect->left + std::max<int32>(rect->getWidth(), 627);
    rect->bottom = rect->top + std::max<int32>(rect->getHeight(), 353 + kStatusH);
    return kResultTrue;
}

} // namespace hemgpt
#endif
