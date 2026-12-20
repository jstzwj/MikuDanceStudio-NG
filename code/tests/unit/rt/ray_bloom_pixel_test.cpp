// Per-pass pixel A/B harness for the Ray-MMD bloom vertical slice.
//
// Contract (see the W5 design): every pass compares the NG-DX9 native path
// against the NG-RHI pass built by the lowering API, same shader and same
// scene. Whole-frame A/B against original MMD is a separate test.
//
// This target cannot run on Linux: the DX9 oracle needs a HAL device. It also
// depends on the MME shader front end (P0-1/P0-2) to compile ray's FX9 entry
// points, so today it reports that dependency and skips with 77 instead of
// turning red. QA owns the final comparison harness and golden manifest; this
// file is the wiring point and must keep the skip contract.
#include "ray_bloom_slice.hpp"
#include "ray_script_ir.hpp"
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;

namespace {

[[maybe_unused]] bool ReadFile(const std::filesystem::path& path, std::string& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

int Skip(const char* why) {
    std::printf("ray_bloom_pixel skipped: %s\n", why);
    return 77;
}

int Run() {
#if !defined(_WIN32)
    return Skip("DX9 oracle is Windows-only; RHI pixel readback needs a GPU device");
#else
    const char* rayFx = std::getenv("MDS_RAY_FX");
    const char* golden = std::getenv("MDS_RAY_BLOOM_GOLDEN");
    if (!rayFx)
        return Skip("set MDS_RAY_FX to a local ray.fx path");
    if (!golden)
        return Skip("set MDS_RAY_BLOOM_GOLDEN to the golden manifest directory");

    const std::filesystem::path fxPath(rayFx);
    const auto root = fxPath.parent_path();
    std::string script, definesText, advanced;
    if (!ReadFile(fxPath, script) || !ReadFile(root / "ray.conf", definesText) ||
        !ReadFile(root / "ray_advanced.conf", advanced))
        return Skip("ray.fx or its conf files are missing");

    RayDefines defines;
    ParseRayDefines(definesText, defines);
    ParseRayDefines(advanced, defines);
    RayScriptIr ir;
    std::string reason;
    if (!ParseRayScript(script, defines, ir, reason)) {
        std::printf("ray_bloom_pixel: script parse failed: %s\n", reason.c_str());
        return 1;
    }
    if (!ValidateRayBloomSlice(ir, reason)) {
        std::printf("ray_bloom_pixel: bloom slice invalid: %s\n", reason.c_str());
        return 1;
    }
    for (std::size_t i = 0; i < RayBloomPassCount(); ++i)
        std::printf("ray_bloom_pixel: pass %zu %s -> %s\n", i, RayBloomPassName(i),
                    RayBloomWriteTarget(i));

    // The RHI-side draw recorders need shader programs compiled from ray's FX9
    // sources. That path is blocked until MME lands P0-1/P0-2 (declaration
    // walls: annotation whitelist, 40 samplers over the 16-slot limit, uniform
    // argument qualifiers, BORDER addressing, compile-argument expressions and
    // sampler arguments to tex2Dlod). Do not fabricate a comparison here.
    return Skip("MME shader front end pending (P0-1/P0-2); comparison harness is QA-owned");
#endif
}

} // namespace

int main() {
    // A skip must stay a skip: an unexpected exception is reported as a normal
    // failure only when it means the test actually ran, never as a red skip.
    try {
        return Run();
    } catch (const std::exception& error) {
        std::printf("ray_bloom_pixel: exception: %s\n", error.what());
        return 1;
    } catch (...) {
        std::printf("ray_bloom_pixel: unknown exception\n");
        return 1;
    }
}
