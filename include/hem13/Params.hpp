// =============================================================================
//  HEM-13-CLEANER — Params.hpp
//  RackParams: one complete, trivially-copyable parameter snapshot.
//  Normalised <-> plain mapping, clamping and the zero/neutral baseline are all
//  derived from Manifest.hpp.
// =============================================================================
#pragma once
#include "hem13/Manifest.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <type_traits>

namespace hem13 {

inline float clampToDef(const ParamDef& d, float v) noexcept {
    if (!std::isfinite(v)) return d.zeroV;                       // NaN/Inf -> safe baseline
    v = std::clamp(v, d.minV, d.maxV);
    if (d.scale == Scale::Bool) v = v >= 0.5f ? 1.0f : 0.0f;
    else if (d.scale == Scale::Enum) v = std::round(v);
    return v;
}

inline float toNormalized(const ParamDef& d, float plain) noexcept {
    plain = clampToDef(d, plain);
    switch (d.scale) {
    case Scale::Log:  return static_cast<float>(std::log(plain / d.minV) / std::log(d.maxV / d.minV));
    default:          return (plain - d.minV) / (d.maxV - d.minV);
    }
}

inline float fromNormalized(const ParamDef& d, double norm) noexcept {
    if (!std::isfinite(norm)) return d.zeroV;
    const double n = std::clamp(norm, 0.0, 1.0);
    double v = 0;
    switch (d.scale) {
    case Scale::Log:  v = d.minV * std::pow(static_cast<double>(d.maxV) / d.minV, n); break;
    case Scale::Bool: v = n >= 0.5 ? 1.0 : 0.0; break;
    case Scale::Enum: v = d.minV + std::round(n * d.steps); break;
    default:          v = d.minV + n * (d.maxV - d.minV); break;
    }
    return clampToDef(d, static_cast<float>(v));
}

// Knob sprite rotation for a plain value: -135 deg (min) .. +135 deg (max).
inline float knobAngleRad(const ParamDef& d, float plain) noexcept {
    constexpr float kSweep = 2.35619449f; // 135 deg
    return -kSweep + 2.0f * kSweep * toNormalized(d, plain);
}

struct alignas(64) RackParams {
    std::array<std::array<float, kNumStemParams>, kNumStems> stem{};
    std::array<float, kNumGlobalParams> global{};
    std::uint32_t resetEpoch = 0;   // bumped by resetAllToZero()
    std::uint32_t revision = 0;     // bumped by every publish

    static RackParams zero(std::uint32_t epoch = 0) noexcept {
        RackParams p{};
        for (auto& s : p.stem)
            for (int i = 0; i < kNumStemParams; ++i) s[i] = kStemParams[i].zeroV;
        for (int i = 0; i < kNumGlobalParams; ++i) p.global[i] = kGlobalParams[i].zeroV;
        p.resetEpoch = epoch;
        return p;
    }
    float get(int stemIdx, int param) const noexcept { return stem[stemIdx][param]; }
    void set(int stemIdx, int param, float v) noexcept {
        if (stemIdx < 0 || stemIdx >= kNumStems || param < 0 || param >= kNumStemParams) return;
        stem[stemIdx][param] = clampToDef(kStemParams[param], v);
    }
    float getG(int param) const noexcept { return global[param]; }
    void setG(int param, float v) noexcept {
        if (param < 0 || param >= kNumGlobalParams) return;
        global[param] = clampToDef(kGlobalParams[param], v);
    }
    int activeStem() const noexcept { return std::clamp(static_cast<int>(global[kActiveStem]), 0, kNumStems - 1); }
    // Re-clamp every value (sanitises a snapshot from an untrusted source: state blob, set file).
    int sanitize() noexcept {
        int fixed = 0;
        for (auto& s : stem)
            for (int i = 0; i < kNumStemParams; ++i) { const float c = clampToDef(kStemParams[i], s[i]); if (c != s[i] && !(std::isnan(c) && std::isnan(s[i]))) ++fixed; s[i] = c; }
        for (int i = 0; i < kNumGlobalParams; ++i) { const float c = clampToDef(kGlobalParams[i], global[i]); if (c != global[i]) ++fixed; global[i] = c; }
        return fixed;
    }
};
static_assert(std::is_trivially_copyable_v<RackParams>);

// ---- VST3 / host parameter ids (stable, documented in the manifest) --------
inline constexpr std::uint32_t kGlobalIdBase = 1;      // 1..11
inline constexpr std::uint32_t kStemIdBase = 100;      // 100 + stem*64 + param
inline constexpr std::uint32_t kStemIdStride = 64;
inline constexpr std::uint32_t globalParamId(int g) noexcept { return kGlobalIdBase + static_cast<std::uint32_t>(g); }
inline constexpr std::uint32_t stemParamId(int s, int p) noexcept { return kStemIdBase + static_cast<std::uint32_t>(s) * kStemIdStride + static_cast<std::uint32_t>(p); }
struct DecodedId { bool valid; bool global; int stem; int param; };
inline constexpr DecodedId decodeParamId(std::uint32_t id) noexcept {
    if (id >= kGlobalIdBase && id < kGlobalIdBase + kNumGlobalParams) return {true, true, -1, static_cast<int>(id - kGlobalIdBase)};
    if (id >= kStemIdBase) {
        const std::uint32_t r = id - kStemIdBase;
        const int s = static_cast<int>(r / kStemIdStride), p = static_cast<int>(r % kStemIdStride);
        if (s < kNumStems && p < kNumStemParams) return {true, false, s, p};
    }
    return {false, false, -1, -1};
}
static_assert(kNumStemParams <= static_cast<int>(kStemIdStride));

} // namespace hem13
