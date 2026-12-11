// =============================================================================
//  HEM-13-CLEANER (GPT version) - plug-in editor (Windows, GDI+)
//  Draws the same faceplate and control atlas as the standalone app and sends
//  every knob, switch and preset change to the host as a normal parameter edit.
// =============================================================================
#pragma once
#ifdef _WIN32
#include "public.sdk/source/common/pluginview.h"

namespace hemgpt {
class GptEffect;
struct GptViewImpl;

class GptPlugView : public Steinberg::CPluginView {
public:
    explicit GptPlugView(GptEffect& fx);
    ~GptPlugView() override;
    Steinberg::tresult PLUGIN_API isPlatformTypeSupported(Steinberg::FIDString type) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API attached(void* parent, Steinberg::FIDString type) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API removed() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect* newSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API canResize() SMTG_OVERRIDE { return Steinberg::kResultTrue; }
    Steinberg::tresult PLUGIN_API checkSizeConstraint(Steinberg::ViewRect* rect) SMTG_OVERRIDE;
private:
    GptEffect& fx_;
    GptViewImpl* impl_ = nullptr;
};
} // namespace hemgpt
#endif
