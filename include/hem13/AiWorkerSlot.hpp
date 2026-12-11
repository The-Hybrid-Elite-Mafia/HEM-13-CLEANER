// =============================================================================
//  HEM-13-CLEANER — AiWorkerSlot.hpp
//  OPTIONAL, DISABLED-BY-DEFAULT neural/AI hook (ENABLE_AI_WORKER=OFF).
//
//  Contract: the audio path is 100 % deterministic DSP and NEVER waits on, reads
//  from, or depends on this slot. The audio thread may only try_push a small
//  pre-DSP tap into a lock-free SPSC ring (drops counted when full). A worker
//  thread (only created when the build enables it AND a host attaches an
//  analyzer) pops taps and emits advisory hints into a second SPSC ring that
//  the non-real-time advisor may read. A stalled or slow model therefore can
//  only lose taps — it cannot glitch, block or change audio.
//  No cloud calls, no models, no recurring fees ship in this project.
// =============================================================================
#pragma once
#include "hc/core/lockfree.hpp"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#ifndef HEM13_ENABLE_AI_WORKER
#define HEM13_ENABLE_AI_WORKER 0
#endif

namespace hem13 {

inline constexpr bool kAiWorkerCompiledIn = HEM13_ENABLE_AI_WORKER != 0;

struct AiTap {
    std::uint32_t seq = 0;
    std::int32_t stem = 0;
    float sampleRate = 48000;
    float mono[256]{};
};
struct AiHint {
    std::uint32_t seq = 0;
    std::int32_t stem = -1;
    std::int32_t sensor = -1;
    float confidence = 0;
};

class IAiAnalyzer {
public:
    virtual ~IAiAnalyzer() = default;
    // Worker thread only. May be arbitrarily slow. Return true to emit a hint.
    virtual bool analyze(const AiTap& tap, AiHint& out) = 0;
};

class AiWorkerSlot {
public:
    AiWorkerSlot() = default;
    ~AiWorkerSlot() { stop(); }
    AiWorkerSlot(const AiWorkerSlot&) = delete;
    AiWorkerSlot& operator=(const AiWorkerSlot&) = delete;

    // Non-RT. Starts the worker thread for `a`. The rack only calls this when
    // kAiWorkerCompiledIn; tests call it directly to prove stall isolation.
    void start(IAiAnalyzer* a) {
        stop();
        analyzer_ = a;
        running_.store(true, std::memory_order_release);
        worker_ = std::thread([this] { run(); });
    }
    void stop() {
        running_.store(false, std::memory_order_release);
        if (worker_.joinable()) worker_.join();
    }
    bool running() const noexcept { return running_.load(std::memory_order_acquire); }

    // Audio thread: wait-free, never blocks. Returns false (and counts a drop) when full.
    bool tryPushTap(const AiTap& t) noexcept {
        if (taps_.push(t)) return true;
        dropped_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    // Non-RT consumer (advisor).
    bool popHint(AiHint& h) noexcept { return hints_.pop(h); }
    std::uint64_t dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }
    std::uint64_t processed() const noexcept { return processed_.load(std::memory_order_relaxed); }

private:
    void run() {
        AiTap t;
        while (running_.load(std::memory_order_acquire)) {
            if (!taps_.pop(t)) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); continue; }
            AiHint h;
            if (analyzer_ && analyzer_->analyze(t, h)) hints_.push(h);
            processed_.fetch_add(1, std::memory_order_relaxed);
        }
    }
    hc::SpscRing<AiTap, 16> taps_;
    hc::SpscRing<AiHint, 64> hints_;
    IAiAnalyzer* analyzer_ = nullptr;
    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<std::uint64_t> dropped_{0}, processed_{0};
};

} // namespace hem13
