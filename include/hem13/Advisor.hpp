// =============================================================================
//  HEM-13-CLEANER — Advisor.hpp
//  Plain-English Action Advisor. Runs on the UI/control thread (never audio).
//
//  Hysteresis per (stem, sensor):
//    * TRIP   only after the value stays beyond threshold for kAttackHoldS
//    * HOLD   a tripped flag stays up at least kMinHoldS
//    * CLEAR  only after the value stays inside (threshold - amberBand) for kReleaseS
//    * COOLDOWN after clearing, the same flag cannot re-trip for kCooldownS
//  so single transients never strobe the advisor. Traffic lights
//  (Green / Amber / Red) are derived from the same thresholds + amber band.
// =============================================================================
#pragma once
#include "hem13/Params.hpp"
#include "hem13/RackStateBridge.hpp"
#include <array>
#include <cstdint>

namespace hem13 {

enum class Light : std::uint8_t { Off, Green, Amber, Red };

class Advisor {
public:
    static constexpr double kAttackHoldS = 0.30, kMinHoldS = 2.0, kReleaseS = 1.0, kCooldownS = 3.0;
    static constexpr const char* kReady = "READY / ZEROED (NO FAULT)";
    static constexpr const char* kHonesty =
        "METERS FLAG STATISTICAL ANOMALIES ONLY. THEY CANNOT GUARANTEE 100% REMOVAL OF BAKED-IN STEM BLEED OR SHIMMER.";

    void reset() noexcept;
    // dt = seconds since the previous update. Returns true when the message text changed.
    bool update(const MeterSnapshot& m, const RackParams& p, double dt) noexcept;

    const char* text() const noexcept { return text_; }
    Light light(int stem, int sensor) const noexcept { return light_[stem][sensor]; }
    bool tripped(int stem, int sensor) const noexcept { return st_[stem][sensor].tripped; }
    int tripCount() const noexcept { return trips_; }       // total trip events since reset
    int focusStem() const noexcept { return focus_; }

    // Pure helpers (also used by the renderer).
    static bool beyond(int sensor, float value, float threshold) noexcept;
    static Light classify(int sensor, float value, float threshold, bool valid, bool engaged) noexcept;
    static bool sensorEngaged(int sensor, const RackParams& p) noexcept;

private:
    struct State { bool tripped = false; double over = 0, under = 0, held = 0, cooldown = 0; };
    void compose(const RackParams& p) noexcept;
    std::array<std::array<State, kNumSensors>, kNumStems> st_{};
    std::array<std::array<Light, kNumSensors>, kNumStems> light_{};
    char text_[400] = "READY / ZEROED (NO FAULT)";
    int trips_ = 0, focus_ = -1;
};

} // namespace hem13
