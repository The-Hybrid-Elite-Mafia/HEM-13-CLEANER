#include "hem13/RackController.hpp"
#include <cstring>
#include <fstream>
#include <sstream>

namespace hem13 {

void RackController::commit(const RackParams& p) {
    if (!sink_) { bridge_.publish(p); return; }
    const RackParams& old = bridge_.edit();
    for (int g = 0; g < kNumGlobalParams; ++g)
        if (p.global[g] != old.global[g]) {
            const auto id = globalParamId(g);
            sink_->beginEdit(id); sink_->performEdit(id, p.global[g]); sink_->endEdit(id);
        }
    // Preset/mode first so the processor applies the template, then the explicit values.
    for (int s = 0; s < kNumStems; ++s) {
        for (int i : {static_cast<int>(kPreset), static_cast<int>(kPresetMode)})
            if (p.stem[s][i] != old.stem[s][i]) {
                const auto id = stemParamId(s, i);
                sink_->beginEdit(id); sink_->performEdit(id, p.stem[s][i]); sink_->endEdit(id);
            }
        for (int i = 0; i < kNumStemParams; ++i) {
            if (i == kPreset || i == kPresetMode || p.stem[s][i] == old.stem[s][i]) continue;
            const auto id = stemParamId(s, i);
            sink_->beginEdit(id); sink_->performEdit(id, p.stem[s][i]); sink_->endEdit(id);
        }
    }
    bridge_.stage(p);
}

void RackController::mirrorHost(std::uint32_t hostId, float plain) noexcept {
    const auto d = decodeParamId(hostId);
    if (!d.valid) return;
    RackParams p = bridge_.edit();
    if (d.global) p.setG(d.param, plain); else p.set(d.stem, d.param, plain);
    bridge_.stage(p);
}

void RackController::restore(const RackParams& in) {
    RackParams p = in;
    p.sanitize();
    bridge_.publish(p);
}

void RackController::setStem(int stem, int param, float plain) {
    if (stem < 0 || stem >= kNumStems || param < 0 || param >= kNumStemParams) return;
    RackParams p = bridge_.edit();
    p.set(stem, param, plain);
    if (param == kPreset || param == kPresetMode)
        bank_->apply(p, stem, static_cast<int>(p.stem[stem][kPreset]), static_cast<int>(p.stem[stem][kPresetMode]));
    commit(p);
}

void RackController::setGlobal(int param, float plain) {
    RackParams p = bridge_.edit();
    p.setG(param, plain);
    commit(p);
}

void RackController::applyPreset(int stem, int preset, int mode) {
    if (stem < 0 || stem >= kNumStems) return;
    RackParams p = bridge_.edit();
    bank_->apply(p, stem, preset, mode);
    commit(p);
}

bool RackController::loadSetFile(const std::string& path, int stem, int mode, PresetReport& rep) {
    if (stem < 0 || stem >= kNumStems) return false;
    std::ifstream f(path, std::ios::binary);
    if (!f) { rep.messages.push_back("cannot open " + path); ++rep.badValues; return false; }
    std::stringstream ss; ss << f.rdbuf();
    StemTemplate safe, heavy;
    std::string name;
    PresetBank::parse(ss.str(), safe, heavy, &name, rep);
    RackParams p = bridge_.edit();
    const StemTemplate& t = mode == kModeHeavy ? heavy : (mode == kModeSafe ? safe : zeroTemplate());
    for (int i = kDcOn; i <= kLimBypass; ++i) p.stem[stem][i] = t[i];
    p.stem[stem][kPresetMode] = static_cast<float>(mode);
    rep.clamped += applyRoleClamps(p, stem, mode);
    commit(p);
    return rep.ok();
}

bool RackController::resetAllToZero(bool engineRunning) {
    advisor_.reset();
    meters_ = MeterSnapshot{};
    if (!engineRunning) { bridge_.coldBoot(); return true; }
    return bridge_.resetAllToZero();
}

bool RackController::poll(double dt) {
    if (bridge_.meters.update()) meters_ = bridge_.meters.readBuffer();
    return advisor_.update(meters_, bridge_.edit(), dt);
}

std::vector<std::uint8_t> RackController::saveState() const {
    const RackParams& p = bridge_.edit();
    std::vector<std::uint8_t> out(8 + 4 + 4 + sizeof(float) * (kNumStems * kNumStemParams + kNumGlobalParams));
    std::memcpy(out.data(), "HEM13ST", 8);
    const std::uint32_t ver = 1, count = kNumStems * kNumStemParams + kNumGlobalParams;
    std::memcpy(out.data() + 8, &ver, 4);
    std::memcpy(out.data() + 12, &count, 4);
    std::size_t o = 16;
    for (int s = 0; s < kNumStems; ++s) for (int i = 0; i < kNumStemParams; ++i) { std::memcpy(out.data() + o, &p.stem[s][i], 4); o += 4; }
    for (int i = 0; i < kNumGlobalParams; ++i) { std::memcpy(out.data() + o, &p.global[i], 4); o += 4; }
    return out;
}

bool RackController::loadState(const std::uint8_t* d, std::size_t n) {
    if (n < 16 || std::memcmp(d, "HEM13ST", 8) != 0) return false;
    std::uint32_t ver = 0, count = 0;
    std::memcpy(&ver, d + 8, 4); std::memcpy(&count, d + 12, 4);
    if (ver != 1 || count != static_cast<std::uint32_t>(kNumStems * kNumStemParams + kNumGlobalParams) || n < 16 + count * 4ull) return false;
    RackParams p = bridge_.edit();
    std::size_t o = 16;
    for (int s = 0; s < kNumStems; ++s) for (int i = 0; i < kNumStemParams; ++i) { std::memcpy(&p.stem[s][i], d + o, 4); o += 4; }
    for (int i = 0; i < kNumGlobalParams; ++i) { std::memcpy(&p.global[i], d + o, 4); o += 4; }
    restore(p);
    return true;
}

} // namespace hem13
