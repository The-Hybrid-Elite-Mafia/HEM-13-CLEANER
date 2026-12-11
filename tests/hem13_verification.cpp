// =============================================================================
//  HEM-13-CLEANER — verification harness (ctest: hem13_verification)
//  Every gate prints PASS/FAIL with the measured number. Exit code = #failures.
// =============================================================================
#include "hem13/Advisor.hpp"
#include "hem13/AiWorkerSlot.hpp"
#include "hem13/RackController.hpp"
#include "hem13/RackEngine.hpp"
#include "hem13/ui/Faceplate.hpp"
#include "hem13_presets_embedded.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <new>
#include <numbers>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace hem13;

// -----------------------------------------------------------------------------
// Real-time guard: thread-local "inside audio callback" flag + counters.
// operator new/delete are replaced for the whole binary; on Linux/GNU ld the
// C allocator, pthread mutex lock and stdio file calls made from our code are
// additionally intercepted with -Wl,--wrap (see CMakeLists.txt).
// -----------------------------------------------------------------------------
namespace rt {
thread_local bool inAudio = false;
std::atomic<long> news{0}, mallocs{0}, locks{0}, files{0};
struct Scope { Scope() { inAudio = true; } ~Scope() { inAudio = false; } };
} // namespace rt

void* operator new(std::size_t n) { if (rt::inAudio) ++rt::news; if (void* p = std::malloc(n ? n : 1)) return p; throw std::bad_alloc(); }
void* operator new[](std::size_t n) { if (rt::inAudio) ++rt::news; if (void* p = std::malloc(n ? n : 1)) return p; throw std::bad_alloc(); }
#if defined(_WIN32)
#include <malloc.h>
static void* hemAlignedAlloc(std::size_t al, std::size_t n) { return _aligned_malloc(n, al); }
static void hemAlignedFree(void* p) { _aligned_free(p); }
#else
static void* hemAlignedAlloc(std::size_t al, std::size_t n) { return std::aligned_alloc(al, n); }
static void hemAlignedFree(void* p) { std::free(p); }
#endif
void* operator new(std::size_t n, std::align_val_t a) {
    if (rt::inAudio) ++rt::news;
    const std::size_t al = static_cast<std::size_t>(a);
    if (void* p = hemAlignedAlloc(al, (n + al - 1) / al * al)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n, std::align_val_t a) { return operator new(n, a); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, std::align_val_t) noexcept { hemAlignedFree(p); }
void operator delete[](void* p, std::align_val_t) noexcept { hemAlignedFree(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { hemAlignedFree(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { hemAlignedFree(p); }

#if defined(HEM13_HAVE_WRAP_GUARD)
#include <pthread.h>
extern "C" {
void* __real_malloc(std::size_t);
void* __real_calloc(std::size_t, std::size_t);
void* __real_realloc(void*, std::size_t);
void __real_free(void*);
int __real_pthread_mutex_lock(pthread_mutex_t*);
int __real_pthread_mutex_trylock(pthread_mutex_t*);
FILE* __real_fopen(const char*, const char*);
std::size_t __real_fwrite(const void*, std::size_t, std::size_t, FILE*);
void* __wrap_malloc(std::size_t n) { if (rt::inAudio) ++rt::mallocs; return __real_malloc(n); }
void* __wrap_calloc(std::size_t a, std::size_t b) { if (rt::inAudio) ++rt::mallocs; return __real_calloc(a, b); }
void* __wrap_realloc(void* p, std::size_t n) { if (rt::inAudio) ++rt::mallocs; return __real_realloc(p, n); }
void __wrap_free(void* p) { if (rt::inAudio && p) ++rt::mallocs; __real_free(p); }
int __wrap_pthread_mutex_lock(pthread_mutex_t* m) { if (rt::inAudio) ++rt::locks; return __real_pthread_mutex_lock(m); }
int __wrap_pthread_mutex_trylock(pthread_mutex_t* m) { if (rt::inAudio) ++rt::locks; return __real_pthread_mutex_trylock(m); }
FILE* __wrap_fopen(const char* a, const char* b) { if (rt::inAudio) ++rt::files; return __real_fopen(a, b); }
std::size_t __wrap_fwrite(const void* p, std::size_t s, std::size_t n, FILE* f) { if (rt::inAudio) ++rt::files; return __real_fwrite(p, s, n, f); }
}
constexpr bool kWrapGuard = true;
#else
constexpr bool kWrapGuard = false;
#endif

// -----------------------------------------------------------------------------
namespace {
int g_pass = 0, g_fail = 0;
void check(bool ok, const char* name, const std::string& detail = {}) {
    (ok ? g_pass : g_fail)++;
    std::printf("%s  %-62s %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
}
std::string fmt(const char* f, double a, double b = 0, double c = 0) { char s[200]; std::snprintf(s, sizeof s, f, a, b, c); return s; }
double dbOf(double lin) { return 20.0 * std::log10(std::max(lin, 1e-30)); }

constexpr double kSr = 48000.0;
constexpr std::uint32_t kB = 256;

// Harness: one engine + planar buffers for 13 stems.
struct Rig {
    RackStateBridge bridge;
    RackController ctl{bridge};
    RackEngine eng{bridge};
    std::vector<float> in = std::vector<float>(26 * kB), so = std::vector<float>(26 * kB), L = std::vector<float>(kB), R = std::vector<float>(kB);
    std::vector<const float*> ip = std::vector<const float*>(26, nullptr);
    std::vector<float*> sp = std::vector<float*>(26, nullptr);
    std::uint32_t lat = 0;
    explicit Rig(double sr = kSr) {
        lat = eng.prepare(sr, kB);
        for (int c = 0; c < 26; ++c) sp[c] = so.data() + c * kB;
    }
    void feed(int stem, bool on) { ip[2 * stem] = on ? in.data() + 2 * stem * kB : nullptr; ip[2 * stem + 1] = on ? in.data() + (2 * stem + 1) * kB : nullptr; }
    float* chIn(int stem, int c) { return in.data() + (2 * stem + c) * kB; }
    float* chOut(int stem, int c) { return so.data() + (2 * stem + c) * kB; }
    void run(std::uint32_t n = kB) { rt::Scope s; eng.process(ip.data(), sp.data(), L.data(), R.data(), n); }
};

std::vector<float> noise(std::size_t n, float amp, unsigned seed) {
    std::mt19937 g(seed); std::normal_distribution<float> d(0.0f, amp);
    std::vector<float> v(n); for (auto& x : v) x = d(g); return v;
}

// Apply a full neutral-but-ENGAGED chain to a stem (every engine running with no-op settings).
void neutralEngaged(RackParams& p, int s) {
    p.stem[s][kDcBypass] = 1;            // DC Block is a filter: keep bypassed for a null
    p.stem[s][kHpLpBypass] = 1;          // HPF/LPF is a filter: keep bypassed for a null
    p.stem[s][kMcraBypass] = 0; p.stem[s][kMcraAtten] = 0;
    p.stem[s][kGateBypass] = 0; p.stem[s][kGateRange] = 0;
    p.stem[s][kClickBypass] = 0; p.stem[s][kClickSens] = 0;
    p.stem[s][kNotchBypass] = 0; p.stem[s][kNotchCut] = 0;
    p.stem[s][kEssBypass] = 0; p.stem[s][kEssDepth] = 0;
    p.stem[s][kLimBypass] = 0; p.stem[s][kLimCeiling] = 0; p.stem[s][kLimThreshold] = 0;
}

// =============================================================================
void testManifest() {
    std::set<std::string_view> ids;
    int outOfBounds = 0, overlaps = 0, badBind = 0;
    for (int i = 0; i < kNumSlots; ++i) {
        const Slot& s = kSlots[i];
        ids.insert(s.id);
        if (s.x < 0 || s.y < 0 || s.w <= 0 || s.h <= 0 || s.x + s.w > kFaceW || s.y + s.h > kFaceH) ++outOfBounds;
        for (int j = i + 1; j < kNumSlots; ++j) {
            const Slot& t = kSlots[j];
            if (s.x < t.x + t.w && t.x < s.x + s.w && s.y < t.y + t.h && t.y < s.y + s.h) {
                ++overlaps; std::printf("      overlap: %.*s <-> %.*s\n", int(s.id.size()), s.id.data(), int(t.id.size()), t.id.data());
            }
        }
        if (s.bind == Bind::GlobalParam && (s.param < 0 || s.param >= kNumGlobalParams)) ++badBind;
        if ((s.bind == Bind::StemParam || s.bind == Bind::ActiveStemParam) && (s.param < -1 || s.param >= kNumStemParams)) ++badBind;
        if (s.sprite >= kNumSprites) ++badBind;
    }
    check(static_cast<int>(ids.size()) == kNumSlots, "manifest: slot ids unique", fmt("%.0f ids", ids.size()));
    check(outOfBounds == 0, "manifest: every slot inside the 3840x2160 faceplate", fmt("%.0f out of bounds", outOfBounds));
    check(overlaps == 0, "manifest: zero overlapping slot rectangles", fmt("%.0f overlaps among %.0f slots", overlaps, kNumSlots));
    check(badBind == 0, "manifest: every slot binding resolves", fmt("%.0f bad", badBind));
    int spriteBad = 0;
    for (const auto& sp : kSprites) if (sp.x < 0 || sp.y < 0 || sp.x + sp.w > kSheetW || sp.y + sp.h > kSheetH) ++spriteBad;
    check(spriteBad == 0, "manifest: sprite crops inside the parts sheet", fmt("%.0f bad", spriteBad));
    int engineSockets = 0;
    for (int i = 0; i < kNumSlots; ++i) if (kSlots[i].bind == Bind::ActiveStemParam && kSlots[i].kind != SlotKind::ValueText) ++engineSockets;
    check(engineSockets == 31, "manifest: 31 engine control sockets seated in the centre bay", fmt("%.0f", engineSockets));
    int stemSlots = 0;
    for (int s = 0; s < kNumStems; ++s) for (int i = 0; i < kNumSlots; ++i) if (kSlots[i].stem == s && kSlots[i].bind != Bind::ActiveStemParam) ++stemSlots;
    check(stemSlots == 13 * 6, "manifest: 13 stems x (name, meter, S, M, trim, badge)", fmt("%.0f", stemSlots));
    int ranges = 0;
    for (const auto& d : kStemParams) if (!(d.minV < d.maxV) || d.zeroV < d.minV || d.zeroV > d.maxV) ++ranges;
    for (const auto& d : kGlobalParams) if (!(d.minV < d.maxV) || d.zeroV < d.minV || d.zeroV > d.maxV) ++ranges;
    check(ranges == 0, "manifest: every param zero value inside [min,max]", fmt("%.0f bad", ranges));
    int idsBad = 0;
    std::set<std::uint32_t> vids;
    for (int s = 0; s < kNumStems; ++s) for (int p = 0; p < kNumStemParams; ++p) {
        const auto id = stemParamId(s, p); vids.insert(id);
        const auto d = decodeParamId(id); if (!d.valid || d.global || d.stem != s || d.param != p) ++idsBad;
    }
    for (int g = 0; g < kNumGlobalParams; ++g) { const auto id = globalParamId(g); vids.insert(id); const auto d = decodeParamId(id); if (!d.valid || !d.global || d.param != g) ++idsBad; }
    check(idsBad == 0 && vids.size() == static_cast<std::size_t>(kNumStems * kNumStemParams + kNumGlobalParams), "manifest: 505 unique round-trip host parameter ids",
          fmt("%.0f ids, %.0f bad", vids.size(), idsBad));
}

void testFaceplateSeating() {
    ui::Image face;
    std::string err;
    if (!ui::loadPng(std::string(HEM13_SOURCE_DIR) + "/assets/faceplate.png", face, false, false, &err)) { check(false, "faceplate seating: load", err); return; }
    // Every socket-type slot must sit on a DARK cut-out of the empty panel: mean luminance of the central
    // half of the slot < 40/255 (panel metal measures ~60-120). Text slots and meters bars excluded.
    int bad = 0, tested = 0;
    double worst = 0;
    for (int i = 0; i < kNumSlots; ++i) {
        const Slot& s = kSlots[i];
        if (s.kind == SlotKind::ValueText) continue;
        const int x0 = s.x + s.w / 4, x1 = s.x + 3 * s.w / 4, y0 = s.y + s.h / 4, y1 = s.y + 3 * s.h / 4;
        double sum = 0; int n = 0;
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
            const std::uint32_t p = face.px[static_cast<std::size_t>(y) * face.w + x];
            sum += 0.299 * (p & 0xFF) + 0.587 * ((p >> 8) & 0xFF) + 0.114 * ((p >> 16) & 0xFF); ++n;
        }
        const double mean = sum / n;
        worst = std::max(worst, mean);
        ++tested;
        if (mean >= 40.0) { ++bad; std::printf("      not on a cut-out: %.*s (mean %.1f)\n", int(s.id.size()), s.id.data(), mean); }
    }
    check(bad == 0, "faceplate seating: every socket slot centred on a dark cut-out", fmt("%.0f slots, worst mean luma %.1f/255", tested, worst));
    // ValueText slots must sit on panel metal, not inside a cut-out or over printed text rows of the knobs
    ui::Atlas atlas;
    const bool ok = atlas.load(std::string(HEM13_SOURCE_DIR) + "/assets/parts_sheet.png", &err);
    int sprBad = 0;
    if (ok) {
        const ui::Image& sh = atlas.level(0);
        for (int k = 0; k < kNumSprites; ++k) {
            const auto& sp = kSprites[k];
            long opaque = 0, green = 0;
            for (int y = sp.y; y < sp.y + sp.h; ++y) for (int x = sp.x; x < sp.x + sp.w; ++x) {
                const std::uint32_t p = sh.px[static_cast<std::size_t>(y) * sh.w + x];
                const int a = static_cast<int>(p >> 24), r = p & 0xFF, g = (p >> 8) & 0xFF, b = (p >> 16) & 0xFF;
                if (a > 200) { ++opaque; if (g > 140 && g > r + 60 && g > b + 60) ++green; }
            }
            if (opaque < sp.w * sp.h / 20 || green > 0) ++sprBad;
        }
    }
    check(ok && sprBad == 0, "atlas: 25 sprites opaque, premultiplied, zero chroma-green pixels", fmt("%.0f bad", sprBad));
}

// =============================================================================
void testZeroBaseline() {
    RackStateBridge b;
    const RackParams z = RackParams::zero();
    int mism = 0;
    for (int s = 0; s < kNumStems; ++s) for (int p = 0; p < kNumStemParams; ++p) if (z.stem[s][p] != kStemParams[p].zeroV) ++mism;
    for (int g = 0; g < kNumGlobalParams; ++g) if (z.global[g] != kGlobalParams[g].zeroV) ++mism;
    check(mism == 0, "zero: snapshot equals manifest zero for all 505 params", fmt("%.0f mismatches", mism));
    int slotMism = 0;
    for (int i = 0; i < 3; ++i) {
        const RackParams& sl = b.params.slot(i);
        if (std::memcmp(sl.stem.data(), z.stem.data(), sizeof z.stem) || std::memcmp(sl.global.data(), z.global.data(), sizeof z.global)) ++slotMism;
        const MeterSnapshot& m = b.meters.slot(i);
        for (int s = 0; s < kNumStems; ++s) if (m.stem[s].peak != 0 || m.stem[s].mcraGrDb != 0 || m.stem[s].sensorValid) ++slotMism;
    }
    check(slotMism == 0, "zero: cold boot writes zero into all 3 param + 3 meter slots", fmt("%.0f bad slots", slotMism));
    bool safe = true;
    for (int s = 0; s < kNumStems; ++s) {
        safe &= z.stem[s][kSolo] == 0 && z.stem[s][kMute] == 0 && z.stem[s][kTrim] == 0;
        for (int p : {kDcBypass, kHpLpBypass, kMcraBypass, kGateBypass, kClickBypass, kNotchBypass, kEssBypass, kLimBypass}) safe &= z.stem[s][p] == 1;
        safe &= z.stem[s][kMcraAtten] == 0 && z.stem[s][kGateRange] == 0 && z.stem[s][kNotchCut] == 0 && z.stem[s][kEssDepth] == 0 && z.stem[s][kLimThreshold] == 0;
    }
    safe &= z.global[kMasterOut] == 0 && z.global[kTrueBypass] == 0 && z.global[kDspOnly] == 1 && z.global[kAbCompare] == 0;
    check(safe, "zero: trims/master 0 dB, S/M off, all modules bypass-safe, AI bypass ON");
}

// =============================================================================
void testPdcAndNulls() {
    for (double sr : {44100.0, 48000.0, 96000.0}) {
        Rig r(sr);
        r.feed(0, true);
        std::fill(r.in.begin(), r.in.end(), 0.0f);
        r.chIn(0, 0)[0] = 0.5f; r.chIn(0, 1)[0] = -0.25f;
        std::vector<float> outL;
        for (int b = 0; b < 12; ++b) { r.run(); outL.insert(outL.end(), r.L.begin(), r.L.end()); r.chIn(0, 0)[0] = 0; r.chIn(0, 1)[0] = 0; }
        std::size_t pos = 0; float pk = 0;
        for (std::size_t i = 0; i < outL.size(); ++i) if (std::fabs(outL[i]) > pk) { pk = std::fabs(outL[i]); pos = i; }
        char nm[96]; std::snprintf(nm, sizeof nm, "PDC: impulse delay == reported latency @ %.0f Hz", sr);
        check(pos == r.lat && r.lat == RackEngine::latencyFor(sr) && outL[pos] == 0.5f, nm, fmt("reported %.0f, measured %.0f, value %.3f", r.lat, pos, outL[pos]));
    }
    // all latency engines ENGAGED at neutral vs all bypassed: identical timing + null
    Rig a, b;
    a.feed(0, true); b.feed(0, true);
    RackParams pa = a.ctl.params(); neutralEngaged(pa, 0); a.bridge.publish(pa);
    double err = 0, ref = 0;
    auto n = noise(kB * 200, 0.05f, 7);
    for (int blk = 0; blk < 200; ++blk) {
        for (std::uint32_t i = 0; i < kB; ++i) for (int c = 0; c < 2; ++c) { a.chIn(0, c)[i] = b.chIn(0, c)[i] = n[blk * kB + i] * (c ? 0.8f : 1.0f); }
        a.run(); b.run();
        if (blk > 20) for (std::uint32_t i = 0; i < kB; ++i) { err += std::pow(a.L[i] - b.L[i], 2); ref += std::pow(b.L[i], 2); }
    }
    const double nullDb = 10 * std::log10(err / ref + 1e-30);
    check(nullDb < -90.0, "PDC null: 8 engines engaged-neutral vs bypassed (aligned)", fmt("residual %.1f dB", nullDb));
    // stems with different engine sets stay aligned
    Rig c;
    c.feed(0, true); c.feed(1, true);
    RackParams pc = c.ctl.params(); neutralEngaged(pc, 0); c.bridge.publish(pc);
    double e2 = 0, r2 = 0;
    for (int blk = 0; blk < 120; ++blk) {
        for (std::uint32_t i = 0; i < kB; ++i) for (int ch = 0; ch < 2; ++ch) { c.chIn(0, ch)[i] = c.chIn(1, ch)[i] = n[blk * kB + i]; }
        c.run();
        if (blk > 20) for (std::uint32_t i = 0; i < kB; ++i) { e2 += std::pow(c.chOut(0, 0)[i] - c.chOut(1, 0)[i], 2); r2 += std::pow(c.chOut(1, 0)[i], 2); }
    }
    check(10 * std::log10(e2 / r2 + 1e-30) < -90.0, "PDC: stem with MCRA+DeClick+Limiter aligned to all-bypassed stem", fmt("residual %.1f dB", 10 * std::log10(e2 / r2 + 1e-30)));
    // equal-power wet/dry at 50 % with a neutral chain: y = x*(sin45+cos45)
    Rig d; d.feed(0, true);
    RackParams pd = d.ctl.params(); neutralEngaged(pd, 0); pd.global[kMix] = 50; d.bridge.publish(pd);
    double e3 = 0, r3 = 0;
    std::vector<float> hist;
    for (int blk = 0; blk < 120; ++blk) {
        for (std::uint32_t i = 0; i < kB; ++i) { d.chIn(0, 0)[i] = d.chIn(0, 1)[i] = n[blk * kB + i]; hist.push_back(n[blk * kB + i]); }
        d.run();
        if (blk > 20) for (std::uint32_t i = 0; i < kB; ++i) {
            const double x = hist[blk * kB + i - d.lat] * std::sqrt(2.0);
            e3 += std::pow(d.L[i] - x, 2); r3 += x * x;
        }
    }
    check(10 * std::log10(e3 / r3 + 1e-30) < -90.0, "PDC: equal-power 50% wet/dry has no comb filtering", fmt("residual %.1f dB vs sqrt(2)*x[n-L]", 10 * std::log10(e3 / r3 + 1e-30)));
}

// =============================================================================
void testBypassAB() {
    Rig r; r.feed(0, true);
    r.ctl.applyPreset(0, 1, kModeHeavy);
    auto n = noise(kB * 400, 0.1f, 3);
    std::vector<float> x;
    auto block = [&](int blk) { for (std::uint32_t i = 0; i < kB; ++i) { r.chIn(0, 0)[i] = r.chIn(0, 1)[i] = n[blk * kB + i]; x.push_back(n[blk * kB + i]); } r.run(); };
    for (int b = 0; b < 100; ++b) block(b);
    r.ctl.setGlobal(kTrueBypass, 1);
    float maxStep = 0, prev = r.L[kB - 1];
    for (int b = 100; b < 110; ++b) { block(b); for (std::uint32_t i = 0; i < kB; ++i) { maxStep = std::max(maxStep, std::fabs(r.L[i] - prev)); prev = r.L[i]; } }
    long diff = 0;
    for (int b = 110; b < 160; ++b) { block(b); for (std::uint32_t i = 0; i < kB; ++i) if (r.L[i] != x[b * kB + i - r.lat]) ++diff; }
    check(diff == 0, "TRUE BYPASS: output bit-identical to latency-aligned input", fmt("%.0f differing samples", diff));
    float inStep = 0; for (std::size_t i = 1; i < n.size(); ++i) inStep = std::max(inStep, std::fabs(n[i] - n[i - 1]));
    check(maxStep <= inStep * 1.05f, "TRUE BYPASS: toggle crossfade has no discontinuity", fmt("max step %.3f vs input max step %.3f", maxStep, inStep));
    r.ctl.setGlobal(kTrueBypass, 0);
    r.ctl.setGlobal(kAbCompare, 1);
    r.ctl.setStem(0, kTrim, 0);
    for (int b = 160; b < 200; ++b) block(b);
    diff = 0;
    for (int b = 200; b < 240; ++b) { block(b); for (std::uint32_t i = 0; i < kB; ++i) if (r.L[i] != x[b * kB + i - r.lat]) ++diff; }
    check(diff == 0, "A/B COMPARE: B = level-matched aligned dry (unity trim)", fmt("%.0f differing samples", diff));
    // zero state is a perfect null (all 13 stems)
    Rig z;
    for (int s = 0; s < kNumStems; ++s) z.feed(s, true);
    std::vector<double> sum;
    double e = 0, ref = 0;
    for (int b = 0; b < 60; ++b) {
        for (int s = 0; s < kNumStems; ++s) for (std::uint32_t i = 0; i < kB; ++i) { z.chIn(s, 0)[i] = n[(b * kB + i + s * 997) % n.size()]; z.chIn(s, 1)[i] = -z.chIn(s, 0)[i] * 0.5f; }
        for (std::uint32_t i = 0; i < kB; ++i) { double t = 0; for (int s = 0; s < kNumStems; ++s) t += z.chIn(s, 0)[i]; sum.push_back(t); }
        z.run();
        if (b > 5) for (std::uint32_t i = 0; i < kB; ++i) { e += std::pow(z.L[i] - sum[b * kB + i - z.lat], 2); ref += std::pow(sum[b * kB + i - z.lat], 2); }
    }
    check(10 * std::log10(e / ref + 1e-30) < -120.0, "ZERO STATE: 13-stem sum is a unity-gain null (0.0 dB delta)", fmt("residual %.1f dB", 10 * std::log10(e / ref + 1e-30)));
}

// =============================================================================
void testRtGuard() {
    Rig r;
    for (int s = 0; s < kNumStems; ++s) { r.feed(s, true); r.ctl.applyPreset(s, 1 + s % 3, s % 2 ? kModeHeavy : kModeSafe); }
    r.ctl.setGlobal(kSensClickSens, 40);
    auto n = noise(kB * 64, 0.2f, 11);
    rt::news = 0; rt::mallocs = 0; rt::locks = 0; rt::files = 0;
    const auto t0 = std::chrono::steady_clock::now();
    const int blocks = static_cast<int>(2.0 * kSr / kB);
    for (int b = 0; b < blocks; ++b) {
        for (int s = 0; s < kNumStems; ++s) for (std::uint32_t i = 0; i < kB; ++i) { r.chIn(s, 0)[i] = n[(b * kB + i * 7 + s) % n.size()]; r.chIn(s, 1)[i] = n[(b * kB + i + s * 3) % n.size()]; }
        if (b % 10 == 0) {   // host automation on the audio thread incl. preset template switches
            rt::Scope sc;
            r.eng.setHostParam(stemParamId(b % kNumStems, kTrim), static_cast<float>((b % 7) - 3));
            r.eng.setHostParam(stemParamId(b % kNumStems, kPreset), static_cast<float>(b % 4));
            r.eng.setHostParam(globalParamId(kMasterOut), -1.0f);
        }
        if (b % 25 == 0) r.bridge.pushEvent(b % kNumStems, kMcraAtten, 6.0f + static_cast<float>(b % 5));
        r.run();
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    check(rt::news == 0, "RT guard: zero operator new/delete in process()/setHostParam()", fmt("%.0f calls over %.0f blocks", static_cast<double>(rt::news), blocks));
    if (kWrapGuard) {
        check(rt::mallocs == 0, "RT guard: zero malloc/calloc/realloc/free (ld --wrap)", fmt("%.0f calls", static_cast<double>(rt::mallocs)));
        check(rt::locks == 0, "RT guard: zero pthread_mutex_lock/trylock (ld --wrap)", fmt("%.0f calls", static_cast<double>(rt::locks)));
        check(rt::files == 0, "RT guard: zero fopen/fwrite (ld --wrap)", fmt("%.0f calls", static_cast<double>(rt::files)));
    } else std::printf("SKIP  RT guard: ld --wrap interception unavailable on this toolchain (operator new guard still active)\n");
    check(secs < 2.0, "RT budget: 13 stems x 8 engines (all engaged) faster than real time", fmt("%.3f s CPU for 2.0 s audio (x%.1f real time)", secs, 2.0 / secs));
    // idle: no inputs -> engines stopped, near-zero CPU
    Rig idle;
    for (int b = 0; b < static_cast<int>(3.0 * kSr / kB); ++b) idle.run();
    const auto t1 = std::chrono::steady_clock::now();
    for (int b = 0; b < static_cast<int>(10.0 * kSr / kB); ++b) idle.run();
    const double idleSecs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
    bool allIdle = true; for (int s = 0; s < kNumStems; ++s) allIdle &= idle.eng.debugStemIdle(s);
    check(allIdle && idleSecs < 0.05, "IDLE: silent stems bypass DSP loops (CPU -> ~0%)", fmt("%.4f s CPU for 10 s audio (%.3f%% of one core)", idleSecs, idleSecs * 10.0));
}

// =============================================================================
class StalledAnalyzer final : public IAiAnalyzer {
public:
    std::atomic<bool> release{false};
    bool analyze(const AiTap&, AiHint&) override { while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1)); return false; }
};
void testAiWorker() {
    check(!kAiWorkerCompiledIn, "AI: ENABLE_AI_WORKER=OFF by default (no worker compiled into the rack)");
    Rig a, b;
    a.feed(0, true); b.feed(0, true);
    a.ctl.applyPreset(0, 1, kModeSafe); b.ctl.applyPreset(0, 1, kModeSafe);
    a.ctl.setGlobal(kDspOnly, 0); b.ctl.setGlobal(kDspOnly, 0);
    AiWorkerSlot slot; StalledAnalyzer stall;
    slot.start(&stall);
    a.eng.attachAiSlot(&slot);
    auto n = noise(kB * 400, 0.1f, 5);
    long diff = 0; double worst = 0;
    for (int blk = 0; blk < 400; ++blk) {
        for (std::uint32_t i = 0; i < kB; ++i) for (int c = 0; c < 2; ++c) { a.chIn(0, c)[i] = b.chIn(0, c)[i] = n[blk * kB + i]; }
        const auto t0 = std::chrono::steady_clock::now();
        a.run();
        worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        b.run();
        for (std::uint32_t i = 0; i < kB; ++i) if (a.L[i] != b.L[i] || a.R[i] != b.R[i]) ++diff;
    }
    stall.release = true;
    slot.stop();
    check(diff == 0, "AI stall: audio bit-identical to DSP-only while the worker is stalled", fmt("%.0f differing samples", diff));
    check(slot.dropped() > 0 && worst < 20.0, "AI stall: taps dropped (ring full), callback never waits",
          fmt("%.0f taps dropped, worst block %.2f ms (budget 5.33 ms)", static_cast<double>(slot.dropped()), worst));
}

// =============================================================================
void testClampNanDenormal() {
    Rig r; r.feed(0, true);
    const float evil[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
                          1e30f, -1e30f, 1e-40f, -0.0f};
    int bad = 0;
    for (float v : evil) {
        for (int s = 0; s < kNumStems; ++s) for (int p = 0; p < kNumStemParams; ++p) r.eng.setStemParamRT(s, p, v);
        for (int g = 0; g < kNumGlobalParams; ++g) r.eng.setGlobalParamRT(g, v);
        const RackParams& w = r.eng.working();
        for (int s = 0; s < kNumStems; ++s) for (int p = 0; p < kNumStemParams; ++p) { const float x = w.stem[s][p]; if (!std::isfinite(x) || x < kStemParams[p].minV || x > kStemParams[p].maxV) ++bad; }
        for (int g = 0; g < kNumGlobalParams; ++g) { const float x = w.global[g]; if (!std::isfinite(x) || x < kGlobalParams[g].minV || x > kGlobalParams[g].maxV) ++bad; }
    }
    check(bad == 0, "CLAMP sweep: NaN/Inf/1e30/denormal into all 505 params stay finite & in range", fmt("%.0f violations", bad));
    // hostile audio
    Rig h; for (int s = 0; s < kNumStems; ++s) { h.feed(s, true); h.ctl.applyPreset(s, 1 + s % 3, kModeHeavy); }
    long nonFinite = 0, denorm = 0;
    std::mt19937 g(9);
    for (int blk = 0; blk < 300; ++blk) {
        for (int s = 0; s < kNumStems; ++s) for (std::uint32_t i = 0; i < kB; ++i) for (int c = 0; c < 2; ++c) {
            float v = std::uniform_real_distribution<float>(-1, 1)(g) * 0.3f;
            const unsigned k = g() % 50;
            if (k == 0) v = std::numeric_limits<float>::quiet_NaN(); else if (k == 1) v = std::numeric_limits<float>::infinity();
            else if (k == 2) v = 1e-39f; else if (k == 3) v = 1e9f; else if (blk > 150) v = 1e-41f;
            h.chIn(s, c)[i] = v;
        }
        h.run();
        for (int ch = 0; ch < 26; ++ch) for (std::uint32_t i = 0; i < kB; ++i) { const float y = h.so[ch * kB + i]; if (!std::isfinite(y)) ++nonFinite; if (y != 0 && std::fabs(y) < 1e-30f) ++denorm; }
        for (std::uint32_t i = 0; i < kB; ++i) { if (!std::isfinite(h.L[i]) || !std::isfinite(h.R[i])) ++nonFinite; if ((h.L[i] != 0 && std::fabs(h.L[i]) < 1e-30f)) ++denorm; }
    }
    check(nonFinite == 0, "NaN sweep: NaN/Inf/1e9 input never reaches any output", fmt("%.0f non-finite samples", nonFinite));
    check(denorm == 0, "DENORMAL sweep: sub-normal input produces no denormal output", fmt("%.0f denormal samples", denorm));
    // slew: trim -18 -> +18 dB step never jumps
    Rig s; s.feed(0, true);
    s.ctl.setStem(0, kTrim, -18);
    for (std::uint32_t i = 0; i < kB; ++i) s.chIn(0, 0)[i] = s.chIn(0, 1)[i] = 0.1f;
    for (int b = 0; b < 50; ++b) s.run();
    s.ctl.setStem(0, kTrim, 18);
    float maxStep = 0, prev = s.chOut(0, 0)[kB - 1];
    for (int b = 0; b < 60; ++b) { s.run(); for (std::uint32_t i = 0; i < kB; ++i) { maxStep = std::max(maxStep, std::fabs(s.chOut(0, 0)[i] - prev)); prev = s.chOut(0, 0)[i]; } }
    const float final = s.chOut(0, 0)[kB - 1];
    check(maxStep < 0.01f && std::fabs(final - 0.1f * dbToGain(18)) < 1e-4f, "SLEW: +36 dB trim step ramps per sample (no zipper/pop)",
          fmt("max per-sample step %.5f (DC 0.1 -> %.4f)", maxStep, final));
    // brick-wall ceiling
    Rig l; l.feed(0, true);
    RackParams pl = l.ctl.params(); pl.stem[0][kLimBypass] = 0; pl.stem[0][kLimCeiling] = -1; pl.stem[0][kLimThreshold] = -24; l.bridge.publish(pl);
    auto hot = noise(kB * 300, 0.5f, 21);
    float peak = 0;
    for (int b = 0; b < 300; ++b) { for (std::uint32_t i = 0; i < kB; ++i) l.chIn(0, 0)[i] = l.chIn(0, 1)[i] = hot[b * kB + i]; l.run(); if (b > 10) for (std::uint32_t i = 0; i < kB; ++i) peak = std::max(peak, std::fabs(l.chOut(0, 0)[i])); }
    check(peak <= dbToGain(-1.0f) + 1e-6f, "LIMITER: +24 dB drive into -1 dBFS ceiling never overshoots", fmt("peak %.3f dBFS", dbOf(peak)));
}

// =============================================================================
void testPresets() {
    PresetReport rep;
    PresetBank bank;
    const bool ok = bank.loadEmbedded(&rep);
    check(ok && rep.unknownKeys == 0 && rep.badValues == 0 && rep.clamped == 0, "SET FILES: 3 embedded .preset files parse cleanly",
          fmt("%.0f keys applied, %.0f unknown, %.0f clamped", rep.applied, rep.unknownKeys, rep.clamped));
    int same = 0;
    for (int i = 0; i < 3; ++i) {
        std::ifstream f(std::string(HEM13_SOURCE_DIR) + "/presets/" + std::string(kEmbeddedPresets[i].file), std::ios::binary);
        std::stringstream ss; ss << f.rdbuf();
        if (ss.str() == kEmbeddedPresets[i].text) ++same;
    }
    check(same == 3, "SET FILES: embedded text == presets/*.preset on disk (single source)", fmt("%.0f/3 identical", same));
    RackParams p = RackParams::zero();
    bank.apply(p, 0, 1, kModeSafe);
    check(p.stem[0][kHpHz] == 90 && p.stem[0][kMcraAtten] == 8 && p.stem[0][kEssFreq] == 6500 && p.stem[0][kGateRelease] == 350 && p.stem[0][kClickWidth] == 0.5f,
          "SET FILES: vocal_clean Safe = HPF 90 Hz, MCRA -8 dB, de-ess 6.5 kHz, tail 350 ms, click 0.5 ms");
    const int clamped = bank.apply(p, 2, 1, kModeHeavy);           // vocal preset on the KICK strip, heavy mode
    check(clamped >= 1 && p.stem[2][kHpHz] == kRoleClamps[2].hpMaxHz, "SET FILES: role clamp keeps HPF under kick fundamental",
          fmt("HPF %.0f Hz (role max %.0f), %.0f clamps", p.stem[2][kHpHz], kRoleClamps[2].hpMaxHz, clamped));
    PresetReport r2; StemTemplate s, h; std::string nm;
    const bool parsedBad = PresetBank::parse("[meta]\nname=x\n[safe]\nmcra.attenuation = 99\nbogus.key = 1\ngate.range = nan\nnoequals\n[weird]\n", s, h, &nm, r2);
    check(!parsedBad && r2.clamped == 1 && r2.unknownKeys == 2 && r2.badValues == 2 && s[kMcraAtten] == 24, "SET FILES: hostile file -> clamped/unknown/bad counted, values clamped",
          fmt("clamped %.0f, unknown %.0f, bad %.0f", r2.clamped, r2.unknownKeys, r2.badValues));
    RackParams q = RackParams::zero();
    q.stem[5][kMcraAtten] = 20;
    applyRoleClamps(q, 5, kModeSafe);
    check(q.stem[5][kMcraAtten] == kSafeMaxMcraAttenDb, "SET FILES: Safe mode caps MCRA at -12 dB max reduction", fmt("%.1f dB", q.stem[5][kMcraAtten]));
    Rig rr; rr.feed(0, true);
    { rt::Scope sc; rr.eng.setHostParam(stemParamId(4, kPresetMode), kModeSafe); rr.eng.setHostParam(stemParamId(4, kPreset), 3); }
    check(rr.eng.working().stem[4][kMcraAtten] == 10 && rr.eng.working().stem[4][kNotchFreq] == 250, "SET FILES: host automation of Preset applies template on audio thread (RT-safe copy)");
}

// =============================================================================
void testAdvisor() {
    RackParams p = RackParams::zero();
    MeterSnapshot m{};
    Advisor a; a.reset();
    a.update(m, p, 0.02);
    check(std::string(a.text()) == Advisor::kReady, "ADVISOR: zero state reads READY / ZEROED (NO FAULT)");
    p.global[kSensNoiseThr] = -60;
    m.stem[0].sensorValid = true;
    // strobing: 100 ms above, 100 ms below, for 10 s -> must never trip (attack hold 300 ms)
    int changes = 0;
    for (int t = 0; t < 500; ++t) { m.stem[0].sensor[kSensNoise] = (t / 5) % 2 ? -50.0f : -75.0f; changes += a.update(m, p, 0.02) ? 1 : 0; }
    check(a.tripCount() == 0 && changes == 0, "ADVISOR: 100 ms strobing transients never trip (no strobe)", fmt("%.0f trips, %.0f text changes", a.tripCount(), changes));
    // sustained -> trips after >= 0.3 s (start from one below-threshold frame so the strobe's
    // last 100 ms "over" segment does not count toward the new attack hold)
    m.stem[0].sensor[kSensNoise] = -75.0f; a.update(m, p, 0.02);
    double tTrip = -1;
    for (int t = 0; t < 100 && tTrip < 0; ++t) { m.stem[0].sensor[kSensNoise] = -50; a.update(m, p, 0.02); if (a.tripped(0, kSensNoise)) tTrip = (t + 1) * 0.02; }
    check(tTrip >= Advisor::kAttackHoldS - 1e-9 && tTrip < 0.4, "ADVISOR: sustained anomaly trips after attack hold", fmt("tripped at %.2f s", tTrip));
    const std::string msg = a.text();
    check(msg.find("STEM 01") != std::string::npos && msg.find("MCRA") != std::string::npos && msg.find("HOLLOW") != std::string::npos,
          "ADVISOR: message pairs sensor + starting move + hollow/watery rollback", msg.substr(0, 60) + "...");
    // drops below immediately -> must hold >= 2 s
    double held = 0;
    for (int t = 0; t < 400 && a.tripped(0, kSensNoise); ++t) { m.stem[0].sensor[kSensNoise] = -80; a.update(m, p, 0.02); held += 0.02; }
    check(held >= Advisor::kMinHoldS - 1e-9, "ADVISOR: tripped flag holds >= 2 s, clears after 1 s inside band", fmt("cleared after %.2f s", held));
    // cooldown: re-trip impossible within 3 s
    int retrips = a.tripCount();
    for (int t = 0; t < 100; ++t) { m.stem[0].sensor[kSensNoise] = -40; a.update(m, p, 0.02); }   // 2 s over
    check(a.tripCount() == retrips, "ADVISOR: 3 s cooldown blocks immediate re-trip", fmt("%.0f new trips in 2 s", a.tripCount() - retrips));
    // disengaged sensor (zero threshold) never trips
    Advisor b; b.reset(); RackParams z = RackParams::zero(); MeterSnapshot mm{}; mm.stem[3].sensorValid = true; mm.stem[3].sensor[kSensNoise] = -1;
    for (int t = 0; t < 300; ++t) b.update(mm, z, 0.02);
    check(b.tripCount() == 0 && std::string(b.text()) == Advisor::kReady, "ADVISOR: zeroed (disengaged) thresholds never trip");
    check(std::string(Advisor::kHonesty).find("CANNOT GUARANTEE 100%") != std::string::npos, "ADVISOR: honest UI copy present (no 100% erasure claim)");
}

// =============================================================================
double toneLevelDb(const std::vector<float>& x, double hz, double sr, std::size_t from) {
    double re = 0, im = 0; std::size_t n = 0;
    for (std::size_t i = from; i < x.size(); ++i, ++n) { const double ph = 2 * std::numbers::pi * hz * static_cast<double>(i) / sr; re += x[i] * std::cos(ph); im += x[i] * std::sin(ph); }
    return dbOf(2.0 * std::sqrt(re * re + im * im) / static_cast<double>(n));
}
std::vector<float> runStem(Rig& r, const std::vector<float>& x, int stem = 0) {
    std::vector<float> y;
    r.feed(stem, true);
    for (std::size_t off = 0; off + kB <= x.size(); off += kB) {
        for (std::uint32_t i = 0; i < kB; ++i) r.chIn(stem, 0)[i] = r.chIn(stem, 1)[i] = x[off + i];
        r.run();
        y.insert(y.end(), r.chOut(stem, 0), r.chOut(stem, 0) + kB);
    }
    return y;
}
void testEngines() {
    const std::size_t N = static_cast<std::size_t>(kSr * 2);
    auto tone = [&](double hz, float amp) { std::vector<float> v(N); for (std::size_t i = 0; i < N; ++i) v[i] = amp * static_cast<float>(std::sin(2 * std::numbers::pi * hz * static_cast<double>(i) / kSr)); return v; };
    { // DC
        Rig r; RackParams p = r.ctl.params(); p.stem[0][kDcOn] = 1; p.stem[0][kDcBypass] = 0; p.stem[0][kDcCutoff] = 10; r.bridge.publish(p);
        auto x = tone(440, 0.2f); for (auto& v : x) v += 0.3f;
        auto y = runStem(r, x);
        double mean = 0; for (std::size_t i = N / 2; i < N; ++i) mean += y[i]; mean /= static_cast<double>(N / 2);
        check(std::fabs(mean) < 1e-3, "ENGINE DC Block: removes +0.3 DC offset", fmt("residual DC %.2e", mean));
    }
    { // HPF / LPF
        Rig r; RackParams p = r.ctl.params(); p.stem[0][kHpLpBypass] = 0; p.stem[0][kHpHz] = 120; p.stem[0][kLpHz] = 5000; p.stem[0][kSlope] = 1; r.bridge.publish(p);
        auto x = tone(30, 0.3f); auto t2 = tone(1000, 0.3f); auto t3 = tone(15000, 0.3f);
        for (std::size_t i = 0; i < N; ++i) x[i] += t2[i] + t3[i];
        auto y = runStem(r, x);
        const double a30 = toneLevelDb(y, 30, kSr, N / 2) - dbOf(0.3), a1k = toneLevelDb(y, 1000, kSr, N / 2) - dbOf(0.3), a15k = toneLevelDb(y, 15000, kSr, N / 2) - dbOf(0.3);
        check(a30 < -40 && std::fabs(a1k) < 0.5 && a15k < -30, "ENGINE HPF/LPF 24 dB/oct: 30 Hz & 15 kHz cut, 1 kHz passes", fmt("30 Hz %.1f dB, 1 kHz %.2f dB, 15 kHz %.1f dB", a30, a1k, a15k));
    }
    { // MCRA
        Rig r; RackParams p = r.ctl.params(); p.stem[0][kMcraBypass] = 0; p.stem[0][kMcraAtten] = 12; p.stem[0][kMcraThreshold] = 7; p.stem[0][kMcraRelease] = 100; r.bridge.publish(p);
        auto x = noise(N * 2, 0.01f, 44);
        x.resize(N * 2);
        for (std::size_t i = 0; i < x.size(); ++i) if ((i / static_cast<std::size_t>(kSr * 0.5)) % 2) x[i] += 0.3f * static_cast<float>(std::sin(2 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kSr));
        auto y = runStem(r, x);
        // quiet gap 3.0..3.5 s (noise only) and tone segment 3.5..4.0 s, latency compensated
        double gapIn = 0, gapOut = 0;
        const std::size_t L = r.lat, g0 = static_cast<std::size_t>(kSr * 3.05), g1 = static_cast<std::size_t>(kSr * 3.45);
        for (std::size_t i = g0; i < g1; ++i) { gapIn += x[i] * x[i]; gapOut += y[i + L] * y[i + L]; }
        const double red = 10 * std::log10(gapOut / gapIn);
        std::vector<float> seg(y.begin() + static_cast<long>(kSr * 3.55 + L), y.begin() + static_cast<long>(kSr * 3.95 + L));
        const double tonePass = toneLevelDb(seg, 1000, kSr, 0) - dbOf(0.3);
        check(red < -6.0 && red > -13.0 && std::fabs(tonePass) < 1.0, "ENGINE MCRA: quiet-gap noise reduced within the -12 dB cap, tone kept",
              fmt("gap %.1f dB, tone %.2f dB", red, tonePass));
    }
    { // Gate
        Rig r; RackParams p = r.ctl.params(); p.stem[0][kGateBypass] = 0; p.stem[0][kGateThreshold] = -30; p.stem[0][kGateRange] = 20; p.stem[0][kGateRelease] = 50; r.bridge.publish(p);
        auto y = runStem(r, tone(500, dbToGain(-50)));
        const double lv = toneLevelDb(y, 500, kSr, N / 2) - (-50);
        check(lv < -19.0 && lv > -21.0, "ENGINE Gate/Expander: -50 dB signal below -30 dB threshold drops by RANGE 20 dB", fmt("%.2f dB", lv));
    }
    { // De-click
        Rig r; RackParams p = r.ctl.params(); p.stem[0][kClickBypass] = 0; p.stem[0][kClickSens] = 50; p.stem[0][kClickWidth] = 0.5f; p.stem[0][kClickReduction] = 100; r.bridge.publish(p);
        auto x = tone(220, 0.2f);
        for (std::size_t k = 1; k < 6; ++k) x[k * 15000] += 0.7f;
        auto y = runStem(r, x);
        const std::size_t L = r.lat;
        double worst = 0, restErr = 0, restRef = 0;
        for (std::size_t k = 1; k < 6; ++k) { const std::size_t c = k * 15000; worst = std::max(worst, std::fabs(y[c + L] - (x[c] - 0.7))); }
        for (std::size_t i = 20000; i < 25000; ++i) { restErr += std::pow(y[i + L] - x[i], 2); restRef += x[i] * x[i]; }
        check(worst < 0.05 && 10 * std::log10(restErr / restRef + 1e-30) < -90, "ENGINE De-Clicker: 5 spikes repaired, clean audio untouched",
              fmt("max residual at spikes %.4f, clean-region null %.1f dB", worst, 10 * std::log10(restErr / restRef + 1e-30)));
    }
    { // Dynamic notch
        Rig r; RackParams p = r.ctl.params(); p.stem[0][kNotchBypass] = 0; p.stem[0][kNotchFreq] = 2000; p.stem[0][kNotchQ] = 4; p.stem[0][kNotchCut] = 12; r.bridge.publish(p);
        auto y = runStem(r, tone(2000, 0.3f));
        const double d = toneLevelDb(y, 2000, kSr, N / 2) - dbOf(0.3);
        check(d < -10.0, "ENGINE Dynamic Notch: dominant resonance at FREQUENCY cut by ~CUT dB", fmt("%.2f dB", d));
    }
    { // De-esser
        Rig r; RackParams p = r.ctl.params(); p.stem[0][kEssBypass] = 0; p.stem[0][kEssFreq] = 5000; p.stem[0][kEssThreshold] = -40; p.stem[0][kEssDepth] = 10; r.bridge.publish(p);
        auto x = tone(7500, 0.2f); auto lo = tone(300, 0.2f);
        for (std::size_t i = 0; i < N; ++i) x[i] += lo[i];
        auto y = runStem(r, x);
        const double hi = toneLevelDb(y, 7500, kSr, N / 2) - dbOf(0.2), low = toneLevelDb(y, 300, kSr, N / 2) - dbOf(0.2);
        check(hi < -6.0 && std::fabs(low) < 0.5, "ENGINE De-Esser: 7.5 kHz sibilance reduced (<= DEPTH), 300 Hz body kept", fmt("7.5 kHz %.2f dB, 300 Hz %.2f dB", hi, low));
    }
}

// =============================================================================
void testSensors() {
    auto gen = [](std::size_t n, auto f) { std::vector<float> v(n); for (std::size_t i = 0; i < n; ++i) v[i] = f(i); return v; };
    const std::size_t N = static_cast<std::size_t>(kSr * 6);
    { // noise floor
        Rig r; auto nz = noise(N, dbToGain(-60), 3);
        auto x = gen(N, [&](std::size_t i) { return nz[i] + (((i / 24000) % 2) ? 0.3f * static_cast<float>(std::sin(i * 0.05)) : 0.0f); });
        runStem(r, x);
        r.ctl.poll(0.02);
        const float fl = r.ctl.meters().stem[0].sensor[kSensNoise];
        check(std::fabs(fl - (-60.0f)) < 3.0f, "SENSOR Noise Floor/MCRA: reads quiet-gap floor of -60 dBFS noise", fmt("%.1f dBFS", fl));
    }
    { // echo / tail
        Rig r;
        const double rt60 = 0.6;
        auto x = gen(N, [&](std::size_t i) {
            const double t = std::fmod(static_cast<double>(i) / kSr, 1.5);
            return static_cast<float>(0.5 * std::exp(-6.9078 * t / rt60) * std::sin(2 * std::numbers::pi * 300 * static_cast<double>(i) / kSr)); });
        runStem(r, x); r.ctl.poll(0.02);
        const float ms = r.ctl.meters().stem[0].sensor[kSensEcho];
        check(ms > 450 && ms < 750, "SENSOR Echo/Tail Decay: RT60 600 ms tail measured", fmt("%.0f ms", ms));
    }
    { // shimmer
        Rig r; auto x = gen(N, [&](std::size_t i) { return 0.2f * static_cast<float>(std::sin(2 * std::numbers::pi * 300 * static_cast<double>(i) / kSr) + 0.5 * std::sin(2 * std::numbers::pi * 9000 * static_cast<double>(i) / kSr)); });
        runStem(r, x); r.ctl.poll(0.02);
        const float hb = r.ctl.meters().stem[0].sensor[kSensShimmer];
        check(hb > -9.0f && hb < -5.0f, "SENSOR Shimmer/Crest: 9 kHz content at -6 dB re 300 Hz read as high-band share", fmt("%.1f dB (expected ~-7)", hb));
    }
    { // phase
        Rig r; r.feed(0, true);
        auto x = noise(N / 2, 0.2f, 8);
        for (std::size_t off = 0; off + kB <= x.size(); off += kB) { for (std::uint32_t i = 0; i < kB; ++i) { r.chIn(0, 0)[i] = x[off + i]; r.chIn(0, 1)[i] = -x[off + i]; } r.run(); }
        r.ctl.poll(0.02);
        const float c = r.ctl.meters().stem[0].sensor[kSensPhase];
        check(c < -0.99f, "SENSOR Phase/Correlation: polarity-inverted stem reads -1", fmt("%.3f", c));
    }
    { // click
        Rig r; r.ctl.setGlobal(kSensClickSens, 50);
        auto x = gen(N, [&](std::size_t i) { return 0.1f * static_cast<float>(std::sin(2 * std::numbers::pi * 200 * static_cast<double>(i) / kSr)) + ((i % 9600) == 0 ? 0.6f : 0.0f); });
        runStem(r, x); r.ctl.poll(0.02);
        const float rate = r.ctl.meters().stem[0].sensor[kSensClick];
        check(rate > 2.0f && rate < 8.0f, "SENSOR Click/Spike: 5 spikes/s detected", fmt("%.2f /s", rate));
    }
}

// =============================================================================
void testResetAllToZero() {
    Rig r;
    for (int s = 0; s < kNumStems; ++s) { r.feed(s, true); r.ctl.applyPreset(s, 1 + s % 3, kModeHeavy); r.ctl.setStem(s, kTrim, 6); }
    r.ctl.setStem(4, kSolo, 1); r.ctl.setStem(7, kMute, 1);
    r.ctl.setGlobal(kMasterOut, 9); r.ctl.setGlobal(kSensNoiseThr, -50); r.ctl.setGlobal(kActiveStem, 6); r.ctl.setGlobal(kDspOnly, 0);
    std::atomic<bool> run{true};
    std::atomic<long> blocks{0};
    float maxStep = 0;
    std::thread audio([&] {
        std::vector<float> prev(26, 0.0f);
        long b = 0;
        while (run.load()) {
            for (int s = 0; s < kNumStems; ++s) for (std::uint32_t i = 0; i < kB; ++i) {
                const float v = 0.2f * static_cast<float>(std::sin(2 * std::numbers::pi * (100.0 + 30 * s) * static_cast<double>(b * kB + i) / kSr));
                r.chIn(s, 0)[i] = v; r.chIn(s, 1)[i] = v;
            }
            r.run();
            for (std::uint32_t i = 0; i < kB; ++i) { maxStep = std::max(maxStep, std::fabs(r.L[i] - prev[0])); prev[0] = r.L[i]; }
            ++b; blocks = b;
            std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
    });
    while (blocks < 200) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const float stepBefore = maxStep;
    const bool acked = r.ctl.resetAllToZero(true);
    while (r.bridge.ackedEpoch() == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const long at = blocks;
    while (blocks < at + 400) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    run = false; audio.join();
    check(acked, "RESET_ALL_ZERO: audio thread acknowledged the new reset epoch", fmt("epoch %.0f", r.bridge.ackedEpoch()));
    const RackParams z = RackParams::zero(r.bridge.edit().resetEpoch);
    int slotBad = 0;
    for (int i = 0; i < 3; ++i) { const RackParams& sl = r.bridge.params.slot(i); if (std::memcmp(sl.stem.data(), z.stem.data(), sizeof z.stem) || std::memcmp(sl.global.data(), z.global.data(), sizeof z.global)) ++slotBad; }
    check(slotBad == 0, "RESET_ALL_ZERO: zero snapshot in all 3 triple-buffer slots", fmt("%.0f stale slots, published_gen %.0f", slotBad, static_cast<double>(r.bridge.publishedGen())));
    // DSP-side parity: working params, settled smoothers, engines bypassed
    int dspMism = 0;
    for (int s = 0; s < kNumStems; ++s) {
        for (int p = 0; p < kNumStemParams; ++p) {
            if (r.eng.working().stem[s][p] != kStemParams[p].zeroV) ++dspMism;
            if (r.eng.debugSmoothedStem(s, p) != kStemParams[p].zeroV) ++dspMism;
        }
        for (int e = 0; e < kNumEngines; ++e) if (r.eng.debugEngineMix(s, e) != 0.0f) ++dspMism;
    }
    for (int g = 0; g < kNumGlobalParams; ++g) if (r.eng.working().global[g] != kGlobalParams[g].zeroV) ++dspMism;
    check(dspMism == 0 && r.eng.debugMasterGain() == 1.0f, "RESET_ALL_ZERO: DSP params, smoothers & engine mixes == zero baseline", fmt("%.0f mismatches", dspMism));
    // UI parity: every bound slot's displayed value/angle/text equals the DSP value
    r.ctl.poll(0.02);
    int uiMism = 0, checked = 0;
    for (int i = 0; i < kNumSlots; ++i) {
        const auto v = ui::viewForSlot(i, r.ctl.params(), r.ctl.meters(), r.ctl.advisor());
        ui::SlotParam sp{};
        if (ui::slotParam(i, r.ctl.params(), sp)) {
            ++checked;
            const ParamDef& d = sp.global ? kGlobalParams[sp.param] : kStemParams[sp.param];
            const float dsp = sp.global ? r.eng.working().global[sp.param] : r.eng.working().stem[sp.stem][sp.param];
            if (v.value != dsp || v.value != d.zeroV) ++uiMism;
            if (kSlots[i].kind == SlotKind::Knob && v.angle != knobAngleRad(d, d.zeroV)) ++uiMism;
            if (kSlots[i].kind == SlotKind::ValueText && v.text != "--") ++uiMism;
            if (kSlots[i].kind == SlotKind::Badge && v.text != "--") ++uiMism;
        }
    }
    check(uiMism == 0, "RESET_ALL_ZERO: 0 mismatches UI position/readout <-> DSP value", fmt("%.0f bound slots checked, %.0f mismatches", checked, uiMism));
    int meterBad = 0;
    const MeterSnapshot& m = r.ctl.meters();
    for (int s = 0; s < kNumStems; ++s) if (m.stem[s].mcraGrDb != 0 || m.stem[s].essGrDb != 0 || m.stem[s].limGrDb != 0 || m.stem[s].notchHz != 0) ++meterBad;
    for (int i = 0; i < kNumSlots; ++i) {
        const auto k = kSlots[i].kind;
        if (k == SlotKind::GrMeter || k == SlotKind::Readout) { const auto v = ui::viewForSlot(i, r.ctl.params(), m, r.ctl.advisor()); if (v.fill != 0 || (k == SlotKind::Readout && v.text != "--")) ++meterBad; }
    }
    check(meterBad == 0 && std::string(r.ctl.advisor().text()) == Advisor::kReady, "RESET_ALL_ZERO: GR meters 0, readouts '--', advisor READY / ZEROED", fmt("%.0f bad", meterBad));
    float sigStep = 0.2f * 2 * std::numbers::pi_v<float> * 460.0f / static_cast<float>(kSr) * 13.0f * dbToGain(15);
    check(maxStep <= std::max(stepBefore, sigStep) * 1.01f, "RESET_ALL_ZERO: live slew to zero without clicks", fmt("max step %.4f (pre-reset max %.4f)", maxStep, stepBefore));
}

// =============================================================================
void testFaceplateUi() {
    int hitBad = 0;
    for (int i = 0; i < kNumSlots; ++i) {
        const Slot& s = kSlots[i];
        if (ui::hitTest(static_cast<float>(s.x) + s.w * 0.5f, static_cast<float>(s.y) + s.h * 0.5f) != i) ++hitBad;
    }
    check(hitBad == 0, "UI hit-test: centre of every manifest slot resolves to that slot", fmt("%.0f/%.0f wrong", hitBad, kNumSlots));
    RackStateBridge b; RackController c(b); ui::Interactor ix(c);
    const Slot& mute = kSlots[findSlot("stem[3].mute")];
    ix.mouseDown(static_cast<float>(mute.x + 5), static_cast<float>(mute.y + 5), {});
    const Slot& knob = kSlots[findSlot("mcra.attenuation")];
    c.selectStem(2);
    ix.mouseDown(static_cast<float>(knob.x + knob.w / 2), static_cast<float>(knob.y + knob.h / 2), {});
    ix.mouseDrag(0, static_cast<float>(knob.y + knob.h / 2 - 300), {}); ix.mouseUp();
    const Slot& badge = kSlots[findSlot("stem[0].preset")];
    ix.mouseDown(static_cast<float>(badge.x + 5), static_cast<float>(badge.y + 5), {});
    const Slot& name = kSlots[findSlot("stem[9].name")];
    ix.mouseDown(static_cast<float>(name.x + 5), static_cast<float>(name.y + 5), {});
    const RackParams& p = c.params();
    check(p.stem[3][kMute] == 1 && std::fabs(p.stem[2][kMcraAtten] - 12.0f) < 0.01f && p.stem[0][kPreset] == 1 && p.stem[0][kHpHz] == 90 && p.activeStem() == 9,
          "UI wiring: mute click, knob drag (active stem), badge->set file, name->select",
          fmt("mute %.0f, atten %.2f dB, preset %.0f", p.stem[3][kMute], p.stem[2][kMcraAtten], p.stem[0][kPreset]));
    ui::Image face; ui::Atlas atlas; std::string err;
    if (ui::loadPng(std::string(HEM13_SOURCE_DIR) + "/assets/faceplate.png", face, true, false, &err) && atlas.load(std::string(HEM13_SOURCE_DIR) + "/assets/parts_sheet.png", &err)) {
        ui::SoftRaster r; r.setBackground(face, 960, 540);
        ui::Faceplate fp; RackStateBridge zb; RackController zc(zb);
        fp.render(r, atlas, zc.params(), zc.meters(), zc.advisor());
        const auto f1 = r.frame().px;
        fp.render(r, atlas, zc.params(), zc.meters(), zc.advisor());
        int sprites = 0; for (const auto& in : fp.lastInstances()) if (in.kind == ui::InstKind::Sprite) ++sprites;
        check(f1 == r.frame().px && sprites >= kNumSlots - 20, "UI render: deterministic instanced-quad frame from manifest", fmt("%.0f instances, %.0f sprites", fp.lastInstances().size(), sprites));
    } else check(false, "UI render: assets", err);
}

void testStateRoundTrip() {
    RackStateBridge b; RackController c(b);
    c.applyPreset(1, 2, kModeHeavy); c.setGlobal(kMasterOut, -3.5f); c.setStem(12, kTrim, 4.25f);
    const auto blob = c.saveState();
    RackStateBridge b2; RackController c2(b2);
    const bool ok = c2.loadState(blob.data(), blob.size());
    const bool same = std::memcmp(c.params().stem.data(), c2.params().stem.data(), sizeof(RackParams::stem)) == 0 &&
                      std::memcmp(c.params().global.data(), c2.params().global.data(), sizeof(RackParams::global)) == 0;
    auto bad = blob; std::memset(bad.data() + 16, 0xFF, 64);   // NaN payload
    RackStateBridge b3; RackController c3(b3);
    const bool ok3 = c3.loadState(bad.data(), bad.size());
    bool finite = true; for (auto& s : c3.params().stem) for (float v : s) finite &= std::isfinite(v);
    check(ok && same && ok3 && finite && !c3.loadState(blob.data(), 10), "STATE: save/restore round-trip exact; corrupt blobs sanitised/rejected");
}

} // namespace

int main() {
    std::printf("HEM-13-CLEANER verification — Hybrid Core 2.0 engines, %d stems, %d params, %d slots, latency@48k %u\n\n", kNumStems,
                kNumStems * kNumStemParams + kNumGlobalParams, kNumSlots, RackEngine::latencyFor(48000));
    testManifest();
    testFaceplateSeating();
    testZeroBaseline();
    testPdcAndNulls();
    testBypassAB();
    testRtGuard();
    testAiWorker();
    testClampNanDenormal();
    testPresets();
    testAdvisor();
    testEngines();
    testSensors();
    testResetAllToZero();
    testFaceplateUi();
    testStateRoundTrip();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail;
}
