#include "mikudancestudio/ray_pt_preview_denoise.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "ray_pt_preview_hlsl.hpp"
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#include "ray_builtin_spirv.hpp"
#endif

namespace mikudancestudio::ray {
namespace {

constexpr std::uint32_t kGroupSize = 8;
constexpr unsigned kInputSlot = 0;
constexpr unsigned kOutputSlot = 1;
constexpr unsigned kParamsSlot = 2;

struct alignas(16) DenoiseParams {
    float exposure = 1.0f;
    float tolerance = 0.08f;
    float padding[2]{};
};

graphics::ComputeProgramHandle CreatePreviewProgram(bool scale, std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = scale ? "ray_pt_preview_scale" : "ray_pt_preview_denoise";
    desc.entry = scale ? "PreviewScaleCS" : "PreviewDenoiseCS";
    const auto* hlsl = scale ? rhi::hlsl::ray_pt_preview_scale : rhi::hlsl::ray_pt_preview_denoise;
    const auto hlslSize =
        scale ? rhi::hlsl::ray_pt_preview_scale_size : rhi::hlsl::ray_pt_preview_denoise_size;
    desc.hlsl.assign(reinterpret_cast<const char*>(hlsl), hlslSize);
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    const auto* spirv = reinterpret_cast<const std::uint8_t*>(
        scale ? rhi::spirv::ray_pt_preview_scale_cs : rhi::spirv::ray_pt_preview_denoise_cs);
    const auto spirvSize = scale ? sizeof(rhi::spirv::ray_pt_preview_scale_cs)
                                 : sizeof(rhi::spirv::ray_pt_preview_denoise_cs);
    desc.spirv.assign(spirv, spirv + spirvSize);
#endif
    const auto bind = [&](graphics::ShaderBindingKind kind, unsigned slot, unsigned bytes = 0) {
        graphics::ShaderBinding binding;
        binding.kind = kind;
        binding.slot = slot;
        binding.stages = 4;
        binding.bytes = bytes;
        desc.bindings.push_back(binding);
    };
    bind(graphics::ShaderBindingKind::StorageTexture, kInputSlot);
    bind(graphics::ShaderBindingKind::StorageTexture, kOutputSlot);
    if (!scale)
        bind(graphics::ShaderBindingKind::Constants, kParamsSlot, sizeof(DenoiseParams));
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

void DispatchPreview(graphics::RenderGraphPassBuilder& builder,
                     graphics::ComputeProgramHandle program, graphics::ComputeTextureHandle input,
                     graphics::ComputeTextureHandle output, std::uint32_t width,
                     std::uint32_t height, graphics::RenderGraphBufferHandle params = {}) {
    graphics::RenderGraphComputeBindings bindings;
    bindings.graphStorageTextures = {{kInputSlot, input}, {kOutputSlot, output}};
    if (params)
        bindings.buffers.push_back({kParamsSlot, params});
    // Reject an aliased dispatch rather than letting the pass corrupt the film/snapshot.
    if (input.value == output.value)
        program = {};
    const auto groupCount = [](std::uint32_t size) {
        return size / kGroupSize + (size % kGroupSize != 0);
    };
    builder.DispatchCompute(program, bindings, groupCount(width), groupCount(height), 1);
}

} // namespace

RayPTPreviewDenoiseResources::~RayPTPreviewDenoiseResources() {
    Release();
}

bool RayPTPreviewDenoiseResources::Build(std::uint32_t width, std::uint32_t height,
                                         std::string& reason) {
    reason.clear();
    if (!width || !height) {
        reason = "ray_pt_preview_invalid_extent";
        return false;
    }
    if (Valid() && width == width_ && height == height_)
        return true;

    using graphics::Graphics;
    if (!program_) {
        program_ = CreatePreviewProgram(false, reason);
        if (!program_)
            return false;
        const DenoiseParams defaults;
        params_ = Graphics::CreateBuffer({graphics::BufferUsage::Constant, sizeof(defaults), true},
                                         {&defaults, sizeof(defaults)}, reason);
        if (!params_) {
            Release();
            return false;
        }
    }
    const auto output = Graphics::CreateComputeTexture(
        {width, height, graphics::GraphicsFormat::Rgba8Unorm}, reason);
    if (!output)
        return false;
    if (output_)
        Graphics::Destroy(output_);
    output_ = output;
    width_ = width;
    height_ = height;
    return true;
}

bool RayPTPreviewDenoiseResources::UpdateParams(float exposure, float tolerance,
                                                std::string& reason) {
    if (!Valid()) {
        reason = "ray_pt_preview_denoise_unavailable";
        return false;
    }
    const DenoiseParams params{exposure, tolerance};
    return graphics::Graphics::WriteBuffer(params_, {&params, sizeof(params)}, reason);
}

bool RayPTPreviewDenoiseResources::ReadOutputRgba(std::vector<std::uint8_t>& rgba,
                                                  std::string& reason) const {
    if (!Valid()) {
        reason = "ray_pt_preview_denoise_unavailable";
        return false;
    }
    const std::size_t rowPitch = std::size_t(width_) * 4;
    rgba.resize(rowPitch * height_);
    return graphics::Graphics::ReadComputeTexture(output_, rgba.data(), rowPitch, rgba.size(),
                                                  reason);
}

void RayPTPreviewDenoiseResources::Release() {
    using graphics::Graphics;
    if (output_)
        Graphics::Destroy(output_);
    if (params_)
        Graphics::Destroy(params_);
    if (program_)
        Graphics::Destroy(program_);
    output_ = {};
    params_ = {};
    program_ = {};
    width_ = 0;
    height_ = 0;
}

RayPTPreviewDenoiseGraphHandles
ImportRayPTPreviewDenoiseResources(graphics::RenderGraph& graph,
                                   const RayPTPreviewDenoiseResources& resources) {
    return {graph.ImportBuffer(resources.params_), graph.ImportComputeTexture(resources.output_)};
}

RayPTPreviewDenoisePass::RayPTPreviewDenoisePass(const RayPTPreviewDenoiseResources& resources,
                                                 graphics::ComputeTextureHandle linear,
                                                 RayPTPreviewDenoiseGraphHandles handles)
    : resources_(resources), linear_(linear), handles_(handles) {
}

void RayPTPreviewDenoisePass::Setup(graphics::RenderGraphPassBuilder& builder) {
    DispatchPreview(builder, resources_.program_, linear_, handles_.output, resources_.width_,
                    resources_.height_, handles_.params);
}

RayPTPreviewScaleResources::~RayPTPreviewScaleResources() {
    Release();
}

bool RayPTPreviewScaleResources::Build(std::string& reason) {
    reason.clear();
    if (!program_)
        program_ = CreatePreviewProgram(true, reason);
    return Valid();
}

void RayPTPreviewScaleResources::Release() {
    if (program_)
        graphics::Graphics::Destroy(program_);
    program_ = {};
}

RayPTPreviewScalePass::RayPTPreviewScalePass(const RayPTPreviewScaleResources& resources,
                                             graphics::ComputeTextureHandle input,
                                             graphics::ComputeTextureHandle output,
                                             std::uint32_t width, std::uint32_t height)
    : resources_(resources), input_(input), output_(output), width_(width), height_(height) {
}

void RayPTPreviewScalePass::Setup(graphics::RenderGraphPassBuilder& builder) {
    DispatchPreview(builder, resources_.program_, input_, output_, width_, height_);
}

} // namespace mikudancestudio::ray
