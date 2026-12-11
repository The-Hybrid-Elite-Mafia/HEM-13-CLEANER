// =============================================================================
//  HEM-13-CLEANER — Win32FaceplateWindow.hpp   (Windows only)
//  A plain Win32 window that shows the manifest-driven faceplate:
//    * software instanced-quad renderer (SoftRaster) -> 32-bit DIB -> StretchDIBits
//    * 30 Hz timer: RackController::poll (meters + advisor) and redraw
//    * mouse -> ui::Interactor (drag knobs, click switches/badges/names,
//      double-click or right-click = reset that control to its zero value)
//    * F5 or Ctrl+0 -> RESET_ALL_ZERO (host callback)
//  Used by both the standalone app (top-level window) and the VST3 editor (child).
// =============================================================================
#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "hem13/RackController.hpp"
#include "hem13/ui/Faceplate.hpp"
#include "hem13/ui/SoftRaster.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace hem13::win {

class FaceplateWindow {
public:
    struct Host {
        virtual ~Host() = default;
        virtual void onResetAllZero() = 0;
        virtual bool onKey(WPARAM /*vk*/, bool /*shift*/, bool /*ctrl*/) { return false; }   // true = handled
        virtual void onFrame() {}                                                           // 30 Hz, UI thread
    };
    static constexpr int kFaceW = 3840, kFaceH = 2160;

    FaceplateWindow(RackController& ctl, Host* host);
    ~FaceplateWindow();
    FaceplateWindow(const FaceplateWindow&) = delete;
    FaceplateWindow& operator=(const FaceplateWindow&) = delete;

    // assetDir holds faceplate.png and parts_sheet.png. Returns "" on success.
    std::string loadAssets(const std::wstring& assetDir);
    // child=true: WS_CHILD inside parent (VST3 editor). child=false: client area of `parent`
    // is NOT used; a top-level window is not created here (the standalone owns its frame
    // and creates this as a child of it).
    HWND create(HWND parent, int x, int y, int w, int h);
    void destroy();
    void setBounds(int x, int y, int w, int h);
    HWND hwnd() const noexcept { return hwnd_; }
    void setStatusLine(const std::string& s) { status_ = s; }

private:
    static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);
    void resize(int w, int h);
    void renderFrame();
    void toFace(LPARAM lp, float& fx, float& fy) const;
    ui::Modifiers mods(WPARAM wp, bool right, bool dbl) const;

    RackController& ctl_;
    Host* host_;
    ui::Interactor inter_;
    ui::Image face_;
    ui::Atlas atlas_;
    ui::SoftRaster raster_;
    ui::Faceplate plate_;
    std::vector<std::uint32_t> bgra_;
    HWND hwnd_ = nullptr;
    int w_ = 0, h_ = 0;
    bool assetsOk_ = false, dragging_ = false;
    std::string status_;
    LARGE_INTEGER lastTick_{}, freq_{};
};

} // namespace hem13::win
#endif // _WIN32
