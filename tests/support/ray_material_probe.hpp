#pragma once
#include "mikudancestudio/rhi_frame_passes.hpp"
#include <filesystem>

namespace ray_scene {
void ProbeMaterial(mikudancestudio::rhi::Device&, const mikudancestudio::rhi::RenderFrame&,
                   const std::filesystem::path& dxc, const std::filesystem::path& output,
                   const char* subset, const char* x, const char* y, const char* reference);
}
