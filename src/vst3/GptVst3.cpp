// =============================================================================
//  HEM-13-CLEANER (GPT version) - VST3 plug-in (see GptVst3.hpp)
// =============================================================================
#include "GptVst3.hpp"

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "public.sdk/source/vst/vstparameters.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
#include "GptPlugView.hpp"
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace hemgpt {
namespace {

constexpr char kMagic[8] = {'H', 'E', 'M', 'G', 'P', 'T', '0', '1'};

void toU16(const std::string& s, String128 out) {
    const std::size_t n = std::min<std::size_t>(s.size(), 127);
    for (std::size_t i = 0; i < n; ++i) out[i] = static_cast<char16>(static_cast<unsigned char>(s[i]));
    out[n] = 0;
}

std::string upperWords(std::string_view id) {
    std::string r;
    for (char c : id) r.push_back(c == '_' || c == '.' ? ' ' : static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    return r;
}

// Linear range parameter whose text matches what the faceplate shows.
class SlotParameter : public RangeParameter {
public:
    SlotParameter(unsigned slot, ParamID id, const std::string& title, int32 flags)
        : slot_(slot) {
        const auto& s = hem::slots[slot];
        toU16(title, info.title);
        toU16(title.substr(0, 16), info.shortTitle);
        toU16(std::string(s.unit), info.units);
        info.id = id;
        info.stepCount = stepCount(slot);
        info.flags = flags;
        info.unitId = kRootUnitId;
        minPlain = s.min;
        maxPlain = s.max;
        info.defaultNormalizedValue = hemgpt::toNormalized(slot, s.neutral);
        valueNormalized = info.defaultNormalizedValue;
        precision = 2;
    }
    ParamValue toPlain(ParamValue n) const SMTG_OVERRIDE { return hemgpt::toPlain(slot_, n); }
    ParamValue toNormalized(ParamValue p) const SMTG_OVERRIDE { return hemgpt::toNormalized(slot_, static_cast<float>(p)); }
    void toString(ParamValue n, String128 string) const SMTG_OVERRIDE {
        const auto& s = hem::slots[slot_];
        const float v = hemgpt::toPlain(slot_, n);
        std::string txt;
        if (s.kind == "toggle") txt = v > 0.5f ? "ON" : "OFF";
        else if (s.kind == "select") {
            static const char* names[] = {"NEUTRAL", "VOCAL", "REPAIR"};
            txt = names[std::clamp<long>(std::lround(v), 0, 2)];
        } else {
            char b[32];
            std::snprintf(b, sizeof b, "%.2f", static_cast<double>(v));
            txt = b;
        }
        toU16(txt, string);
    }
    bool fromString(const TChar* string, ParamValue& n) const SMTG_OVERRIDE {
        std::string txt;
        for (const TChar* c = string; c && *c; ++c) txt.push_back(*c < 128 ? static_cast<char>(*c) : '?');
        const int steps = stepCount(slot_);
        for (int k = 0; steps > 0 && k <= steps; ++k) {           // ON / OFF / preset names
            const ParamValue cand = static_cast<ParamValue>(k) / steps;
            String128 lab;
            toString(cand, lab);
            std::string l;
            for (const TChar* c = lab; *c; ++c) l.push_back(static_cast<char>(*c));
            if (l == txt) { n = cand; return true; }
        }
        char* end = nullptr;
        const float v = std::strtof(txt.c_str(), &end);
        if (end == txt.c_str()) return false;
        n = hemgpt::toNormalized(slot_, v);
        return true;
    }
private:
    unsigned slot_;
};

} // namespace

int stepCount(unsigned slot) noexcept {
    const auto k = hem::slots[slot].kind;
    if (k == "toggle") return 1;
    if (k == "select") return static_cast<int>(hem::slots[slot].max - hem::slots[slot].min);
    return 0;
}

float toPlain(unsigned slot, double normalized) noexcept {
    const auto& s = hem::slots[slot];
    const double n = std::isfinite(normalized) ? std::clamp(normalized, 0.0, 1.0) : 0.0;
    const int steps = stepCount(slot);
    if (steps > 0) return s.min + static_cast<float>(std::lround(n * steps));
    return static_cast<float>(s.min + n * (s.max - s.min));
}

double toNormalized(unsigned slot, float plain) noexcept {
    const auto& s = hem::slots[slot];
    if (!(s.max > s.min) || !std::isfinite(plain)) return 0.0;
    return std::clamp((static_cast<double>(plain) - s.min) / (static_cast<double>(s.max) - s.min), 0.0, 1.0);
}

GptEffect::GptEffect() = default;
GptEffect::~GptEffect() = default;

tresult PLUGIN_API GptEffect::initialize(FUnknown* context) {
    const tresult r = SingleComponentEffect::initialize(context);
    if (r != kResultOk) return r;

    for (unsigned s = 0; s < hem::stemCount; ++s) {
        char nm[32];
        std::snprintf(nm, sizeof nm, "Stem %02u", s + 1);
        String128 u; toU16(nm, u);
        addAudioInput(u, SpeakerArr::kStereo, s == 0 ? kMain : kAux, s == 0 ? BusInfo::kDefaultActive : 0);
    }
    {
        String128 u; toU16("Master", u);
        addAudioOutput(u, SpeakerArr::kStereo, kMain, BusInfo::kDefaultActive);
    }

    for (unsigned slot = 0; slot < hem::slots.size(); ++slot) {
        if (!isEditable(slot)) continue;
        int32 flags = ParameterInfo::kCanAutomate;
        if (hem::slots[slot].id == "master.true_bypass") flags |= ParameterInfo::kIsBypass;
        if (hem::slots[slot].kind == "select") flags |= ParameterInfo::kIsList;
        const std::string base = upperWords(hem::slots[slot].id);
        if (isPerStem(slot)) {
            for (unsigned stem = 0; stem < hem::stemCount; ++stem) {
                char t[96];
                std::snprintf(t, sizeof t, "%02u %s", stem + 1, base.c_str());
                parameters.addParameter(new SlotParameter(slot, paramId(slot, stem), t, flags));
            }
        } else {
            parameters.addParameter(new SlotParameter(slot, paramId(slot, 0), base, flags));
        }
    }
    edit_ = hem::Parameters::neutral();
    return kResultOk;
}

tresult PLUGIN_API GptEffect::terminate() {
    engine_.reset();
    return SingleComponentEffect::terminate();
}

tresult PLUGIN_API GptEffect::setBusArrangements(SpeakerArrangement* inputs, int32 numIns,
                                                 SpeakerArrangement* outputs, int32 numOuts) {
    if (numIns != static_cast<int32>(hem::stemCount) || numOuts != 1) return kResultFalse;
    for (int32 i = 0; i < numIns; ++i) if (inputs[i] != SpeakerArr::kStereo) return kResultFalse;
    if (outputs[0] != SpeakerArr::kStereo) return kResultFalse;
    return SingleComponentEffect::setBusArrangements(inputs, numIns, outputs, numOuts);
}

tresult PLUGIN_API GptEffect::canProcessSampleSize(int32 s) { return s == kSample32 ? kResultTrue : kResultFalse; }

tresult PLUGIN_API GptEffect::setupProcessing(ProcessSetup& setup) {
    // Control thread, host is not processing: allocation is allowed here.
    sampleRate_ = setup.sampleRate;
    maxBlock_ = std::max<int32>(setup.maxSamplesPerBlock, 1);
    for (auto& v : in_) v.assign(static_cast<std::size_t>(maxBlock_), hem::Stereo{});
    out_.assign(static_cast<std::size_t>(maxBlock_), hem::Stereo{});
    engine_ = std::make_unique<hem::Engine>(bridge_, sampleRate_);
    return SingleComponentEffect::setupProcessing(setup);
}

tresult PLUGIN_API GptEffect::setActive(TBool state) {
    if (state && sampleRate_ > 0 && maxBlock_ > 0)
        engine_ = std::make_unique<hem::Engine>(bridge_, sampleRate_);   // fresh filters and delay
    return kResultOk;
}

tresult PLUGIN_API GptEffect::process(ProcessData& data) {
    // ---- 1. parameters: state restore first, then host changes ----
    bool changed = false;
    const std::uint32_t gen = restoreGen_.load(std::memory_order_acquire);
    if (gen != restoreSeen_) {
        restoreSeen_ = gen;
        audio_ = restore_.latest();
        changed = true;
    }
    if (IParameterChanges* in = data.inputParameterChanges) {
        const int32 nq = in->getParameterCount();
        for (int32 q = 0; q < nq; ++q) {
            IParamValueQueue* pq = in->getParameterData(q);
            if (!pq || pq->getPointCount() <= 0) continue;
            int32 off = 0; ParamValue v = 0;
            if (pq->getPoint(pq->getPointCount() - 1, off, v) != kResultOk) continue;
            const Decoded d = decode(pq->getParameterId());
            if (!d.valid) continue;
            audio_.set(d.slot, toPlain(d.slot, v), d.stem);
            changed = true;
        }
    }
    const unsigned sel = selected_.load(std::memory_order_acquire);
    if (sel != audio_.selected) { audio_.selected = sel; changed = true; }
    if (changed) bridge_.replace(audio_);

    // ---- 2. audio ----
    if (data.numSamples <= 0 || data.numOutputs < 1) return kResultOk;
    AudioBusBuffers& ob = data.outputs[0];
    if (ob.numChannels < 2 || !ob.channelBuffers32) return kResultOk;
    float* outL = ob.channelBuffers32[0];
    float* outR = ob.channelBuffers32[1];
    if (!engine_ || out_.empty()) {
        std::fill_n(outL, data.numSamples, 0.0f);
        std::fill_n(outR, data.numSamples, 0.0f);
        ob.silenceFlags = 3;
        return kResultOk;
    }
    const int32 total = data.numSamples;
    for (int32 done = 0; done < total;) {
        const int32 n = std::min<int32>(total - done, maxBlock_);
        hem::Inputs ins{};
        for (unsigned b = 0; b < hem::stemCount; ++b) {
            ins[b] = nullptr;
            if (static_cast<int32>(b) >= data.numInputs) continue;
            const AudioBusBuffers& bus = data.inputs[b];
            if (bus.numChannels < 1 || !bus.channelBuffers32) continue;
            const float* l = bus.channelBuffers32[0];
            const float* r = bus.numChannels >= 2 ? bus.channelBuffers32[1] : l;
            if (!l || !r) continue;
            hem::Stereo* dst = in_[b].data();
            for (int32 i = 0; i < n; ++i) dst[i] = {l[done + i], r[done + i]};
            ins[b] = dst;
        }
        engine_->process(ins, out_.data(), static_cast<std::size_t>(n));
        for (int32 i = 0; i < n; ++i) {
            outL[done + i] = out_[static_cast<std::size_t>(i)].l;
            outR[done + i] = out_[static_cast<std::size_t>(i)].r;
        }
        done += n;
    }
    ob.silenceFlags = 0;
    return kResultOk;
}

// ---- controller side ----------------------------------------------------------
tresult PLUGIN_API GptEffect::setParamNormalized(ParamID tag, ParamValue value) {
    const tresult r = SingleComponentEffect::setParamNormalized(tag, value);
    const Decoded d = decode(tag);
    if (d.valid) edit_.set(d.slot, toPlain(d.slot, value), d.stem);
    return r;
}

void GptEffect::beginGesture(unsigned slot, unsigned stem) {
    if (isEditable(slot)) SingleComponentEffect::beginEdit(paramId(slot, stem));
}
void GptEffect::performGesture(unsigned slot, unsigned stem, float plain) {
    if (!isEditable(slot)) return;
    const ParamID id = paramId(slot, stem);
    const ParamValue n = toNormalized(slot, plain);
    setParamNormalized(id, n);
    SingleComponentEffect::performEdit(id, n);
}
void GptEffect::endGesture(unsigned slot, unsigned stem) {
    if (isEditable(slot)) SingleComponentEffect::endEdit(paramId(slot, stem));
}
void GptEffect::setValue(unsigned slot, unsigned stem, float plain) {
    beginGesture(slot, stem);
    performGesture(slot, stem, plain);
    endGesture(slot, stem);
}

void GptEffect::applyPreset(unsigned stem, unsigned preset) {
    if (stem >= hem::stemCount) return;
    hem::Parameters target = edit_;
    hem::applyStemPreset(target, stem, preset);
    for (unsigned slot = 0; slot < hem::slots.size(); ++slot) {
        if (!isEditable(slot)) continue;
        const unsigned s = isPerStem(slot) ? stem : 0;
        if (target.get(slot, s) != edit_.get(slot, s)) setValue(slot, s, target.get(slot, s));
    }
}

tresult PLUGIN_API GptEffect::getState(IBStream* state) {
    if (!state) return kResultFalse;
    const std::uint32_t size = sizeof(hem::Parameters);
    int32 w1 = 0, w2 = 0, w3 = 0;
    char magic[8];
    std::memcpy(magic, kMagic, sizeof magic);
    hem::Parameters copy = edit_;
    if (state->write(magic, 8, &w1) != kResultOk || w1 != 8) return kResultFalse;
    if (state->write(const_cast<std::uint32_t*>(&size), 4, &w2) != kResultOk || w2 != 4) return kResultFalse;
    if (state->write(&copy, static_cast<int32>(size), &w3) != kResultOk || w3 != static_cast<int32>(size)) return kResultFalse;
    return kResultOk;
}

tresult PLUGIN_API GptEffect::setState(IBStream* state) {
    if (!state) return kResultFalse;
    char magic[8]{};
    std::uint32_t size = 0;
    int32 r1 = 0, r2 = 0, r3 = 0;
    if (state->read(magic, 8, &r1) != kResultOk || r1 != 8 || std::memcmp(magic, kMagic, 8) != 0) return kResultFalse;
    if (state->read(&size, 4, &r2) != kResultOk || r2 != 4 || size != sizeof(hem::Parameters)) return kResultFalse;
    hem::Parameters p = hem::Parameters::neutral();
    if (state->read(&p, static_cast<int32>(size), &r3) != kResultOk || r3 != static_cast<int32>(size)) return kResultFalse;
    // Re-clamp every value through Parameters::set (rejects NaN / out-of-range data).
    hem::Parameters clean = hem::Parameters::neutral();
    for (unsigned slot = 0; slot < hem::slots.size(); ++slot) {
        if (!isEditable(slot)) continue;
        if (isPerStem(slot)) for (unsigned s = 0; s < hem::stemCount; ++s) clean.set(slot, p.get(slot, s), s);
        else clean.set(slot, p.get(slot, 0), 0);
    }
    for (unsigned slot = 0; slot < hem::slots.size(); ++slot) {
        if (!isEditable(slot)) continue;
        const unsigned n = isPerStem(slot) ? hem::stemCount : 1;
        for (unsigned s = 0; s < n; ++s) setParamNormalized(paramId(slot, s), toNormalized(slot, clean.get(slot, s)));
    }
    restore_.publish(clean);
    restoreGen_.fetch_add(1, std::memory_order_acq_rel);
    if (componentHandler) componentHandler->restartComponent(kParamValuesChanged);
    return kResultOk;
}

IPlugView* PLUGIN_API GptEffect::createView(FIDString name) {
#ifdef _WIN32
    if (name && std::strcmp(name, ViewType::kEditor) == 0) return new GptPlugView(*this);
#else
    (void)name;
#endif
    return nullptr;
}

} // namespace hemgpt
