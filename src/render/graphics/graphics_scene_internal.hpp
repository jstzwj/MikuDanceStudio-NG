#pragma once
#include "mikudancestudio/pmm_scene_evaluation.hpp"
#include "mikudancestudio/vmd_format.hpp"

namespace mikudancestudio::graphics::detail {

format::PmmEvaluatedCamera EvaluateVmdCamera(
    const format::VmdDocument& motion, std::uint32_t frame,
    format::PmmCameraInterpolation mode = format::PmmCameraInterpolation::Seek);

} // namespace mikudancestudio::graphics::detail
