#include "hem13/Advisor.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace hem13 {

void Advisor::reset() noexcept {
    for (auto& a : st_) a.fill(State{});
    for (auto& a : light_) a.fill(Light::Off);
    std::snprintf(text_, sizeof(text_), "%s", kReady);
    trips_ = 0; focus_ = -1;
}

bool Advisor::sensorEngaged(int sensor, const RackParams& p) noexcept {
    const ParamDef& d = kGlobalParams[kSensors[sensor].thresholdParam];
    return p.global[kSensors[sensor].thresholdParam] != d.zeroV;   // zero baseline = disengaged
}

bool Advisor::beyond(int sensor, float v, float thr) noexcept {
    if (sensor == kSensClick) {                                    // dial is a sensitivity; trip on rate
        return v > 0.5f;
    }
    return kSensors[sensor].tripAbove ? v > thr : v < thr;
}

Light Advisor::classify(int sensor, float v, float thr, bool valid, bool engaged) noexcept {
    if (!valid || !engaged) return Light::Off;
    if (beyond(sensor, v, thr)) return Light::Red;
    const float band = kSensors[sensor].amberBand;
    const float t = sensor == kSensClick ? 0.5f : thr;
    const bool near = kSensors[sensor].tripAbove || sensor == kSensClick ? v > t - band : v < t + band;
    return near ? Light::Amber : Light::Green;
}

bool Advisor::update(const MeterSnapshot& m, const RackParams& p, double dt) noexcept {
    if (!(dt >= 0.0) || dt > 5.0) dt = 0.0;
    for (int s = 0; s < kNumStems; ++s) {
        const StemMeters& sm = m.stem[s];
        for (int k = 0; k < kNumSensors; ++k) {
            State& x = st_[s][k];
            const bool engaged = sensorEngaged(k, p);
            const float thr = p.global[kSensors[k].thresholdParam];
            const float v = sm.sensor[k];
            light_[s][k] = classify(k, v, thr, sm.sensorValid, engaged);
            if (x.cooldown > 0) x.cooldown = std::max(0.0, x.cooldown - dt);
            if (!engaged || !sm.sensorValid) {           // disengaged sensor clears immediately (no fault)
                x.tripped = false; x.over = x.under = x.held = 0;
                continue;
            }
            const bool isBeyond = beyond(k, v, thr);
            const float band = kSensors[k].amberBand;
            const bool inside = k == kSensClick ? v <= 0.1f : (kSensors[k].tripAbove ? v < thr - band : v > thr + band);
            if (!x.tripped) {
                x.over = isBeyond ? x.over + dt : 0.0;
                if (x.over >= kAttackHoldS && x.cooldown <= 0.0) { x.tripped = true; x.held = 0; x.under = 0; ++trips_; }
            } else {
                x.held += dt;
                x.under = inside ? x.under + dt : 0.0;
                if (x.held >= kMinHoldS && x.under >= kReleaseS) { x.tripped = false; x.over = 0; x.cooldown = kCooldownS; }
            }
        }
    }
    char before[sizeof(text_)];
    std::memcpy(before, text_, sizeof(text_));
    compose(p);
    return std::strcmp(before, text_) != 0;
}

void Advisor::compose(const RackParams& p) noexcept {
    // Focus: the active stem if it has a tripped flag, else the lowest-numbered tripped stem.
    const int active = p.activeStem();
    auto any = [&](int s) { for (int k = 0; k < kNumSensors; ++k) if (st_[s][k].tripped) return true; return false; };
    int f = any(active) ? active : -1;
    for (int s = 0; s < kNumStems && f < 0; ++s) if (any(s)) f = s;
    focus_ = f;
    if (f < 0) { std::snprintf(text_, sizeof(text_), "%s", kReady); return; }

    static constexpr const char* kWhat[kNumSensors] = {"NOISE FLOOR", "ECHO TAIL", "HIGH-BAND ARTIFACTS", "NEGATIVE PHASE", "CLICKS/SPIKES"};
    static constexpr const char* kMove[kNumSensors] = {
        "ENGAGE MCRA NOISE TRACKER (-8 dB)",
        "SET ECHO DECAY TO 350ms: GATE RELEASE 350ms, RANGE 6 dB",
        "APPLY LIGHT DE-ESS AT 6.5 kHz",
        "CHECK POLARITY / MONO-SUM THIS STEM",
        "ENABLE DE-CLICKER (0.5 ms WINDOW, LOW SENSITIVITY)"};
    char what[160] = {0}, move[260] = {0};
    std::size_t wl = 0, ml = 0;
    for (int k = 0; k < kNumSensors; ++k) {
        if (!st_[f][k].tripped) continue;
        wl += static_cast<std::size_t>(std::snprintf(what + wl, sizeof(what) - wl, "%s%s", wl ? " & " : "", kWhat[k]));
        ml += static_cast<std::size_t>(std::snprintf(move + ml, sizeof(move) - ml, "%s%s", ml ? " | " : "", kMove[k]));
        if (wl >= sizeof(what) - 1) wl = sizeof(what) - 1;
        if (ml >= sizeof(move) - 1) ml = sizeof(move) - 1;
    }
    std::snprintf(text_, sizeof(text_), "DETECTED: %s IN STEM %02d (%.*s). ADVICE: %s. BACK OFF IF SOUND TURNS HOLLOW OR WATERY.",
                  what, f + 1, static_cast<int>(kStemNames[f].size()), kStemNames[f].data(), move);
}

} // namespace hem13
