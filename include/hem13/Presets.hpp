// =============================================================================
//  HEM-13-CLEANER — Presets.hpp
//  Role-based "set files" (human-readable INI): presets/*.preset.
//  Modes: Off, Safe Preset, Heavy Cleanup (Manual).
//
//  The shipped files are embedded at build time (CMake generates
//  hem13_presets_embedded.hpp from presets/*.preset — one source, no copy), and
//  parsed ONCE on a non-real-time thread into PresetBank templates. Applying a
//  preset to a stem is then a plain array copy + clamps, which is real-time safe
//  (used by host automation of the Preset / Preset Mode parameters).
// =============================================================================
#pragma once
#include "hem13/Params.hpp"
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace hem13 {

enum PresetMode : int { kModeOff = 0, kModeSafe = 1, kModeHeavy = 2 };

struct PresetReport {
    int applied = 0;        // keys accepted
    int clamped = 0;        // values clamped to manifest / role / mode caps
    int unknownKeys = 0;
    int badValues = 0;      // NaN / unparsable
    std::vector<std::string> messages;   // non-RT diagnostics
    bool ok() const noexcept { return badValues == 0 && unknownKeys == 0; }
};

using StemTemplate = std::array<float, kNumStemParams>;

// Safe-mode caps (prompt "Set Files" starter thresholds):
inline constexpr float kSafeMaxMcraAttenDb = 12.0f;   // conservative -8..-12 dB max reduction
inline constexpr float kSafeMaxEssDepthDb = 8.0f;
inline constexpr float kSafeMaxGateRangeDb = 12.0f;
inline constexpr float kClickWidthMinMs = 0.1f, kClickWidthMaxMs = 2.0f;

class PresetBank {
public:
    // Non-RT. Parses the embedded set files. Returns false on any parse problem.
    bool loadEmbedded(PresetReport* report = nullptr);
    // Non-RT. Parse one set file's text into Safe/Heavy templates.
    static bool parse(std::string_view text, StemTemplate& safe, StemTemplate& heavy, std::string* name, PresetReport& rep);
    // RT-safe: write template[preset][mode] into a stem's cleanup params, apply
    // role clamps (per stem) and Safe-mode caps. Solo/Mute/Trim are untouched.
    int apply(RackParams& p, int stem, int preset, int mode) const noexcept;
    bool loaded() const noexcept { return loaded_; }
    const StemTemplate& tmpl(int preset, int mode) const noexcept { return t_[preset][mode]; }
private:
    std::array<std::array<StemTemplate, 3>, 4> t_{};
    bool loaded_ = false;
};

// The neutral (Off) cleanup template = manifest zero values.
StemTemplate zeroTemplate() noexcept;
// Clamp a stem's values to its role + mode caps. RT-safe. Returns # clamped.
int applyRoleClamps(RackParams& p, int stem, int mode) noexcept;

const PresetBank& defaultPresetBank();   // first call parses (non-RT); call during prepare()

} // namespace hem13
