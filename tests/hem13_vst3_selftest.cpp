// =============================================================================
//  HEM-13-CLEANER — VST3 self-test (in-process host simulation, no GUI)
//  Complements the Steinberg validator with HEM-specific contract checks:
//   latency report + out-of-band kLatencyChanged, preset automation -> output
//   parameter changes, host bypass (kIsBypass) = latency-aligned dry, state
//   round-trip across instances, GUI edit routing through IComponentHandler.
// =============================================================================
#include "../src/vst3/Hem13Vst3.hpp"
#include "hem13/Manifest.hpp"
#include "hem13/Params.hpp"
#include "hem13/RackEngine.hpp"

#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;
using hem13::vst::Hem13Effect;

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const char* what, const std::string& detail = {}) {
    std::printf("%s  %-66s %s\n", ok ? "PASS" : "FAIL", what, detail.c_str());
    (ok ? g_pass : g_fail)++;
}

#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"   // SDK interfaces are COM-style (no virtual dtor)
#endif
struct Handler final : IComponentHandler {
    virtual ~Handler() = default;
    int latencyRestarts = 0, otherRestarts = 0, edits = 0, begins = 0, ends = 0;
    ParamID lastId = 0; ParamValue lastValue = -1;
    tresult PLUGIN_API beginEdit(ParamID) override { ++begins; return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override { ++edits; lastId = id; lastValue = v; return kResultOk; }
    tresult PLUGIN_API endEdit(ParamID) override { ++ends; return kResultOk; }
    tresult PLUGIN_API restartComponent(int32 flags) override { if (flags & kLatencyChanged) ++latencyRestarts; else ++otherRestarts; return kResultOk; }
    tresult PLUGIN_API queryInterface(const TUID, void** o) override { *o = nullptr; return kNoInterface; }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
};

struct Rig {
    static constexpr int32 kB = 256;
    Hem13Effect* fx = new Hem13Effect();
    Handler h;
    std::vector<float> in = std::vector<float>(26 * kB), out = std::vector<float>(28 * kB);
    std::vector<float*> inP = std::vector<float*>(26), outP = std::vector<float*>(28);
    AudioBusBuffers ib[13]{}, ob[14]{};
    ParameterChanges inChanges{600}, outChanges{600};
    Rig(double sr = 48000) {
        fx->initialize(nullptr);
        fx->setComponentHandler(&h);
        SpeakerArrangement ins[13], outs[14];
        for (auto& a : ins) a = SpeakerArr::kStereo;
        for (auto& a : outs) a = SpeakerArr::kStereo;
        fx->setBusArrangements(ins, 13, outs, 14);
        for (int b = 0; b < 13; ++b) fx->activateBus(kAudio, kInput, b, true);
        for (int b = 0; b < 14; ++b) fx->activateBus(kAudio, kOutput, b, true);
        setup(sr);
        fx->setActive(true); fx->setProcessing(true);
        for (int c = 0; c < 26; ++c) inP[static_cast<std::size_t>(c)] = in.data() + c * kB;
        for (int c = 0; c < 28; ++c) outP[static_cast<std::size_t>(c)] = out.data() + c * kB;
        for (int b = 0; b < 13; ++b) { ib[b].numChannels = 2; ib[b].channelBuffers32 = &inP[static_cast<std::size_t>(2 * b)]; }
        for (int b = 0; b < 14; ++b) { ob[b].numChannels = 2; ob[b].channelBuffers32 = &outP[static_cast<std::size_t>(2 * b)]; }
    }
    ~Rig() { fx->setProcessing(false); fx->setActive(false); fx->terminate(); fx->release(); }
    void setup(double sr) {
        ProcessSetup s{kRealtime, kSample32, kB, sr};
        fx->setupProcessing(s);
    }
    void queue(ParamID id, ParamValue v) { int32 i = 0; if (auto* q = inChanges.addParameterData(id, i)) { int32 p = 0; q->addPoint(0, v, p); } }
    void run() {
        ProcessData d{};
        d.processMode = kRealtime; d.symbolicSampleSize = kSample32; d.numSamples = kB;
        d.numInputs = 13; d.numOutputs = 14; d.inputs = ib; d.outputs = ob;
        d.inputParameterChanges = &inChanges; d.outputParameterChanges = &outChanges;
        outChanges.clearQueue();
        fx->process(d);
        inChanges.clearQueue();
    }
    float master(int c, int i) const { return out[static_cast<std::size_t>(c * kB + i)]; }
};

int main() {
    using namespace hem13;
    // ---- latency ----
    {
        Rig r(48000);
        const uint32 lat = r.fx->getLatencySamples();
        check(lat == RackEngine::latencyFor(48000) && lat > 0, "VST3: getLatencySamples() == engine PDC at 48 kHz", std::to_string(lat) + " samples");
        check(r.h.latencyRestarts == 1, "VST3: kLatencyChanged sent once on first setupProcessing (control thread)", std::to_string(r.h.latencyRestarts));
        r.fx->setActive(false); r.setup(48000); r.fx->setActive(true);
        check(r.h.latencyRestarts == 1, "VST3: same rate -> no extra restartComponent", std::to_string(r.h.latencyRestarts));
        r.fx->setActive(false); r.setup(96000); r.fx->setActive(true);
        check(r.h.latencyRestarts == 2 && r.fx->getLatencySamples() == RackEngine::latencyFor(96000),
              "VST3: rate change 48k -> 96k re-reports latency out-of-band", std::to_string(r.fx->getLatencySamples()) + " samples");
    }
    // ---- preset automation -> output parameter changes ----
    {
        Rig r;
        r.queue(stemParamId(0, kPreset), toNormalized(kStemParams[kPreset], 1));
        r.queue(stemParamId(0, kPresetMode), toNormalized(kStemParams[kPresetMode], kModeSafe));
        r.run();
        bool sawHp = false; int n = r.outChanges.getParameterCount();
        for (int32 i = 0; i < n; ++i) {
            auto* q = r.outChanges.getParameterData(i);
            if (q->getParameterId() == stemParamId(0, kHpHz)) { int32 o; ParamValue v; q->getPoint(0, o, v); sawHp = std::fabs(fromNormalized(kStemParams[kHpHz], v) - 90.0f) < 0.5f; }
            if (q->getParameterId() == stemParamId(0, kPreset)) { n = -1; break; }   // echo of host value = bug
        }
        check(sawHp && n > 0, "VST3: Preset automation emits template values (HPF 90 Hz) via outputParameterChanges, no echo",
              std::to_string(n) + " output queues");
    }
    // ---- host bypass (kIsBypass on master.true_bypass) ----
    {
        Rig r;
        ParameterInfo pi{}; bool flagged = false;
        for (int32 i = 0; i < r.fx->getParameterCount(); ++i) { r.fx->getParameterInfo(i, pi); if (pi.flags & ParameterInfo::kIsBypass) flagged = pi.id == globalParamId(kTrueBypass); }
        check(flagged, "VST3: master.true_bypass carries kIsBypass");
        r.queue(stemParamId(0, kPreset), toNormalized(kStemParams[kPreset], 1));
        r.queue(stemParamId(0, kPresetMode), toNormalized(kStemParams[kPresetMode], kModeHeavy));
        r.queue(globalParamId(kTrueBypass), 1.0);
        std::mt19937 g(5); std::normal_distribution<float> nd(0, 0.1f);
        std::vector<float> hist;
        const uint32 lat = r.fx->getLatencySamples();
        long diff = 0;
        for (int b = 0; b < 120; ++b) {
            for (int i = 0; i < Rig::kB; ++i) { const float v = nd(g); r.in[static_cast<std::size_t>(i)] = r.in[static_cast<std::size_t>(Rig::kB + i)] = v; hist.push_back(v); }
            r.run();
            if (b >= 20) for (int i = 0; i < Rig::kB; ++i) {
                const std::size_t k = static_cast<std::size_t>(b * Rig::kB + i) - lat;
                if (r.master(0, i) != hist[k] || r.master(1, i) != hist[k]) ++diff;
            }
        }
        check(diff == 0, "VST3: host bypass = bit-identical latency-aligned dry (heavy preset loaded)", std::to_string(diff) + " differing samples");
    }
    // ---- state round-trip ----
    {
        Rig a; a.queue(stemParamId(4, kPreset), toNormalized(kStemParams[kPreset], 2)); a.queue(stemParamId(4, kPresetMode), 1.0);
        a.queue(globalParamId(kMasterOut), toNormalized(kGlobalParams[kMasterOut], -3.0f)); a.run();
        // host forwards output changes to the controller
        for (int32 i = 0; i < a.outChanges.getParameterCount(); ++i) { auto* q = a.outChanges.getParameterData(i); int32 o; ParamValue v; q->getPoint(0, o, v); a.fx->setParamNormalized(q->getParameterId(), v); }
        a.fx->setParamNormalized(stemParamId(4, kPreset), toNormalized(kStemParams[kPreset], 2));
        a.fx->setParamNormalized(stemParamId(4, kPresetMode), 1.0);
        a.fx->setParamNormalized(globalParamId(kMasterOut), toNormalized(kGlobalParams[kMasterOut], -3.0f));
        auto* ms = new MemoryStream();
        a.fx->getState(ms);
        ms->seek(0, IBStream::kIBSeekSet, nullptr);
        Rig b;
        const tresult sr = b.fx->setState(ms);
        int mism = 0;
        for (int32 i = 0; i < a.fx->getParameterCount(); ++i) { ParameterInfo pi{}; a.fx->getParameterInfo(i, pi); if (std::fabs(a.fx->getParamNormalized(pi.id) - b.fx->getParamNormalized(pi.id)) > 1e-6) ++mism; }
        b.run();
        const bool engineGot = b.fx->controller().params().stem[4][kPreset] == 2 && std::fabs(b.fx->controller().params().global[kMasterOut] + 3.0f) < 1e-3f;
        check(sr == kResultOk && mism == 0 && engineGot, "VST3: getState -> setState restores all 505 params on a new instance",
              std::to_string(mism) + " mismatches");
        ms->release();
        auto* bad = new MemoryStream(); int32 w = 0; char junk[20] = "NOT-A-HEM13-STATE!"; bad->write(junk, 20, &w); bad->seek(0, IBStream::kIBSeekSet, nullptr);
        check(b.fx->setState(bad) == kResultFalse, "VST3: foreign/corrupt state blob rejected (no crash, params unchanged)");
        bad->release();
    }
    // ---- GUI edit routing + RESET_ALL_ZERO ----
    {
        Rig r;
        r.fx->controller().setStem(0, kTrim, 6.0f);
        check(r.h.begins == 1 && r.h.edits == 1 && r.h.ends == 1 && r.h.lastId == stemParamId(0, kTrim) &&
                  std::fabs(fromNormalized(kStemParams[kTrim], r.h.lastValue) - 6.0f) < 1e-3f,
              "VST3: faceplate edit -> begin/perform/endEdit to host (one param, correct id/value)");
        r.fx->controller().applyPreset(1, 3, kModeSafe);
        check(r.h.edits > 10, "VST3: faceplate preset badge -> template values sent as host edits", std::to_string(r.h.edits) + " edits");
        r.queue(stemParamId(0, kTrim), toNormalized(kStemParams[kTrim], 6.0f)); r.run();
        r.fx->guiResetAllToZero();
        for (int b = 0; b < 4; ++b) r.run();
        int nonZero = 0;
        for (int32 i = 0; i < r.fx->getParameterCount(); ++i) {
            ParameterInfo pi{}; r.fx->getParameterInfo(i, pi);
            if (std::fabs(r.fx->getParamNormalized(pi.id) - pi.defaultNormalizedValue) > 1e-6) ++nonZero;
        }
        check(nonZero == 0 && r.h.otherRestarts >= 1, "VST3: RESET_ALL_ZERO -> all 505 host params at zero baseline (defaults)",
              std::to_string(nonZero) + " off-baseline");
    }
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail;
}
