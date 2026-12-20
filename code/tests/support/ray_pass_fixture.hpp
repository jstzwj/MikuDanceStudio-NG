#pragma once
// Shared fixture for the Ray-MMD pass tests: target declarations, a one-frame
// harness over the public graphics API, and the pass-output comparators.
//
// Scope: this header deliberately does not depend on the Render downscaler
// (src/render/scene_passes/ray_*.{hpp,cpp}). Passes are supplied by the caller
// through RenderGraph::AddPass, so the same fixture serves structure tests
// (Null device), pixel tests (Vulkan/D3D11) and pass-level A/B tests.
//
// Device lifetime: GraphicsHost installs one process-wide runtime, so one
// harness owns one submitted frame. Build a new harness for the next frame
// instead of reusing one.
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics/types.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ray_acceptance {
using namespace mikudancestudio::graphics;

// Ratio -> texel extent. Same rule as the Ray downscaler: truncate, then clamp
// a non-empty axis to one texel (RayScaledExtent in
// src/render/scene_passes/ray/ray_bloom_slice.cpp). A zero extent or a
// non-positive ratio stays zero so a bad declaration fails loudly instead of
// silently rendering a one-texel target.
inline std::uint32_t RayScaledExtent(std::uint32_t extent, float ratio) {
    if (!extent || !(ratio > 0.0f))
        return 0;
    const auto scaled = static_cast<std::uint32_t>(extent * ratio);
    return scaled ? scaled : 1;
}

struct RayTargetSpec {
    std::string name;
    GraphicsFormat format = GraphicsFormat::Rgba8Unorm;
    // ViewportRatio attribute; 1/1 is the full scene extent.
    float widthRatio = 1.0f;
    float heightRatio = 1.0f;
    // Persistent targets are allocated immediately, so the public API can
    // export and read them back. Transient targets are allocated during
    // Compile and cannot be read back.
    bool persistent = true;
};

inline RenderTextureDesc RayTargetDesc(const RayTargetSpec& spec, std::uint32_t viewportWidth,
                                       std::uint32_t viewportHeight, std::string& reason) {
    RenderTextureDesc description;
    description.width = RayScaledExtent(viewportWidth, spec.widthRatio);
    description.height = RayScaledExtent(viewportHeight, spec.heightRatio);
    if (!description.width || !description.height) {
        reason = "ray_target_invalid_extent:" + spec.name;
        return {};
    }
    description.format = spec.format;
    description.access =
        TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

// Half-precision helpers. ULP comparison works on the half bit pattern (the
// stored representation), not on a float round trip, so a NaN payload or an
// infinity is compared exactly instead of being coerced.
inline bool RayHalfIsNan(std::uint16_t bits) {
    return (bits & 0x7c00u) == 0x7c00u && (bits & 0x03ffu) != 0;
}
inline bool RayHalfIsInf(std::uint16_t bits) {
    return (bits & 0x7fffu) == 0x7c00u;
}
inline int RayHalfOrdered(std::uint16_t bits) {
    return (bits & 0x8000u) ? -static_cast<int>(bits & 0x7fffu) : static_cast<int>(bits & 0x7fffu);
}
inline std::uint32_t RayHalfUlpDistance(std::uint16_t a, std::uint16_t b) {
    if (RayHalfIsNan(a) || RayHalfIsNan(b) || RayHalfIsInf(a) || RayHalfIsInf(b))
        return a == b ? 0u : 0xffffffffu;
    const auto distance = RayHalfOrdered(a) - RayHalfOrdered(b);
    return static_cast<std::uint32_t>(distance < 0 ? -distance : distance);
}
inline std::uint16_t RayFloatToHalf(float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    const auto sign = static_cast<std::uint16_t>((bits >> 16) & 0x8000u);
    const int exponent = static_cast<int>((bits >> 23) & 0xffu) - 127 + 15;
    const auto mantissa = bits & 0x7fffffu;
    if (((bits >> 23) & 0xffu) == 0xffu)
        return static_cast<std::uint16_t>(sign | 0x7c00u | (mantissa ? 0x0200u : 0u));
    if (exponent >= 0x1f)
        return static_cast<std::uint16_t>(sign | 0x7c00u);
    if (exponent <= 0) {
        if (exponent < -10)
            return sign;
        std::uint32_t subnormal = (mantissa | 0x800000u) >> (1 - exponent);
        subnormal = (subnormal + 0x1000u) >> 13;
        return static_cast<std::uint16_t>(sign | subnormal);
    }
    std::uint32_t rounded = mantissa + 0x1000u;
    if (rounded & 0x800000u) {
        rounded = 0;
        if (exponent + 1 >= 0x1f)
            return static_cast<std::uint16_t>(sign | 0x7c00u);
        return static_cast<std::uint16_t>(sign | std::uint16_t((exponent + 1) << 10));
    }
    return static_cast<std::uint16_t>(sign | std::uint16_t(exponent << 10) |
                                      std::uint16_t(rounded >> 13));
}
inline float RayHalfToFloat(std::uint16_t bits) {
    const std::uint32_t sign = (bits & 0x8000u) ? 0x80000000u : 0u;
    std::uint32_t exponent = (bits >> 10) & 0x1fu;
    std::uint32_t mantissa = bits & 0x03ffu;
    std::uint32_t result = 0;
    if (exponent == 0x1fu) {
        result = sign | 0x7f800000u | (mantissa << 13);
    } else if (exponent == 0) {
        if (!mantissa)
            result = sign;
        else {
            int shift = 0;
            while ((mantissa & 0x0400u) == 0) {
                mantissa <<= 1;
                ++shift;
            }
            mantissa &= 0x03ffu;
            result = sign | std::uint32_t((127 - 15 - shift) << 23) | (mantissa << 13);
        }
    } else {
        result = sign | std::uint32_t((int(exponent) - 15 + 127) << 23) | (mantissa << 13);
    }
    float value = 0;
    std::memcpy(&value, &result, sizeof value);
    return value;
}

// One comparison result. Elements are (pixel * channels + channel) units.
struct RayDifference {
    std::size_t mismatchingElements = 0;
    std::size_t outsideTolerance = 0;
    std::size_t nonFiniteMismatches = 0;
    // Largest distance in the compared unit: UNORM8 code steps, half ULPs or
    // binary32 ULPs, depending on the target format.
    std::uint32_t maximum = 0;
    std::size_t firstMismatch = 0;
    bool alphaMismatch = false;

    bool Accepted() const { return outsideTolerance == 0 && nonFiniteMismatches == 0; }
    bool Exact() const { return Accepted() && mismatchingElements == 0; }
    // Same contract as self_shadow_compare.hpp: nothing outside tolerance and
    // no coverage change.
    std::string Summary() const {
        return "mismatching=" + std::to_string(mismatchingElements) +
               " outside=" + std::to_string(outsideTolerance) +
               " nonfinite=" + std::to_string(nonFiniteMismatches) +
               " max=" + std::to_string(maximum) + " first=" + std::to_string(firstMismatch) +
               (alphaMismatch ? " alpha_mismatch" : "");
    }
};

enum class RayToleranceUnit {
    CodeStep,
    HalfUlp,
    Binary32Ulp
};
enum class RayCompareMode {
    Exact,
    WithinSteps,
    WithinHalfUlp,
    WithinUlp,
};

namespace detail {
inline std::size_t RayChannelCount(GraphicsFormat format) {
    switch (format) {
    case GraphicsFormat::Rgba8Unorm:
    case GraphicsFormat::Rgba8Srgb:
    case GraphicsFormat::Rgba16Float:
        return 4;
    case GraphicsFormat::Rg8Unorm:
        return 2;
    case GraphicsFormat::R8Unorm:
    case GraphicsFormat::R16Float:
    case GraphicsFormat::R32Float:
        return 1;
    default:
        throw std::runtime_error("ray_compare_unsupported_format");
    }
}

// Bytes per channel, not per texel: Rg8Unorm is two one-byte channels, while
// R16Float is one two-byte channel.
inline std::size_t RayBytesPerChannel(GraphicsFormat format) {
    switch (format) {
    case GraphicsFormat::Rgba8Unorm:
    case GraphicsFormat::Rgba8Srgb:
    case GraphicsFormat::R8Unorm:
    case GraphicsFormat::Rg8Unorm:
        return 1;
    case GraphicsFormat::Rgba16Float:
    case GraphicsFormat::R16Float:
        return 2;
    case GraphicsFormat::R32Float:
        return 4;
    default:
        throw std::runtime_error("ray_compare_unsupported_format");
    }
}

inline bool RayIsHalfFormat(GraphicsFormat format) {
    return format == GraphicsFormat::Rgba16Float || format == GraphicsFormat::R16Float;
}
inline bool RayIsBinary32Format(GraphicsFormat format) {
    return format == GraphicsFormat::R32Float;
}
inline bool RayIsUnorm8Format(GraphicsFormat format) {
    return RayBytesPerChannel(format) == 1;
}

inline void RequireSameShape(const RenderTargetReadback& a, const RenderTargetReadback& b) {
    if (a.format != b.format || a.width != b.width || a.height != b.height || !a.width || !a.height)
        throw std::runtime_error("ray_compare_shape_mismatch");
    const auto elements = std::size_t(a.width) * a.height * RayChannelCount(a.format);
    if (a.bytes.size() != elements * RayBytesPerChannel(a.format) ||
        b.bytes.size() != a.bytes.size())
        throw std::runtime_error("ray_compare_extent_mismatch");
}

// binary32 ULP helpers. Same shape as the half helpers above: order the bit
// pattern so adjacent representable values are one apart, and never compare a
// NaN or an infinity numerically.
inline bool RayBinary32IsNan(std::uint32_t bits) {
    return (bits & 0x7f800000u) == 0x7f800000u && (bits & 0x007fffffu) != 0;
}
inline bool RayBinary32IsInf(std::uint32_t bits) {
    return (bits & 0x7fffffffu) == 0x7f800000u;
}
inline int RayBinary32Ordered(std::uint32_t bits) {
    return (bits & 0x80000000u) ? -static_cast<int>(bits & 0x7fffffffu)
                                : static_cast<int>(bits & 0x7fffffffu);
}
inline std::uint32_t RayBinary32UlpDistance(std::uint32_t a, std::uint32_t b) {
    if (RayBinary32IsNan(a) || RayBinary32IsNan(b) || RayBinary32IsInf(a) || RayBinary32IsInf(b))
        return a == b ? 0u : 0xffffffffu;
    const auto distance = RayBinary32Ordered(a) - RayBinary32Ordered(b);
    return static_cast<std::uint32_t>(distance < 0 ? -distance : distance);
}
} // namespace detail

// Compare two readbacks of the same shape.
//
// Exact is tolerance zero in the format's natural unit and works for every
// supported format. WithinSteps is the UNORM8 contract (per channel code steps,
// alpha byte exact). WithinHalfUlp is the RGBA16F contract (one half step).
// WithinUlp dispatches on the format: half ULP for RGBA16F/R16F, binary32 ULP
// for R32F, which is the trusted Wine/A-B channel because wined3d and DXVK
// read R32F bit-identically. NaN and infinity must match bit exactly in every
// mode and never take part in a numeric comparison.
inline RayDifference RayCompare(const RenderTargetReadback& reference,
                                const RenderTargetReadback& candidate, RayCompareMode mode,
                                unsigned tolerance = 0) {
    detail::RequireSameShape(reference, candidate);
    const auto channels = detail::RayChannelCount(reference.format);
    const auto perChannel = detail::RayBytesPerChannel(reference.format);
    const bool half = detail::RayIsHalfFormat(reference.format);
    const bool binary32 = detail::RayIsBinary32Format(reference.format);
    if (mode == RayCompareMode::WithinSteps && !detail::RayIsUnorm8Format(reference.format))
        throw std::runtime_error("ray_compare_steps_requires_unorm8");
    if (mode == RayCompareMode::WithinHalfUlp && !half)
        throw std::runtime_error("ray_compare_half_ulp_requires_half_format");
    if (mode == RayCompareMode::WithinUlp && !(half || binary32))
        throw std::runtime_error("ray_compare_ulp_requires_float_format");
    RayDifference difference;
    auto record = [&](std::size_t element, std::uint32_t distance, bool outside) {
        if (distance) {
            ++difference.mismatchingElements;
            difference.maximum = std::max(difference.maximum, distance);
            if (!difference.firstMismatch && difference.mismatchingElements == 1)
                difference.firstMismatch = element;
        }
        if (outside)
            ++difference.outsideTolerance;
    };
    auto recordNonFinite = [&](std::size_t element, bool equal) {
        if (equal)
            return;
        ++difference.nonFiniteMismatches;
        ++difference.mismatchingElements;
        if (!difference.firstMismatch && difference.mismatchingElements == 1)
            difference.firstMismatch = element;
    };
    for (std::size_t element = 0; element < reference.bytes.size() / perChannel; ++element) {
        const auto* left = reference.bytes.data() + element * perChannel;
        const auto* right = candidate.bytes.data() + element * perChannel;
        const auto channel = element % channels;
        const bool alpha = channels == 4 && channel == 3;
        // Exact is format independent bit equality; a different bit pattern is
        // a mismatch even when the values compare equal (+0 vs -0, NaN payload).
        if (mode == RayCompareMode::Exact) {
            if (std::memcmp(left, right, perChannel) != 0) {
                if (alpha)
                    difference.alphaMismatch = true;
                record(element, 1, true);
            }
            continue;
        }
        if (binary32) {
            std::uint32_t a = 0, b = 0;
            std::memcpy(&a, left, 4);
            std::memcpy(&b, right, 4);
            if (detail::RayBinary32IsNan(a) || detail::RayBinary32IsNan(b) ||
                detail::RayBinary32IsInf(a) || detail::RayBinary32IsInf(b)) {
                recordNonFinite(element, a == b);
                continue;
            }
            const auto distance = detail::RayBinary32UlpDistance(a, b);
            record(element, distance, distance > (mode == RayCompareMode::Exact ? 0u : tolerance));
            continue;
        }
        if (half) {
            std::uint16_t a = 0, b = 0;
            std::memcpy(&a, left, 2);
            std::memcpy(&b, right, 2);
            if (RayHalfIsNan(a) || RayHalfIsNan(b) || RayHalfIsInf(a) || RayHalfIsInf(b)) {
                recordNonFinite(element, a == b);
                continue;
            }
            const auto distance = RayHalfUlpDistance(a, b);
            record(element, distance, distance > (mode == RayCompareMode::Exact ? 0u : tolerance));
            continue;
        }
        const auto distance = static_cast<std::uint32_t>(std::abs(int(*left) - int(*right)));
        const bool outside =
            alpha ? distance != 0 : distance > (mode == RayCompareMode::Exact ? 0u : tolerance);
        if (alpha && distance)
            difference.alphaMismatch = true;
        record(element, distance, outside);
    }
    return difference;
}

inline RayDifference RayCompareExact(const RenderTargetReadback& reference,
                                     const RenderTargetReadback& candidate) {
    return RayCompare(reference, candidate, RayCompareMode::Exact, 0);
}

inline RayDifference RayCompareSteps(const RenderTargetReadback& reference,
                                     const RenderTargetReadback& candidate, unsigned steps) {
    return RayCompare(reference, candidate, RayCompareMode::WithinSteps, steps);
}

inline RayDifference RayCompareHalfUlp(const RenderTargetReadback& reference,
                                       const RenderTargetReadback& candidate, unsigned ulp = 1) {
    return RayCompare(reference, candidate, RayCompareMode::WithinHalfUlp, ulp);
}

// Format-dispatched ULP comparison: half for 16F targets, binary32 for R32F.
// This is the entry point pass A/B tests should use for float targets.
inline RayDifference RayCompareUlp(const RenderTargetReadback& reference,
                                   const RenderTargetReadback& candidate, unsigned ulp = 1) {
    return RayCompare(reference, candidate, RayCompareMode::WithinUlp, ulp);
}

// Counts NaN/Inf locations (element index) so a caller can report which texels
// changed class. An empty result on both sides means the images have no
// exceptional values.
inline std::vector<std::size_t> RayNonFiniteElements(const RenderTargetReadback& image) {
    const bool half = detail::RayIsHalfFormat(image.format);
    const bool binary32 = detail::RayIsBinary32Format(image.format);
    if (!half && !binary32)
        return {};
    const auto perChannel = detail::RayBytesPerChannel(image.format);
    std::vector<std::size_t> elements;
    for (std::size_t element = 0; element < image.bytes.size() / perChannel; ++element) {
        const auto* bytes = image.bytes.data() + element * perChannel;
        if (half) {
            std::uint16_t bits = 0;
            std::memcpy(&bits, bytes, 2);
            if (RayHalfIsNan(bits) || RayHalfIsInf(bits))
                elements.push_back(element);
        } else {
            std::uint32_t bits = 0;
            std::memcpy(&bits, bytes, 4);
            if (detail::RayBinary32IsNan(bits) || detail::RayBinary32IsInf(bits))
                elements.push_back(element);
        }
    }
    return elements;
}

// One-frame harness. Owns the GraphicsHost and a RenderGraph; the caller
// declares targets, adds passes through Graph(), and then calls
// CompileAndSubmit once. The harness stays readable after submission so
// persistent targets can be compared.
class RayPassHarness {
public:
    RayPassHarness(GraphicsDeviceType deviceType, std::uint32_t width, std::uint32_t height,
                   const RenderGraphOptions& options = {})
        : width_(width), height_(height), graph_(options) {
        host_ = GraphicsHost::CreateOffscreen(width, height, deviceType, reason_);
    }
    ~RayPassHarness() = default;
    RayPassHarness(const RayPassHarness&) = delete;
    RayPassHarness& operator=(const RayPassHarness&) = delete;

    bool Ready() const { return static_cast<bool>(host_); }
    const std::string& Reason() const { return reason_; }
    std::uint32_t Width() const { return width_; }
    std::uint32_t Height() const { return height_; }
    GraphicsDeviceType DeviceType() const {
        return host_ ? host_->DeviceType() : GraphicsDeviceType::Unknown;
    }
    RenderGraph& Graph() { return graph_; }
    RenderGraphStats Stats() const { return graph_.Stats(); }

    bool Begin(std::string& reason) {
        if (!host_) {
            reason = "graphics_host_unavailable:" + reason_;
            return false;
        }
        return graph_.Begin(reason);
    }

    RenderGraphTextureHandle AddTarget(const RayTargetSpec& spec, std::string& reason) {
        if (!host_) {
            reason = "graphics_host_unavailable:" + reason_;
            return {};
        }
        RayTargetRecord record;
        record.spec = spec;
        record.description = RayTargetDesc(spec, width_, height_, reason);
        if (!record.description.width || !record.description.height)
            return {};
        record.graph = spec.persistent ? graph_.CreatePersistentTexture(record.description)
                                       : graph_.CreateTexture(record.description);
        if (!record.graph) {
            reason = "ray_target_creation_failed:" + spec.name;
            return {};
        }
        if (spec.persistent) {
            record.exported = graph_.ExportTexture(record.graph);
            if (!record.exported) {
                reason = "ray_target_export_failed:" + spec.name;
                return {};
            }
        }
        targets_.push_back(record);
        return record.graph;
    }

    // Ends the graph, compiles it and submits the frame. Caller must not have
    // an active GraphicsHost frame.
    bool CompileAndSubmit(RenderGraphTextureHandle finalOutput, std::string& reason) {
        if (!host_) {
            reason = "graphics_host_unavailable:" + reason_;
            return false;
        }
        graph_.SetFinalOutput(finalOutput);
        if (!graph_.End(reason))
            return false;
        CommandBuffer commands;
        RenderTextureHandle compiled;
        if (!graph_.Compile(commands, compiled, reason))
            return false;
        compiledFinal_ = compiled;
        return host_->SubmitCommandBuffer(commands, nullptr, reason);
    }

    bool Read(const std::string& name, RenderTargetReadback& readback, std::string& reason) {
        const auto* record = Find(name);
        if (!record) {
            reason = "ray_unknown_target:" + name;
            return false;
        }
        if (!record->exported) {
            reason = "ray_target_not_exportable:" + name +
                     " (declare RayTargetSpec::persistent to read it back)";
            return false;
        }
        if (!host_) {
            reason = "graphics_host_unavailable:" + reason_;
            return false;
        }
        return host_->ReadTarget(record->exported, readback, reason);
    }

    const RenderTextureDesc* Description(const std::string& name) const {
        const auto* record = Find(name);
        return record ? &record->description : nullptr;
    }

    RenderTextureHandle ExportedHandle(const std::string& name) const {
        const auto* record = Find(name);
        return record ? record->exported : RenderTextureHandle{};
    }

private:
    struct RayTargetRecord {
        RayTargetSpec spec;
        RenderTextureDesc description;
        RenderGraphTextureHandle graph;
        RenderTextureHandle exported;
    };

    const RayTargetRecord* Find(const std::string& name) const {
        for (const auto& record : targets_)
            if (record.spec.name == name)
                return &record;
        return nullptr;
    }

    std::unique_ptr<GraphicsHost> host_;
    std::uint32_t width_ = 0, height_ = 0;
    RenderGraph graph_;
    std::vector<RayTargetRecord> targets_;
    RenderTextureHandle compiledFinal_;
    std::string reason_;
};

} // namespace ray_acceptance
