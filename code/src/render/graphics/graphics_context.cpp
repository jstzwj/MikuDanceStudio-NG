#include "graphics_context.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "system_info_internal.hpp"
#include <utility>

namespace mikudancestudio::graphics::detail {

std::unique_ptr<GraphicsContext>
GraphicsContext::CreateOffscreen(rhi::Backend backend, std::uint32_t width, std::uint32_t height,
                                 std::string& reason, bool softwareDriver) {
    reason.clear();
    rhi::BackendOptions options;
    options.backend = backend;
    if (softwareDriver)
        options.driver = rhi::BackendDriver::Software;
    else if (const char* driver = std::getenv("MDS_GPU_DRIVER");
             driver && std::string(driver) == "software")
        options.driver = rhi::BackendDriver::Software;
    auto native = rhi::CreateOffscreenBackendDevice(width, height, options);
    if (!native) {
        reason = native.reason.empty() ? "offscreen_device_unavailable" : native.reason;
        return nullptr;
    }
    auto context = std::unique_ptr<GraphicsContext>(new GraphicsContext());
    context->backendType_ = backend;
    context->backend_ = std::move(native);
    context->renderer_ = std::make_unique<rhi::SceneRenderer>(*context->backend_.device);
    context->info_ = BuildSystemInfoSnapshot(*context->backend_.device, context->backend_.adapter);
    return context;
}

std::unique_ptr<GraphicsContext>
GraphicsContext::CreateWindow(const rhi::SwapchainDesc& description,
                              const rhi::BackendOptions& options, std::string& reason) {
    reason.clear();
    auto native = rhi::CreateBackendDevice(description, options);
    if (!native) {
        reason = native.reason.empty() ? "window_device_unavailable" : native.reason;
        return nullptr;
    }
    auto context = std::unique_ptr<GraphicsContext>(new GraphicsContext());
    context->backendType_ = options.backend;
    context->windowBackend_ = std::move(native);
    context->windowDescription_ = description;
    context->windowMode_ = true;
    context->renderer_ = std::make_unique<rhi::SceneRenderer>(*context->windowBackend_.device);
    context->info_ =
        BuildSystemInfoSnapshot(*context->windowBackend_.device, context->windowBackend_.adapter);
    return context;
}

std::unique_ptr<GraphicsContext> GraphicsContext::CreateCompilerOnly() {
    auto context = std::unique_ptr<GraphicsContext>(new GraphicsContext());
    context->backendType_ = rhi::Backend::Vulkan;
    context->compilerOnly_ = true;
    context->nextHandle_ = 0x10000000ull;
    context->info_.deviceType = GraphicsDeviceType::Vulkan;
    context->info_.limits.maxTextureSize = 8192;
    context->info_.limits.maxColorAttachments = 4;
    auto markAll = [&](GraphicsFormat fmt) {
        const auto idx = static_cast<std::size_t>(fmt);
        if (idx < context->info_.formats.size()) {
            auto& f = context->info_.formats[idx];
            f.known = f.render = f.sample = f.blend = f.readback = true;
            f.sampleCounts = 1u;
        }
    };
    markAll(GraphicsFormat::Rgba8Unorm);
    markAll(GraphicsFormat::Rgba8Srgb);
    markAll(GraphicsFormat::R8Unorm);
    markAll(GraphicsFormat::Rg8Unorm);
    markAll(GraphicsFormat::R16Float);
    markAll(GraphicsFormat::R32Float);
    markAll(GraphicsFormat::Rgba16Float);
    markAll(GraphicsFormat::Depth32FloatStencil8);
    return context;
}

std::unique_ptr<GraphicsContext> GraphicsContext::BorrowCompute(rhi::Device& device,
                                                                rhi::Backend backend) {
    auto context = std::unique_ptr<GraphicsContext>(new GraphicsContext());
    context->borrowedDevice_ = &device;
    context->backendType_ = backend;
    context->info_ = BuildSystemInfoSnapshot(device);
    return context;
}

rhi::Device& GraphicsContext::Device() {
    return borrowedDevice_ ? *borrowedDevice_
                           : (windowMode_ ? *windowBackend_.device : *backend_.device);
}

const rhi::Device& GraphicsContext::Device() const {
    return borrowedDevice_ ? *borrowedDevice_
                           : (windowMode_ ? *windowBackend_.device : *backend_.device);
}

RenderTextureHandle GraphicsContext::CreateRenderTexture(const RenderTextureDesc& description,
                                                         std::string& reason) {
    const RenderTextureHandle handle{nextHandle_};
    if (!registry_.AddRenderTexture(handle, description, reason))
        return {};
    ++nextHandle_;
    return handle;
}

bool GraphicsContext::DestroyRenderTexture(RenderTextureHandle handle) {
    return registry_.RemoveRenderTexture(handle);
}

MeshHandle GraphicsContext::CreateMesh(const MeshDesc& description, std::string& reason) {
    const MeshHandle handle{nextHandle_};
    if (!registry_.AddMesh(handle, description, reason))
        return {};
    ++nextHandle_;
    return handle;
}

MeshHandle GraphicsContext::ImportExternalMesh(
    const rhi::ModelReplayDraw& draw, std::shared_ptr<const rhi::ModelReplayResource> vertices,
    std::shared_ptr<const rhi::ModelReplayResource> indices, std::string& reason) {
    const MeshHandle handle{nextHandle_};
    if (!registry_.AddExternalMesh(handle, draw, std::move(vertices), std::move(indices), reason))
        return {};
    ++nextHandle_;
    return handle;
}

TextureHandle GraphicsContext::CreateTexture(const TextureDesc& description, ByteView pixels,
                                             std::string& reason) {
    const TextureHandle handle{nextHandle_};
    if (!registry_.AddTexture(handle, description, pixels, reason))
        return {};
    ++nextHandle_;
    return handle;
}

TextureHandle
GraphicsContext::ImportExternalTexture(std::shared_ptr<const rhi::ModelReplayResource> texture,
                                       std::string& reason) {
    const TextureHandle handle{nextHandle_};
    if (!registry_.AddExternalTexture(handle, std::move(texture), reason))
        return {};
    ++nextHandle_;
    return handle;
}

MaterialHandle GraphicsContext::CreateMaterial(const MaterialDesc& description,
                                               std::string& reason) {
    const MaterialHandle handle{nextHandle_};
    if (!registry_.AddMaterial(handle, description, reason))
        return {};
    ++nextHandle_;
    return handle;
}

namespace {

rhi::BufferUsage MapBufferUsage(BufferUsage usage) {
    switch (usage) {
    case BufferUsage::Vertex:
        return rhi::BufferUsage::Vertex;
    case BufferUsage::Index:
        return rhi::BufferUsage::Index;
    case BufferUsage::Constant:
        return rhi::BufferUsage::Uniform;
    case BufferUsage::Structured:
        return rhi::BufferUsage::Storage;
    }
    return rhi::BufferUsage::Vertex;
}

} // namespace

ComputeProgramHandle GraphicsContext::CreateComputeProgram(const ComputeProgramDesc& description,
                                                           std::string& reason) {
    reason.clear();
    if (description.name.empty() || (description.spirv.empty() && description.hlsl.empty() &&
                                     description.dxbc.empty() && description.dxil.empty())) {
        reason = "invalid_compute_program_description";
        return {};
    }
    rhi::ComputeProgramDesc native;
    native.name = description.name;
    native.module.stage = rhi::ShaderStage::Compute;
    native.module.entry = description.entry.empty() ? "main" : description.entry;
    native.module.hlsl = description.hlsl;
    if (!description.spirv.empty())
        native.module.spirv =
            rhi::SnapshotBytes::CopySealed(description.spirv.data(), description.spirv.size());
    if (!description.dxbc.empty())
        native.module.dxbc =
            rhi::SnapshotBytes::CopySealed(description.dxbc.data(), description.dxbc.size());
    if (!description.dxil.empty())
        native.module.dxil =
            rhi::SnapshotBytes::CopySealed(description.dxil.data(), description.dxil.size());
    for (const auto& binding : description.bindings) {
        if (binding.stages != 4) {
            reason = "compute_binding_stage_mismatch";
            return {};
        }
        rhi::ShaderBinding mapped;
        switch (binding.kind) {
        case ShaderBindingKind::StorageBuffer:
            mapped.kind = rhi::ShaderBindingKind::StorageBuffer;
            break;
        case ShaderBindingKind::Constants:
            mapped.kind = rhi::ShaderBindingKind::Constants;
            break;
        case ShaderBindingKind::Texture:
            mapped.kind = rhi::ShaderBindingKind::Texture;
            break;
        case ShaderBindingKind::Sampler:
            mapped.kind = rhi::ShaderBindingKind::Sampler;
            break;
        case ShaderBindingKind::StorageTexture:
            mapped.kind = rhi::ShaderBindingKind::StorageTexture;
            break;
        case ShaderBindingKind::AccelerationStructure:
            mapped.kind = rhi::ShaderBindingKind::AccelerationStructure;
            break;
        default:
            reason = "invalid_compute_binding_kind";
            return {};
        }
        mapped.slot = binding.slot;
        mapped.name = binding.name;
        mapped.stages = 4;
        mapped.bytes = binding.bytes;
        mapped.readOnly = binding.readOnly;
        native.bindings.push_back(mapped);
    }
    if (!Device().PrepareComputeProgram(native)) {
        const char* diag = Device().ShaderDiagnostic();
        reason = (diag && *diag) ? diag : "compute_program_not_supported";
        return {};
    }
    const ComputeProgramHandle handle{nextHandle_};
    computePrograms_.emplace(handle.value, std::move(native));
    ++nextHandle_;
    return handle;
}

GraphicsBufferHandle GraphicsContext::CreateBuffer(const BufferDesc& description, ByteView bytes,
                                                   std::string& reason) {
    reason.clear();
    if (!description.size) {
        reason = "invalid_buffer_size";
        return {};
    }
    rhi::BufferDesc native;
    native.usage = MapBufferUsage(description.usage);
    native.size = description.size;
    native.dynamic = description.dynamic;
    native.stride = description.stride;
    native.preferDeviceLocal = description.preferDeviceLocal;
    const auto handle = Device().CreateBuffer(native, bytes.data);
    if (!handle) {
        const char* diag = Device().ShaderDiagnostic();
        reason = (diag && *diag) ? diag : "buffer_creation_not_supported";
        return {};
    }
    const GraphicsBufferHandle result{nextHandle_};
    buffers_.emplace(result.value, BufferRecord{handle, description});
    ++nextHandle_;
    return result;
}

ComputeTextureHandle GraphicsContext::CreateComputeTexture(const ComputeTextureDesc& description,
                                                           std::string& reason) {
    reason.clear();
    rhi::TextureFormat nativeFormat = rhi::TextureFormat::Rgba8;
    if (description.format == GraphicsFormat::Rgba8Unorm)
        nativeFormat = rhi::TextureFormat::Rgba8;
    else if (description.format == GraphicsFormat::Rgba16Float)
        nativeFormat = rhi::TextureFormat::Rgba16Float;
    else if (description.format == GraphicsFormat::R32Float)
        nativeFormat = rhi::TextureFormat::R32Float;
    else {
        reason = "invalid_compute_texture_description";
        return {};
    }
    if (!description.width || !description.height) {
        reason = "invalid_compute_texture_description";
        return {};
    }
    rhi::TextureDesc native;
    native.width = description.width;
    native.height = description.height;
    native.format = nativeFormat;
    native.mips = rhi::TextureDesc::Mips::SingleLevel;
    native.storage = true;
    const auto handle = Device().CreateTexture(native);
    if (!handle) {
        reason = "compute_texture_creation_not_supported";
        return {};
    }
    const ComputeTextureHandle result{nextHandle_};
    computeTextures_.emplace(result.value, handle);
    ++nextHandle_;
    return result;
}

rhi::Handle GraphicsContext::NativeComputeTexture(ComputeTextureHandle texture) const {
    const auto found = computeTextures_.find(texture.value);
    return found == computeTextures_.end() ? rhi::Handle{} : found->second;
}

rhi::Handle GraphicsContext::NativeRenderTexture(std::uint64_t scene,
                                                 RenderTextureHandle target) const {
    return renderer_ ? renderer_->TargetHandle(scene, target.value) : rhi::Handle{};
}

AccelerationStructureHandle
GraphicsContext::CreateBottomLevelAS(const AccelerationStructureTriangleGeometry* geometries,
                                     std::size_t count, std::string& reason) {
    reason.clear();
    if (!geometries || !count) {
        reason = "invalid_blas_input";
        return {};
    }
    if (!info_.features.rayQuery) {
        reason = "ray_query_not_supported";
        return {};
    }
    std::vector<rhi::AccelerationStructureGeometry> native(count);
    for (std::size_t i = 0; i < count; ++i) {
        native[i].positions = geometries[i].positions;
        native[i].vertexCount = geometries[i].vertexCount;
        native[i].vertexStride = geometries[i].vertexStride;
        native[i].indices = geometries[i].indices;
        native[i].indexCount = geometries[i].indexCount;
        native[i].opaque = geometries[i].opaque;
    }
    const auto handle = Device().CreateBottomLevelAS(native.data(), native.size());
    if (!handle) {
        const char* diag = Device().ShaderDiagnostic();
        reason = (diag && *diag) ? diag : "blas_creation_failed";
        return {};
    }
    const AccelerationStructureHandle result{nextHandle_};
    accelerationStructures_.emplace(result.value, handle);
    ++nextHandle_;
    return result;
}

AccelerationStructureHandle
GraphicsContext::CreateTopLevelAS(const AccelerationStructureInstance* instances, std::size_t count,
                                  std::string& reason) {
    reason.clear();
    if (!instances || !count) {
        reason = "invalid_tlas_input";
        return {};
    }
    if (!info_.features.rayQuery) {
        reason = "ray_query_not_supported";
        return {};
    }
    std::vector<rhi::AccelerationStructureInstance> native(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto found = accelerationStructures_.find(instances[i].blas.value);
        if (found == accelerationStructures_.end()) {
            reason = "unknown_blas_handle";
            return {};
        }
        native[i].blas = found->second;
        for (int k = 0; k < 12; ++k)
            native[i].transform[k] = instances[i].transform[k];
        native[i].customIndex = instances[i].customIndex;
        native[i].mask = instances[i].mask;
        native[i].forceOpaque = instances[i].forceOpaque;
    }
    const auto handle = Device().CreateTopLevelAS(native.data(), native.size());
    if (!handle) {
        const char* diag = Device().ShaderDiagnostic();
        reason = (diag && *diag) ? diag : "tlas_creation_failed";
        return {};
    }
    const AccelerationStructureHandle result{nextHandle_};
    accelerationStructures_.emplace(result.value, handle);
    ++nextHandle_;
    return result;
}

bool GraphicsContext::ReadComputeTexture(ComputeTextureHandle texture, void* output,
                                         std::size_t rowPitch, std::size_t bytes,
                                         std::string& reason) {
    reason.clear();
    const auto found = computeTextures_.find(texture.value);
    if (found == computeTextures_.end()) {
        reason = "unknown_compute_texture";
        return false;
    }
    if (!output || !rowPitch || !bytes ||
        !Device().ReadTexture(found->second, output, rowPitch, bytes)) {
        reason = "compute_texture_readback_not_supported";
        return false;
    }
    return true;
}

GraphicsResult GraphicsContext::DispatchCompute(ComputeProgramHandle program,
                                                const ComputeBufferBinding* bindings,
                                                std::uint32_t bindingCount, std::uint32_t groupsX,
                                                std::uint32_t groupsY, std::uint32_t groupsZ) {
    ComputeBindings values;
    if (bindings && bindingCount)
        values.buffers.assign(bindings, bindings + bindingCount);
    return DispatchCompute(program, values, groupsX, groupsY, groupsZ);
}

bool GraphicsContext::MapComputeBindings(
    ComputeProgramHandle program, const ComputeBindings& values, rhi::ComputeDispatch& native,
    const rhi::ComputeProgramDesc*& description, std::string& reason,
    const std::vector<rhi::ComputeTextureBinding>& extraTextures) {
    const auto found = computePrograms_.find(program.value);
    if (found == computePrograms_.end()) {
        reason = "unknown_compute_program";
        return false;
    }
    description = &found->second;
    std::size_t expectedBuffers = 0, expectedTextures = 0, expectedStorageTextures = 0,
                expectedSamplers = 0, expectedAS = 0;
    for (const auto& binding : found->second.bindings) {
        switch (binding.kind) {
        case rhi::ShaderBindingKind::Constants:
        case rhi::ShaderBindingKind::StorageBuffer:
            ++expectedBuffers;
            break;
        case rhi::ShaderBindingKind::Texture:
            ++expectedTextures;
            break;
        case rhi::ShaderBindingKind::StorageTexture:
            ++expectedStorageTextures;
            break;
        case rhi::ShaderBindingKind::Sampler:
            ++expectedSamplers;
            break;
        case rhi::ShaderBindingKind::AccelerationStructure:
            ++expectedAS;
            break;
        }
    }
    if (values.buffers.size() != expectedBuffers ||
        values.textures.size() + extraTextures.size() != expectedTextures ||
        values.storageTextures.size() != expectedStorageTextures ||
        values.samplers.size() != expectedSamplers ||
        values.accelerationStructures.size() != expectedAS) {
        reason = "compute_binding_count_mismatch";
        return false;
    }
    const auto declared = [&](std::uint32_t slot) -> const rhi::ShaderBinding* {
        for (const auto& binding : found->second.bindings)
            if (binding.slot == slot)
                return &binding;
        return nullptr;
    };
    for (const auto& value : values.buffers) {
        const auto buffer = buffers_.find(value.buffer.value);
        if (buffer == buffers_.end()) {
            reason = "unknown_compute_buffer";
            return false;
        }
        const auto* binding = declared(value.slot);
        if (!binding) {
            reason = "unknown_compute_binding_slot";
            return false;
        }
        if (binding->kind == rhi::ShaderBindingKind::Constants &&
            buffer->second.description.usage != BufferUsage::Constant) {
            reason = "compute_constant_buffer_required";
            return false;
        }
        if (binding->kind == rhi::ShaderBindingKind::StorageBuffer &&
            buffer->second.description.usage != BufferUsage::Structured) {
            reason = "compute_storage_buffer_required";
            return false;
        }
        if (binding->kind != rhi::ShaderBindingKind::Constants &&
            binding->kind != rhi::ShaderBindingKind::StorageBuffer) {
            reason = "compute_buffer_binding_kind_mismatch";
            return false;
        }
        native.buffers.push_back({value.slot, buffer->second.handle});
    }
    for (const auto& value : values.textures) {
        const auto* binding = declared(value.slot);
        if (!binding || binding->kind != rhi::ShaderBindingKind::Texture) {
            reason = "compute_texture_binding_kind_mismatch";
            return false;
        }
        std::string textureReason;
        const auto texture = EnsureTexture(value.texture, textureReason);
        if (!texture) {
            reason = textureReason.empty() ? "compute_texture_upload_failed" : textureReason;
            return false;
        }
        native.textures.push_back({value.slot, texture});
    }
    for (const auto& extra : extraTextures) {
        const auto* binding = declared(extra.slot);
        if (!binding || binding->kind != rhi::ShaderBindingKind::Texture) {
            reason = "compute_texture_binding_kind_mismatch";
            return false;
        }
        if (!extra.texture) {
            reason = "unknown_compute_sampled_texture";
            return false;
        }
        native.textures.push_back(extra);
    }
    for (const auto& value : values.storageTextures) {
        const auto* binding = declared(value.slot);
        if (!binding || binding->kind != rhi::ShaderBindingKind::StorageTexture) {
            reason = "compute_storage_texture_binding_kind_mismatch";
            return false;
        }
        const auto texture = computeTextures_.find(value.texture.value);
        if (texture == computeTextures_.end()) {
            reason = "unknown_compute_texture";
            return false;
        }
        native.storageTextures.push_back({value.slot, texture->second});
    }
    for (const auto& value : values.samplers) {
        const auto* binding = declared(value.slot);
        if (!binding || binding->kind != rhi::ShaderBindingKind::Sampler) {
            reason = "compute_sampler_binding_kind_mismatch";
            return false;
        }
        rhi::SamplerDesc sampler;
        sampler.min = sampler.mag = sampler.mip =
            value.linear ? rhi::SamplerFilter::Linear : rhi::SamplerFilter::Point;
        sampler.u = sampler.v =
            value.clamp ? rhi::SamplerAddress::Clamp : rhi::SamplerAddress::Wrap;
        sampler.maxAnisotropy = 1;
        sampler.mipmaps = true;
        native.samplers.push_back({value.slot, sampler});
    }
    for (const auto& value : values.accelerationStructures) {
        const auto* binding = declared(value.slot);
        if (!binding || binding->kind != rhi::ShaderBindingKind::AccelerationStructure) {
            reason = "compute_acceleration_structure_binding_kind_mismatch";
            return false;
        }
        const auto as = accelerationStructures_.find(value.accelerationStructure.value);
        if (as == accelerationStructures_.end()) {
            reason = "unknown_acceleration_structure";
            return false;
        }
        native.accelerationStructures.push_back({value.slot, as->second});
    }
    reason.clear();
    return true;
}

GraphicsResult
GraphicsContext::ResolveComputeTextures(const CompiledComputeStep& compute,
                                        std::vector<rhi::ComputeTextureBinding>& textures) const {
    if (compute.rayTracing && !Info().features.rayQuery)
        return {false, "ray_query_not_supported"};
    textures.clear();
    textures.reserve(compute.renderTextures.size() + compute.sampledComputeTextures.size());
    for (const auto& rt : compute.renderTextures) {
        const auto native = NativeRenderTexture(rt.renderScene, rt.texture);
        if (!native)
            return {false, "unresolved_compute_render_texture"};
        textures.push_back({rt.slot, native});
    }
    for (const auto& ct : compute.sampledComputeTextures) {
        const auto native = NativeComputeTexture(ct.texture);
        if (!native)
            return {false, "unknown_compute_texture"};
        textures.push_back({ct.slot, native});
    }
    return {true, {}};
}

GraphicsResult GraphicsContext::DispatchComputeBatch(const CompiledGraphStep* steps,
                                                     std::size_t count, bool profile) {
    std::vector<rhi::ComputeDispatch> dispatches(count);
    std::vector<rhi::ComputeTextureBinding> textures;
    std::string reason;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& compute = steps[i].compute;
        const auto resolved = ResolveComputeTextures(compute, textures);
        if (!resolved)
            return resolved;
        auto& native = dispatches[i];
        native.groups = {compute.groups[0], compute.groups[1], compute.groups[2]};
        if (!native.groups[0] || !native.groups[1] || !native.groups[2])
            return {false, "invalid_compute_dispatch"};
        if (!MapComputeBindings(compute.program, compute.bindings, native, native.program, reason,
                                textures))
            return {false, reason};
    }
    using Clock = std::chrono::steady_clock;
    std::vector<std::uint64_t> samples(profile ? count : 0);
    const auto start = profile ? Clock::now() : Clock::time_point{};
    if (!Device().DispatchComputeBatch(dispatches.data(), count,
                                       profile ? samples.data() : nullptr)) {
        const char* diag = Device().ShaderDiagnostic();
        return {false, (diag && *diag) ? diag : "compute_dispatch_not_supported"};
    }
    if (profile) {
        const auto ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        std::fprintf(stderr, "[compute-batch] dispatches=%zu wallMs=%.3f\n", count, ms);
        for (std::size_t i = 0; i < count; ++i) {
            if (samples[i])
                std::fprintf(stderr, "[compute-pass] name=%s gpuUs=%.3f\n",
                             steps[i].compute.name.c_str(), double(samples[i]) / 1000.0);
        }
    }
    return {true, {}};
}

GraphicsResult
GraphicsContext::DispatchCompute(ComputeProgramHandle program, const ComputeBindings& values,
                                 std::uint32_t groupsX, std::uint32_t groupsY,
                                 std::uint32_t groupsZ,
                                 const std::vector<rhi::ComputeTextureBinding>& extraTextures) {
    if (!groupsX || !groupsY || !groupsZ)
        return {false, "invalid_compute_dispatch"};
    rhi::ComputeDispatch native;
    const rhi::ComputeProgramDesc* description = nullptr;
    std::string reason;
    if (!MapComputeBindings(program, values, native, description, reason, extraTextures))
        return {false, reason};
    if (!Device().DispatchCompute(
            *description, native.buffers.data(), native.buffers.size(), native.textures.data(),
            native.textures.size(), native.storageTextures.data(), native.storageTextures.size(),
            native.samplers.data(), native.samplers.size(), groupsX, groupsY, groupsZ,
            native.accelerationStructures.data(), native.accelerationStructures.size())) {
        const char* diag = Device().ShaderDiagnostic();
        return {false, (diag && *diag) ? diag : "compute_dispatch_not_supported"};
    }
    return {true, {}};
}

rhi::ComputeToken GraphicsContext::DispatchComputeAsync(
    ComputeProgramHandle program, const ComputeBindings& values, std::uint32_t groupsX,
    std::uint32_t groupsY, std::uint32_t groupsZ, rhi::CompletionToken waitFor, std::string& reason,
    const std::vector<rhi::ComputeTextureBinding>& extraTextures) {
    if (!groupsX || !groupsY || !groupsZ) {
        reason = "invalid_compute_dispatch";
        return {};
    }
    rhi::ComputeDispatch native;
    const rhi::ComputeProgramDesc* description = nullptr;
    if (!MapComputeBindings(program, values, native, description, reason, extraTextures))
        return {};
    const auto token = Device().DispatchComputeAsync(
        *description, native.buffers.data(), native.buffers.size(), native.textures.data(),
        native.textures.size(), native.storageTextures.data(), native.storageTextures.size(),
        native.samplers.data(), native.samplers.size(), groupsX, groupsY, groupsZ, waitFor,
        native.accelerationStructures.data(), native.accelerationStructures.size());
    if (!token)
        reason = "async_compute_not_supported";
    return token;
}

rhi::CompletionState GraphicsContext::PollCompute(rhi::ComputeToken token) {
    return Device().PollCompute(token);
}

bool GraphicsContext::WaitCompute(rhi::ComputeToken token, std::uint32_t timeoutMs) {
    return Device().WaitCompute(token, timeoutMs);
}

void GraphicsContext::SetComputeWait(rhi::ComputeToken token) {
    Device().SetComputeWait(token);
}

rhi::Handle GraphicsContext::EnsureTexture(TextureHandle handle, std::string& reason) {
    const auto existing = textureHandles_.find(handle.value);
    if (existing != textureHandles_.end())
        return existing->second;
    const auto* record = registry_.FindTexture(handle);
    if (!record) {
        reason = "unknown_texture";
        return {};
    }
    if (record->srgb) {
        reason = "compute_sampled_texture_srgb_not_supported";
        return {};
    }
    rhi::TextureDesc description;
    description.width = record->description.width;
    description.height = record->description.height;
    description.format = MapTextureFormat(record->description.format);
    // Compute sampled inputs only need the base level in this contract. Keep
    // the GPU texture single-level even when the public texture carries
    // generated mips; shader sampling uses LOD 0.
    description.mips = rhi::TextureDesc::Mips::SingleLevel;
    const auto texture = Device().CreateTexture(description);
    if (!texture) {
        reason = "texture_creation_not_supported";
        return {};
    }
    if (!record->levels.empty()) {
        const auto& base = record->levels.front();
        rhi::TexturePixels pixels{base.data(), std::size_t(record->description.width) * 4,
                                  base.size()};
        if (!Device().UploadTexture(texture, pixels)) {
            Device().Destroy(texture);
            reason = "texture_upload_not_supported";
            return {};
        }
    }
    textureHandles_.emplace(handle.value, texture);
    return texture;
}

bool GraphicsContext::WriteBuffer(GraphicsBufferHandle buffer, ByteView bytes,
                                  std::string& reason) {
    reason.clear();
    const auto found = buffers_.find(buffer.value);
    if (found == buffers_.end()) {
        reason = "unknown_graphics_buffer";
        return false;
    }
    if (!bytes.data || !bytes.size || bytes.size > found->second.description.size ||
        !Device().Upload(found->second.handle, 0, bytes.data, bytes.size)) {
        reason = "buffer_write_not_supported";
        return false;
    }
    return true;
}

bool GraphicsContext::ReadBuffer(GraphicsBufferHandle buffer, void* output, std::size_t bytes,
                                 std::string& reason) {
    reason.clear();
    const auto found = buffers_.find(buffer.value);
    if (found == buffers_.end()) {
        reason = "unknown_graphics_buffer";
        return false;
    }
    if (!output || !bytes || !Device().ReadBuffer(found->second.handle, output, bytes)) {
        reason = "buffer_readback_not_supported";
        return false;
    }
    return true;
}

void GraphicsContext::Destroy(ComputeProgramHandle handle) {
    computePrograms_.erase(handle.value);
}

void GraphicsContext::Destroy(ComputeTextureHandle handle) {
    const auto found = computeTextures_.find(handle.value);
    if (found == computeTextures_.end())
        return;
    Device().Destroy(found->second);
    computeTextures_.erase(found);
}

void GraphicsContext::Destroy(AccelerationStructureHandle handle) {
    const auto found = accelerationStructures_.find(handle.value);
    if (found == accelerationStructures_.end())
        return;
    Device().Destroy(found->second);
    accelerationStructures_.erase(found);
}

void GraphicsContext::Destroy(GraphicsBufferHandle handle) {
    const auto found = buffers_.find(handle.value);
    if (found == buffers_.end())
        return;
    Device().Destroy(found->second.handle);
    buffers_.erase(found);
}

ProgramHandle GraphicsContext::CreateProgram(const ProgramDesc& description, std::string& reason) {
    reason.clear();
    if (description.name.empty() || description.colorOutputs.empty() ||
        description.colorOutputs.size() > 4) {
        reason = "invalid_shader_program_description";
        return {};
    }
    auto native = detail::MapShaderProgramDesc(description);
    auto program = std::make_shared<const rhi::ShaderProgram>(std::move(native));
    if (!compilerOnly_) {
        rhi::ShaderPipeline pipeline;
        pipeline.program = program;
        // Creation validates linkage and backend compilation with a representative
        // attachment layout. The actual draw revalidates the real color formats.
        pipeline.colorFormats.clear();
        for (const auto components : description.colorOutputs)
            pipeline.colorFormats.push_back(components == 1 ? rhi::TextureFormat::R32Float
                                                            : rhi::TextureFormat::Rgba8);
        pipeline.vertexLayout = rhi::VertexLayout::PositionNormalUv;
        const auto validation = rhi::ValidateShaderPipeline(pipeline, Device().ShaderFeatures());
        if (!validation) {
            reason = validation.reason;
            return {};
        }
        if (!Device().PrepareShaderPipeline(pipeline)) {
            reason = Device().ShaderDiagnostic();
            return {};
        }
    }
    const ProgramHandle handle{nextHandle_};
    if (!registry_.AddShaderProgram(handle, description, program, reason))
        return {};
    ++nextHandle_;
    return handle;
}

void GraphicsContext::Destroy(MeshHandle handle) {
    registry_.RemoveMesh(handle);
}

void GraphicsContext::Destroy(TextureHandle handle) {
    const auto found = textureHandles_.find(handle.value);
    if (found != textureHandles_.end()) {
        Device().Destroy(found->second);
        textureHandles_.erase(found);
    }
    registry_.RemoveTexture(handle);
}

void GraphicsContext::Destroy(MaterialHandle handle) {
    registry_.RemoveMaterial(handle);
}

void GraphicsContext::Destroy(ProgramHandle handle) {
    registry_.RemoveShaderProgram(handle);
}

GraphicsContext::~GraphicsContext() {
    if (renderer_)
        renderer_->Detach();
    // An owned device releases any remaining handle records at teardown. A
    // borrowed device outlives this registry, so release even partial builds.
    if (borrowedDevice_) {
        for (const auto& entry : accelerationStructures_)
            Device().Destroy(entry.second);
        for (const auto& entry : computeTextures_)
            Device().Destroy(entry.second);
        for (const auto& entry : textureHandles_)
            Device().Destroy(entry.second);
        for (const auto& entry : buffers_)
            Device().Destroy(entry.second.handle);
    }
}

bool GraphicsContext::Submit(const FrameCommandStream& stream, rhi::CompletionToken& token,
                             std::string& reason) {
    reason.clear();
    token = {};
    if (!renderer_) {
        reason = "graphics_not_initialized";
        return false;
    }
    CompiledFrame compiled;
    const auto resolveCompute = [this](ComputeTextureHandle h) { return NativeComputeTexture(h); };
    if (!CompileFrame(stream, registry_, compiled, reason, resolveCompute))
        return false;
    return SubmitFrame(compiled.frame, 1, token, reason);
}

bool GraphicsContext::SubmitFrame(const rhi::RenderFrame& frame, std::uint64_t scene,
                                  rhi::CompletionToken& token, std::string& reason) {
    reason.clear();
    token = {};
    if (!renderer_) {
        reason = "graphics_not_initialized";
        return false;
    }
    for (const auto& pending : pending_)
        if (pending.scene == scene) {
            reason = "scene_frame_already_pending";
            return false;
        }
    auto prepared = std::make_unique<rhi::PreparedModelFrame>();
    const auto output = windowMode_ ? rhi::FrameOutput::Presentation : rhi::FrameOutput::Offscreen;
    const auto preparedResult = renderer_->Prepare(scene, frame, *prepared, output);
    if (!preparedResult) {
        reason = preparedResult.reason.empty() ? "prepare_failed" : preparedResult.reason;
        return false;
    }
    const auto submitted = renderer_->Submit(*prepared, token);
    if (!submitted || !token) {
        reason = submitted.reason.empty() ? "submit_failed" : submitted.reason;
        return false;
    }
    if (!windowMode_ && Device().BackendType() == rhi::Backend::Null)
        static_cast<void>(Device().Present());
    pending_.push_back({std::move(prepared), token, scene});
    pendingToken_ = token;
    return true;
}

bool GraphicsContext::WaitAndCollect(const rhi::CompletionToken& token, std::uint32_t timeoutMs,
                                     std::string& reason) {
    reason.clear();
    if (!renderer_) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (pending_.empty()) {
        if (!token)
            return true;
        if (!Device().WaitCompletion(token, timeoutMs)) {
            reason = "completion_timeout";
            return false;
        }
    } else {
        for (const auto& pending : pending_)
            if (!Device().WaitCompletion(pending.token, timeoutMs)) {
                reason = "completion_timeout";
                return false;
            }
    }
    if (!renderer_->Collect()) {
        reason = "collect_failed";
        return false;
    }
    pending_.clear();
    pendingToken_ = {};
    return true;
}

bool GraphicsContext::IsComplete(const rhi::CompletionToken& token) const {
    if (!backend_.device || !token)
        return false;
    return backend_.device->PollCompletion(token) == rhi::CompletionState::Complete;
}

bool GraphicsContext::ReadTarget(std::uint64_t scene, RenderTextureHandle target,
                                 rhi::AttachmentReadback& readback, std::string& reason) {
    reason.clear();
    if (!renderer_) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (windowMode_) {
        reason = "window_surface_target_readback_unsupported";
        return false;
    }
    if (!renderer_->ReadTarget(scene, target.value, readback)) {
        reason = "read_target_failed";
        return false;
    }
    return true;
}

bool GraphicsContext::ReadPresentation(rhi::RgbaImage& image, std::string& reason) {
    reason.clear();
    if (!windowMode_ || !windowBackend_.device) {
        reason = "window_mode_required";
        return false;
    }
    if (!WaitAndCollect(pendingToken_, 5000, reason))
        return false;
    if (!rhi::ReadBackendPresentation(backendType_, *windowBackend_.device, image)) {
        reason = "presentation_readback_failed";
        return false;
    }
    return true;
}

bool GraphicsContext::Resize(std::uint32_t width, std::uint32_t height, std::string& reason) {
    reason.clear();
    if (!windowMode_ || !windowBackend_.swapchain) {
        reason = "window_mode_required";
        return false;
    }
    if (!width || !height) {
        reason = "invalid_surface_extent";
        return false;
    }
    if (!WaitAndCollect(pendingToken_, 5000, reason))
        return false;
    auto next = windowDescription_;
    next.width = width;
    next.height = height;
    if (width == windowDescription_.width && height == windowDescription_.height)
        return true;
    const auto rebuilt = windowBackend_.swapchain->Rebuild(next, rhi::RebuildReason::Resize);
    if (rebuilt != rhi::RebuildResult::Success) {
        reason = "swapchain_resize_failed";
        return false;
    }
    windowDescription_ = next;
    return true;
}

bool GraphicsContext::UnloadScene(std::uint64_t scene, std::string& reason,
                                  std::uint64_t keepTarget, std::uint64_t keepTarget2) {
    reason.clear();
    if (!renderer_) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (!WaitAndCollect(pendingToken_, 5000, reason))
        return false;
    if (!renderer_->Unload(scene, keepTarget, keepTarget2)) {
        reason = "scene_not_loaded";
        return false;
    }
    return true;
}

bool GraphicsContext::Present(std::string& reason) {
    reason.clear();
    if (!windowMode_ || !windowBackend_.device) {
        reason = "window_mode_required";
        return false;
    }
    if (!WaitAndCollect(pendingToken_, 5000, reason))
        return false;
    if (!windowBackend_.device->Present()) {
        reason = "present_failed";
        return false;
    }
    return true;
}

} // namespace mikudancestudio::graphics::detail
