// =============================================================================
//  HEM-13-CLEANER — Sensors.hpp
//  Five read-only diagnostic sensors tapped PRE-DSP on every stem.
//  Zero allocations after prepare(); 10 ms analysis frames.
//
//  These flag STATISTICAL ANOMALIES. They cannot prove a defect exists and
//  cannot guarantee 100 % removal of baked-in bleed or shimmer.
//
//    NOISE  : minimum-statistics floor — min of 10 ms frame levels over a 2 s
//             window (8 x 250 ms sub-window minima), dBFS.
//    ECHO   : tail decay — after each onset peak, time to fall 20 dB, x3
//             (RT60-style extrapolation), smoothed over events, ms.
//    SHIMMER: high band (>6 kHz Butterworth) energy relative to full band, dB.
//    PHASE  : L/R Pearson correlation, 300 ms exponential window, -1..+1.
//    CLICK  : rate of 2nd-difference spikes above k*mean (k from Peak
//             Sensitivity: 0 % = off, 1 % -> k 40, 100 % -> k 4), events/s.
// =============================================================================
#pragma once
#include "hem13/Engines.hpp"
#include "hem13/Manifest.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace hem13 {

class StemSensors {
public:
    void prepare(double sr) noexcept {
        sr_ = sr;
        frameLen_ = std::max<std::uint32_t>(16, static_cast<std::uint32_t>(sr * 0.010));
        const auto c = hc::designBiquad(hc::FilterType::HighPass, sr, std::min(6000.0, sr * 0.4), 0.70710678, 0);
        hp_.setCoeffs(c);
        corrC_ = onePoleCoef(sr, 300.0);
        meanC_ = onePoleCoef(sr, 20.0);
        refrLen_ = static_cast<std::uint32_t>(sr * 0.003);   // 3 ms refractory window
        reset();
    }
    void reset() noexcept {
        hp_.reset();
        n_ = 0; sumFull_ = sumHi_ = 0; ll_ = rr_ = lr_ = 0; clicksFrame_ = 0;
        subMin_ = 1e9f; subCount_ = 0; ring_.fill(1e9f); ringPos_ = 0;
        floorDb_ = -120; hiRelDb_ = -120; clickRate_ = 0; tailMs_ = 0; tailEst_ = 0;
        peakDb_ = -200; lastDb_ = -200; tailTimer_ = 0; measuring_ = false; recentMax_ = -200; activeFrames_ = 0;
        x1_ = x2_ = 0; mean_ = 1e-6f; refr_ = 0;
        values_.fill(0); valid_ = false;
    }

    void process(const float* L, const float* R, std::uint32_t n, float clickSensPct) noexcept {
        const bool clickOn = clickSensPct > 0.0f;
        const float k = clickOn ? 40.0f * std::pow(0.1f, std::clamp((clickSensPct - 1.0f) / 99.0f, 0.0f, 1.0f)) : 1e30f;
        for (std::uint32_t i = 0; i < n; ++i) {
            const float l = L[i], r = R[i], m = 0.5f * (l + r);
            sumFull_ += 0.5 * (static_cast<double>(l) * l + static_cast<double>(r) * r);
            const double h = hp_.tick(m);
            sumHi_ += h * h;
            ll_ += (l * l - ll_) * corrC_; rr_ += (r * r - rr_) * corrC_; lr_ += (l * r - lr_) * corrC_;
            if (std::fabs(ll_) < 1e-30f) ll_ = 0;
            if (std::fabs(rr_) < 1e-30f) rr_ = 0;
            if (std::fabs(lr_) < 1e-30f) lr_ = 0;
            const float e = std::fabs(m - 2.0f * x1_ + x2_);
            x2_ = x1_; x1_ = m;
            if (refr_) --refr_;
            if (clickOn && e > k * mean_ && e > 1e-4f) {
                if (refr_ == 0) ++clicksFrame_;    // one event per click: a spike spans 2-3 2nd-difference samples
                refr_ = refrLen_;
            } else { mean_ += (std::min(e, 4.0f * mean_ + 1e-6f) - mean_) * meanC_; if (mean_ < 1e-9f) mean_ = 1e-9f; }
            if (++n_ == frameLen_) endFrame();
        }
    }

    const std::array<float, kNumSensors>& values() const noexcept { return values_; }
    bool valid() const noexcept { return valid_; }

private:
    void endFrame() noexcept {
        const double full = sumFull_ / frameLen_, hi = sumHi_ / frameLen_;
        const float db = static_cast<float>(10.0 * std::log10(full + 1e-20));
        // ---- validity: any frame above -80 dBFS in the last ~2 s ----
        recentMax_ = std::max(db, recentMax_ - 0.05f);
        valid_ = recentMax_ > -80.0f;
        // ---- noise floor: minimum statistics over 8 x 250 ms ----
        if (db > -140.0f) subMin_ = std::min(subMin_, db);
        if (++subCount_ >= 25) {
            ring_[ringPos_] = subMin_; ringPos_ = (ringPos_ + 1) % ring_.size();
            subMin_ = 1e9f; subCount_ = 0;
        }
        float fl = subMin_;
        for (float v : ring_) fl = std::min(fl, v);
        floorDb_ = fl > 1e8f ? -120.0f : std::clamp(fl, -120.0f, 0.0f);
        // ---- shimmer: high-band share ----
        if (db > -70.0f) {
            const float rel = static_cast<float>(10.0 * std::log10((hi + 1e-20) / (full + 1e-20)));
            hiRelDb_ = hiRelDb_ < -100.0f ? rel : hiRelDb_ + (rel - hiRelDb_) * 0.1f;
        }
        // ---- echo / tail decay ----
        if (db > peakDb_ || (!measuring_ && db > lastDb_ + 6.0f)) {
            peakDb_ = db; tailTimer_ = 0; measuring_ = db > floorDb_ + 25.0f && db > -60.0f;
        } else if (measuring_) {
            tailTimer_ += 10.0f;
            if (db <= peakDb_ - 20.0f) {
                const float rt = std::min(3000.0f, tailTimer_ * 3.0f);
                tailEst_ = tailEst_ <= 0.0f ? rt : tailEst_ + (rt - tailEst_) * 0.3f;
                measuring_ = false; peakDb_ = db;
            } else if (tailTimer_ >= 1000.0f) {
                tailEst_ = tailEst_ + (3000.0f - tailEst_) * 0.3f; measuring_ = false; peakDb_ = db;
            }
        } else {
            peakDb_ = std::max(db, peakDb_ - 0.5f);   // let the reference fall so new onsets register
        }
        lastDb_ = db;
        // ---- click rate (events/s, 1 s smoothing) ----
        const float inst = static_cast<float>(clicksFrame_) * 100.0f;
        clickRate_ += (inst - clickRate_) * 0.01f;
        if (clickRate_ < 1e-4f) clickRate_ = 0;
        clicksFrame_ = 0;
        // ---- publish ----
        const float corr = (ll_ > 1e-12f && rr_ > 1e-12f) ? std::clamp(lr_ / std::sqrt(ll_ * rr_), -1.0f, 1.0f) : 0.0f;
        if (valid_) values_ = {floorDb_, tailEst_, std::max(hiRelDb_, -40.0f), corr, clickRate_};
        else values_.fill(0.0f);
        n_ = 0; sumFull_ = sumHi_ = 0;
    }

    double sr_ = 48000;
    std::uint32_t refrLen_ = 144, refr_ = 0;
    std::uint32_t frameLen_ = 480, n_ = 0, subCount_ = 0, ringPos_ = 0, clicksFrame_ = 0;
    double sumFull_ = 0, sumHi_ = 0;
    hc::Biquad hp_;
    float corrC_ = 0, meanC_ = 0, ll_ = 0, rr_ = 0, lr_ = 0, x1_ = 0, x2_ = 0, mean_ = 1e-6f;
    float subMin_ = 1e9f; std::array<float, 8> ring_{};
    float floorDb_ = -120, hiRelDb_ = -120, clickRate_ = 0, tailMs_ = 0, tailEst_ = 0;
    float peakDb_ = -200, lastDb_ = -200, tailTimer_ = 0, recentMax_ = -200;
    bool measuring_ = false;
    std::uint32_t activeFrames_ = 0;
    std::array<float, kNumSensors> values_{};
    bool valid_ = false;
};

} // namespace hem13
