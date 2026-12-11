// =============================================================================
//  HEM-13-CLEANER — control & meter sweep (proves the faceplate "reads right")
//  A. Every manifest control bound to a parameter is driven to min / mid / max
//     (switches 0/1, lists every step) through the same RackController the
//     faceplate uses. For each position we check:
//       - DSP value (audio thread working copy) == UI value  (no mismatch)
//       - knob sprite rotation == expected angle (min -135 deg, mid 0, max +135)
//       - the amber readout above the knob prints the DSP value
//       - switches / rockers / LEDs / badges change their drawn state
//  B. Known test tones drive every meter; the meter value, the lit fraction
//     and the needle angle are compared with the level computed by hand.
//  C. Renders faceplate frames (min / mid / max + tones) for visual review.
//  Usage: hem13_control_sweep [--assets DIR] [--out DIR]   (renders only if --out)
// =============================================================================
#include "hem13/Manifest.hpp"
#include "hem13/Params.hpp"
#include "hem13/RackController.hpp"
#include "hem13/RackEngine.hpp"
#include "hem13/ui/Faceplate.hpp"
#include "hem13/ui/SoftRaster.hpp"

#include <cmath>
#include <cstdio>
#include <numbers>
#include <random>
#include <string>
#include <vector>

using namespace hem13;
using namespace hem13::ui;

namespace {
int gPass = 0, gFail = 0;
void check(bool ok, const std::string& what, const std::string& detail = {}) {
    std::printf("%s  %-74s %s\n", ok ? "PASS" : "FAIL", what.c_str(), detail.c_str());
    (ok ? gPass : gFail)++;
}
std::string fmt(const char* f, double a = 0, double b = 0, double c = 0, double d = 0) {
    char buf[256]; std::snprintf(buf, sizeof buf, f, a, b, c, d); return buf;
}
constexpr double kSr = 48000.0;
constexpr std::uint32_t kB = 256;
constexpr double kDeg = 180.0 / std::numbers::pi;

struct Rig {
    RackStateBridge bridge;
    RackController ctl{bridge};
    RackEngine eng{bridge};
    std::vector<float> in = std::vector<float>(26 * kB, 0.0f), L = std::vector<float>(kB), R = std::vector<float>(kB);
    std::vector<const float*> ip = std::vector<const float*>(26, nullptr);
    double phase = 0;
    Rig() { eng.prepare(kSr, kB); }
    void feed(int s) { ip[static_cast<std::size_t>(2 * s)] = in.data() + 2 * s * kB; ip[static_cast<std::size_t>(2 * s + 1)] = in.data() + (2 * s + 1) * kB; }
    float* ch(int s, int c) { return in.data() + (2 * s + c) * kB; }
    void run(int blocks = 1) { for (int b = 0; b < blocks; ++b) { eng.process(ip.data(), nullptr, L.data(), R.data(), kB); ctl.poll(kB / kSr); } }
    // fill stem s with a sine (peak in dBFS) for `seconds`, optional R polarity
    void tone(int s, double hz, double peakDb, double seconds, float rSign = 1.0f) {
        const double a = std::pow(10.0, peakDb / 20.0);
        const int blocks = static_cast<int>(seconds * kSr / kB);
        for (int b = 0; b < blocks; ++b) {
            for (std::uint32_t i = 0; i < kB; ++i) {
                const float v = static_cast<float>(a * std::sin(phase)); phase += 2 * std::numbers::pi * hz / kSr;
                ch(s, 0)[i] = v; ch(s, 1)[i] = v * rSign;
            }
            run();
        }
    }
};

const Instance* firstSprite(const std::vector<Instance>& v, int slot) {
    for (auto& i : v) if (i.slot == slot && i.kind == InstKind::Sprite) return &i;
    return nullptr;
}
const Instance* segs(const std::vector<Instance>& v, int slot) {
    for (auto& i : v) if (i.slot == slot && i.kind == InstKind::Segments) return &i;
    return nullptr;
}
std::string signature(const std::vector<Instance>& v, int slot) {      // everything drawn for one slot
    std::string s;
    for (auto& i : v) if (i.slot == slot) s += fmt("%g/%g/%g/%g;", i.angle, i.flipY ? 1 : 0, static_cast<double>(i.tint), i.fill);
    // solids/text overlays carry slot -1: include instance count near the slot rect
    const Slot& sl = kSlots[slot];
    int near = 0;
    for (auto& i : v) if (i.slot < 0 && i.x >= sl.x - 20 && i.x <= sl.x + sl.w + 20 && i.y >= sl.y - 20 && i.y <= sl.y + sl.h + 20) {
        ++near; s += fmt("c%g;", static_cast<double>(i.tint));            // overlay lamps: count + colour
    }
    return s + fmt("n%g", near);
}
int valueTextSlotFor(int param) {
    for (int i = 0; i < kNumSlots; ++i) if (kSlots[i].kind == SlotKind::ValueText && kSlots[i].param == param) return i;
    return -1;
}
int bypassParamFor(int p) {
    if (p >= kDcOn && p <= kDcBypass) return kDcBypass;
    if (p >= kHpHz && p <= kHpLpBypass) return kHpLpBypass;
    if (p >= kMcraThreshold && p <= kMcraBypass) return kMcraBypass;
    if (p >= kGateThreshold && p <= kGateBypass) return kGateBypass;
    if (p >= kClickSens && p <= kClickBypass) return kClickBypass;
    if (p >= kNotchFreq && p <= kNotchBypass) return kNotchBypass;
    if (p >= kEssFreq && p <= kEssBypass) return kEssBypass;
    if (p >= kLimCeiling && p <= kLimBypass) return kLimBypass;
    return -1;
}

void renderTo(const std::string& path, const Image& face, const Atlas& atlas, Rig& r, int width) {
    SoftRaster sr; sr.setBackground(face, width, width * 9 / 16);
    Faceplate fp; fp.render(sr, atlas, r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
    std::string err;
    if (!savePng(path, sr.frame(), &err)) std::printf("render failed: %s\n", err.c_str());
    else std::printf("RENDER %s\n", path.c_str());
}

// ---------------------------------------------------------------------------
void sweepControls() {
    int knobPositions = 0, readouts = 0, knobBad = 0, parityBad = 0, textBad = 0, switchBad = 0, switches = 0, badgeBad = 0;
    double worstAngleErr = 0;
    std::string firstProblem;
    for (int slot = 0; slot < kNumSlots; ++slot) {
        const Slot& s = kSlots[slot];
        if (s.kind == SlotKind::ValueText) continue;
        Rig r; r.feed(0);
        SlotParam sp{};
        if (!slotParam(slot, r.ctl.params(), sp)) continue;
        const ParamDef& d = sp.global ? kGlobalParams[sp.param] : kStemParams[sp.param];
        // engage the engine that owns the parameter so its readout is live
        if (!sp.global) {
            const int bp = bypassParamFor(sp.param);
            if (bp >= 0 && bp != sp.param) r.ctl.setStem(sp.stem, bp, 0.0f);
            if (sp.param >= kDcCutoff && sp.param <= kDcCutoff) r.ctl.setStem(sp.stem, kDcOn, 1.0f);
        }
        std::vector<double> norms;
        if (d.steps == 0) norms = {0.0, 0.5, 1.0};
        else for (int k = 0; k <= d.steps; ++k) norms.push_back(static_cast<double>(k) / d.steps);
        std::vector<std::string> sigs;
        for (double n : norms) {
            const float v = fromNormalized(d, n);
            if (sp.global) r.ctl.setGlobal(sp.param, v);
            else if (s.kind == SlotKind::Badge) r.ctl.applyPreset(sp.stem, static_cast<int>(std::lround(v)), std::lround(v) == 0 ? kModeOff : kModeSafe);
            else r.ctl.setStem(sp.stem, sp.param, v);
            r.run(2);
            const RackParams& ui = r.ctl.params();
            const float uiV = sp.global ? ui.global[sp.param] : ui.stem[sp.stem][sp.param];
            const float dspV = sp.global ? r.eng.working().global[sp.param] : r.eng.working().stem[sp.stem][sp.param];
            if (uiV != dspV || uiV != v) { ++parityBad; if (firstProblem.empty()) firstProblem = std::string(s.id) + " parity"; }
            std::vector<Instance> inst; Faceplate fp; fp.build(ui, r.ctl.meters(), r.ctl.advisor(), inst);
            if (s.kind == SlotKind::Knob) {
                ++knobPositions;
                const Instance* k = firstSprite(inst, slot);
                const double want = (n - 0.5) * 270.0;                   // -135 .. +135 degrees
                const double got = k ? k->angle * kDeg : 9999;
                worstAngleErr = std::max(worstAngleErr, std::fabs(got - want));
                if (std::fabs(got - want) > 0.05) { ++knobBad; if (firstProblem.empty()) firstProblem = std::string(s.id) + fmt(" angle %.2f want %.2f", got, want); }
                const int vt = valueTextSlotFor(sp.param);
                if (vt >= 0 && s.bind == Bind::ActiveStemParam) {
                    ++readouts;
                    const SlotView view = viewForSlot(vt, ui, r.ctl.meters(), r.ctl.advisor());
                    if (view.text != formatValue(d, dspV)) { ++textBad; if (firstProblem.empty()) firstProblem = std::string(s.id) + " readout '" + view.text + "'"; }
                }
            } else if (s.kind == SlotKind::Badge) {
                const SlotView view = viewForSlot(slot, ui, r.ctl.meters(), r.ctl.advisor());
                const int pr = static_cast<int>(std::lround(v));
                const bool ok = pr == 0 ? view.text == "--" : view.text.rfind(std::string(kPresetNames[static_cast<std::size_t>(pr)]), 0) == 0;
                if (!ok) { ++badgeBad; if (firstProblem.empty()) firstProblem = std::string(s.id) + " badge '" + view.text + "'"; }
            }
            sigs.push_back(signature(inst, slot));
        }
        if (s.kind != SlotKind::Knob) {
            ++switches;
            bool allDiffer = true;
            for (std::size_t a = 0; a < sigs.size(); ++a) for (std::size_t b = a + 1; b < sigs.size(); ++b) allDiffer &= sigs[a] != sigs[b];
            if (s.kind == SlotKind::Badge) allDiffer = true;   // badge checked by text above (overlay text is not slot-tagged)
            if (!allDiffer) { ++switchBad; std::printf("      stuck: %s\n", std::string(s.id).c_str()); if (firstProblem.empty()) firstProblem = std::string(s.id) + " draws the same in every position"; }
        }
    }
    check(knobBad == 0, "KNOBS: every knob rotates -135 / 0 / +135 deg at min / mid / max",
          fmt("%.0f knob positions, %.0f wrong, worst error %.3f deg", knobPositions, knobBad, worstAngleErr));
    check(textBad == 0, "READOUTS: amber value above each centre-bay knob prints the DSP value", fmt("%.0f readout positions, %.0f wrong", readouts, textBad));
    check(switchBad == 0, "SWITCHES: solo/mute/toggles/hex bypass/rocker/LED/A-B draw a different state per position",
          fmt("%.0f switch controls, %.0f stuck", switches, switchBad));
    check(badgeBad == 0, "BADGES: preset badges show the preset that is loaded", fmt("%.0f wrong", badgeBad));
    check(parityBad == 0, "PARITY: UI value == DSP (audio-thread) value at every sweep position", fmt("%.0f mismatches", parityBad));
    if (!firstProblem.empty()) std::printf("      first problem: %s\n", firstProblem.c_str());

    // Active-stem switching: the centre bay follows the selected strip.
    Rig r; r.feed(0);
    r.ctl.setStem(5, kMcraThreshold, 15.0f); r.ctl.setStem(5, kMcraBypass, 0.0f); r.ctl.setStem(0, kMcraThreshold, 0.0f);
    r.ctl.selectStem(5); r.run(2);
    const int kn = findSlot("mcra.threshold");
    std::vector<Instance> inst; Faceplate fp; fp.build(r.ctl.params(), r.ctl.meters(), r.ctl.advisor(), inst);
    const Instance* k = firstSprite(inst, kn);
    const double want = (toNormalized(kStemParams[kMcraThreshold], 15.0f) - 0.5) * 270.0;
    const std::string ro = viewForSlot(valueTextSlotFor(kMcraThreshold), r.ctl.params(), r.ctl.meters(), r.ctl.advisor()).text;
    check(k && std::fabs(k->angle * kDeg - want) < 0.05 && ro == "15.0 dB",
          "ACTIVE STRIP: clicking strip 06 makes the centre bay show strip 06's values", fmt("MCRA threshold knob %.1f deg (want %.1f)", k ? k->angle * kDeg : 0, want) + ", readout '" + ro + "'");
}

// ---------------------------------------------------------------------------
void meters() {
    // ---- strip level meters + master VU at known sine levels ----
    for (double db : {-40.0, -20.0, -6.0}) {
        Rig r; r.feed(0);
        r.tone(0, 1000.0, db, 1.0);
        const int lvl = findSlot("stem[0].level");
        const SlotView v = viewForSlot(lvl, r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        const double readDb = 20 * std::log10(v.value), wantFill = (db + 60.0) / 60.0;
        std::vector<Instance> inst; Faceplate fp; fp.build(r.ctl.params(), r.ctl.meters(), r.ctl.advisor(), inst);
        const Instance* g = segs(inst, lvl);
        check(std::fabs(readDb - db) < 0.3 && g && std::fabs(g->fill - wantFill) < 0.01,
              fmt("STRIP METER: %.0f dBFS sine reads %.0f dBFS", db, db), fmt("reads %.2f dBFS, %.0f%% lit (want %.0f%%)", readDb, g ? g->fill * 100 : -1, wantFill * 100));
        const double rmsDb = db - 3.0103;                    // sine RMS = peak - 3.01 dB
        const float vuL = r.ctl.meters().vuDb[0];
        const SlotView vu = viewForSlot(findSlot("master.vu_left"), r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        const double wantVuFill = (std::clamp(rmsDb + 18.0, -20.0, 3.0) + 20.0) / 23.0;
        check(std::fabs(vuL - rmsDb) < 0.3 && std::fabs(vu.fill - wantVuFill) < 0.01,
              fmt("VU METER: %.0f dBFS sine (RMS %.1f dBFS) - needle position", db, rmsDb),
              fmt("reads %.2f dBFS, needle at %.0f%% of scale (want %.0f%%)", vuL, vu.fill * 100, wantVuFill * 100));
    }
    // ---- limiter gain reduction: -6 dBFS sine, 12 dB drive, -1 dB ceiling -> ~7 dB GR ----
    {
        Rig r; r.feed(0);
        r.ctl.setStem(0, kLimBypass, 0); r.ctl.setStem(0, kLimThreshold, -12); r.ctl.setStem(0, kLimCeiling, -1);
        r.tone(0, 200.0, -6.0, 1.5);
        const SlotView v = viewForSlot(findSlot("limiter.gr"), r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        const double want = -(-6.0 + 12.0 - (-1.0));
        check(std::fabs(v.value - want) < 1.0 && std::fabs(v.fill - (-v.value / 24.0)) < 1e-4,
              "LIMITER GR METER: -6 dBFS + 12 dB drive into -1 dB ceiling shows ~7 dB", fmt("reads %.2f dB (want %.0f), %.0f%% lit", v.value, want, v.fill * 100));
    }
    // ---- de-esser gain reduction: 7.5 kHz at -14 dBFS, threshold -40, depth 10 -> 10 dB ----
    {
        Rig r; r.feed(0);
        r.ctl.setStem(0, kEssBypass, 0); r.ctl.setStem(0, kEssFreq, 5000); r.ctl.setStem(0, kEssThreshold, -40); r.ctl.setStem(0, kEssDepth, 10);
        r.tone(0, 7500.0, -14.0, 1.0);
        const SlotView v = viewForSlot(findSlot("deess.gr"), r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        check(std::fabs(v.value + 10.0) < 0.5, "DE-ESS GR METER: loud 7.5 kHz sibilance shows the full 10 dB depth", fmt("reads %.2f dB, %.0f%% lit", v.value, v.fill * 100));
    }
    // ---- MCRA gain reduction on steady noise (attenuation cap 8 dB) ----
    {
        Rig r; r.feed(0);
        r.ctl.setStem(0, kMcraBypass, 0); r.ctl.setStem(0, kMcraThreshold, 6); r.ctl.setStem(0, kMcraAtten, 8); r.ctl.setStem(0, kMcraRelease, 150);
        std::mt19937 g(4); std::normal_distribution<float> nd(0, 0.01f);
        double si = 0, so = 0, meter = 0; int nm = 0;
        const int blocks = static_cast<int>(3.0 * kSr / kB);
        for (int b = 0; b < blocks; ++b) {
            for (std::uint32_t i = 0; i < kB; ++i) { r.ch(0, 0)[i] = nd(g); r.ch(0, 1)[i] = nd(g); }
            r.run();
            if (b > blocks / 2) {
                for (std::uint32_t i = 0; i < kB; ++i) { si += static_cast<double>(r.ch(0, 0)[i]) * r.ch(0, 0)[i]; so += static_cast<double>(r.L[i]) * r.L[i]; }
                meter += viewForSlot(findSlot("mcra.gr"), r.ctl.params(), r.ctl.meters(), r.ctl.advisor()).value; ++nm;
            }
        }
        const double real = 10.0 * std::log10(so / si), shown = meter / nm;
        const SlotView v = viewForSlot(findSlot("mcra.gr"), r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        check(std::fabs(shown - real) < 0.5 && shown < -3.0 && shown >= -8.5,
              "MCRA GR METER: on steady hiss the meter shows the real level drop (8 dB cap)",
              fmt("meter %.2f dB vs measured output drop %.2f dB, %.0f%% lit", shown, real, v.fill * 100));
        r.ctl.setStem(0, kMcraBypass, 1); r.run(10);
        const SlotView off = viewForSlot(findSlot("mcra.gr"), r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        check(off.value == 0.0f && off.fill == 0.0f, "MCRA GR METER: drops to 0 when the engine is bypassed");
    }
    // ---- notch readout ----
    {
        Rig r; r.feed(0);
        r.ctl.setStem(0, kNotchBypass, 0); r.ctl.setStem(0, kNotchFreq, 250); r.ctl.setStem(0, kNotchCut, 12);
        r.tone(0, 250.0, -12.0, 0.3);
        const SlotView v = viewForSlot(findSlot("notch.readout"), r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        check(v.text == "250", "NOTCH READOUT: shows the notch frequency (250 Hz)", "'" + v.text + "'");
    }
    // ---- sensors: noise floor, phase, click ----
    {
        Rig r; r.feed(0);
        std::mt19937 g(8); std::normal_distribution<float> nd(0, 0.001f);   // -60 dBFS RMS
        for (int b = 0; b < static_cast<int>(3.0 * kSr / kB); ++b) { for (std::uint32_t i = 0; i < kB; ++i) { r.ch(0, 0)[i] = nd(g); r.ch(0, 1)[i] = nd(g); } r.run(); }
        const SlotView v = viewForSlot(findSlot("sensor.noise.meter"), r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        check(std::fabs(v.value + 60.0) < 1.5 && std::fabs(v.fill - (v.value + 96.0) / 96.0) < 1e-4,
              "NOISE FLOOR METER: -60 dBFS hiss reads -60 dBFS", fmt("reads %.2f dBFS, %.0f%% lit", v.value, v.fill * 100));
    }
    for (auto [rs, want, name] : {std::tuple{1.0f, 1.0, "in phase (mono)"}, std::tuple{-1.0f, -1.0, "polarity flipped"}}) {
        Rig r; r.feed(0);
        r.tone(0, 440.0, -12.0, 1.5, rs);
        const SlotView v = viewForSlot(findSlot("sensor.phase.meter"), r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        const double wantFill = (want + 1.0) / 2.0;
        check(std::fabs(v.value - want) < 0.02 && std::fabs(v.fill - wantFill) < 0.01,
              std::string("PHASE METER: ") + name + fmt(" -> marker at %.0f", want), fmt("reads %+.3f, marker at %.0f%% of the bar", v.value, v.fill * 100));
    }
    {
        Rig r; r.feed(0);
        std::mt19937 g(2); std::normal_distribution<float> nd(0, 0.002f);
        r.ctl.setGlobal(kSensClickSens, 60);
        const int blocks = static_cast<int>(4.0 * kSr / kB);
        for (int b = 0; b < blocks; ++b) {
            for (std::uint32_t i = 0; i < kB; ++i) { const float v = nd(g); r.ch(0, 0)[i] = v; r.ch(0, 1)[i] = v; }
            const std::uint64_t t0 = static_cast<std::uint64_t>(b) * kB;
            for (std::uint32_t i = 0; i < kB; ++i) if ((t0 + i) % 9600 == 4800) { r.ch(0, 0)[i] += 0.8f; r.ch(0, 1)[i] += 0.8f; }   // 5 clicks / s
            r.run();
        }
        const SlotView v = viewForSlot(findSlot("sensor.click.meter"), r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        check(v.value > 3.5 && v.value < 6.5, "CLICK METER: 5 clicks per second reads ~5 /s", fmt("reads %.2f /s, %.0f%% lit", v.value, v.fill * 100));
    }
    // ---- sensor light colours follow the threshold knob ----
    {
        Rig r; r.feed(0);
        std::mt19937 g(8); std::normal_distribution<float> nd(0, 0.001f);   // floor -60 dBFS
        auto hiss = [&](double sec) { for (int b = 0; b < static_cast<int>(sec * kSr / kB); ++b) { for (std::uint32_t i = 0; i < kB; ++i) { r.ch(0, 0)[i] = nd(g); r.ch(0, 1)[i] = nd(g); } r.run(); } };
        r.ctl.setGlobal(kSensNoiseThr, -40); hiss(3.0);
        const Light a = r.ctl.advisor().light(0, kSensNoise);
        r.ctl.setGlobal(kSensNoiseThr, -57); hiss(1.0);
        const Light b = r.ctl.advisor().light(0, kSensNoise);
        r.ctl.setGlobal(kSensNoiseThr, -75); hiss(1.5);
        const Light c = r.ctl.advisor().light(0, kSensNoise);
        auto nm = [](Light l) { return l == Light::Green ? "GREEN" : l == Light::Amber ? "AMBER" : l == Light::Red ? "RED" : "OFF"; };
        check(a == Light::Green && b == Light::Amber && c == Light::Red, "SENSOR LIGHTS: threshold above / near / below a -60 dB floor = green / amber / red",
              std::string(nm(a)) + " / " + nm(b) + " / " + nm(c));
    }
}

} // namespace

int main(int argc, char** argv) {
    std::string assets = HEM13_ASSET_DIR_DEFAULT, outDir;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--assets") assets = argv[++i];
        else if (std::string(argv[i]) == "--out") outDir = argv[++i];
    }
    sweepControls();
    meters();
    if (!outDir.empty()) {
        Image face; Atlas atlas; std::string err;
        if (!loadPng(assets + "/faceplate.png", face, true, false, &err) || !atlas.load(assets + "/parts_sheet.png", &err)) {
            std::printf("render skipped: %s\n", err.c_str());
        } else {
            const char* names[] = {"min", "mid", "max"};
            const double tones[] = {-40.0, -20.0, -6.0};
            for (int k = 0; k < 3; ++k) {
                Rig r;
                const double n = k * 0.5;
                for (int s = 0; s < kNumStems; ++s) {
                    r.feed(s);
                    for (int p : {static_cast<int>(kTrim), static_cast<int>(kDcCutoff), static_cast<int>(kHpHz), static_cast<int>(kLpHz),
                                  static_cast<int>(kMcraThreshold), static_cast<int>(kMcraAtten), static_cast<int>(kMcraRelease), static_cast<int>(kMcraSmoothing),
                                  static_cast<int>(kGateThreshold), static_cast<int>(kGateRange), static_cast<int>(kGateAttack), static_cast<int>(kGateRelease),
                                  static_cast<int>(kClickSens), static_cast<int>(kClickWidth), static_cast<int>(kClickReduction),
                                  static_cast<int>(kNotchFreq), static_cast<int>(kNotchQ), static_cast<int>(kNotchCut),
                                  static_cast<int>(kEssFreq), static_cast<int>(kEssThreshold), static_cast<int>(kEssDepth),
                                  static_cast<int>(kLimCeiling), static_cast<int>(kLimRelease), static_cast<int>(kLimThreshold)})
                        r.ctl.setStem(s, p, fromNormalized(kStemParams[p], n));
                    for (int p : {static_cast<int>(kDcBypass), static_cast<int>(kHpLpBypass), static_cast<int>(kMcraBypass), static_cast<int>(kGateBypass),
                                  static_cast<int>(kClickBypass), static_cast<int>(kNotchBypass), static_cast<int>(kEssBypass), static_cast<int>(kLimBypass)})
                        r.ctl.setStem(s, p, k == 0 ? 1.0f : 0.0f);
                    r.ctl.setStem(s, kDcOn, k == 0 ? 0.0f : 1.0f);
                    r.ctl.setStem(s, kSlope, k == 2 ? 1.0f : 0.0f);
                }
                for (int g : {static_cast<int>(kMasterOut), static_cast<int>(kSensNoiseThr), static_cast<int>(kSensEchoThr), static_cast<int>(kSensShimmerThr),
                              static_cast<int>(kSensPhaseThr), static_cast<int>(kSensClickSens)})
                    r.ctl.setGlobal(g, fromNormalized(kGlobalParams[g], n));
                if (k == 2) { r.ctl.setStem(1, kSolo, 1); r.ctl.setStem(2, kMute, 1); r.ctl.setGlobal(kAbCompare, 1); r.ctl.setGlobal(kDspOnly, 0); }
                // per-strip tone level: strip s gets tones[k] - 2*s dB so the meters form a visible slope
                const double base = tones[k];
                const int blocks = static_cast<int>(1.0 * kSr / kB);
                std::vector<double> ph(kNumStems, 0.0);
                for (int b = 0; b < blocks; ++b) {
                    for (int s = 0; s < kNumStems; ++s) {
                        const double a = std::pow(10.0, (base - 2.0 * s) / 20.0);
                        for (std::uint32_t i = 0; i < kB; ++i) { const float v = static_cast<float>(a * std::sin(ph[static_cast<std::size_t>(s)])); ph[static_cast<std::size_t>(s)] += 2 * std::numbers::pi * (220.0 * (1 + s)) / kSr; r.ch(s, 0)[i] = v; r.ch(s, 1)[i] = v; }
                    }
                    r.run();
                }
                renderTo(outDir + "/sweep_" + names[k] + ".png", face, atlas, r, 1920);
                renderTo(outDir + "/sweep_" + names[k] + "_full.png", face, atlas, r, 3840);
            }
        }
    }
    std::printf("%d passed, %d failed\n", gPass, gFail);
    return gFail;
}
