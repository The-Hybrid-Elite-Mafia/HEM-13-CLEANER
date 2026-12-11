// =============================================================================
//  HEM-13-CLEANER — Hem13PlugView.hpp   (VST3 editor, Windows only)
//  IPlugView hosting the Win32 faceplate window as a child of the host's HWND.
//  Assets are read from the bundle: <bundle>.vst3/Contents/Resources/.
// =============================================================================
#pragma once
#ifdef _WIN32
#include "../win/Win32FaceplateWindow.hpp"
#include "public.sdk/source/common/pluginview.h"
#include <memory>

namespace hem13::vst {
class Hem13Effect;

class Hem13PlugView : public Steinberg::CPluginView, public win::FaceplateWindow::Host {
public:
    explicit Hem13PlugView(Hem13Effect& fx);
    ~Hem13PlugView() override;

    Steinberg::tresult PLUGIN_API isPlatformTypeSupported(Steinberg::FIDString type) SMTG_OVERRIDE;
    void attachedToParent() SMTG_OVERRIDE;
    void removedFromParent() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect* newSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API canResize() SMTG_OVERRIDE { return Steinberg::kResultTrue; }
    Steinberg::tresult PLUGIN_API checkSizeConstraint(Steinberg::ViewRect* rect) SMTG_OVERRIDE;

    void onResetAllZero() override;

private:
    Hem13Effect& fx_;
    std::unique_ptr<win::FaceplateWindow> win_;
};

} // namespace hem13::vst
#endif
