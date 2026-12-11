#pragma once
// =============================================================================
//  HEM plug-in rack window (Windows)
//  A small window that lists every VST3 plug-in installed on the computer
//  and fills the app's 6 insert slots (hem::vst::InsertChain) with them:
//  load, open the plug-in's own window, bypass, remove, rescan.
//
//  Threads: every member is for the UI thread. The chain's audio side
//  (InsertChain::process) is the app's business; while the app says it is
//  locked (for example while an offline render is using the chain), the
//  window refuses edits and does not call chain.idle().
// =============================================================================
#ifdef _WIN32
#include "vst/InsertChain.hpp"
#include "vst/Vst3Scanner.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace hem::rack {

// Call first thing in wWinMain. When the scanner started this program as
// its plug-in loading helper, this does that one job, sets exitCode and
// returns true: wWinMain must then return exitCode at once.
bool runProbeFromCommandLine(int& exitCode);

// %APPDATA%\HybridEliteMafia\<appFolder>\<file> (folder created).
std::filesystem::path appDataFile(const wchar_t* appFolder, const wchar_t* file);

class PluginRackWindow {
public:
    struct Callbacks {
        std::function<bool()> locked;                         // true: refuse edits for now
        std::function<void(const std::string&)> status;       // one-line report for the app
    };

    PluginRackWindow(hem::vst::InsertChain& chain, std::filesystem::path cacheFile, Callbacks cb);
    ~PluginRackWindow();
    PluginRackWindow(const PluginRackWindow&) = delete;
    PluginRackWindow& operator=(const PluginRackWindow&) = delete;

    // Look for installed plug-ins in the background (rescan: ignore the cache).
    void startScan(bool rescan);
    // Call ~25 times a second on the UI thread: picks up a finished scan,
    // lets plug-in windows and removed plug-ins tidy up, refreshes the window.
    void tick();
    // Open (or bring forward) the window.
    void show(HWND owner);
    void hide();

    [[nodiscard]] bool scanning() const noexcept { return job_.valid(); }
    [[nodiscard]] int  pluginCount() const noexcept { return static_cast<int>(plugins_.size()); }
    [[nodiscard]] const std::vector<hem::vst::PluginDescription>& plugins() const noexcept { return plugins_; }
    // Load plugins()[index] into `slot` (or the first empty slot when slot < 0).
    bool loadPlugin(int index, int slot, std::string& message);
    // One line describing what is in the slots, for status bars.
    [[nodiscard]] std::string summary() const;

private:
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l);
    LRESULT handle(UINT m, WPARAM w, LPARAM l);
    void create(HWND owner);
    void refillList();
    void refreshSlots(bool force);
    void setStatus(const std::string& s);
    bool isLocked() const { return cb_.locked && cb_.locked(); }
    void onCommand(int id, int code);

    hem::vst::InsertChain& chain_;
    std::filesystem::path cacheFile_;
    Callbacks cb_;
    std::future<hem::vst::ScanReport> job_;
    std::vector<hem::vst::PluginDescription> plugins_;
    std::vector<int> visible_;                      // list rows -> plugins_ index
    int failedFiles_ = 0;

    HWND hwnd_ = nullptr;
    HWND search_ = nullptr, list_ = nullptr, statusText_ = nullptr, countText_ = nullptr;
    std::array<HWND, hem::vst::InsertChain::kSlotCount> slotText_{};
    std::array<std::array<HWND, 4>, hem::vst::InsertChain::kSlotCount> slotBtn_{};
    std::array<std::string, hem::vst::InsertChain::kSlotCount> shown_{};
    HFONT font_ = nullptr, bold_ = nullptr;
    HBRUSH bg_ = nullptr, panel_ = nullptr;
};

} // namespace hem::rack
#endif
