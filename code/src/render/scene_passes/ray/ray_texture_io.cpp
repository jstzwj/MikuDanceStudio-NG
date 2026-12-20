#include "ray_texture_io.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "../../../../third_party/stb/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace mikudancestudio::ray {
namespace {

std::uint8_t FloatToU8(float v) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

float SrgbToLinear(float c) {
    return std::pow(std::max(c, 0.0f), 2.2f);
}

void EncodeRgbmPixel(float r, float g, float b, float maxRange, std::uint8_t* dst) {
    const float invRange = 1.0f / std::max(maxRange, 1e-4f);
    float rr = std::max(r, 0.0f) * invRange;
    float gg = std::max(g, 0.0f) * invRange;
    float bb = std::max(b, 0.0f) * invRange;
    float m = std::max({rr, gg, bb, 1e-6f});
    m = std::clamp(std::ceil(m * 255.0f) / 255.0f, 1.0f / 255.0f, 1.0f);
    dst[0] = FloatToU8(rr / m);
    dst[1] = FloatToU8(gg / m);
    dst[2] = FloatToU8(bb / m);
    dst[3] = FloatToU8(m);
}

} // namespace

std::filesystem::path ResolveRayTexturePath(const std::string& rawPath,
                                            const std::filesystem::path& baseDir) {
    if (rawPath.empty())
        return {};
    std::filesystem::path p = std::filesystem::u8path(rawPath);
    if (p.is_absolute() || baseDir.empty())
        return p;
    std::error_code ec;
    const auto joined = baseDir / p;
    if (std::filesystem::is_regular_file(joined, ec))
        return joined;
    return p;
}

bool LoadRayEnvironmentImage(const std::filesystem::path& path, LoadedRayImage& out,
                             std::string& reason) {
    out = {};
    const std::string utf8 = path.u8string();
    if (utf8.empty()) {
        reason = "empty_skybox_path";
        return false;
    }
    int w = 0, h = 0, ch = 0;
    if (stbi_is_hdr(utf8.c_str())) {
        float* hdr = stbi_loadf(utf8.c_str(), &w, &h, &ch, 3);
        if (!hdr || w <= 0 || h <= 0) {
            reason = std::string("hdr_load_failed: ") + (stbi_failure_reason() ? stbi_failure_reason() : "");
            return false;
        }
        float peak = 1.0f;
        const std::size_t count = std::size_t(w) * std::size_t(h);
        for (std::size_t i = 0; i < count * 3; ++i) {
            if (std::isfinite(hdr[i]) && hdr[i] > peak)
                peak = hdr[i];
        }
        const float maxRange = std::clamp(peak, 1.0f, 32.0f);
        out.width = static_cast<std::uint32_t>(w);
        out.height = static_cast<std::uint32_t>(h);
        out.rgbmMaxRange = maxRange;
        out.rgba8.resize(count * 4);
        for (std::size_t i = 0; i < count; ++i) {
            const float r = std::isfinite(hdr[i * 3 + 0]) ? hdr[i * 3 + 0] : 0.0f;
            const float g = std::isfinite(hdr[i * 3 + 1]) ? hdr[i * 3 + 1] : 0.0f;
            const float b = std::isfinite(hdr[i * 3 + 2]) ? hdr[i * 3 + 2] : 0.0f;
            EncodeRgbmPixel(r, g, b, maxRange, out.rgba8.data() + i * 4);
        }
        stbi_image_free(hdr);
        reason.clear();
        return true;
    }

    unsigned char* ldr = stbi_load(utf8.c_str(), &w, &h, &ch, 4);
    if (!ldr || w <= 0 || h <= 0) {
        reason = std::string("env_image_load_failed: ") +
                 (stbi_failure_reason() ? stbi_failure_reason() : "");
        return false;
    }
    const std::size_t count = std::size_t(w) * std::size_t(h);
    out.width = static_cast<std::uint32_t>(w);
    out.height = static_cast<std::uint32_t>(h);
    out.rgbmMaxRange = 1.0f;
    out.rgba8.resize(count * 4);
    for (std::size_t i = 0; i < count; ++i) {
        const float r = SrgbToLinear(ldr[i * 4 + 0] / 255.0f);
        const float g = SrgbToLinear(ldr[i * 4 + 1] / 255.0f);
        const float b = SrgbToLinear(ldr[i * 4 + 2] / 255.0f);
        EncodeRgbmPixel(r, g, b, 1.0f, out.rgba8.data() + i * 4);
    }
    stbi_image_free(ldr);
    reason.clear();
    return true;
}

bool LoadRayTextureImage(const std::filesystem::path& path, LoadedRayImage& out,
                         std::string& reason) {
    out = {};
    const std::string utf8 = path.u8string();
    if (utf8.empty()) {
        reason = "empty_texture_path";
        return false;
    }
    int w = 0, h = 0, ch = 0;
    unsigned char* pixels = stbi_load(utf8.c_str(), &w, &h, &ch, 4);
    if (!pixels || w <= 0 || h <= 0) {
        reason = std::string("texture_load_failed: ") +
                 (stbi_failure_reason() ? stbi_failure_reason() : "");
        return false;
    }
    out.width = static_cast<std::uint32_t>(w);
    out.height = static_cast<std::uint32_t>(h);
    out.rgbmMaxRange = 0.0f;
    out.rgba8.assign(pixels, pixels + std::size_t(w) * std::size_t(h) * 4);
    stbi_image_free(pixels);
    reason.clear();
    return true;
}

bool LoadRayIesProfileImage(const std::filesystem::path& path, LoadedRayImage& out,
                            std::string& reason) {
    out = {};
    const std::string ext = path.extension().u8string();
    if (ext != ".ies" && ext != ".IES")
        return LoadRayTextureImage(path, out, reason);

    // Parse standard ASCII IES LM-63-1995/2002 file into a normalized 256x1 polar LUT.
    std::ifstream f(path);
    if (!f) {
        reason = "ies_file_open_failed";
        return false;
    }
    std::string line;
    bool foundTilt = false;
    while (std::getline(f, line)) {
        if (line.rfind("TILT=", 0) == 0) {
            foundTilt = true;
            break;
        }
    }
    if (!foundTilt) {
        reason = "ies_missing_tilt";
        return false;
    }
    std::vector<float> nums;
    float v = 0.0f;
    while (f >> v)
        nums.push_back(v);
    // Header: numLamps, lumensPerLamp, multiplier, numVertAngles, numHorizAngles,
    // photometricType, unitsType, width, length, height, ballastFactor, futureUse, inputWatts
    if (nums.size() < 15) {
        reason = "ies_header_too_short";
        return false;
    }
    const int nVert = static_cast<int>(nums[3]);
    const int nHoriz = static_cast<int>(nums[4]);
    const std::size_t headerSize = 13;
    if (nVert <= 1 || nHoriz <= 0 ||
        nums.size() < headerSize + std::size_t(nVert) + std::size_t(nHoriz) +
                          std::size_t(nVert) * std::size_t(nHoriz)) {
        reason = "ies_angle_data_truncated";
        return false;
    }
    std::vector<float> vertAngles(static_cast<std::size_t>(nVert));
    for (int i = 0; i < nVert; ++i)
        vertAngles[static_cast<std::size_t>(i)] = nums[headerSize + static_cast<std::size_t>(i)];

    const std::size_t candelaOffset = headerSize + std::size_t(nVert) + std::size_t(nHoriz);
    std::vector<float> avgCandela(static_cast<std::size_t>(nVert), 0.0f);
    float peak = 1e-5f;
    for (int i = 0; i < nVert; ++i) {
        float s = 0.0f;
        for (int h = 0; h < nHoriz; ++h)
            s += nums[candelaOffset + std::size_t(h) * std::size_t(nVert) + static_cast<std::size_t>(i)];
        s /= float(nHoriz);
        avgCandela[static_cast<std::size_t>(i)] = s;
        if (s > peak)
            peak = s;
    }

    constexpr std::uint32_t kLutW = 256;
    out.width = kLutW;
    out.height = 1;
    out.rgba8.resize(kLutW * 4, 255);
    for (std::uint32_t x = 0; x < kLutW; ++x) {
        const float deg = (float(x) / float(kLutW - 1)) * 180.0f;
        float val = 0.0f;
        if (deg <= vertAngles.front()) {
            val = avgCandela.front();
        } else if (deg >= vertAngles.back()) {
            val = avgCandela.back();
        } else {
            for (int i = 0; i + 1 < nVert; ++i) {
                const float a0 = vertAngles[static_cast<std::size_t>(i)];
                const float a1 = vertAngles[static_cast<std::size_t>(i + 1)];
                if (deg >= a0 && deg <= a1) {
                    const float t = (a1 > a0) ? (deg - a0) / (a1 - a0) : 0.0f;
                    val = avgCandela[static_cast<std::size_t>(i)] * (1.0f - t) +
                          avgCandela[static_cast<std::size_t>(i + 1)] * t;
                    break;
                }
            }
        }
        const std::uint8_t byte = FloatToU8(val / peak);
        out.rgba8[x * 4 + 0] = byte;
        out.rgba8[x * 4 + 1] = byte;
        out.rgba8[x * 4 + 2] = byte;
        out.rgba8[x * 4 + 3] = 255;
    }
    reason.clear();
    return true;
}

} // namespace mikudancestudio::ray
