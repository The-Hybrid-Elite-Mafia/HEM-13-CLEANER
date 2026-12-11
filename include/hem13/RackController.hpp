// =============================================================================
//  HEM-13-CLEANER — RackController.hpp
//  Control/UI-thread facade: owns the edit snapshot, applies set files,
//  RESET_ALL_ZERO, state save/restore, and drives the Advisor from meters.
//  Never called from the audio thread.
// =============================================================================
#pragma once
#include "hem13/Advisor.hpp"
#include "hem13/Presets.hpp"
#include "hem13/RackStateBridge.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace hem13 {

// Optional edit sink (VST3 plug-in): every changed parameter is reported as
// begin/perform/end with its host id and plain value, and the bridge is staged
// instead of published, so the host stays the single route to the audio thread.
struct IEditSink {
    virtual ~IEditSink() = default;
    virtual void beginEdit(std::uint32_t hostId) = 0;
    virtual void performEdit(std::uint32_t hostId, float plain) = 0;
    virtual void endEdit(std::uint32_t hostId) = 0;
};

class RackController {
public:
    explicit RackController(RackStateBridge& b) : bridge_(b), bank_(&defaultPresetBank()) {}

    const RackParams& params() const noexcept { return bridge_.edit(); }
    void setStem(int stem, int param, float plain);          // preset/mode edits apply the template
    void setGlobal(int param, float plain);
    void selectStem(int stem) { setGlobal(kActiveStem, static_cast<float>(stem)); }
    void applyPreset(int stem, int preset, int mode);
    // Load an external user set file into a stem (Safe or Heavy section).
    bool loadSetFile(const std::string& path, int stem, int mode, PresetReport& rep);

    void setEditSink(IEditSink* sink) noexcept { sink_ = sink; }
    // Host -> controller sync (automation / processor output changes). No publish, no sink.
    void mirrorHost(std::uint32_t hostId, float plain) noexcept;
    // Replace the whole snapshot (state restore). Publishes to the engine in every mode.
    void restore(const RackParams& p);

    // RESET_ALL_ZERO: live (engine running) or cold (engine stopped).
    bool resetAllToZero(bool engineRunning);

    // Meters + advisor (call from the UI timer).
    bool poll(double dtSeconds);                               // true when advisor text changed
    const MeterSnapshot& meters() const noexcept { return meters_; }
    const Advisor& advisor() const noexcept { return advisor_; }

    // Binary state ("HEM13ST\0", version, values). Non-RT.
    std::vector<std::uint8_t> saveState() const;
    bool loadState(const std::uint8_t* data, std::size_t size);

private:
    void commit(const RackParams& p);      // publish, or diff -> sink + stage
    RackStateBridge& bridge_;
    IEditSink* sink_ = nullptr;
    const PresetBank* bank_;
    Advisor advisor_;
    MeterSnapshot meters_{};
};

} // namespace hem13
