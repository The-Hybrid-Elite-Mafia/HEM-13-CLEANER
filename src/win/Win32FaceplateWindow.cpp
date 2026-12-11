// =============================================================================
//  HEM-13-CLEANER — Win32FaceplateWindow.cpp   (Windows only)
// =============================================================================
#ifdef _WIN32
#include "Win32FaceplateWindow.hpp"
#include <windowsx.h>
#include <algorithm>
#include <cstring>

namespace hem13::win {
namespace {
constexpr UINT_PTR kTimerId = 0x4E13;
constexpr wchar_t kClassName[] = L"HEM13FaceplateView";

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
HINSTANCE moduleInstance() {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&moduleInstance), &m);
    return m;
}
} // namespace

FaceplateWindow::FaceplateWindow(RackController& ctl, Host* host) : ctl_(ctl), host_(host), inter_(ctl) {
    QueryPerformanceFrequency(&freq_);
}
FaceplateWindow::~FaceplateWindow() { destroy(); }

std::string FaceplateWindow::loadAssets(const std::wstring& dir) {
    std::string err;
    const std::string d = narrow(dir);
    if (!ui::loadPng(d + "/faceplate.png", face_, true, false, &err)) return "faceplate.png: " + err;
    if (!atlas_.load(d + "/parts_sheet.png", &err)) return "parts_sheet.png: " + err;
    assetsOk_ = true;
    if (w_ > 0 && h_ > 0) raster_.setBackground(face_, w_, h_);
    return {};
}

HWND FaceplateWindow::create(HWND parent, int x, int y, int w, int h) {
    const HINSTANCE inst = moduleInstance();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    if (!GetClassInfoExW(inst, kClassName, &wc)) {
        wc = WNDCLASSEXW{};
        wc.cbSize = sizeof wc;
        wc.style = CS_DBLCLKS | CS_OWNDC;
        wc.lpfnWndProc = &FaceplateWindow::wndProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32649));   // IDC_HAND
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);
    }
    hwnd_ = CreateWindowExW(0, kClassName, L"HEM-13-CLEANER", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, x, y, w, h, parent, nullptr, inst, this);
    if (hwnd_) {
        resize(w, h);
        QueryPerformanceCounter(&lastTick_);
        SetTimer(hwnd_, kTimerId, 33, nullptr);
    }
    return hwnd_;
}

void FaceplateWindow::destroy() {
    if (!hwnd_) return;
    KillTimer(hwnd_, kTimerId);
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
}

void FaceplateWindow::setBounds(int x, int y, int w, int h) {
    if (hwnd_) MoveWindow(hwnd_, x, y, w, h, TRUE);
}

void FaceplateWindow::resize(int w, int h) {
    w = std::max(w, 64); h = std::max(h, 36);
    if (w == w_ && h == h_) return;
    w_ = w; h_ = h;
    if (assetsOk_) raster_.setBackground(face_, w_, h_);
    bgra_.assign(static_cast<std::size_t>(w_) * static_cast<std::size_t>(h_), 0xFF100D0Bu);
}

void FaceplateWindow::renderFrame() {
    if (!assetsOk_ || w_ <= 0) return;
    plate_.render(raster_, atlas_, ctl_.params(), ctl_.meters(), ctl_.advisor());
    const ui::Image& f = raster_.frame();
    const std::size_t n = std::min(bgra_.size(), f.px.size());
    for (std::size_t i = 0; i < n; ++i) {           // RGBA bytes (0xAABBGGRR) -> BGRA bytes (0xAARRGGBB)
        const std::uint32_t p = f.px[i];
        bgra_[i] = (p & 0xFF00FF00u) | ((p & 0x000000FFu) << 16) | ((p & 0x00FF0000u) >> 16);
    }
}

void FaceplateWindow::toFace(LPARAM lp, float& fx, float& fy) const {
    fx = static_cast<float>(GET_X_LPARAM(lp)) * static_cast<float>(kFaceW) / static_cast<float>(std::max(w_, 1));
    fy = static_cast<float>(GET_Y_LPARAM(lp)) * static_cast<float>(kFaceH) / static_cast<float>(std::max(h_, 1));
}

ui::Modifiers FaceplateWindow::mods(WPARAM wp, bool right, bool dbl) const {
    ui::Modifiers m;
    m.shift = (wp & MK_SHIFT) != 0 || (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    m.ctrl = (wp & MK_CONTROL) != 0 || (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    m.right = right; m.dbl = dbl;
    return m;
}

LRESULT CALLBACK FaceplateWindow::wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        reinterpret_cast<FaceplateWindow*>(cs->lpCreateParams)->hwnd_ = h;
    }
    auto* self = reinterpret_cast<FaceplateWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!self) return DefWindowProcW(h, msg, wp, lp);
    return self->handle(msg, wp, lp);
}

LRESULT FaceplateWindow::handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        resize(LOWORD(lp), HIWORD(lp));
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    case WM_TIMER: {
        if (wp != kTimerId) break;
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        const double dt = freq_.QuadPart ? static_cast<double>(now.QuadPart - lastTick_.QuadPart) / static_cast<double>(freq_.QuadPart) : 0.033;
        lastTick_ = now;
        ctl_.poll(std::clamp(dt, 0.0, 0.25));
        if (host_) host_->onFrame();
        renderFrame();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd_, &ps);
        if (assetsOk_ && !bgra_.empty()) {
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = w_;
            bi.bmiHeader.biHeight = -h_;              // top-down
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(dc, 0, 0, w_, h_, 0, 0, w_, h_, bgra_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        } else {
            RECT rc; GetClientRect(hwnd_, &rc);
            HBRUSH b = CreateSolidBrush(RGB(0x0B, 0x0D, 0x10));
            FillRect(dc, &rc, b); DeleteObject(b);
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(0xFF, 0x8C, 0x00));
            const char* msgTxt = "HEM-13-CLEANER: faceplate assets not found (assets/faceplate.png, assets/parts_sheet.png)";
            TextOutA(dc, 16, 16, msgTxt, static_cast<int>(std::strlen(msgTxt)));
        }
        if (!status_.empty()) {
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(0x00, 0xF0, 0xFF));
            TextOutA(dc, 8, h_ - 20, status_.c_str(), static_cast<int>(status_.size()));
        }
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        SetFocus(hwnd_);
        float fx, fy; toFace(lp, fx, fy);
        inter_.mouseDown(fx, fy, mods(wp, msg == WM_RBUTTONDOWN, msg == WM_LBUTTONDBLCLK));
        if (msg != WM_RBUTTONDOWN) { SetCapture(hwnd_); dragging_ = true; }
        renderFrame(); InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (dragging_) {
            float fx, fy; toFace(lp, fx, fy);
            inter_.mouseDrag(fx, fy, mods(wp, false, false));
            renderFrame(); InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (dragging_) { inter_.mouseUp(); ReleaseCapture(); dragging_ = false; }
        return 0;
    case WM_CAPTURECHANGED:
        if (dragging_) { inter_.mouseUp(); dragging_ = false; }
        return 0;
    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd_, &pt);
        const float fx = static_cast<float>(pt.x) * static_cast<float>(kFaceW) / static_cast<float>(std::max(w_, 1));
        const float fy = static_cast<float>(pt.y) * static_cast<float>(kFaceH) / static_cast<float>(std::max(h_, 1));
        inter_.wheel(fx, fy, static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / static_cast<float>(WHEEL_DELTA), mods(GET_KEYSTATE_WPARAM(wp), false, false));
        renderFrame(); InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }
    case WM_GETDLGCODE: return DLGC_WANTALLKEYS;
    case WM_KEYDOWN: {
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0, ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (host_ && host_->onKey(wp, shift, ctrl)) return 0;
        if (wp == VK_F5 || (ctrl && wp == '0')) {
            if (host_) host_->onResetAllZero();
            renderFrame(); InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        break;
    }
    default: break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace hem13::win
#endif // _WIN32
