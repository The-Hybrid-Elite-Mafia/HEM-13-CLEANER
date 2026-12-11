// =============================================================================
//  HEM-13-CLEANER — Hem13Vst3.hpp
//  VST3 single-component effect (processor + controller in one object).
//   * 13 stereo input buses (stem 1 = main, stems 2..13 = aux)
//   * 14 stereo output buses (master mix = main, 13 cleaned stems = aux)
//   * 505 parameters generated from the manifest (ids: global 1+g, stem 100+s*64+p)
//   * master.true_bypass carries kIsBypass (host bypass = latency-aligned dry)
//   * getLatencySamples() = fixed PDC; restartComponent(kLatencyChanged) is sent
//     from setupProcessing (control thread), never from process().
//   * GUI edits route through IComponentHandler (begin/perform/endEdit); processor
//     reports template values (preset automation) via outputParameterChanges.
// =============================================================================
#pragma once
#include "hem13/RackController.hpp"
#include "hem13/RackEngine.hpp"
#include "hem13/RackStateBridge.hpp"

#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
#include "pluginterfaces/base/funknown.h"

#include <array>
#include <atomic>
#include <memory>

namespace hem13::vst {

// Random, fixed for the life of the product (never change once shipped).
static DECLARE_UID(kHem13ProcessorUID, 0x6A1E3C57, 0x9B2D4F80, 0xA3C51E7D, 0x13C1EA0D);

class Hem13Effect : public Steinberg::Vst::SingleComponentEffect {
public:
    Hem13Effect();
    ~Hem13Effect() override;
    static Steinberg::FUnknown* createInstance(void*) { return static_cast<Steinberg::Vst::IAudioProcessor*>(new Hem13Effect()); }

    // IComponent / IPluginBase
    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API terminate() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) SMTG_OVERRIDE;

    // IAudioProcessor
    Steinberg::tresult PLUGIN_API setBusArrangements(Steinberg::Vst::SpeakerArrangement* inputs, Steinberg::int32 numIns,
                                                     Steinberg::Vst::SpeakerArrangement* outputs, Steinberg::int32 numOuts) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API canProcessSampleSize(Steinberg::int32 symbolicSampleSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& setup) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setProcessing(Steinberg::TBool state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) SMTG_OVERRIDE;
    Steinberg::uint32 PLUGIN_API getLatencySamples() SMTG_OVERRIDE { return latency_.load(std::memory_order_acquire); }
    Steinberg::uint32 PLUGIN_API getTailSamples() SMTG_OVERRIDE { return latency_.load(std::memory_order_acquire); }

    // IEditController
    Steinberg::tresult PLUGIN_API setParamNormalized(Steinberg::Vst::ParamID tag, Steinberg::Vst::ParamValue value) SMTG_OVERRIDE;
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) SMTG_OVERRIDE;

    // GUI -> host edit routing (RackController edit sink)
    void guiBeginEdit(std::uint32_t hostId);
    void guiPerformEdit(std::uint32_t hostId, float plain);
    void guiEndEdit(std::uint32_t hostId);

    // GUI helpers
    RackController& controller() noexcept { return ctl_; }
    bool processing() const noexcept { return processing_.load(std::memory_order_acquire); }
    void guiResetAllToZero();

private:
    struct Sink final : IEditSink {
        explicit Sink(Hem13Effect& f) : fx(f) {}
        void beginEdit(std::uint32_t id) override { fx.guiBeginEdit(id); }
        void performEdit(std::uint32_t id, float plain) override { fx.guiPerformEdit(id, plain); }
        void endEdit(std::uint32_t id) override { fx.guiEndEdit(id); }
        Hem13Effect& fx;
    };
    void pushSnapshotToHostParams(const RackParams& p);
    RackStateBridge bridge_;
    RackController ctl_{bridge_};
    Sink sink_{*this};
    std::unique_ptr<RackEngine> engine_;
    RackParams sent_{};                                   // audio thread: last values known to the host
    std::array<const float*, 2 * kNumStems> inPtrs_{};
    std::array<float*, 2 * kNumStems> stemPtrs_{};
    std::atomic<std::uint32_t> latency_{0};
    std::atomic<bool> processing_{false};
    double sampleRate_ = 0;
    Steinberg::int32 maxBlock_ = 0;
};

} // namespace hem13::vst
