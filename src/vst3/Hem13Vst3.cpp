// =============================================================================
//  HEM-13-CLEANER — Hem13Vst3.cpp  (see Hem13Vst3.hpp)
// =============================================================================
#include "Hem13Vst3.hpp"
#include "Hem13PlugView.hpp"
#include "hem13/Manifest.hpp"
#include "hem13/Params.hpp"
#include "hem13/ui/Faceplate.hpp"

#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "public.sdk/source/vst/vstparameters.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace hem13::vst {
namespace {

void toU16(const std::string& s, String128 out) {
    std::size_t n = std::min<std::size_t>(s.size(), 127);
    for (std::size_t i = 0; i < n; ++i) out[i] = static_cast<char16>(static_cast<unsigned char>(s[i]));
    out[n] = 0;
}
std::string fromU16(const TChar* s) {
    std::string r;
    for (; s && *s; ++s) r.push_back(*s < 128 ? static_cast<char>(*s) : '?');
    return r;
}

// One manifest parameter exposed to the host. Normalisation and text come from
// the same functions the faceplate and the engine use (Params.hpp / Faceplate.cpp).
class HemParameter : public Parameter {
public:
    HemParameter(const ParamDef& d, ParamID id, const std::string& title, const std::string& shortTitle, int32 flags)
        : def_(d) {
        info.id = id;
        toU16(title, info.title);
        toU16(shortTitle, info.shortTitle);
        toU16(std::string(d.unit), info.units);
        info.stepCount = d.steps;
        info.defaultNormalizedValue = toNormalized(d.zeroV);
        info.unitId = kRootUnitId;
        info.flags = flags;
        valueNormalized = info.defaultNormalizedValue;
        precision = 2;
    }
    ParamValue toPlain(ParamValue norm) const SMTG_OVERRIDE { return fromNormalized(def_, norm); }
    ParamValue toNormalized(ParamValue plain) const SMTG_OVERRIDE { return hem13::toNormalized(def_, static_cast<float>(plain)); }
    void toString(ParamValue norm, String128 string) const SMTG_OVERRIDE {
        const float v = fromNormalized(def_, norm);
        std::string s;
        if (def_.key == "preset") s = std::string(kPresetNames[static_cast<std::size_t>(std::lround(v))]);
        else if (def_.key == "preset_mode") { static const char* m[] = {"OFF", "SAFE", "HEAVY"}; s = m[std::clamp<long>(std::lround(v), 0, 2)]; }
        else if (def_.key == "master.active_stem") s = std::to_string(std::lround(v) + 1) + " " + std::string(kStemNames[static_cast<std::size_t>(std::clamp<long>(std::lround(v), 0, kNumStems - 1))]);
        else if (def_.key == "hplp.slope") s = v > 0.5f ? "24 dB/oct" : "12 dB/oct";
        else if (def_.steps == 1) s = v > 0.5f ? "ON" : "OFF";
        else s = ui::formatValue(def_, v);
        toU16(s, string);
    }
    bool fromString(const TChar* string, ParamValue& norm) const SMTG_OVERRIDE {
        const std::string s = fromU16(string);
        if (def_.steps >= 1) {                       // discrete: match any label this parameter prints
            for (int k = 0; k <= def_.steps; ++k) {
                const ParamValue n = static_cast<ParamValue>(k) / static_cast<ParamValue>(def_.steps);
                String128 lab; toString(n, lab);
                if (fromU16(lab) == s) { norm = n; return true; }
            }
        }
        char* end = nullptr;
        const float v = std::strtof(s.c_str(), &end);
        if (end == s.c_str()) return false;
        norm = hem13::toNormalized(def_, clampToDef(def_, v));
        return true;
    }
private:
    const ParamDef& def_;
};

constexpr int32 kAutomate = ParameterInfo::kCanAutomate;

} // namespace

Hem13Effect::Hem13Effect() = default;
Hem13Effect::~Hem13Effect() = default;

tresult PLUGIN_API Hem13Effect::initialize(FUnknown* context) {
    const tresult r = SingleComponentEffect::initialize(context);
    if (r != kResultOk) return r;

    // ---- buses ----
    for (int s = 0; s < kNumStems; ++s) {
        char nm[48];
        std::snprintf(nm, sizeof nm, "Stem %02d %s", s + 1, std::string(kStemNames[static_cast<std::size_t>(s)]).c_str());
        String128 u; toU16(nm, u);
        addAudioInput(u, SpeakerArr::kStereo, s == 0 ? kMain : kAux, s == 0 ? BusInfo::kDefaultActive : 0);
    }
    {
        String128 u; toU16("Master", u);
        addAudioOutput(u, SpeakerArr::kStereo, kMain, BusInfo::kDefaultActive);
    }
    for (int s = 0; s < kNumStems; ++s) {
        char nm[48];
        std::snprintf(nm, sizeof nm, "Clean %02d %s", s + 1, std::string(kStemNames[static_cast<std::size_t>(s)]).c_str());
        String128 u; toU16(nm, u);
        addAudioOutput(u, SpeakerArr::kStereo, kAux, 0);
    }

    // ---- parameters (manifest order: globals, then stems) ----
    for (int g = 0; g < kNumGlobalParams; ++g) {
        const ParamDef& d = kGlobalParams[g];
        int32 flags = kAutomate;
        if (g == kTrueBypass) flags |= ParameterInfo::kIsBypass;
        if (d.steps > 1) flags |= ParameterInfo::kIsList;
        parameters.addParameter(new HemParameter(d, globalParamId(g), std::string(d.label), std::string(d.label).substr(0, 16), flags));
    }
    for (int s = 0; s < kNumStems; ++s) {
        for (int p = 0; p < kNumStemParams; ++p) {
            const ParamDef& d = kStemParams[p];
            int32 flags = kAutomate;
            if (d.steps > 1) flags |= ParameterInfo::kIsList;
            char t[96], st[24];
            std::snprintf(t, sizeof t, "%02d %s %s", s + 1, std::string(kStemNames[static_cast<std::size_t>(s)]).c_str(), std::string(d.label).c_str());
            std::snprintf(st, sizeof st, "%02d %s", s + 1, std::string(d.label).substr(0, 12).c_str());
            parameters.addParameter(new HemParameter(d, stemParamId(s, p), t, st, flags));
        }
    }
    engine_ = std::make_unique<RackEngine>(bridge_);
    sent_ = RackParams::zero();
    ctl_.setEditSink(&sink_);
    return kResultOk;
}

tresult PLUGIN_API Hem13Effect::terminate() {
    ctl_.setEditSink(nullptr);
    engine_.reset();
    return SingleComponentEffect::terminate();
}

tresult PLUGIN_API Hem13Effect::setBusArrangements(SpeakerArrangement* inputs, int32 numIns, SpeakerArrangement* outputs, int32 numOuts) {
    if (numIns != kNumStems || numOuts != kNumStems + 1) return kResultFalse;
    for (int32 i = 0; i < numIns; ++i) if (inputs[i] != SpeakerArr::kStereo) return kResultFalse;
    for (int32 i = 0; i < numOuts; ++i) if (outputs[i] != SpeakerArr::kStereo) return kResultFalse;
    return SingleComponentEffect::setBusArrangements(inputs, numIns, outputs, numOuts);
}

tresult PLUGIN_API Hem13Effect::canProcessSampleSize(int32 s) { return s == kSample32 ? kResultTrue : kResultFalse; }

tresult PLUGIN_API Hem13Effect::setupProcessing(ProcessSetup& setup) {
    // Control thread (host guarantees not processing): allocation is allowed here.
    sampleRate_ = setup.sampleRate;
    maxBlock_ = setup.maxSamplesPerBlock;
    const std::uint32_t lat = engine_->prepare(sampleRate_, static_cast<std::uint32_t>(std::max<int32>(maxBlock_, 1)));
    const std::uint32_t old = latency_.exchange(lat, std::memory_order_acq_rel);
    if (old != lat && componentHandler) componentHandler->restartComponent(kLatencyChanged);   // out-of-band
    return SingleComponentEffect::setupProcessing(setup);
}

tresult PLUGIN_API Hem13Effect::setActive(TBool state) {
    if (state && engine_ && sampleRate_ > 0) {
        engine_->prepare(sampleRate_, static_cast<std::uint32_t>(std::max<int32>(maxBlock_, 1)));   // flush delay lines
        sent_ = engine_->working();
    }
    return kResultOk;
}

tresult PLUGIN_API Hem13Effect::setProcessing(TBool state) {
    processing_.store(state != 0, std::memory_order_release);
    return kResultOk;
}

tresult PLUGIN_API Hem13Effect::process(ProcessData& data) {
    RackEngine& eng = *engine_;
    // ---- 1. incoming parameter changes (last point per queue; engine slews per sample) ----
    std::uint32_t touched[64];
    int nTouched = 0;
    if (IParameterChanges* in = data.inputParameterChanges) {
        const int32 nq = in->getParameterCount();
        for (int32 q = 0; q < nq; ++q) {
            IParamValueQueue* pq = in->getParameterData(q);
            if (!pq || pq->getPointCount() <= 0) continue;
            int32 off = 0; ParamValue v = 0;
            if (pq->getPoint(pq->getPointCount() - 1, off, v) != kResultOk) continue;
            const ParamID id = pq->getParameterId();
            const auto d = decodeParamId(id);
            if (!d.valid) continue;
            const float plain = fromNormalized(d.global ? kGlobalParams[d.param] : kStemParams[d.param], v);
            eng.setHostParam(id, plain);
            if (nTouched < 64) touched[nTouched++] = id;
        }
    }
    // ---- 2. audio ----
    if (data.numSamples > 0) {
        for (auto& p : inPtrs_) p = nullptr;
        for (auto& p : stemPtrs_) p = nullptr;
        for (int32 b = 0; b < std::min<int32>(data.numInputs, kNumStems); ++b) {
            const AudioBusBuffers& bus = data.inputs[b];
            if (bus.numChannels >= 1 && bus.channelBuffers32) {
                inPtrs_[static_cast<std::size_t>(2 * b)] = bus.channelBuffers32[0];
                inPtrs_[static_cast<std::size_t>(2 * b + 1)] = bus.numChannels >= 2 ? bus.channelBuffers32[1] : bus.channelBuffers32[0];
            }
        }
        float* outL = nullptr; float* outR = nullptr;
        if (data.numOutputs > 0 && data.outputs[0].numChannels >= 2 && data.outputs[0].channelBuffers32) {
            outL = data.outputs[0].channelBuffers32[0]; outR = data.outputs[0].channelBuffers32[1];
        }
        bool anyStemOut = false;
        for (int32 b = 1; b < std::min<int32>(data.numOutputs, kNumStems + 1); ++b) {
            AudioBusBuffers& bus = data.outputs[b];
            if (bus.numChannels >= 2 && bus.channelBuffers32) {
                stemPtrs_[static_cast<std::size_t>(2 * (b - 1))] = bus.channelBuffers32[0];
                stemPtrs_[static_cast<std::size_t>(2 * (b - 1) + 1)] = bus.channelBuffers32[1];
                anyStemOut = true;
            }
        }
        eng.process(inPtrs_.data(), anyStemOut ? stemPtrs_.data() : nullptr, outL, outR, static_cast<std::uint32_t>(data.numSamples));
        for (int32 b = 0; b < data.numOutputs; ++b) data.outputs[b].silenceFlags = 0;
    }
    // ---- 3. report engine-side changes (preset templates, reset, state restore) to the host ----
    const RackParams& w = eng.working();
    for (int i = 0; i < nTouched; ++i) {     // values the host just sent are known to it: no echo
        const auto d = decodeParamId(touched[i]);
        if (d.global) sent_.global[d.param] = w.global[d.param]; else sent_.stem[d.stem][d.param] = w.stem[d.stem][d.param];
    }
    if (IParameterChanges* out = data.outputParameterChanges) {
        auto emit = [&](ParamID id, const ParamDef& def, float v) {
            int32 qi = 0;
            if (IParamValueQueue* q = out->addParameterData(id, qi)) { int32 pi = 0; q->addPoint(0, hem13::toNormalized(def, v), pi); }
        };
        for (int g = 0; g < kNumGlobalParams; ++g)
            if (w.global[g] != sent_.global[g]) { emit(globalParamId(g), kGlobalParams[g], w.global[g]); sent_.global[g] = w.global[g]; }
        for (int s = 0; s < kNumStems; ++s)
            for (int p = 0; p < kNumStemParams; ++p)
                if (w.stem[s][p] != sent_.stem[s][p]) { emit(stemParamId(s, p), kStemParams[p], w.stem[s][p]); sent_.stem[s][p] = w.stem[s][p]; }
    }
    return kResultOk;
}

// ---- controller side ----------------------------------------------------------
tresult PLUGIN_API Hem13Effect::setParamNormalized(ParamID tag, ParamValue value) {
    const tresult r = SingleComponentEffect::setParamNormalized(tag, value);
    const auto d = decodeParamId(tag);
    if (d.valid) ctl_.mirrorHost(tag, fromNormalized(d.global ? kGlobalParams[d.param] : kStemParams[d.param], value));
    return r;
}

void Hem13Effect::guiBeginEdit(std::uint32_t id) { SingleComponentEffect::beginEdit(id); }
void Hem13Effect::guiPerformEdit(std::uint32_t id, float plain) {
    const auto d = decodeParamId(id);
    if (!d.valid) return;
    const ParamValue n = hem13::toNormalized(d.global ? kGlobalParams[d.param] : kStemParams[d.param], plain);
    SingleComponentEffect::setParamNormalized(id, n);
    SingleComponentEffect::performEdit(id, n);
}
void Hem13Effect::guiEndEdit(std::uint32_t id) { SingleComponentEffect::endEdit(id); }

void Hem13Effect::pushSnapshotToHostParams(const RackParams& p) {
    for (int g = 0; g < kNumGlobalParams; ++g) SingleComponentEffect::setParamNormalized(globalParamId(g), hem13::toNormalized(kGlobalParams[g], p.global[g]));
    for (int s = 0; s < kNumStems; ++s)
        for (int i = 0; i < kNumStemParams; ++i)
            SingleComponentEffect::setParamNormalized(stemParamId(s, i), hem13::toNormalized(kStemParams[i], p.stem[s][i]));
}

void Hem13Effect::guiResetAllToZero() {
    // Live: publish zero snapshot through the bridge (all 3 slots, new epoch); the processor
    // then reports every changed value via outputParameterChanges. Stopped: cold boot.
    const bool live = processing();
    if (!ctl_.resetAllToZero(live)) ctl_.resetAllToZero(false);
    pushSnapshotToHostParams(ctl_.params());
    if (componentHandler) componentHandler->restartComponent(kParamValuesChanged);
}

tresult PLUGIN_API Hem13Effect::getState(IBStream* state) {
    if (!state) return kResultFalse;
    RackParams p = RackParams::zero();
    for (int g = 0; g < kNumGlobalParams; ++g) p.global[g] = fromNormalized(kGlobalParams[g], getParamNormalized(globalParamId(g)));
    for (int s = 0; s < kNumStems; ++s)
        for (int i = 0; i < kNumStemParams; ++i) p.stem[s][i] = fromNormalized(kStemParams[i], getParamNormalized(stemParamId(s, i)));
    // Serialise with the controller's binary format ("HEM13ST", v1).
    RackStateBridge tmpB; RackController tmp(tmpB); tmp.restore(p);
    const auto blob = tmp.saveState();
    int32 written = 0;
    return state->write(const_cast<std::uint8_t*>(blob.data()), static_cast<int32>(blob.size()), &written) == kResultOk &&
                   written == static_cast<int32>(blob.size()) ? kResultOk : kResultFalse;
}

tresult PLUGIN_API Hem13Effect::setState(IBStream* state) {
    if (!state) return kResultFalse;
    std::vector<std::uint8_t> buf;
    std::uint8_t chunk[4096];
    for (;;) {
        int32 got = 0;
        if (state->read(chunk, sizeof chunk, &got) != kResultOk || got <= 0) break;
        buf.insert(buf.end(), chunk, chunk + got);
        if (buf.size() > (1u << 20)) return kResultFalse;
    }
    if (!ctl_.loadState(buf.data(), buf.size())) return kResultFalse;   // publishes to the engine
    pushSnapshotToHostParams(ctl_.params());
    return kResultOk;
}

IPlugView* PLUGIN_API Hem13Effect::createView(FIDString name) {
#ifdef _WIN32
    if (name && std::strcmp(name, ViewType::kEditor) == 0) return new Hem13PlugView(*this);
#else
    (void)name;
#endif
    return nullptr;
}

} // namespace hem13::vst
