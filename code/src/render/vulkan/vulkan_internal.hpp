#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#define VK_USE_PLATFORM_WIN32_KHR
#else
#include <dlfcn.h>
#endif
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "mikudancestudio/rhi_vulkan.hpp"
#include "mikudancestudio/rhi_render_pass.hpp"
#include "../rhi/rhi_model_constants.hpp"
#include "../rhi/rhi_shader_spirv.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace mikudancestudio::rhi::vk_internal {

constexpr unsigned FrameCount = 3, InitialDraws = 512, MaxDraws = 8192, MaxResources = 8192;
constexpr VkDeviceSize UniformBytes = 2 * 1024 * 1024;
constexpr VkDeviceSize MaxUniformBytes = 32 * 1024 * 1024;

using ProfileClock = std::chrono::steady_clock;

inline std::uint64_t Nanoseconds(ProfileClock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(ProfileClock::now() - start)
        .count();
}

// clang-format off
#define INSTANCE_FUNCTIONS(X) \
    X(DestroyInstance) \
    X(EnumeratePhysicalDevices) \
    X(EnumerateDeviceExtensionProperties) \
    X(GetPhysicalDeviceProperties) \
    X(GetPhysicalDeviceFeatures2) \
    X(GetPhysicalDeviceProperties2) \
    X(GetPhysicalDeviceExternalBufferProperties) \
    X(GetPhysicalDeviceQueueFamilyProperties) \
    X(GetPhysicalDeviceMemoryProperties) \
    X(GetPhysicalDeviceFormatProperties) \
    X(GetPhysicalDeviceImageFormatProperties) \
    X(CreateDevice) \
    X(GetDeviceProcAddr)
#define DEVICE_FUNCTIONS(X) \
    X(DestroyDevice) \
    X(GetDeviceQueue) \
    X(DeviceWaitIdle) \
    X(CreateSemaphore) \
    X(DestroySemaphore) \
    X(GetSemaphoreCounterValue) \
    X(WaitSemaphores) \
    X(SignalSemaphore) \
    X(QueueSubmit2) \
    X(CreateCommandPool) \
    X(DestroyCommandPool) \
    X(ResetCommandPool) \
    X(AllocateCommandBuffers) \
    X(CreateFence) \
    X(DestroyFence) \
    X(ResetFences) \
    X(GetFenceStatus) \
    X(WaitForFences) \
    X(BeginCommandBuffer) \
    X(EndCommandBuffer) \
    X(CmdPipelineBarrier2) \
    X(CreateQueryPool) \
    X(DestroyQueryPool) \
    X(GetQueryPoolResults) \
    X(CmdResetQueryPool) \
    X(CmdWriteTimestamp2) \
    X(CreateBuffer) \
    X(DestroyBuffer) \
    X(GetBufferMemoryRequirements) \
    X(AllocateMemory) \
    X(FreeMemory) \
    X(BindBufferMemory) \
    X(MapMemory) \
    X(UnmapMemory) \
    X(CreateImage) \
    X(DestroyImage) \
    X(GetImageMemoryRequirements) \
    X(BindImageMemory) \
    X(CreateImageView) \
    X(DestroyImageView) \
    X(CmdCopyBufferToImage) \
    X(CmdCopyBuffer) \
    X(CmdCopyImageToBuffer) \
    X(CmdCopyImage) \
    X(CmdBlitImage) \
    X(CmdBeginRendering) \
    X(CmdExecuteCommands) \
    X(CmdEndRendering) \
    X(CreateDescriptorSetLayout) \
    X(DestroyDescriptorSetLayout) \
    X(CreatePipelineLayout) \
    X(DestroyPipelineLayout) \
    X(CreateDescriptorPool) \
    X(DestroyDescriptorPool) \
    X(ResetDescriptorPool) \
    X(AllocateDescriptorSets) \
    X(UpdateDescriptorSets) \
    X(CreateShaderModule) \
    X(DestroyShaderModule) \
    X(CreateGraphicsPipelines) \
    X(CreateComputePipelines) \
    X(DestroyPipeline) \
    X(CreateSampler) \
    X(DestroySampler) \
    X(CmdBindPipeline) \
    X(CmdSetViewport) \
    X(CmdSetScissor) \
    X(CmdSetStencilReference) \
    X(CmdBindDescriptorSets) \
    X(CmdBindVertexBuffers) \
    X(CmdBindIndexBuffer) \
    X(CmdDraw) \
    X(CmdDrawIndexed) \
    X(CmdDispatch)
// clang-format on

struct Buffer {
    VkBuffer native = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize allocationBytes = 0;
};

struct Resource {
    std::uint32_t generation = 1;
    bool alive = false, uploaded = false;
    std::uint64_t lastUse = 0;
    std::uint64_t lastAsyncWrite = 0;
    BufferDesc description{};
    Buffer buffer;
    SnapshotBytes indices;
    TextureDesc texture{};
    VkImageView attachmentView = VK_NULL_HANDLE;
    unsigned mips = 1;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceSize allocationBytes = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageUsageFlags imageUsage = 0;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags2 stage = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 access = VK_ACCESS_2_NONE;
    VkAccelerationStructureKHR accelerationStructure = VK_NULL_HANDLE;
    VkDeviceAddress accelerationStructureAddress = 0;
};

struct SecondaryPair {
    VkCommandPool pools[2]{};
    VkCommandBuffer commands[2]{};
};
struct RecordedDraw {
    VkPipeline pipeline{};
    VkPipelineLayout layout{};
    VkDescriptorSet descriptors{};
    VkViewport viewport{};
    VkRect2D scissor{};
    unsigned stencil = 0;
    VkBuffer vertices{}, indices{};
    VkIndexType indexType{};
    unsigned first = 0, count = 0;
};
struct Frame {
    std::vector<Buffer> imports;
    std::vector<SecondaryPair> secondary;
    size_t usedPairs = 0;
    unsigned drawCapacity = InitialDraws;
    VkDeviceSize uniformCapacity = UniformBytes;
    VkQueryPool timing = VK_NULL_HANDLE;
    std::uint64_t timingCompletion = 0;
    VkSemaphore acquired = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkDescriptorPool descriptors = VK_NULL_HANDLE;
    Buffer uniforms;
    VkDeviceSize offset = 0;
    std::uint64_t completion = 0;
    unsigned draws = 0;
};

inline VkFormat ExactFormat(TextureFormat f) {
    if (f == TextureFormat::Rgba16Float)
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    if (f == TextureFormat::R8Unorm)
        return VK_FORMAT_R8_UNORM;
    if (f == TextureFormat::Rg8Unorm)
        return VK_FORMAT_R8G8_UNORM;
    if (f == TextureFormat::R16Float)
        return VK_FORMAT_R16_SFLOAT;
    return f == TextureFormat::Rgba8      ? VK_FORMAT_R8G8B8A8_UNORM
           : f == TextureFormat::R32Float ? VK_FORMAT_R32_SFLOAT
                                          : VK_FORMAT_D24_UNORM_S8_UINT;
}

inline VkImageAspectFlags Aspect(const Resource& r) {
    return (r.format == VK_FORMAT_D24_UNORM_S8_UINT || r.format == VK_FORMAT_D32_SFLOAT_S8_UINT)
               ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
               : VK_IMAGE_ASPECT_COLOR_BIT;
}

inline VkBlendFactor Blend(BlendFactor f) {
    constexpr VkBlendFactor values[] = {VK_BLEND_FACTOR_ZERO,
                                        VK_BLEND_FACTOR_ONE,
                                        VK_BLEND_FACTOR_SRC_COLOR,
                                        VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
                                        VK_BLEND_FACTOR_SRC_ALPHA,
                                        VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                                        VK_BLEND_FACTOR_DST_ALPHA,
                                        VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
                                        VK_BLEND_FACTOR_DST_COLOR,
                                        VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
                                        VK_BLEND_FACTOR_SRC_ALPHA_SATURATE};
    return values[unsigned(f)];
}

inline std::uint64_t ComputeProgramKey(const ComputeProgramDesc& description) {
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](const void* data, std::size_t size) {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    };
    mix(description.name.data(), description.name.size());
    mix(description.module.entry.data(), description.module.entry.size());
    for (const auto& binding : description.bindings) {
        const unsigned slot = binding.slot;
        mix(&slot, sizeof slot);
        const auto kind = static_cast<unsigned>(binding.kind);
        mix(&kind, sizeof kind);
    }
    mix(description.module.hlsl.data(), description.module.hlsl.size());
    mix(description.module.spirv.data(), description.module.spirv.size());
    return hash;
}

class VulkanDevice final : public Device {
public:
    void* library = nullptr;
    PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
    PFN_vkCreateInstance vkCreateInstance = nullptr;
    PFN_vkEnumerateInstanceLayerProperties vkEnumerateInstanceLayerProperties = nullptr;
    PFN_vkEnumerateInstanceExtensionProperties vkEnumerateInstanceExtensionProperties = nullptr;
#define DECLARE(name) PFN_vk##name vk##name = nullptr;
    INSTANCE_FUNCTIONS(DECLARE)
    DEVICE_FUNCTIONS(DECLARE)
#undef DECLARE
    PFN_vkCreateDebugUtilsMessengerEXT vkCreateDebugUtilsMessengerEXT = nullptr;
    PFN_vkDestroyDebugUtilsMessengerEXT vkDestroyDebugUtilsMessengerEXT = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkFormat attachmentDepthFormat = VK_FORMAT_UNDEFINED;
    VkFormat Format(TextureFormat f) const {
        return f == TextureFormat::DepthStencil ? attachmentDepthFormat : ExactFormat(f);
    }
    VkDevice native = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkQueue computeQueue = VK_NULL_HANDLE;
    unsigned computeFamily = 0;
    std::uint32_t queueFamilyIndices[2] = {0, 0};
    std::uint32_t queueFamilyIndexCount = 1;
    bool asyncComputeSupported = false;
    VkCommandPool asyncPool = VK_NULL_HANDLE;
    VkCommandBuffer asyncCommand = VK_NULL_HANDLE;
    VkDescriptorPool asyncDescriptorPool = VK_NULL_HANDLE;
    VkFence asyncFence = VK_NULL_HANDLE;
    std::uint64_t asyncIssued = 0, asyncCompleted = 0;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkSemaphore timeline = VK_NULL_HANDLE;
    VkSemaphore computeTimeline = VK_NULL_HANDLE;
    ComputeToken computeWait{};
    VkSemaphore testGate = VK_NULL_HANDLE;
    std::uint64_t gateValue = 0;
    bool gateBlocked = false;
    VkCommandPool transferPool = VK_NULL_HANDLE;
    VkCommandBuffer transfer = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptorLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout genericDescriptorLayout = VK_NULL_HANDLE;
    VkPipelineLayout genericPipelineLayout = VK_NULL_HANDLE;
    struct GenericProgram {
        VkShaderModule vertex = VK_NULL_HANDLE, pixel = VK_NULL_HANDLE;
    };
    std::map<std::string, GenericProgram> genericPrograms;
    struct ComputeProgramBinding {
        unsigned slot = 0;
        ShaderBindingKind kind = ShaderBindingKind::StorageBuffer;
    };
    struct ComputeProgram {
        VkShaderModule module = VK_NULL_HANDLE;
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        std::vector<ComputeProgramBinding> bindings;
    };
    std::map<std::uint64_t, ComputeProgram> computePrograms;
    VkDescriptorPool computePool = VK_NULL_HANDLE;
    VkQueryPool computeTiming = VK_NULL_HANDLE;
    ShaderPipeline genericPipeline;
    ShaderResourceBindings genericBindings;
    bool genericReady = false, genericBound = false;
    std::string genericError;
    bool wireframeSupported = false, bresenhamSupported = false;
    bool rayQuerySupported = false;
    bool shaderInt64AtomicsEnabled = false, shaderFloat16StorageEnabled = false;
    std::uint32_t asScratchAlignment = 256;
    PFN_vkGetBufferDeviceAddress vkGetBufferDeviceAddress = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR vkGetAccelerationStructureBuildSizesKHR = nullptr;
    PFN_vkCreateAccelerationStructureKHR vkCreateAccelerationStructureKHR = nullptr;
    PFN_vkDestroyAccelerationStructureKHR vkDestroyAccelerationStructureKHR = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR vkCmdBuildAccelerationStructuresKHR = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR vkGetAccelerationStructureDeviceAddressKHR =
        nullptr;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    unsigned family = 0, frameIndex = FrameCount - 1, width = 0, height = 0;
    std::uint64_t identity = detail::NextDeviceIdentity(), epoch = 1, issued = 0,
                  transferCompletion = 0;
    bool lost = false, pending = false, inFrame = false, rendering = false, modelReady = false,
         legacyInitialized = false, resetPrepared = false;
    std::atomic<unsigned> validationErrors{0};
    VulkanStats stats;
    bool profiling = false;
    unsigned timestampBits = 0;
    std::array<Frame, FrameCount> frames;
    bool parallelPass = false;
    RecordedDraw recording{};
    std::vector<RecordedDraw> batch;
    bool PrepareSecondaries();
    bool ExecuteSecondaries();
    void BindRaster(VkPipeline, VkViewport, unsigned);
    std::vector<Resource> resources;
    std::vector<Resource> retiring;
    // Failed transfer waits do not make queued allocations safe to destroy.
    // Keep them until device teardown, which waits for native queue completion.
    std::vector<Buffer> failedTransfers;
    std::vector<Resource> failedUploads;
    std::vector<unsigned> freeSlots;
    Resource legacyColor, legacyDepth, white;
    RenderPassState passes;
    ModelPipeline pipeline;
    ModelViewport viewport;
    std::array<Handle, 3> textures{};
    Handle shadow;
    std::map<std::string, VkPipeline> pipelines;
    std::map<std::string, VkSampler> samplers;
    VkShaderModule modelUvVs = VK_NULL_HANDLE, modelVs = VK_NULL_HANDLE, colorVs = VK_NULL_HANDLE,
                   modelPs = VK_NULL_HANDLE;
    VkShaderModule shadowUvVs = VK_NULL_HANDLE, shadowVs = VK_NULL_HANDLE,
                   outlineVs = VK_NULL_HANDLE, shadowPs = VK_NULL_HANDLE,
                   shadowDepthPs = VK_NULL_HANDLE;
    VkShaderModule postVs = VK_NULL_HANDLE, postPs = VK_NULL_HANDLE;
    std::string reason;
#ifdef _WIN32
    PFN_vkCreateWin32SurfaceKHR vkCreateWin32SurfaceKHR = nullptr;
    bool sharedRgbaSupported = false;
    std::array<std::uint8_t, VK_UUID_SIZE> deviceId{};
    bool AllocateSharedBuffer(Buffer&, VkDeviceSize, HANDLE);
    void TransferOwnership(VkCommandBuffer, const Buffer&, bool acquire);
    std::optional<std::array<std::uint8_t, 16>> SharedRgbaDeviceId() const override {
        if (sharedRgbaSupported && Live())
            return deviceId;
        return std::nullopt;
    }
    std::shared_future<bool> exportReady;
    Buffer exportBuffer;
    std::shared_ptr<const SharedRgbaBuffer> ShareRgba(Handle, unsigned, unsigned,
                                                      bool defer) override;
    bool CopySharedRgba(const SharedRgbaBuffer&, Handle) override;
#endif
    PFN_vkDestroySurfaceKHR vkDestroySurfaceKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR vkGetPhysicalDeviceSurfaceSupportKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR vkGetPhysicalDeviceSurfaceCapabilitiesKHR =
        nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR vkGetPhysicalDeviceSurfaceFormatsKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR vkGetPhysicalDeviceSurfacePresentModesKHR =
        nullptr;
    PFN_vkCreateSwapchainKHR vkCreateSwapchainKHR = nullptr;
    PFN_vkDestroySwapchainKHR vkDestroySwapchainKHR = nullptr;
    PFN_vkGetSwapchainImagesKHR vkGetSwapchainImagesKHR = nullptr;
    PFN_vkAcquireNextImageKHR vkAcquireNextImageKHR = nullptr;
    PFN_vkQueuePresentKHR vkQueuePresentKHR = nullptr;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    SwapchainDesc presentation;
    std::shared_ptr<const VulkanSurfaceSource> surfaceSource;
    std::vector<Resource> swapImages;
    std::vector<VkSemaphore> readyToPresent;
    unsigned activeImage = 0;
    bool presentationOutput = false, presentable = false, acquiredImage = false, retired = false;
    SurfaceHealth surfaceHealth = SurfaceHealth::Unknown;
    VkSurfaceTransformFlagBitsKHR surfaceTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    bool swapchainReadback = false;
    bool loseAtAcquire = false, loseAtPresent = false, deferAcquire = false;
    unsigned requiredDraws = InitialDraws;
    VkDeviceSize requiredUniforms = UniformBytes;

    // Inline helpers
    bool Check(VkResult result) {
        stats.lastError = result;
        if (result == VK_ERROR_DEVICE_LOST)
            lost = true;
        if (result == VK_ERROR_SURFACE_LOST_KHR)
            surfaceHealth = SurfaceHealth::Removed;
        return result == VK_SUCCESS;
    }
    bool Live() const { return native && !lost && !pending && !retired; }
    Backend BackendType() const override { return Backend::Vulkan; }
    const char* ShaderDiagnostic() const override { return genericError.c_str(); }
    static VkImageLayout SampledLayout(const Resource& r) {
        return IsDepthStencil(r.texture.format) ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                                : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    // Device lifecycle, capabilities, memory, timeline (vulkan_device.cpp)
    ~VulkanDevice() override;
    bool Initialize(unsigned w, unsigned h, VulkanDriver driver, VulkanOptions options,
                    const SwapchainDesc* window = nullptr);
    RasterCapabilities RasterFeatures() const override;
    ShaderCapabilities ShaderFeatures() const override;
    TextureFormatCapabilities FormatFeatures(TextureFormat f) const override;
    Capabilities Features() const override;
    RenderTargetLimits TargetLimits() const override;
    DeviceStatus Status() const override;
    ResourceLifecycleCapabilities ResourceLifecycleFeatures() const override;
    ModelCapabilities ModelFeatures() const override;
    bool ReserveFrameResources(std::uint32_t draws, std::uint64_t constantBytes) override;
    bool AllocateDrawDescriptors(unsigned capacity, VkDescriptorPool& output);
    void Release(Buffer& b);
    void Release(Resource& r);
    unsigned MemoryType(unsigned bits, VkMemoryPropertyFlags flags) const;
    void TrackAllocation(VkDeviceSize bytes, VkDeviceSize& allocationBytes);
    bool AllocateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Buffer& out,
                        bool deviceLocal = false);
    bool TransferStorage(Buffer& buffer, std::size_t offset, std::size_t size, const void* upload,
                         void* readback);
    bool AllocateImage(unsigned w, unsigned h, VkFormat format, unsigned mips,
                       VkImageUsageFlags usage, Resource& out, unsigned samples = 1);
    CompletionToken SignalCompletion() override;
    CompletionState PollCompletion(CompletionToken token) override;
    bool WaitCompletion(CompletionToken token, std::uint32_t timeout) override;
    bool CollectTimings(std::uint64_t completed, bool wait = false);
    bool CollectResources(bool waitTimings = false);
    bool Idle();
    bool PrepareForReset() override;
    bool RestoreAfterReset() override;

    // Resources, textures, samplers, shaders, graphics pipelines (vulkan_resources.cpp)
    Handle Insert(Resource&& r);
    Resource* Find(Handle h);
    Handle CreateBuffer(BufferDesc d, const void* initial) override;
    bool Upload(Handle h, std::size_t offset, const void* data, std::size_t size) override;
    bool UploadImage(Resource& r, const ModelTextureData& data);
    Handle CreateModelTexture(const ModelTextureData& data) override;
    Handle CreateTexture(TextureDesc d) override;
    bool UploadTexture(Handle h, TexturePixels data) override;
    Handle CreateRenderTexture(const RenderTextureDesc& d) override;
    bool Destroy(Handle h) override;
    bool EnsureModelTarget(const HistoryDesc& d) override;
    bool EnsurePresentationTarget(const HistoryDesc& d) override;
    bool MarkTargetInitialized(Handle h) override;
    bool SetFixedPipeline(FixedPipelineState) override;
    bool PrepareShaderPipeline(const ShaderPipeline& p) override;
    bool SetShaderPipeline(const ShaderPipeline& p) override;
    bool BindShaderResources(const ShaderResourceBindings& values) override;
    bool SetModelPipeline(const ModelPipeline& p) override;
    bool BindTexture(std::uint32_t slot, Handle h) override;
    bool BindShadowTexture(Handle h) override;
    bool MakePipeline(const ModelPipeline& p, VkPipeline& out,
                      const ShaderProgram* generic = nullptr,
                      const GenericProgram* binary = nullptr);
    VkSampler Sampler(const SamplerDesc& d, bool explicitFx9 = false);

    // Compute pipelines, async compute, acceleration structures (vulkan_compute_rt.cpp)
    bool PrepareComputeProgram(const ComputeProgramDesc& description) override;
    Handle CreateBottomLevelAS(const AccelerationStructureGeometry* geometries,
                               std::size_t count) override;
    Handle CreateTopLevelAS(const AccelerationStructureInstance* instances,
                            std::size_t count) override;
    bool DispatchComputeBatch(const ComputeDispatch*, std::size_t,
                              std::uint64_t* gpuNanoseconds) override;
    bool FinishCompute();
    bool RecordCompute(const ComputeProgramDesc& description, const ComputeBinding* bindings,
                       std::size_t bindingCount, const ComputeTextureBinding* textures,
                       std::size_t textureCount,
                       const ComputeStorageTextureBinding* storageTextures,
                       std::size_t storageTextureCount, const ComputeSamplerBinding* samplers,
                       std::size_t samplerCount, std::uint32_t groupsX, std::uint32_t groupsY,
                       std::uint32_t groupsZ,
                       const ComputeAccelerationStructureBinding* accelerationStructures,
                       std::size_t accelerationStructureCount);
    bool DispatchCompute(const ComputeProgramDesc& description, const ComputeBinding* bindings,
                         std::size_t bindingCount, const ComputeTextureBinding* textures,
                         std::size_t textureCount,
                         const ComputeStorageTextureBinding* storageTextures,
                         std::size_t storageTextureCount, const ComputeSamplerBinding* samplers,
                         std::size_t samplerCount, std::uint32_t groupsX, std::uint32_t groupsY,
                         std::uint32_t groupsZ,
                         const ComputeAccelerationStructureBinding* accelerationStructures,
                         std::size_t accelerationStructureCount) override;
    ComputeToken DispatchComputeAsync(
        const ComputeProgramDesc& description, const ComputeBinding* bindings,
        std::size_t bindingCount, const ComputeTextureBinding* textures, std::size_t textureCount,
        const ComputeStorageTextureBinding* storageTextures, std::size_t storageTextureCount,
        const ComputeSamplerBinding* samplers, std::size_t samplerCount, std::uint32_t groupsX,
        std::uint32_t groupsY, std::uint32_t groupsZ, CompletionToken waitFor,
        const ComputeAccelerationStructureBinding* accelerationStructures,
        std::size_t accelerationStructureCount) override;
    CompletionState PollCompute(ComputeToken token) override;
    bool WaitCompute(ComputeToken token, std::uint32_t timeout) override;
    void SetComputeWait(ComputeToken token) override;

    // Frame recording, draws, transfers, copies, mips, readbacks (vulkan_frame.cpp)
    void Barrier(VkCommandBuffer cmd, Resource& r, VkImageLayout layout,
                 VkPipelineStageFlags2 stage, VkAccessFlags2 access);
    bool Submit(VkCommandBuffer command, VkSemaphore waitBinary = VK_NULL_HANDLE,
                VkSemaphore signalBinary = VK_NULL_HANDLE, ComputeToken computeWaitArg = {});
    bool BeginTransfer();
    bool FinishTransfer(ComputeToken wait = {});
    unsigned RenderWidth() const;
    unsigned RenderHeight() const;
    Resource* ActiveColor();
    Resource* ActiveDepth();
    void BeginNative(Resource* color, Resource* depth, const PassAttachment* c,
                     const PassAttachment* d, unsigned w, unsigned h);
    bool BeginFrame(ClearColor clear) override;
    bool BeginRenderPass(const RenderPassDesc& pass) override;
    bool EndRenderPass() override;
    bool CopyToFrameOutput(Handle h) override;
    bool EndFrame() override;
    bool Read(Resource& r, std::vector<std::uint8_t>& bytes);
    bool GenerateRenderMips(Handle h) override;
    bool ReadRenderTexture(Handle h, AttachmentReadback& out) override;
    bool ReadModelTarget(RgbaImage& out) override;
    bool CopyTexture(Handle source, Handle destination) override;
    bool ReadTexture(Handle handle, void* output, std::size_t rowPitch, std::size_t bytes) override;
    bool ReadBuffer(Handle handle, void* output, std::size_t bytes) override;
    bool BindGenericDescriptors();
    bool BindDraw();
    bool Draw(NonIndexedDraw d) override;
    bool DrawIndexed(IndexedDraw d) override;

    // WSI surface, swapchain, present (vulkan_swapchain.cpp)
    bool ValidSurface(const SwapchainDesc& d) const;
    RebuildResult RebuildSurface(const SwapchainDesc& d);
    void ReleaseSurface();
    SurfaceHealth Health() const;
    SurfaceHealth SuboptimalHealth();
    bool Present() override;
};

class VulkanSwapchain final : public Swapchain {
    VulkanDevice& device;

public:
    explicit VulkanSwapchain(VulkanDevice& native);
    ~VulkanSwapchain() override;
    SwapchainDesc Description() const override;
    SwapchainSupport Query(const SwapchainDesc& d) const override;
    SurfaceHealth Health() const override;
    std::int64_t LastNativeError() const override;
    RebuildResult Rebuild(const SwapchainDesc& d, RebuildReason reason) override;
    bool WaitIdle() override;
    bool Retire() override;
};

} // namespace mikudancestudio::rhi::vk_internal
