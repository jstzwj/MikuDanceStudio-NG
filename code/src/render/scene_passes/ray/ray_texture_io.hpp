#pragma once

#include "mikudancestudio/graphics/graphics.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace mikudancestudio::ray {

struct LoadedRayImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba8;
    // > 0.0f when encoded as RGBM HDR (rgb * (a * rgbmMaxRange)); 0.0f for normal RGBA8.
    float rgbmMaxRange = 0.0f;
};

// Load an HDR (.hdr Radiance RGBE) or LDR (.png/.jpg/.bmp/.tga) equirectangular
// environment map and encode it as RGBM RGBA8 (linear HDR up to rgbmMaxRange).
bool LoadRayEnvironmentImage(const std::filesystem::path& path, LoadedRayImage& out,
                             std::string& reason);

// Append GGX-filtered rows for IBL. Returns the original height for the
// shader, or zero if the texture must be kept as a standalone image.
std::uint32_t PrefilterRayEnvironment(LoadedRayImage& image);

// Load a 2D material texture (.png/.jpg/.bmp/.tga/.hdr) as RGBA8.
bool LoadRayTextureImage(const std::filesystem::path& path, LoadedRayImage& out,
                         std::string& reason);

// Load a 1D/2D IES angular profile (.ies ASCII LM-63-2002 OR image texture) into
// a 256x1 RGBA8 intensity LUT texture (U = polar angle theta in [0, pi]).
bool LoadRayIesProfileImage(const std::filesystem::path& path, LoadedRayImage& out,
                            std::string& reason);

// Resolve a potentially relative texture path against `baseDir` (e.g. `.ray.txt` folder).
std::filesystem::path ResolveRayTexturePath(const std::string& rawPath,
                                            const std::filesystem::path& baseDir);

} // namespace mikudancestudio::ray
