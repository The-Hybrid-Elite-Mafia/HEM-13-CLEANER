#pragma once
#include "hem/layout.hpp"
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <type_traits>

namespace hem {
inline constexpr unsigned stemCount=13;
inline constexpr unsigned stemSlots=6;
inline constexpr unsigned masterBegin=static_cast<unsigned>(slotIndex("master.gain"));
inline constexpr unsigned sensorBegin=static_cast<unsigned>(slotIndex("sensor.noise.meter"));
struct Parameters {
    std::array<float,slots.size()> common{};
    std::array<std::array<float,sensorBegin-stemCount*stemSlots>,stemCount> cleanup{};
    unsigned selected{};
    std::uint32_t resetEpoch{};
    static Parameters neutral(std::uint32_t epoch=0) noexcept {
        Parameters t{}; t.resetEpoch=epoch;
        for (unsigned i=0;i<slots.size();++i) t.common[i]=slots[i].neutral;
        for (auto& s:t.cleanup) for (unsigned i=0;i<s.size();++i)
            s[i]=slots[stemCount*stemSlots+i].neutral;
        return t;
    }
    [[nodiscard]] float get(unsigned id,unsigned stem) const noexcept {
        const float a=id>=stemCount*stemSlots && id<sensorBegin ?
            cleanup[stem][id-stemCount*stemSlots] : common[id];
        const auto& s=slots[id];
        return std::isfinite(a)?(a<s.min?s.min:a>s.max?s.max:a):s.neutral;
    }
    void set(unsigned id,float value,unsigned stem) noexcept {
        if(id>=slots.size() || stem>=stemCount) return;
        const auto& s=slots[id];
        value=std::isfinite(value)?(value<s.min?s.min:value>s.max?s.max:value):s.neutral;
        if(s.kind=="toggle")value=value>=.5f?1.f:0.f;
        if(id>=stemCount*stemSlots && id<sensorBegin) cleanup[stem][id-stemCount*stemSlots]=value;
        else common[id]=value;
    }
};
enum class Advice : unsigned { Ready, Noise, Tail, Shimmer, Phase, Click };
struct Meters {
    std::array<float,stemCount> level{};
    std::array<std::array<float,3>,stemCount> reduction{};
    std::array<std::array<float,5>,stemCount> sensors{};
    std::array<float,2> master{};
    std::array<bool,stemCount> valid{};
    Advice advice=Advice::Ready;
    unsigned selected{};
    std::uint32_t resetEpoch{};
};

// Exactly one producer and one consumer per mailbox. Front, middle and back
// remain exclusively owned. The dirty bit and middle index are swapped together.
// Release of a recycled front occurs only after consumption of its prior contents.
template<class T> class TripleMailbox {
    static_assert(std::is_trivially_copyable_v<T>);
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
    static constexpr std::uint32_t dirty=4;
    alignas(64) std::array<T,3> buffers_{};
    alignas(64) std::atomic<std::uint32_t> middle_{1};
    alignas(64) unsigned back_=2;
    alignas(64) unsigned front_=0;
public:
    explicit TripleMailbox(const T& initial=T{}) noexcept { initializeStopped(initial); }
    // ONLY before starting threads, or after both threads have stopped.
    void initializeStopped(const T& value) noexcept {
        buffers_.fill(value); front_=0; back_=2;
        middle_.store(1,std::memory_order_relaxed);
    }
    void publish(const T& v) noexcept {
        buffers_[back_]=v;
        back_=middle_.exchange(back_|dirty,std::memory_order_acq_rel)&3;
    }
    [[nodiscard]] const T& latest() noexcept {
        if (middle_.load(std::memory_order_acquire)&dirty)
            front_=middle_.exchange(front_,std::memory_order_acq_rel)&3;
        return buffers_[front_]; // valid until this consumer calls latest() again
    }
};
class RackStateBridge {
    Parameters edit_=Parameters::neutral();
    alignas(64) std::atomic<std::uint32_t> published_gen_{0};
public:
    TripleMailbox<Parameters> commands{edit_}; // UI/control owns publish
    TripleMailbox<Meters> telemetry{}; // DSP owns publish
    [[nodiscard]] const Parameters& edit() const noexcept {return edit_;}
    [[nodiscard]] auto generation() const noexcept {return published_gen_.load(std::memory_order_acquire);}
    void replace(const Parameters& p) noexcept {
        edit_=p;
        commands.publish(edit_);
        published_gen_.fetch_add(1,std::memory_order_release);
    }
    void set(unsigned id,float value,unsigned stem) noexcept {
        auto t=edit_;t.set(id,value,stem);replace(t);
    }
    void select(unsigned stem) noexcept {
        auto t=edit_;t.selected=stem<stemCount?stem:0;replace(t);
    }
    void resetAllToZero() noexcept {replace(Parameters::neutral(edit_.resetEpoch+1));}
};
} // namespace hem
