#pragma once
#include "ray_scene_inputs.hpp"
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <ostream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace ray_scene {
inline bool TraceStage(std::string_view stage) {
    const char* trace = std::getenv("MDS_RAY_TRACE");
    return trace && (stage == "off" || (stage == "on" && std::string_view(trace) == "both"));
}
// Full-resolution inputs to bilateral filtering, tone mapping and FXAA.
struct TraceAttachment {
    const char* filename{};
    unsigned pixelBytes{};
};
inline TraceAttachment RootTraceAttachment(unsigned rootPass) {
    if (rootPass == 1)
        return {"shadow.r8", 1};
    if (rootPass == 13)
        return {"transparent.rgba16f", 8};
    if (rootPass == 30)
        return {"tonemapped.rgba16f", 8};
    return {};
}
// Pixel addresses are in the final frame. Smaller targets use the texel
// containing the same normalized pixel center.
inline void TracePixels(std::ostream& out, const unsigned char* bytes, unsigned w, unsigned h,
                        unsigned stride, std::ptrdiff_t pitch, bool bgra = false) {
    if (!bytes || !w || !h || !stride || std::abs(pitch) < std::ptrdiff_t(w) * stride)
        throw std::runtime_error("invalid pixel trace readback");
    static const auto points = [] {
        const char* env = std::getenv("MDS_RAY_PIXELS");
        std::string_view list(env ? env : "0,0;184,109;150,63");
        std::vector<std::pair<unsigned, unsigned>> result;
        const auto number = [&list](unsigned limit) {
            unsigned n = 0;
            const auto [end, ec] = std::from_chars(list.data(), list.data() + list.size(), n);
            if (ec != std::errc{} || n >= limit)
                throw std::runtime_error("invalid MDS_RAY_PIXELS coordinate");
            list.remove_prefix(end - list.data());
            return n;
        };
        for (;;) {
            const unsigned x = number(width);
            if (list.empty() || list.front() != ',')
                throw std::runtime_error("expected x,y in MDS_RAY_PIXELS");
            list.remove_prefix(1);
            result.emplace_back(x, number(height));
            if (list.empty())
                break;
            if (list.front() != ';')
                throw std::runtime_error("expected ; in MDS_RAY_PIXELS");
            list.remove_prefix(1);
        }
        return result;
    }();
    for (auto [x, y] : points) {
        const auto row = (2 * y + 1) * h / (2 * height);
        const auto column = (2 * x + 1) * w / (2 * width);
        const auto* pixel = bytes + std::ptrdiff_t(row) * pitch + column * stride;
        out << ' ' << x << ',' << y << '=';
        for (unsigned i = 0; i < stride; ++i)
            out << (i ? "," : "") << unsigned(pixel[bgra && i < 3 ? 2 - i : i]);
    }
}
}
