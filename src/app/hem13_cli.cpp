// =============================================================================
//  hem13_cli — HEM-13-CLEANER command line (Windows / Linux / macOS)
//
//    hem13_cli emit-manifest [--out FILE] [--check FILE]
//    hem13_cli render-ui --out face.png [--width 1920] [--assets DIR] [--demo]
//    hem13_cli process --out mix.wav [--stems-out DIR] [--preset S:NAME:MODE]...
//                      [--set S:KEY=VAL]... [--global KEY=VAL]... stem01.wav [stem02.wav|-] ...
//    hem13_cli info
//  Stems are positional (1..13); "-" leaves a strip empty. All inputs must share
//  one sample rate. Output is 32-bit float WAV, latency-compensated.
// =============================================================================
#include "hc/io/wav.hpp"
#include "hem13/RackController.hpp"
#include "hem13/RackEngine.hpp"
#include "hem13/ui/Faceplate.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

using namespace hem13;
namespace fs = std::filesystem;

namespace {

std::string jsonEsc(std::string_view s) {
    std::string o;
    for (char c : s) { if (c == '"' || c == '\\') o += '\\'; o += c; }
    return o;
}
const char* scaleName(Scale s) { switch (s) { case Scale::Log: return "log"; case Scale::Bool: return "bool"; case Scale::Enum: return "enum"; default: return "linear"; } }
const char* ruleName(ZeroRule r) {
    switch (r) {
    case ZeroRule::Unity: return "unity_0dB"; case ZeroRule::Off: return "off"; case ZeroRule::Engaged: return "bypass_engaged";
    case ZeroRule::MinNeutral: return "minimum_neutral"; case ZeroRule::MaxOpen: return "maximum_open"; case ZeroRule::Full: return "full_wet_of_bypassed_chain";
    }
    return "?";
}
const char* kindName(SlotKind k) {
    switch (k) {
    case SlotKind::Knob: return "knob"; case SlotKind::Toggle: return "toggle"; case SlotKind::HexBypass: return "bypass_button";
    case SlotKind::Solo: return "solo"; case SlotKind::Mute: return "mute"; case SlotKind::NameSelect: return "stem_name_select";
    case SlotKind::Badge: return "preset_badge"; case SlotKind::LedMeterV: return "led_meter_v"; case SlotKind::LedMeterH: return "sensor_meter";
    case SlotKind::Correlation: return "correlation_meter"; case SlotKind::GrMeter: return "gain_reduction_meter"; case SlotKind::Readout: return "numeric_readout";
    case SlotKind::ValueText: return "value_text"; case SlotKind::Vu: return "vu_meter"; case SlotKind::Rocker: return "rocker";
    case SlotKind::Led: return "led_switch"; case SlotKind::AbButton: return "ab_button"; case SlotKind::Advisor: return "advisor_text";
    }
    return "?";
}
std::string num(double v) { char b[32]; std::snprintf(b, sizeof b, "%.6g", v); return b; }

void paramJson(std::ostringstream& o, const ParamDef& d, std::string_view idExpr) {
    o << "{\"key\":\"" << jsonEsc(d.key) << "\",\"label\":\"" << jsonEsc(d.label) << "\",\"unit\":\"" << jsonEsc(d.unit)
      << "\",\"min\":" << num(d.minV) << ",\"max\":" << num(d.maxV) << ",\"zero\":" << num(d.zeroV) << ",\"scale\":\"" << scaleName(d.scale)
      << "\",\"steps\":" << d.steps << ",\"slew_ms\":" << num(d.slewMs) << ",\"zero_rule\":\"" << ruleName(d.rule)
      << "\",\"engine\":\"" << jsonEsc(d.engine) << "\",\"vst3_id\":\"" << idExpr << "\"}";
}

std::string manifestJson() {
    std::ostringstream o;
    o << "{\n\"schema\":\"hem13.manifest/2\",\n\"product\":\"HEM-13-CLEANER\",\"version\":\"0.2.0\",\n";
    o << "\"source_of_truth\":\"include/hem13/Manifest.hpp (this file is emitted by hem13_cli emit-manifest; ctest fails on drift)\",\n";
    o << "\"faceplate\":{\"image\":\"assets/faceplate.png\",\"width\":" << kFaceW << ",\"height\":" << kFaceH << "},\n";
    o << "\"sprite_sheet\":{\"image\":\"assets/parts_sheet.png\",\"width\":" << kSheetW << ",\"height\":" << kSheetH << ",\"alpha\":\"premultiplied_at_load\"},\n";
    o << "\"stems\":[";
    for (int s = 0; s < kNumStems; ++s) o << (s ? "," : "") << "{\"index\":" << s << ",\"id\":\"stem[" << s << "]\",\"name\":\"" << jsonEsc(kStemNames[s])
                                          << "\",\"channels\":2,\"role_clamp\":{\"hp_max_hz\":" << num(kRoleClamps[s].hpMaxHz) << ",\"lp_min_hz\":" << num(kRoleClamps[s].lpMinHz) << "}}";
    o << "],\n\"stem_params\":[\n";
    for (int i = 0; i < kNumStemParams; ++i) { o << (i ? ",\n" : ""); paramJson(o, kStemParams[i], std::to_string(kStemIdBase) + "+stem*" + std::to_string(kStemIdStride) + "+" + std::to_string(i)); }
    o << "],\n\"global_params\":[\n";
    for (int i = 0; i < kNumGlobalParams; ++i) { o << (i ? ",\n" : ""); paramJson(o, kGlobalParams[i], std::to_string(globalParamId(i))); }
    o << "],\n\"engines\":[";
    for (int e = 0; e < 8; ++e) o << (e ? "," : "") << "{\"order\":" << e << ",\"key\":\"" << kEngineKeys[e] << "\",\"label\":\"" << kEngineLabels[e] << "\"}";
    o << "],\n\"sensors\":[";
    for (int k = 0; k < kNumSensors; ++k) {
        const auto& s = kSensors[k];
        o << (k ? "," : "") << "{\"key\":\"" << s.key << "\",\"label\":\"" << s.label << "\",\"unit\":\"" << s.unit << "\",\"meter_min\":" << num(s.meterMin)
          << ",\"meter_max\":" << num(s.meterMax) << ",\"threshold_param\":\"" << kGlobalParams[s.thresholdParam].key << "\",\"trip\":\""
          << (k == kSensClick ? "rate_above_0.5_per_s" : (s.tripAbove ? "above" : "below")) << "\",\"amber_band\":" << num(s.amberBand) << "}";
    }
    o << "],\n\"advisor\":{\"thread\":\"ui/control (never audio)\",\"attack_hold_s\":" << num(Advisor::kAttackHoldS) << ",\"min_hold_s\":" << num(Advisor::kMinHoldS)
      << ",\"release_s\":" << num(Advisor::kReleaseS) << ",\"cooldown_s\":" << num(Advisor::kCooldownS) << ",\"ready_text\":\"" << Advisor::kReady
      << "\",\"honesty_text\":\"" << Advisor::kHonesty << "\"},\n";
    o << "\"presets\":{\"files\":[";
    for (int i = 1; i < 4; ++i) o << (i > 1 ? "," : "") << "{\"name\":\"" << kPresetNames[i] << "\",\"file\":\"presets/" << kPresetFiles[i] << "\"}";
    o << "],\"modes\":[\"Off\",\"Safe Preset\",\"Heavy Cleanup (Manual)\"],\"safe_caps\":{\"mcra.attenuation_max_db\":" << num(kSafeMaxMcraAttenDb)
      << ",\"deess.depth_max_db\":" << num(kSafeMaxEssDepthDb) << ",\"gate.range_max_db\":" << num(kSafeMaxGateRangeDb) << "}},\n";
    o << "\"sprites\":[\n";
    for (int i = 0; i < kNumSprites; ++i) {
        const auto& s = kSprites[i];
        o << (i ? ",\n" : "") << "{\"key\":\"" << s.key << "\",\"px\":[" << s.x << "," << s.y << "," << s.w << "," << s.h << "],\"uv\":[" << num(double(s.x) / kSheetW) << ","
          << num(double(s.y) / kSheetH) << "," << num(double(s.w) / kSheetW) << "," << num(double(s.h) / kSheetH) << "],\"used_in_layout\":" << (s.usedInLayout ? "true" : "false") << "}";
    }
    o << "],\n\"slots\":[\n";
    for (int i = 0; i < kNumSlots; ++i) {
        const Slot& s = kSlots[i];
        std::string bind;
        switch (s.bind) {
        case Bind::StemParam: bind = s.param < 0 ? "select_active_stem:" + std::to_string(s.stem) : "stem[" + std::to_string(s.stem) + "]." + std::string(kStemParams[s.param].key); break;
        case Bind::ActiveStemParam: bind = "stem[active]." + std::string(kStemParams[s.param].key); break;
        case Bind::GlobalParam: bind = std::string(kGlobalParams[s.param].key); break;
        case Bind::Meter: bind = "meter:" + std::to_string(s.param) + (s.stem >= 0 ? ":stem" + std::to_string(s.stem) : ""); break;
        default: bind = "none";
        }
        o << (i ? ",\n" : "") << "{\"id\":\"" << s.id << "\",\"kind\":\"" << kindName(s.kind) << "\",\"sprite\":\"" << (s.sprite >= 0 ? kSprites[s.sprite].key : "none")
          << "\",\"px\":[" << s.x << "," << s.y << "," << s.w << "," << s.h << "],\"rect\":[" << num(double(s.x) / kFaceW) << "," << num(double(s.y) / kFaceH) << ","
          << num(double(s.w) / kFaceW) << "," << num(double(s.h) / kFaceH) << "],\"bind\":\"" << bind << "\"}";
    }
    o << "],\n\"host_only_params\":[";
    for (std::size_t i = 0; i < kHostOnlyParams.size(); ++i) o << (i ? "," : "") << "\"" << kHostOnlyParams[i] << "\"";
    o << "],\n\"latency_samples\":{\"44100\":" << RackEngine::latencyFor(44100) << ",\"48000\":" << RackEngine::latencyFor(48000)
      << ",\"96000\":" << RackEngine::latencyFor(96000) << "},\n";
    o << "\"counts\":{\"stems\":" << kNumStems << ",\"engines\":8,\"sensors\":" << kNumSensors << ",\"stem_params\":" << kNumStemParams
      << ",\"global_params\":" << kNumGlobalParams << ",\"total_params\":" << kNumStems * kNumStemParams + kNumGlobalParams << ",\"slots\":" << kNumSlots << "}\n}\n";
    return o.str();
}

int cmdEmit(int argc, char** argv) {
    const std::string j = manifestJson();
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--out") && i + 1 < argc) {
            std::ofstream f(argv[++i], std::ios::binary); f << j;
            std::cout << "wrote " << argv[i] << " (" << j.size() << " bytes)\n";
            return f ? 0 : 1;
        }
        if (!std::strcmp(argv[i], "--check") && i + 1 < argc) {
            std::ifstream f(argv[++i], std::ios::binary);
            std::stringstream ss; ss << f.rdbuf();
            if (ss.str() != j) { std::cerr << "FAIL manifest drift: " << argv[i] << " != Manifest.hpp emission\n"; return 1; }
            std::cout << "PASS manifest JSON matches Manifest.hpp (" << kNumSlots << " slots, " << kNumStems * kNumStemParams + kNumGlobalParams << " params)\n";
            return 0;
        }
    }
    std::cout << j;
    return 0;
}

bool parsePresetArg(const std::string& a, int& stem, int& preset, int& mode) {
    const auto c1 = a.find(':'), c2 = a.find(':', c1 + 1);
    if (c1 == std::string::npos) return false;
    stem = std::atoi(a.substr(0, c1).c_str()) - 1;
    const std::string name = a.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
    const std::string m = c2 == std::string::npos ? "safe" : a.substr(c2 + 1);
    preset = -1;
    for (int i = 1; i < 4; ++i) {
        std::string pn(kPresetNames[i]);
        for (auto& ch : pn) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (pn == name) preset = i;
    }
    if (name == "off") preset = 0;
    mode = m == "heavy" ? kModeHeavy : (m == "off" ? kModeOff : kModeSafe);
    return preset >= 0 && stem >= 0 && stem < kNumStems;
}

// Feed a rack for `seconds` of synthetic material so meters/advisor show something (render-ui --demo).
void runDemo(RackStateBridge& bridge, RackController& ctl, RackEngine& eng) {
    ctl.applyPreset(0, 1, kModeSafe);
    ctl.applyPreset(2, 2, kModeSafe);
    ctl.applyPreset(8, 3, kModeSafe);
    ctl.setGlobal(kSensNoiseThr, -60); ctl.setGlobal(kSensEchoThr, 350); ctl.setGlobal(kSensShimmerThr, -18);
    ctl.setGlobal(kSensPhaseThr, 0); ctl.setGlobal(kSensClickSens, 30);
    const double sr = eng.sampleRate();
    const std::uint32_t B = 256;
    std::vector<float> buf(26 * B);
    std::vector<const float*> in(26);
    for (int c = 0; c < 26; ++c) in[c] = buf.data() + c * B;
    std::vector<float> oL(B), oR(B);
    std::uint32_t seed = 1;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return static_cast<float>(seed >> 8) / 8388608.0f - 1.0f; };
    std::uint64_t n = 0;
    for (int blk = 0; blk < static_cast<int>(sr * 4 / B); ++blk) {
        for (std::uint32_t i = 0; i < B; ++i, ++n) {
            const double t = static_cast<double>(n) / sr;
            for (int s = 0; s < kNumStems; ++s) {
                float v = 0;
                const float hiss = 0.01f * rnd();
                const double ph = 2 * std::numbers::pi * (110.0 * (1 + s % 5)) * t;
                const float env = static_cast<float>(std::exp(-std::fmod(t, 0.5) * (s == 0 ? 2.0 : 9.0)));
                v = 0.25f * env * static_cast<float>(std::sin(ph)) + hiss;
                if (s == 0) v += 0.05f * env * static_cast<float>(std::sin(2 * std::numbers::pi * 7500.0 * t));
                buf[(2 * s) * B + i] = v;
                buf[(2 * s + 1) * B + i] = s == 6 ? -v : v;
            }
        }
        eng.process(in.data(), nullptr, oL.data(), oR.data(), B);
        if (blk % 8 == 0) ctl.poll(8.0 * B / sr);
    }
    (void)bridge;
}

int cmdRender(int argc, char** argv) {
    std::string out = "faceplate.png", assets = "assets";
    int width = 1920;
    bool demo = false;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else if (!std::strcmp(argv[i], "--width") && i + 1 < argc) width = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--assets") && i + 1 < argc) assets = argv[++i];
        else if (!std::strcmp(argv[i], "--demo")) demo = true;
    }
    ui::Image face; ui::Atlas atlas; std::string err;
    if (!ui::loadPng((fs::path(assets) / "faceplate.png").string(), face, true, false, &err) || !atlas.load((fs::path(assets) / "parts_sheet.png").string(), &err)) {
        std::cerr << err << "\n"; return 1;
    }
    RackStateBridge bridge; RackController ctl(bridge); RackEngine eng(bridge);
    eng.prepare(48000, 256);
    if (demo) runDemo(bridge, ctl, eng); else ctl.poll(0.0);
    ui::SoftRaster r;
    const int h = width * kFaceH / kFaceW;
    r.setBackground(face, width, h);
    ui::Faceplate fp;
    fp.render(r, atlas, ctl.params(), ctl.meters(), ctl.advisor());
    if (!ui::savePng(out, r.frame(), &err)) { std::cerr << err << "\n"; return 1; }
    std::cout << "rendered " << fp.lastInstances().size() << " instances from " << kNumSlots << " manifest slots -> " << out << " (" << width << "x" << h << ")\n";
    std::cout << "advisor: " << ctl.advisor().text() << "\n";
    return 0;
}

int cmdProcess(int argc, char** argv) {
    std::string out, stemsOut;
    std::vector<std::string> files;
    RackStateBridge bridge; RackController ctl(bridge);
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--stems-out" && i + 1 < argc) stemsOut = argv[++i];
        else if (a == "--preset" && i + 1 < argc) {
            int s, p, m;
            if (!parsePresetArg(argv[++i], s, p, m)) { std::cerr << "bad --preset " << argv[i] << " (use S:vocal_clean|drums_tight|pad_debleed|off[:safe|heavy])\n"; return 2; }
            ctl.applyPreset(s, p, m);
        } else if (a == "--set" && i + 1 < argc) {
            const std::string v = argv[++i];
            const auto c = v.find(':'), e = v.find('=');
            if (c == std::string::npos || e == std::string::npos) { std::cerr << "bad --set " << v << "\n"; return 2; }
            const int s = std::atoi(v.substr(0, c).c_str()) - 1, p = findStemParam(v.substr(c + 1, e - c - 1));
            if (s < 0 || s >= kNumStems || p < 0) { std::cerr << "bad --set " << v << "\n"; return 2; }
            ctl.setStem(s, p, std::strtof(v.substr(e + 1).c_str(), nullptr));
        } else if (a == "--global" && i + 1 < argc) {
            const std::string v = argv[++i];
            const auto e = v.find('=');
            const int p = e == std::string::npos ? -1 : findGlobalParam(v.substr(0, e));
            if (p < 0) { std::cerr << "bad --global " << v << "\n"; return 2; }
            ctl.setGlobal(p, std::strtof(v.substr(e + 1).c_str(), nullptr));
        } else files.push_back(a);
    }
    if (out.empty() || files.empty() || files.size() > static_cast<std::size_t>(kNumStems)) {
        std::cerr << "usage: hem13_cli process --out mix.wav [--stems-out DIR] [--preset S:NAME:MODE] [--set S:KEY=V] [--global KEY=V] stem01.wav [... up to 13, '-' = empty]\n";
        return 2;
    }
    if (fs::exists(out)) { std::cerr << "refusing to overwrite " << out << "\n"; return 3; }
    std::vector<hc::wav::Audio> st(files.size());
    double sr = 0; std::uint64_t frames = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (files[i] == "-") continue;
        const std::string e = hc::wav::read(files[i], st[i]);
        if (!e.empty()) { std::cerr << e << "\n"; return 4; }
        if (sr == 0) sr = st[i].sampleRate;
        else if (st[i].sampleRate != sr) { std::cerr << "sample-rate mismatch: " << files[i] << "\n"; return 5; }
        frames = std::max<std::uint64_t>(frames, st[i].frames());
    }
    if (sr == 0) { std::cerr << "no input stems\n"; return 4; }
    RackEngine eng(bridge);
    const std::uint32_t lat = eng.prepare(sr, 512);
    const std::uint64_t total = frames + lat;
    hc::wav::Audio mix; mix.sampleRate = sr; mix.ch[0].assign(frames, 0); mix.ch[1].assign(frames, 0);
    std::vector<hc::wav::Audio> stemOutAud(stemsOut.empty() ? 0 : files.size());
    for (auto& a : stemOutAud) { a.sampleRate = sr; a.ch[0].assign(frames, 0); a.ch[1].assign(frames, 0); }
    const std::uint32_t B = 512;
    std::vector<float> zero(B, 0.0f), inBuf(26 * B), oL(B), oR(B), sBuf(26 * B);
    std::vector<const float*> in(26); std::vector<float*> so(26);
    for (std::uint64_t pos = 0; pos < total; pos += B) {
        const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::uint64_t>(B, total - pos));
        for (int s = 0; s < kNumStems; ++s) {
            for (int c = 0; c < 2; ++c) {
                float* dst = inBuf.data() + (2 * s + c) * B;
                const bool have = static_cast<std::size_t>(s) < files.size() && files[s] != "-";
                for (std::uint32_t i = 0; i < n; ++i) {
                    const std::uint64_t k = pos + i;
                    dst[i] = have && k < st[s].frames() ? st[s].ch[c][k] : 0.0f;
                }
                in[2 * s + c] = have ? dst : nullptr;
                so[2 * s + c] = sBuf.data() + (2 * s + c) * B;
            }
        }
        eng.process(in.data(), so.data(), oL.data(), oR.data(), n);
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint64_t k = pos + i;
            if (k < lat || k - lat >= frames) continue;
            mix.ch[0][k - lat] = oL[i]; mix.ch[1][k - lat] = oR[i];
            for (std::size_t s = 0; s < stemOutAud.size(); ++s) {
                stemOutAud[s].ch[0][k - lat] = sBuf[(2 * s) * B + i];
                stemOutAud[s].ch[1][k - lat] = sBuf[(2 * s + 1) * B + i];
            }
        }
        ctl.poll(static_cast<double>(n) / sr);
    }
    std::string e = hc::wav::write(out, mix, true);
    if (!e.empty()) { std::cerr << e << "\n"; return 6; }
    if (!stemsOut.empty()) {
        fs::create_directories(stemsOut);
        for (std::size_t s = 0; s < stemOutAud.size(); ++s) {
            if (files[s] == "-") continue;
            char name[48]; std::snprintf(name, sizeof name, "stem%02u_clean.wav", static_cast<unsigned>(s + 1));
            e = hc::wav::write((fs::path(stemsOut) / name).string(), stemOutAud[s], true);
            if (!e.empty()) { std::cerr << e << "\n"; return 6; }
        }
    }
    std::cout << "processed " << frames << " frames @ " << sr << " Hz; " << lat << " samples PDC compensated -> " << out << "\n";
    std::cout << "advisor: " << ctl.advisor().text() << "\n";
    return 0;
}

// Writes deterministic synthetic stems for the ctest CLI gate (no private audio needed).
int cmdMakeTestStems(int argc, char** argv) {
    if (argc < 3) return 2;
    fs::create_directories(argv[2]);
    for (int s = 0; s < 3; ++s) {
        hc::wav::Audio a; a.sampleRate = 48000;
        const std::size_t n = 48000 + static_cast<std::size_t>(s) * 1000;
        a.ch[0].resize(n); a.ch[1].resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const float v = 0.25f * static_cast<float>(std::sin(2 * std::numbers::pi * (220.0 * (s + 1)) * static_cast<double>(i) / 48000.0));
            a.ch[0][i] = v; a.ch[1][i] = s == 1 ? -v : v;
        }
        char name[32]; std::snprintf(name, sizeof name, "stem%02d.wav", s + 1);
        const std::string e = hc::wav::write((fs::path(argv[2]) / name).string(), a, false);
        if (!e.empty()) { std::cerr << e << "\n"; return 1; }
    }
    std::cout << "wrote 3 synthetic stems to " << argv[2] << "\n";
    return 0;
}

int cmdInfo() {
    std::cout << "HEM-13-CLEANER 0.2.0  stems=" << kNumStems << " params=" << kNumStems * kNumStemParams + kNumGlobalParams << " slots=" << kNumSlots
              << " ai_worker=" << (kAiWorkerCompiledIn ? "compiled-in (inactive until attached)" : "OFF") << "\n";
    for (double sr : {44100.0, 48000.0, 88200.0, 96000.0, 192000.0}) std::cout << "  latency @" << sr << " Hz = " << RackEngine::latencyFor(sr) << " samples\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::cerr << "commands: emit-manifest | render-ui | process | info\n"; return 2; }
    const std::string c = argv[1];
    if (c == "emit-manifest") return cmdEmit(argc, argv);
    if (c == "render-ui") return cmdRender(argc, argv);
    if (c == "process") return cmdProcess(argc, argv);
    if (c == "info") return cmdInfo();
    if (c == "make-test-stems") return cmdMakeTestStems(argc, argv);
    std::cerr << "unknown command " << c << "\n";
    return 2;
}
