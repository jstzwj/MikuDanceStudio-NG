#include "mikudancestudio/graphics/system_info.hpp"
#include "mikudancestudio/rhi.hpp"
#include "graphics_runtime.hpp"
#include "system_info_internal.hpp"
#include <algorithm>

namespace mikudancestudio::graphics {
namespace {

SystemInfoSnapshot& FallbackSnapshot() {
    thread_local SystemInfoSnapshot snapshot;
    return snapshot;
}

GraphicsDeviceType MapBackend(rhi::Backend backend) {
    switch (backend) {
    case rhi::Backend::Null:
        return GraphicsDeviceType::Null;
    case rhi::Backend::D3D9:
        return GraphicsDeviceType::Direct3D9;
    case rhi::Backend::D3D11:
        return GraphicsDeviceType::Direct3D11;
    case rhi::Backend::D3D12:
        return GraphicsDeviceType::Direct3D12;
    case rhi::Backend::Vulkan:
        return GraphicsDeviceType::Vulkan;
    case rhi::Backend::Metal:
        return GraphicsDeviceType::Metal;
    }
    return GraphicsDeviceType::Unknown;
}

rhi::TextureFormat MapFormat(GraphicsFormat format) {
    switch (format) {
    case GraphicsFormat::Rgba8Unorm:
    case GraphicsFormat::Rgba8Srgb:
        return rhi::TextureFormat::Rgba8;
    case GraphicsFormat::R8Unorm:
        return rhi::TextureFormat::R8Unorm;
    case GraphicsFormat::Rg8Unorm:
        return rhi::TextureFormat::Rg8Unorm;
    case GraphicsFormat::R16Float:
        return rhi::TextureFormat::R16Float;
    case GraphicsFormat::R32Float:
        return rhi::TextureFormat::R32Float;
    case GraphicsFormat::Rgba16Float:
        return rhi::TextureFormat::Rgba16Float;
    case GraphicsFormat::Depth24Stencil8:
        return rhi::TextureFormat::Depth24Stencil8;
    case GraphicsFormat::Depth32FloatStencil8:
        return rhi::TextureFormat::DepthStencil;
    }
    return rhi::TextureFormat::Rgba8;
}

} // namespace

FormatSupport SystemInfoSnapshot::QueryFormat(GraphicsFormat format, FormatUsage usage) const {
    const auto index = static_cast<std::size_t>(format);
    if (index >= formats.size())
        return {};
    auto support = formats[index];
    // Keep the capability answer scoped to the requested usage while preserving
    // known/sampleCounts for allocation decisions.
    if (usage == FormatUsage::Render) {
        support.sample = support.blend = support.readback = false;
    } else if (usage == FormatUsage::Sample) {
        support.render = support.blend = support.readback = false;
    } else if (usage == FormatUsage::Blend) {
        support.render = support.sample = support.readback = false;
    } else if (usage == FormatUsage::Readback) {
        support.render = support.sample = support.blend = false;
    }
    return support;
}

std::uint32_t SystemInfoSnapshot::QueryMsaaSamples(GraphicsFormat format) const {
    const auto index = static_cast<std::size_t>(format);
    if (index >= formats.size() || !formats[index].known)
        return 0;
    const auto mask = formats[index].sampleCounts;
    std::uint32_t samples = 1;
    for (std::uint32_t candidate : {2u, 4u, 8u})
        if (mask & candidate)
            samples = candidate;
    return samples;
}

bool SystemInfoSnapshot::SupportsMsaa(GraphicsFormat format, std::uint32_t samples) const {
    if (samples != 1 && samples != 2 && samples != 4 && samples != 8)
        return false;
    const auto index = static_cast<std::size_t>(format);
    return index < formats.size() && formats[index].known &&
           (formats[index].sampleCounts & samples) != 0;
}

const SystemInfoSnapshot& SystemInfo::Current() {
    if (auto* runtime = detail::ActiveRuntime(); runtime && runtime->context)
        return runtime->context->Info();
    return FallbackSnapshot();
}

bool SystemInfo::Refresh(std::string& reason) {
    reason = "graphics_not_initialized";
    return false;
}

namespace detail {

SystemInfoSnapshot BuildSystemInfoSnapshot(const rhi::Device& device,
                                           const std::string& adapterName) {
    SystemInfoSnapshot snapshot;
    snapshot.deviceType = MapBackend(device.BackendType());
    snapshot.adapterName = adapterName;
    const auto features = device.Features();
    const auto model = device.ModelFeatures();
    const auto shader = device.ShaderFeatures();
    const auto raster = device.RasterFeatures();
    const auto target = device.TargetLimits();
    const auto history = device.HistoryFeatures();

    snapshot.limits.maxTextureSize = target.width;
    snapshot.limits.maxRenderTargetSize = target.width ? std::min(target.width, 4096u) : 0;
    snapshot.limits.maxColorAttachments = shader.maxColorAttachments;
    snapshot.limits.constantBufferAlignment = shader.constantAlignment;
    snapshot.limits.maxConstantBufferBytes = shader.maxConstantBytes;
    snapshot.limits.maxFrameConstantBytes = shader.maxFrameConstantBytes;
    snapshot.maxDrawsPerFrame = model.maxDraws;

    snapshot.features.compute = features.compute;
    snapshot.features.asyncCompute = features.asyncCompute;
    snapshot.features.multisampledTextures =
        (device.FormatFeatures(rhi::TextureFormat::Rgba8).sampleCounts & ~1u) != 0;
    snapshot.features.wireframe = raster.wireframe;
    snapshot.features.offscreen = model.offscreen;
    snapshot.features.presentation = model.presentation;
    snapshot.features.history = history.colorCapture != rhi::HistoryAccess::Unsupported ||
                                history.depthCapture != rhi::HistoryAccess::Unsupported ||
                                history.stencilCapture != rhi::HistoryAccess::Unsupported;
    snapshot.features.copyTexture = features.copyTexture;
    snapshot.features.graphicsFence = false;
    snapshot.features.rayQuery = features.rayQuery;
    snapshot.features.softwareDevice = features.softwareDevice;
    snapshot.features.shaderInt64Atomics = features.shaderInt64Atomics;
    snapshot.features.shaderFloat16Storage = features.shaderFloat16Storage;
    snapshot.usesLoadStoreActions = true;
    snapshot.usesReversedZBuffer = false;
    snapshot.graphicsUvStartsAtTop = true;

    for (std::size_t i = 0; i < snapshot.formats.size(); ++i) {
        const auto format = static_cast<GraphicsFormat>(i);
        const auto caps = device.FormatFeatures(MapFormat(format));
        auto& support = snapshot.formats[i];
        support.known = true;
        support.render = caps.render;
        support.sample = caps.sampled;
        support.blend = caps.blend;
        support.readback = caps.readback;
        support.sampleCounts = caps.sampleCounts;
    }
    return snapshot;
}

void InstallSystemInfoSnapshot(const SystemInfoSnapshot& snapshot) {
    FallbackSnapshot() = snapshot;
}

} // namespace detail
} // namespace mikudancestudio::graphics
