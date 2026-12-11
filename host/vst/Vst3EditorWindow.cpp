#include "vst/Vst3EditorWindow.hpp"

#ifdef _WIN32

#  ifndef WINVER
#    define WINVER 0x0A00          // Windows 10: per-monitor DPI functions
#  endif
#  ifndef _WIN32_WINNT
#    define _WIN32_WINNT 0x0A00
#  endif
#  include <windows.h>
#  include <ole2.h>

#  include "pluginterfaces/base/funknown.h"
#  include "pluginterfaces/gui/iplugview.h"
#  include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#  include "pluginterfaces/vst/ivsteditcontroller.h"

#  include <filesystem>

namespace hem::vst::detail {

namespace sb = Steinberg;
namespace sv = Steinberg::Vst;

namespace {

const wchar_t* const kWindowClassName = L"HemCleanerVst3Editor";

// Steinberg's COM-style interfaces have no virtual destructor by design; the
// window below is never deleted through its IPlugFrame side.
#  if defined(__GNUC__)
#    pragma GCC diagnostic push
#    pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
#  endif

// A top-level window that owns one plugin editor view. Everything here runs
// on the thread that opened it (the UI thread): the window procedure is
// called from that thread's message loop, never from the audio thread.
class Win32EditorWindow final : public EditorWindow, public sb::IPlugFrame {
public:
    Win32EditorWindow() = default;
    ~Win32EditorWindow() override { destroy(); }
    Win32EditorWindow(const Win32EditorWindow&)            = delete;
    Win32EditorWindow& operator=(const Win32EditorWindow&) = delete;

    bool isOpen() const noexcept override { return hwnd_ != nullptr; }

    bool open(sv::IEditController* controller, const std::string& title, std::string& error) {
        view_ = sb::owned(controller->createView(sv::ViewType::kEditor));
        if (!view_) {
            error = title + " has no editor.";
            return false;
        }
        if (view_->isPlatformTypeSupported(sb::kPlatformTypeHWND) != sb::kResultTrue) {
            error = title + ": the plugin's editor cannot be shown in a Windows window.";
            view_ = nullptr;
            return false;
        }
        if (!registerWindowClass()) {
            error = "Windows refused to register the plugin editor window class.";
            view_ = nullptr;
            return false;
        }
        // Plugins expect OLE (drag and drop, clipboard) on the UI thread.
        static thread_local bool oleReady = false;
        if (!oleReady) {
            OleInitialize(nullptr);
            oleReady = true;
        }

        resizable_ = view_->canResize() == sb::kResultTrue;
        style_     = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        if (resizable_) style_ |= WS_THICKFRAME | WS_MAXIMIZEBOX;
        exStyle_ = WS_EX_APPWINDOW;

        // Make this one window per-monitor DPI aware whatever the rest of
        // the process is, so the editor is sharp on high-DPI displays.
        const DPI_AWARENESS_CONTEXT previous =
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const std::wstring wideTitle = std::filesystem::path(
            std::u8string(reinterpret_cast<const char8_t*>(title.data()), title.size()))
                                           .wstring();
        hwnd_ = CreateWindowExW(exStyle_, kWindowClassName, wideTitle.c_str(), style_,
                                CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, nullptr, nullptr,
                                GetModuleHandleW(nullptr), this);
        if (previous != nullptr) SetThreadDpiAwarenessContext(previous);
        if (hwnd_ == nullptr) {
            error = "Windows could not create the plugin editor window.";
            view_ = nullptr;
            return false;
        }

        view_->setFrame(this);
        applyScaleFactor(GetDpiForWindow(hwnd_));

        sb::ViewRect size{0, 0, 640, 480};
        if (view_->getSize(&size) != sb::kResultTrue || size.getWidth() <= 0 ||
            size.getHeight() <= 0)
            size = sb::ViewRect{0, 0, 640, 480};
        setClientSize(size.getWidth(), size.getHeight());

        if (view_->attached(hwnd_, sb::kPlatformTypeHWND) != sb::kResultTrue) {
            error = title + ": the plugin failed to open its editor.";
            destroy();
            return false;
        }
        attached_ = true;
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        UpdateWindow(hwnd_);
        return true;
    }

    // ---- IPlugFrame: the plugin asks for a different editor size ----------
    sb::tresult PLUGIN_API resizeView(sb::IPlugView* view, sb::ViewRect* newSize) override {
        if (view == nullptr || newSize == nullptr || view != view_.get() || hwnd_ == nullptr)
            return sb::kInvalidArgument;
        if (resizing_) return sb::kResultTrue;
        resizing_ = true;
        setClientSize(newSize->getWidth(), newSize->getHeight());
        resizing_ = false;
        view->onSize(newSize);
        return sb::kResultTrue;
    }
    sb::tresult PLUGIN_API queryInterface(const sb::TUID interfaceId, void** obj) override {
        if (obj == nullptr) return sb::kInvalidArgument;
        if (sb::FUnknownPrivate::iidEqual(interfaceId, sb::IPlugFrame::iid) ||
            sb::FUnknownPrivate::iidEqual(interfaceId, sb::FUnknown::iid)) {
            *obj = static_cast<sb::IPlugFrame*>(this);
            return sb::kResultOk;
        }
        *obj = nullptr;
        return sb::kNoInterface;
    }
    // Owned by Vst3Plugin; the COM-style count is not used to delete it.
    sb::uint32 PLUGIN_API addRef() override { return 1; }
    sb::uint32 PLUGIN_API release() override { return 1; }

private:
    static bool registerWindowClass() {
        static bool registered = false;
        if (registered) return true;
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_DBLCLKS;
        wc.lpfnWndProc   = &Win32EditorWindow::windowProc;
        wc.hInstance     = GetModuleHandleW(nullptr);
        wc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));   // IDC_ARROW
        wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        wc.lpszClassName = kWindowClassName;
        registered = RegisterClassExW(&wc) != 0;
        return registered;
    }

    void applyScaleFactor(UINT dpi) {
        if (!view_) return;
        sb::FUnknownPtr<sb::IPlugViewContentScaleSupport> scale(view_);
        if (scale)
            scale->setContentScaleFactor(
                static_cast<sb::IPlugViewContentScaleSupport::ScaleFactor>(dpi) / 96.0f);
    }

    // Size the window so its inside (the part the plugin draws) is w x h.
    void setClientSize(int w, int h) {
        if (hwnd_ == nullptr) return;
        RECT rc{0, 0, w, h};
        AdjustWindowRectExForDpi(&rc, style_, FALSE, exStyle_, GetDpiForWindow(hwnd_));
        SetWindowPos(hwnd_, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void destroy() noexcept {
        if (view_) {
            if (attached_) view_->removed();
            view_->setFrame(nullptr);
            view_ = nullptr;
        }
        attached_ = false;
        if (hwnd_ != nullptr) {
            const HWND window = hwnd_;
            hwnd_ = nullptr;
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            DestroyWindow(window);
        }
    }

    LRESULT handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
            case WM_CLOSE:
                destroy();   // the user clicked [X]
                return 0;
            case WM_SIZE:
                if (attached_ && !resizing_ && wParam != SIZE_MINIMIZED && view_) {
                    sb::ViewRect r{0, 0, static_cast<sb::int32>(LOWORD(lParam)),
                                   static_cast<sb::int32>(HIWORD(lParam))};
                    view_->onSize(&r);
                }
                return 0;
            case WM_SIZING: {
                // Let the plugin veto sizes it cannot draw.
                if (!attached_ || !view_) break;
                RECT* const outer = reinterpret_cast<RECT*>(lParam);
                RECT frame{0, 0, 0, 0};
                AdjustWindowRectExForDpi(&frame, style_, FALSE, exStyle_,
                                         GetDpiForWindow(window));
                const int frameW = (frame.right - frame.left);
                const int frameH = (frame.bottom - frame.top);
                sb::ViewRect wanted{0, 0,
                                    static_cast<sb::int32>(outer->right - outer->left - frameW),
                                    static_cast<sb::int32>(outer->bottom - outer->top - frameH)};
                if (view_->checkSizeConstraint(&wanted) == sb::kResultTrue) {
                    outer->right  = outer->left + wanted.getWidth() + frameW;
                    outer->bottom = outer->top + wanted.getHeight() + frameH;
                }
                return TRUE;
            }
            case WM_DPICHANGED: {
                // Dragged to a monitor with a different scale.
                const UINT dpi = HIWORD(wParam);
                applyScaleFactor(dpi);
                const RECT* const suggested = reinterpret_cast<const RECT*>(lParam);
                SetWindowPos(window, nullptr, suggested->left, suggested->top, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                sb::ViewRect size{};
                if (view_ && view_->getSize(&size) == sb::kResultTrue && size.getWidth() > 0 &&
                    size.getHeight() > 0) {
                    resizing_ = true;
                    setClientSize(size.getWidth(), size.getHeight());
                    resizing_ = false;
                }
                return 0;
            }
            default:
                break;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam,
                                       LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const CREATESTRUCTW* const create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(window, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            return DefWindowProcW(window, message, wParam, lParam);
        }
        auto* const self =
            reinterpret_cast<Win32EditorWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self == nullptr || self->hwnd_ != window)
            return DefWindowProcW(window, message, wParam, lParam);
        return self->handle(window, message, wParam, lParam);
    }

    HWND                     hwnd_      = nullptr;
    sb::IPtr<sb::IPlugView>  view_;
    DWORD                    style_     = 0;
    DWORD                    exStyle_   = 0;
    bool                     attached_  = false;
    bool                     resizable_ = false;
    bool                     resizing_  = false;
};

#  if defined(__GNUC__)
#    pragma GCC diagnostic pop
#  endif

} // namespace

bool editorWindowsSupported() noexcept { return true; }

std::unique_ptr<EditorWindow> openEditorWindow(sv::IEditController* controller,
                                               const std::string& title, std::string& error) {
    if (controller == nullptr) {
        error = title + " has no editor.";
        return nullptr;
    }
    auto window = std::make_unique<Win32EditorWindow>();
    if (!window->open(controller, title, error)) return nullptr;
    return window;
}

} // namespace hem::vst::detail

#else // ---- every other platform -------------------------------------------

namespace hem::vst::detail {

bool editorWindowsSupported() noexcept { return false; }

std::unique_ptr<EditorWindow> openEditorWindow(Steinberg::Vst::IEditController*,
                                               const std::string&, std::string& error) {
    error = "Plugin editor windows are not supported on this platform (Windows only).";
    return nullptr;
}

} // namespace hem::vst::detail

#endif
