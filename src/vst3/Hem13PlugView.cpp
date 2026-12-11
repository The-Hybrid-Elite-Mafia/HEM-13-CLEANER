// =============================================================================
//  HEM-13-CLEANER — Hem13PlugView.cpp   (VST3 editor, Windows only)
// =============================================================================
#ifdef _WIN32
#include "Hem13PlugView.hpp"
#include "Hem13Vst3.hpp"
#include "pluginterfaces/gui/iplugview.h"
#include <algorithm>
#include <cstring>
#include <filesystem>

using namespace Steinberg;

namespace hem13::vst {
namespace {
constexpr int kDefaultW = 1280, kDefaultH = 720;   // 16:9, same aspect as the 3840x2160 faceplate
ViewRect defaultRect() { return ViewRect(0, 0, kDefaultW, kDefaultH); }

std::wstring resourceDir() {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&resourceDir), &m);
    wchar_t path[MAX_PATH * 4] = {};
    GetModuleFileNameW(m, path, static_cast<DWORD>(std::size(path)));
    std::filesystem::path p(path);                       // ...\HEM13Cleaner.vst3\Contents\x86_64-win\HEM13Cleaner.vst3
    const auto bundleRes = p.parent_path().parent_path() / L"Resources";
    if (std::filesystem::exists(bundleRes / L"faceplate.png")) return bundleRes.wstring();
    return (p.parent_path() / L"assets").wstring();     // flat (non-bundle) install fallback
}
} // namespace

Hem13PlugView::Hem13PlugView(Hem13Effect& fx) : CPluginView(nullptr), fx_(fx) {
    const ViewRect r = defaultRect();
    setRect(r);
}
Hem13PlugView::~Hem13PlugView() { win_.reset(); }

tresult PLUGIN_API Hem13PlugView::isPlatformTypeSupported(FIDString type) {
    return (type && std::strcmp(type, kPlatformTypeHWND) == 0) ? kResultTrue : kResultFalse;
}

void Hem13PlugView::attachedToParent() {
    win_ = std::make_unique<win::FaceplateWindow>(fx_.controller(), this);
    const std::string err = win_->loadAssets(resourceDir());
    const ViewRect& r = getRect();
    win_->create(static_cast<HWND>(systemWindow), 0, 0, r.getWidth(), r.getHeight());
    if (!err.empty()) win_->setStatusLine(err);
}

void Hem13PlugView::removedFromParent() { win_.reset(); }

tresult PLUGIN_API Hem13PlugView::onSize(ViewRect* newSize) {
    if (newSize) {
        setRect(*newSize);
        if (win_) win_->setBounds(0, 0, newSize->getWidth(), newSize->getHeight());
    }
    return kResultTrue;
}

tresult PLUGIN_API Hem13PlugView::checkSizeConstraint(ViewRect* req) {
    if (!req) return kInvalidArgument;
    const int w = std::max<int>(640, req->getWidth());
    req->right = req->left + w;
    req->bottom = req->top + w * 9 / 16;                  // keep the faceplate aspect
    return kResultTrue;
}

void Hem13PlugView::onResetAllZero() { fx_.guiResetAllToZero(); }

} // namespace hem13::vst
#endif
