#pragma once

#include "ray_visual_fixture.hpp"

#include <iomanip>

namespace mikudancestudio::ray::visual {

struct StageOutput {
    const char* pass;
    const char* file;
    RenderTextureHandle target;
    GraphicsFormat format;
    double dx9Rmse = 0;
};

inline std::filesystem::path Dx9Directory() {
    return std::filesystem::path(MDS_TEST_SOURCE_DIR) / "out/evidence/ray-dx9-oracle";
}

// Preserve spatial layout and all channels with an 8x6 grid of tile means.
// Compress HDR before averaging so a few bright texels cannot dominate a tile.
inline Image TileMeans(const Image& image, unsigned width, unsigned height) {
    const auto cols = (std::min)(8u, width);
    const auto rows = (std::min)(6u, height);
    Image result(cols * rows);
    std::vector<unsigned> counts(result.size());
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            const unsigned tile = (y * rows / height) * cols + x * cols / width;
            ++counts[tile];
            for (int c = 0; c < 4; ++c) {
                const float value = image[y * width + x][c];
                result[tile][c] += value / (1.f + std::abs(value));
            }
        }
    }
    for (std::size_t i = 0; i < result.size(); ++i)
        for (float& component : result[i])
            component /= counts[i];
    return result;
}

inline bool CheckStage(GraphicsHost& host, const char* stage, const std::string& mode,
                       const std::vector<StageOutput>& outputs) {
    const bool capture = mode == "--capture";
    const bool dx9 = mode == "--dx9";
    const std::string filename = std::string(stage) + ".txt";
    const auto reference =
        std::filesystem::path(MDS_TEST_SOURCE_DIR) / "code/tests/data/reference/ray" / filename;
    std::ifstream baseline;
    std::ofstream candidate;
    if (capture) {
        if (CaptureDirectory().empty())
            throw std::runtime_error("--capture needs MDS_RAY_VISUAL_DIR");
        std::filesystem::create_directories(CaptureDirectory());
        if (std::filesystem::equivalent(CaptureDirectory(), reference.parent_path()))
            throw std::runtime_error("choose a separate directory for baseline candidates");
        candidate.open(CaptureDirectory() / filename);
        candidate << std::fixed << std::setprecision(5);
    } else if (!dx9) {
        baseline.open(reference);
        if (!baseline)
            throw std::runtime_error("missing visual reference: " + reference.string());
    }

    const bool compareDx9 = dx9 || (mode.empty() && std::filesystem::is_directory(Dx9Directory()));
    bool passed = true;
    for (const auto& check : outputs) {
        std::string reason;
        RenderTargetReadback rb;
        if (!host.ReadTarget(check.target, rb, reason) || rb.format != check.format)
            throw std::runtime_error(std::string(check.pass) + ": readback failed " + reason);
        const auto actual = Decode(rb);
        const auto name = std::filesystem::path(check.file).stem().string();
        if (compareDx9) {
            const auto path = Dx9Directory() / check.file;
            RenderTargetReadback ref{rb.width, rb.height, check.format, {}};
            if (!test_util::LoadFileBytes(path, ref.bytes) || ref.bytes.size() != rb.bytes.size())
                throw std::runtime_error("missing or invalid DX9 reference: " + path.string());
            const bool scalar =
                check.format == GraphicsFormat::R8Unorm || check.format == GraphicsFormat::R32Float;
            passed &= Compare("dx9/" + name, rb.width, Decode(ref), actual,
                              std::numeric_limits<float>::max(), check.dx9Rmse, scalar ? 1 : 4);
        }
        if (dx9)
            continue;
        const auto tiles = TileMeans(actual, rb.width, rb.height);
        const auto cols = (std::min)(8u, rb.width);
        if (!CaptureDirectory().empty())
            WriteImage(CaptureDirectory() / stage / (name + "_full"), rb.width, actual);
        if (capture) {
            candidate << name << ' ' << rb.width << ' ' << rb.height << '\n';
            for (std::size_t i = 0; i < tiles.size(); ++i) {
                for (float value : tiles[i]) {
                    if (!std::isfinite(value))
                        throw std::runtime_error(name + ": non-finite reference");
                    candidate << ' ' << value;
                }
                if ((i + 1) % cols == 0)
                    candidate << '\n';
            }
            continue;
        }
        Image expected(tiles.size());
        std::string key;
        unsigned w, h;
        if (!(baseline >> key >> w >> h) || key != name || w != rb.width || h != rb.height)
            throw std::runtime_error("invalid reference header: " + name);
        for (auto& pixel : expected)
            for (float& value : pixel)
                if (!(baseline >> value))
                    throw std::runtime_error("invalid tile: " + name);
        // Sparse outlines and SMAA weights can disappear entirely below the
        // usual absolute threshold. Scale the peak limit to the reference.
        float peak = 0;
        for (const auto& pixel : expected)
            for (float value : pixel)
                peak = (std::max)(peak, std::abs(value));
        const auto limit = std::clamp(0.5f * peak, 0.003f, 0.065f);
        const bool matched =
            Compare(std::string(stage) + "/" + name, cols, expected, tiles, limit, 0.012);
        if (!matched && CaptureDirectory().empty())
            WriteImage(std::filesystem::path(MDS_RAY_VISUAL_FAILURE_DIR) / stage / (name + "_full"),
                       rb.width, actual);
        passed &= matched;
    }
    if (capture && !candidate.flush())
        throw std::runtime_error("cannot write candidate: " + filename);
    if (!capture && !dx9 && !(baseline >> std::ws).eof())
        throw std::runtime_error("excess data in " + filename);
    return passed;
}

inline int RunStage(int argc, char** argv, int (*run)(const std::string&), bool hasDx9 = true) {
    const std::string mode = argc > 1 ? argv[1] : (hasDx9 ? "" : "--visual");
    if (argc > 2 || !(mode == "--visual" || mode == "--capture" ||
                      (hasDx9 && (mode.empty() || mode == "--dx9"))))
        return 2;
    try {
        if ((mode.empty() || mode == "--dx9") && !std::filesystem::is_directory(Dx9Directory())) {
            std::printf("[SKIP] DX9 A/B references missing: %s\n", Dx9Directory().string().c_str());
            if (mode == "--dx9")
                return 77;
        }
        return run(mode);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[FAIL] %s\n", e.what());
        return 1;
    }
}

} // namespace mikudancestudio::ray::visual
