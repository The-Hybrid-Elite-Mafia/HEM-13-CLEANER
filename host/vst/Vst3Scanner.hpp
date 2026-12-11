#pragma once

// Finds the VST3 plugins installed on this computer.
//
// A scan walks the standard VST3 folders (plus any folders or single .vst3
// paths you add), really loads each plugin file, and writes down every
// effect and instrument it offers. Results are remembered in a cache file
// (vst3_cache.json) so the next start-up only re-loads plugins whose file
// changed. A plugin that fails to load -- or crashes -- is listed as failed
// with the reason; it never stops the scan. Failures are remembered in the
// cache too, so a crashing plugin is not tried again on every start-up; a
// Rescan (or replacing the plugin file) gives it another chance.
//
// Everything here runs on the UI thread or a background worker thread.
// Nothing here may be called from the audio thread.

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace hem::vst {

// One effect or instrument inside a plugin file.
struct PluginDescription {
    std::string name;            // "Hush Money"
    std::string vendor;          // "The Hybrid Elite Mafia"
    std::string version;         // "1.2.0"
    std::string subCategories;   // "Fx|Dynamics", "Instrument|Synth", ...
    std::string classUid;        // 32 hex digits; the plugin's permanent ID
    std::string sdkVersion;      // VST3 SDK the plugin was built with
    bool        isInstrument = false;   // subCategories contains "Instrument"
    std::filesystem::path modulePath;   // the .vst3 file or bundle folder
};

// One .vst3 file or bundle on disk and what loading it produced.
struct ScannedModule {
    std::filesystem::path path;
    std::int64_t  modifiedTime = 0;   // file time stamp used by the cache
    std::uint64_t fileSize     = 0;   // file size used by the cache
    bool          loaded       = false;   // false: see `error`
    std::string   error;                  // plain-English reason when !loaded
    bool          fromCache    = false;   // true: not re-loaded during this scan
    std::vector<PluginDescription> plugins;
};

struct ScanOptions {
    // Also search the standard system folders (see defaultVst3Folders()).
    bool includeDefaultFolders = true;

    // Extra folders (searched recursively) and/or direct paths to a .vst3.
    std::vector<std::filesystem::path> extraPaths;

    // Where the cache lives, e.g. <app data>/vst3_cache.json. Empty: no
    // cache is read or written.
    std::filesystem::path cacheFile;

    // true: load every plugin again even if the cache already knows it.
    bool ignoreCache = false;

    // Crash protection. When set, each plugin is loaded inside a short-lived
    // helper process, so a plugin that crashes on load is reported as failed
    // instead of taking the studio down. Pass currentExecutablePath() from
    // the app (its main() answers the helper command line through
    // runProbeIfRequested). Empty: plugins are loaded inside this process.
    std::filesystem::path probeExecutable;

    // A plugin that takes longer than this to load in the helper process is
    // stopped and reported as failed.
    int probeTimeoutMs = 30000;
};

struct ScanReport {
    std::vector<ScannedModule> modules;   // every .vst3 found, good or bad
    int  modulesLoaded    = 0;   // plugin files really loaded by this scan
    int  modulesFromCache = 0;   // plugin files answered from the cache
    bool cacheWritten     = false;

    // All effects and instruments from the modules that loaded.
    std::vector<PluginDescription> plugins() const;
    // The modules that could not be loaded.
    std::vector<ScannedModule> failures() const;
    // Look a plugin up by its display name or by class ID; null if absent.
    const PluginDescription* findByName(std::string_view name) const;
    const PluginDescription* findByUid(std::string_view classUid) const;
};

// Windows: C:\Program Files\Common Files\VST3 and C:\Program Files\VST3.
// Linux: ~/.vst3, /usr/lib/vst3, /usr/local/lib/vst3.
std::vector<std::filesystem::path> defaultVst3Folders();

// Scan, reusing the cache for plugin files that have not changed.
ScanReport scanVst3(const ScanOptions& options);

// The [RESCAN VST3] button: same as scanVst3 but ignores the cache and
// loads everything again, then rewrites the cache.
ScanReport rescanVst3(ScanOptions options);

// Load one .vst3 inside this process and describe it (no cache, no helper).
ScannedModule inspectModule(const std::filesystem::path& path);

// How many times this process has really loaded a plugin binary from disk
// (scans answered from the cache, and plugins loaded by the helper process,
// do not count).
std::uint64_t pluginBinaryLoadCount() noexcept;

// Call first thing in main(). When this process was started by the scanner
// as a plugin-loading helper, it does that one job, sets `exitCode`, and
// returns true -- main() must then return exitCode immediately. Otherwise
// it returns false and does nothing.
bool runProbeIfRequested(int argc, char** argv, int& exitCode);

// Full path of the running program (for ScanOptions::probeExecutable).
std::filesystem::path currentExecutablePath();

// Paths as UTF-8 text and back (plugin paths may contain any characters).
std::string           pathToUtf8(const std::filesystem::path& path);
std::filesystem::path pathFromUtf8(std::string_view utf8);

} // namespace hem::vst
