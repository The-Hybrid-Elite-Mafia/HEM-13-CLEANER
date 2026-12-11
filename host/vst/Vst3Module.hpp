#pragma once

// INTERNAL to src/vst -- not part of the public host API. This is the only
// place that loads plugin binaries. It includes Steinberg SDK headers, so it
// must never be included from outside src/vst.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include "public.sdk/source/vst/hosting/module.h"

namespace hem::vst::detail {

using ModulePtr = VST3::Hosting::Module::Ptr;

// Load a .vst3 (bundle folder or, on Windows, a single file), or hand back
// the already-loaded module if another plugin instance still holds it. The
// binary is unloaded when the last holder lets go. Returns null and fills
// `error` when the file cannot be loaded. Never throws.
ModulePtr acquireModule(const std::filesystem::path& path, std::string& error);

// The object plugins receive as "the host" (name, message factory).
Steinberg::FUnknown* hostContext();

// How many times a plugin binary was really loaded from disk by this
// process (reusing an already-loaded module does not count).
std::uint64_t moduleLoadCount() noexcept;

} // namespace hem::vst::detail
