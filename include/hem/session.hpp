#pragma once
#include "hem/wav.hpp"
#include <atomic>
#include <functional>
namespace hem {
using Paths=std::array<std::filesystem::path,stemCount>;
struct RenderResult { unsigned rate{}; std::vector<Stereo> samples; Meters telemetry; };
RenderResult render(const Paths&,const Parameters&,const std::atomic_bool* cancel=nullptr,
                    const std::function<void(const Meters&)>& update={});
inline constexpr std::array<const wchar_t*,3> presetNames{L"NEUTRAL",L"VOCAL",L"REPAIR"};
void applyStemPreset(Parameters&,unsigned stem,unsigned preset) noexcept;
}
