#include "hem13/RackEngine.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace hem13 {
namespace {
inline float sanitize(float x) noexcept {
    if (!std::isfinite(x)) return 0.0f;
    if (std::fabs(x) < 1e-30f) return 0.0f;           // denormal / sub-normal input
    return std::clamp(x, -64.0f, 64.0f);              // +36 dBFS hard guard
}
constexpr bool isSwitch(const ParamDef& d) { return d.scale == Scale::Bool || d.scale == Scale::Enum; }
} // namespace

RackEngine::~RackEngine() = default;

std::uint32_t RackEngine::latencyFor(double sr) {
    McraDenoiser m; m.prepare(sr);
    DeClicker d; d.prepare(sr);
    BrickWallLimiter l; l.prepare(sr);
    return m.latency() + d.latency() + l.latency();
}

std::uint32_t RackEngine::prepare(double sampleRate, std::uint32_t maxBlock) {
    sr_ = (std::isfinite(sampleRate) && sampleRate >= 8000.0 && sampleRate <= 384000.0) ? sampleRate : 48000.0;
    maxBlock_ = std::max<std::uint32_t>(maxBlock, kSubBlock);
    presets_ = &defaultPresetBank();
    if (!stems_) stems_ = std::make_unique<std::array<Stem, kNumStems>>();
    xfadeSamples_ = std::max<std::uint32_t>(16, static_cast<std::uint32_t>(sr_ * 0.005));
    xfadeStep_ = 1.0f / static_cast<float>(xfadeSamples_);
    for (int s = 0; s < kNumStems; ++s) {
        Stem& t = st(s);
        t.dc.prepare(sr_); t.hplp.prepare(sr_); t.mcra.prepare(sr_); t.gate.prepare(sr_); t.declick.prepare(sr_);
        t.notch.prepare(sr_); t.deess.prepare(sr_); t.lim.prepare(sr_);
        t.mcraBypass.prepare(t.mcra.latency());
        t.clickBypass.prepare(t.declick.latency());
        t.limBypass.prepare(t.lim.latency());
        t.dryDelay.prepare(t.mcra.latency() + t.declick.latency() + t.lim.latency());
        t.sensors.prepare(sr_);
        for (auto& b : t.buf) b.resize(kSubBlock);
        for (auto& b : t.dry) b.resize(kSubBlock);
        for (auto& b : t.tmp) b.resize(kSubBlock);
    }
    latency_ = st(0).dryDelay.delay();
    for (auto* b : {&gMaster_, &gWet_, &gDry_, &gAb_, &gTb_, &accL_, &accR_}) b->resize(kSubBlock);
    reset();
    return latency_;
}

void RackEngine::reset() noexcept {
    if (!stems_) return;
    for (int s = 0; s < kNumStems; ++s) {
        Stem& t = st(s);
        t.dc.reset(); t.hplp.reset(); t.mcra.reset(); t.gate.reset(); t.declick.reset();
        t.notch.reset(); t.deess.reset(); t.lim.reset();
        t.mcraBypass.reset(); t.clickBypass.reset(); t.limBypass.reset(); t.dryDelay.reset();
        t.sensors.reset();
        for (int p = 0; p < kNumStemParams; ++p) t.sm[p].prepare(sr_, kStemParams[p].slewMs, work_.stem[s][p]);
        t.trimG.prepare(sr_, kStemParams[kTrim].slewMs, dbToGain(work_.stem[s][kTrim]));
        t.routeG.prepare(sr_, 10.0f, 1.0f);
        for (auto& e : t.slot) e = EngineSlot{};
        t.silentFrames = 0; t.idle = true; t.peak = t.mcraGr = t.essGr = t.limGr = 0;
        t.lastPreset = static_cast<int>(work_.stem[s][kPreset]);
        t.lastMode = static_cast<int>(work_.stem[s][kPresetMode]);
    }
    masterG_.prepare(sr_, kGlobalParams[kMasterOut].slewMs, dbToGain(work_.global[kMasterOut]));
    mixM_.prepare(sr_, kGlobalParams[kMix].slewMs, work_.global[kMix] * 0.01f);
    abM_.prepare(sr_, 10.0f, work_.global[kAbCompare]);
    tbM_.prepare(sr_, 10.0f, work_.global[kTrueBypass]);
    vuMs_[0] = vuMs_[1] = 0;
    meters_ = MeterSnapshot{};
    meters_.latencySamples = latency_;
}

void RackEngine::resetDiagnostics() noexcept {
    for (int s = 0; s < kNumStems; ++s) { st(s).sensors.reset(); st(s).peak = 0; st(s).mcraGr = st(s).essGr = st(s).limGr = 0; }
    vuMs_[0] = vuMs_[1] = 0;
    meters_ = MeterSnapshot{};
    meters_.latencySamples = latency_;
}

// ---------------------------------------------------------------------------
// Parameter intake (audio thread)
// ---------------------------------------------------------------------------
void RackEngine::applyStemEdit(int s, int p, float v) noexcept {
    work_.set(s, p, v);
    if (p == kPreset || p == kPresetMode) {
        const int pr = static_cast<int>(work_.stem[s][kPreset]), md = static_cast<int>(work_.stem[s][kPresetMode]);
        if (pr != st(s).lastPreset || md != st(s).lastMode) {
            presets_->apply(work_, s, pr, md);     // RT-safe template copy + clamps
            st(s).lastPreset = pr; st(s).lastMode = md;
        }
    }
}
void RackEngine::setStemParamRT(int stem, int param, float plain) noexcept {
    if (stem < 0 || stem >= kNumStems || param < 0 || param >= kNumStemParams) return;
    applyStemEdit(stem, param, plain);
}
void RackEngine::setGlobalParamRT(int param, float plain) noexcept { work_.setG(param, plain); }
void RackEngine::setHostParam(std::uint32_t id, float plain) noexcept {
    const auto d = decodeParamId(id);
    if (!d.valid) return;
    if (d.global) setGlobalParamRT(d.param, plain); else setStemParamRT(d.stem, d.param, plain);
}

void RackEngine::pullState() noexcept {
    if (bridge_.params.update()) {
        work_ = bridge_.params.readBuffer();     // control thread already applied any preset templates
        for (int s = 0; s < kNumStems; ++s) {
            st(s).lastPreset = static_cast<int>(work_.stem[s][kPreset]);
            st(s).lastMode = static_cast<int>(work_.stem[s][kPresetMode]);
        }
        if (work_.resetEpoch != seenEpoch_) {
            seenEpoch_ = work_.resetEpoch;
            resetDiagnostics();                   // meters/sensors/advisor history -> zero; DSP slews
            bridge_.ackResetEpoch(seenEpoch_);
        }
    }
    ParamEvent ev;
    while (bridge_.events.pop(ev)) {
        if (ev.stem < 0) setGlobalParamRT(ev.param, ev.value); else setStemParamRT(ev.stem, ev.param, ev.value);
    }
}

// ---------------------------------------------------------------------------
// Engine slot: bypass crossfade + PDC-preserving pure delay when bypassed
// ---------------------------------------------------------------------------
template <class Proc, class Reset>
void RackEngine::runSlot(Stem& t, int e, bool want, std::uint32_t lat, StereoDelay* bd, hc::AudioBlock& blk, Proc&& proc, Reset&& rst) noexcept {
    EngineSlot& sl = t.slot[e];
    const std::uint32_t n = blk.numFrames;
    if (!want && sl.mix <= 0.0f) {                    // fully bypassed: zero DSP cost (only the PDC delay)
        sl.running = false; sl.mix = 0.0f;
        if (bd) bd->process(blk);
        return;
    }
    if (!sl.running) { rst(); sl.running = true; sl.warm = lat; sl.mix = 0.0f; }
    float* dL = t.tmp[0].data(); float* dR = t.tmp[1].data();
    std::memcpy(dL, blk.ch[0], n * sizeof(float));
    std::memcpy(dR, blk.ch[1], n * sizeof(float));
    if (bd) bd->process(dL, dR, dL, dR, n);           // aligned dry for the crossfade
    proc(blk);
    for (std::uint32_t i = 0; i < n; ++i) {
        if (sl.warm) --sl.warm;
        else sl.mix = want ? std::min(1.0f, sl.mix + xfadeStep_) : std::max(0.0f, sl.mix - xfadeStep_);
        const float m = sl.mix;
        if (m >= 1.0f) continue;                        // fully wet: engine output untouched
        if (m <= 0.0f) { blk.ch[0][i] = dL[i]; blk.ch[1][i] = dR[i]; continue; }
        blk.ch[0][i] = dL[i] + (blk.ch[0][i] - dL[i]) * m;
        blk.ch[1][i] = dR[i] + (blk.ch[1][i] - dR[i]) * m;
    }
}

// ---------------------------------------------------------------------------
// Per-stem processing of one sub-block
// ---------------------------------------------------------------------------
void RackEngine::processStem(int s, const float* inL, const float* inR, float* outL, float* outR, std::uint32_t off, std::uint32_t n,
                             bool anySolo) noexcept {
    Stem& t = st(s);
    const auto& P = work_.stem[s];
    float* L = t.buf[0].data(); float* R = t.buf[1].data();
    float pk = 0.0f;
    for (std::uint32_t i = 0; i < n; ++i) {
        L[i] = inL ? sanitize(inL[off + i]) : 0.0f;
        R[i] = inR ? sanitize(inR[off + i]) : (inL ? L[i] : 0.0f);
        pk = std::max(pk, std::max(std::fabs(L[i]), std::fabs(R[i])));
    }
    // ---- idle bypass: silent input and every delay line already flushed -> ~0 % CPU ----
    t.silentFrames = pk == 0.0f ? t.silentFrames + n : 0;
    const bool idle = t.silentFrames > static_cast<std::uint64_t>(latency_) + static_cast<std::uint64_t>(sr_ * 2.0);
    if (idle) {
        if (!t.idle) {   // entering idle: snap smoothers, drop engines (states are silent)
            for (int p = 0; p < kNumStemParams; ++p) t.sm[p].cur = P[p];
            for (auto& e : t.slot) { e.running = false; e.mix = 0.0f; e.warm = 0; }
            t.sensors.reset();
        }
        t.idle = true; t.peak = 0; t.mcraGr = t.essGr = t.limGr = 0;
        if (outL) std::memset(outL + off, 0, n * sizeof(float));
        if (outR) std::memset(outR + off, 0, n * sizeof(float));
        return;
    }
    t.idle = false;

    // ---- sensors: read-only pre-DSP tap ----
    t.sensors.process(L, R, n, work_.global[kSensClickSens]);

    // ---- aligned dry (total PDC) ----
    float* DL = t.dry[0].data(); float* DR = t.dry[1].data();
    t.dryDelay.process(L, R, DL, DR, n);

    // ---- control-rate smoothing of continuous parameters (exact exponential over n samples) ----
    float v[kNumStemParams];
    for (int p = 0; p < kNumStemParams; ++p) v[p] = isSwitch(kStemParams[p]) ? P[p] : t.sm[p].advance(P[p], n);

    hc::AudioBlock blk;
    blk.ch[0] = L; blk.ch[1] = R; blk.numChannels = 2; blk.numFrames = n;

    runSlot(t, kEngDc, P[kDcOn] > 0.5f && P[kDcBypass] < 0.5f, 0, nullptr, blk,
            [&](hc::AudioBlock& b) { t.dc.process(b, v[kDcCutoff]); }, [&] { t.dc.reset(); });
    runSlot(t, kEngHpLp, P[kHpLpBypass] < 0.5f, 0, nullptr, blk,
            [&](hc::AudioBlock& b) { t.hplp.process(b, v[kHpHz], v[kLpHz], P[kSlope] > 0.5f); }, [&] { t.hplp.reset(); });
    runSlot(t, kEngMcra, P[kMcraBypass] < 0.5f, t.mcra.latency(), &t.mcraBypass, blk,
            [&](hc::AudioBlock& b) { t.mcra.process(b, v[kMcraThreshold], v[kMcraAtten], v[kMcraRelease], v[kMcraSmoothing]); },
            [&] { t.mcra.reset(); });
    runSlot(t, kEngGate, P[kGateBypass] < 0.5f, 0, nullptr, blk,
            [&](hc::AudioBlock& b) { t.gate.process(b, v[kGateThreshold], v[kGateRange], v[kGateAttack], v[kGateRelease]); },
            [&] { t.gate.reset(); });
    runSlot(t, kEngDeclick, P[kClickBypass] < 0.5f, t.declick.latency(), &t.clickBypass, blk,
            [&](hc::AudioBlock& b) { t.declick.process(b, v[kClickSens], v[kClickWidth], v[kClickReduction]); },
            [&] { t.declick.reset(); });
    runSlot(t, kEngNotch, P[kNotchBypass] < 0.5f, 0, nullptr, blk,
            [&](hc::AudioBlock& b) { t.notch.process(b, v[kNotchFreq], v[kNotchQ], v[kNotchCut]); }, [&] { t.notch.reset(); });
    runSlot(t, kEngDeess, P[kEssBypass] < 0.5f, 0, nullptr, blk,
            [&](hc::AudioBlock& b) { t.deess.process(b, v[kEssFreq], v[kEssThreshold], v[kEssDepth]); }, [&] { t.deess.reset(); });
    runSlot(t, kEngLimiter, P[kLimBypass] < 0.5f, t.lim.latency(), &t.limBypass, blk,
            [&](hc::AudioBlock& b) { t.lim.process(b, std::min(v[kLimCeiling], P[kLimCeiling]), v[kLimRelease], v[kLimThreshold]); },
            [&] { t.lim.reset(); });   // ceiling drops act instantly (safety); raises slew

    // ---- mix / A-B / trim / routing / true bypass, per sample ----
    const float trimT = dbToGain(P[kTrim]);
    const float routeT = (P[kMute] > 0.5f || (anySolo && P[kSolo] < 0.5f)) ? 0.0f : 1.0f;
    float spk = 0.0f;
    for (std::uint32_t i = 0; i < n; ++i) {
        const float tg = t.trimG.next(trimT), rg = t.routeG.next(routeT);
        const float wW = gWet_[i], wD = gDry_[i], ab = gAb_[i], tb = gTb_[i];
        float yl = L[i], yr = R[i];
        if (wD != 0.0f) { yl = yl * wW + DL[i] * wD; yr = yr * wW + DR[i] * wD; }
        if (ab >= 1.0f) { yl = DL[i]; yr = DR[i]; }
        else if (ab > 0.0f) { yl += (DL[i] - yl) * ab; yr += (DR[i] - yr) * ab; }
        const float g = tg * rg;
        if (g != 1.0f) { yl *= g; yr *= g; }
        if (tb >= 1.0f) { yl = DL[i]; yr = DR[i]; }
        else if (tb > 0.0f) { yl += (DL[i] - yl) * tb; yr += (DR[i] - yr) * tb; }
        L[i] = yl; R[i] = yr;
        spk = std::max(spk, std::max(std::fabs(yl), std::fabs(yr)));
    }
    if (outL) std::memcpy(outL + off, L, n * sizeof(float));
    if (outR) std::memcpy(outR + off, R, n * sizeof(float));
    for (std::uint32_t i = 0; i < n; ++i) {
        const float tb = gTb_[i];
        const float mg = tb >= 1.0f ? 1.0f : (tb > 0.0f ? gMaster_[i] + (1.0f - gMaster_[i]) * tb : gMaster_[i]);
        accL_[i] += L[i] * mg; accR_[i] += R[i] * mg;
    }
    // ---- meters ----
    t.peak = std::max(spk, t.peak * 0.97f);
    t.mcraGr = t.slot[kEngMcra].running ? t.mcra.gainReductionDb() : 0.0f;
    t.essGr = t.slot[kEngDeess].running ? t.deess.gainReductionDb() : 0.0f;
    t.limGr = t.slot[kEngLimiter].running ? t.lim.gainReductionDb() : 0.0f;
}

// ---------------------------------------------------------------------------
void RackEngine::process(const float* const* in, float* const* stemOut, float* outL, float* outR, std::uint32_t frames) noexcept {
    hc::simd::ScopedFlushDenormals ftz;
    if (!stems_) { if (outL) std::memset(outL, 0, frames * sizeof(float)); if (outR) std::memset(outR, 0, frames * sizeof(float)); return; }
    pullState();
    bool anySolo = false;
    for (int s = 0; s < kNumStems; ++s) anySolo |= work_.stem[s][kSolo] > 0.5f;
    const float masterT = dbToGain(work_.global[kMasterOut]);
    const float mixT = work_.global[kMix] * 0.01f;
    const float abT = work_.global[kAbCompare], tbT = work_.global[kTrueBypass];

    for (std::uint32_t off = 0; off < frames; off += kSubBlock) {
        const std::uint32_t n = std::min(kSubBlock, frames - off);
        for (std::uint32_t i = 0; i < n; ++i) {
            gMaster_[i] = masterG_.next(masterT);
            const float m = mixM_.next(mixT);
            gWet_[i] = m >= 1.0f ? 1.0f : (m <= 0.0f ? 0.0f : std::sin(m * std::numbers::pi_v<float> * 0.5f));
            gDry_[i] = m >= 1.0f ? 0.0f : (m <= 0.0f ? 1.0f : std::cos(m * std::numbers::pi_v<float> * 0.5f));
            gAb_[i] = abM_.next(abT);
            gTb_[i] = tbM_.next(tbT);
            accL_[i] = accR_[i] = 0.0f;
        }
        for (int s = 0; s < kNumStems; ++s) {
            const float* iL = in ? in[2 * s] : nullptr;
            const float* iR = in ? in[2 * s + 1] : nullptr;
            float* oL = stemOut ? stemOut[2 * s] : nullptr;
            float* oR = stemOut ? stemOut[2 * s + 1] : nullptr;
            processStem(s, iL, iR, oL, oR, off, n, anySolo);
        }
        double ss[2] = {0, 0};
        for (std::uint32_t i = 0; i < n; ++i) {
            const float l = std::isfinite(accL_[i]) ? accL_[i] : 0.0f, r = std::isfinite(accR_[i]) ? accR_[i] : 0.0f;
            if (outL) outL[off + i] = l;
            if (outR) outR[off + i] = r;
            ss[0] += static_cast<double>(l) * l; ss[1] += static_cast<double>(r) * r;
            meters_.masterPeak[0] = std::max(meters_.masterPeak[0] * 0.9999f, std::fabs(l));
            meters_.masterPeak[1] = std::max(meters_.masterPeak[1] * 0.9999f, std::fabs(r));
        }
        const float vuC = 1.0f - std::pow(1.0f - onePoleCoef(sr_, 300.0), static_cast<float>(n));
        for (int c = 0; c < 2; ++c) {
            vuMs_[c] += (static_cast<float>(ss[c] / n) - vuMs_[c]) * vuC;
            if (vuMs_[c] < 1e-20f) vuMs_[c] = 0.0f;
        }
    }

    // ---- optional AI tap (wait-free try_push; never read back here) ----
    if (ai_ && work_.global[kDspOnly] < 0.5f && in) {
        const int a = work_.activeStem();
        const float* l = in[2 * a]; const float* r = in[2 * a + 1];
        if (l) {
            AiTap tap; tap.seq = ++aiSeq_; tap.stem = a; tap.sampleRate = static_cast<float>(sr_);
            const std::uint32_t m = std::min<std::uint32_t>(frames, 256);
            for (std::uint32_t i = 0; i < m; ++i) tap.mono[i] = 0.5f * (sanitize(l[i]) + (r ? sanitize(r[i]) : sanitize(l[i])));
            ai_->tryPushTap(tap);
        }
    }

    // ---- publish meters (triple buffer, wait-free) ----
    for (int s = 0; s < kNumStems; ++s) {
        const Stem& t = st(s);
        StemMeters& m = meters_.stem[s];
        m.peak = t.peak; m.mcraGrDb = t.mcraGr; m.essGrDb = t.essGr; m.limGrDb = t.limGr;
        m.notchHz = (t.slot[kEngNotch].running && work_.stem[s][kNotchCut] > 0.0f) ? work_.stem[s][kNotchFreq] : 0.0f;
        m.sensorValid = !t.idle && t.sensors.valid();
        const auto& sv = t.sensors.values();
        for (int k = 0; k < kNumSensors; ++k) m.sensor[k] = m.sensorValid ? sv[k] : 0.0f;
    }
    meters_.vuDb[0] = vuMs_[0] > 0.0f ? 10.0f * std::log10(vuMs_[0]) : -120.0f;
    meters_.vuDb[1] = vuMs_[1] > 0.0f ? 10.0f * std::log10(vuMs_[1]) : -120.0f;
    meters_.latencySamples = latency_;
    meters_.resetEpochSeen = seenEpoch_;
    meters_.blocks = ++blocks_;
    meters_.aiDropped = ai_ ? ai_->dropped() : 0;
    meters_.activeStem = static_cast<std::uint32_t>(work_.activeStem());
    bridge_.meters.publish(meters_);
}

} // namespace hem13
