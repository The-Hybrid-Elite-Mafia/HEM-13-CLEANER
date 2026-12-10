#pragma once
#include "hem/bridge.hpp"
#include <array>
#include <cstddef>

namespace hem {
struct Stereo {
    float l{},r{};
    Stereo operator+(Stereo b) const noexcept {return {l+b.l,r+b.r};}
    Stereo operator-(Stereo b) const noexcept {return {l-b.l,r-b.r};}
    Stereo operator*(float g) const noexcept {return {l*g,r*g};}
};
using Inputs=std::array<const Stereo*,stemCount>;

struct BandNoise {
    float power{}, minNow{1e30f}, minPrev{1e30f}, floor{}, gain{1};
    float run(float x,float ceiling,float amount,float smooth,float release,bool rollover) noexcept;
};
struct Bq {
    float z1{},z2{};
    float run(float x,const std::array<float,5>& c) noexcept;
};
struct StereoBq {
    Bq l,r;
    Stereo run(Stereo x,const std::array<float,5>& c) noexcept {return {l.run(x.l,c),r.run(x.r,c)};}
};
class Engine {
    struct Stem {
        std::array<StereoBq,2> hp,lp;
        StereoBq dc,notch,ess;
        std::array<Stereo,3> split{};
        std::array<std::array<BandNoise,2>,4> bands{};
        Stereo previous{},older{},rawDelay{};
        float trim{1}, route{1}, duck{1}, essGain{1}, limit{1};
        std::array<float,8> blend{};
        float envelope{}, hiEnergy{}, energy{}, ll{}, rr{}, lr{}, tailPeak{}, tailMs{};
        Stereo hiLow{};
        std::uint32_t clock{};
    };
    RackStateBridge& bridge_;
    std::array<Stem,stemCount> stems_{};
    double sr_{48000};
    float wet_{1},master_{1},hardDry_{};
    unsigned hold_{},cool_{};
    Advice advice_{Advice::Ready};
    std::uint32_t seen_{};
public:
    explicit Engine(RackStateBridge& bridge,double rate=48000) noexcept;
    [[nodiscard]] static constexpr unsigned latencySamples() noexcept {return 1;}
    // One audio consumer only. Inputs may be null (silence). Output must not alias an input.
    void process(const Inputs&,Stereo* out,std::size_t frames) noexcept;
};
[[nodiscard]] const char* advisorText(Advice) noexcept;
} // namespace hem
