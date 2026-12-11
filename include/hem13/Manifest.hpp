// =============================================================================
//  HEM-13-CLEANER — Manifest.hpp
//  SINGLE SOURCE OF TRUTH for every parameter, clamp, slew rate, zero/neutral
//  value, sprite crop and faceplate slot rectangle.
//
//  Everything else is derived from these tables:
//    * the DSP engine reads min/max/zero/slew from kStemParams / kGlobalParams
//    * the VST3 controller registers its parameters from the same tables
//    * the faceplate renderer + hit-tester read slot rectangles from kSlots
//    * hem_13_cleaner_manifest.json is EMITTED from these tables
//      (`hem13_cli emit-manifest`), and a CTest gate fails if the committed
//      JSON drifts from this header.
//
//  Slot rectangles are in faceplate pixels of assets/faceplate.png
//  (3840 x 2160, the user's empty cut-out panel IMG_356666). They were
//  measured from that image (dark-aperture segmentation + Hough circles, see
//  tools/measure_faceplate.py) and are exported normalised (0..1).
// =============================================================================
#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace hem13 {

inline constexpr int kNumStems = 13;
inline constexpr int kFaceW = 3840;
inline constexpr int kFaceH = 2160;
inline constexpr int kSheetW = 1672;
inline constexpr int kSheetH = 941;

enum class Scale : std::uint8_t { Linear, Log, Bool, Enum };

// How the zero/neutral baseline was chosen (reported in the manifest).
enum class ZeroRule : std::uint8_t {
    Unity,        // gain-type: 0 dB / 12 o'clock
    Off,          // switches: OFF
    Engaged,      // module bypass switches: ENGAGED (signal passes untouched)
    MinNeutral,   // knob at minimum is the neutral/no-effect position
    MaxOpen,      // knob at maximum is the open/disengaged position (LPF, ceilings, thresholds)
    Full          // wet/dry: 100 % wet of an all-bypassed chain == dry pass
};

struct ParamDef {
    std::string_view key;     // e.g. "mcra.threshold"
    std::string_view label;   // short host/UI name
    std::string_view unit;
    float minV, maxV, zeroV;
    Scale scale;
    int steps;                // 0 = continuous; else number of discrete steps (count-1)
    float slewMs;             // per-sample slew time constant (0 = switch, crossfaded by engine)
    ZeroRule rule;
    std::string_view engine;  // "stem", "dc", "hplp", "mcra", ... "master", "sensor"
};

// ----------------------------------------------------------------------------
// Per-stem parameters: stem[0..12].<key>
// ----------------------------------------------------------------------------
enum StemParam : int {
    kSolo, kMute, kTrim, kPreset, kPresetMode,
    kDcOn, kDcCutoff, kDcBypass,
    kHpHz, kLpHz, kSlope, kHpLpBypass,
    kMcraThreshold, kMcraAtten, kMcraRelease, kMcraSmoothing, kMcraBypass,
    kGateThreshold, kGateRange, kGateAttack, kGateRelease, kGateBypass,
    kClickSens, kClickWidth, kClickReduction, kClickBypass,
    kNotchFreq, kNotchQ, kNotchCut, kNotchBypass,
    kEssFreq, kEssThreshold, kEssDepth, kEssBypass,
    kLimCeiling, kLimRelease, kLimThreshold, kLimBypass,
    kNumStemParams
};

inline constexpr std::array<ParamDef, kNumStemParams> kStemParams{{
    {"solo",              "Solo",          "",   0, 1, 0,        Scale::Bool, 1, 0,   ZeroRule::Off,        "stem"},
    {"mute",              "Mute",          "",   0, 1, 0,        Scale::Bool, 1, 0,   ZeroRule::Off,        "stem"},
    {"trim",              "Trim",          "dB", -18, 18, 0,     Scale::Linear, 0, 20, ZeroRule::Unity,     "stem"},
    {"preset",            "Preset",        "",   0, 3, 0,        Scale::Enum, 3, 0,   ZeroRule::Off,        "stem"},
    {"preset_mode",       "Preset Mode",   "",   0, 2, 0,        Scale::Enum, 2, 0,   ZeroRule::Off,        "stem"},
    {"dc.on",             "DC On/Off",     "",   0, 1, 0,        Scale::Bool, 1, 0,   ZeroRule::Off,        "dc"},
    {"dc.cutoff",         "DC Cutoff",     "Hz", 1, 40, 1,       Scale::Log, 0, 30,   ZeroRule::MinNeutral, "dc"},
    {"dc.bypass",         "DC Bypass",     "",   0, 1, 1,        Scale::Bool, 1, 0,   ZeroRule::Engaged,    "dc"},
    {"hplp.hp_hz",        "High-Pass",     "Hz", 20, 500, 20,    Scale::Log, 0, 30,   ZeroRule::MinNeutral, "hplp"},
    {"hplp.lp_hz",        "Low-Pass",      "Hz", 1000, 20000, 20000, Scale::Log, 0, 30, ZeroRule::MaxOpen,  "hplp"},
    {"hplp.slope",        "Slope 24dB",    "",   0, 1, 0,        Scale::Bool, 1, 0,   ZeroRule::Off,        "hplp"},
    {"hplp.bypass",       "HPF/LPF Bypass","",   0, 1, 1,        Scale::Bool, 1, 0,   ZeroRule::Engaged,    "hplp"},
    {"mcra.threshold",    "MCRA Threshold","dB", 0, 20, 0,       Scale::Linear, 0, 30, ZeroRule::MinNeutral, "mcra"},
    {"mcra.attenuation",  "MCRA Attenuation","dB", 0, 24, 0,     Scale::Linear, 0, 30, ZeroRule::MinNeutral, "mcra"},
    {"mcra.release",      "MCRA Release",  "ms", 10, 1000, 10,   Scale::Log, 0, 30,   ZeroRule::MinNeutral, "mcra"},
    {"mcra.smoothing",    "MCRA Smoothing","%",  0, 100, 0,      Scale::Linear, 0, 30, ZeroRule::MinNeutral, "mcra"},
    {"mcra.bypass",       "MCRA Bypass",   "",   0, 1, 1,        Scale::Bool, 1, 0,   ZeroRule::Engaged,    "mcra"},
    {"gate.threshold",    "Gate Threshold","dB", -96, 0, -96,    Scale::Linear, 0, 30, ZeroRule::MinNeutral, "gate"},
    {"gate.range",        "Gate Range",    "dB", 0, 80, 0,       Scale::Linear, 0, 30, ZeroRule::MinNeutral, "gate"},
    {"gate.attack",       "Gate Attack",   "ms", 0.1f, 50, 0.1f, Scale::Log, 0, 30,   ZeroRule::MinNeutral, "gate"},
    {"gate.release",      "Gate Release",  "ms", 5, 2000, 5,     Scale::Log, 0, 30,   ZeroRule::MinNeutral, "gate"},
    {"gate.bypass",       "Gate Bypass",   "",   0, 1, 1,        Scale::Bool, 1, 0,   ZeroRule::Engaged,    "gate"},
    {"declick.sensitivity","De-Click Sensitivity","%", 0, 100, 0, Scale::Linear, 0, 30, ZeroRule::MinNeutral, "declick"},
    {"declick.width",     "De-Click Width","ms", 0.1f, 2, 0.1f,  Scale::Linear, 0, 30, ZeroRule::MinNeutral, "declick"},
    {"declick.reduction", "De-Click Reduction","%", 0, 100, 0,   Scale::Linear, 0, 30, ZeroRule::MinNeutral, "declick"},
    {"declick.bypass",    "De-Click Bypass","",  0, 1, 1,        Scale::Bool, 1, 0,   ZeroRule::Engaged,    "declick"},
    {"notch.frequency",   "Notch Freq",    "Hz", 20, 20000, 20,  Scale::Log, 0, 30,   ZeroRule::MinNeutral, "notch"},
    {"notch.q",           "Notch Q",       "",   0.5f, 30, 0.5f, Scale::Log, 0, 30,   ZeroRule::MinNeutral, "notch"},
    {"notch.cut",         "Notch Cut",     "dB", 0, 24, 0,       Scale::Linear, 0, 30, ZeroRule::MinNeutral, "notch"},
    {"notch.bypass",      "Notch Bypass",  "",   0, 1, 1,        Scale::Bool, 1, 0,   ZeroRule::Engaged,    "notch"},
    {"deess.frequency",   "De-Ess Freq",   "Hz", 2000, 12000, 2000, Scale::Log, 0, 30, ZeroRule::MinNeutral, "deess"},
    {"deess.threshold",   "De-Ess Threshold","dB", -60, 0, 0,    Scale::Linear, 0, 30, ZeroRule::MaxOpen,   "deess"},
    {"deess.depth",       "De-Ess Depth",  "dB", 0, 24, 0,       Scale::Linear, 0, 30, ZeroRule::MinNeutral, "deess"},
    {"deess.bypass",      "De-Ess Bypass", "",   0, 1, 1,        Scale::Bool, 1, 0,   ZeroRule::Engaged,    "deess"},
    {"limiter.ceiling",   "Limiter Ceiling","dB", -24, 0, 0,     Scale::Linear, 0, 30, ZeroRule::MaxOpen,   "limiter"},
    {"limiter.release",   "Limiter Release","ms", 1, 1000, 1,    Scale::Log, 0, 30,   ZeroRule::MinNeutral, "limiter"},
    {"limiter.threshold", "Limiter Threshold","dB", -24, 0, 0,   Scale::Linear, 0, 30, ZeroRule::MaxOpen,   "limiter"},
    {"limiter.bypass",    "Limiter Bypass","",   0, 1, 1,        Scale::Bool, 1, 0,   ZeroRule::Engaged,    "limiter"},
}};

// ----------------------------------------------------------------------------
// Global parameters: master / bypass / sensor thresholds
// ----------------------------------------------------------------------------
enum GlobalParam : int {
    kMasterOut, kTrueBypass, kDspOnly, kAbCompare, kMix, kActiveStem,
    kSensNoiseThr, kSensEchoThr, kSensShimmerThr, kSensPhaseThr, kSensClickSens,
    kNumGlobalParams
};

inline constexpr std::array<ParamDef, kNumGlobalParams> kGlobalParams{{
    {"master.out",            "Master Out",          "dB", -24, 24, 0,   Scale::Linear, 0, 20, ZeroRule::Unity,      "master"},
    {"master.true_bypass",    "True Bypass",         "",   0, 1, 0,      Scale::Bool, 1, 0,    ZeroRule::Off,        "master"},
    {"master.dsp_only",       "DSP Only (AI Bypass)","",   0, 1, 1,      Scale::Bool, 1, 0,    ZeroRule::Engaged,    "master"},
    {"master.ab_compare",     "A/B Compare",         "",   0, 1, 0,      Scale::Bool, 1, 0,    ZeroRule::Off,        "master"},
    {"master.mix",            "Wet/Dry Mix",         "%",  0, 100, 100,  Scale::Linear, 0, 20, ZeroRule::Full,       "master"},
    {"master.active_stem",    "Active Stem",         "",   0, 12, 0,     Scale::Enum, 12, 0,   ZeroRule::MinNeutral, "master"},
    {"sensor.noise.threshold","Noise Threshold",     "dB", -96, 0, 0,    Scale::Linear, 0, 0,  ZeroRule::MaxOpen,    "sensor"},
    {"sensor.echo.threshold", "Decay Threshold",     "ms", 50, 3000, 3000, Scale::Log, 0, 0,   ZeroRule::MaxOpen,    "sensor"},
    {"sensor.shimmer.threshold","High-Band Threshold","dB", -40, 0, 0,   Scale::Linear, 0, 0,  ZeroRule::MaxOpen,    "sensor"},
    {"sensor.phase.threshold","Correlation",         "",   -1, 1, -1,    Scale::Linear, 0, 0,  ZeroRule::MinNeutral, "sensor"},
    {"sensor.click.sensitivity","Peak Sensitivity",  "%",  0, 100, 0,    Scale::Linear, 0, 0,  ZeroRule::MinNeutral, "sensor"},
}};

inline constexpr std::array<std::string_view, kNumStems> kStemNames{{
    "VOCAL", "BACK VOC", "KICK", "SNARE", "PERC", "BASS", "GTR L", "GTR R",
    "KEYS", "SYNTH", "FX", "STEM 12", "STEM 13"}};

// Role-based clamp table: the set-file loader clamps per stem so a vocal preset
// dropped on the KICK strip can never high-pass the kick's fundamental away.
struct RoleClamp { float hpMaxHz; float lpMinHz; };
inline constexpr std::array<RoleClamp, kNumStems> kRoleClamps{{
    {200, 6000}, {220, 6000}, {45, 3000}, {120, 6000}, {150, 6000}, {45, 1500},
    {120, 5000}, {120, 5000}, {120, 6000}, {120, 4000}, {300, 2000}, {300, 1000}, {300, 1000}}};

inline constexpr std::array<std::string_view, 4> kPresetNames{{"--", "VOCAL_CLEAN", "DRUMS_TIGHT", "PAD_DEBLEED"}};
inline constexpr std::array<std::string_view, 4> kPresetFiles{{"", "vocal_clean.preset", "drums_tight.preset", "pad_debleed.preset"}};
inline constexpr std::array<std::string_view, 3> kPresetModes{{"Off", "Safe Preset", "Heavy Cleanup (Manual)"}};

// ----------------------------------------------------------------------------
// Sensors
// ----------------------------------------------------------------------------
enum Sensor : int { kSensNoise, kSensEcho, kSensShimmer, kSensPhase, kSensClick, kNumSensors };
struct SensorDef { std::string_view key, label, unit; float meterMin, meterMax; int thresholdParam; bool tripAbove; float amberBand; };
inline constexpr std::array<SensorDef, kNumSensors> kSensors{{
    {"noise",   "NOISE FLOOR / MCRA",    "dBFS", -96, 0,    kSensNoiseThr,   true,  6.0f},
    {"echo",    "ECHO / TAIL DECAY",     "ms",   0, 3000,   kSensEchoThr,    true,  100.0f},
    {"shimmer", "SHIMMER / CREST",       "dB",   -40, 0,    kSensShimmerThr, true,  4.0f},
    {"phase",   "PHASE / CORRELATION",   "",     -1, 1,     kSensPhaseThr,   false, 0.15f},
    {"click",   "CLICK / SPIKE DETECTOR","/s",   0, 20,     kSensClickSens,  true,  0.5f},
}};

inline constexpr std::array<std::string_view, 8> kEngineKeys{{"dc", "hplp", "mcra", "gate", "declick", "notch", "deess", "limiter"}};
inline constexpr std::array<std::string_view, 8> kEngineLabels{{"DC BLOCK", "HPF / LPF", "MCRA NOISE TRACKER", "GATE / EXPANDER",
                                                               "DE-CLICKER", "DYNAMIC NOTCH EQ", "DE-ESSER", "BRICK-WALL LIMITER"}};

// ----------------------------------------------------------------------------
// Sprites — crop boxes in assets/parts_sheet.png (1672 x 941, alpha-keyed).
// Measured by connected-component analysis of the sheet's alpha channel.
// ----------------------------------------------------------------------------
enum SpriteId : int {
    kSprKnobLarge, kSprRing, kSprKnobA, kSprKnobB, kSprKnobSmall, kSprDisplayV, kSprLedBarV, kSprDisplayBox,
    kSprCorrScale, kSprLedBarH, kSprLedBarShort, kSprVu, kSprBtnS, kSprBtnM, kSprBtnRect, kSprLed, kSprPivot,
    kSprNeedle, kSprRocker, kSprToggleA, kSprToggleB, kSprDisplayWide, kSprFaderCap, kSprHexButton, kSprRail,
    kNumSprites, kSprNone = -1
};
struct SpriteDef { std::string_view key; int x, y, w, h; bool usedInLayout; };
inline constexpr std::array<SpriteDef, kNumSprites> kSprites{{
    {"knob_large", 100, 23, 270, 272, true},   {"ring", 1374, 64, 200, 205, false},
    {"knob_a", 503, 88, 164, 166, true},       {"knob_b", 1079, 89, 164, 165, true},
    {"knob_small", 819, 115, 104, 104, true},  {"display_v", 1534, 315, 83, 237, true},
    {"ledbar_v", 62, 319, 73, 229, true},      {"display_box", 1290, 396, 179, 83, true},
    {"corr_scale", 598, 397, 362, 81, true},   {"ledbar_h", 204, 398, 336, 79, true},
    {"ledbar_short", 1018, 405, 215, 65, true},{"vu", 70, 572, 252, 157, true},
    {"btn_s", 785, 598, 115, 113, true},       {"btn_m", 1004, 598, 115, 113, true},
    {"btn_rect", 1241, 612, 132, 83, true},    {"led", 1486, 615, 78, 79, true},
    {"pivot", 617, 629, 51, 52, true},         {"needle", 429, 648, 149, 14, true},
    {"rocker", 57, 752, 114, 176, true},       {"toggle_a", 244, 795, 94, 106, true},
    {"toggle_b", 406, 795, 94, 106, false},    {"display_wide", 1231, 795, 394, 93, true},
    {"fader_cap", 1046, 803, 120, 74, false},  {"hex_button", 567, 805, 79, 72, true},
    {"rail", 710, 829, 303, 23, false},
}};

// ----------------------------------------------------------------------------
// Faceplate slots
// ----------------------------------------------------------------------------
enum class SlotKind : std::uint8_t {
    Knob, Toggle, HexBypass, Solo, Mute, NameSelect, Badge, LedMeterV, LedMeterH, Correlation,
    GrMeter, Readout, ValueText, Vu, Rocker, Led, AbButton, Advisor
};
enum class Bind : std::uint8_t { None, StemParam, ActiveStemParam, GlobalParam, Meter };

// Meter sources (what a meter/readout slot displays).
enum MeterSrc : int {
    kMeterNone = -1, kMeterStemLevel = 0, kMeterMcraGr, kMeterEssGr, kMeterLimGr, kMeterNotchHz,
    kMeterSensor0, kMeterSensor1, kMeterSensor2, kMeterSensor3, kMeterSensor4,
    kMeterVuL, kMeterVuR, kMeterAdvisor
};

struct Slot {
    std::string_view id;
    SlotKind kind;
    int sprite;
    int x, y, w, h;          // faceplate pixels
    Bind bind;
    int stem;                // for Bind::StemParam / StemLevel meter
    int param;               // StemParam / GlobalParam index, or MeterSrc
};

namespace detail {
inline constexpr double kStemPitch = (1448.0 + 18.5 - 406.5) / 12.0;  // measured meter-aperture centres
constexpr int stemCx(int s) { return static_cast<int>(406.5 + kStemPitch * s + 0.5); }
constexpr int kRowY[4] = {860, 1116, 1372, 1637};
constexpr int kColL[4] = {1618, 1740, 1862, 1982};
constexpr int kColR[4] = {2138, 2262, 2382, 2502};
constexpr int kSensorY0 = 774, kSensorPitch = 157;
} // namespace detail

#define HEM13_STEM_SLOTS(S, NAME)                                                                                       \
    {"stem[" #S "].name",   SlotKind::NameSelect, kSprDisplayV, detail::stemCx(S) - 29, 786, 58, 176, Bind::StemParam, S, -1},      \
    {"stem[" #S "].level",  SlotKind::LedMeterV,  kSprLedBarV,  detail::stemCx(S) - 18, 997, 36, 210, Bind::Meter, S, kMeterStemLevel}, \
    {"stem[" #S "].solo",   SlotKind::Solo,       kSprBtnS,     detail::stemCx(S) - 20, 1243, 40, 36, Bind::StemParam, S, kSolo},       \
    {"stem[" #S "].mute",   SlotKind::Mute,       kSprBtnM,     detail::stemCx(S) - 20, 1302, 40, 38, Bind::StemParam, S, kMute},       \
    {"stem[" #S "].trim",   SlotKind::Knob,       kSprKnobSmall,detail::stemCx(S) - 26, 1386, 52, 52, Bind::StemParam, S, kTrim},       \
    {"stem[" #S "].preset", SlotKind::Badge,      kSprDisplayV, detail::stemCx(S) - 24, 1504, 48, 213, Bind::StemParam, S, kPreset}

#define HEM13_KNOB(ID, CX, CY, P) {ID, SlotKind::Knob, kSprKnobA, (CX) - 36, (CY) - 36, 72, 72, Bind::ActiveStemParam, -1, P}
#define HEM13_VALUE(ID, CX, CY, P) {ID, SlotKind::ValueText, kSprNone, (CX) - 46, (CY) - 66, 92, 26, Bind::ActiveStemParam, -1, P}
#define HEM13_HEX(ID, CX, CY, P) {ID, SlotKind::HexBypass, kSprHexButton, (CX) - 25, (CY) - 25, 50, 50, Bind::ActiveStemParam, -1, P}

inline constexpr Slot kSlots[] = {
    HEM13_STEM_SLOTS(0, VOCAL),  HEM13_STEM_SLOTS(1, BACKVOC), HEM13_STEM_SLOTS(2, KICK),  HEM13_STEM_SLOTS(3, SNARE),
    HEM13_STEM_SLOTS(4, PERC),   HEM13_STEM_SLOTS(5, BASS),    HEM13_STEM_SLOTS(6, GTRL),  HEM13_STEM_SLOTS(7, GTRR),
    HEM13_STEM_SLOTS(8, KEYS),   HEM13_STEM_SLOTS(9, SYNTH),   HEM13_STEM_SLOTS(10, FX),   HEM13_STEM_SLOTS(11, S12),
    HEM13_STEM_SLOTS(12, S13),

    // ---- Center bay: active stem's 8 engines ----
    {"dc.on",      SlotKind::Toggle,  kSprToggleA, 1595, 836, 44, 50, Bind::ActiveStemParam, -1, kDcOn},
    {"dc.cutoff",  SlotKind::Knob,    kSprKnobA,   1698, 820, 80, 80, Bind::ActiveStemParam, -1, kDcCutoff},
    {"dc.bypass",  SlotKind::HexBypass, kSprHexButton, 1960, 832, 52, 52, Bind::ActiveStemParam, -1, kDcBypass},
    {"hplp.hp_hz", SlotKind::Knob,    kSprKnobA,   2107, 825, 74, 74, Bind::ActiveStemParam, -1, kHpHz},
    {"hplp.lp_hz", SlotKind::Knob,    kSprKnobA,   2243, 825, 74, 74, Bind::ActiveStemParam, -1, kLpHz},
    {"hplp.slope", SlotKind::Toggle,  kSprToggleA, 2380, 832, 52, 58, Bind::ActiveStemParam, -1, kSlope},
    {"hplp.bypass",SlotKind::HexBypass, kSprHexButton, 2486, 836, 48, 48, Bind::ActiveStemParam, -1, kHpLpBypass},

    {"mcra.gr", SlotKind::GrMeter, kSprLedBarShort, 1869, 1004, 156, 42, Bind::Meter, -1, kMeterMcraGr},
    HEM13_KNOB("mcra.threshold",   detail::kColL[0], detail::kRowY[1], kMcraThreshold),
    HEM13_KNOB("mcra.attenuation", detail::kColL[1], detail::kRowY[1], kMcraAtten),
    HEM13_KNOB("mcra.release",     detail::kColL[2], detail::kRowY[1], kMcraRelease),
    HEM13_KNOB("mcra.smoothing",   detail::kColL[3], detail::kRowY[1], kMcraSmoothing),
    HEM13_VALUE("mcra.threshold.value",   detail::kColL[0], detail::kRowY[1], kMcraThreshold),
    HEM13_VALUE("mcra.attenuation.value", detail::kColL[1], detail::kRowY[1], kMcraAtten),
    HEM13_VALUE("mcra.release.value",     detail::kColL[2], detail::kRowY[1], kMcraRelease),
    HEM13_VALUE("mcra.smoothing.value",   detail::kColL[3], detail::kRowY[1], kMcraSmoothing),

    HEM13_KNOB("gate.threshold", detail::kColR[0], detail::kRowY[1], kGateThreshold),
    HEM13_KNOB("gate.range",     detail::kColR[1], detail::kRowY[1], kGateRange),
    HEM13_KNOB("gate.attack",    detail::kColR[2], detail::kRowY[1], kGateAttack),
    HEM13_KNOB("gate.release",   detail::kColR[3], detail::kRowY[1], kGateRelease),
    HEM13_VALUE("gate.threshold.value", detail::kColR[0], detail::kRowY[1], kGateThreshold),
    HEM13_VALUE("gate.range.value",     detail::kColR[1], detail::kRowY[1], kGateRange),
    HEM13_VALUE("gate.attack.value",    detail::kColR[2], detail::kRowY[1], kGateAttack),
    HEM13_VALUE("gate.release.value",   detail::kColR[3], detail::kRowY[1], kGateRelease),

    HEM13_KNOB("declick.sensitivity", detail::kColL[0], detail::kRowY[2], kClickSens),
    HEM13_KNOB("declick.width",       detail::kColL[1], detail::kRowY[2], kClickWidth),
    HEM13_KNOB("declick.reduction",   detail::kColL[2], detail::kRowY[2], kClickReduction),
    HEM13_HEX("declick.bypass", 1986, 1370, kClickBypass),
    HEM13_VALUE("declick.sensitivity.value", detail::kColL[0], detail::kRowY[2], kClickSens),
    HEM13_VALUE("declick.width.value",       detail::kColL[1], detail::kRowY[2], kClickWidth),
    HEM13_VALUE("declick.reduction.value",   detail::kColL[2], detail::kRowY[2], kClickReduction),

    {"notch.readout", SlotKind::Readout, kSprDisplayBox, 2433, 1264, 111, 39, Bind::Meter, -1, kMeterNotchHz},
    HEM13_KNOB("notch.frequency", detail::kColR[0], detail::kRowY[2], kNotchFreq),
    HEM13_KNOB("notch.q",         detail::kColR[1], detail::kRowY[2], kNotchQ),
    HEM13_KNOB("notch.cut",       detail::kColR[2], detail::kRowY[2], kNotchCut),
    HEM13_HEX("notch.bypass", 2507, 1370, kNotchBypass),
    HEM13_VALUE("notch.frequency.value", detail::kColR[0], detail::kRowY[2], kNotchFreq),
    HEM13_VALUE("notch.q.value",         detail::kColR[1], detail::kRowY[2], kNotchQ),
    HEM13_VALUE("notch.cut.value",       detail::kColR[2], detail::kRowY[2], kNotchCut),

    {"deess.gr", SlotKind::GrMeter, kSprLedBarShort, 1854, 1530, 168, 40, Bind::Meter, -1, kMeterEssGr},
    HEM13_KNOB("deess.frequency", detail::kColL[0], detail::kRowY[3], kEssFreq),
    HEM13_KNOB("deess.threshold", detail::kColL[1], detail::kRowY[3], kEssThreshold),
    HEM13_KNOB("deess.depth",     detail::kColL[2], detail::kRowY[3], kEssDepth),
    HEM13_HEX("deess.bypass", 1986, 1634, kEssBypass),
    HEM13_VALUE("deess.frequency.value", detail::kColL[0], detail::kRowY[3], kEssFreq),
    HEM13_VALUE("deess.threshold.value", detail::kColL[1], detail::kRowY[3], kEssThreshold),
    HEM13_VALUE("deess.depth.value",     detail::kColL[2], detail::kRowY[3], kEssDepth),

    {"limiter.gr", SlotKind::GrMeter, kSprLedBarShort, 2411, 1530, 134, 40, Bind::Meter, -1, kMeterLimGr},
    HEM13_KNOB("limiter.ceiling",   detail::kColR[0], detail::kRowY[3], kLimCeiling),
    HEM13_KNOB("limiter.release",   detail::kColR[1], detail::kRowY[3], kLimRelease),
    HEM13_KNOB("limiter.threshold", detail::kColR[2], detail::kRowY[3], kLimThreshold),
    HEM13_HEX("limiter.bypass", 2508, 1636, kLimBypass),
    HEM13_VALUE("limiter.ceiling.value",   detail::kColR[0], detail::kRowY[3], kLimCeiling),
    HEM13_VALUE("limiter.release.value",   detail::kColR[1], detail::kRowY[3], kLimRelease),
    HEM13_VALUE("limiter.threshold.value", detail::kColR[2], detail::kRowY[3], kLimThreshold),

    // ---- Right bay: sensors, master, advisor ----
    {"sensor.noise.meter",   SlotKind::LedMeterH,   kSprLedBarH,   2636, detail::kSensorY0 + 0 * detail::kSensorPitch, 316, 56, Bind::Meter, -1, kMeterSensor0},
    {"sensor.noise.threshold", SlotKind::Knob,      kSprKnobB,     3016, 744 + 0 * detail::kSensorPitch, 64, 64, Bind::GlobalParam, -1, kSensNoiseThr},
    {"sensor.echo.meter",    SlotKind::LedMeterH,   kSprLedBarH,   2636, detail::kSensorY0 + 1 * detail::kSensorPitch, 316, 56, Bind::Meter, -1, kMeterSensor1},
    {"sensor.echo.threshold",SlotKind::Knob,        kSprKnobB,     3016, 744 + 1 * detail::kSensorPitch, 64, 64, Bind::GlobalParam, -1, kSensEchoThr},
    {"sensor.shimmer.meter", SlotKind::LedMeterH,   kSprLedBarH,   2636, detail::kSensorY0 + 2 * detail::kSensorPitch, 316, 56, Bind::Meter, -1, kMeterSensor2},
    {"sensor.shimmer.threshold", SlotKind::Knob,    kSprKnobB,     3016, 744 + 2 * detail::kSensorPitch, 64, 64, Bind::GlobalParam, -1, kSensShimmerThr},
    {"sensor.phase.meter",   SlotKind::Correlation, kSprCorrScale, 2636, detail::kSensorY0 + 3 * detail::kSensorPitch, 316, 52, Bind::Meter, -1, kMeterSensor3},
    {"sensor.phase.threshold", SlotKind::Knob,      kSprKnobB,     3016, 744 + 3 * detail::kSensorPitch, 64, 64, Bind::GlobalParam, -1, kSensPhaseThr},
    {"sensor.click.meter",   SlotKind::LedMeterH,   kSprLedBarH,   2636, detail::kSensorY0 + 4 * detail::kSensorPitch, 316, 50, Bind::Meter, -1, kMeterSensor4},
    {"sensor.click.sensitivity", SlotKind::Knob,    kSprKnobB,     3016, 744 + 4 * detail::kSensorPitch, 64, 64, Bind::GlobalParam, -1, kSensClickSens},
    {"master.out",           SlotKind::Knob,        kSprKnobLarge, 3224, 756, 200, 200, Bind::GlobalParam, -1, kMasterOut},
    {"master.vu_left",       SlotKind::Vu,          kSprVu,        3174, 1052, 135, 90, Bind::Meter, -1, kMeterVuL},
    {"master.vu_right",      SlotKind::Vu,          kSprVu,        3349, 1052, 131, 90, Bind::Meter, -1, kMeterVuR},
    {"master.true_bypass",   SlotKind::Rocker,      kSprRocker,    3212, 1326, 62, 115, Bind::GlobalParam, -1, kTrueBypass},
    {"master.dsp_only",      SlotKind::Led,         kSprLed,       3391, 1245, 40, 40, Bind::GlobalParam, -1, kDspOnly},
    {"master.ab_compare",    SlotKind::AbButton,    kSprBtnRect,   3379, 1366, 65, 38, Bind::GlobalParam, -1, kAbCompare},
    {"advisor",              SlotKind::Advisor,     kSprDisplayWide, 2621, 1570, 850, 151, Bind::Meter, -1, kMeterAdvisor},
};
#undef HEM13_STEM_SLOTS
#undef HEM13_KNOB
#undef HEM13_VALUE
#undef HEM13_HEX

inline constexpr int kNumSlots = static_cast<int>(sizeof(kSlots) / sizeof(kSlots[0]));

// Params intentionally WITHOUT a faceplate socket (the supplied cut-out panel has
// no hole for them). They are exposed to the host / set files / CLI only.
inline constexpr std::array<std::string_view, 5> kHostOnlyParams{{
    "stem[*].preset_mode", "stem[*].mcra.bypass", "stem[*].gate.bypass", "master.mix", "master.active_stem (set by clicking a stem name)"}};

// ---- helpers ---------------------------------------------------------------
constexpr int findSlot(std::string_view id) {
    for (int i = 0; i < kNumSlots; ++i) if (kSlots[i].id == id) return i;
    return -1;
}
constexpr int findStemParam(std::string_view key) {
    for (int i = 0; i < kNumStemParams; ++i) if (kStemParams[i].key == key) return i;
    return -1;
}
constexpr int findGlobalParam(std::string_view key) {
    for (int i = 0; i < kNumGlobalParams; ++i) if (kGlobalParams[i].key == key) return i;
    return -1;
}

// Compile-time integrity gates (the runtime test re-checks + checks overlaps).
static_assert(kNumSlots == 13 * 6 + 55 + 17, "unexpected slot count");
static_assert(findSlot("advisor") >= 0 && findSlot("stem[12].preset") >= 0);
static_assert(kStemParams[kLimBypass].key == "limiter.bypass");
static_assert(kGlobalParams[kSensClickSens].key == "sensor.click.sensitivity");

} // namespace hem13
