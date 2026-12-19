#include "graphics_scene_internal.hpp"
#include "mikudancestudio/pmm_scene_document.hpp"
#include "mikudancestudio/vmd_format.hpp"
#include "mikudancestudio/vmd_scene_tracks.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_camera_math: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

bool Close(float a, float b) {
    return std::fabs(a - b) <= 1.0e-3f * (1.0f + std::fabs(a) + std::fabs(b));
}

std::filesystem::path HomePath(const char* relative) {
    if (const char* home = std::getenv("HOME"))
        return std::filesystem::path(home) / relative;
    return {};
}

bool ComparePair(const format::VmdCameraKey& left, const format::VmdCameraKey& right,
                 format::PmmCameraInterpolation mode) {
    format::PmmCameraKey first, second;
    if (!format::DecodeVmdSceneKey(left, first) || !format::DecodeVmdSceneKey(right, second))
        return false;
    first.previous = 0;
    first.next = 1;
    second.previous = 0;
    second.next = 0;

    format::PmmKeyTrack<format::PmmCameraKey> track;
    track.dense.push_back(first);
    format::PmmSparseKey<format::PmmCameraKey> sparse;
    sparse.index = 1;
    sparse.value = second;
    track.sparse.push_back(sparse);

    const std::uint32_t frame = left.frame + (right.frame - left.frame) / 2;
    format::PmmEvaluatedCamera expected;
    if (!format::EvaluatePmmCameraTrack(track, frame, mode, expected))
        return false;

    format::VmdDocument pair;
    pair.cameras = {left, right};
    const auto actual = mikudancestudio::graphics::detail::EvaluateVmdCamera(pair, frame, mode);
    for (int i = 0; i < 3; ++i) {
        if (!Close(actual.position[i], expected.position[i]) ||
            !Close(actual.rotation[i], expected.rotation[i])) {
            std::printf("mismatch pos/rot[%d] actual=%f/%f expected=%f/%f\n", i,
                        actual.position[i], actual.rotation[i], expected.position[i],
                        expected.rotation[i]);
            return false;
        }
    }
    if (!Close(actual.distance, expected.distance) || !Close(actual.fov, expected.fov) ||
        actual.perspective != expected.perspective) {
        std::printf("mismatch dist/fov actual=%f/%f expected=%f/%f persp=%u/%u\n",
                    actual.distance, actual.fov, expected.distance, expected.fov,
                    actual.perspective, expected.perspective);
        return false;
    }
    return true;
}

} // namespace

int main() {
    auto path = HomePath("Public/mmd_resource/mmd-vmd/一騎當千Camera.vmd");
    if (const char* configured = std::getenv("MDS_TEST_CAMERA"))
        path = configured;
    if (path.empty() || !std::filesystem::exists(path)) {
        std::printf("graphics_api_camera_math skipped: camera not found\n");
        return 77;
    }
    std::FILE* file = std::fopen(path.string().c_str(), "rb");
    if (!file)
        return Fail(__LINE__, "open camera");
    format::VmdDocument motion;
    const bool parsed = format::ReadVmd(file, motion);
    std::fclose(file);
    CHECK(parsed);

    std::size_t compared = 0;
    for (std::size_t i = 1; i < motion.cameras.size(); ++i) {
        const auto& left = motion.cameras[i - 1];
        const auto& right = motion.cameras[i];
        if (right.frame <= left.frame + 1 || left.fov < 1 || left.fov > 179 ||
            right.fov < 1 || right.fov > 179)
            continue;
        for (auto mode : {format::PmmCameraInterpolation::Seek,
                          format::PmmCameraInterpolation::Playback}) {
            if (!ComparePair(left, right, mode)) {
                std::printf("graphics_api_camera_math failed at keys %u..%u mode=%u\n",
                            left.frame, right.frame, unsigned(mode));
                return Fail(__LINE__, "camera pair mismatch");
            }
            ++compared;
        }
    }
    if (!compared) {
        std::printf("graphics_api_camera_math skipped: no usable key pair\n");
        return 77;
    }
    std::printf("graphics_api_camera_math passed (keys=%zu pairs=%zu)\n",
                motion.cameras.size(), compared);
    return 0;
}
