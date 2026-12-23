#pragma once

#include "ray_ab_test_common.hpp"
#ifdef MDS_RAY_VISUAL_PNG
#include "mikudancestudio/rt_scene.hpp"
#endif

#include <array>
#include <cstdlib>
#include <limits>
#include <stdexcept>

namespace mikudancestudio::ray::visual {

using namespace graphics;
using Pixel = std::array<float, 4>;
using Image = std::vector<Pixel>;

// Stash transient/in-place outputs before the next pass can overwrite them.
inline RenderTextureHandle Snapshot(RenderGraph& graph, const RayProgramLibrary& lib,
                                    RenderGraphTextureHandle source, unsigned width,
                                    unsigned height) {
    const auto target = graph.CreatePersistentTexture(
        test_util::TargetDesc(width, height, GraphicsFormat::Rgba16Float));
    auto copy = graph.AddPass("visual readback");
    copy.ReadTexture(source);
    copy.UseColorBuffer(target, 0, LoadOp::Clear, StoreOp::Store, {0, 0, 0, 0});
    copy.AllowPassCulling(false);
    copy.SetRenderFunc([source, width, height, &lib](RenderGraphContext& ctx) {
        auto& cmd = ctx.Commands();
        cmd.SetViewport({0, 0, width, height, 0, 1});
        cmd.SetTexture(0, ctx.ResolveSampled(source));
        cmd.DrawMesh(lib.FullscreenMesh(), RayIdentityMatrix(), lib.CopyMat());
    });
    return graph.ExportTexture(target);
}

inline std::filesystem::path CaptureDirectory() {
    const char* path = std::getenv("MDS_RAY_VISUAL_DIR");
    return path ? path : "";
}

inline Image Decode(const RenderTargetReadback& target) {
    const auto format = target.format;
    const std::size_t pixels = std::size_t(target.width) * target.height;
    std::size_t bytes = 0;
    switch (format) {
    case GraphicsFormat::R8Unorm:
        bytes = 1;
        break;
    case GraphicsFormat::R32Float:
    case GraphicsFormat::Rgba8Unorm:
        bytes = 4;
        break;
    case GraphicsFormat::Rgba16Float:
        bytes = 8;
        break;
    default:
        throw std::runtime_error("unsupported visual readback format");
    }
    if (!pixels || target.bytes.size() != pixels * bytes)
        throw std::runtime_error("incorrect visual readback size");
    Image image(pixels);
    for (std::size_t i = 0; i < pixels; ++i) {
        const auto* src = target.bytes.data() + i * bytes;
        if (format == GraphicsFormat::R32Float || format == GraphicsFormat::R8Unorm) {
            float value = src[0] / 255.f;
            if (format == GraphicsFormat::R32Float)
                std::memcpy(&value, src, sizeof(value));
            image[i] = {value, value, value, 1.f};
        } else {
            for (int channel = 0; channel < 4; ++channel) {
                if (format == GraphicsFormat::Rgba16Float) {
                    std::uint16_t half;
                    std::memcpy(&half, src + channel * 2, sizeof(half));
                    image[i][channel] = test_util::HalfToFloat(half);
                } else {
                    image[i][channel] = src[channel] / 255.f;
                }
            }
        }
    }
    return image;
}

// Keep alpha visible: many intermediate targets store AO, coverage or variance there.
inline void WriteImage(const std::filesystem::path& stem, unsigned width, const Image& image) {
    if (!width || image.empty() || image.size() % width)
        throw std::runtime_error("invalid capture dimensions");
    const auto height = static_cast<unsigned>(image.size() / width);
    std::vector<std::uint8_t> rgba(image.size() * 8, 255);
    const auto encode = [](float value) {
        if (!std::isfinite(value))
            return std::uint8_t(255);
        return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.f, 1.f) * 255.f));
    };
    for (std::size_t i = 0; i < image.size(); ++i) {
        const auto offset = 4 * (i + (i / width) * width);
        for (int c = 0; c < 3; ++c) {
            rgba[offset + c] = encode(image[i][c]);
            rgba[offset + 4 * width + c] = encode(image[i][3]);
        }
    }
    std::filesystem::create_directories(stem.parent_path());
#ifdef MDS_RAY_VISUAL_PNG
    std::string reason;
    if (!rt::WriteRtPng(stem.string() + ".png", width * 2, height, rgba, reason))
        throw std::runtime_error("write " + stem.string() + ": " + reason);
#else
    std::ofstream file(stem.string() + ".ppm", std::ios::binary);
    file << "P6\n" << width * 2 << ' ' << height << "\n255\n";
    for (std::size_t i = 0; i < rgba.size(); i += 4)
        file.write(reinterpret_cast<const char*>(rgba.data() + i), 3);
    if (!file)
        throw std::runtime_error("write " + stem.string());
#endif
}

inline bool Compare(const std::string& name, unsigned width, const Image& expected,
                    const Image& actual, float maxError, double maxRmse, int channels = 4) {
    if (expected.size() != actual.size() || actual.empty() || !width || actual.size() % width)
        throw std::runtime_error(name + ": image dimensions differ");
    double squared = 0;
    float peak = 0;
    std::size_t worst = 0;
    int component = 0;
    Image diff(actual.size());
    for (std::size_t i = 0; i < actual.size(); ++i) {
        for (int c = 0; c < channels; ++c) {
            float d = std::abs(actual[i][c] - expected[i][c]);
            if (!std::isfinite(d))
                d = std::numeric_limits<float>::infinity();
            if (d > peak) {
                peak = d;
                worst = i;
                component = c;
            }
            squared += double(d) * d;
            diff[i][c] = 8.f * d;
        }
    }
    const double rmse = std::sqrt(squared / (actual.size() * channels));
    const bool ok = peak <= maxError && rmse <= maxRmse;
    std::printf("[%s] %s rmse=%.6f max=%.6f at (%zu,%zu) channel=%d expected=%g actual=%g\n",
                ok ? "PASS" : "FAIL", name.c_str(), rmse, peak, worst % width, worst / width,
                component, expected[worst][component], actual[worst][component]);
    auto directory = CaptureDirectory();
    if (!ok && directory.empty())
        directory = MDS_RAY_VISUAL_FAILURE_DIR;
    if (!directory.empty()) {
        const auto stem = directory / name;
        WriteImage(stem.string() + "_expected", width, expected);
        WriteImage(stem.string() + "_actual", width, actual);
        WriteImage(stem.string() + "_diff_x8", width, diff);
        if (!ok)
            std::printf("Visual difference: %s\n", stem.string().c_str());
    }
    return ok;
}

} // namespace mikudancestudio::ray::visual
