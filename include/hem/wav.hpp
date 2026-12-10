#pragma once
#include "hem/dsp.hpp"
#include <filesystem>
#include <vector>
namespace hem {
struct Track { unsigned rate{}; std::vector<Stereo> samples; };
[[nodiscard]] Track loadWav(const std::filesystem::path&);
void saveWav(const std::filesystem::path&,unsigned,const std::vector<Stereo>&);
}
