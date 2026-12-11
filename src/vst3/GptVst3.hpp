// =============================================================================
//  HEM-13-CLEANER (GPT version) - VST3 plug-in
//  One component (processor + controller). 13 stereo inputs (stem 1 = main
//  input, stems 2-13 = side inputs), one stereo master output. The DSP is the
//  same hem::Engine the standalone app uses; nothing is re-implemented here.
//  Parameter ids: slot * 16 + stem (stem is 0 for controls that are not
//  per-stem). The cleanup knobs (DC, filters, noise, gate, de-click, notch,
//  de-ess, limiter) exist once per stem, exactly like the standalone app.
// =============================================================================
#pragma once
#include "hem/dsp.hpp"
#include "hem/session.hpp"

#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
#include "pluginterfaces/base/funknown.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace hemgpt {

// Fixed for the life of the product (never change once shipped).
static DECLARE_UID(kGptProcessorUID, 0x4D2A9E61, 0x7C3B4F15, 0x9E08A2D4, 0x13C6B7F1);

inline constexpr unsigned kCleanupBegin = hem::stemCount * hem::stemSlots;

[[nodiscard]] constexpr bool isEditable(unsigned slot) noexcept {
    if (slot >= hem::slots.size()) return false;
    const auto k = hem::slots[slot].kind;
    return k == "knob" || k == "toggle" || k == "select";
}
[[nodiscard]] constexpr bool isPerStem(unsigned slot) noexcept {
    return slot >= kCleanupBegin && slot < hem::sensorBegin;
}
[[nodiscard]] constexpr Steinberg::Vst::ParamID paramId(unsigned slot, unsigned stem) noexcept {
    return static_cast<Steinberg::Vst::ParamID>(slot * 16u + (isPerStem(slot) ? stem : 0u));
}
struct Decoded { unsigned slot{}, stem{}; bool valid{}; };
[[nodiscard]] constexpr Decoded decode(Steinberg::Vst::ParamID id) noexcept {
    const unsigned slot = id / 16u, stem = id % 16u;
    if (!isEditable(slot) || stem >= hem::stemCount) return {};
    if (!isPerStem(slot) && stem != 0) return {};
    return {slot, stem, true};
}
[[nodiscard]] int stepCount(unsigned slot) noexcept;
[[nodiscard]] float toPlain(unsigned slot, double normalized) noexcept;
[[nodiscard]] double toNormalized(unsigned slot, float plain) noexcept;

class GptEffect : public Steinberg::Vst::SingleComponentEffect {
public:
    GptEffect();
    ~GptEffect() override;
    static Steinberg::FUnknown* createInstance(void*) {
        return static_cast<Steinberg::Vst::IAudioProcessor*>(new GptEffect());
    }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API terminate() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) SMTG_OVERRIDE;

    Steinberg::tresult PLUGIN_API setBusArrangements(Steinberg::Vst::SpeakerArrangement* inputs, Steinberg::int32 numIns,
                                                     Steinberg::Vst::SpeakerArrangement* outputs, Steinberg::int32 numOuts) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API canProcessSampleSize(Steinberg::int32 symbolicSampleSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& setup) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) SMTG_OVERRIDE;
    Steinberg::uint32 PLUGIN_API getLatencySamples() SMTG_OVERRIDE { return hem::Engine::latencySamples(); }

    Steinberg::tresult PLUGIN_API setParamNormalized(Steinberg::Vst::ParamID tag, Steinberg::Vst::ParamValue value) SMTG_OVERRIDE;
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) SMTG_OVERRIDE;

    // ---- editor helpers (UI thread) ----
    [[nodiscard]] const hem::Parameters& edit() const noexcept { return edit_; }
    void beginGesture(unsigned slot, unsigned stem);
    void performGesture(unsigned slot, unsigned stem, float plain);
    void endGesture(unsigned slot, unsigned stem);
    void setValue(unsigned slot, unsigned stem, float plain);   // begin + perform + end
    void applyPreset(unsigned stem, unsigned preset);
    void selectStem(unsigned stem) noexcept { selected_.store(stem < hem::stemCount ? stem : 0, std::memory_order_release); }
    [[nodiscard]] hem::Meters latestMeters() noexcept { return bridge_.telemetry.latest(); }   // single UI consumer

private:
    hem::RackStateBridge bridge_;                       // audio thread is the only command publisher
    std::unique_ptr<hem::Engine> engine_;
    hem::Parameters edit_ = hem::Parameters::neutral();  // controller / UI side
    hem::Parameters audio_ = hem::Parameters::neutral(); // audio thread side
    hem::TripleMailbox<hem::Parameters> restore_{hem::Parameters::neutral()};
    std::atomic<std::uint32_t> restoreGen_{0};
    std::uint32_t restoreSeen_ = 0;
    std::atomic<unsigned> selected_{0};
    std::array<std::vector<hem::Stereo>, hem::stemCount> in_{};
    std::vector<hem::Stereo> out_{};
    double sampleRate_ = 48000.0;
    Steinberg::int32 maxBlock_ = 0;
};

} // namespace hemgpt
