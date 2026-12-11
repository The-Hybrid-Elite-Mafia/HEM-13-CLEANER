// =============================================================================
//  HEM-13-CLEANER — RackStateBridge.hpp
//  The ONLY ways state crosses the UI/control <-> audio boundary.
//
//    params   : TripleSlot<RackParams>   control thread -> audio thread
//    meters   : TripleSlot<MeterSnapshot> audio thread  -> UI/advisor thread
//    events   : hc::SpscRing<ParamEvent>  control thread -> audio (single edits)
//    published_gen : atomic generation counter bumped on every param publish
//
//  TripleSlot is the Hybrid Core 2.0 triple buffer (hc::TripleBuffer, vendored
//  verbatim in vendor/hybridcore) extended with the zero-state contract:
//  initializeAll() for a stopped engine, and inspection helpers used by the
//  resetAllToZero() parity gate. Cache-line aligned, acquire/release ordered,
//  wait-free on both sides; the audio thread never blocks or allocates.
// =============================================================================
#pragma once
#include "hc/core/lockfree.hpp"
#include "hem13/Params.hpp"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>
#include <type_traits>

namespace hem13 {

template <class T>
class TripleSlot {
    static_assert(std::is_trivially_copyable_v<T>);
public:
    // Writer side ---------------------------------------------------------
    T& writeBuffer() noexcept { return buf_[back_]; }
    void publish() noexcept {
        const std::uint8_t prev = middle_.exchange(static_cast<std::uint8_t>(back_ | kFresh), std::memory_order_acq_rel);
        back_ = prev & kIdx;
    }
    void publish(const T& v) noexcept { buf_[back_] = v; publish(); }
    // Reader side ---------------------------------------------------------
    bool update() noexcept {
        if ((middle_.load(std::memory_order_acquire) & kFresh) == 0) return false;
        const std::uint8_t prev = middle_.exchange(front_, std::memory_order_acq_rel);
        front_ = prev & kIdx;
        return true;
    }
    const T& readBuffer() const noexcept { return buf_[front_]; }
    // Stopped-engine only (no reader/writer running): write the same value to all 3 slots.
    void initializeAll(const T& v) noexcept {
        for (auto& b : buf_) b = v;
        back_ = 0; front_ = 2; middle_.store(1, std::memory_order_release);
    }
    // Inspection (parity gate). Reading a slot concurrently with the READER is
    // read/read and race-free; never call while a WRITER may be writing.
    const T& slot(int i) const noexcept { return buf_[i]; }

private:
    static constexpr std::uint8_t kIdx = 0x3, kFresh = 0x4;
    alignas(hc::kCacheLine) T buf_[3]{};
    alignas(hc::kCacheLine) std::atomic<std::uint8_t> middle_{1};
    alignas(hc::kCacheLine) std::uint8_t back_ = 0;
    alignas(hc::kCacheLine) std::uint8_t front_ = 2;
};

struct StemMeters {
    float peak = 0;                 // linear, post-trim
    float mcraGrDb = 0, essGrDb = 0, limGrDb = 0;   // <= 0
    float notchHz = 0;              // 0 = inactive ("--")
    float sensor[kNumSensors]{};    // in SensorDef units
    bool  sensorValid = false;      // false on silence (meters read 0, not garbage)
};

struct MeterSnapshot {
    StemMeters stem[kNumStems]{};
    float vuDb[2] = {-120.0f, -120.0f};
    float masterPeak[2] = {0, 0};
    std::uint32_t latencySamples = 0;
    std::uint32_t resetEpochSeen = 0;
    std::uint64_t blocks = 0;
    std::uint64_t aiDropped = 0;
    std::uint32_t activeStem = 0;
};
static_assert(std::is_trivially_copyable_v<MeterSnapshot>);

struct ParamEvent { std::int16_t stem; std::int16_t param; float value; };   // stem < 0 => global

class RackStateBridge {
public:
    RackStateBridge() noexcept { coldBoot(); }

    // ---- control thread ----------------------------------------------------
    const RackParams& edit() const noexcept { return edit_; }
    void publish(const RackParams& p) noexcept {
        edit_ = p;
        edit_.revision = static_cast<std::uint32_t>(published_gen_.load(std::memory_order_relaxed) + 1);
        params.publish(edit_);
        published_gen_.fetch_add(1, std::memory_order_acq_rel);
    }
    // Plug-in mode: update the control-side snapshot WITHOUT publishing (the host's
    // parameter queue carries the values to the audio thread instead).
    void stage(const RackParams& p) noexcept { edit_ = p; }
    void setStem(int s, int p, float v) noexcept { RackParams t = edit_; t.set(s, p, v); publish(t); }
    void setGlobal(int p, float v) noexcept { RackParams t = edit_; t.setG(p, v); publish(t); }
    bool pushEvent(int stem, int param, float v) noexcept {
        return events.push(ParamEvent{static_cast<std::int16_t>(stem), static_cast<std::int16_t>(param), v});
    }

    // Cold boot / stopped engine: zero baseline written into ALL 3 param slots
    // and ALL 3 meter slots, generation bumped.
    void coldBoot() noexcept {
        edit_ = RackParams::zero(edit_.resetEpoch);
        params.initializeAll(edit_);
        meters.initializeAll(MeterSnapshot{});
        published_gen_.fetch_add(1, std::memory_order_acq_rel);
    }

    // Live RESET_ALL_ZERO. Publishes the zero snapshot with a new reset epoch,
    // waits (control thread only, bounded) until the audio thread has consumed
    // it, then publishes twice more so the two slots the writer cycles through
    // are overwritten as well -> all 3 slots hold the zero snapshot.
    // Returns false if the audio thread did not acknowledge within timeout (the
    // caller may then treat the engine as stopped and use coldBoot()).
    bool resetAllToZero(std::chrono::milliseconds timeout = std::chrono::milliseconds(500)) noexcept {
        RackParams z = RackParams::zero(edit_.resetEpoch + 1);
        z.global[kActiveStem] = 0;
        publish(z);
        const auto t0 = std::chrono::steady_clock::now();
        while (audioAckEpoch_.load(std::memory_order_acquire) != z.resetEpoch) {
            if (std::chrono::steady_clock::now() - t0 > timeout) return false;
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        publish(z);
        publish(z);
        return true;
    }
    std::uint64_t publishedGen() const noexcept { return published_gen_.load(std::memory_order_acquire); }

    // ---- audio thread ------------------------------------------------------
    void ackResetEpoch(std::uint32_t e) noexcept { audioAckEpoch_.store(e, std::memory_order_release); }
    std::uint32_t ackedEpoch() const noexcept { return audioAckEpoch_.load(std::memory_order_acquire); }

    TripleSlot<RackParams> params;
    TripleSlot<MeterSnapshot> meters;
    hc::SpscRing<ParamEvent, 1024> events;

private:
    RackParams edit_ = RackParams::zero();
    alignas(hc::kCacheLine) std::atomic<std::uint64_t> published_gen_{0};
    alignas(hc::kCacheLine) std::atomic<std::uint32_t> audioAckEpoch_{0};
};

} // namespace hem13
