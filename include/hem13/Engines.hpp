// =============================================================================
//  HEM-13-CLEANER — Engines.hpp
//  The 8 deterministic cleanup engines. Built on Hybrid Core 2.0 primitives
//  (vendored, unmodified): hc::Biquad / designBiquad (RBJ, double precision
//  TDF-II), hc::StftEngine + hc::RealFFT (sqrt-Hann 75 % OLA, exact identity at
//  unity gain), hc::LookaheadLimiter (true-peak, provably zero overshoot).
//
//  Real-time rules: every buffer is allocated in prepare(); process() never
//  allocates, locks, logs or performs I/O. All blocks are <= kSubBlock frames.
// =============================================================================
#pragma once
#include "hc/core/aligned_buffer.hpp"
#include "hc/dsp/biquad.hpp"
#include "hc/dsp/dynamics.hpp"
#include "hc/dsp/simd.hpp"
#include "hc/dsp/stft.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace hem13 {

inline constexpr std::uint32_t kSubBlock = 64;

inline float dbToGain(float db) noexcept { return hc::simd::db_to_gain(db); }
inline float gainToDb(float g) noexcept { return hc::simd::gain_to_db(g); }
inline float onePoleCoef(double sr, double ms) noexcept {
    if (ms <= 0.0) return 1.0f;
    return static_cast<float>(1.0 - std::exp(-1.0 / (sr * ms * 0.001)));
}
inline float decayCoef(double sr, double ms) noexcept {   // y = x + (y - x) * c
    return static_cast<float>(std::exp(-1.0 / (sr * std::max(ms, 0.001) * 0.001)));
}

// Per-sample one-pole slew toward a target; snaps exactly when within 1e-6 so
// a settled parameter equals its target bit-for-bit (parity gate relies on it).
struct Smoothed {
    // State kept in double: a float state can stall a few ulps short of large targets
    // (e.g. 20 kHz) because the per-block decrement rounds away. Snaps exactly when close.
    double cur = 0, coef = 1;
    void prepare(double sr, float ms, float init) noexcept { coef = onePoleCoef(sr, ms); cur = init; }
    float next(float target) noexcept {
        const double t = target;
        cur += (t - cur) * coef;
        if (std::fabs(t - cur) <= 1e-6 * (1.0 + std::fabs(t))) cur = t;
        return static_cast<float>(cur);
    }
    float advance(float target, std::uint32_t n) noexcept {
        const double t = target;
        if (coef >= 1.0) { cur = t; return target; }
        cur = t + (cur - t) * std::pow(1.0 - coef, static_cast<double>(n));
        if (std::fabs(t - cur) <= 1e-6 * (1.0 + std::fabs(t))) cur = t;
        return static_cast<float>(cur);
    }
};

// Deterministic linear ramp: reaches the target exactly after `ms` (used for true-bypass and A/B switches).
struct LinearRamp {
    float cur = 0, step = 1;
    void prepare(double sr, float ms, float init) noexcept {
        step = ms > 0.0f ? static_cast<float>(1.0 / (sr * ms * 0.001)) : 1.0f; cur = init;
    }
    float next(float target) noexcept {
        if (cur < target) cur = std::min(target, cur + step);
        else if (cur > target) cur = std::max(target, cur - step);
        return cur;
    }
};

// Fixed integer delay (stereo). Used for PDC of bypassed latency engines and dry taps.
class StereoDelay {
public:
    void prepare(std::uint32_t delay) {
        d_ = delay; size_ = 1; while (size_ < d_ + kSubBlock + 1) size_ <<= 1;
        for (auto& b : buf_) b.resize(size_);
        reset();
    }
    void reset() noexcept { for (auto& b : buf_) b.zero(); w_ = 0; }
    std::uint32_t delay() const noexcept { return d_; }
    // out may alias in.
    void process(const float* inL, const float* inR, float* outL, float* outR, std::uint32_t n) noexcept {
        const std::uint32_t mask = size_ - 1;
        for (std::uint32_t i = 0; i < n; ++i) {
            buf_[0][w_] = inL[i]; buf_[1][w_] = inR[i];
            const std::uint32_t r = (w_ - d_) & mask;
            outL[i] = buf_[0][r]; outR[i] = buf_[1][r];
            w_ = (w_ + 1) & mask;
        }
    }
    void process(hc::AudioBlock& b) noexcept { process(b.ch[0], b.ch[1], b.ch[0], b.ch[1], b.numFrames); }
private:
    hc::AlignedBuffer<float> buf_[2];
    std::uint32_t d_ = 0, size_ = 1, w_ = 0;
};

// -----------------------------------------------------------------------------
// 1. DC BLOCK — first-order high-pass  y = x - x1 + R*y1,  R = exp(-2*pi*fc/fs)
// -----------------------------------------------------------------------------
class DcBlock {
public:
    void prepare(double sr) noexcept { sr_ = sr; reset(); }
    void reset() noexcept { x1_[0] = x1_[1] = y1_[0] = y1_[1] = 0.0; }
    void process(hc::AudioBlock& b, float cutoffHz) noexcept {
        const double R = std::exp(-2.0 * std::numbers::pi * cutoffHz / sr_);
        for (std::uint32_t c = 0; c < 2; ++c) {
            float* x = b.ch[c];
            double x1 = x1_[c], y1 = y1_[c];
            for (std::uint32_t i = 0; i < b.numFrames; ++i) {
                const double in = x[i];
                const double y = in - x1 + R * y1;
                x1 = in; y1 = (std::fabs(y) < 1e-25) ? 0.0 : y;
                x[i] = static_cast<float>(y1);
            }
            x1_[c] = x1; y1_[c] = y1;
        }
    }
private:
    double sr_ = 48000, x1_[2]{}, y1_[2]{};
};

// -----------------------------------------------------------------------------
// 2. HPF / LPF — Butterworth, 12 dB/oct (1 biquad) or 24 dB/oct (2 biquads,
//    Q 0.5412 / 1.3066). Both slopes run so the Slope switch crossfades.
// -----------------------------------------------------------------------------
class HpLp {
public:
    void prepare(double sr) noexcept { sr_ = sr; slopeMix_.prepare(sr, 15.0f, 0.0f); lastHp_ = lastLp_ = -1; reset(); }
    void reset() noexcept { for (auto& ch : f_) for (auto& q : ch) q.reset(); }
    void process(hc::AudioBlock& b, float hpHz, float lpHz, bool steep) noexcept {
        if (hpHz != lastHp_ || lpHz != lastLp_) {
            const auto h12 = hc::designBiquad(hc::FilterType::HighPass, sr_, hpHz, 0.70710678, 0);
            const auto h24a = hc::designBiquad(hc::FilterType::HighPass, sr_, hpHz, 0.54119610, 0);
            const auto h24b = hc::designBiquad(hc::FilterType::HighPass, sr_, hpHz, 1.30656296, 0);
            const auto l12 = hc::designBiquad(hc::FilterType::LowPass, sr_, lpHz, 0.70710678, 0);
            const auto l24a = hc::designBiquad(hc::FilterType::LowPass, sr_, lpHz, 0.54119610, 0);
            const auto l24b = hc::designBiquad(hc::FilterType::LowPass, sr_, lpHz, 1.30656296, 0);
            for (auto& ch : f_) {
                ch[0].setCoeffs(h12); ch[1].setCoeffs(l12);
                ch[2].setCoeffs(h24a); ch[3].setCoeffs(h24b); ch[4].setCoeffs(l24a); ch[5].setCoeffs(l24b);
            }
            lastHp_ = hpHz; lastLp_ = lpHz;
        }
        const float target = steep ? 1.0f : 0.0f;
        for (std::uint32_t i = 0; i < b.numFrames; ++i) {
            const float m = slopeMix_.next(target);
            for (std::uint32_t c = 0; c < 2; ++c) {
                auto& q = f_[c];
                const double x = b.ch[c][i];
                const double y12 = q[1].tick(q[0].tick(x));
                const double y24 = q[5].tick(q[4].tick(q[3].tick(q[2].tick(x))));
                b.ch[c][i] = static_cast<float>(y12 + (y24 - y12) * m);
            }
        }
    }
private:
    double sr_ = 48000;
    hc::Biquad f_[2][6];
    Smoothed slopeMix_;
    float lastHp_ = -1, lastLp_ = -1;
};

// -----------------------------------------------------------------------------
// 3. MCRA NOISE TRACKER — Minima-Controlled Recursive Averaging
//    (I. Cohen & B. Berdugo, IEEE SPL 2002) inside the Hybrid Core STFT.
//    Per bin k, stereo-linked power P = (|L|^2 + |R|^2)/2:
//      S    = as*S + (1-as)*smooth_f(P)                  (as = 0.8)
//      Smin = running minimum over L frames (~1 s, Stmp restart)
//      I    = S > delta*Smin   (delta = THRESHOLD dB, power ratio)
//      p    = ap*p + (1-ap)*I                            (ap = 0.2)
//      ad~  = ad + (1-ad)*p ;  lambda = ad~*lambda + (1-ad~)*P   (ad = 0.95)
//      G    = max(Gmin, sqrt(1 - lambda/P)),  Gmin = -ATTENUATION dB
//    RELEASE = gain recovery time, SMOOTHING = across-frequency gain smoothing.
//    ATTENUATION 0 dB => G == 1 exactly => bit-transparent (delayed N samples).
// -----------------------------------------------------------------------------
class McraKernel final : public hc::ISpectralKernel {
public:
    void prepare(std::size_t bins, double sr, std::size_t hop) {
        bins_ = bins; sr_ = sr; hop_ = hop;
        for (auto* b : {&S_, &Smin_, &Stmp_, &p_, &lambda_, &G_, &Gw_, &P_, &Sf_, &A_}) b->resize(bins);
        L_ = std::max<std::uint32_t>(8, static_cast<std::uint32_t>(std::lround(1.0 * sr / static_cast<double>(hop))));
        reset();
    }
    void reset() noexcept {
        for (auto* b : {&S_, &Smin_, &Stmp_, &p_, &lambda_, &P_, &Sf_, &A_}) b->zero();
        for (std::size_t k = 0; k < bins_; ++k) { G_[k] = 1.0f; Gw_[k] = 1.0f; }
        first_ = true; count_ = 0; grDb_ = 0;
    }
    void setParams(float thresholdDb, float attenDb, float releaseMs, float smoothingPct) noexcept {
        delta_ = std::pow(10.0f, thresholdDb * 0.1f);
        gmin_ = dbToGain(-attenDb);
        rel_ = decayCoef(sr_ / static_cast<double>(hop_), releaseMs);
        smooth_ = std::clamp(smoothingPct * 0.01f, 0.0f, 1.0f) * 0.5f;
    }
    float gainReductionDb() const noexcept { return grDb_; }

    void processFrame(hc::SpectralFrame& f) noexcept override {
        const std::size_t B = f.bins;
        for (std::size_t k = 0; k < B; ++k) {
            float pw = 0;
            for (std::uint32_t c = 0; c < f.numChannels; ++c) pw += f.re[c][k] * f.re[c][k] + f.im[c][k] * f.im[c][k];
            P_[k] = pw / static_cast<float>(f.numChannels);
        }
        for (std::size_t k = 0; k < B; ++k) {
            const float a = P_[k == 0 ? 0 : k - 1], c = P_[k + 1 < B ? k + 1 : k];
            Sf_[k] = 0.25f * a + 0.5f * P_[k] + 0.25f * c;
        }
        if (first_) {
            for (std::size_t k = 0; k < B; ++k) { S_[k] = Smin_[k] = Stmp_[k] = lambda_[k] = Sf_[k]; }
            first_ = false;
        }
        constexpr float as = 0.8f, ap = 0.2f, ad = 0.95f;
        const bool roll = ++count_ >= L_;
        if (roll) count_ = 0;
        double num = 0, den = 0;
        for (std::size_t k = 0; k < B; ++k) {
            S_[k] = as * S_[k] + (1.0f - as) * Sf_[k];
            Smin_[k] = std::min(Smin_[k], S_[k]);
            Stmp_[k] = std::min(Stmp_[k], S_[k]);
            if (roll) { Smin_[k] = std::min(Stmp_[k], S_[k]); Stmp_[k] = S_[k]; }
            const float I = S_[k] > delta_ * Smin_[k] ? 1.0f : 0.0f;
            p_[k] = ap * p_[k] + (1.0f - ap) * I;
            const float adt = ad + (1.0f - ad) * p_[k];
            lambda_[k] = adt * lambda_[k] + (1.0f - adt) * P_[k];
            if (lambda_[k] < 1e-30f) lambda_[k] = 0.0f;
            float g = 1.0f;
            if (gmin_ < 1.0f) {
                // Decision-directed a-priori SNR (Ephraim-Malah) + Wiener gain. The earlier
                // instantaneous sqrt(1 - lambda/P) rule let the random peaks of stationary hiss
                // through (measured only -1.25 dB on pure noise with an 8 dB cap).
                const float lam = std::max(lambda_[k], 1e-30f);
                const float post = P_[k] / lam;
                const float prio = 0.98f * A_[k] / lam + 0.02f * std::max(post - 1.0f, 0.0f);
                g = std::max(gmin_, prio / (1.0f + prio));
            }
            // attack fast (one frame), release with RELEASE time constant
            G_[k] = g < G_[k] ? g : g + (G_[k] - g) * rel_;
        }
        for (std::size_t k = 0; k < B; ++k) {
            const float l = G_[k == 0 ? 0 : k - 1], r = G_[k + 1 < B ? k + 1 : k];
            Gw_[k] = (1.0f - smooth_) * G_[k] + smooth_ * 0.5f * (l + r);
            if (gmin_ >= 1.0f) Gw_[k] = 1.0f;
            for (std::uint32_t c = 0; c < f.numChannels; ++c) { f.re[c][k] *= Gw_[k]; f.im[c][k] *= Gw_[k]; }
            A_[k] = P_[k] * Gw_[k] * Gw_[k];               // clean-speech power estimate for the next frame
            num += static_cast<double>(P_[k]) * Gw_[k] * Gw_[k];
            den += P_[k];
        }
        grDb_ = den > 1e-20 ? 10.0f * static_cast<float>(std::log10(std::max(num / den, 1e-12))) : 0.0f;
    }
private:
    std::size_t bins_ = 0, hop_ = 128;
    double sr_ = 48000;
    hc::AlignedBuffer<float> S_, Smin_, Stmp_, p_, lambda_, G_, Gw_, P_, Sf_, A_;
    std::uint32_t L_ = 64, count_ = 0;
    bool first_ = true;
    float delta_ = 1, gmin_ = 1, rel_ = 0.9f, smooth_ = 0, grDb_ = 0;
};

class McraDenoiser {
public:
    static std::size_t fftSizeFor(double sr) noexcept { return sr > 50000.0 ? (sr > 100000.0 ? 2048 : 1024) : 512; }
    void prepare(double sr) {
        const std::size_t n = fftSizeFor(sr);
        stft_.prepare(sr, n, 4);
        kernel_.prepare(n / 2 + 1, sr, stft_.hop());
    }
    void reset() noexcept { stft_.reset(); kernel_.reset(); }
    std::uint32_t latency() const noexcept { return static_cast<std::uint32_t>(stft_.latency()); }
    void process(hc::AudioBlock& b, float thrDb, float attDb, float relMs, float smoothPct) noexcept {
        kernel_.setParams(thrDb, attDb, relMs, smoothPct);
        stft_.process(b, kernel_);
    }
    float gainReductionDb() const noexcept { return kernel_.gainReductionDb(); }
private:
    hc::StftEngine stft_;
    McraKernel kernel_;
};

// -----------------------------------------------------------------------------
// 4. GATE / EXPANDER — stereo-linked peak detector, 2:1 downward expansion
//    below THRESHOLD limited to RANGE dB; ATTACK = opening time, RELEASE =
//    closing time. RANGE 0 dB => gain 1 exactly.
// -----------------------------------------------------------------------------
class GateExpander {
public:
    void prepare(double sr) noexcept { sr_ = sr; detRel_ = decayCoef(sr, 20.0); reset(); }
    void reset() noexcept { env_ = 0; gDb_ = 0; }
    void process(hc::AudioBlock& b, float thrDb, float rangeDb, float attMs, float relMs) noexcept {
        const float aOpen = decayCoef(sr_, attMs), aClose = decayCoef(sr_, relMs);
        for (std::uint32_t i = 0; i < b.numFrames; ++i) {
            const float x = std::max(std::fabs(b.ch[0][i]), std::fabs(b.ch[1][i]));
            env_ = x > env_ ? x : x + (env_ - x) * detRel_;
            const float lv = gainToDb(env_ + 1e-12f);
            const float target = (rangeDb <= 0.0f || lv >= thrDb) ? 0.0f : std::max(-rangeDb, (lv - thrDb) * 2.0f);
            gDb_ = target + (gDb_ - target) * (target > gDb_ ? aOpen : aClose);
            if (rangeDb <= 0.0f && gDb_ > -1e-5f) gDb_ = 0.0f;
            const float g = gDb_ == 0.0f ? 1.0f : dbToGain(gDb_);
            b.ch[0][i] *= g; b.ch[1][i] *= g;
        }
    }
    float gainReductionDb() const noexcept { return gDb_; }
private:
    double sr_ = 48000;
    float env_ = 0, gDb_ = 0, detRel_ = 0.99f;
};

// -----------------------------------------------------------------------------
// 5. DE-CLICKER — look-ahead impulse repair.
//    Detector: e[n] = x[n] - 2x[n-1] + x[n-2] (2nd difference, stereo-linked);
//    a click is flagged when |e| > k * mean|e| (mean = 20 ms, clicks excluded),
//    k = 40 (SENSITIVITY 1 %) .. 4 (SENSITIVITY 100 %), SENSITIVITY 0 = off.
//    Repair: the WIDTH window around the click is replaced by a linear
//    interpolation between its clean neighbours, blended by REDUCTION %.
//    Fixed look-ahead D = 2 ms + 16 samples so the window is always repaired
//    before it leaves the delay line. Latency = D (constant, reported).
// -----------------------------------------------------------------------------
class DeClicker {
public:
    void prepare(double sr) {
        sr_ = sr;
        D_ = static_cast<std::uint32_t>(std::ceil(sr * 0.002)) + 16;
        size_ = 1; while (size_ < D_ + kSubBlock + 8) size_ <<= 1;
        buf_[0].resize(size_); buf_[1].resize(size_);
        meanCoef_ = onePoleCoef(sr, 20.0);
        reset();
    }
    void reset() noexcept {
        buf_[0].zero(); buf_[1].zero(); w_ = 0; mean_ = 1e-6f; x1_[0] = x1_[1] = x2_[0] = x2_[1] = 0;
        pending_ = false; countdown_ = 0; refractory_ = 0; repairs_ = 0;
    }
    std::uint32_t latency() const noexcept { return D_; }
    std::uint64_t repairs() const noexcept { return repairs_; }

    void process(hc::AudioBlock& b, float sensPct, float widthMs, float reductionPct) noexcept {
        const std::uint32_t mask = size_ - 1;
        const bool on = sensPct > 0.0f && reductionPct > 0.0f;
        const float k = on ? 40.0f * std::pow(0.1f, std::clamp((sensPct - 1.0f) / 99.0f, 0.0f, 1.0f)) : 1e30f;
        const std::uint32_t half = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(widthMs * 0.001f * sr_ * 0.5f));
        const float red = std::clamp(reductionPct * 0.01f, 0.0f, 1.0f);
        for (std::uint32_t i = 0; i < b.numFrames; ++i) {
            const float l = b.ch[0][i], r = b.ch[1][i];
            buf_[0][w_] = l; buf_[1][w_] = r;
            const float el = l - 2.0f * x1_[0] + x2_[0], er = r - 2.0f * x1_[1] + x2_[1];
            x2_[0] = x1_[0]; x1_[0] = l; x2_[1] = x1_[1]; x1_[1] = r;
            const float e = std::max(std::fabs(el), std::fabs(er));
            if (on && !pending_ && refractory_ == 0 && e > k * mean_ && e > 1e-4f) {
                pending_ = true;
                centre_ = (w_ - 1) & mask;          // spike sits at n-1 for a 2nd-difference peak
                countdown_ = half + 1;              // need samples up to centre+half+1
                half_ = half;
            } else {
                mean_ += (std::min(e, 4.0f * mean_ + 1e-6f) - mean_) * meanCoef_;
                if (mean_ < 1e-9f) mean_ = 1e-9f;
            }
            if (refractory_) --refractory_;
            if (pending_ && countdown_-- == 0) {
                repair(mask, red);
                pending_ = false; refractory_ = 2 * half_ + 2; ++repairs_;
            }
            w_ = (w_ + 1) & mask;
            const std::uint32_t rd = (w_ - 1 - D_) & mask;
            b.ch[0][i] = buf_[0][rd]; b.ch[1][i] = buf_[1][rd];
        }
    }
private:
    void repair(std::uint32_t mask, float red) noexcept {
        const std::uint32_t a = (centre_ - half_ - 1) & mask, z = (centre_ + half_ + 1) & mask;
        const float n = static_cast<float>(2 * half_ + 2);
        for (std::uint32_t c = 0; c < 2; ++c) {
            const float va = buf_[c][a], vz = buf_[c][z];
            for (std::uint32_t j = 1; j <= 2 * half_ + 1; ++j) {
                const std::uint32_t idx = (a + j) & mask;
                const float interp = va + (vz - va) * (static_cast<float>(j) / n);
                buf_[c][idx] += (interp - buf_[c][idx]) * red;
            }
        }
    }
    double sr_ = 48000;
    hc::AlignedBuffer<float> buf_[2];
    std::uint32_t D_ = 0, size_ = 1, w_ = 0, centre_ = 0, half_ = 1, countdown_ = 0, refractory_ = 0;
    bool pending_ = false;
    float mean_ = 1e-6f, meanCoef_ = 0.001f, x1_[2]{}, x2_[2]{};
    std::uint64_t repairs_ = 0;
};

// -----------------------------------------------------------------------------
// 6. DYNAMIC NOTCH EQ — RBJ bell (gain <= 0) whose depth follows how much the
//    band at FREQUENCY/Q dominates the broadband level:
//      activity = clamp((band_dB - full_dB + 12) / 12, 0, 1)
//      gain_dB  = -CUT * activity  (attack 5 ms / release 80 ms)
//    CUT 0 dB => coefficients are identity => transparent.
// -----------------------------------------------------------------------------
class DynamicNotch {
public:
    void prepare(double sr) noexcept { sr_ = sr; envC_ = onePoleCoef(sr, 10.0); att_ = decayCoef(sr, 5.0); rel_ = decayCoef(sr, 80.0); reset(); }
    void reset() noexcept { for (auto& b : bell_) b.reset(); for (auto& b : det_) b.reset(); band_ = full_ = 0; gDb_ = 0; lastF_ = lastQ_ = -1; lastG_ = 1e9f; }
    void process(hc::AudioBlock& b, float freq, float q, float cutDb) noexcept {
        if (freq != lastF_ || q != lastQ_) {
            const auto c = hc::designBiquad(hc::FilterType::BandPass, sr_, freq, q, 0);
            det_[0].setCoeffs(c); det_[1].setCoeffs(c); lastF_ = freq; lastQ_ = q; lastG_ = 1e9f;
        }
        for (std::uint32_t i = 0; i < b.numFrames; ++i) {
            const double bl = det_[0].tick(b.ch[0][i]), br = det_[1].tick(b.ch[1][i]);
            const float bp = static_cast<float>(0.5 * (bl * bl + br * br));
            const float fp = 0.5f * (b.ch[0][i] * b.ch[0][i] + b.ch[1][i] * b.ch[1][i]);
            band_ += (bp - band_) * envC_; full_ += (fp - full_) * envC_;
            if (band_ < 1e-30f) band_ = 0;
            if (full_ < 1e-30f) full_ = 0;
        }
        const float act = full_ > 1e-14f ? std::clamp((10.0f * std::log10((band_ + 1e-20f) / full_) + 12.0f) / 12.0f, 0.0f, 1.0f) : 0.0f;
        const float target = -cutDb * act;
        const float coef = target < gDb_ ? std::pow(att_, static_cast<float>(b.numFrames)) : std::pow(rel_, static_cast<float>(b.numFrames));
        gDb_ = target + (gDb_ - target) * coef;
        if (cutDb <= 0.0f) gDb_ = 0.0f;
        if (std::fabs(gDb_ - lastG_) > 1e-3f) {
            const auto c = hc::designBiquad(hc::FilterType::Bell, sr_, freq, q, gDb_);
            bell_[0].setCoeffs(c); bell_[1].setCoeffs(c); lastG_ = gDb_;
        }
        if (gDb_ == 0.0f) return;                       // identity: skip the filter (state kept warm below)
        bell_[0].process(b.ch[0], b.numFrames); bell_[1].process(b.ch[1], b.numFrames);
    }
    float currentCutDb() const noexcept { return gDb_; }
private:
    double sr_ = 48000;
    hc::Biquad bell_[2], det_[2];
    float band_ = 0, full_ = 0, envC_ = 0, att_ = 0, rel_ = 0, gDb_ = 0, lastF_ = -1, lastQ_ = -1, lastG_ = 1e9f;
};

// -----------------------------------------------------------------------------
// 7. DE-ESSER — split-band: hp = Butterworth HP(FREQUENCY) of x,
//    y = x + (g - 1) * hp, so g = 1 reproduces x exactly. Detector = peak of hp
//    (0.5 ms / 60 ms) in dB; above THRESHOLD reduce 4:1, capped at DEPTH dB.
// -----------------------------------------------------------------------------
// De-esser: high-passed sidechain detector drives a dynamic high-shelf cut (minimum-phase,
// so the reduction at the sibilant band equals the computed gain; a parallel x+(g-1)*HP
// split partially cancels because of the HP phase shift and was measured at only -1.5 dB).
class DeEsser {
public:
    static constexpr std::uint32_t kCoefStride = 16;
    void prepare(double sr) noexcept { sr_ = sr; dAtt_ = decayCoef(sr, 0.5); dRel_ = decayCoef(sr, 60.0); gAtt_ = decayCoef(sr, 1.0); gRel_ = decayCoef(sr, 50.0); reset(); }
    void reset() noexcept { for (auto& f : hp_) f.reset(); for (auto& f : sh_) f.reset(); env_ = 0; grDb_ = 0; lastF_ = -1; shGr_ = 0; ctr_ = 0; }
    void process(hc::AudioBlock& b, float freq, float thrDb, float depthDb) noexcept {
        if (freq != lastF_) {
            const auto c = hc::designBiquad(hc::FilterType::HighPass, sr_, freq, 0.70710678, 0);
            hp_[0].setCoeffs(c); hp_[1].setCoeffs(c); lastF_ = freq; shGr_ = 1.0f; // force shelf redesign
        }
        for (std::uint32_t i = 0; i < b.numFrames; ++i) {
            const double hl = hp_[0].tick(b.ch[0][i]), hr = hp_[1].tick(b.ch[1][i]);
            const float pk = static_cast<float>(std::max(std::fabs(hl), std::fabs(hr)));
            env_ = pk + (env_ - pk) * (pk > env_ ? dAtt_ : dRel_);
            const float over = gainToDb(env_ + 1e-12f) - thrDb;
            const float target = (depthDb > 0.0f && over > 0.0f) ? -std::min(depthDb, over * 0.75f) : 0.0f;
            grDb_ = target + (grDb_ - target) * (target < grDb_ ? gAtt_ : gRel_);
            if (target == 0.0f && grDb_ > -1e-4f) grDb_ = 0.0f;
            if (grDb_ == 0.0f) {                       // exact unity when idle
                if (shGr_ != 0.0f) { sh_[0].reset(); sh_[1].reset(); shGr_ = 0.0f; }
                continue;
            }
            if (ctr_++ % kCoefStride == 0 && std::fabs(grDb_ - shGr_) > 0.02f) {
                // shelf corner 0.7 x freq: the full cut is reached at the de-ess frequency
                const auto c = hc::designBiquad(hc::FilterType::HighShelf, sr_, freq * 0.7, 0.70710678, grDb_);
                sh_[0].setCoeffs(c); sh_[1].setCoeffs(c); shGr_ = grDb_;
            }
            b.ch[0][i] = static_cast<float>(sh_[0].tick(b.ch[0][i]));
            b.ch[1][i] = static_cast<float>(sh_[1].tick(b.ch[1][i]));
        }
    }
    float gainReductionDb() const noexcept { return grDb_; }
private:
    double sr_ = 48000;
    hc::Biquad hp_[2], sh_[2];
    float env_ = 0, grDb_ = 0, dAtt_ = 0, dRel_ = 0, gAtt_ = 0, gRel_ = 0, lastF_ = -1, shGr_ = 0;
    std::uint32_t ctr_ = 0;
};

// -----------------------------------------------------------------------------
// 8. BRICK-WALL LIMITER — hc::LookaheadLimiter (true-peak 4x detector, hold +
//    box-average, provably no overshoot) driven by THRESHOLD (input drive =
//    -THRESHOLD dB) into CEILING dB with RELEASE ms. Fixed latency (reported).
// -----------------------------------------------------------------------------
class BrickWallLimiter {
public:
    void prepare(double sr) { sr_ = sr; lim_.prepare(sr, 1.5f); drive_.prepare(sr, 20.0f, 1.0f); lastCeil_ = lastRel_ = 1e9f; }
    void reset() noexcept { lim_.reset(); drive_.cur = 1.0f; }
    std::uint32_t latency() const noexcept { return lim_.latency(); }
    void process(hc::AudioBlock& b, float ceilingDb, float releaseMs, float thresholdDb) noexcept {
        if (ceilingDb != lastCeil_) { lim_.setCeilingDb(ceilingDb); lastCeil_ = ceilingDb; }
        if (releaseMs != lastRel_) { lim_.setRelease(releaseMs); lastRel_ = releaseMs; }
        const float target = dbToGain(-thresholdDb);
        for (std::uint32_t i = 0; i < b.numFrames; ++i) {
            const float g = drive_.next(target);
            b.ch[0][i] *= g; b.ch[1][i] *= g;
        }
        lim_.process(b);
        // Final hard safety at the ceiling (a no-op by construction; guards float rounding).
        const float c = dbToGain(ceilingDb);
        for (std::uint32_t i = 0; i < b.numFrames; ++i) {
            b.ch[0][i] = std::clamp(b.ch[0][i], -c, c); b.ch[1][i] = std::clamp(b.ch[1][i], -c, c);
        }
    }
    float gainReductionDb() const noexcept { return lim_.gainReductionDb(); }
    float takeGainReductionDb() noexcept { return lim_.takeGainReductionDb(); }
private:
    double sr_ = 48000;
    hc::LookaheadLimiter lim_;
    Smoothed drive_;
    float lastCeil_ = 1e9f, lastRel_ = 1e9f;
};

} // namespace hem13
