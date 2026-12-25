#include "ray_texture_io.hpp"

#include <algorithm>
#include <array>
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

using Radiance = std::array<float, 3>;
constexpr float Pi = 3.14159265359f;

// Solid-angle weighted box reduction in linear light. Clip to the exact
// boundaries of source texels, including odd sizes and non-2:1 inputs.
std::vector<Radiance> EnvironmentGrid(const LoadedRayImage& image, unsigned width) {
    const unsigned height = width / 2;
    const double dx = double(image.width) / width, dy = double(image.height) / height;
    const double angle = double(Pi) / image.height;
    const float scale = image.rgbmMaxRange / (255.f * 255.f);
    std::vector<Radiance> grid(width * height);
    for (unsigned y = 0; y < height; ++y) {
        const double top = y * dy, bottom = (y + 1) * dy;
        const double area = dx * (std::cos(top * angle) - std::cos(bottom * angle));
        for (unsigned j = unsigned(top); j < bottom && j < image.height; ++j) {
            const double band = std::cos(std::max(top, double(j)) * angle) -
                                std::cos(std::min(bottom, double(j + 1)) * angle);
            for (unsigned x = 0; x < width; ++x) {
                const double left = x * dx, right = (x + 1) * dx;
                auto& pixel = grid[y * width + x];
                for (unsigned i = unsigned(left); i < right && i < image.width; ++i) {
                    const auto* src = &image.rgba8[4 * (std::size_t(j) * image.width + i)];
                    const double overlap =
                        std::min(right, double(i + 1)) - std::max(left, double(i));
                    const float weight = src[3] * scale * float(band * overlap / area);
                    for (int c = 0; c < 3; ++c)
                        pixel[c] += weight * src[c];
                }
            }
        }
    }
    return grid;
}

// Importance-sample GGX half vectors about V=N. Reflection maps them to
// a distribution proportional to D/4. Only N.L remains in the normalized
// convolution. Longitude shifts are shared by a whole output row.
void FilterEnvironmentLevel(LoadedRayImage& image, unsigned row, unsigned width, float rough,
                            const std::vector<Radiance>& grid) {
    const float alpha = rough * rough;
    const unsigned count = width >= 256 ? 128 : width >= 128 ? 256 : 512;
    const unsigned stride = width * 2;
    std::vector<Radiance> line(width);
    for (unsigned y = 0; y < width / 2; ++y) {
        std::fill(line.begin(), line.end(), Radiance{});
        const float theta = (y + .5f) * (2.f * Pi / width);
        const float sinT = std::sin(theta), cosT = std::cos(theta);
        float total = 0.f;
        for (unsigned s = 0; s < count; ++s) {
            // Sample the visible hemisphere only (tan^2(thetaH) <= 1).
            const float u = (s + .5f) / (count * (1.f + alpha * alpha));
            const float tanSq = alpha * alpha * u / (1.f - u);
            const float z = (1.f - tanSq) / (1.f + tanSq);
            const float radius = std::sqrt(std::max(0.f, 1.f - z * z));
            const float phi = s * 2.39996323f;
            const float east = radius * std::sin(phi), south = radius * std::cos(phi);
            const float longitude = std::atan2(east, z * sinT + south * cosT);
            const float latitude = std::acos(std::clamp(z * cosT - south * sinT, -1.f, 1.f));
            const float px = longitude * (width / Pi) + .5f + stride;
            const float py = std::clamp(latitude * (width / Pi) - .5f, 0.f, float(width - 1));
            unsigned x0 = unsigned(px) % stride;
            const auto* a = grid.data() + unsigned(py) * stride;
            const auto* b = grid.data() + std::min(unsigned(py) + 1, width - 1) * stride;
            const float fx = px - std::floor(px), fy = py - std::floor(py);
            total += z;
            for (auto& v : line) {
                const unsigned x1 = x0 + 1 == stride ? 0 : x0 + 1;
                for (int c = 0; c < 3; ++c) {
                    const float top = a[x0][c] + (a[x1][c] - a[x0][c]) * fx;
                    const float bottom = b[x0][c] + (b[x1][c] - b[x0][c]) * fx;
                    v[c] += z * (top + (bottom - top) * fy);
                }
                x0 += 2;
                if (x0 >= stride)
                    x0 -= stride;
            }
        }
        for (unsigned x = 0; x < width; ++x) {
            const auto& v = line[x];
            auto* dst = &image.rgba8[4 * (std::size_t(row + y) * image.width + x)];
            EncodeRgbmPixel(v[0] / total, v[1] / total, v[2] / total, image.rgbmMaxRange, dst);
        }
    }
}

} // namespace

std::uint32_t PrefilterRayEnvironment(LoadedRayImage& image) {
    // Keep level zero intact for the sky and traced rays. The six extra
    // rectangles have heights 4,2,1,1,1,1 units (see ReadEnvironmentLevel).
    const unsigned unit = std::min(32u, image.width / 8);
    if (!unit || !image.height || image.height > 16384u - 10 * unit ||
        !(image.rgbmMaxRange > 0.f) ||
        image.rgba8.size() != std::size_t(image.width) * image.height * 4)
        return 0;
    unsigned row = image.height;
    image.rgba8.resize(std::size_t(image.width) * (row + 10 * unit) * 4);
    std::vector<Radiance> grid;
    for (unsigned level = 1; level <= 6; ++level) {
        const unsigned width = (8 * unit) >> std::min(level - 1, 2u);
        if (level <= 3)
            grid = EnvironmentGrid(image, 2 * width);
        FilterEnvironmentLevel(image, row, width, level / 6.f, grid);
        row += width / 2;
    }
    const auto original = image.height;
    image.height = row;
    return original;
}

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
            reason = std::string("hdr_load_failed: ") +
                     (stbi_failure_reason() ? stbi_failure_reason() : "");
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
            s += nums[candelaOffset + std::size_t(h) * std::size_t(nVert) +
                      static_cast<std::size_t>(i)];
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
