// =============================================================================
//  HEM-13-CLEANER (GPT version) - VST3 self-test
//  Drives the plug-in object the way a host does and measures real audio:
//  neutral = unity, master gain -6 dB, true bypass, preset routing and
//  state save / restore.
// =============================================================================
#include "GptVst3.hpp"

#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {
int failures = 0, passes = 0;
void check(bool ok, const std::string& what, const std::string& detail = {}) {
    std::printf("[%s] %s%s%s\n", ok ? "PASS" : "FAIL", what.c_str(), detail.empty() ? "" : "  -- ", detail.c_str());
    (ok ? passes : failures)++;
}
std::string num(double v) { char b[64]; std::snprintf(b, sizeof b, "%.3f", v); return b; }

constexpr double kSr = 48000.0;
constexpr int32 kBlock = 512;
unsigned slot(const char* id) { return static_cast<unsigned>(hem::slotIndex(id)); }

struct Rig {
    hemgpt::GptEffect* fx = new hemgpt::GptEffect();
    std::vector<std::vector<float>> in = std::vector<std::vector<float>>(2 * hem::stemCount, std::vector<float>(kBlock, 0.f));
    std::vector<float> outL = std::vector<float>(kBlock), outR = std::vector<float>(kBlock);
    std::vector<float*> inPtr = std::vector<float*>(2 * hem::stemCount);
    std::vector<AudioBusBuffers> inBus = std::vector<AudioBusBuffers>(hem::stemCount);
    AudioBusBuffers outBus{};
    float* outPtr[2]{};
    double phase = 0;
    Rig() {
        fx->initialize(nullptr);
        ProcessSetup setup{kRealtime, kSample32, kBlock, kSr};
        fx->setupProcessing(setup);
        fx->setActive(true);
        fx->setProcessing(true);
        for (unsigned b = 0; b < hem::stemCount; ++b) {
            inPtr[2 * b] = in[2 * b].data();
            inPtr[2 * b + 1] = in[2 * b + 1].data();
            inBus[b].numChannels = 2;
            inBus[b].channelBuffers32 = &inPtr[2 * b];
        }
        outPtr[0] = outL.data(); outPtr[1] = outR.data();
        outBus.numChannels = 2;
        outBus.channelBuffers32 = outPtr;
    }
    ~Rig() { fx->setProcessing(false); fx->setActive(false); fx->terminate(); fx->release(); }
    // Renders `blocks` blocks of a 1 kHz sine (amp) on stem 1; returns output RMS of the last block.
    double run(int blocks, float amp, ParameterChanges* changes = nullptr, double* inRms = nullptr) {
        double out = 0, inp = 0;
        for (int k = 0; k < blocks; ++k) {
            for (int32 i = 0; i < kBlock; ++i) {
                const float v = amp * static_cast<float>(std::sin(phase));
                phase += 2 * 3.14159265358979 * 1000.0 / kSr;
                in[0][static_cast<std::size_t>(i)] = v;
                in[1][static_cast<std::size_t>(i)] = v;
            }
            ProcessData d{};
            d.processMode = kRealtime;
            d.symbolicSampleSize = kSample32;
            d.numSamples = kBlock;
            d.numInputs = static_cast<int32>(hem::stemCount);
            d.inputs = inBus.data();
            d.numOutputs = 1;
            d.outputs = &outBus;
            d.inputParameterChanges = k == 0 ? changes : nullptr;
            fx->process(d);
            if (k == blocks - 1) {
                double so = 0, si = 0;
                for (int32 i = 0; i < kBlock; ++i) {
                    so += outL[static_cast<std::size_t>(i)] * outL[static_cast<std::size_t>(i)];
                    si += in[0][static_cast<std::size_t>(i)] * in[0][static_cast<std::size_t>(i)];
                }
                out = std::sqrt(so / kBlock); inp = std::sqrt(si / kBlock);
            }
        }
        if (inRms) *inRms = inp;
        return out;
    }
};

double db(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }

void change(ParameterChanges& pc, unsigned s, unsigned stem, float plain) {
    int32 idx = 0;
    if (IParamValueQueue* q = pc.addParameterData(hemgpt::paramId(s, stem), idx)) {
        int32 p = 0;
        q->addPoint(0, hemgpt::toNormalized(s, plain), p);
    }
}
} // namespace

int main() {
    {
        Rig r;
        check(r.fx->getParameterCount() > 100, "plug-in exposes its controls",
              std::to_string(r.fx->getParameterCount()) + " parameters");
        ParameterInfo bypass{};
        bool foundBypass = false;
        for (int32 i = 0; i < r.fx->getParameterCount(); ++i)
            if (r.fx->getParameterInfo(i, bypass) == kResultOk && (bypass.flags & ParameterInfo::kIsBypass)) foundBypass = true;
        check(foundBypass, "TRUE BYPASS is flagged as the host bypass switch");

        double inRms = 0;
        const double out = r.run(40, 0.25f, nullptr, &inRms);
        check(std::fabs(db(out) - db(inRms)) < 0.1, "neutral settings pass stem 1 at unity",
              "in " + num(db(inRms)) + " dBFS, out " + num(db(out)) + " dBFS");

        ParameterChanges pc;
        change(pc, slot("master.gain"), 0, -6.0f);
        const double quiet = r.run(40, 0.25f, &pc, &inRms);
        check(std::fabs((db(quiet) - db(inRms)) + 6.0) < 0.2, "MASTER GAIN -6 dB measured",
              "change " + num(db(quiet) - db(inRms)) + " dB");

        ParameterChanges by;
        change(by, slot("master.true_bypass"), 0, 1.0f);
        const double byp = r.run(40, 0.25f, &by, &inRms);
        check(std::fabs(db(byp) - db(inRms)) < 0.1, "TRUE BYPASS returns the dry level (master gain skipped)",
              "change " + num(db(byp) - db(inRms)) + " dB");

        ParameterChanges mute;
        change(mute, slot("master.true_bypass"), 0, 0.0f);
        change(mute, slot("master.gain"), 0, 0.0f);
        change(mute, slot("stem_01.mute"), 0, 1.0f);
        const double muted = r.run(40, 0.25f, &mute, &inRms);
        check(db(muted) < -80.0, "STEM 01 MUTE silences stem 1", "out " + num(db(muted)) + " dBFS");
    }
    {
        // Preset from the editor helper: VOCAL on stem 3 sets that stem's cleanup knobs only.
        Rig r;
        r.fx->applyPreset(2, 1);
        const float hp3 = r.fx->edit().get(slot("filter.highpass"), 2);
        const float hp1 = r.fx->edit().get(slot("filter.highpass"), 0);
        check(hp3 == 70.0f && hp1 == 0.0f, "VOCAL preset on stem 3 sets its high-pass to 70 Hz, stem 1 untouched",
              "stem3 " + num(hp3) + " Hz, stem1 " + num(hp1) + " Hz");
        const double n = r.fx->getParamNormalized(hemgpt::paramId(slot("filter.highpass"), 2));
        check(std::fabs(hemgpt::toPlain(slot("filter.highpass"), n) - 70.0f) < 0.01f,
              "preset change is reported to the host parameter");

        // State round trip into a second instance.
        r.fx->setParamNormalized(hemgpt::paramId(slot("stem_05.trim"), 0), hemgpt::toNormalized(slot("stem_05.trim"), -9.0f));
        MemoryStream stream;
        check(r.fx->getState(&stream) == kResultOk, "save state");
        stream.seek(0, IBStream::kIBSeekSet, nullptr);
        Rig r2;
        check(r2.fx->setState(&stream) == kResultOk, "load state into a fresh instance");
        const float trim = r2.fx->edit().get(slot("stem_05.trim"), 0);
        const float hp = r2.fx->edit().get(slot("filter.highpass"), 2);
        check(std::fabs(trim + 9.0f) < 0.01f && hp == 70.0f, "state restores stem 5 trim and stem 3 high-pass",
              "trim " + num(trim) + " dB, hp " + num(hp) + " Hz");
        MemoryStream junk;
        int32 w = 0;
        junk.write(const_cast<char*>("garbage!"), 8, &w);
        junk.seek(0, IBStream::kIBSeekSet, nullptr);
        check(r2.fx->setState(&junk) == kResultFalse, "corrupt state is refused");
    }
    std::printf("\nRESULT: %d passed, %d failed\n", passes, failures);
    return failures == 0 ? 0 : 1;
}
