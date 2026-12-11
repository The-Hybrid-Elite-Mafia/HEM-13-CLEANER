// =============================================================================
//  HEM-13-CLEANER — Windows x64 standalone
//  * Faceplate window (manifest-driven software renderer, see src/win/)
//  * Up to 13 stereo WAV stems played live through the rack
//    (WASAPI shared / exclusive via Hybrid Core 2.0, ASIO when built with the SDK)
//  * Offline export: cleaned stems + master mix, float32 WAV, PDC-compensated
//  * RESET_ALL_ZERO (F5 / Ctrl+0), rack state save/load (.hem13), set files
//  100 % offline: no network, no telemetry.
//  Audio callback: no allocation, no locks, no I/O (stems are swapped only
//  while the device is stopped).
// =============================================================================
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <commdlg.h>
#include <shellapi.h>

#include "../win/Win32FaceplateWindow.hpp"
#include "hc/io/wav.hpp"
#include "hc/platform/asio_output.hpp"
#include "hc/platform/wasapi_output.hpp"
#include "hem13/Manifest.hpp"
#include "hem13/RackController.hpp"
#include "hem13/RackEngine.hpp"
#include "hem13/RackStateBridge.hpp"
#include "rack/PluginRackWindow.hpp"
#include "vst/InsertChain.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace hem13;

namespace {

constexpr std::uint32_t kMaxBlock = 4096;
enum : UINT {
    IDM_LOAD_STEMS = 100, IDM_LOAD_ONE, IDM_EXPORT, IDM_SAVE_STATE, IDM_LOAD_STATE, IDM_EXIT,
    IDM_PLAY, IDM_REWIND, IDM_RESET_ZERO, IDM_SETFILE_SAFE, IDM_SETFILE_HEAVY,
    IDM_WASAPI_SHARED, IDM_WASAPI_EXCL, IDM_PLUGINS, IDM_ASIO_BASE = 300
};

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
fs::path exeDir() {
    wchar_t p[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, p, static_cast<DWORD>(std::size(p)));
    return fs::path(p).parent_path();
}

// Linear-interpolation rate conversion for live monitoring only (export uses the files' own rate).
std::vector<float> resampleLinear(const std::vector<float>& x, double from, double to) {
    if (from == to || x.empty()) return x;
    const double ratio = from / to;
    const std::size_t n = static_cast<std::size_t>(std::floor(static_cast<double>(x.size() - 1) / ratio)) + 1;
    std::vector<float> y(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) * ratio;
        const std::size_t k = static_cast<std::size_t>(t);
        const double f = t - static_cast<double>(k);
        const float a = x[k], b = k + 1 < x.size() ? x[k + 1] : x[k];
        y[i] = static_cast<float>(a + (b - a) * f);
    }
    return y;
}

struct Stem {
    std::wstring path;
    hc::wav::Audio src;                  // file data at its own rate
    std::vector<float> L, R;             // device-rate copy for playback
};

// -----------------------------------------------------------------------------
class App final : public win::FaceplateWindow::Host {
public:
    App() : ctl_(bridge_), engine_(bridge_), view_(ctl_, this) {
        for (auto& b : scratch_) b.assign(kMaxBlock, 0.0f);
    }
    ~App() override { stopDevice(); }

    bool create(HINSTANCE inst, int show);
    void loadFromCommandLine();
    int run();

    // FaceplateWindow::Host
    void onResetAllZero() override { ctl_.resetAllToZero(deviceRunning_); }
    bool onKey(WPARAM vk, bool, bool ctrl) override {
        if (vk == VK_SPACE) { togglePlay(); return true; }
        if (vk == VK_HOME) { pos_.store(0, std::memory_order_release); return true; }
        if (ctrl && vk == 'O') { loadStems(); return true; }
        if (ctrl && vk == 'E') { exportAll(); return true; }
        if (vk == VK_F6) { showRack(); return true; }
        return false;
    }
    void onFrame() override {
        if (rack_) rack_->tick();
        updateStatus();
    }
    void showRack() { if (rack_) rack_->show(frame_); }

private:
    static LRESULT CALLBACK frameProc(HWND h, UINT m, WPARAM w, LPARAM l);
    LRESULT handle(UINT m, WPARAM w, LPARAM l);
    static void render(void* user, float* L, float* R, std::uint32_t frames) noexcept;
    void renderImpl(float* L, float* R, std::uint32_t frames) noexcept;

    void buildMenu();
    std::string startDevice();
    void stopDevice();
    void restartDevice();
    void rebuildPlaybackBuffers();
    void togglePlay();
    void loadStems();
    void loadOneIntoActive();
    bool loadStemFile(int slot, const std::wstring& path, std::string& err);
    void exportAll();
    void saveState();
    void loadState();
    void loadSetFile(int mode);
    void updateStatus();
    void layout();
    void error(const std::string& msg) { MessageBoxW(frame_, widen(msg).c_str(), L"HEM-13-CLEANER", MB_ICONWARNING | MB_OK); }

    RackStateBridge bridge_;
    RackController ctl_;
    RackEngine engine_;
    // Plug-in rack: up to 6 of the user's VST3 plug-ins on the master output
    // (live playback and export). Audio thread: chain_.process only.
    hem::vst::InsertChain chain_;
    std::unique_ptr<hem::rack::PluginRackWindow> rack_;
    std::string rackMsg_;                 // last rack report, shown for 5 s in the status line
    ULONGLONG rackMsgUntil_ = 0;
    win::FaceplateWindow view_;
    std::array<Stem, kNumStems> stems_;
    std::array<std::vector<float>, 2 * kNumStems> scratch_;
    std::array<const float*, 2 * kNumStems> inPtr_{};
    std::uint64_t lengthFrames_ = 0;
    std::atomic<std::uint64_t> pos_{0};
    std::atomic<bool> playing_{false};
    bool deviceRunning_ = false;
    double deviceRate_ = 48000.0;

    enum class Backend { WasapiShared, WasapiExclusive, Asio } backend_ = Backend::WasapiShared;
    std::wstring asioDriver_;
    std::vector<hc::AsioDriverEntry> asioDrivers_;
    std::unique_ptr<hc::IAudioOutput> out_;
    std::string deviceDesc_ = "audio stopped";

    HWND frame_ = nullptr;
    HMENU audioMenu_ = nullptr;
};

// ---- audio callback (device thread) ------------------------------------------
void App::render(void* user, float* L, float* R, std::uint32_t frames) noexcept {
    static_cast<App*>(user)->renderImpl(L, R, frames);
}
void App::renderImpl(float* L, float* R, std::uint32_t frames) noexcept {
    frames = std::min(frames, kMaxBlock);
    const bool play = playing_.load(std::memory_order_acquire) && lengthFrames_ > 0;
    std::uint64_t p = pos_.load(std::memory_order_acquire);
    for (int s = 0; s < kNumStems; ++s) {
        const Stem& st = stems_[static_cast<std::size_t>(s)];
        float* dl = scratch_[static_cast<std::size_t>(2 * s)].data();
        float* dr = scratch_[static_cast<std::size_t>(2 * s + 1)].data();
        if (!play || st.L.empty()) { inPtr_[static_cast<std::size_t>(2 * s)] = nullptr; inPtr_[static_cast<std::size_t>(2 * s + 1)] = nullptr; continue; }
        for (std::uint32_t i = 0; i < frames; ++i) {
            const std::uint64_t k = (p + i) % lengthFrames_;          // loop the session
            const bool in = k < st.L.size();
            dl[i] = in ? st.L[k] : 0.0f;
            dr[i] = in ? st.R[k] : 0.0f;
        }
        inPtr_[static_cast<std::size_t>(2 * s)] = dl;
        inPtr_[static_cast<std::size_t>(2 * s + 1)] = dr;
    }
    engine_.process(inPtr_.data(), nullptr, L, R, frames);
    hem::vst::TransportInfo t;
    t.playing = play;
    t.samplePosition = static_cast<std::int64_t>(p);
    chain_.process(L, R, static_cast<int>(frames), t);
    if (play) pos_.store((p + frames) % lengthFrames_, std::memory_order_release);
}

// ---- device ------------------------------------------------------------------
std::string App::startDevice() {
    stopDevice();
    std::string err;
    if (backend_ == Backend::Asio) {
#if defined(HC_HAS_ASIO_SDK)
        auto a = std::make_unique<hc::AsioOutput>();
        hc::AsioOutput::Config c; c.driverName = asioDriver_; c.sampleRate = 48000.0; c.maxBlock = kMaxBlock;
        err = a->open(c);
        if (err.empty()) out_ = std::move(a);
#else
        err = "ASIO support was not compiled in (configure with -DHC_WITH_ASIO=ON after running vendor/hybridcore/tools/fetch-asio-sdk.ps1)";
#endif
    } else {
        auto w = std::make_unique<hc::WasapiOutput>();
        hc::WasapiOutput::Config c;
        c.mode = backend_ == Backend::WasapiExclusive ? hc::WasapiOutput::Mode::Exclusive : hc::WasapiOutput::Mode::SharedLowLatency;
        c.maxBlock = kMaxBlock;
        err = w->open(c);
        if (!err.empty() && backend_ == Backend::WasapiShared) {   // older drivers: fall back to auto-convert shared mode
            c.mode = hc::WasapiOutput::Mode::SharedAutoConvert;
            err = w->open(c);
        }
        if (err.empty()) out_ = std::move(w);
    }
    if (!err.empty()) { deviceDesc_ = "audio error: " + err; return err; }
    deviceRate_ = out_->info().sampleRate;
    engine_.prepare(deviceRate_, kMaxBlock);           // device stopped: allocation allowed
    {
        std::string rackErr;
        if (!chain_.setProcessSetup({deviceRate_, static_cast<int>(kMaxBlock), false}, rackErr))
            deviceDesc_ = "plug-in: " + rackErr;
    }
    rebuildPlaybackBuffers();
    err = out_->start(&App::render, this);
    if (!err.empty()) { out_.reset(); deviceDesc_ = "audio error: " + err; return err; }
    deviceRunning_ = true;
    deviceDesc_ = out_->info().description;
    return {};
}
void App::stopDevice() {
    if (out_) out_->stop();
    out_.reset();
    deviceRunning_ = false;
}
void App::restartDevice() {
    const std::string e = startDevice();
    if (!e.empty()) error(e);
}
void App::rebuildPlaybackBuffers() {
    lengthFrames_ = 0;
    for (auto& s : stems_) {
        if (s.src.frames() == 0) { s.L.clear(); s.R.clear(); continue; }
        s.L = resampleLinear(s.src.ch[0], s.src.sampleRate, deviceRate_);
        s.R = s.src.ch[1].empty() ? s.L : resampleLinear(s.src.ch[1], s.src.sampleRate, deviceRate_);
        lengthFrames_ = std::max<std::uint64_t>(lengthFrames_, s.L.size());
    }
    if (pos_.load() >= lengthFrames_) pos_.store(0);
}
void App::togglePlay() { playing_.store(!playing_.load()); }

// ---- files ---------------------------------------------------------------------
bool App::loadStemFile(int slot, const std::wstring& path, std::string& err) {
    hc::wav::Audio a;
    err = hc::wav::read(fs::path(path), a);
    if (!err.empty()) return false;
    if (a.ch[1].empty()) a.ch[1] = a.ch[0];
    Stem& s = stems_[static_cast<std::size_t>(slot)];
    s.path = path; s.src = std::move(a);
    return true;
}

void App::loadStems() {
    std::vector<wchar_t> buf(64 * 1024, L'\0');
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = frame_;
    o.lpstrFilter = L"WAV stems (*.wav)\0*.wav\0\0";
    o.lpstrFile = buf.data(); o.nMaxFile = static_cast<DWORD>(buf.size());
    o.lpstrTitle = L"Load up to 13 stems (assigned to strips 1-13 in name order)";
    o.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&o)) return;
    std::vector<std::wstring> files;
    const std::wstring first = buf.data();
    const wchar_t* p = buf.data() + first.size() + 1;
    if (*p == 0) files.push_back(first);
    else for (; *p; p += std::wcslen(p) + 1) files.push_back((fs::path(first) / p).wstring());
    std::sort(files.begin(), files.end());
    const bool wasRunning = deviceRunning_;
    stopDevice();                                       // never touch stem buffers while the callback runs
    for (auto& s : stems_) s = Stem{};
    std::string report;
    for (std::size_t i = 0; i < files.size() && i < static_cast<std::size_t>(kNumStems); ++i) {
        std::string e;
        if (!loadStemFile(static_cast<int>(i), files[i], e)) report += e + "\n";
    }
    if (files.size() > static_cast<std::size_t>(kNumStems)) report += "Only the first 13 files were loaded.\n";
    pos_.store(0);
    (void)wasRunning;
    restartDevice();                                    // rebuilds device-rate buffers, restarts the callback
    if (!report.empty()) error(report);
}

void App::loadOneIntoActive() {
    wchar_t file[MAX_PATH * 4] = {};
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = frame_;
    o.lpstrFilter = L"WAV (*.wav)\0*.wav\0\0";
    o.lpstrFile = file; o.nMaxFile = static_cast<DWORD>(std::size(file));
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&o)) return;
    stopDevice();
    std::string e;
    if (!loadStemFile(ctl_.params().activeStem(), file, e)) error(e);
    restartDevice();
}

void App::exportAll() {
    bool any = false;
    for (auto& s : stems_) any |= s.src.frames() > 0;
    if (!any) { error("Load stems first (File > Load Stems...)."); return; }
    wchar_t file[MAX_PATH * 4] = L"HEM13_master.wav";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = frame_;
    o.lpstrFilter = L"WAV (*.wav)\0*.wav\0\0"; o.lpstrDefExt = L"wav";
    o.lpstrFile = file; o.nMaxFile = static_cast<DWORD>(std::size(file));
    o.lpstrTitle = L"Export master mix (cleaned stems are written next to it)";
    o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&o)) return;
    const fs::path master(file);
    const fs::path dir = master.parent_path();
    const std::wstring base = master.stem().wstring();

    // Offline engine on the session rate (rate of the first loaded stem); other rates are converted.
    double sr = 0;
    for (auto& s : stems_) if (s.src.frames()) { sr = s.src.sampleRate; break; }
    std::array<std::vector<float>, 2 * kNumStems> src;
    std::uint64_t len = 0;
    for (int s = 0; s < kNumStems; ++s) {
        const Stem& st = stems_[static_cast<std::size_t>(s)];
        if (!st.src.frames()) continue;
        src[static_cast<std::size_t>(2 * s)] = resampleLinear(st.src.ch[0], st.src.sampleRate, sr);
        src[static_cast<std::size_t>(2 * s + 1)] = resampleLinear(st.src.ch[1], st.src.sampleRate, sr);
        len = std::max<std::uint64_t>(len, src[static_cast<std::size_t>(2 * s)].size());
    }
    std::vector<fs::path> stemPaths(kNumStems);
    std::vector<fs::path> clashes;                     // the master file was already confirmed by the dialog
    for (int s = 0; s < kNumStems; ++s) {
        if (src[static_cast<std::size_t>(2 * s)].empty()) continue;
        wchar_t nm[96];
        std::swprintf(nm, std::size(nm), L"%ls_stem%02d_%ls.wav", base.c_str(), s + 1, widen(std::string(kStemNames[static_cast<std::size_t>(s)])).c_str());
        std::wstring n = nm; std::replace(n.begin(), n.end(), L' ', L'_');
        stemPaths[static_cast<std::size_t>(s)] = dir / n;
        if (fs::exists(stemPaths[static_cast<std::size_t>(s)])) clashes.push_back(stemPaths[static_cast<std::size_t>(s)]);
    }
    if (!clashes.empty() && MessageBoxW(frame_, L"Some cleaned-stem files already exist. Overwrite them?", L"HEM-13-CLEANER", MB_YESNO | MB_ICONQUESTION) != IDYES) return;

    RackStateBridge b; RackController c(b); RackEngine e(b);
    c.restore(ctl_.params());
    const std::uint32_t lat = e.prepare(sr, 1024);
    hc::wav::Audio mix; mix.sampleRate = sr; mix.ch[0].reserve(len); mix.ch[1].reserve(len);
    std::array<hc::wav::Audio, kNumStems> outs;
    for (auto& a : outs) a.sampleRate = sr;
    std::vector<float> zero(1024, 0.0f), mL(1024), mR(1024);
    std::vector<float> so(26 * 1024);
    std::array<const float*, 26> ip{}; std::array<float*, 26> op{};
    const std::uint64_t total = len + lat;
    for (std::uint64_t off = 0; off < total; off += 1024) {
        const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::uint64_t>(1024, total - off));
        std::array<std::vector<float>, 26> tmp;
        for (int ch = 0; ch < 26; ++ch) {
            const auto& v = src[static_cast<std::size_t>(ch)];
            if (v.empty()) { ip[static_cast<std::size_t>(ch)] = nullptr; continue; }
            tmp[static_cast<std::size_t>(ch)].assign(n, 0.0f);
            for (std::uint32_t i = 0; i < n; ++i) if (off + i < v.size()) tmp[static_cast<std::size_t>(ch)][i] = v[off + i];
            ip[static_cast<std::size_t>(ch)] = tmp[static_cast<std::size_t>(ch)].data();
        }
        for (int ch = 0; ch < 26; ++ch) op[static_cast<std::size_t>(ch)] = so.data() + ch * 1024;
        e.process(ip.data(), op.data(), mL.data(), mR.data(), n);
        for (std::uint32_t i = 0; i < n; ++i) {
            if (off + i < lat) continue;                      // PDC: drop the fixed latency
            mix.ch[0].push_back(mL[i]); mix.ch[1].push_back(mR[i]);
            for (int s = 0; s < kNumStems; ++s) if (!stemPaths[static_cast<std::size_t>(s)].empty()) {
                outs[static_cast<std::size_t>(s)].ch[0].push_back(so[static_cast<std::size_t>(2 * s * 1024 + static_cast<int>(i))]);
                outs[static_cast<std::size_t>(s)].ch[1].push_back(so[static_cast<std::size_t>((2 * s + 1) * 1024 + static_cast<int>(i))]);
            }
        }
    }
    // Master mix through the plug-in rack (device stopped so the export is
    // the only user of the chain; latency compensated).
    const int rackCount = chain_.occupiedCount();
    if (rackCount > 0) {
        const bool wasRunning = deviceRunning_;
        stopDevice();
        std::string rackErr;
        if (chain_.setProcessSetup({sr, 1024, true}, rackErr)) {
            const auto rl = static_cast<std::size_t>(std::max(0, chain_.latencySamples()));
            const std::size_t n = mix.ch[0].size();
            std::vector<float> outL, outR, bl(1024), br(1024);
            outL.reserve(n); outR.reserve(n);
            hem::vst::TransportInfo t; t.playing = true;
            for (std::size_t off = 0; off < n + rl; off += 1024) {
                const std::size_t k = std::min<std::size_t>(1024, n + rl - off);
                for (std::size_t i = 0; i < k; ++i) {
                    const bool in = off + i < n;
                    bl[i] = in ? mix.ch[0][off + i] : 0.0f;
                    br[i] = in ? mix.ch[1][off + i] : 0.0f;
                }
                chain_.process(bl.data(), br.data(), static_cast<int>(k), t);
                t.samplePosition += static_cast<std::int64_t>(k);
                for (std::size_t i = 0; i < k; ++i)
                    if (off + i >= rl && outL.size() < n) { outL.push_back(bl[i]); outR.push_back(br[i]); }
            }
            mix.ch[0] = std::move(outL); mix.ch[1] = std::move(outR);
        } else {
            error("A plug-in refused the export settings: " + rackErr + "\nThe master is exported without the plug-in rack.");
        }
        if (wasRunning) restartDevice(); else { std::string e2; chain_.setProcessSetup({deviceRate_, static_cast<int>(kMaxBlock), false}, e2); }
    }
    std::string report;
    if (auto err = hc::wav::write(master, mix, true); !err.empty()) report += err + "\n";
    for (int s = 0; s < kNumStems; ++s)
        if (!stemPaths[static_cast<std::size_t>(s)].empty())
            if (auto err = hc::wav::write(stemPaths[static_cast<std::size_t>(s)], outs[static_cast<std::size_t>(s)], true); !err.empty()) report += err + "\n";
    if (report.empty()) MessageBoxW(frame_, (L"Exported (float32 WAV, latency compensated):\n" + master.wstring() +
                                             (rackCount > 0 ? L"\nMaster went through " + std::to_wstring(rackCount) + L" plug-in(s); the cleaned stems did not." : std::wstring())).c_str(),
                                    L"HEM-13-CLEANER", MB_OK | MB_ICONINFORMATION);
    else error(report);
}

void App::saveState() {
    wchar_t file[MAX_PATH * 4] = L"rack.hem13";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = frame_;
    o.lpstrFilter = L"HEM-13 rack (*.hem13)\0*.hem13\0\0"; o.lpstrDefExt = L"hem13";
    o.lpstrFile = file; o.nMaxFile = static_cast<DWORD>(std::size(file)); o.Flags = OFN_OVERWRITEPROMPT;
    if (!GetSaveFileNameW(&o)) return;
    const auto blob = ctl_.saveState();
    std::ofstream f(fs::path(file), std::ios::binary);
    f.write(reinterpret_cast<const char*>(blob.data()), static_cast<std::streamsize>(blob.size()));
    if (!f) error("Could not write " + narrow(file));
}
void App::loadState() {
    wchar_t file[MAX_PATH * 4] = {};
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = frame_;
    o.lpstrFilter = L"HEM-13 rack (*.hem13)\0*.hem13\0\0";
    o.lpstrFile = file; o.nMaxFile = static_cast<DWORD>(std::size(file)); o.Flags = OFN_FILEMUSTEXIST;
    if (!GetOpenFileNameW(&o)) return;
    std::ifstream f(fs::path(file), std::ios::binary);
    std::vector<std::uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (!ctl_.loadState(d.data(), d.size())) error("Not a HEM-13 rack state file: " + narrow(file));
}
void App::loadSetFile(int mode) {
    wchar_t file[MAX_PATH * 4] = {};
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = frame_;
    o.lpstrFilter = L"HEM-13 set file (*.preset)\0*.preset\0\0";
    o.lpstrFile = file; o.nMaxFile = static_cast<DWORD>(std::size(file)); o.Flags = OFN_FILEMUSTEXIST;
    const std::wstring initDir = (exeDir() / L"presets").wstring();
    o.lpstrInitialDir = initDir.c_str();
    if (!GetOpenFileNameW(&o)) return;
    PresetReport rep;
    const bool ok = ctl_.loadSetFile(narrow(file), ctl_.params().activeStem(), mode, rep);
    if (!ok || !rep.messages.empty()) {
        std::string m = ok ? "Loaded with notes:\n" : "Set file problems:\n";
        for (auto& s : rep.messages) m += s + "\n";
        error(m);
    }
}

// ---- window --------------------------------------------------------------------
void App::buildMenu() {
    HMENU bar = CreateMenu();
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, IDM_LOAD_STEMS, L"Load Stems...\tCtrl+O");
    AppendMenuW(file, MF_STRING, IDM_LOAD_ONE, L"Load WAV into Active Strip...");
    AppendMenuW(file, MF_STRING, IDM_EXPORT, L"Export Cleaned Stems + Master...\tCtrl+E");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, IDM_SAVE_STATE, L"Save Rack State...");
    AppendMenuW(file, MF_STRING, IDM_LOAD_STATE, L"Load Rack State...");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, IDM_EXIT, L"Exit");
    HMENU tr = CreatePopupMenu();
    AppendMenuW(tr, MF_STRING, IDM_PLAY, L"Play / Stop\tSpace");
    AppendMenuW(tr, MF_STRING, IDM_REWIND, L"Return to Start\tHome");
    HMENU rack = CreatePopupMenu();
    AppendMenuW(rack, MF_STRING, IDM_RESET_ZERO, L"RESET_ALL_ZERO\tF5");
    AppendMenuW(rack, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(rack, MF_STRING, IDM_SETFILE_SAFE, L"Load Set File into Active Strip (Safe)...");
    AppendMenuW(rack, MF_STRING, IDM_SETFILE_HEAVY, L"Load Set File into Active Strip (Heavy)...");
    audioMenu_ = CreatePopupMenu();
    AppendMenuW(audioMenu_, MF_STRING, IDM_WASAPI_SHARED, L"WASAPI Shared (low latency)");
    AppendMenuW(audioMenu_, MF_STRING, IDM_WASAPI_EXCL, L"WASAPI Exclusive");
    asioDrivers_ = hc::enumerateAsioDrivers();
    if (!asioDrivers_.empty()) AppendMenuW(audioMenu_, MF_SEPARATOR, 0, nullptr);
    for (std::size_t i = 0; i < asioDrivers_.size() && i < 32; ++i)
        AppendMenuW(audioMenu_, MF_STRING, IDM_ASIO_BASE + static_cast<UINT>(i), (L"ASIO: " + asioDrivers_[i].name).c_str());
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(tr), L"&Transport");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(rack), L"&Rack");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(audioMenu_), L"&Audio");
    HMENU plug = CreatePopupMenu();
    AppendMenuW(plug, MF_STRING, IDM_PLUGINS, L"Open Plug-in Rack...\tF6");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(plug), L"&Plug-ins");
    SetMenu(frame_, bar);
}

bool App::create(HINSTANCE inst, int show) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = &App::frameProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = CreateSolidBrush(RGB(0x0B, 0x0D, 0x10));
    wc.lpszClassName = L"HEM13CleanerFrame";
    RegisterClassExW(&wc);
    RECT r{0, 0, 1600, 900};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, TRUE);
    frame_ = CreateWindowExW(0, wc.lpszClassName, L"HYBRID ELITE MAFIA \u2014 HEM-13-CLEANER (Claude) 0.2.1", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, this);
    if (!frame_) return false;
    buildMenu();
    rack_ = std::make_unique<hem::rack::PluginRackWindow>(chain_,
        hem::rack::appDataFile(L"HEM-13-CLEANER Claude", L"vst3_cache.json"),
        hem::rack::PluginRackWindow::Callbacks{nullptr, [this](const std::string& m) { rackMsg_ = m; rackMsgUntil_ = GetTickCount64() + 5000; }});
    rack_->startScan(false);
    const std::string err = view_.loadAssets((exeDir() / L"assets").wstring());
    RECT c; GetClientRect(frame_, &c);
    view_.create(frame_, 0, 0, c.right, c.bottom);
    if (!err.empty()) view_.setStatusLine(err);
    layout();
    ShowWindow(frame_, show);
    SetFocus(view_.hwnd());
    return true;
}

void App::layout() {
    if (!frame_ || !view_.hwnd()) return;
    RECT c; GetClientRect(frame_, &c);
    const int cw = c.right, ch = c.bottom;
    int w = cw, h = cw * 9 / 16;                         // letterbox to the faceplate's 16:9
    if (h > ch) { h = ch; w = ch * 16 / 9; }
    view_.setBounds((cw - w) / 2, (ch - h) / 2, w, h);
}

void App::updateStatus() {
    char b[256];
    const double t = deviceRate_ > 0 ? static_cast<double>(pos_.load()) / deviceRate_ : 0.0;
    int loaded = 0; for (auto& s : stems_) loaded += s.src.frames() > 0;
    std::snprintf(b, sizeof b, "%s | %s %.1fs | %d stems | PDC %u smp | glitches %llu | rack: %s | F5 = RESET_ALL_ZERO | F6 = PLUG-INS",
                  deviceDesc_.c_str(), playing_.load() ? "PLAY" : "STOP", t, loaded, ctl_.meters().latencySamples,
                  static_cast<unsigned long long>(out_ ? out_->glitchCount() : 0),
                  rack_ ? rack_->summary().c_str() : "off");
    view_.setStatusLine(GetTickCount64() < rackMsgUntil_ ? rackMsg_ : std::string(b));
}

LRESULT CALLBACK App::frameProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!self) return DefWindowProcW(h, m, w, l);
    if (!self->frame_) self->frame_ = h;
    return self->handle(m, w, l);
}

LRESULT App::handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_SIZE: layout(); return 0;
    case WM_SETFOCUS: if (view_.hwnd()) SetFocus(view_.hwnd()); return 0;
    case WM_COMMAND: {
        const UINT id = LOWORD(w);
        switch (id) {
        case IDM_LOAD_STEMS: loadStems(); break;
        case IDM_LOAD_ONE: loadOneIntoActive(); break;
        case IDM_EXPORT: exportAll(); break;
        case IDM_SAVE_STATE: saveState(); break;
        case IDM_LOAD_STATE: loadState(); break;
        case IDM_EXIT: DestroyWindow(frame_); break;
        case IDM_PLAY: togglePlay(); break;
        case IDM_REWIND: pos_.store(0); break;
        case IDM_RESET_ZERO: onResetAllZero(); break;
        case IDM_SETFILE_SAFE: loadSetFile(kModeSafe); break;
        case IDM_SETFILE_HEAVY: loadSetFile(kModeHeavy); break;
        case IDM_WASAPI_SHARED: backend_ = Backend::WasapiShared; restartDevice(); break;
        case IDM_WASAPI_EXCL: backend_ = Backend::WasapiExclusive; restartDevice(); break;
        case IDM_PLUGINS: showRack(); return 0;
        default:
            if (id >= IDM_ASIO_BASE && id < IDM_ASIO_BASE + asioDrivers_.size()) {
                backend_ = Backend::Asio; asioDriver_ = asioDrivers_[id - IDM_ASIO_BASE].name; restartDevice();
            }
            break;
        }
        SetFocus(view_.hwnd());
        return 0;
    }
    case WM_CLOSE: DestroyWindow(frame_); return 0;
    case WM_DESTROY: stopDevice(); rack_.reset(); chain_.clear(); view_.destroy(); PostQuitMessage(0); return 0;
    default: break;
    }
    return DefWindowProcW(frame_, m, w, l);
}

void App::loadFromCommandLine() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::string report;
    for (int i = 1, slot = 0; argv && i < argc && slot < kNumStems; ++i) {
        std::string e;
        if (loadStemFile(slot, argv[i], e)) ++slot; else report += e + "\n";
    }
    if (argv) LocalFree(argv);
    const std::string err = startDevice();
    if (!err.empty()) report += err + "\n";
    if (!report.empty()) error(report);
}

int App::run() {
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return static_cast<int>(msg.wParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    // The plug-in scanner starts this program as its crash-safe helper.
    if (int probeExit = 0; hem::rack::runProbeFromCommandLine(probeExit)) return probeExit;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = 1;
    {
        auto app = std::make_unique<App>();
        if (app->create(inst, show)) { app->loadFromCommandLine(); rc = app->run(); }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return rc;
}
#endif // _WIN32
