// =============================================================================
//  HEM-13-CLEANER — ui/Faceplate.hpp
//  Builds the per-frame instance list DIRECTLY from Manifest slot IDs (no
//  coordinates live anywhere else), formats every readout, and hit-tests /
//  interprets mouse input back into parameter edits.
// =============================================================================
#pragma once
#include "hem13/Advisor.hpp"
#include "hem13/RackController.hpp"
#include "hem13/ui/SoftRaster.hpp"
#include <string>
#include <vector>

namespace hem13::ui {

// What the UI shows for one slot — also used by the zero-state parity gate.
struct SlotView {
    int slot = -1;
    float value = 0;          // plain value of the bound parameter (or meter)
    float angle = 0;          // knob rotation (rad) if any
    bool on = false;          // switch state if any
    float fill = 0;           // meter fill 0..1
    std::string text;         // readout text
};

SlotView viewForSlot(int slot, const RackParams& p, const MeterSnapshot& m, const Advisor& adv);
std::string formatValue(const ParamDef& d, float v);

class Faceplate {
public:
    void build(const RackParams& p, const MeterSnapshot& m, const Advisor& adv, std::vector<Instance>& out) const;
    void render(SoftRaster& r, const Atlas& a, const RackParams& p, const MeterSnapshot& m, const Advisor& adv);
    const std::vector<Instance>& lastInstances() const { return inst_; }
private:
    std::vector<Instance> inst_;
};

// Faceplate-pixel hit test; returns slot index or -1. Knobs/round sockets use a circle.
int hitTest(float fx, float fy);

struct Modifiers { bool shift = false, ctrl = false, right = false, dbl = false; };

class Interactor {
public:
    explicit Interactor(RackController& c) : ctl_(c) {}
    void mouseDown(float fx, float fy, Modifiers m);
    void mouseDrag(float fx, float fy, Modifiers m);
    void mouseUp();
    void wheel(float fx, float fy, float notches, Modifiers m);
    int activeSlot() const { return drag_; }
private:
    bool editSlot(int slot, float normDelta, bool absolute, float absNorm);
    RackController& ctl_;
    int drag_ = -1;
    float lastY_ = 0;
};

// Resolve which parameter a slot edits: returns false for display-only slots.
struct SlotParam { bool global; int stem; int param; };
bool slotParam(int slot, const RackParams& p, SlotParam& out);

} // namespace hem13::ui
