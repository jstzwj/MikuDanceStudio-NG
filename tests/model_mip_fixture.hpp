#pragma once
#include "mikudancestudio/rhi_image.hpp"
#include <algorithm>
#include <array>

namespace model_mip_test {
// One 2x2 footprint per possible RGBA8 sum (0..1020), plus both directions
// of a 2x1 tail (0..510). Vary the distribution and order across channels.
inline mikudancestudio::rhi::RgbaImage Source(unsigned width, unsigned height) {
    mikudancestudio::rhi::RgbaImage image{width, height, {}};
    image.pixels.resize(width * height * 4);
    const unsigned dx = std::min(width, 2u), dy = std::min(height, 2u), count = dx * dy;
    for (unsigned y = 0; y < height; y += dy)
        for (unsigned x = 0; x < width; x += dx) {
            const unsigned block = (y / dy) * (width / dx) + x / dx;
            for (unsigned c = 0; c < 4; ++c) {
                unsigned sum = (block + c * 97) % (count * 255 + 1);
                for (unsigned i = 0; i < count; ++i) {
                    const unsigned value = (c % 2) ? std::min(sum, 255u) : sum / (count - i);
                    sum -= value;
                    const unsigned j = (i + block + c) % count;
                    image.pixels[((y + j / dx) * width + x + j % dx) * 4 + c] =
                        static_cast<std::uint8_t>(value);
                }
            }
        }
    return image;
}
inline constexpr std::array<std::array<unsigned, 2>, 3> sizes{{{64, 64}, {1024, 1}, {1, 1024}}};
}
