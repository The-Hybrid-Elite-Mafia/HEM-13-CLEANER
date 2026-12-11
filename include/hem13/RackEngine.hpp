// =============================================================================
//  HEM-13-CLEANER — RackEngine.hpp
//  13 stereo stems x 8 deterministic engines + 5 pre-DSP sensors + master.
//
//  Audio-thread contract (process / setHostParam):
//    * no new/malloc/free, no locks, no I/O, no logging, no AI calls
//    * parameters arrive via RackStateBridge (triple buffer + SPSC events) or
//      host automation; every gain is slewed per sample, filter/threshold
//      controls per 64-sample sub-block, switches are crossfaded (5 ms)
//    * FIXED plugin delay compensation: every latency engine (MCRA STFT,
//      De-Clicker look-ahead, true-peak limiter) is replaced by a pure delay of
//      identical length when bypassed, and the dry tap is delayed by the total,
//      so every stem, the dry/wet mix, A/B and True Bypass stay sample-aligned
//      and getLatencySamples() never changes at a given sample rate.
// =============================================================================
#pragma once
#include "hem13/AiWorkerSlot.hpp"
#include "hem13/Engines.hpp"
#include "hem13/Presets.hpp"
#include "hem13/RackStateBridge.hpp"
#include "hem13/Sensors.hpp"
#include <array>
#include <cstdint>
#include <memory>

namespace hem13 {

enum EngineIndex : int { kEngDc, kEngHpLp, kEngMcra, kEngGate, kEngDeclick, kEngNotch, kEngDeess, kEngLimiter, kNumEngines };

class RackEngine {
public:
    explicit RackEngine(RackStateBridge& bridge) noexcept : bridge_(bridge) {}
    ~RackEngine();
    RackEngine(const RackEngine&) = delete;
    RackEngine& operator=(const RackEngine&) = delete;

    // Non-RT. Allocates everything. Returns the latency for this sample rate.
    std::uint32_t prepare(double sampleRate, std::uint32_t maxBlock);
    // Non-RT (or between process calls). Clears all DSP state, snaps smoothers.
    void reset() noexcept;

    // Fixed PDC for a sample rate (pure function: same answer prepare() reports).
    static std::uint32_t latencyFor(double sampleRate);
    std::uint32_t latencySamples() const noexcept { return latency_; }
    double sampleRate() const noexcept { return sr_; }

    // RT. in: 26 planar pointers (stem s -> in[2s], in[2s+1]); nullptr / null
    // entries = silence. stemOut: 26 pointers or nullptr. outL/outR: master.
    void process(const float* const* in, float* const* stemOut, float* outL, float* outR, std::uint32_t frames) noexcept;

    // RT. Host automation (VST3 process()). Plain value; clamped; preset logic applied.
    void setHostParam(std::uint32_t paramId, float plain) noexcept;
    void setStemParamRT(int stem, int param, float plain) noexcept;
    void setGlobalParamRT(int param, float plain) noexcept;

    // Audio-thread-owned working parameters (read between process calls only).
    const RackParams& working() const noexcept { return work_; }
    // Test hooks (call only between process() calls, same thread).
    float debugSmoothedStem(int stem, int param) const noexcept { return static_cast<float>(st(stem).sm[param].cur); }
    float debugEngineMix(int stem, int engine) const noexcept { return st(stem).slot[engine].mix; }
    bool debugEngineRunning(int stem, int engine) const noexcept { return st(stem).slot[engine].running; }
    bool debugStemIdle(int stem) const noexcept { return st(stem).idle; }
    float debugMasterGain() const noexcept { return static_cast<float>(masterG_.cur); }

    // Optional AI hook (never on the audio path). nullptr = none.
    void attachAiSlot(AiWorkerSlot* slot) noexcept { ai_ = slot; }

private:
    struct EngineSlot { float mix = 0; bool running = false; std::uint32_t warm = 0; };
    struct Stem {
        DcBlock dc; HpLp hplp; McraDenoiser mcra; GateExpander gate; DeClicker declick;
        DynamicNotch notch; DeEsser deess; BrickWallLimiter lim;
        StereoDelay mcraBypass, clickBypass, limBypass, dryDelay;
        EngineSlot slot[kNumEngines];
        StemSensors sensors;
        Smoothed sm[kNumStemParams];
        Smoothed trimG, routeG;
        hc::AlignedBuffer<float> buf[2], dry[2], tmp[2];
        std::uint64_t silentFrames = 0;
        bool idle = true;
        float peak = 0, mcraGr = 0, essGr = 0, limGr = 0;
        int lastPreset = 0, lastMode = 0;
    };

    void pullState() noexcept;
    void applyStemEdit(int stem, int param, float v) noexcept;
    void resetDiagnostics() noexcept;
    void processStem(int s, const float* inL, const float* inR, float* outL, float* outR, std::uint32_t off, std::uint32_t n,
                     bool anySolo) noexcept;
    template <class Proc, class Reset>
    void runSlot(Stem& st, int e, bool want, std::uint32_t lat, StereoDelay* bypassDelay, hc::AudioBlock& blk, Proc&& proc, Reset&& rst) noexcept;

    RackStateBridge& bridge_;
    const PresetBank* presets_ = nullptr;
    RackParams work_ = RackParams::zero();
    std::uint32_t seenEpoch_ = 0;
    double sr_ = 48000;
    std::uint32_t maxBlock_ = 0, latency_ = 0, xfadeSamples_ = 240;
    float xfadeStep_ = 1.0f / 240.0f;
    std::unique_ptr<std::array<Stem, kNumStems>> stems_;   // heap: allocated once in prepare()
    Stem& st(int s) noexcept { return (*stems_)[static_cast<std::size_t>(s)]; }
    const Stem& st(int s) const noexcept { return (*stems_)[static_cast<std::size_t>(s)]; }
    Smoothed masterG_, mixM_;
    LinearRamp abM_, tbM_;
    hc::AlignedBuffer<float> gMaster_, gWet_, gDry_, gAb_, gTb_, accL_, accR_;
    float vuMs_[2]{};
    std::uint64_t blocks_ = 0;
    std::uint32_t aiSeq_ = 0;
    AiWorkerSlot* ai_ = nullptr;
    MeterSnapshot meters_{};
};

} // namespace hem13
