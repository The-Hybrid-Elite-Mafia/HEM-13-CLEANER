#include "hem13/ui/Faceplate.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

#include "hem13/Engines.hpp"
#include "stb_easy_font.h"

namespace hem13::ui {
namespace {

constexpr std::uint32_t withAlpha(std::uint32_t premul, int a) {   // scale a premultiplied colour's coverage
    const auto c = [&](int i) { return static_cast<std::uint32_t>(((premul >> (8 * i)) & 0xFF) * static_cast<std::uint32_t>(a) / 255u); };
    return c(0) | (c(1) << 8) | (c(2) << 16) | (c(3) << 24);
}

// stb_easy_font glyph quads -> Solid instances. Text is centred in (x,y,w,h).
// vertical = rotated 90 deg counter-clockwise (reads bottom-to-top).
void addText(std::vector<Instance>& out, const std::string& s, float x, float y, float w, float h, float px, std::uint32_t col,
             bool vertical = false, bool left = false) {
    if (s.empty()) return;
    static thread_local std::vector<char> vb(1 << 16);
    std::string tmp = s;
    unsigned char c[4] = {255, 255, 255, 255};
    const int quads = stb_easy_font_print(0, 0, tmp.data(), c, vb.data(), static_cast<int>(vb.size()));
    const float k = px / 7.0f;
    const float tw = static_cast<float>(stb_easy_font_width(tmp.data())) * k, th = 7.0f * k;
    for (int q = 0; q < quads; ++q) {
        const float* v0 = reinterpret_cast<const float*>(vb.data() + q * 64);
        const float* v2 = reinterpret_cast<const float*>(vb.data() + q * 64 + 32);
        const float u0 = v0[0] * k, t0 = v0[1] * k, u1 = v2[0] * k, t1 = v2[1] * k;
        Instance g; g.kind = InstKind::Solid; g.tint = col;
        if (!vertical) {
            const float ox = left ? x + 6.0f : x + (w - tw) * 0.5f, oy = y + (h - th) * 0.5f;
            g.x = ox + u0; g.y = oy + t0; g.w = u1 - u0; g.h = t1 - t0;
        } else {
            const float cx = x + w * 0.5f, cy = y + h * 0.5f;
            // text (u right, t down) -> screen: x = cx + (t - th/2), y = cy + (tw/2 - u)
            g.x = cx + (t0 - th * 0.5f); g.w = t1 - t0;
            g.y = cy + (tw * 0.5f - u1); g.h = u1 - u0;
        }
        out.push_back(g);
    }
}

void addSprite(std::vector<Instance>& out, int slot, int sprite, float x, float y, float w, float h, float angle = 0,
               std::uint32_t tint = 0xFFFFFFFFu, bool flip = false, float pivX = 0.5f, float pivY = 0.5f) {
    Instance i; i.kind = InstKind::Sprite; i.sprite = sprite; i.x = x; i.y = y; i.w = w; i.h = h; i.angle = angle; i.tint = tint;
    i.flipY = flip; i.pivotX = pivX; i.pivotY = pivY; i.slot = slot;
    out.push_back(i);
}
void addSolid(std::vector<Instance>& out, float x, float y, float w, float h, std::uint32_t col) {
    Instance i; i.kind = InstKind::Solid; i.x = x; i.y = y; i.w = w; i.h = h; i.tint = col; out.push_back(i);
}

bool engineBypassedForParam(int param, const RackParams& p, int stem) {
    auto by = [&](int b) { return p.stem[stem][b] > 0.5f; };
    if (param >= kMcraThreshold && param <= kMcraSmoothing) return by(kMcraBypass);
    if (param >= kGateThreshold && param <= kGateRelease) return by(kGateBypass);
    if (param >= kClickSens && param <= kClickReduction) return by(kClickBypass);
    if (param >= kNotchFreq && param <= kNotchCut) return by(kNotchBypass);
    if (param >= kEssFreq && param <= kEssDepth) return by(kEssBypass);
    if (param >= kLimCeiling && param <= kLimRelease + 1) return by(kLimBypass);
    return false;
}

} // namespace

std::string formatValue(const ParamDef& d, float v) {
    char b[48];
    const std::string_view u = d.unit;
    if (u == "Hz") {
        if (v >= 1000.0f) std::snprintf(b, sizeof b, "%.0f Hz", v);
        else std::snprintf(b, sizeof b, "%.0f Hz", v);
    } else if (u == "dB") std::snprintf(b, sizeof b, "%.1f dB", static_cast<double>(v == 0.0f ? 0.0f : v));
    else if (u == "ms") std::snprintf(b, sizeof b, v < 10.0f ? "%.1f ms" : "%.0f ms", static_cast<double>(v));
    else if (u == "%") std::snprintf(b, sizeof b, "%.0f %%", static_cast<double>(v));
    else std::snprintf(b, sizeof b, "%.2f", static_cast<double>(v));
    return b;
}

bool slotParam(int slot, const RackParams& p, SlotParam& out) {
    if (slot < 0 || slot >= kNumSlots) return false;
    const Slot& s = kSlots[slot];
    switch (s.bind) {
    case Bind::StemParam: if (s.param < 0) return false; out = {false, s.stem, s.param}; return true;
    case Bind::ActiveStemParam: out = {false, p.activeStem(), s.param}; return true;
    case Bind::GlobalParam: out = {true, -1, s.param}; return true;
    default: return false;
    }
}

SlotView viewForSlot(int idx, const RackParams& p, const MeterSnapshot& m, const Advisor& adv) {
    SlotView v; v.slot = idx;
    const Slot& s = kSlots[idx];
    const int a = p.activeStem();
    SlotParam sp{};
    if (slotParam(idx, p, sp)) {
        const ParamDef& d = sp.global ? kGlobalParams[sp.param] : kStemParams[sp.param];
        v.value = sp.global ? p.global[sp.param] : p.stem[sp.stem][sp.param];
        v.on = v.value > 0.5f;
        if (s.kind == SlotKind::Knob) v.angle = knobAngleRad(d, v.value);
        if (s.kind == SlotKind::ValueText) v.text = engineBypassedForParam(sp.param, p, sp.stem) ? "--" : formatValue(d, v.value);
        if (s.kind == SlotKind::Badge) {
            const int pr = static_cast<int>(p.stem[sp.stem][kPreset]), md = static_cast<int>(p.stem[sp.stem][kPresetMode]);
            v.text = pr == 0 || md == kModeOff ? std::string("--") : std::string(kPresetNames[pr]) + (md == kModeHeavy ? " H" : "");
        }
        return v;
    }
    if (s.kind == SlotKind::NameSelect) { v.text = std::string(kStemNames[s.stem]); v.on = s.stem == a; return v; }
    switch (s.param) {
    case kMeterStemLevel: {
        const float pk = m.stem[s.stem].peak;
        v.value = pk; v.fill = pk > 0.0f ? std::clamp((gainToDb(pk) + 60.0f) / 60.0f, 0.0f, 1.0f) : 0.0f; break;
    }
    case kMeterMcraGr: v.value = m.stem[a].mcraGrDb; v.fill = std::clamp(-v.value / 24.0f, 0.0f, 1.0f); break;
    case kMeterEssGr:  v.value = m.stem[a].essGrDb;  v.fill = std::clamp(-v.value / 24.0f, 0.0f, 1.0f); break;
    case kMeterLimGr:  v.value = m.stem[a].limGrDb;  v.fill = std::clamp(-v.value / 24.0f, 0.0f, 1.0f); break;
    case kMeterNotchHz: {
        v.value = m.stem[a].notchHz;
        char b[16]; std::snprintf(b, sizeof b, "%.0f", static_cast<double>(v.value));
        v.text = v.value > 0.0f ? b : "--"; break;
    }
    case kMeterSensor0: case kMeterSensor1: case kMeterSensor2: case kMeterSensor3: case kMeterSensor4: {
        const int k = s.param - kMeterSensor0;
        const SensorDef& sd = kSensors[k];
        v.value = m.stem[a].sensorValid ? m.stem[a].sensor[k] : 0.0f;
        v.fill = m.stem[a].sensorValid ? std::clamp((v.value - sd.meterMin) / (sd.meterMax - sd.meterMin), 0.0f, 1.0f) : 0.0f;
        if (k == kSensPhase && !m.stem[a].sensorValid) v.fill = 0.5f;   // centred at 0 correlation
        break;
    }
    case kMeterVuL: case kMeterVuR: {
        const float db = m.vuDb[s.param - kMeterVuL];
        v.value = db;
        const float vu = std::clamp(db + 18.0f, -20.0f, 3.0f);   // 0 VU = -18 dBFS
        v.fill = (vu + 20.0f) / 23.0f;
        break;
    }
    case kMeterAdvisor: v.text = adv.text(); break;
    default: break;
    }
    return v;
}

void Faceplate::build(const RackParams& p, const MeterSnapshot& m, const Advisor& adv, std::vector<Instance>& out) const {
    out.clear();
    const int a = p.activeStem();
    for (int i = 0; i < kNumSlots; ++i) {
        const Slot& s = kSlots[i];
        const SlotView v = viewForSlot(i, p, m, adv);
        const float x = static_cast<float>(s.x), y = static_cast<float>(s.y), w = static_cast<float>(s.w), h = static_cast<float>(s.h);
        switch (s.kind) {
        case SlotKind::Knob: {
            const float e = s.sprite == kSprKnobLarge ? 0.06f : 0.12f;
            addSprite(out, i, s.sprite, x - w * e, y - h * e, w * (1 + 2 * e), h * (1 + 2 * e), v.angle);
            break;
        }
        case SlotKind::Toggle:
            addSprite(out, i, s.sprite, x, y, w, h, 0, 0xFFFFFFFFu, !v.on);
            if (v.on) addSolid(out, x + w * 0.38f, y - 10, w * 0.24f, 8, kAmber);
            break;
        case SlotKind::HexBypass: {
            addSprite(out, i, s.sprite, x, y, w, h);
            const bool engineActive = !v.on;   // bypass param ON = engaged = engine out
            addSolid(out, x + w * 0.5f - 5, y - 12, 10, 8, engineActive ? kCyan : kUnlit);
            break;
        }
        case SlotKind::Solo: case SlotKind::Mute:
            addSprite(out, i, s.sprite, x - 2, y - 2, w + 4, h + 4);
            if (v.on) addSolid(out, x + 3, y + 3, w - 6, h - 6, withAlpha(s.kind == SlotKind::Solo ? kAmber : kRed, 140));
            break;
        case SlotKind::NameSelect:
            addSprite(out, i, s.sprite, x, y, w, h);
            addText(out, v.text, x, y, w, h, 20.0f, v.on ? kCyan : rgba(0xB8, 0xC4, 0xD0, 255), true);
            if (v.on) {
                addSolid(out, x - 3, y - 3, w + 6, 3, kCyan); addSolid(out, x - 3, y + h, w + 6, 3, kCyan);
                addSolid(out, x - 3, y, 3, h, kCyan); addSolid(out, x + w, y, 3, h, kCyan);
            }
            break;
        case SlotKind::Badge:
            addSprite(out, i, s.sprite, x, y, w, h);
            addText(out, v.text, x, y, w, h, 18.0f, v.text == "--" ? rgba(0x70, 0x78, 0x84, 255) : kAmber, true);
            break;
        case SlotKind::LedMeterV: {
            addSprite(out, i, s.sprite, x - 4, y - 4, w + 8, h + 8);
            Instance g; g.kind = InstKind::Segments; g.x = x + 6; g.y = y + 8; g.w = w - 12; g.h = h - 16; g.vertical = true;
            g.segments = 14; g.fill = v.fill; g.colLow = kCyan; g.midAt = 0.75f; g.highAt = 0.93f; g.slot = i;
            out.push_back(g);
            break;
        }
        case SlotKind::LedMeterH: case SlotKind::GrMeter: {
            addSprite(out, i, s.sprite, x, y, w, h);
            Instance g; g.kind = InstKind::Segments; g.x = x + w * 0.06f; g.y = y + h * 0.28f; g.w = w * 0.88f; g.h = h * 0.44f;
            g.segments = s.kind == SlotKind::GrMeter ? 8 : 12; g.fill = v.fill; g.slot = i;
            if (s.kind == SlotKind::GrMeter) { g.colLow = g.colMid = g.colHigh = kAmber; }
            else {
                const int k = s.param - kMeterSensor0;
                const Light l = adv.light(a, k);
                const std::uint32_t c = l == Light::Red ? kRed : l == Light::Amber ? kAmber : l == Light::Green ? kGreen : kCyan;
                g.colLow = g.colMid = g.colHigh = c;
            }
            out.push_back(g);
            break;
        }
        case SlotKind::Correlation: {
            addSprite(out, i, s.sprite, x, y, w, h);
            const float mx = x + w * 0.06f + (w * 0.88f) * v.fill;
            addSolid(out, mx - 3, y + h * 0.18f, 6, h * 0.64f, m.stem[a].sensorValid ? kCyan : kUnlit);
            break;
        }
        case SlotKind::Readout:
            addSprite(out, i, s.sprite, x, y, w, h);
            addText(out, v.text, x, y, w, h, 22.0f, kCyan);
            break;
        case SlotKind::ValueText:
            addText(out, v.text, x, y, w, h, 16.0f, v.text == "--" ? rgba(0x60, 0x68, 0x74, 255) : kAmber);
            break;
        case SlotKind::Vu: {
            addSprite(out, i, s.sprite, x, y, w, h);
            const float deflect = (v.fill - 0.5f) * 1.6f;          // +-46 deg
            const float len = h * 0.62f;
            addSprite(out, i, kSprNeedle, x + w * 0.5f - len, y + h * 0.80f - 3, len, 6, std::numbers::pi_v<float> * 0.5f + deflect,
                      0xFFFFFFFFu, false, 1.0f, 0.5f);
            addSprite(out, i, kSprPivot, x + w * 0.5f - 7, y + h * 0.80f - 7, 14, 14);
            break;
        }
        case SlotKind::Rocker:
            addSprite(out, i, s.sprite, x, y, w, h, 0, v.on ? withAlpha(0xFFFFFFFFu, 255) : 0xFFFFFFFFu, v.on);
            if (v.on) addSolid(out, x + 4, y - 12, w - 8, 8, kAmber);
            break;
        case SlotKind::Led:
            addSprite(out, i, s.sprite, x, y, w, h, 0, v.on ? 0xFFFFFFFFu : rgba(0x90, 0x90, 0x90, 255));
            if (v.on) addSolid(out, x + w * 0.3f, y + h * 0.3f, w * 0.4f, h * 0.4f, withAlpha(kCyan, 170));
            break;
        case SlotKind::AbButton:
            addSprite(out, i, s.sprite, x, y, w, h);
            if (v.on) addSolid(out, x + 5, y + 5, w - 10, h - 10, withAlpha(kAmber, 150));
            addText(out, v.on ? "B" : "A", x, y, w, h, 16.0f, v.on ? kWhite : rgba(0x20, 0x24, 0x2A, 255));
            break;
        case SlotKind::Advisor: {
            addSprite(out, i, s.sprite, x, y, w, h);
            // word-wrap the advisor text buffer into the box
            const float px = 14.0f, k = px / 7.0f;
            const int maxChars = static_cast<int>((w - 24.0f) / (6.0f * k));
            std::vector<std::string> lines;
            std::string line, word;
            const std::string txt = v.text + " ";
            for (char c : txt) {
                if (c == ' ') {
                    if (static_cast<int>(line.size() + word.size() + 1) > maxChars && !line.empty()) { lines.push_back(line); line.clear(); }
                    line += (line.empty() ? "" : " ") + word; word.clear();
                } else word += c;
            }
            if (!line.empty()) lines.push_back(line);
            const float lh = px * 1.4f;
            float ly = y + 8;
            for (std::size_t li = 0; li < lines.size() && li < 5; ++li, ly += lh) addText(out, lines[li], x + 6, ly, w - 12, lh, px, kCyan, false, true);
            addText(out, Advisor::kHonesty, x + 6, y + h - 22, w - 12, 16, 9.0f, rgba(0x6F, 0x9F, 0xA8, 255), false, true);
            break;
        }
        }
    }
}

void Faceplate::render(SoftRaster& r, const Atlas& a, const RackParams& p, const MeterSnapshot& m, const Advisor& adv) {
    build(p, m, adv, inst_);
    r.beginFrame();
    for (const auto& i : inst_) r.draw(a, i);
}

int hitTest(float fx, float fy) {
    int hit = -1;
    for (int i = 0; i < kNumSlots; ++i) {
        const Slot& s = kSlots[i];
        const float x = static_cast<float>(s.x), y = static_cast<float>(s.y), w = static_cast<float>(s.w), h = static_cast<float>(s.h);
        bool in;
        if (s.kind == SlotKind::Knob || s.kind == SlotKind::HexBypass || s.kind == SlotKind::Led) {
            const float cx = x + w * 0.5f, cy = y + h * 0.5f, r = std::min(w, h) * 0.5f;
            in = (fx - cx) * (fx - cx) + (fy - cy) * (fy - cy) <= r * r;
        } else in = fx >= x && fx < x + w && fy >= y && fy < y + h;
        if (in) hit = i;
    }
    return hit;
}

bool Interactor::editSlot(int slot, float delta, bool absolute, float absNorm) {
    SlotParam sp{};
    const RackParams& p = ctl_.params();
    if (!slotParam(slot, p, sp)) return false;
    const ParamDef& d = sp.global ? kGlobalParams[sp.param] : kStemParams[sp.param];
    const float cur = sp.global ? p.global[sp.param] : p.stem[sp.stem][sp.param];
    const float n = absolute ? absNorm : std::clamp(toNormalized(d, cur) + delta, 0.0f, 1.0f);
    const float v = fromNormalized(d, n);
    if (sp.global) ctl_.setGlobal(sp.param, v); else ctl_.setStem(sp.stem, sp.param, v);
    return true;
}

void Interactor::mouseDown(float fx, float fy, Modifiers mod) {
    const int i = hitTest(fx, fy);
    if (i < 0) return;
    const Slot& s = kSlots[i];
    const RackParams& p = ctl_.params();
    SlotParam sp{};
    switch (s.kind) {
    case SlotKind::Knob:
        if (mod.dbl || mod.right) {                  // restore zero/neutral
            if (slotParam(i, p, sp)) {
                const ParamDef& d = sp.global ? kGlobalParams[sp.param] : kStemParams[sp.param];
                if (sp.global) ctl_.setGlobal(sp.param, d.zeroV); else ctl_.setStem(sp.stem, sp.param, d.zeroV);
            }
            return;
        }
        drag_ = i; lastY_ = fy; return;
    case SlotKind::NameSelect: ctl_.selectStem(s.stem); return;
    case SlotKind::Badge: {
        const int cur = static_cast<int>(p.stem[s.stem][kPreset]);
        if (mod.right) ctl_.applyPreset(s.stem, 0, kModeOff);
        else { const int nx = (cur + 1) % 4; ctl_.applyPreset(s.stem, nx, nx == 0 ? kModeOff : (mod.shift ? kModeHeavy : kModeSafe)); }
        return;
    }
    case SlotKind::Toggle: case SlotKind::HexBypass: case SlotKind::Solo: case SlotKind::Mute:
    case SlotKind::Rocker: case SlotKind::Led: case SlotKind::AbButton:
        if (slotParam(i, p, sp)) {
            const float cur = sp.global ? p.global[sp.param] : p.stem[sp.stem][sp.param];
            if (sp.global) ctl_.setGlobal(sp.param, cur > 0.5f ? 0.0f : 1.0f); else ctl_.setStem(sp.stem, sp.param, cur > 0.5f ? 0.0f : 1.0f);
        }
        return;
    default: return;
    }
}

void Interactor::mouseDrag(float, float fy, Modifiers mod) {
    if (drag_ < 0) return;
    const float dy = lastY_ - fy;
    lastY_ = fy;
    editSlot(drag_, dy / (mod.shift ? 3000.0f : 600.0f), false, 0);
}
void Interactor::mouseUp() { drag_ = -1; }
void Interactor::wheel(float fx, float fy, float notches, Modifiers mod) {
    const int i = hitTest(fx, fy);
    if (i >= 0 && kSlots[i].kind == SlotKind::Knob) editSlot(i, notches * (mod.shift ? 0.004f : 0.02f), false, 0);
}

} // namespace hem13::ui
