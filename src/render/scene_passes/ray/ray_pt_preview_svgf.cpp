#include "mikudancestudio/ray_pt_preview_svgf.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "ray_pt_preview_hlsl.hpp"
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#include "ray_builtin_spirv.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <utility>

namespace mikudancestudio::ray {
namespace {

constexpr unsigned kParams = 0, kLinear = 1, kPosition = 2, kNormal = 3;
constexpr unsigned kHistoryRead = 4, kHistoryWrite = 5, kAtrous = 6, kOutput = 7;
constexpr unsigned kGroupSize = 8;

// The record matches PixelHistory in the shader. Guides and color/alpha are
// packed as FP16, with a material/albedo signature and FP32 moments/history length.
struct PixelHistory {
    std::uint32_t packed[6];
    float mean, secondMoment, length;
};
static_assert(sizeof(PixelHistory) == 36);

using Vec3 = std::array<float, 3>;
using Vec4 = std::array<float, 4>;

struct CameraParams {
    Vec4 eyeTan, rightOrtho, up, forward;
};

struct alignas(16) SvgfParams {
    CameraParams current, previous;
    std::uint32_t width, height, reuseHistory, filmSamples;
    float exposure, historyMax, depthRel, normalDot;
    float alphaMin, padding[3]{};
};
static_assert(sizeof(SvgfParams) == 176);

Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Vec3 Normalize(const Vec3& v, const Vec3& fallback) {
    const float lenSq = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    if (lenSq < 1e-12f)
        return fallback;
    const float inv = 1.0f / std::sqrt(lenSq);
    return {v[0] * inv, v[1] * inv, v[2] * inv};
}

Vec4 WithW(const Vec3& v, float w = 0.0f) {
    return {v[0], v[1], v[2], w};
}

// Match the tracer's camera basis and projection at the pixel center.
CameraParams ToCameraParams(const RayPTCamera& camera) {
    const auto forward =
        Normalize({camera.target[0] - camera.eye[0], camera.target[1] - camera.eye[1],
                   camera.target[2] - camera.eye[2]},
                  {0.0f, 0.0f, 1.0f});
    const auto right = Normalize(Cross(camera.up, forward), {1.0f, 0.0f, 0.0f});
    const auto up = Normalize(Cross(forward, right), {0.0f, 1.0f, 0.0f});
    return {WithW(camera.eye, std::tan(camera.fovYRadians * 0.5f)),
            WithW(right, camera.orthographicHalfHeight), WithW(up), WithW(forward)};
}

enum class Stage : unsigned {
    Temporal,
    Atrous,
    Resolve
};

graphics::ComputeProgramHandle CreateProgram(Stage stage, std::string& reason) {
    using Kind = graphics::ShaderBindingKind;
    constexpr const char* names[] = {"ray_pt_preview_svgf_temporal", "ray_pt_preview_svgf_atrous",
                                     "ray_pt_preview_svgf_resolve"};
    constexpr const char* entries[] = {"PreviewSvgfTemporalCS", "PreviewSvgfAtrousCS",
                                       "PreviewSvgfResolveCS"};
    constexpr const char* defines[] = {"#define MDS_SVGF_TEMPORAL 1\n",
                                       "#define MDS_SVGF_ATROUS_FIRST 1\n", ""};
    const auto index = static_cast<unsigned>(stage);
    graphics::ComputeProgramDesc desc;
    desc.name = names[index];
    desc.entry = entries[index];
    desc.hlsl = defines[index];
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_pt_preview_svgf),
                     rhi::hlsl::ray_pt_preview_svgf_size);
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    const auto assignSpirv = [&](const auto& data) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(data);
        desc.spirv.assign(bytes, bytes + sizeof(data));
    };
    switch (stage) {
    case Stage::Temporal:
        assignSpirv(rhi::spirv::ray_pt_preview_svgf_temporal_cs);
        break;
    case Stage::Atrous:
        assignSpirv(rhi::spirv::ray_pt_preview_svgf_atrous_cs);
        break;
    case Stage::Resolve:
        assignSpirv(rhi::spirv::ray_pt_preview_svgf_resolve_cs);
        break;
    }
#endif
    const auto bind = [&](Kind kind, unsigned slot, std::uint32_t bytes = 0,
                          bool readOnly = false) {
        graphics::ShaderBinding binding;
        binding.kind = kind;
        binding.slot = slot;
        binding.stages = 4;
        binding.bytes = bytes;
        binding.readOnly = readOnly;
        desc.bindings.push_back(binding);
    };
    bind(Kind::Constants, kParams, sizeof(SvgfParams));
    bind(Kind::StorageBuffer, kHistoryRead, 0, true);
    if (stage == Stage::Temporal) {
        bind(Kind::StorageBuffer, kHistoryWrite);
        bind(Kind::StorageTexture, kLinear);
        bind(Kind::StorageTexture, kPosition);
        bind(Kind::StorageTexture, kNormal);
    } else {
        bind(Kind::StorageTexture, kAtrous);
        if (stage == Stage::Resolve)
            bind(Kind::StorageTexture, kOutput);
    }
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

class SvgfComputePass final : public graphics::RenderGraphPass {
public:
    SvgfComputePass(graphics::ComputeProgramHandle program,
                    graphics::RenderGraphComputeBindings bindings, std::uint32_t width,
                    std::uint32_t height)
        : program_(program), bindings_(std::move(bindings)), width_(width), height_(height) {}

    void Setup(graphics::RenderGraphPassBuilder& builder) override {
        const auto groups = [](std::uint32_t size) { return (size - 1) / kGroupSize + 1; };
        builder.DispatchCompute(program_, bindings_, groups(width_), groups(height_), 1);
    }

    void Execute(graphics::RenderGraphContext&) override {}

private:
    graphics::ComputeProgramHandle program_;
    graphics::RenderGraphComputeBindings bindings_;
    std::uint32_t width_, height_;
};

float FiniteClamp(float value, float lo, float hi, float fallback) {
    return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
}

} // namespace

RayPTPreviewSvgfResources::~RayPTPreviewSvgfResources() {
    Release();
}

bool RayPTPreviewSvgfResources::Valid() const {
    return width_ && height_ && params_ && programs_[0] && programs_[1] && programs_[2] &&
           history_[0] && history_[1] && atrous_ && output_;
}

bool RayPTPreviewSvgfResources::Build(std::uint32_t width, std::uint32_t height,
                                      std::string& reason) {
    reason.clear();
    const std::uint64_t pixels = std::uint64_t(width) * height;
    // 128 MiB is the Vulkan minimum guaranteed maxStorageBufferRange; the
    // graphics API doesn't currently expose the actual per-device limit.
    constexpr std::uint64_t kGuaranteedStorageBytes = 128ull * 1024ull * 1024ull;
    if (!pixels || pixels > kGuaranteedStorageBytes / sizeof(PixelHistory)) {
        reason = "ray_pt_preview_svgf_invalid_extent";
        return false;
    }
    if (Valid() && width == width_ && height == height_)
        return true;

    using graphics::Graphics;
    const auto fail = [&] {
        Release();
        return false;
    };
    InvalidateHistory();
    for (unsigned i = 0; i < programs_.size(); ++i) {
        if (!programs_[i])
            programs_[i] = CreateProgram(static_cast<Stage>(i), reason);
        if (!programs_[i])
            return fail();
    }
    if (!params_) {
        const SvgfParams initial{};
        params_ = Graphics::CreateBuffer({graphics::BufferUsage::Constant, sizeof(initial), true},
                                         {&initial, sizeof(initial)}, reason);
        if (!params_)
            return fail();
    }

    for (auto& buffer : history_) {
        if (buffer)
            Graphics::Destroy(buffer);
        graphics::BufferDesc desc{graphics::BufferUsage::Structured,
                                  std::size_t(pixels) * sizeof(PixelHistory), false};
        desc.stride = sizeof(PixelHistory);
        buffer = Graphics::CreateBuffer(desc, {}, reason);
        if (!buffer)
            return fail();
    }
    if (atrous_)
        Graphics::Destroy(atrous_);
    atrous_ = Graphics::CreateComputeTexture({width, height, graphics::GraphicsFormat::Rgba16Float},
                                             reason);
    if (!atrous_)
        return fail();
    if (output_)
        Graphics::Destroy(output_);
    output_ = Graphics::CreateComputeTexture({width, height, graphics::GraphicsFormat::Rgba8Unorm},
                                             reason);
    if (!output_)
        return fail();
    width_ = width;
    height_ = height;
    previousIndex_ = 0;
    return true;
}

bool RayPTPreviewSvgfResources::UpdateParams(const RayPTCamera& camera, float exposure,
                                             std::string& reason, bool allowHistory,
                                             std::uint32_t filmSamples,
                                             const RayPTPreviewSvgfSettings& settings) {
    prepared_ = enqueued_ = false;
    if (!Valid()) {
        reason = "ray_pt_preview_svgf_unavailable";
        return false;
    }
    const auto current = ToCameraParams(camera);
    const SvgfParams params{current,
                            hasHistory_ ? ToCameraParams(previousCamera_) : current,
                            width_,
                            height_,
                            allowHistory && hasHistory_ && settings.historyMax ? 1u : 0u,
                            (std::max)(filmSamples, 1u),
                            std::isfinite(exposure) ? (std::max)(exposure, 0.0f) : 1.0f,
                            float((std::max)(settings.historyMax, 1u)),
                            FiniteClamp(settings.depthRel, 0.0f, 1.0f, 0.05f),
                            FiniteClamp(settings.normalDot, -1.0f, 1.0f, 0.9f),
                            FiniteClamp(settings.alphaMin, 0.0f, 1.0f, 0.05f)};
    prepared_ = graphics::Graphics::WriteBuffer(params_, {&params, sizeof(params)}, reason);
    if (prepared_)
        pendingCamera_ = camera;
    return prepared_;
}

void RayPTPreviewSvgfResources::CommitFrame() {
    if (!prepared_ || !enqueued_)
        return;
    previousIndex_ ^= 1u;
    previousCamera_ = pendingCamera_;
    hasHistory_ = true;
    prepared_ = enqueued_ = false;
}

void RayPTPreviewSvgfResources::InvalidateHistory() {
    hasHistory_ = prepared_ = enqueued_ = false;
}

void RayPTPreviewSvgfResources::Release() {
    using graphics::Graphics;
    if (params_)
        Graphics::Destroy(params_);
    for (auto& program : programs_) {
        if (program)
            Graphics::Destroy(program);
        program = {};
    }
    for (auto& buffer : history_) {
        if (buffer)
            Graphics::Destroy(buffer);
        buffer = {};
    }
    if (atrous_)
        Graphics::Destroy(atrous_);
    if (output_)
        Graphics::Destroy(output_);
    params_ = {};
    atrous_ = output_ = {};
    width_ = height_ = previousIndex_ = 0;
    InvalidateHistory();
}

bool RayPTPreviewSvgfResources::ReadOutputRgba(std::vector<std::uint8_t>& rgba,
                                               std::string& reason) const {
    if (!Valid() || (!hasHistory_ && !enqueued_)) {
        reason = "ray_pt_preview_svgf_frame_not_enqueued";
        return false;
    }
    const auto pitch = std::size_t(width_) * 4;
    rgba.resize(pitch * height_);
    return graphics::Graphics::ReadComputeTexture(output_, rgba.data(), pitch, rgba.size(), reason);
}

bool RayPTPreviewSvgfResources::ReadHistoryLength(std::vector<float>& length,
                                                  std::string& reason) const {
    if (!Valid() || !hasHistory_) {
        reason = "ray_pt_preview_svgf_frame_not_committed";
        return false;
    }
    std::vector<PixelHistory> pixels(std::size_t(width_) * height_);
    if (!graphics::Graphics::ReadBuffer(history_[previousIndex_], pixels.data(),
                                        pixels.size() * sizeof(PixelHistory), reason))
        return false;
    length.resize(pixels.size());
    std::transform(pixels.begin(), pixels.end(), length.begin(),
                   [](const PixelHistory& pixel) { return pixel.length; });
    return true;
}

graphics::ComputeTextureHandle
AddRayPTPreviewSvgfPasses(graphics::RenderGraph& graph, RayPTPreviewSvgfResources& resources,
                          graphics::ComputeTextureHandle linear,
                          graphics::ComputeTextureHandle guidePosition,
                          graphics::ComputeTextureHandle guideNormal) {
    if (!resources.Valid() || !resources.prepared_ || resources.enqueued_ || !linear ||
        !guidePosition || !guideNormal)
        return {};
    const auto params = graph.ImportBuffer(resources.params_);
    const auto previous = graph.ImportBuffer(resources.history_[resources.previousIndex_]);
    const auto current = graph.ImportBuffer(resources.history_[resources.previousIndex_ ^ 1u]);
    const auto atrous = graph.ImportComputeTexture(resources.atrous_);
    const auto output = graph.ImportComputeTexture(resources.output_);
    if (!params || !previous || !current || !atrous || !output)
        return {};

    graphics::RenderGraphComputeBindings temporalBindings;
    temporalBindings.buffers = {
        {kParams, params}, {kHistoryRead, previous}, {kHistoryWrite, current}};
    temporalBindings.graphStorageTextures = {
        {kLinear, linear}, {kPosition, guidePosition}, {kNormal, guideNormal}};
    graphics::RenderGraphComputeBindings atrousBindings;
    atrousBindings.buffers = {{kParams, params}, {kHistoryRead, current}};
    atrousBindings.graphStorageTextures = {{kAtrous, atrous}};
    auto resolveBindings = atrousBindings;
    resolveBindings.graphStorageTextures.push_back({kOutput, output});

    const auto add = [&](Stage stage, const char* name, graphics::RenderGraphComputeBindings b) {
        return graph
            .AddPass<SvgfComputePass>(name, resources.programs_[static_cast<unsigned>(stage)],
                                      std::move(b), resources.width_, resources.height_)
            .HasComputeWork();
    };
    resources.enqueued_ =
        add(Stage::Temporal, "ray_pt_preview_svgf_temporal", std::move(temporalBindings)) &&
        add(Stage::Atrous, "ray_pt_preview_svgf_atrous", std::move(atrousBindings)) &&
        add(Stage::Resolve, "ray_pt_preview_svgf_resolve", std::move(resolveBindings));
    return resources.enqueued_ ? output : graphics::ComputeTextureHandle{};
}

} // namespace mikudancestudio::ray
