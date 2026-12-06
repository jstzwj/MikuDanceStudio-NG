#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#define VK_USE_PLATFORM_WIN32_KHR
#else
#include <dlfcn.h>
#endif
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "mikudancestudio/rhi_vulkan.hpp"
#include "mikudancestudio/rhi_render_pass.hpp"
#include "rhi_model_constants.hpp"
#include "rhi_builtin_spirv.hpp"
#include "rhi_shader_spirv.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <filesystem>
#include <map>
#include <sstream>
#include <vector>
#include <chrono>

namespace mikudancestudio::rhi {
namespace {
constexpr unsigned FrameCount = 3, InitialDraws = 512, MaxDraws = 8192, MaxResources = 8192;
constexpr VkDeviceSize UniformBytes = 2 * 1024 * 1024;
constexpr VkDeviceSize MaxUniformBytes = 32 * 1024 * 1024;
using ProfileClock = std::chrono::steady_clock;
std::uint64_t Nanoseconds(ProfileClock::time_point start) {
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
    X(CmdCopyImageToBuffer) \
    X(CmdCopyImage) \
    X(CmdBlitImage) \
    X(CmdBeginRendering) \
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
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags2 stage = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 access = VK_ACCESS_2_NONE;
    VkAccelerationStructureKHR accelerationStructure = VK_NULL_HANDLE;
    VkDeviceAddress accelerationStructureAddress = 0;
};
struct Frame {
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
VkFormat ExactFormat(TextureFormat f) {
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
VkImageAspectFlags Aspect(const Resource& r) {
    return (r.format == VK_FORMAT_D24_UNORM_S8_UINT || r.format == VK_FORMAT_D32_SFLOAT_S8_UINT)
               ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
               : VK_IMAGE_ASPECT_COLOR_BIT;
}
VkBlendFactor Blend(BlendFactor f) {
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
std::uint64_t ComputeProgramKey(const ComputeProgramDesc& description) {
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
    ShaderPipeline genericPipeline;
    ShaderResourceBindings genericBindings;
    bool genericReady = false, genericBound = false;
    std::string genericError;
    bool wireframeSupported = false, bresenhamSupported = false;
    bool rayQuerySupported = false;
    std::uint32_t asScratchAlignment = 256;
    PFN_vkGetBufferDeviceAddress vkGetBufferDeviceAddress = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR vkGetAccelerationStructureBuildSizesKHR = nullptr;
    PFN_vkCreateAccelerationStructureKHR vkCreateAccelerationStructureKHR = nullptr;
    PFN_vkDestroyAccelerationStructureKHR vkDestroyAccelerationStructureKHR = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR vkCmdBuildAccelerationStructuresKHR = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR vkGetAccelerationStructureDeviceAddressKHR =
        nullptr;
    RasterCapabilities RasterFeatures() const override { return {wireframeSupported}; }
    ShaderCapabilities ShaderFeatures() const override {
        auto caps = GraphicsShaderProfile(detail::RuntimeSpirvCompilerAvailable(), true);
        caps.maxConstantBytes =
            (std::min)(caps.maxConstantBytes, properties.limits.maxUniformBufferRange);
        caps.constantAlignment = unsigned(
            (std::max)(VkDeviceSize(1), properties.limits.minUniformBufferOffsetAlignment));
        const auto aligned = [&](unsigned bytes) {
            return (bytes + caps.constantAlignment - 1) / caps.constantAlignment *
                   caps.constantAlignment;
        };
        caps.legacyDrawConstantBytes =
            aligned(sizeof(ModelVertexConstants)) + aligned(sizeof(detail::ModelPixelConstants)) +
            aligned(sizeof(BuiltinShadowConstants)) + aligned(sizeof(detail::PostProcessConstants));
        caps.maxFrameConstantBytes = MaxUniformBytes;
        caps.maxColorAttachments = (std::min)(4u, properties.limits.maxColorAttachments);
        return caps;
    }
    TextureFormatCapabilities FormatFeatures(TextureFormat f) const override {
        if (!physical || !TexturePixelBytes(f) && f != TextureFormat::DepthStencil)
            return {};
        VkFormatProperties data{};
        vkGetPhysicalDeviceFormatProperties(physical, Format(f), &data);
        const auto flags = data.optimalTilingFeatures;
        const bool depth = IsDepthStencil(f);
        VkImageFormatProperties image{};
        const auto usage = depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                 : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        unsigned samples = 1;
        if (vkGetPhysicalDeviceImageFormatProperties(physical, Format(f), VK_IMAGE_TYPE_2D,
                                                     VK_IMAGE_TILING_OPTIMAL, usage, 0,
                                                     &image) == VK_SUCCESS)
            samples = unsigned(image.sampleCounts) & 15u;
        const bool sampled =
            bool(flags & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) &&
            (!depth || bool(flags & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT));
        return {bool(flags & (depth ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
                                    : VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)),
                sampled,
                !depth && bool(flags & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT),
                bool(flags & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT),
                f == TextureFormat::Rgba8 &&
                    (flags & (VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                              VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) ==
                        (VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                         VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT),
                samples};
    }
    const char* ShaderDiagnostic() const override { return genericError.c_str(); }
    bool PrepareShaderPipeline(const ShaderPipeline&) override;
    bool PrepareComputeProgram(const ComputeProgramDesc&) override;
    Handle CreateBottomLevelAS(const AccelerationStructureGeometry*, std::size_t) override;
    Handle CreateTopLevelAS(const AccelerationStructureInstance*, std::size_t) override;
    bool DispatchCompute(const ComputeProgramDesc&, const ComputeBinding*, std::size_t,
                         const ComputeTextureBinding*, std::size_t,
                         const ComputeStorageTextureBinding*, std::size_t,
                         const ComputeSamplerBinding*, std::size_t, std::uint32_t, std::uint32_t,
                         std::uint32_t, const ComputeAccelerationStructureBinding*,
                         std::size_t) override;
    ComputeToken DispatchComputeAsync(const ComputeProgramDesc&, const ComputeBinding*, std::size_t,
                                      const ComputeTextureBinding*, std::size_t,
                                      const ComputeStorageTextureBinding*, std::size_t,
                                      const ComputeSamplerBinding*, std::size_t, std::uint32_t,
                                      std::uint32_t, std::uint32_t, CompletionToken,
                                      const ComputeAccelerationStructureBinding*,
                                      std::size_t) override;
    CompletionState PollCompute(ComputeToken) override;
    bool WaitCompute(ComputeToken, std::uint32_t) override;
    void SetComputeWait(ComputeToken) override;
    bool ReadTexture(Handle, void*, std::size_t, std::size_t) override;
    bool ReadBuffer(Handle, void*, std::size_t) override;
    bool SetShaderPipeline(const ShaderPipeline&) override;
    bool BindShaderResources(const ShaderResourceBindings& values) override {
        genericBound = false;
        if (!Live() || !inFrame || !modelReady || !genericReady)
            return false;
        const auto result = ValidateShaderBindings(genericPipeline, values, [&](Handle h) {
            const auto* r = Find(h);
            const auto* t = passes.Description(h);
            return ShaderTextureInfo{
                r && bool(r->image), r && r->uploaded, r && (t ? passes.CanSample(h) : r->uploaded),
                r && r->format == VK_FORMAT_R8G8B8A8_SRGB, t ? t->format : TextureFormat::Rgba8};
        });
        genericError = result.reason;
        if (!result)
            return false;
        for (const auto& s : values.samplers)
            if (s.sampler.maxAnisotropy > properties.limits.maxSamplerAnisotropy) {
                genericError = "sampler_anisotropy_not_supported";
                return false;
            }
        genericBindings = values;
        genericBound = true;
        return true;
    }
    bool BindGenericDescriptors();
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
    bool ValidSurface(const SwapchainDesc&) const;
    RebuildResult RebuildSurface(const SwapchainDesc&);
    void ReleaseSurface();
    SurfaceHealth Health() const;
    SurfaceHealth SuboptimalHealth();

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
    Capabilities Features() const override {
        return {true,
                true,
                true,
                true,
                true,
                asyncComputeSupported,
                rayQuerySupported,
                properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU};
    }
    RenderTargetLimits TargetLimits() const override {
        return {(std::min)({16384u, properties.limits.maxImageDimension2D,
                            properties.limits.maxFramebufferWidth}),
                (std::min)({16384u, properties.limits.maxImageDimension2D,
                            properties.limits.maxFramebufferHeight})};
    }
    DeviceStatus Status() const override {
        return {identity, epoch,
                lost     ? DeviceState::Removed
                : Live() ? DeviceState::Ready
                         : DeviceState::ResetPending};
    }
    ResourceLifecycleCapabilities ResourceLifecycleFeatures() const override {
        return {true, true, true, false, false};
    }
    ModelCapabilities ModelFeatures() const override {
        return {true, true, true, true, true, true, true, false, true, true, bool(chain), MaxDraws};
    }
    unsigned requiredDraws = InitialDraws;
    VkDeviceSize requiredUniforms = UniformBytes;
    bool ReserveFrameResources(std::uint32_t draws, std::uint64_t constantBytes) override {
        if (draws > MaxDraws || constantBytes > MaxUniformBytes || inFrame || !Live())
            return false;
        while (requiredDraws < draws)
            requiredDraws *= 2;
        while (requiredUniforms < constantBytes)
            requiredUniforms *= 2;
        return true;
    }
    bool AllocateDrawDescriptors(unsigned capacity, VkDescriptorPool& output) {
        VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4 * capacity},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, GraphicsTextureSlots * capacity},
            {VK_DESCRIPTOR_TYPE_SAMPLER, GraphicsTextureSlots * capacity}};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = capacity;
        info.poolSizeCount = 3;
        info.pPoolSizes = sizes;
        return Check(vkCreateDescriptorPool(native, &info, nullptr, &output));
    }
    bool SetFixedPipeline(FixedPipelineState) override {
        genericReady = genericBound = false;
        modelReady = false;
        return false;
    }
    bool Present() override;
    ~VulkanDevice() override {
        if (native) {
            if (gateBlocked) {
                VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
                signal.semaphore = testGate;
                signal.value = gateValue;
                vkSignalSemaphore(native, &signal);
            }
            if (vkDeviceWaitIdle)
                vkDeviceWaitIdle(native);
            ReleaseSurface();
            for (auto& r : resources)
                Release(r);
            for (auto& r : retiring)
                Release(r);
            for (auto& r : failedUploads)
                Release(r);
            for (auto& b : failedTransfers)
                Release(b);
            Release(legacyColor);
            Release(legacyDepth);
            Release(white);
            for (auto& f : frames) {
                if (f.timing)
                    vkDestroyQueryPool(native, f.timing, nullptr);
                if (f.acquired)
                    vkDestroySemaphore(native, f.acquired, nullptr);
                Release(f.uniforms);
                if (f.descriptors)
                    vkDestroyDescriptorPool(native, f.descriptors, nullptr);
                if (f.pool)
                    vkDestroyCommandPool(native, f.pool, nullptr);
            }
            for (auto p : pipelines)
                vkDestroyPipeline(native, p.second, nullptr);
            for (const auto& p : genericPrograms) {
                vkDestroyShaderModule(native, p.second.vertex, nullptr);
                vkDestroyShaderModule(native, p.second.pixel, nullptr);
            }
            for (const auto& p : computePrograms) {
                if (p.second.pipeline)
                    vkDestroyPipeline(native, p.second.pipeline, nullptr);
                if (p.second.pipelineLayout)
                    vkDestroyPipelineLayout(native, p.second.pipelineLayout, nullptr);
                if (p.second.layout)
                    vkDestroyDescriptorSetLayout(native, p.second.layout, nullptr);
                if (p.second.module)
                    vkDestroyShaderModule(native, p.second.module, nullptr);
            }
            if (computePool)
                vkDestroyDescriptorPool(native, computePool, nullptr);
            if (asyncDescriptorPool)
                vkDestroyDescriptorPool(native, asyncDescriptorPool, nullptr);
            if (asyncFence)
                vkDestroyFence(native, asyncFence, nullptr);
            if (asyncPool)
                vkDestroyCommandPool(native, asyncPool, nullptr);
            for (auto s : samplers)
                vkDestroySampler(native, s.second, nullptr);
            for (auto module : {modelVs, modelUvVs, colorVs, modelPs, shadowVs, shadowUvVs,
                                outlineVs, shadowPs, shadowDepthPs, postVs, postPs})
                if (module)
                    vkDestroyShaderModule(native, module, nullptr);
            if (pipelineLayout)
                vkDestroyPipelineLayout(native, pipelineLayout, nullptr);
            if (descriptorLayout)
                vkDestroyDescriptorSetLayout(native, descriptorLayout, nullptr);
            if (genericPipelineLayout)
                vkDestroyPipelineLayout(native, genericPipelineLayout, nullptr);
            if (genericDescriptorLayout)
                vkDestroyDescriptorSetLayout(native, genericDescriptorLayout, nullptr);
            if (transferPool)
                vkDestroyCommandPool(native, transferPool, nullptr);
            if (computeTimeline)
                vkDestroySemaphore(native, computeTimeline, nullptr);
            if (timeline)
                vkDestroySemaphore(native, timeline, nullptr);
            if (testGate)
                vkDestroySemaphore(native, testGate, nullptr);
            vkDestroyDevice(native, nullptr);
        }
        if (surface && vkDestroySurfaceKHR)
            vkDestroySurfaceKHR(instance, surface, nullptr);
        if (messenger && vkDestroyDebugUtilsMessengerEXT)
            vkDestroyDebugUtilsMessengerEXT(instance, messenger, nullptr);
        if (instance && vkDestroyInstance)
            vkDestroyInstance(instance, nullptr);
#ifdef _WIN32
        if (library)
            FreeLibrary(static_cast<HMODULE>(library));
#else
        if (library)
            dlclose(library);
#endif
    }
    void Release(Buffer& b) {
        stats.allocatedBytes -= b.allocationBytes;
        if (b.mapped)
            vkUnmapMemory(native, b.memory);
        if (b.native)
            vkDestroyBuffer(native, b.native, nullptr);
        if (b.memory)
            vkFreeMemory(native, b.memory, nullptr);
        b = {};
    }
    void Release(Resource& r) {
        stats.allocatedBytes -= r.allocationBytes;
        if (r.accelerationStructure && vkDestroyAccelerationStructureKHR)
            vkDestroyAccelerationStructureKHR(native, r.accelerationStructure, nullptr);
        Release(r.buffer);
        if (r.attachmentView)
            vkDestroyImageView(native, r.attachmentView, nullptr);
        if (r.view)
            vkDestroyImageView(native, r.view, nullptr);
        if (r.image)
            vkDestroyImage(native, r.image, nullptr);
        if (r.memory)
            vkFreeMemory(native, r.memory, nullptr);
        const auto generation = r.generation;
        r = {};
        r.generation = generation;
    }
    unsigned MemoryType(unsigned bits, VkMemoryPropertyFlags flags) const {
        for (unsigned i = 0; i < memoryProperties.memoryTypeCount; ++i)
            if ((bits & (1u << i)) &&
                (memoryProperties.memoryTypes[i].propertyFlags & flags) == flags)
                return i;
        return UINT32_MAX;
    }
    void TrackAllocation(VkDeviceSize bytes, VkDeviceSize& allocationBytes) {
        allocationBytes = bytes;
        stats.allocatedBytes += bytes;
        stats.peakAllocatedBytes = (std::max)(stats.peakAllocatedBytes, stats.allocatedBytes);
    }
    bool AllocateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Buffer& out) {
        VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        b.size = size;
        b.usage = usage;
        b.sharingMode =
            queueFamilyIndexCount > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
        b.queueFamilyIndexCount = queueFamilyIndexCount;
        b.pQueueFamilyIndices = queueFamilyIndexCount > 1 ? queueFamilyIndices : nullptr;
        if (!Check(vkCreateBuffer(native, &b, nullptr, &out.native)))
            return false;
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(native, out.native, &requirements);
        const auto type =
            MemoryType(requirements.memoryTypeBits,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (type == UINT32_MAX) {
            Release(out);
            return false;
        }
        VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        a.allocationSize = requirements.size;
        a.memoryTypeIndex = type;
        VkMemoryAllocateFlagsInfo flagsInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
        if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
            flagsInfo.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
            a.pNext = &flagsInfo;
        }
        if (!Check(vkAllocateMemory(native, &a, nullptr, &out.memory))) {
            Release(out);
            return false;
        }
        TrackAllocation(requirements.size, out.allocationBytes);
        if (!Check(vkBindBufferMemory(native, out.native, out.memory, 0)) ||
            !Check(vkMapMemory(native, out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped))) {
            Release(out);
            return false;
        }
        ++stats.bufferAllocations;
        return true;
    }
    bool AllocateImage(unsigned w, unsigned h, VkFormat format, unsigned mips,
                       VkImageUsageFlags usage, Resource& out, unsigned samples = 1) {
        VkFormatProperties support;
        vkGetPhysicalDeviceFormatProperties(physical, format, &support);
        const auto required =
            ((usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT
                                                           : 0) |
            ((usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
                 ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
                 : 0) |
            ((usage & VK_IMAGE_USAGE_SAMPLED_BIT)
                 ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                       VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT
                 : 0) |
            ((usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ? VK_FORMAT_FEATURE_TRANSFER_SRC_BIT : 0) |
            ((usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) ? VK_FORMAT_FEATURE_TRANSFER_DST_BIT : 0) |
            ((usage & VK_IMAGE_USAGE_STORAGE_BIT) ? VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT : 0);
        if ((support.optimalTilingFeatures & required) != required)
            return false;
        out.format = format;
        out.mips = mips;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {w, h, 1};
        info.mipLevels = mips;
        info.arrayLayers = 1;
        info.samples = static_cast<VkSampleCountFlagBits>(samples);
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage;
        info.sharingMode =
            queueFamilyIndexCount > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
        info.queueFamilyIndexCount = queueFamilyIndexCount;
        info.pQueueFamilyIndices = queueFamilyIndexCount > 1 ? queueFamilyIndices : nullptr;
        if (!Check(vkCreateImage(native, &info, nullptr, &out.image)))
            return false;
        VkMemoryRequirements requirements;
        vkGetImageMemoryRequirements(native, out.image, &requirements);
        const auto type =
            MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (type == UINT32_MAX) {
            Release(out);
            return false;
        }
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = type;
        if (!Check(vkAllocateMemory(native, &allocation, nullptr, &out.memory))) {
            Release(out);
            return false;
        }
        TrackAllocation(requirements.size, out.allocationBytes);
        if (!Check(vkBindImageMemory(native, out.image, out.memory, 0))) {
            Release(out);
            return false;
        }
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = out.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {Aspect(out), 0, mips, 0, 1};
        if (!Check(vkCreateImageView(native, &view, nullptr, &out.view))) {
            Release(out);
            return false;
        }
        return true;
    }
    void Barrier(VkCommandBuffer cmd, Resource& r, VkImageLayout layout,
                 VkPipelineStageFlags2 stage, VkAccessFlags2 access) {
        if (inFrame)
            r.lastUse = issued + 1;
        VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.srcStageMask = r.stage;
        b.srcAccessMask = r.access;
        b.dstStageMask = stage;
        b.dstAccessMask = access;
        b.oldLayout = r.layout;
        b.newLayout = layout;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = r.image;
        b.subresourceRange = {Aspect(r), 0, r.mips, 0, 1};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &b;
        vkCmdPipelineBarrier2(cmd, &dependency);
        r.layout = layout;
        r.stage = stage;
        r.access = access;
    }
    CompletionToken SignalCompletion() override {
        return Live() && !inFrame && issued ? CompletionToken{identity, issued} : CompletionToken{};
    }
    CompletionState PollCompletion(CompletionToken token) override {
        if (token.device != identity || !token.value || token.value > issued)
            return CompletionState::Invalid;
        if (lost)
            return CompletionState::DeviceLost;
        std::uint64_t completed = 0;
        if (!Check(vkGetSemaphoreCounterValue(native, timeline, &completed)))
            return lost ? CompletionState::DeviceLost : CompletionState::Invalid;
        stats.completed = completed;
        return completed >= token.value ? CompletionState::Complete : CompletionState::Pending;
    }
    bool WaitCompletion(CompletionToken token, std::uint32_t timeout) override {
        if (token.device != identity || !token.value || token.value > issued || lost)
            return false;
        const auto state = PollCompletion(token);
        if (state != CompletionState::Pending)
            return state == CompletionState::Complete && CollectResources(true);
        VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wait.semaphoreCount = 1;
        wait.pSemaphores = &timeline;
        wait.pValues = &token.value;
        ++stats.timelineWaits;
        const auto start = profiling ? ProfileClock::now() : ProfileClock::time_point{};
        const auto result = vkWaitSemaphores(native, &wait, std::uint64_t(timeout) * 1000000);
        if (profiling)
            stats.waitNanoseconds += Nanoseconds(start);
        return Check(result) && CollectResources(true);
    }
    bool CollectTimings(std::uint64_t completed, bool wait = false) {
        for (auto& frame : frames) {
            if (!frame.timingCompletion || frame.timingCompletion > completed)
                continue;
            std::uint64_t ticks[2]{};
            // A completed submission owns both timestamp writes. Some Metal
            // drivers publish query availability after the timeline value.
            // An explicit completion wait must drain these diagnostics before
            // the frame slot can reset its query pool and lose a sample.
            const auto result = vkGetQueryPoolResults(
                native, frame.timing, 0, 2, sizeof(ticks), ticks, sizeof(ticks[0]),
                VK_QUERY_RESULT_64_BIT | (wait ? VK_QUERY_RESULT_WAIT_BIT : 0));
            if (result == VK_NOT_READY)
                continue;
            if (!Check(result))
                return false;
            const auto mask =
                timestampBits == 64 ? ~std::uint64_t(0) : (std::uint64_t(1) << timestampBits) - 1;
            stats.gpuNanoseconds += std::uint64_t(double((ticks[1] - ticks[0]) & mask) *
                                                  properties.limits.timestampPeriod);
            ++stats.gpuFrames;
            frame.timingCompletion = 0;
        }
        return true;
    }
    bool CollectResources(bool waitTimings = false) {
        std::uint64_t completed = 0;
        if (!lost && !Check(vkGetSemaphoreCounterValue(native, timeline, &completed)))
            return false;
        stats.completed = completed;
        if (!lost && !CollectTimings(completed, waitTimings))
            return false;
        for (auto i = retiring.begin(); i != retiring.end();)
            if (lost || i->lastUse <= completed) {
                Release(*i);
                i = retiring.erase(i);
            } else
                ++i;
        stats.retiringResources = retiring.size();
        return true;
    }
    bool Idle() {
        if (!issued)
            return true;
        if (PollCompletion({identity, issued}) == CompletionState::Pending)
            ++stats.idleWaits;
        return WaitCompletion({identity, issued}, 5000);
    }
    bool Submit(VkCommandBuffer command, VkSemaphore waitBinary = VK_NULL_HANDLE,
                VkSemaphore signalBinary = VK_NULL_HANDLE, ComputeToken computeWaitArg = {}) {
        if (!Check(vkEndCommandBuffer(command))) {
            pending = true;
            return false;
        }
        const auto next = issued + 1;
        VkCommandBufferSubmitInfo c{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        c.commandBuffer = command;
        VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        signal.semaphore = timeline;
        signal.value = next;
        signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &c;
        submit.signalSemaphoreInfoCount = 1;
        VkSemaphoreSubmitInfo signals[2] = {signal, {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
        signals[1].semaphore = signalBinary;
        signals[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        submit.signalSemaphoreInfoCount = signalBinary ? 2 : 1;
        submit.pSignalSemaphoreInfos = signals;
        VkSemaphoreSubmitInfo waits[2]{};
        unsigned waitCount = 0;
        if (waitBinary) {
            waits[waitCount].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
            waits[waitCount].semaphore = waitBinary;
            waits[waitCount].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            ++waitCount;
        }
        if (computeWaitArg && computeWaitArg.device == identity && computeTimeline) {
            waits[waitCount].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
            waits[waitCount].semaphore = computeTimeline;
            waits[waitCount].value = computeWaitArg.value;
            waits[waitCount].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            ++waitCount;
        }
        if (waitCount) {
            submit.waitSemaphoreInfoCount = waitCount;
            submit.pWaitSemaphoreInfos = waits;
        }
        if (!Check(vkQueueSubmit2(queue, 1, &submit, VK_NULL_HANDLE))) {
            pending = true;
            return false;
        }
        issued = next;
        return true;
    }
    bool BeginTransfer() {
        if (!Live() || inFrame)
            return false;
        if (transferCompletion) {
            if (PollCompletion({identity, transferCompletion}) == CompletionState::Pending)
                ++stats.transferWaits;
            if (!WaitCompletion({identity, transferCompletion}, 5000))
                return false;
        }
        if (!Check(vkResetCommandPool(native, transferPool, 0)))
            return false;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        return Check(vkBeginCommandBuffer(transfer, &begin));
    }
    bool FinishTransfer() {
        if (Submit(transfer)) {
            transferCompletion = issued;
            if (PollCompletion({identity, issued}) == CompletionState::Pending)
                ++stats.transferWaits;
            if (WaitCompletion({identity, transferCompletion}, 5000))
                return true;
        }
        pending = true;
        return false;
    }
    Handle Insert(Resource&& r) {
        unsigned slot;
        if (freeSlots.empty()) {
            if (resources.size() >= MaxResources) {
                Release(r);
                return {};
            }
            slot = unsigned(resources.size());
            resources.emplace_back();
        } else {
            slot = freeSlots.back();
            freeSlots.pop_back();
        }
        r.generation = resources[slot].generation;
        r.alive = true;
        resources[slot] = std::move(r);
        return {slot, resources[slot].generation, identity};
    }
    Resource* Find(Handle h) {
        return h.device == identity && h.index < resources.size() && resources[h.index].alive &&
                       resources[h.index].generation == h.generation
                   ? &resources[h.index]
                   : nullptr;
    }
    static VkImageLayout SampledLayout(const Resource& r) {
        return IsDepthStencil(r.texture.format) ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                                : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    Handle CreateBuffer(BufferDesc d, const void* initial) override {
        if (!Live() || inFrame || !d.size || d.size > UINT32_MAX ||
            (d.usage != BufferUsage::Vertex && d.usage != BufferUsage::Index &&
             d.usage != BufferUsage::Uniform && d.usage != BufferUsage::Storage) ||
            (d.usage == BufferUsage::Index && d.indexFormat != IndexFormat::UInt16 &&
             d.indexFormat != IndexFormat::UInt32))
            return {};
        Resource r;
        r.description = d;
        const auto usage = d.usage == BufferUsage::Vertex    ? VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
                           : d.usage == BufferUsage::Index   ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT
                           : d.usage == BufferUsage::Storage ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT
                                                             : VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        if (!AllocateBuffer(d.size, usage, r.buffer))
            return {};
        if (initial) {
            std::memcpy(r.buffer.mapped, initial, d.size);
            r.uploaded = true;
        }
        if (d.usage == BufferUsage::Index) {
            r.indices.resize(d.size);
            if (initial)
                std::memcpy(r.indices.data(), initial, d.size);
            r.indices.Seal();
        }
        if (initial) {
            ++stats.resourceUploads;
            stats.bufferUploadBytes += d.size;
        }
        return Insert(std::move(r));
    }
    bool Upload(Handle h, std::size_t offset, const void* data, std::size_t size) override {
        auto* r = Find(h);
        if (!Live() || inFrame || !r || !r->buffer.native || !data || !size ||
            offset > r->description.size || size > r->description.size - offset ||
            (!r->uploaded && (offset || size != r->description.size)))
            return false;
        // Host writes cannot race the GPU. Do not wait for unrelated latest
        // submissions: SceneRenderer supplies completed slots, direct callers
        // must retry a busy resource after its own completion boundary.
        if (r->lastUse && PollCompletion({identity, r->lastUse}) != CompletionState::Complete) {
            ++stats.uploadBusyRejects;
            return false;
        }
        std::memcpy(static_cast<char*>(r->buffer.mapped) + offset, data, size);
        if (!r->indices.empty())
            std::memcpy(r->indices.data() + offset, data, size);
        r->indices.Seal();
        r->uploaded = true;
        ++stats.resourceUploads;
        stats.bufferUploadBytes += size;
        return true;
    }
    bool UploadImage(Resource& r, const ModelTextureData& data) {
        VkDeviceSize total = 0;
        std::vector<VkBufferImageCopy> regions;
        for (unsigned level = 0; level < data.levels.size(); ++level) {
            const auto& image = data.levels[level];
            VkBufferImageCopy copy{};
            copy.bufferOffset = total;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
            copy.imageExtent = {image.width, image.height, 1};
            regions.push_back(copy);
            total += image.pixels.size();
        }
        Buffer staging;
        if (!AllocateBuffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging))
            return false;
        for (unsigned i = 0; i < data.levels.size(); ++i)
            std::memcpy(static_cast<char*>(staging.mapped) + regions[i].bufferOffset,
                        data.levels[i].pixels.data(), data.levels[i].pixels.size());
        bool ok = BeginTransfer();
        if (ok) {
            Barrier(transfer, r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT);
            vkCmdCopyBufferToImage(transfer, staging.native, r.image, r.layout,
                                   unsigned(regions.size()), regions.data());
            Barrier(transfer, r, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            ok = FinishTransfer();
        }
        if (!ok && pending)
            failedTransfers.push_back(staging);
        else
            Release(staging);
        if (ok) {
            r.uploaded = true;
            ++stats.resourceUploads;
        }
        return ok;
    }
    Handle CreateModelTexture(const ModelTextureData& data) override {
        if (!Live() || inFrame || data.levels.empty() || data.levels.size() > 15 ||
            data.generateMips)
            return {};
        unsigned w = data.levels[0].width, h = data.levels[0].height;
        if (!w || !h || w > 16384 || h > 16384)
            return {};
        for (unsigned i = 0; i < data.levels.size(); ++i) {
            const auto& l = data.levels[i];
            if (l.width != w || l.height != h || l.pixels.size() != std::uint64_t(w) * h * 4 ||
                (w == 1 && h == 1 && i + 1 < data.levels.size()))
                return {};
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
        }
        Resource r;
        r.texture = {data.levels[0].width, data.levels[0].height, TextureFormat::Rgba8};
        if (!AllocateImage(r.texture.width, r.texture.height,
                           data.srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM,
                           unsigned(data.levels.size()),
                           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, r))
            return {};
        if (!UploadImage(r, data)) {
            if (pending)
                failedUploads.push_back(std::move(r));
            else
                Release(r);
            return {};
        }
        return Insert(std::move(r));
    }
    Handle CreateTexture(TextureDesc d) override {
        const bool allowedStorageFormat = d.storage && (d.format == TextureFormat::Rgba8 ||
                                                        d.format == TextureFormat::Rgba16Float ||
                                                        d.format == TextureFormat::R32Float);
        if (!Live() || inFrame || !d.width || !d.height || d.width > 4096 || d.height > 4096 ||
            (!allowedStorageFormat && d.format != TextureFormat::Rgba8) ||
            d.mips != TextureDesc::Mips::SingleLevel)
            return {};
        Resource r;
        r.texture = d;
        const VkImageUsageFlags usage =
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            (d.storage ? (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) : 0);
        if (!AllocateImage(d.width, d.height, Format(d.format), 1, usage, r))
            return {};
        if (d.storage)
            r.uploaded = true;
        return Insert(std::move(r));
    }
    bool UploadTexture(Handle h, TexturePixels data) override {
        auto* r = Find(h);
        if (!Live() || inFrame || !r || !r->image || passes.Description(h) || !data.data ||
            r->mips != 1 || data.rowPitch < std::size_t(r->texture.width) * 4 ||
            data.rowPitch > SIZE_MAX / r->texture.height ||
            data.bytes <
                data.rowPitch * (r->texture.height - 1) + std::size_t(r->texture.width) * 4)
            return false;
        ModelTextureData image;
        image.levels.push_back(
            {r->texture.width, r->texture.height,
             std::vector<std::uint8_t>(std::size_t(r->texture.width) * r->texture.height * 4)});
        for (unsigned y = 0; y < r->texture.height; ++y)
            std::memcpy(image.levels[0].pixels.data() + std::size_t(y) * r->texture.width * 4,
                        static_cast<const char*>(data.data) + y * data.rowPitch,
                        std::size_t(r->texture.width) * 4);
        return UploadImage(*r, image);
    }
    Handle CreateRenderTexture(const RenderTextureDesc& d) override {
        if (!Live() || inFrame || !QueryShaderTextureSupport(*this, d))
            return {};
        const bool depth = IsDepthStencil(d.format);
        VkImageUsageFlags usage = depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                        : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (d.access & unsigned(TextureAccess::Sampled))
            usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
        if (d.access & unsigned(TextureAccess::CopySource))
            usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        Resource r;
        r.texture = {d.width, d.height, d.format};
        r.uploaded = true;
        if (d.mips > 1)
            usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!AllocateImage(d.width, d.height, Format(d.format), d.mips, usage, r, d.samples))
            return {};
        if (d.mips > 1) {
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = r.image;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = Format(d.format);
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (!Check(vkCreateImageView(native, &view, nullptr, &r.attachmentView))) {
                Release(r);
                return {};
            }
        }
        const auto h = Insert(std::move(r));
        if (!h)
            return {};
        if (!passes.Register(h, d)) {
            Destroy(h);
            return {};
        }
        return h;
    }
    bool Destroy(Handle h) override {
        auto* r = Find(h);
        if (inFrame || !r || (!Live() && !lost) || !CollectResources())
            return false;
        passes.Erase(h);
        const auto generation = r->generation;
        if (!lost && r->lastUse > stats.completed) {
            retiring.push_back(std::move(*r));
            *r = {};
            r->generation = generation;
            stats.retiringResources = retiring.size();
            stats.peakRetiringResources = std::max(stats.peakRetiringResources, retiring.size());
        } else
            Release(*r);
        r->alive = false;
        if (++r->generation)
            freeSlots.push_back(h.index);
        return true;
    }
    bool EnsureModelTarget(const HistoryDesc& d) override {
        if (!Live() || inFrame || !ValidHistoryDesc(d) || d.samples != 1 || !d.color || !d.depth ||
            !d.stencil || d.width > 4096 || d.height > 4096)
            return false;
        presentationOutput = false;
        if (d.width == width && d.height == height && legacyColor.image)
            return true;
        Resource color, depth;
        color.texture = {d.width, d.height, TextureFormat::Rgba8};
        depth.texture = {d.width, d.height, TextureFormat::DepthStencil};
        if (!AllocateImage(d.width, d.height, VK_FORMAT_R8G8B8A8_UNORM, 1,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                           color))
            return false;
        if (!AllocateImage(d.width, d.height, attachmentDepthFormat, 1,
                           VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, depth) ||
            !Idle()) {
            Release(color);
            Release(depth);
            return false;
        }
        Release(legacyColor);
        Release(legacyDepth);
        legacyColor = std::move(color);
        legacyDepth = std::move(depth);
        width = d.width;
        height = d.height;
        ++epoch;
        legacyInitialized = false;
        passes.InvalidateContents();
        return true;
    }
    bool EnsurePresentationTarget(const HistoryDesc& d) override {
        if (!chain || retired || d.width != presentation.width || d.height != presentation.height ||
            !EnsureModelTarget(d))
            return false;
        presentationOutput = true;
        return true;
    }
    unsigned RenderWidth() const {
        if (!passes.Active())
            return width;
        const auto& p = passes.Current();
        return passes.Description(PrimaryAttachment(p)->texture)->width;
    }
    unsigned RenderHeight() const {
        if (!passes.Active())
            return height;
        const auto& p = passes.Current();
        return passes.Description(PrimaryAttachment(p)->texture)->height;
    }
    Resource* ActiveColor() {
        return passes.Active() ? (ColorAttachments(passes.Current()).empty()
                                      ? nullptr
                                      : Find(ColorAttachments(passes.Current())[0].texture))
                               : &legacyColor;
    }
    Resource* ActiveDepth() {
        return passes.Active()
                   ? (passes.Current().depthStencil ? Find(passes.Current().depthStencil->texture)
                                                    : nullptr)
                   : &legacyDepth;
    }
    void BeginNative(Resource* color, Resource* depth, const PassAttachment* c,
                     const PassAttachment* d, unsigned w, unsigned h) {
        const auto cmd = frames[frameIndex].commands;
        VkRenderingAttachmentInfo depthInfo{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        std::vector<VkRenderingAttachmentInfo> colorInfos;
        const auto load = [](AttachmentLoad l) {
            return l == AttachmentLoad::Clear  ? VK_ATTACHMENT_LOAD_OP_CLEAR
                   : l == AttachmentLoad::Load ? VK_ATTACHMENT_LOAD_OP_LOAD
                                               : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        };
        const auto store = [](AttachmentStore s) {
            return s == AttachmentStore::Store ? VK_ATTACHMENT_STORE_OP_STORE
                                               : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        };
        const auto addColor = [&](Resource* resource, const PassAttachment& attachment) {
            Barrier(cmd, *resource, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            VkRenderingAttachmentInfo info{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            info.imageView = resource->attachmentView ? resource->attachmentView : resource->view;
            info.imageLayout = resource->layout;
            info.loadOp = load(attachment.load);
            info.storeOp = store(attachment.store);
            info.clearValue.color = {{attachment.clear.red, attachment.clear.green,
                                      attachment.clear.blue, attachment.clear.alpha}};
            if (attachment.resolve) {
                auto& resolve = *Find(attachment.resolve);
                Barrier(cmd, resolve, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
                info.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
                info.resolveImageView =
                    resolve.attachmentView ? resolve.attachmentView : resolve.view;
                info.resolveImageLayout = resolve.layout;
            }
            colorInfos.push_back(info);
        };
        if (passes.Active()) {
            for (const auto& attachment : ColorAttachments(passes.Current()))
                addColor(Find(attachment.texture), attachment);
        } else if (color)
            addColor(color, *c);
        if (depth) {
            Barrier(cmd, *depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
            depthInfo.imageView = depth->view;
            depthInfo.imageLayout = depth->layout;
            depthInfo.loadOp = load(d->load);
            depthInfo.storeOp = store(d->store);
            depthInfo.clearValue.depthStencil = {d->clearDepth, d->clearStencil};
        }
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea.extent = {w, h};
        info.layerCount = 1;
        info.colorAttachmentCount = unsigned(colorInfos.size());
        info.pColorAttachments = colorInfos.data();
        info.pDepthAttachment = info.pStencilAttachment = depth ? &depthInfo : nullptr;
        vkCmdBeginRendering(cmd, &info);
        rendering = true;
    }
    bool BeginFrame(ClearColor clear) override {
        if (!Live() || inFrame || presentable || !legacyColor.image || !std::isfinite(clear.red) ||
            !std::isfinite(clear.green) || !std::isfinite(clear.blue) ||
            !std::isfinite(clear.alpha))
            return false;
        if (!CollectResources())
            return false;
        auto& f = frames[(frameIndex + 1) % FrameCount];
        if (f.completion && PollCompletion({identity, f.completion}) == CompletionState::Pending)
            ++stats.frameWaits;
        if (f.completion && !WaitCompletion({identity, f.completion}, 5000))
            return false;
        if (f.drawCapacity < requiredDraws) {
            VkDescriptorPool replacement = VK_NULL_HANDLE;
            if (!AllocateDrawDescriptors(requiredDraws, replacement))
                return false;
            vkDestroyDescriptorPool(native, f.descriptors, nullptr);
            f.descriptors = replacement;
            f.drawCapacity = requiredDraws;
        }
        if (f.uniformCapacity < requiredUniforms) {
            Buffer replacement;
            if (!AllocateBuffer(requiredUniforms, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, replacement))
                return false;
            Release(f.uniforms);
            f.uniforms = replacement;
            f.uniformCapacity = requiredUniforms;
        }
        if (!Check(vkResetCommandPool(native, f.pool, 0)) ||
            !Check(vkResetDescriptorPool(native, f.descriptors, 0)))
            return false;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (!Check(vkBeginCommandBuffer(f.commands, &begin)))
            return false;
        if (presentationOutput) {
            if (!chain || retired || Health() == SurfaceHealth::Suspended ||
                Health() == SurfaceHealth::Removed || surfaceHealth == SurfaceHealth::Resettable)
                return false;
            const auto start = profiling ? ProfileClock::now() : ProfileClock::time_point{};
            // Android can stop consuming a covered BufferQueue while menus or
            // an IME Surface are being attached. Never block the GUI event loop
            // which must finish those transitions before presentation resumes.
#ifdef __ANDROID__
            constexpr std::uint64_t acquireTimeout = 0;
#else
            constexpr std::uint64_t acquireTimeout = 5000000000ull;
#endif
            const auto result =
                deferAcquire    ? VK_NOT_READY
                : loseAtAcquire ? VK_ERROR_SURFACE_LOST_KHR
                                : vkAcquireNextImageKHR(native, chain, acquireTimeout, f.acquired,
                                                        VK_NULL_HANDLE, &activeImage);
            loseAtAcquire = deferAcquire = false;
            if (profiling)
                stats.acquireNanoseconds += Nanoseconds(start);
            if (result == VK_NOT_READY || result == VK_TIMEOUT) {
                surfaceHealth = SurfaceHealth::Busy;
                return false;
            }
            if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
                Check(result);
                if (result == VK_ERROR_OUT_OF_DATE_KHR)
                    surfaceHealth = SurfaceHealth::Resettable;
                return false;
            }
            acquiredImage = true;
            surfaceHealth = result == VK_SUBOPTIMAL_KHR ? SuboptimalHealth() : SurfaceHealth::Ready;
        }
        frameIndex = (frameIndex + 1) % FrameCount;
        if (f.timing) {
            vkCmdResetQueryPool(f.commands, f.timing, 0, 2);
            vkCmdWriteTimestamp2(f.commands, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, f.timing, 0);
        }
        f.offset = 0;
        f.draws = 0;
        inFrame = true;
        modelReady = false;
        textures = {};
        shadow = {};
        PassAttachment c, d;
        c.clear = clear;
        BeginNative(&legacyColor, &legacyDepth, &c, &d, width, height);
        vkCmdEndRendering(f.commands);
        rendering = false;
        legacyInitialized = true;
        return true;
    }
    bool MarkTargetInitialized(Handle h) override {
        if (!Live() || inFrame || !Find(h))
            return false;
        return passes.MarkInitialized(h);
    }
    bool BeginRenderPass(const RenderPassDesc& pass) override {
        // Dynamic rendering has no portable way to skip a color slot: the
        // attachment array is dense, so a hole would either shift later slots or
        // need a throwaway attachment. Reject instead of binding the wrong
        // target; D3D11 (null RTV) and Null accept sparse slots.
        for (const auto& attachment : ColorAttachments(pass))
            if (!attachment.texture) {
                genericError = "sparse_color_attachment_not_supported";
                return false;
            }
        if (!Live() || !inFrame ||
            ColorAttachments(pass).size() > ShaderFeatures().maxColorAttachments ||
            !passes.Begin(pass))
            return false;
        const auto cmd = frames[frameIndex].commands;
        if (rendering)
            vkCmdEndRendering(cmd);
        rendering = false;
        for (auto h : pass.sampled) {
            auto* sampled = Find(h);
            if (!sampled)
                return false;
            Barrier(cmd, *sampled, SampledLayout(*sampled), VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
        BeginNative(ActiveColor(), ActiveDepth(), pass.color ? &*pass.color : nullptr,
                    pass.depthStencil ? &*pass.depthStencil : nullptr, RenderWidth(),
                    RenderHeight());
        modelReady = false;
        textures = {};
        shadow = {};
        return true;
    }
    bool EndRenderPass() override {
        if (!Live() || !inFrame || !passes.Active() || !rendering)
            return false;
        vkCmdEndRendering(frames[frameIndex].commands);
        rendering = false;
        modelReady = false;
        textures = {};
        shadow = {};
        return passes.End();
    }
    bool CopyToFrameOutput(Handle h) override {
        auto* r = Find(h);
        const auto* t = passes.Description(h);
        if (!Live() || !inFrame || rendering || !r || !t || t->format != TextureFormat::Rgba8 ||
            t->width != width || t->height != height || !passes.CanRead(h))
            return false;
        const auto cmd = frames[frameIndex].commands;
        const auto layout = r->layout;
        const auto stage = r->stage;
        const auto access = r->access;
        Barrier(cmd, *r, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT);
        Barrier(cmd, legacyColor, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = {width, height, 1};
        vkCmdCopyImage(cmd, r->image, r->layout, legacyColor.image, legacyColor.layout, 1, &region);
        Barrier(cmd, *r, layout, stage, access);
        modelReady = false;
        legacyInitialized = true;
        return true;
    }
    bool EndFrame() override {
        if (!Live() || !inFrame || passes.Active())
            return false;
        if (rendering)
            vkCmdEndRendering(frames[frameIndex].commands);
        rendering = false;
        inFrame = false;
        modelReady = false;
        auto& frame = frames[frameIndex];
        if (presentationOutput) {
            if (!acquiredImage)
                return false;
            auto& target = swapImages[activeImage];
            Barrier(frame.commands, legacyColor, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            Barrier(frame.commands, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            VkImageBlit copy{};
            copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.srcOffsets[1] = copy.dstOffsets[1] = {int(width), int(height), 1};
            vkCmdBlitImage(frame.commands, legacyColor.image, legacyColor.layout, target.image,
                           target.layout, 1, &copy, VK_FILTER_NEAREST);
            Barrier(frame.commands, target, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                    VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
        }
        if (frame.timing)
            vkCmdWriteTimestamp2(frame.commands, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, frame.timing,
                                 1);
        const auto submitted =
            Submit(frame.commands, presentationOutput ? frame.acquired : VK_NULL_HANDLE,
                   presentationOutput ? readyToPresent[activeImage] : VK_NULL_HANDLE, computeWait);
        computeWait = {};
        if (!submitted)
            return false;
        presentable = presentationOutput;
        frames[frameIndex].completion = issued;
        if (frame.timing)
            frame.timingCompletion = issued;
        ++stats.submissions;
        return true;
    }
    bool PrepareForReset() override {
        if (!Live() || inFrame || !Idle())
            return false;
        pending = true;
        resetPrepared = true;
        ++epoch;
        passes.InvalidateContents();
        legacyInitialized = false;
        return true;
    }
    bool RestoreAfterReset() override {
        if (!native || lost || !pending || !resetPrepared || inFrame)
            return false;
        pending = false;
        resetPrepared = false;
        return true;
    }
    bool Read(Resource& r, std::vector<std::uint8_t>& bytes) {
        ++stats.readbacks;
        if (!BeginTransfer())
            return false;
        Buffer staging;
        if (!AllocateBuffer(VkDeviceSize(r.texture.width) * r.texture.height *
                                TexturePixelBytes(r.texture.format),
                            VK_BUFFER_USAGE_TRANSFER_DST_BIT, staging))
            return false;
        const auto layout = r.layout;
        const auto stage = r.stage;
        const auto access = r.access;
        Barrier(transfer, r, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy region{};
        const VkImageAspectFlags aspect = IsDepthStencil(r.texture.format)
                                              ? VK_IMAGE_ASPECT_DEPTH_BIT
                                              : VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource = {aspect, 0, 0, 1};
        region.imageExtent = {r.texture.width, r.texture.height, 1};
        vkCmdCopyImageToBuffer(transfer, r.image, r.layout, staging.native, 1, &region);
        VkBufferMemoryBarrier2 b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        b.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.buffer = staging.native;
        b.size = VK_WHOLE_SIZE;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.bufferMemoryBarrierCount = 1;
        dep.pBufferMemoryBarriers = &b;
        vkCmdPipelineBarrier2(transfer, &dep);
        Barrier(transfer, r, layout, stage, access);
        const bool ok = FinishTransfer();
        if (ok) {
            bytes.resize(std::size_t(r.texture.width) * r.texture.height *
                         TexturePixelBytes(r.texture.format));
            std::memcpy(bytes.data(), staging.mapped, bytes.size());
        }
        if (!ok && pending)
            failedTransfers.push_back(staging);
        else
            Release(staging);
        return ok;
    }
    bool GenerateRenderMips(Handle h) override {
        if (!Live() || !inFrame || rendering || !passes.CanGenerateMips(h))
            return false;
        auto& r = *Find(h);
        auto cmd = frames[frameIndex].commands;
        Barrier(cmd, r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT);
        auto transition = [&](unsigned level, VkImageLayout from, VkImageLayout to,
                              VkAccessFlags2 source, VkAccessFlags2 dest) {
            VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            b.srcAccessMask = source;
            b.dstAccessMask = dest;
            b.oldLayout = from;
            b.newLayout = to;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = r.image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
            VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            info.imageMemoryBarrierCount = 1;
            info.pImageMemoryBarriers = &b;
            vkCmdPipelineBarrier2(cmd, &info);
        };
        unsigned w = r.texture.width, hgt = r.texture.height;
        for (unsigned level = 1; level < r.mips; ++level) {
            transition(level - 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                       VK_ACCESS_2_TRANSFER_READ_BIT);
            const unsigned nw = std::max(1u, w / 2), nh = std::max(1u, hgt / 2);
            VkImageBlit region{};
            region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
            region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
            region.srcOffsets[1] = {int(w), int(hgt), 1};
            region.dstOffsets[1] = {int(nw), int(nh), 1};
            vkCmdBlitImage(cmd, r.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_LINEAR);
            transition(level - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_2_TRANSFER_READ_BIT,
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            w = nw;
            hgt = nh;
        }
        transition(r.mips - 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        r.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        r.stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        r.access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        modelReady = false;
        return passes.GenerateMips(h);
    }
    bool ReadRenderTexture(Handle h, AttachmentReadback& out) override {
        auto* r = Find(h);
        const auto* d = passes.Description(h);
        if (!Live() || inFrame || !r || !d || !passes.CanRead(h))
            return false;
        AttachmentReadback next;
        next.description = *d;
        if (!Read(*r, next.bytes))
            return false;
        out = std::move(next);
        return true;
    }
    bool ReadModelTarget(RgbaImage& out) override {
        if (!Live() || inFrame || !legacyInitialized)
            return false;
        RgbaImage next;
        next.width = width;
        next.height = height;
        if (!Read(legacyColor, next.pixels))
            return false;
        out = std::move(next);
        return true;
    }
    bool CopyTexture(Handle source, Handle destination) override {
        auto* s = Find(source);
        auto* d = Find(destination);
        const auto* target = passes.Description(destination);
        if (!Live() || !inFrame || rendering || passes.Active() || !s || !d || !s->image ||
            !d->image || !s->uploaded || !target || passes.Description(source) || s == d ||
            s->format != d->format || target->width != d->texture.width ||
            target->height != d->texture.height)
            return false;
        const auto cmd = frames[frameIndex].commands;
        const auto sourceLayout = s->layout;
        const auto sourceStage = s->stage;
        const auto sourceAccess = s->access;
        Barrier(cmd, *s, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT);
        Barrier(cmd, *d, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageCopy copy{};
        copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent = {target->width, target->height, 1};
        vkCmdCopyImage(cmd, s->image, s->layout, d->image, d->layout, 1, &copy);
        Barrier(cmd, *d, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        Barrier(cmd, *s, sourceLayout, sourceStage, sourceAccess);
        return passes.MarkInitialized(destination);
    }
    bool BindTexture(std::uint32_t slot, Handle h) override {
        if (genericReady)
            return false;
        auto* r = Find(h);
        if (!Live() || !inFrame || !modelReady || slot >= 3 ||
            pipeline.shader.layout.stages[slot].role == MaterialTextureRole::None || !r ||
            !r->image || !r->uploaded || (passes.Description(h) && !passes.CanSample(h)))
            return false;
        textures[slot] = h;
        return true;
    }
    bool BindShadowTexture(Handle h) override {
        const auto* d = passes.Description(h);
        if (!Live() || !inFrame || !modelReady ||
            pipeline.shadow.mode != BuiltinShadowMode::Material || !Find(h) || !d ||
            (d->format != TextureFormat::R32Float && !IsDepthStencil(d->format)) ||
            !passes.CanSample(h))
            return false;
        shadow = h;
        return true;
    }
    bool SetModelPipeline(const ModelPipeline&) override;
    bool Draw(NonIndexedDraw) override;
    bool DrawIndexed(IndexedDraw) override;
    bool BindDraw();
    bool MakePipeline(const ModelPipeline&, VkPipeline&, const ShaderProgram* = nullptr,
                      const GenericProgram* = nullptr);
    VkSampler Sampler(const SamplerDesc&, bool explicitFx9 = false);
    bool Initialize(unsigned, unsigned, VulkanDriver, VulkanOptions,
                    const SwapchainDesc* = nullptr);
};

bool VulkanDevice::ValidSurface(const SwapchainDesc& d) const {
    if (surfaceSource)
        return ValidSwapchainDesc(d) && surfaceSource->lease && surfaceSource->create &&
               surfaceSource->health && surfaceSource->window.system == d.window.system &&
               surfaceSource->window.handle == d.window.handle && d.windowed && d.width <= 4096 &&
               d.height <= 4096 && d.color == SurfaceColor::Rgba8 &&
               d.depth == SurfaceDepth::Depth24Stencil8 && d.samples == 1 && !d.quality &&
               d.swap == SurfaceSwap::Discard;
#ifdef _WIN32
    return ValidSwapchainDesc(d) && d.window.system == WindowSystem::Win32 &&
           IsWindow(reinterpret_cast<HWND>(d.window.handle)) && d.windowed && d.width <= 4096 &&
           d.height <= 4096 && d.color == SurfaceColor::Rgba8 &&
           d.depth == SurfaceDepth::Depth24Stencil8 && d.samples == 1 && !d.quality &&
           d.swap == SurfaceSwap::Discard &&
           (!presentation.window.handle || d.window.handle == presentation.window.handle);
#else
    return false;
#endif
}
SurfaceHealth VulkanDevice::Health() const {
    if (lost || retired)
        return SurfaceHealth::Removed;
    if (surfaceSource) {
        const auto host = surfaceSource->health();
        if (host != SurfaceHealth::Ready)
            return host;
        return surfaceHealth;
    }
#ifdef _WIN32
    if (!IsWindow(reinterpret_cast<HWND>(presentation.window.handle)))
        return SurfaceHealth::Removed;
    if (IsIconic(reinterpret_cast<HWND>(presentation.window.handle)))
        return SurfaceHealth::Suspended;
#endif
    return surfaceHealth;
}
SurfaceHealth VulkanDevice::SuboptimalHealth() {
#ifdef __ANDROID__
    // Android reports SUBOPTIMAL whenever preTransform differs from the
    // display hint. IDENTITY deliberately leaves rotation to WSI, so this
    // advisory can persist after a successful rebuild. Rebuild only when
    // the actual surface extent or transform changes, never every frame.
    VkSurfaceCapabilitiesKHR caps{};
    if (!Check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps)))
        return surfaceHealth;
    if (caps.currentTransform == surfaceTransform &&
        (caps.currentExtent.width == UINT32_MAX ||
         (caps.currentExtent.width == presentation.width &&
          caps.currentExtent.height == presentation.height)))
        return SurfaceHealth::Ready;
#endif
    return SurfaceHealth::Resettable;
}
void VulkanDevice::ReleaseSurface() {
    for (auto semaphore : readyToPresent)
        if (semaphore)
            vkDestroySemaphore(native, semaphore, nullptr);
    readyToPresent.clear();
    swapImages.clear();
    if (chain)
        vkDestroySwapchainKHR(native, chain, nullptr);
    chain = VK_NULL_HANDLE;
    presentable = acquiredImage = false;
}
RebuildResult VulkanDevice::RebuildSurface(const SwapchainDesc& d) {
    if (!ValidSurface(d))
        return RebuildResult::Unsupported;
    if (lost || retired ||
        ((surfaceSource || presentation.window.handle) && Health() == SurfaceHealth::Removed))
        return RebuildResult::ReplacementRequired;
    if (!Live() || inFrame || presentable || acquiredImage)
        return RebuildResult::Busy;
    VkSurfaceCapabilitiesKHR caps{};
    if (!Check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps)))
        return RebuildResult::Failed;
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
        return RebuildResult::Unsupported;
    // finalColor is already in the window's displayed orientation. Declaring
    // currentTransform would promise that we pre-rotated it to the display's
    // native orientation (false on portrait-native phones). WSI must apply
    // the display transform once to our canonical frame output.
    if (!(caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR))
        return RebuildResult::Unsupported;
    if (!caps.currentExtent.width || !caps.currentExtent.height)
        return RebuildResult::RetryLater;
    if (caps.currentExtent.width != UINT32_MAX &&
        (caps.currentExtent.width != d.width || caps.currentExtent.height != d.height))
        return RebuildResult::RetryLater;
    if (d.width < caps.minImageExtent.width || d.width > caps.maxImageExtent.width ||
        d.height < caps.minImageExtent.height || d.height > caps.maxImageExtent.height)
        return RebuildResult::Unsupported;
    unsigned count = 0;
    if (!Check(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr)))
        return RebuildResult::Failed;
    std::vector<VkSurfaceFormatKHR> formats(count);
    if (!Check(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data())))
        return RebuildResult::Failed;
    VkSurfaceFormatKHR selected{};
    selected.format = VK_FORMAT_UNDEFINED;
    for (auto desired : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM})
        for (auto f : formats)
            if (f.format == desired && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                selected.format == VK_FORMAT_UNDEFINED)
                selected = f;
    if (selected.format == VK_FORMAT_UNDEFINED)
        return RebuildResult::Unsupported;
    VkFormatProperties sourceSupport{}, destSupport{};
    vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R8G8B8A8_UNORM, &sourceSupport);
    vkGetPhysicalDeviceFormatProperties(physical, selected.format, &destSupport);
    if (!(sourceSupport.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
        !(destSupport.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT))
        return RebuildResult::Unsupported;
    count = 0;
    if (!Check(vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, nullptr)))
        return RebuildResult::Failed;
    std::vector<VkPresentModeKHR> modes(count);
    if (!Check(vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, modes.data())))
        return RebuildResult::Failed;
    const auto mode =
        d.present == PresentMode::VSync ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_IMMEDIATE_KHR;
    if (std::find(modes.begin(), modes.end(), mode) == modes.end())
        return RebuildResult::Unsupported;
    if (!Check(vkDeviceWaitIdle(native)))
        return lost ? RebuildResult::ReplacementRequired : RebuildResult::Failed;
    HistoryDesc output;
    output.width = d.width;
    output.height = d.height;
    if (!EnsureModelTarget(output))
        return RebuildResult::Failed;
    VkSwapchainCreateInfoKHR create{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    create.surface = surface;
    create.minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount)
        create.minImageCount = std::min(create.minImageCount, caps.maxImageCount);
    create.imageFormat = selected.format;
    create.imageColorSpace = selected.colorSpace;
    create.imageExtent = {d.width, d.height};
    create.imageArrayLayers = 1;
    create.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    create.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    const bool canRead = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    if (canRead)
        create.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    create.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    create.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & create.compositeAlpha)) {
        const auto flags = unsigned(caps.supportedCompositeAlpha);
        create.compositeAlpha = static_cast<VkCompositeAlphaFlagBitsKHR>(flags & (~flags + 1));
    }
    create.presentMode = mode;
    create.clipped = VK_TRUE;
    create.oldSwapchain = chain;
    VkSwapchainKHR next = VK_NULL_HANDLE;
    if (!Check(vkCreateSwapchainKHR(native, &create, nullptr, &next)))
        return RebuildResult::Failed;
    // Once creation succeeds, oldSwapchain is retired even if later setup fails.
    ReleaseSurface();
    chain = next;
    surfaceHealth = SurfaceHealth::Resettable;
    ++epoch;
    passes.InvalidateContents();
    legacyInitialized = false;
    count = 0;
    if (!Check(vkGetSwapchainImagesKHR(native, chain, &count, nullptr)))
        return RebuildResult::Failed;
    std::vector<VkImage> images(count);
    if (!Check(vkGetSwapchainImagesKHR(native, chain, &count, images.data())))
        return RebuildResult::Failed;
    swapImages.resize(count);
    readyToPresent.resize(count, VK_NULL_HANDLE);
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (unsigned i = 0; i < count; ++i) {
        swapImages[i].image = images[i];
        swapImages[i].format = selected.format;
        swapImages[i].texture = {d.width, d.height, TextureFormat::Rgba8};
        if (!Check(vkCreateSemaphore(native, &semaphore, nullptr, &readyToPresent[i])))
            return RebuildResult::Failed;
    }
    presentation = d;
    surfaceTransform = caps.currentTransform;
    ++stats.swapchainRebuilds;
    presentationOutput = true;
    surfaceHealth = SurfaceHealth::Ready;
    swapchainReadback = canRead;
    return RebuildResult::Success;
}
bool VulkanDevice::Present() {
    if (!Live() || inFrame || !chain || !presentable || !acquiredImage ||
        Health() == SurfaceHealth::Suspended || Health() == SurfaceHealth::Removed)
        return false;
    VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    info.swapchainCount = 1;
    info.pSwapchains = &chain;
    info.pImageIndices = &activeImage;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &readyToPresent[activeImage];
    const auto start = profiling ? ProfileClock::now() : ProfileClock::time_point{};
    const auto result = loseAtPresent ? VK_ERROR_SURFACE_LOST_KHR : vkQueuePresentKHR(queue, &info);
    loseAtPresent = false;
    if (profiling)
        stats.presentNanoseconds += Nanoseconds(start);
    presentable = acquiredImage = false;
    if (result == VK_ERROR_OUT_OF_DATE_KHR)
        surfaceHealth = SurfaceHealth::Resettable;
    else if (result == VK_SUBOPTIMAL_KHR)
        surfaceHealth = SuboptimalHealth();
    else if (result == VK_SUCCESS) {
        if (surfaceHealth != SurfaceHealth::Resettable)
            surfaceHealth = SurfaceHealth::Ready;
    } else {
        Check(result);
        surfaceHealth = lost || result == VK_ERROR_SURFACE_LOST_KHR ? SurfaceHealth::Removed
                                                                    : SurfaceHealth::Unknown;
    }
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)
        ++stats.presentations;
    return result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR;
}
class VulkanSwapchain final : public Swapchain {
    VulkanDevice& device;

public:
    explicit VulkanSwapchain(VulkanDevice& native) : device(native) {}
    ~VulkanSwapchain() override { Retire(); }
    SwapchainDesc Description() const override { return device.presentation; }
    SwapchainSupport Query(const SwapchainDesc& d) const override {
        SwapchainSupport s;
        if (device.retired || device.lost || device.Health() == SurfaceHealth::Removed ||
            !device.ValidSurface(d))
            return s;
        VkSurfaceCapabilitiesKHR caps{};
        if (device.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device.physical, device.surface,
                                                             &caps) != VK_SUCCESS ||
            !(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
            !(caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ||
            d.width < caps.minImageExtent.width || d.width > caps.maxImageExtent.width ||
            d.height < caps.minImageExtent.height || d.height > caps.maxImageExtent.height)
            return s;
        unsigned count = 0;
        if (device.vkGetPhysicalDeviceSurfacePresentModesKHR(device.physical, device.surface,
                                                             &count, nullptr) != VK_SUCCESS)
            return s;
        std::vector<VkPresentModeKHR> modes(count);
        if (device.vkGetPhysicalDeviceSurfacePresentModesKHR(device.physical, device.surface,
                                                             &count, modes.data()) != VK_SUCCESS)
            return s;
        const auto mode = d.present == PresentMode::VSync ? VK_PRESENT_MODE_FIFO_KHR
                                                          : VK_PRESENT_MODE_IMMEDIATE_KHR;
        if (std::find(modes.begin(), modes.end(), mode) == modes.end())
            return s;
        s.supported = s.resize = s.reset = s.controllerOwnsReset = true;
        s.qualityLevels = 1;
        return s;
    }
    SurfaceHealth Health() const override { return device.Health(); }
    std::int64_t LastNativeError() const override { return device.stats.lastError; }
    RebuildResult Rebuild(const SwapchainDesc& d, RebuildReason reason) override {
        return reason == RebuildReason::DeviceReplacement ? RebuildResult::ReplacementRequired
                                                          : device.RebuildSurface(d);
    }
    bool WaitIdle() override {
        if (device.retired || device.lost)
            return true;
        if (device.inFrame || !device.native || !device.vkDeviceWaitIdle)
            return false;
        return device.Check(device.vkDeviceWaitIdle(device.native));
    }
    bool Retire() override {
        if (device.retired)
            return true;
        if (!WaitIdle())
            return false;
        device.ReleaseSurface();
        device.retired = device.pending = true;
        ++device.epoch;
        device.passes.InvalidateContents();
        return true;
    }
};

VKAPI_ATTR VkBool32 VKAPI_CALL Validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                          VkDebugUtilsMessageTypeFlagsEXT,
                                          const VkDebugUtilsMessengerCallbackDataEXT* data,
                                          void* context) {
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        ++static_cast<VulkanDevice*>(context)->validationErrors;
        std::fprintf(stderr, "Vulkan validation: %s\n", data->pMessage);
    }
    return VK_FALSE;
}
bool VulkanDevice::Initialize(unsigned w, unsigned h, VulkanDriver driver, VulkanOptions options,
                              const SwapchainDesc* window) {
    reason = "invalid_options";
    surfaceSource = options.surface;
    profiling = options.profiling;
    if (!w || !h || w > 4096 || h > 4096 || (window && !ValidSurface(*window)) ||
        (driver != VulkanDriver::Hardware && driver != VulkanDriver::Software))
        return false;
    if (options.model.compatibility != ModelCompatibility::Default ||
        options.model.diagnosticAlpha12 || options.model.diagnosticTextureFma ||
        options.model.diagnosticSpecularFma) {
        reason = "model_policy_not_supported";
        return false;
    }
    reason = "vulkan_loader_unavailable";
#ifdef _WIN32
    library =
        options.loaderPath.empty()
            ? LoadLibraryW(L"vulkan-1.dll")
            : LoadLibraryExW(std::filesystem::u8path(options.loaderPath).c_str(), nullptr,
                             LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (library)
        vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
            GetProcAddress(static_cast<HMODULE>(library), "vkGetInstanceProcAddr"));
#else
    if (!options.loaderPath.empty()) {
        library = dlopen(options.loaderPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    } else {
#ifdef __APPLE__
        const char* candidates[] = {"@executable_path/../Frameworks/libMoltenVK.dylib",
                                    "@executable_path/libvulkan.1.dylib", "libvulkan.1.dylib",
                                    "libMoltenVK.dylib"};
#else
#ifdef __ANDROID__
        const char* candidates[] = {"libvulkan.so"};
#else
        const char* candidates[] = {"libvulkan.so.1"};
#endif
#endif
        for (const auto* path : candidates) {
            library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
            if (library)
                break;
        }
    }
    if (library)
        vkGetInstanceProcAddr =
            reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
#endif
    if (!vkGetInstanceProcAddr)
        return false;
    vkCreateInstance =
        reinterpret_cast<PFN_vkCreateInstance>(vkGetInstanceProcAddr(nullptr, "vkCreateInstance"));
    vkEnumerateInstanceLayerProperties = reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(
        vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceLayerProperties"));
    vkEnumerateInstanceExtensionProperties =
        reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
            vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceExtensionProperties"));
    if (!vkCreateInstance || !vkEnumerateInstanceLayerProperties ||
        !vkEnumerateInstanceExtensionProperties)
        return false;
    const char* layer = "VK_LAYER_KHRONOS_validation";
    const char* extensions[] = {VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
                                VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME};
    if (options.validation) {
        reason = "validation_layer_unavailable";
        unsigned count = 0;
        if (!Check(vkEnumerateInstanceLayerProperties(&count, nullptr)))
            return false;
        std::vector<VkLayerProperties> layers(count);
        if (!Check(vkEnumerateInstanceLayerProperties(&count, layers.data())) ||
            std::none_of(layers.begin(), layers.end(),
                         [&](const auto& p) { return std::strcmp(p.layerName, layer) == 0; }))
            return false;
        std::vector<VkExtensionProperties> supported;
        for (const char* provider : {static_cast<const char*>(nullptr), layer}) {
            count = 0;
            if (!Check(vkEnumerateInstanceExtensionProperties(provider, &count, nullptr)))
                return false;
            std::vector<VkExtensionProperties> part(count);
            if (!Check(vkEnumerateInstanceExtensionProperties(provider, &count, part.data())))
                return false;
            supported.insert(supported.end(), part.begin(), part.end());
        }
        reason = "validation_extensions_unavailable";
        for (const auto* name : extensions)
            if (std::none_of(supported.begin(), supported.end(), [&](const auto& p) {
                    return std::strcmp(p.extensionName, name) == 0;
                }))
                return false;
    }
    VkDebugUtilsMessengerCreateInfoEXT debug{
        VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                        VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    debug.pfnUserCallback = Validation;
    debug.pUserData = this;
    const VkValidationFeatureEnableEXT sync =
        VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    VkValidationFeaturesEXT validation{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
    validation.enabledValidationFeatureCount = 1;
    validation.pEnabledValidationFeatures = &sync;
    validation.pNext = &debug;
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "MikuDanceStudio offscreen RHI";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &app;
    unsigned extensionCount = 0;
    if (!Check(vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr)))
        return false;
    std::vector<VkExtensionProperties> instanceExtensions(extensionCount);
    if (!Check(vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount,
                                                      instanceExtensions.data())))
        return false;
    const auto supportsExtension = [&](const char* name) {
        return std::any_of(instanceExtensions.begin(), instanceExtensions.end(),
                           [&](const auto& p) { return std::strcmp(p.extensionName, name) == 0; });
    };
    std::vector<const char*> enabledExtensions;
    if (supportsExtension(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
        enabledExtensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
        create.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    }
    if (window && surfaceSource) {
        for (const auto& name : surfaceSource->instanceExtensions)
            enabledExtensions.push_back(name.c_str());
    }
#ifdef _WIN32
    else if (window) {
        enabledExtensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        enabledExtensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
    }
#else
    else if (window) {
        reason = "window_system_not_supported";
        return false;
    }
#endif
    for (const char* name : enabledExtensions) {
        if (!supportsExtension(name)) {
            reason = std::string("missing_instance_extension:") + name;
            return false;
        }
    }
    if (options.validation) {
        create.enabledLayerCount = 1;
        create.ppEnabledLayerNames = &layer;
        enabledExtensions.insert(enabledExtensions.end(), std::begin(extensions),
                                 std::end(extensions));
        create.pNext = &validation;
    }
    reason = "surface_instance_extension_unavailable";
    std::sort(enabledExtensions.begin(), enabledExtensions.end(),
              [](const char* a, const char* b) { return std::strcmp(a, b) < 0; });
    enabledExtensions.erase(
        std::unique(enabledExtensions.begin(), enabledExtensions.end(),
                    [](const char* a, const char* b) { return std::strcmp(a, b) == 0; }),
        enabledExtensions.end());
    create.enabledExtensionCount = unsigned(enabledExtensions.size());
    create.ppEnabledExtensionNames = enabledExtensions.data();
    reason = "instance_creation_failed";
    if (!Check(vkCreateInstance(&create, nullptr, &instance)))
        return false;
#define LOAD_INSTANCE(name)                                                                        \
    vk##name = reinterpret_cast<PFN_vk##name>(vkGetInstanceProcAddr(instance, "vk" #name));        \
    if (!vk##name) {                                                                               \
        reason = "instance_entrypoint_unavailable";                                                \
        return false;                                                                              \
    }
    INSTANCE_FUNCTIONS(LOAD_INSTANCE)
    if (window) {
        LOAD_INSTANCE(DestroySurfaceKHR);
        LOAD_INSTANCE(GetPhysicalDeviceSurfaceSupportKHR);
        LOAD_INSTANCE(GetPhysicalDeviceSurfaceCapabilitiesKHR);
        LOAD_INSTANCE(GetPhysicalDeviceSurfaceFormatsKHR);
        LOAD_INSTANCE(GetPhysicalDeviceSurfacePresentModesKHR);
        if (surfaceSource) {
            std::uint64_t bits = 0;
            const VulkanProcLookup lookup = [&](const char* name) {
                return reinterpret_cast<void*>(vkGetInstanceProcAddr(instance, name));
            };
            if (!Check(VkResult(surfaceSource->create(reinterpret_cast<std::uintptr_t>(instance),
                                                      lookup, bits))) ||
                !bits) {
                reason = "surface_creation_failed";
                return false;
            }
            static_assert(sizeof surface <= sizeof bits);
            std::memcpy(&surface, &bits, sizeof surface);
        }
#ifdef _WIN32
        else {
            LOAD_INSTANCE(CreateWin32SurfaceKHR);
            VkWin32SurfaceCreateInfoKHR si{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
            si.hwnd = reinterpret_cast<HWND>(window->window.handle);
            si.hinstance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(si.hwnd, GWLP_HINSTANCE));
            if (!Check(vkCreateWin32SurfaceKHR(instance, &si, nullptr, &surface))) {
                reason = "surface_creation_failed";
                return false;
            }
        }
#endif
    }
#undef LOAD_INSTANCE
    if (options.validation) {
        vkCreateDebugUtilsMessengerEXT = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        vkDestroyDebugUtilsMessengerEXT = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (!vkCreateDebugUtilsMessengerEXT || !vkDestroyDebugUtilsMessengerEXT ||
            !Check(vkCreateDebugUtilsMessengerEXT(instance, &debug, nullptr, &messenger)))
            return false;
    }
    unsigned count = 0;
    reason = "physical_device_unavailable";
    if (!Check(vkEnumeratePhysicalDevices(instance, &count, nullptr)) || !count)
        return false;
    std::vector<VkPhysicalDevice> candidates(count);
    if (!Check(vkEnumeratePhysicalDevices(instance, &count, candidates.data())))
        return false;
    unsigned best = 0;
    std::ostringstream candidatesRejected;
    for (auto candidate : candidates) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(candidate, &p);
        const bool cpu = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
        candidatesRejected << '[' << p.deviceName << " Vulkan "
                           << VK_API_VERSION_MAJOR(p.apiVersion) << '.'
                           << VK_API_VERSION_MINOR(p.apiVersion) << " type=" << p.deviceType;
        if (cpu != (driver == VulkanDriver::Software) || p.apiVersion < VK_API_VERSION_1_3) {
            candidatesRejected << " driver-or-api-mismatch] ";
            continue;
        }
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceLineRasterizationFeaturesEXT lines{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_FEATURES_EXT};
        f13.pNext = &lines;
        VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        f12.pNext = &f13;
        VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f.pNext = &f12;
        vkGetPhysicalDeviceFeatures2(candidate, &f);
        VkPhysicalDeviceFloatControlsProperties floats{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &floats;
        vkGetPhysicalDeviceProperties2(candidate, &p2);
        if (!f13.dynamicRendering || !f13.synchronization2 || !f13.shaderDemoteToHelperInvocation ||
            !floats.shaderSignedZeroInfNanPreserveFloat32 || !f12.timelineSemaphore ||
            !f.features.samplerAnisotropy) {
            candidatesRejected << " dynamicRendering=" << f13.dynamicRendering
                               << " synchronization2=" << f13.synchronization2
                               << " demote=" << f13.shaderDemoteToHelperInvocation
                               << " float32Preserve="
                               << floats.shaderSignedZeroInfNanPreserveFloat32
                               << " timeline=" << f12.timelineSemaphore
                               << " anisotropy=" << f.features.samplerAnisotropy << "] ";
            continue;
        }
        candidatesRejected << " graphics/present queue required] ";
        unsigned families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, nullptr);
        std::vector<VkQueueFamilyProperties> queues(families);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, queues.data());
        for (unsigned i = 0; i < families; ++i)
            if (queues[i].queueCount && (queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
                if (surface) {
                    VkBool32 supported = VK_FALSE;
                    if (!Check(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface,
                                                                    &supported)) ||
                        !supported)
                        continue;
                }
                unsigned score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                                 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                                                                                          : 1;
                if (score > best) {
                    best = score;
                    physical = candidate;
                    properties = p;
                    bresenhamSupported = lines.bresenhamLines;
                    wireframeSupported = f.features.fillModeNonSolid && bresenhamSupported;
                    family = i;
                    timestampBits = queues[i].timestampValidBits;
                }
                break;
            }
    }
    reason = driver == VulkanDriver::Software ? "software_device_unavailable"
                                              : "vulkan_1_3_features_unavailable";
    if (!physical) {
        reason += ": " + candidatesRejected.str();
        return false;
    }
    // D24S8 is optional (notably on Apple GPUs). Negotiate only the portable
    // attachment contract; exact Depth24Stencil8 queries still use D24S8.
    for (auto format : {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT}) {
        VkFormatProperties support{};
        vkGetPhysicalDeviceFormatProperties(physical, format, &support);
        if (support.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            attachmentDepthFormat = format;
            break;
        }
    }
    if (attachmentDepthFormat == VK_FORMAT_UNDEFINED) {
        reason = "depth_stencil_attachment_unavailable";
        return false;
    }
    vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties);
    unsigned familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> familyProperties(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, familyProperties.data());
    unsigned graphicsQueueCount = 1;
    unsigned computeQueueIndex = 0;
    computeFamily = family;
    if (family < familyProperties.size() &&
        (familyProperties[family].queueFlags & VK_QUEUE_COMPUTE_BIT) &&
        familyProperties[family].queueCount >= 2) {
        graphicsQueueCount = 2;
        computeQueueIndex = 1;
    } else {
        for (unsigned i = 0; i < familyCount; ++i) {
            if (i == family || !(familyProperties[i].queueFlags & VK_QUEUE_COMPUTE_BIT) ||
                !familyProperties[i].queueCount)
                continue;
            computeFamily = i;
            computeQueueIndex = 0;
            break;
        }
    }
    queueFamilyIndices[0] = family;
    queueFamilyIndices[1] = computeFamily;
    queueFamilyIndexCount = computeFamily != family ? 2 : 1;
    float priorities[2] = {1, 1};
    VkDeviceQueueCreateInfo queueInfos[2]{};
    queueInfos[0].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfos[0].queueFamilyIndex = family;
    queueInfos[0].queueCount = graphicsQueueCount;
    queueInfos[0].pQueuePriorities = priorities;
    unsigned queueInfoCount = 1;
    if (computeFamily != family) {
        queueInfos[1].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueInfos[1].queueFamilyIndex = computeFamily;
        queueInfos[1].queueCount = 1;
        queueInfos[1].pQueuePriorities = priorities;
        queueInfoCount = 2;
    }
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.dynamicRendering = f13.synchronization2 = f13.shaderDemoteToHelperInvocation = VK_TRUE;
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    f12.timelineSemaphore = VK_TRUE;
    f12.pNext = &f13;
    VkPhysicalDeviceFeatures features{};
    features.samplerAnisotropy = VK_TRUE;
    features.fillModeNonSolid = wireframeSupported;
    VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device.pNext = &f12;
    device.queueCreateInfoCount = queueInfoCount;
    device.pQueueCreateInfos = queueInfos;
    device.pEnabledFeatures = &features;
    unsigned deviceExtensionCount = 0;
    if (!Check(vkEnumerateDeviceExtensionProperties(physical, nullptr, &deviceExtensionCount,
                                                    nullptr)))
        return false;
    std::vector<VkExtensionProperties> deviceExtensions(deviceExtensionCount);
    if (!Check(vkEnumerateDeviceExtensionProperties(physical, nullptr, &deviceExtensionCount,
                                                    deviceExtensions.data())))
        return false;
    std::vector<const char*> enabledDeviceExtensions;
    if (window)
        enabledDeviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    for (const auto& e : deviceExtensions)
        if (std::strcmp(e.extensionName, "VK_KHR_portability_subset") == 0)
            enabledDeviceExtensions.push_back("VK_KHR_portability_subset");
    const auto hasExtension = [&](const char* name) {
        return std::find_if(deviceExtensions.begin(), deviceExtensions.end(), [&](const auto& e) {
                   return std::strcmp(e.extensionName, name) == 0;
               }) != deviceExtensions.end();
    };
    bresenhamSupported &= hasExtension(VK_EXT_LINE_RASTERIZATION_EXTENSION_NAME);
    wireframeSupported &= bresenhamSupported;
    void** nextFeatureChain = &f13.pNext;
    VkPhysicalDeviceLineRasterizationFeaturesEXT lines{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_FEATURES_EXT};
    if (bresenhamSupported) {
        enabledDeviceExtensions.push_back(VK_EXT_LINE_RASTERIZATION_EXTENSION_NAME);
        lines.bresenhamLines = VK_TRUE;
        *nextFeatureChain = &lines;
        nextFeatureChain = &lines.pNext;
    }

    // Probe optional Vulkan Ray Query (VK_KHR_acceleration_structure + VK_KHR_ray_query).
    // Automatically enabled on Mesa Lavapipe (software RT) and RT-capable hardware GPUs.
    VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeatures{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    VkPhysicalDeviceRayQueryFeaturesKHR rqFeatures{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    if (hasExtension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
        hasExtension(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) &&
        hasExtension(VK_KHR_RAY_QUERY_EXTENSION_NAME)) {
        VkPhysicalDeviceVulkan12Features probe12{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceAccelerationStructureFeaturesKHR probeAs{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
        VkPhysicalDeviceRayQueryFeaturesKHR probeRq{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
        probe12.pNext = &probeAs;
        probeAs.pNext = &probeRq;
        VkPhysicalDeviceFeatures2 probe2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        probe2.pNext = &probe12;
        vkGetPhysicalDeviceFeatures2(physical, &probe2);
        if (probe12.bufferDeviceAddress && probeAs.accelerationStructure && probeRq.rayQuery) {
            VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
            VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            props2.pNext = &asProps;
            vkGetPhysicalDeviceProperties2(physical, &props2);
            asScratchAlignment =
                (std::max)(std::uint32_t(16), asProps.minAccelerationStructureScratchOffsetAlignment);
            f12.bufferDeviceAddress = VK_TRUE;
            asFeatures.accelerationStructure = VK_TRUE;
            rqFeatures.rayQuery = VK_TRUE;
            *nextFeatureChain = &asFeatures;
            asFeatures.pNext = &rqFeatures;
            nextFeatureChain = &rqFeatures.pNext;
            enabledDeviceExtensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
            enabledDeviceExtensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
            enabledDeviceExtensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
            rayQuerySupported = true;
        }
    }
    features.fillModeNonSolid = wireframeSupported;
    device.enabledExtensionCount = unsigned(enabledDeviceExtensions.size());
    device.ppEnabledExtensionNames = enabledDeviceExtensions.data();
    reason = "device_creation_failed";
    if (!Check(vkCreateDevice(physical, &device, nullptr, &native)))
        return false;
#define LOAD_DEVICE(name)                                                                          \
    vk##name = reinterpret_cast<PFN_vk##name>(vkGetDeviceProcAddr(native, "vk" #name));            \
    if (!vk##name) {                                                                               \
        reason = "device_entrypoint_unavailable";                                                  \
        return false;                                                                              \
    }
    DEVICE_FUNCTIONS(LOAD_DEVICE)
    if (window) {
        LOAD_DEVICE(CreateSwapchainKHR);
        LOAD_DEVICE(DestroySwapchainKHR);
        LOAD_DEVICE(GetSwapchainImagesKHR);
        LOAD_DEVICE(AcquireNextImageKHR);
        LOAD_DEVICE(QueuePresentKHR);
    }
    if (rayQuerySupported) {
        vkGetBufferDeviceAddress = reinterpret_cast<PFN_vkGetBufferDeviceAddress>(
            vkGetDeviceProcAddr(native, "vkGetBufferDeviceAddress"));
        vkGetAccelerationStructureBuildSizesKHR =
            reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(
                vkGetDeviceProcAddr(native, "vkGetAccelerationStructureBuildSizesKHR"));
        vkCreateAccelerationStructureKHR =
            reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(
                vkGetDeviceProcAddr(native, "vkCreateAccelerationStructureKHR"));
        vkDestroyAccelerationStructureKHR =
            reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(
                vkGetDeviceProcAddr(native, "vkDestroyAccelerationStructureKHR"));
        vkCmdBuildAccelerationStructuresKHR =
            reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(
                vkGetDeviceProcAddr(native, "vkCmdBuildAccelerationStructuresKHR"));
        vkGetAccelerationStructureDeviceAddressKHR =
            reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(
                vkGetDeviceProcAddr(native, "vkGetAccelerationStructureDeviceAddressKHR"));
        if (!vkGetBufferDeviceAddress || !vkGetAccelerationStructureBuildSizesKHR ||
            !vkCreateAccelerationStructureKHR || !vkDestroyAccelerationStructureKHR ||
            !vkCmdBuildAccelerationStructuresKHR || !vkGetAccelerationStructureDeviceAddressKHR)
            rayQuerySupported = false;
    }
#undef LOAD_DEVICE
    vkGetDeviceQueue(native, family, 0, &queue);
    if (computeFamily != family || graphicsQueueCount >= 2) {
        vkGetDeviceQueue(native, computeFamily, computeQueueIndex, &computeQueue);
        asyncComputeSupported = computeQueue != VK_NULL_HANDLE;
    }
    reason = "timeline_creation_failed";
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    sem.pNext = &type;
    if (!Check(vkCreateSemaphore(native, &sem, nullptr, &timeline)))
        return false;
    if (asyncComputeSupported) {
        VkSemaphoreTypeCreateInfo computeType{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        computeType.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo computeSem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        computeSem.pNext = &computeType;
        if (!Check(vkCreateSemaphore(native, &computeSem, nullptr, &computeTimeline))) {
            asyncComputeSupported = false;
        }
    }
    reason = "descriptor_layout_creation_failed";
    VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {4, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 3, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {7, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {8, VK_DESCRIPTOR_TYPE_SAMPLER, 3, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {11, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = unsigned(std::size(bindings));
    dl.pBindings = bindings;
    if (!Check(vkCreateDescriptorSetLayout(native, &dl, nullptr, &descriptorLayout)))
        return false;
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &descriptorLayout;
    if (!Check(vkCreatePipelineLayout(native, &pl, nullptr, &pipelineLayout)))
        return false;
    auto commands = [&](VkCommandPool& pool, VkCommandBuffer& cmd) {
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        ci.queueFamilyIndex = family;
        ci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        if (!Check(vkCreateCommandPool(native, &ci, nullptr, &pool)))
            return false;
        VkCommandBufferAllocateInfo a{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        a.commandPool = pool;
        a.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        a.commandBufferCount = 1;
        return Check(vkAllocateCommandBuffers(native, &a, &cmd));
    };
    reason = "frame_resources_failed";
    stats.gpuTimingSupported = profiling && timestampBits && properties.limits.timestampPeriod > 0;
    if (!commands(transferPool, transfer))
        return false;
    if (asyncComputeSupported) {
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        ci.queueFamilyIndex = computeFamily;
        ci.flags =
            VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        if (!Check(vkCreateCommandPool(native, &ci, nullptr, &asyncPool))) {
            asyncComputeSupported = false;
        } else {
            VkCommandBufferAllocateInfo a{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            a.commandPool = asyncPool;
            a.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            a.commandBufferCount = 1;
            VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            if (!Check(vkAllocateCommandBuffers(native, &a, &asyncCommand)) ||
                !Check(vkCreateFence(native, &fence, nullptr, &asyncFence))) {
                vkDestroyCommandPool(native, asyncPool, nullptr);
                asyncPool = VK_NULL_HANDLE;
                asyncCommand = VK_NULL_HANDLE;
                asyncComputeSupported = false;
            }
        }
    }
    for (auto& frame : frames) {
        if (stats.gpuTimingSupported) {
            VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            info.queryCount = 2;
            if (!Check(vkCreateQueryPool(native, &info, nullptr, &frame.timing)))
                return false;
        }
        if (!commands(frame.pool, frame.commands) ||
            !AllocateBuffer(frame.uniformCapacity, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                            frame.uniforms))
            return false;
        if (window) {
            VkSemaphoreCreateInfo binary{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            if (!Check(vkCreateSemaphore(native, &binary, nullptr, &frame.acquired)))
                return false;
        }
        if (!AllocateDrawDescriptors(frame.drawCapacity, frame.descriptors))
            return false;
    }
    reason = "builtin_shader_modules_failed";
    auto module = [&](const auto& words, VkShaderModule& out) {
        VkShaderModuleCreateInfo m{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        m.codeSize = sizeof(words);
        m.pCode = words;
        return Check(vkCreateShaderModule(native, &m, nullptr, &out));
    };
    if (!module(spirv::model_uv_vertex, modelUvVs) ||
        !module(spirv::shadow_uv_vertex, shadowUvVs) || !module(spirv::model_vertex, modelVs) ||
        !module(spirv::color_vertex, colorVs) || !module(spirv::model_pixel, modelPs) ||
        !module(spirv::shadow_vertex, shadowVs) || !module(spirv::outline_vertex, outlineVs) ||
        !module(spirv::shadow_pixel, shadowPs) ||
        !module(spirv::shadow_depth_pixel, shadowDepthPs) || !module(spirv::post_vertex, postVs) ||
        !module(spirv::post_pixel, postPs))
        return false;
    reason = "fallback_texture_failed";
    white.texture = {1, 1, TextureFormat::Rgba8};
    if (!AllocateImage(1, 1, VK_FORMAT_R8G8B8A8_UNORM, 1,
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, white) ||
        !UploadImage(white, ModelTextureData{{RgbaImage{1, 1, {255, 255, 255, 255}}}}))
        return false;
    HistoryDesc target;
    target.width = w;
    target.height = h;
    reason = "legacy_targets_failed";
    if (!EnsureModelTarget(target))
        return false;
    if (window && RebuildSurface(*window) != RebuildResult::Success) {
        reason = "swapchain_creation_failed";
        return false;
    }
    reason.clear();
    return true;
}

bool VulkanDevice::MakePipeline(const ModelPipeline& p, VkPipeline& out,
                                const ShaderProgram* generic, const GenericProgram* binary) {
    auto* color = ActiveColor();
    auto* depth = ActiveDepth();
    std::vector<VkFormat> colorFormats;
    if (passes.Active()) {
        for (auto f : passes.ColorFormats())
            colorFormats.push_back(Format(f));
    } else if (color)
        colorFormats.push_back(color->format);
    const auto cf = color ? color->format : VK_FORMAT_UNDEFINED,
               df = depth ? depth->format : VK_FORMAT_UNDEFINED;
    const auto samples = passes.Samples();
    std::ostringstream key;
    key << "samples=" << samples << ':';
    for (auto value : {unsigned(cf),
                       unsigned(df),
                       unsigned(p.vertexLayout),
                       unsigned(p.topology),
                       unsigned(p.shadow.mode),
                       unsigned(p.postProcess.mode),
                       unsigned(p.raster.cull),
                       unsigned(p.raster.wireframe),
                       unsigned(p.raster.depthTest),
                       unsigned(p.raster.depthWrite),
                       unsigned(p.raster.depthCompare),
                       unsigned(p.raster.alphaBlend),
                       unsigned(p.raster.sourceBlend),
                       unsigned(p.raster.destinationBlend),
                       unsigned(p.separateAlpha),
                       unsigned(p.sourceAlpha),
                       unsigned(p.destinationAlpha),
                       unsigned(p.colorOperation),
                       unsigned(p.alphaOperation),
                       unsigned(p.stencil),
                       unsigned(p.stencilReadMask),
                       unsigned(p.stencilWriteMask),
                       unsigned(p.stencilCompare),
                       unsigned(p.stencilFail),
                       unsigned(p.stencilDepthFail),
                       unsigned(p.stencilPass),
                       unsigned(p.colorWriteMask)})
        key << value << ',';
    for (auto format : colorFormats)
        key << ":rt" << unsigned(format);
    if (generic)
        key.write(generic->key.data(), generic->key.size());
    auto found = pipelines.find(key.str());
    if (found != pipelines.end()) {
        out = found->second;
        return true;
    }
    const bool extraUv = AdditionalVertexUvs(p.vertexLayout) != 0,
               builtin = p.shadow.mode != BuiltinShadowMode::None,
               outline = p.shadow.mode == BuiltinShadowMode::Outline;
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[0].module = builtin ? (outline   ? outlineVs
                                  : extraUv ? shadowUvVs
                                            : shadowVs)
                               : (p.vertexLayout == VertexLayout::PositionColor ? colorVs
                                  : extraUv                                     ? modelUvVs
                                                                                : modelVs);
    stages[0].pName = builtin ? (outline   ? "shadow_outline_vs"
                                 : extraUv ? "shadow_uv_vs"
                                           : "shadow_vs")
                              : "main";
    const bool depthOnly = p.shadow.mode == BuiltinShadowMode::Depth && !color;
    stages[1].module = builtin ? (depthOnly ? shadowDepthPs : shadowPs) : modelPs;
    stages[1].pName = builtin ? (depthOnly ? "shadow_depth_ps" : "shadow_ps") : "main";
    if (p.postProcess.mode != PostProcessMode::None) {
        stages[0].module = postVs;
        stages[0].pName = "post_vs";
        stages[1].module = postPs;
        stages[1].pName = "post_ps";
    }
    if (generic) {
        stages[0].module = binary->vertex;
        stages[0].pName = generic->description.vertex.entry.c_str();
        stages[1].module = binary->pixel;
        stages[1].pName = generic->description.pixel.entry.c_str();
    }
    VkVertexInputBindingDescription binding{0, ModelVertexStride(p.vertexLayout),
                                            VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attrs[] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
                                                 {1, 0,
                                                  p.vertexLayout == VertexLayout::PositionColor
                                                      ? VK_FORMAT_R8G8B8A8_UNORM
                                                      : VK_FORMAT_R32G32B32_SFLOAT,
                                                  12},
                                                 {2, 0, VK_FORMAT_R32G32_SFLOAT, 24},
                                                 {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 32}};
    VkPipelineVertexInputStateCreateInfo vi{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &binding;
    vi.vertexAttributeDescriptionCount = p.vertexLayout == VertexLayout::PositionColor ? 2
                                         : extraUv                                     ? 4
                                                                                       : 3;
    vi.pVertexAttributeDescriptions = attrs;
    if (p.postProcess.mode != PostProcessMode::None) {
        attrs[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, 24};
        vi.vertexAttributeDescriptionCount = 2;
    }
    std::vector<VkVertexInputAttributeDescription> genericInputs;
    if (generic) {
        for (const auto& i : generic->description.inputs) {
            const auto format =
                i.format == ShaderVertexFormat::Float2   ? VK_FORMAT_R32G32_SFLOAT
                : i.format == ShaderVertexFormat::Float3 ? VK_FORMAT_R32G32B32_SFLOAT
                : i.format == ShaderVertexFormat::Float4 ? VK_FORMAT_R32G32B32A32_SFLOAT
                                                         : VK_FORMAT_R8G8B8A8_UNORM;
            genericInputs.push_back({i.location, 0, format, i.offset});
        }
        vi.vertexAttributeDescriptionCount = unsigned(genericInputs.size());
        vi.pVertexAttributeDescriptions = genericInputs.data();
    }
    VkPipelineInputAssemblyStateCreateInfo ia{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = p.topology == PrimitiveTopology::LineList ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
                                                            : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = p.raster.wireframe ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    VkPipelineRasterizationLineStateCreateInfoEXT lines{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_LINE_STATE_CREATE_INFO_EXT};
    if (bresenhamSupported && (p.raster.wireframe || p.topology == PrimitiveTopology::LineList)) {
        lines.lineRasterizationMode = VK_LINE_RASTERIZATION_MODE_BRESENHAM_EXT;
        rs.pNext = &lines;
    }
    rs.lineWidth = 1;
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rs.cullMode = p.raster.cull == BatchCull::None               ? VK_CULL_MODE_NONE
                  : p.raster.cull == BatchCull::CounterClockwise ? VK_CULL_MODE_BACK_BIT
                                                                 : VK_CULL_MODE_FRONT_BIT;
    VkPipelineMultisampleStateCreateInfo ms{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = static_cast<VkSampleCountFlagBits>(samples);
    VkPipelineDepthStencilStateCreateInfo ds{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = p.raster.depthTest;
    ds.depthWriteEnable = p.raster.depthWrite;
    ds.depthCompareOp = static_cast<VkCompareOp>(p.raster.depthCompare);
    ds.stencilTestEnable = p.stencil;
    ds.front = {static_cast<VkStencilOp>(unsigned(p.stencilFail) - 1),
                static_cast<VkStencilOp>(unsigned(p.stencilPass) - 1),
                static_cast<VkStencilOp>(unsigned(p.stencilDepthFail) - 1),
                static_cast<VkCompareOp>(p.stencilCompare),
                p.stencilReadMask,
                p.stencilWriteMask,
                0};
    ds.back = ds.front;
    VkPipelineColorBlendAttachmentState ba{};
    ba.blendEnable = p.raster.alphaBlend;
    ba.srcColorBlendFactor = Blend(p.raster.sourceBlend);
    ba.dstColorBlendFactor = Blend(p.raster.destinationBlend);
    ba.srcAlphaBlendFactor = Blend(p.separateAlpha ? p.sourceAlpha : p.raster.sourceBlend);
    ba.dstAlphaBlendFactor =
        Blend(p.separateAlpha ? p.destinationAlpha : p.raster.destinationBlend);
    ba.colorBlendOp = static_cast<VkBlendOp>(unsigned(p.colorOperation) - 1);
    ba.alphaBlendOp =
        static_cast<VkBlendOp>(unsigned(p.separateAlpha ? p.alphaOperation : p.colorOperation) - 1);
    ba.colorWriteMask = p.colorWriteMask;
    VkPipelineColorBlendStateCreateInfo bs{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    std::vector<VkPipelineColorBlendAttachmentState> blendAttachments(colorFormats.size(), ba);
    bs.attachmentCount = unsigned(colorFormats.size());
    bs.pAttachments = blendAttachments.data();
    VkDynamicState dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                VK_DYNAMIC_STATE_STENCIL_REFERENCE};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount = 3;
    dyn.pDynamicStates = dynamic;
    VkPipelineRenderingCreateInfo renderingInfo{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    renderingInfo.colorAttachmentCount = unsigned(colorFormats.size());
    renderingInfo.pColorAttachmentFormats = colorFormats.data();
    renderingInfo.depthAttachmentFormat = renderingInfo.stencilAttachmentFormat = df;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &renderingInfo;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vi;
    info.pInputAssemblyState = &ia;
    info.pViewportState = &vp;
    info.pRasterizationState = &rs;
    info.pMultisampleState = &ms;
    info.pDepthStencilState = &ds;
    info.pColorBlendState = &bs;
    info.pDynamicState = &dyn;
    info.layout = generic ? genericPipelineLayout : pipelineLayout;
    if (!Check(vkCreateGraphicsPipelines(native, VK_NULL_HANDLE, 1, &info, nullptr, &out)))
        return false;
    pipelines.emplace(key.str(), out);
    ++stats.pipelineCreations;
    return true;
}
bool VulkanDevice::PrepareShaderPipeline(const ShaderPipeline& p) {
    const auto result = ValidateShaderTargetSupport(*this, p);
    genericError = result.reason;
    if (!result || !Live())
        return false;
    if (!genericDescriptorLayout) {
        VkDescriptorSetLayoutBinding bindings[4 + 2 * GraphicsTextureSlots]{};
        for (unsigned i = 0; i < 4 + 2 * GraphicsTextureSlots; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorCount = 1;
            bindings[i].descriptorType = i < 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                         : i < 4 + GraphicsTextureSlots
                                             ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                             : VK_DESCRIPTOR_TYPE_SAMPLER;
            bindings[i].stageFlags = i < 4
                                         ? VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT
                                         : VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = 4 + 2 * GraphicsTextureSlots;
        info.pBindings = bindings;
        if (!Check(vkCreateDescriptorSetLayout(native, &info, nullptr, &genericDescriptorLayout)))
            return false;
    }
    if (!genericPipelineLayout) {
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 1;
        info.pSetLayouts = &genericDescriptorLayout;
        if (!Check(vkCreatePipelineLayout(native, &info, nullptr, &genericPipelineLayout)))
            return false;
    }
    auto compiled = genericPrograms.find(p.program->key);
    if (compiled == genericPrograms.end()) {
        GenericProgram program;
        SnapshotBytes vs, ps;
        const auto& desc = p.program->description;
        std::map<unsigned, std::vector<unsigned>> vertexOutputs, pixelInputs;
        if (!detail::CompileSpirv(desc.vertex, vs, genericError) ||
            !detail::CompileSpirv(desc.pixel, ps, genericError) ||
            !detail::ReflectSpirv(desc, desc.vertex, vs, genericError, &vertexOutputs) ||
            !detail::ReflectSpirv(desc, desc.pixel, ps, genericError, &pixelInputs))
            return false;
        for (const auto& input : pixelInputs) {
            const auto found = vertexOutputs.find(input.first);
            if (found == vertexOutputs.end() || found->second != input.second) {
                genericError = "shader_stage_interface_mismatch";
                return false;
            }
        }
        const auto module = [&](const SnapshotBytes& bytes, VkShaderModule& output) {
            std::vector<std::uint32_t> words(bytes.size() / 4);
            std::memcpy(words.data(), bytes.data(), bytes.size());
            VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            info.codeSize = bytes.size();
            info.pCode = words.data();
            return Check(vkCreateShaderModule(native, &info, nullptr, &output));
        };
        if (!module(vs, program.vertex) || !module(ps, program.pixel)) {
            if (program.vertex)
                vkDestroyShaderModule(native, program.vertex, nullptr);
            if (program.pixel)
                vkDestroyShaderModule(native, program.pixel, nullptr);
            return false;
        }
        compiled = genericPrograms.emplace(p.program->key, program).first;
    }
    genericError.clear();
    return true;
}
bool VulkanDevice::PrepareComputeProgram(const ComputeProgramDesc& description) {
    if (!Live() || description.module.stage != ShaderStage::Compute ||
        description.module.entry.empty()) {
        genericError = "invalid_compute_program";
        return false;
    }
    const auto key = ComputeProgramKey(description);
    if (computePrograms.count(key))
        return true;
    SnapshotBytes spirv;
    if (!detail::CompileSpirv(description.module, spirv, genericError))
        return false;
    if (spirv.size() < 20 || spirv.size() % 4) {
        genericError = "invalid_spirv_size";
        return false;
    }
    ComputeProgram program;
    std::vector<unsigned> slots;
    for (const auto& binding : description.bindings) {
        if ((binding.kind != ShaderBindingKind::StorageBuffer &&
             binding.kind != ShaderBindingKind::Constants &&
             binding.kind != ShaderBindingKind::Texture &&
             binding.kind != ShaderBindingKind::StorageTexture &&
             binding.kind != ShaderBindingKind::Sampler &&
             binding.kind != ShaderBindingKind::AccelerationStructure) ||
            binding.slot >= 16) {
            genericError = "invalid_compute_binding";
            return false;
        }
        if (binding.kind == ShaderBindingKind::AccelerationStructure && !rayQuerySupported) {
            genericError = "ray_query_not_supported";
            return false;
        }
        if (std::find(slots.begin(), slots.end(), binding.slot) != slots.end()) {
            genericError = "duplicate_compute_binding";
            return false;
        }
        slots.push_back(binding.slot);
        program.bindings.push_back({binding.slot, binding.kind});
    }
    std::vector<std::uint32_t> words(spirv.size() / 4);
    std::memcpy(words.data(), spirv.data(), spirv.size());
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = spirv.size();
    module.pCode = words.data();
    if (!Check(vkCreateShaderModule(native, &module, nullptr, &program.module))) {
        genericError = "compute_shader_module_failed";
        return false;
    }
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (const auto& binding : program.bindings) {
        const auto type =
            binding.kind == ShaderBindingKind::Constants        ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
            : binding.kind == ShaderBindingKind::StorageBuffer  ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
            : binding.kind == ShaderBindingKind::Texture        ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
            : binding.kind == ShaderBindingKind::StorageTexture ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
            : binding.kind == ShaderBindingKind::AccelerationStructure
                ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR
                : VK_DESCRIPTOR_TYPE_SAMPLER;
        bindings.push_back({binding.slot, type, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    }
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = unsigned(bindings.size());
    layout.pBindings = bindings.data();
    if (!Check(vkCreateDescriptorSetLayout(native, &layout, nullptr, &program.layout))) {
        vkDestroyShaderModule(native, program.module, nullptr);
        genericError = "compute_descriptor_layout_failed";
        return false;
    }
    VkPipelineLayoutCreateInfo pipelineLayout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipelineLayout.setLayoutCount = 1;
    pipelineLayout.pSetLayouts = &program.layout;
    if (!Check(vkCreatePipelineLayout(native, &pipelineLayout, nullptr, &program.pipelineLayout))) {
        vkDestroyDescriptorSetLayout(native, program.layout, nullptr);
        vkDestroyShaderModule(native, program.module, nullptr);
        genericError = "compute_pipeline_layout_failed";
        return false;
    }
    VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline.stage.module = program.module;
    pipeline.stage.pName = description.module.entry.c_str();
    pipeline.layout = program.pipelineLayout;
    if (!Check(vkCreateComputePipelines(native, VK_NULL_HANDLE, 1, &pipeline, nullptr,
                                        &program.pipeline))) {
        vkDestroyPipelineLayout(native, program.pipelineLayout, nullptr);
        vkDestroyDescriptorSetLayout(native, program.layout, nullptr);
        vkDestroyShaderModule(native, program.module, nullptr);
        genericError = "compute_pipeline_failed";
        return false;
    }
    computePrograms.emplace(key, std::move(program));
    genericError.clear();
    return true;
}

Handle VulkanDevice::CreateBottomLevelAS(const AccelerationStructureGeometry* geometries,
                                         std::size_t count) {
    if (!Live() || inFrame || !rayQuerySupported || !geometries || !count) {
        genericError = !rayQuerySupported ? "ray_query_not_supported" : "invalid_blas_input";
        return {};
    }
    const auto bufferAddress = [&](VkBuffer buf) -> VkDeviceAddress {
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        info.buffer = buf;
        return vkGetBufferDeviceAddress(native, &info);
    };
    std::vector<Buffer> tempBuffers;
    std::vector<VkAccelerationStructureGeometryKHR> vkGeoms(count);
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(count);
    std::vector<std::uint32_t> maxPrimitives(count);
    const auto cleanupTemps = [&]() {
        for (auto& b : tempBuffers)
            Release(b);
        tempBuffers.clear();
    };
    const VkBufferUsageFlags inputUsage =
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& g = geometries[i];
        if (!g.positions || g.vertexCount < 3 || g.vertexStride < 12) {
            cleanupTemps();
            genericError = "invalid_blas_geometry";
            return {};
        }
        const bool hasIndices = g.indices != nullptr && g.indexCount > 0;
        const std::uint32_t primCount = hasIndices ? (g.indexCount / 3) : (g.vertexCount / 3);
        if (primCount == 0) {
            cleanupTemps();
            genericError = "empty_blas_geometry";
            return {};
        }
        Buffer vbuf;
        if (!AllocateBuffer(VkDeviceSize(g.vertexCount) * 12, inputUsage, vbuf)) {
            cleanupTemps();
            genericError = "blas_vertex_buffer_failed";
            return {};
        }
        auto* dstPos = static_cast<float*>(vbuf.mapped);
        const auto* srcBytes = reinterpret_cast<const std::uint8_t*>(g.positions);
        for (std::uint32_t v = 0; v < g.vertexCount; ++v) {
            std::memcpy(dstPos + std::size_t(v) * 3, srcBytes + std::size_t(v) * g.vertexStride,
                        12);
        }
        const VkDeviceAddress vAddr = bufferAddress(vbuf.native);
        tempBuffers.push_back(vbuf);

        VkDeviceAddress iAddr = 0;
        if (hasIndices) {
            Buffer ibuf;
            if (!AllocateBuffer(VkDeviceSize(primCount) * 3 * sizeof(std::uint32_t), inputUsage,
                                ibuf)) {
                cleanupTemps();
                genericError = "blas_index_buffer_failed";
                return {};
            }
            std::memcpy(ibuf.mapped, g.indices,
                        std::size_t(primCount) * 3 * sizeof(std::uint32_t));
            iAddr = bufferAddress(ibuf.native);
            tempBuffers.push_back(ibuf);
        }

        auto& vg = vkGeoms[i];
        vg = VkAccelerationStructureGeometryKHR{
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        vg.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        vg.flags = g.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
        vg.geometry.triangles.sType =
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        vg.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        vg.geometry.triangles.vertexData.deviceAddress = vAddr;
        vg.geometry.triangles.vertexStride = 12;
        vg.geometry.triangles.maxVertex = g.vertexCount - 1;
        vg.geometry.triangles.indexType = hasIndices ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_NONE_KHR;
        vg.geometry.triangles.indexData.deviceAddress = iAddr;

        ranges[i] = {};
        ranges[i].primitiveCount = primCount;
        maxPrimitives[i] = primCount;
    }

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.geometryCount = unsigned(vkGeoms.size());
    buildInfo.pGeometries = vkGeoms.data();

    VkAccelerationStructureBuildSizesInfoKHR sizeInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(native, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                            &buildInfo, maxPrimitives.data(), &sizeInfo);

    Resource r;
    if (!AllocateBuffer(sizeInfo.accelerationStructureSize,
                        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                        r.buffer)) {
        cleanupTemps();
        genericError = "blas_storage_buffer_failed";
        return {};
    }
    VkAccelerationStructureCreateInfoKHR createInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    createInfo.buffer = r.buffer.native;
    createInfo.size = sizeInfo.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (!Check(vkCreateAccelerationStructureKHR(native, &createInfo, nullptr,
                                                &r.accelerationStructure))) {
        Release(r);
        cleanupTemps();
        genericError = "blas_create_failed";
        return {};
    }

    Buffer scratch;
    if (!AllocateBuffer(sizeInfo.buildScratchSize + asScratchAlignment,
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                        scratch)) {
        Release(r);
        cleanupTemps();
        genericError = "blas_scratch_buffer_failed";
        return {};
    }
    const VkDeviceAddress scratchBase = bufferAddress(scratch.native);
    const VkDeviceAddress scratchAligned =
        (scratchBase + asScratchAlignment - 1) & ~VkDeviceAddress(asScratchAlignment - 1);
    buildInfo.dstAccelerationStructure = r.accelerationStructure;
    buildInfo.scratchData.deviceAddress = scratchAligned;

    const VkAccelerationStructureBuildRangeInfoKHR* pRange = ranges.data();
    bool ok = BeginTransfer();
    if (ok) {
        vkCmdBuildAccelerationStructuresKHR(transfer, 1, &buildInfo, &pRange);
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(transfer, &dep);
        ok = FinishTransfer();
    }
    Release(scratch);
    cleanupTemps();
    if (!ok) {
        Release(r);
        genericError = "blas_build_submit_failed";
        return {};
    }
    VkAccelerationStructureDeviceAddressInfoKHR addrInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    addrInfo.accelerationStructure = r.accelerationStructure;
    r.accelerationStructureAddress =
        vkGetAccelerationStructureDeviceAddressKHR(native, &addrInfo);
    r.uploaded = true;
    genericError.clear();
    return Insert(std::move(r));
}

Handle VulkanDevice::CreateTopLevelAS(const AccelerationStructureInstance* instances,
                                      std::size_t count) {
    if (!Live() || inFrame || !rayQuerySupported || !instances || !count) {
        genericError = !rayQuerySupported ? "ray_query_not_supported" : "invalid_tlas_input";
        return {};
    }
    const auto bufferAddress = [&](VkBuffer buf) -> VkDeviceAddress {
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        info.buffer = buf;
        return vkGetBufferDeviceAddress(native, &info);
    };
    std::vector<VkAccelerationStructureInstanceKHR> vkInstances(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& src = instances[i];
        const auto* blasRes = Find(src.blas);
        if (!blasRes || !blasRes->accelerationStructure || !blasRes->accelerationStructureAddress) {
            genericError = "invalid_tlas_blas_handle";
            return {};
        }
        auto& dst = vkInstances[i];
        dst = {};
        std::memcpy(&dst.transform.matrix[0][0], src.transform, sizeof(float) * 12);
        dst.instanceCustomIndex = src.customIndex & 0x00FFFFFFu;
        dst.mask = src.mask;
        dst.instanceShaderBindingTableRecordOffset = 0;
        dst.flags = src.forceOpaque ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR
                                    : VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        dst.accelerationStructureReference = blasRes->accelerationStructureAddress;
    }

    Buffer instBuf;
    if (!AllocateBuffer(VkDeviceSize(count) * sizeof(VkAccelerationStructureInstanceKHR),
                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                        instBuf)) {
        genericError = "tlas_instance_buffer_failed";
        return {};
    }
    std::memcpy(instBuf.mapped, vkInstances.data(),
                count * sizeof(VkAccelerationStructureInstanceKHR));

    VkAccelerationStructureGeometryKHR vkGeom{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    vkGeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    vkGeom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    vkGeom.geometry.instances.sType =
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    vkGeom.geometry.instances.arrayOfPointers = VK_FALSE;
    vkGeom.geometry.instances.data.deviceAddress = bufferAddress(instBuf.native);

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.geometryCount = 1;
    buildInfo.pGeometries = &vkGeom;

    const std::uint32_t instCount = static_cast<std::uint32_t>(count);
    VkAccelerationStructureBuildSizesInfoKHR sizeInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(native, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                            &buildInfo, &instCount, &sizeInfo);

    Resource r;
    if (!AllocateBuffer(sizeInfo.accelerationStructureSize,
                        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                        r.buffer)) {
        Release(instBuf);
        genericError = "tlas_storage_buffer_failed";
        return {};
    }
    VkAccelerationStructureCreateInfoKHR createInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    createInfo.buffer = r.buffer.native;
    createInfo.size = sizeInfo.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    if (!Check(vkCreateAccelerationStructureKHR(native, &createInfo, nullptr,
                                                &r.accelerationStructure))) {
        Release(r);
        Release(instBuf);
        genericError = "tlas_create_failed";
        return {};
    }

    Buffer scratch;
    if (!AllocateBuffer(sizeInfo.buildScratchSize + asScratchAlignment,
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                        scratch)) {
        Release(r);
        Release(instBuf);
        genericError = "tlas_scratch_buffer_failed";
        return {};
    }
    const VkDeviceAddress scratchBase = bufferAddress(scratch.native);
    const VkDeviceAddress scratchAligned =
        (scratchBase + asScratchAlignment - 1) & ~VkDeviceAddress(asScratchAlignment - 1);
    buildInfo.dstAccelerationStructure = r.accelerationStructure;
    buildInfo.scratchData.deviceAddress = scratchAligned;

    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = instCount;
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;
    bool ok = BeginTransfer();
    if (ok) {
        vkCmdBuildAccelerationStructuresKHR(transfer, 1, &buildInfo, &pRange);
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(transfer, &dep);
        ok = FinishTransfer();
    }
    Release(scratch);
    Release(instBuf);
    if (!ok) {
        Release(r);
        genericError = "tlas_build_submit_failed";
        return {};
    }
    VkAccelerationStructureDeviceAddressInfoKHR addrInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    addrInfo.accelerationStructure = r.accelerationStructure;
    r.accelerationStructureAddress =
        vkGetAccelerationStructureDeviceAddressKHR(native, &addrInfo);
    r.uploaded = true;
    genericError.clear();
    return Insert(std::move(r));
}

bool VulkanDevice::DispatchCompute(
    const ComputeProgramDesc& description, const ComputeBinding* bindings, std::size_t bindingCount,
    const ComputeTextureBinding* textures, std::size_t textureCount,
    const ComputeStorageTextureBinding* storageTextures, std::size_t storageTextureCount,
    const ComputeSamplerBinding* samplers, std::size_t samplerCount, std::uint32_t groupsX,
    std::uint32_t groupsY, std::uint32_t groupsZ,
    const ComputeAccelerationStructureBinding* accelerationStructures,
    std::size_t accelerationStructureCount) {
    const auto key = ComputeProgramKey(description);
    const auto found = computePrograms.find(key);
    if (found == computePrograms.end() || inFrame || !Live() || !groupsX || !groupsY || !groupsZ) {
        genericError = "compute_dispatch_not_supported";
        return false;
    }
    auto& program = found->second;
    std::size_t expectedBuffers = 0, expectedTextures = 0, expectedStorageTextures = 0,
                expectedSamplers = 0, expectedAS = 0;
    for (const auto& binding : program.bindings) {
        if (binding.kind == ShaderBindingKind::Constants ||
            binding.kind == ShaderBindingKind::StorageBuffer)
            ++expectedBuffers;
        else if (binding.kind == ShaderBindingKind::Texture)
            ++expectedTextures;
        else if (binding.kind == ShaderBindingKind::StorageTexture)
            ++expectedStorageTextures;
        else if (binding.kind == ShaderBindingKind::Sampler)
            ++expectedSamplers;
        else if (binding.kind == ShaderBindingKind::AccelerationStructure)
            ++expectedAS;
    }
    if (bindingCount != expectedBuffers || textureCount != expectedTextures ||
        storageTextureCount != expectedStorageTextures || samplerCount != expectedSamplers ||
        accelerationStructureCount != expectedAS || (expectedBuffers && !bindings) ||
        (expectedTextures && !textures) || (expectedStorageTextures && !storageTextures) ||
        (expectedSamplers && !samplers) || (expectedAS && !accelerationStructures)) {
        genericError = "compute_binding_count_mismatch";
        return false;
    }

    const auto findBuffer = [&](unsigned slot) -> const ComputeBinding* {
        for (std::size_t i = 0; i < bindingCount; ++i)
            if (bindings[i].slot == slot)
                return &bindings[i];
        return nullptr;
    };
    const auto findTexture = [&](unsigned slot) -> const ComputeTextureBinding* {
        for (std::size_t i = 0; i < textureCount; ++i)
            if (textures[i].slot == slot)
                return &textures[i];
        return nullptr;
    };
    const auto findStorageTexture = [&](unsigned slot) -> const ComputeStorageTextureBinding* {
        for (std::size_t i = 0; i < storageTextureCount; ++i)
            if (storageTextures[i].slot == slot)
                return &storageTextures[i];
        return nullptr;
    };
    const auto findSampler = [&](unsigned slot) -> const ComputeSamplerBinding* {
        for (std::size_t i = 0; i < samplerCount; ++i)
            if (samplers[i].slot == slot)
                return &samplers[i];
        return nullptr;
    };
    const auto findAS = [&](unsigned slot) -> const ComputeAccelerationStructureBinding* {
        for (std::size_t i = 0; i < accelerationStructureCount; ++i)
            if (accelerationStructures[i].slot == slot)
                return &accelerationStructures[i];
        return nullptr;
    };

    for (const auto& binding : program.bindings) {
        if (binding.kind == ShaderBindingKind::Constants) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = value ? Find(value->buffer) : nullptr;
            if (!resource || !resource->buffer.native ||
                resource->description.usage != BufferUsage::Uniform) {
                genericError = "compute_constant_buffer_required";
                return false;
            }
        } else if (binding.kind == ShaderBindingKind::StorageBuffer) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = value ? Find(value->buffer) : nullptr;
            if (!resource || !resource->buffer.native ||
                resource->description.usage != BufferUsage::Storage) {
                genericError = "compute_storage_buffer_required";
                return false;
            }
        } else if (binding.kind == ShaderBindingKind::Texture) {
            const auto* value = findTexture(binding.slot);
            auto* resource = value ? Find(value->texture) : nullptr;
            if (!resource || !resource->image || !resource->uploaded) {
                genericError = "compute_sampled_texture_required";
                return false;
            }
        } else if (binding.kind == ShaderBindingKind::StorageTexture) {
            const auto* value = findStorageTexture(binding.slot);
            auto* resource = value ? Find(value->texture) : nullptr;
            if (!resource || !resource->image || !resource->texture.storage) {
                genericError = "compute_storage_texture_required";
                return false;
            }
        } else if (binding.kind == ShaderBindingKind::Sampler) {
            if (!findSampler(binding.slot)) {
                genericError = "compute_sampler_required";
                return false;
            }
        } else if (binding.kind == ShaderBindingKind::AccelerationStructure) {
            const auto* value = findAS(binding.slot);
            auto* resource = value ? Find(value->accelerationStructure) : nullptr;
            if (!rayQuerySupported || !resource || !resource->accelerationStructure) {
                genericError = "compute_acceleration_structure_required";
                return false;
            }
        }
    }

    if (!computePool) {
        std::vector<VkDescriptorPoolSize> sizes = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64},
                                                   {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64},
                                                   {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 64},
                                                   {VK_DESCRIPTOR_TYPE_SAMPLER, 64}};
        if (rayQuerySupported)
            sizes.push_back({VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 64});
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = 64;
        info.poolSizeCount = unsigned(sizes.size());
        info.pPoolSizes = sizes.data();
        if (!Check(vkCreateDescriptorPool(native, &info, nullptr, &computePool))) {
            genericError = "compute_descriptor_pool_failed";
            return false;
        }
    }
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = computePool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &program.layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!Check(vkAllocateDescriptorSets(native, &allocate, &set))) {
        genericError = "compute_descriptor_set_failed";
        return false;
    }

    std::vector<VkDescriptorBufferInfo> bufferInfos(program.bindings.size());
    std::vector<VkDescriptorImageInfo> imageInfos(textureCount);
    std::vector<VkDescriptorImageInfo> storageImageInfos(storageTextureCount);
    std::vector<VkDescriptorImageInfo> samplerInfos(samplerCount);
    std::vector<VkAccelerationStructureKHR> asHandles(accelerationStructureCount);
    std::vector<VkWriteDescriptorSetAccelerationStructureKHR> asWrites(accelerationStructureCount);
    std::vector<VkWriteDescriptorSet> writes(program.bindings.size());
    std::size_t imageIndex = 0, storageImageIndex = 0, samplerIndex = 0, asIndex = 0;
    for (std::size_t i = 0; i < program.bindings.size(); ++i) {
        const auto& binding = program.bindings[i];
        auto& write = writes[i];
        write = VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = binding.slot;
        write.descriptorCount = 1;
        if (binding.kind == ShaderBindingKind::Constants ||
            binding.kind == ShaderBindingKind::StorageBuffer) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = Find(value->buffer);
            bufferInfos[i] = {resource->buffer.native, 0, VK_WHOLE_SIZE};
            write.descriptorType = binding.kind == ShaderBindingKind::Constants
                                       ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                       : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo = &bufferInfos[i];
        } else if (binding.kind == ShaderBindingKind::Texture) {
            const auto* value = findTexture(binding.slot);
            auto* resource = Find(value->texture);
            imageInfos[imageIndex] = {VK_NULL_HANDLE, resource->view,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            write.pImageInfo = &imageInfos[imageIndex];
            ++imageIndex;
        } else if (binding.kind == ShaderBindingKind::StorageTexture) {
            const auto* value = findStorageTexture(binding.slot);
            auto* resource = Find(value->texture);
            storageImageInfos[storageImageIndex] = {VK_NULL_HANDLE, resource->view,
                                                    VK_IMAGE_LAYOUT_GENERAL};
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            write.pImageInfo = &storageImageInfos[storageImageIndex];
            ++storageImageIndex;
        } else if (binding.kind == ShaderBindingKind::AccelerationStructure) {
            const auto* value = findAS(binding.slot);
            auto* resource = Find(value->accelerationStructure);
            asHandles[asIndex] = resource->accelerationStructure;
            asWrites[asIndex] = {
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
            asWrites[asIndex].accelerationStructureCount = 1;
            asWrites[asIndex].pAccelerationStructures = &asHandles[asIndex];
            write.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            write.pNext = &asWrites[asIndex];
            ++asIndex;
        } else {
            const auto* value = findSampler(binding.slot);
            samplerInfos[samplerIndex] = {Sampler(value->sampler), VK_NULL_HANDLE,
                                          VK_IMAGE_LAYOUT_UNDEFINED};
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            write.pImageInfo = &samplerInfos[samplerIndex];
            ++samplerIndex;
        }
    }
    if (!writes.empty())
        vkUpdateDescriptorSets(native, unsigned(writes.size()), writes.data(), 0, nullptr);

    if (!BeginTransfer()) {
        genericError = "compute_command_begin_failed";
        return false;
    }
    for (std::size_t i = 0; i < textureCount; ++i) {
        auto* resource = Find(textures[i].texture);
        Barrier(transfer, *resource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    for (std::size_t i = 0; i < storageTextureCount; ++i) {
        auto* resource = Find(storageTextures[i].texture);
        Barrier(transfer, *resource, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    }
    vkCmdBindPipeline(transfer, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline);
    if (!program.bindings.empty())
        vkCmdBindDescriptorSets(transfer, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipelineLayout, 0,
                                1, &set, 0, nullptr);
    vkCmdDispatch(transfer, groupsX, groupsY, groupsZ);
    std::vector<VkBufferMemoryBarrier2> barriers;
    for (const auto& binding : program.bindings) {
        if (binding.kind != ShaderBindingKind::StorageBuffer)
            continue;
        const auto* value = findBuffer(binding.slot);
        auto* resource = Find(value->buffer);
        VkBufferMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = resource->buffer.native;
        barrier.offset = 0;
        barrier.size = VK_WHOLE_SIZE;
        barriers.push_back(barrier);
    }
    if (!barriers.empty()) {
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.bufferMemoryBarrierCount = unsigned(barriers.size());
        dependency.pBufferMemoryBarriers = barriers.data();
        vkCmdPipelineBarrier2(transfer, &dependency);
    }
    for (std::size_t i = 0; i < storageTextureCount; ++i) {
        auto* resource = Find(storageTextures[i].texture);
        Barrier(transfer, *resource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                    VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
    }
    if (!FinishTransfer()) {
        genericError = "compute_dispatch_failed";
        return false;
    }
    if (computePool)
        vkResetDescriptorPool(native, computePool, 0);
    genericError.clear();
    return true;
}

ComputeToken VulkanDevice::DispatchComputeAsync(
    const ComputeProgramDesc& description, const ComputeBinding* bindings, std::size_t bindingCount,
    const ComputeTextureBinding* textures, std::size_t textureCount,
    const ComputeStorageTextureBinding* storageTextures, std::size_t storageTextureCount,
    const ComputeSamplerBinding* samplers, std::size_t samplerCount, std::uint32_t groupsX,
    std::uint32_t groupsY, std::uint32_t groupsZ, CompletionToken waitFor,
    const ComputeAccelerationStructureBinding* accelerationStructures,
    std::size_t accelerationStructureCount) {
    const auto key = ComputeProgramKey(description);
    const auto found = computePrograms.find(key);
    if (found == computePrograms.end() || inFrame || !Live() || !asyncComputeSupported ||
        !computeQueue || !asyncCommand || !asyncFence || !groupsX || !groupsY || !groupsZ) {
        genericError = "async_compute_not_supported";
        return {};
    }
    if (asyncCompleted < asyncIssued) {
        const auto status = vkGetFenceStatus(native, asyncFence);
        if (status == VK_SUCCESS)
            asyncCompleted = asyncIssued;
        else if (status == VK_NOT_READY) {
            genericError = "compute_async_busy";
            return {};
        } else if (!Check(status)) {
            genericError = "compute_async_fence_failed";
            return {};
        }
    }
    if (asyncCompleted >= asyncIssued && asyncDescriptorPool)
        vkResetDescriptorPool(native, asyncDescriptorPool, 0);
    auto& program = found->second;
    std::size_t expectedBuffers = 0, expectedTextures = 0, expectedStorageTextures = 0,
                expectedSamplers = 0, expectedAS = 0;
    for (const auto& binding : program.bindings) {
        if (binding.kind == ShaderBindingKind::Constants ||
            binding.kind == ShaderBindingKind::StorageBuffer)
            ++expectedBuffers;
        else if (binding.kind == ShaderBindingKind::Texture)
            ++expectedTextures;
        else if (binding.kind == ShaderBindingKind::StorageTexture)
            ++expectedStorageTextures;
        else if (binding.kind == ShaderBindingKind::Sampler)
            ++expectedSamplers;
        else if (binding.kind == ShaderBindingKind::AccelerationStructure)
            ++expectedAS;
    }
    if (bindingCount != expectedBuffers || textureCount != expectedTextures ||
        storageTextureCount != expectedStorageTextures || samplerCount != expectedSamplers ||
        accelerationStructureCount != expectedAS || (expectedBuffers && !bindings) ||
        (expectedTextures && !textures) || (expectedStorageTextures && !storageTextures) ||
        (expectedSamplers && !samplers) || (expectedAS && !accelerationStructures)) {
        genericError = "compute_binding_count_mismatch";
        return {};
    }

    const auto findBuffer = [&](unsigned slot) -> const ComputeBinding* {
        for (std::size_t i = 0; i < bindingCount; ++i)
            if (bindings[i].slot == slot)
                return &bindings[i];
        return nullptr;
    };
    const auto findTexture = [&](unsigned slot) -> const ComputeTextureBinding* {
        for (std::size_t i = 0; i < textureCount; ++i)
            if (textures[i].slot == slot)
                return &textures[i];
        return nullptr;
    };
    const auto findStorageTexture = [&](unsigned slot) -> const ComputeStorageTextureBinding* {
        for (std::size_t i = 0; i < storageTextureCount; ++i)
            if (storageTextures[i].slot == slot)
                return &storageTextures[i];
        return nullptr;
    };
    const auto findSampler = [&](unsigned slot) -> const ComputeSamplerBinding* {
        for (std::size_t i = 0; i < samplerCount; ++i)
            if (samplers[i].slot == slot)
                return &samplers[i];
        return nullptr;
    };
    const auto findAS = [&](unsigned slot) -> const ComputeAccelerationStructureBinding* {
        for (std::size_t i = 0; i < accelerationStructureCount; ++i)
            if (accelerationStructures[i].slot == slot)
                return &accelerationStructures[i];
        return nullptr;
    };

    for (const auto& binding : program.bindings) {
        if (binding.kind == ShaderBindingKind::Constants) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = value ? Find(value->buffer) : nullptr;
            if (!resource || !resource->buffer.native ||
                resource->description.usage != BufferUsage::Uniform) {
                genericError = "compute_constant_buffer_required";
                return {};
            }
        } else if (binding.kind == ShaderBindingKind::StorageBuffer) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = value ? Find(value->buffer) : nullptr;
            if (!resource || !resource->buffer.native ||
                resource->description.usage != BufferUsage::Storage) {
                genericError = "compute_storage_buffer_required";
                return {};
            }
        } else if (binding.kind == ShaderBindingKind::Texture) {
            const auto* value = findTexture(binding.slot);
            auto* resource = value ? Find(value->texture) : nullptr;
            if (!resource || !resource->image || !resource->uploaded) {
                genericError = "compute_sampled_texture_required";
                return {};
            }
        } else if (binding.kind == ShaderBindingKind::StorageTexture) {
            const auto* value = findStorageTexture(binding.slot);
            auto* resource = value ? Find(value->texture) : nullptr;
            if (!resource || !resource->image || !resource->texture.storage) {
                genericError = "compute_storage_texture_required";
                return {};
            }
        } else if (binding.kind == ShaderBindingKind::Sampler) {
            if (!findSampler(binding.slot)) {
                genericError = "compute_sampler_required";
                return {};
            }
        } else if (binding.kind == ShaderBindingKind::AccelerationStructure) {
            const auto* value = findAS(binding.slot);
            auto* resource = value ? Find(value->accelerationStructure) : nullptr;
            if (!rayQuerySupported || !resource || !resource->accelerationStructure) {
                genericError = "compute_acceleration_structure_required";
                return {};
            }
        }
    }

    if (!asyncDescriptorPool) {
        std::vector<VkDescriptorPoolSize> sizes = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64},
                                                   {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64},
                                                   {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 64},
                                                   {VK_DESCRIPTOR_TYPE_SAMPLER, 64}};
        if (rayQuerySupported)
            sizes.push_back({VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 64});
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = 64;
        info.poolSizeCount = unsigned(sizes.size());
        info.pPoolSizes = sizes.data();
        if (!Check(vkCreateDescriptorPool(native, &info, nullptr, &asyncDescriptorPool))) {
            genericError = "compute_descriptor_pool_failed";
            return {};
        }
    }
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = asyncDescriptorPool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &program.layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!Check(vkAllocateDescriptorSets(native, &allocate, &set))) {
        genericError = "compute_descriptor_set_failed";
        return {};
    }

    std::vector<VkDescriptorBufferInfo> bufferInfos(program.bindings.size());
    std::vector<VkDescriptorImageInfo> imageInfos(textureCount);
    std::vector<VkDescriptorImageInfo> storageImageInfos(storageTextureCount);
    std::vector<VkDescriptorImageInfo> samplerInfos(samplerCount);
    std::vector<VkAccelerationStructureKHR> asHandles(accelerationStructureCount);
    std::vector<VkWriteDescriptorSetAccelerationStructureKHR> asWrites(accelerationStructureCount);
    std::vector<VkWriteDescriptorSet> writes(program.bindings.size());
    std::size_t imageIndex = 0, storageImageIndex = 0, samplerIndex = 0, asIndex = 0;
    for (std::size_t i = 0; i < program.bindings.size(); ++i) {
        const auto& binding = program.bindings[i];
        auto& write = writes[i];
        write = VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = binding.slot;
        write.descriptorCount = 1;
        if (binding.kind == ShaderBindingKind::Constants ||
            binding.kind == ShaderBindingKind::StorageBuffer) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = Find(value->buffer);
            bufferInfos[i] = {resource->buffer.native, 0, VK_WHOLE_SIZE};
            write.descriptorType = binding.kind == ShaderBindingKind::Constants
                                       ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                       : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo = &bufferInfos[i];
        } else if (binding.kind == ShaderBindingKind::Texture) {
            const auto* value = findTexture(binding.slot);
            auto* resource = Find(value->texture);
            imageInfos[imageIndex] = {VK_NULL_HANDLE, resource->view,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            write.pImageInfo = &imageInfos[imageIndex];
            ++imageIndex;
        } else if (binding.kind == ShaderBindingKind::StorageTexture) {
            const auto* value = findStorageTexture(binding.slot);
            auto* resource = Find(value->texture);
            storageImageInfos[storageImageIndex] = {VK_NULL_HANDLE, resource->view,
                                                    VK_IMAGE_LAYOUT_GENERAL};
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            write.pImageInfo = &storageImageInfos[storageImageIndex];
            ++storageImageIndex;
        } else if (binding.kind == ShaderBindingKind::AccelerationStructure) {
            const auto* value = findAS(binding.slot);
            auto* resource = Find(value->accelerationStructure);
            asHandles[asIndex] = resource->accelerationStructure;
            asWrites[asIndex] = {
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
            asWrites[asIndex].accelerationStructureCount = 1;
            asWrites[asIndex].pAccelerationStructures = &asHandles[asIndex];
            write.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            write.pNext = &asWrites[asIndex];
            ++asIndex;
        } else {
            const auto* value = findSampler(binding.slot);
            samplerInfos[samplerIndex] = {Sampler(value->sampler), VK_NULL_HANDLE,
                                          VK_IMAGE_LAYOUT_UNDEFINED};
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            write.pImageInfo = &samplerInfos[samplerIndex];
            ++samplerIndex;
        }
    }
    if (!writes.empty())
        vkUpdateDescriptorSets(native, unsigned(writes.size()), writes.data(), 0, nullptr);

    if (!Check(vkResetCommandPool(native, asyncPool, 0))) {
        genericError = "compute_async_pool_reset_failed";
        return {};
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!Check(vkBeginCommandBuffer(asyncCommand, &begin))) {
        genericError = "compute_async_command_begin_failed";
        return {};
    }
    for (std::size_t i = 0; i < textureCount; ++i) {
        auto* resource = Find(textures[i].texture);
        Barrier(asyncCommand, *resource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    for (std::size_t i = 0; i < storageTextureCount; ++i) {
        auto* resource = Find(storageTextures[i].texture);
        Barrier(asyncCommand, *resource, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    }
    vkCmdBindPipeline(asyncCommand, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline);
    if (!program.bindings.empty())
        vkCmdBindDescriptorSets(asyncCommand, VK_PIPELINE_BIND_POINT_COMPUTE,
                                program.pipelineLayout, 0, 1, &set, 0, nullptr);
    vkCmdDispatch(asyncCommand, groupsX, groupsY, groupsZ);
    std::vector<VkBufferMemoryBarrier2> barriers;
    for (const auto& binding : program.bindings) {
        if (binding.kind != ShaderBindingKind::StorageBuffer)
            continue;
        const auto* value = findBuffer(binding.slot);
        auto* resource = Find(value->buffer);
        VkBufferMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = resource->buffer.native;
        barrier.offset = 0;
        barrier.size = VK_WHOLE_SIZE;
        barriers.push_back(barrier);
    }
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.bufferMemoryBarrierCount = unsigned(barriers.size());
    dependency.pBufferMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(asyncCommand, &dependency);
    if (!Check(vkEndCommandBuffer(asyncCommand))) {
        genericError = "compute_async_command_end_failed";
        return {};
    }
    VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    command.commandBuffer = asyncCommand;
    VkSemaphoreSubmitInfo waits[2]{};
    unsigned waitCount = 0;
    if (waitFor) {
        if (waitFor.device != identity) {
            genericError = "compute_wait_device_mismatch";
            return {};
        }
        waits[waitCount].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        waits[waitCount].semaphore = timeline;
        waits[waitCount].value = waitFor.value;
        waits[waitCount].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        ++waitCount;
    }
    const auto nextValue = asyncIssued + 1;
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = computeTimeline;
    signal.value = nextValue;
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &command;
    submit.signalSemaphoreInfoCount = computeTimeline ? 1 : 0;
    submit.pSignalSemaphoreInfos = computeTimeline ? &signal : nullptr;
    if (waitCount) {
        submit.waitSemaphoreInfoCount = waitCount;
        submit.pWaitSemaphoreInfos = waits;
    }
    if (!Check(vkResetFences(native, 1, &asyncFence)) ||
        !Check(vkQueueSubmit2(computeQueue, 1, &submit, asyncFence))) {
        genericError = "compute_async_submit_failed";
        return {};
    }
    asyncIssued = nextValue;
    genericError.clear();
    return {identity, asyncIssued};
}

void VulkanDevice::SetComputeWait(ComputeToken token) {
    computeWait =
        token && token.device == identity && token.value <= asyncIssued ? token : ComputeToken{};
}

CompletionState VulkanDevice::PollCompute(ComputeToken token) {
    if (token.device != identity || !token.value || token.value > asyncIssued || !asyncFence)
        return CompletionState::Invalid;
    if (lost)
        return CompletionState::DeviceLost;
    if (token.value <= asyncCompleted)
        return CompletionState::Complete;
    const auto status = vkGetFenceStatus(native, asyncFence);
    if (status == VK_SUCCESS) {
        asyncCompleted = asyncIssued;
        return CompletionState::Complete;
    }
    if (status == VK_NOT_READY)
        return CompletionState::Pending;
    return lost ? CompletionState::DeviceLost : CompletionState::Invalid;
}

bool VulkanDevice::WaitCompute(ComputeToken token, std::uint32_t timeout) {
    if (token.device != identity || !token.value || token.value > asyncIssued || !asyncFence ||
        lost)
        return false;
    if (token.value <= asyncCompleted)
        return true;
    VkFence fences[1] = {asyncFence};
    const auto result =
        vkWaitForFences(native, 1, fences, VK_TRUE, std::uint64_t(timeout) * 1000000);
    if (!Check(result))
        return false;
    asyncCompleted = asyncIssued;
    return true;
}

bool VulkanDevice::ReadBuffer(Handle handle, void* output, std::size_t bytes) {
    auto* resource = Find(handle);
    if (!resource || !output || !bytes || bytes > resource->description.size ||
        resource->description.usage != BufferUsage::Storage || !resource->buffer.mapped)
        return false;
    std::memcpy(output, resource->buffer.mapped, bytes);
    return true;
}

bool VulkanDevice::ReadTexture(Handle handle, void* output, std::size_t rowPitch,
                               std::size_t bytes) {
    auto* resource = Find(handle);
    const auto pixelBytes = resource ? std::size_t(TexturePixelBytes(resource->texture.format)) : 0;
    if (!resource || !resource->image || !resource->texture.storage || !output || !pixelBytes ||
        !resource->texture.width || !resource->texture.height ||
        rowPitch < std::size_t(resource->texture.width) * pixelBytes ||
        rowPitch > SIZE_MAX / resource->texture.height ||
        bytes < rowPitch * (resource->texture.height - 1) +
                    std::size_t(resource->texture.width) * pixelBytes)
        return false;
    Buffer staging;
    if (!AllocateBuffer(rowPitch * resource->texture.height, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        staging))
        return false;
    if (!BeginTransfer()) {
        Release(staging);
        return false;
    }
    Barrier(transfer, *resource, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {resource->texture.width, resource->texture.height, 1};
    vkCmdCopyImageToBuffer(transfer, resource->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           staging.native, 1, &copy);
    VkBufferMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = staging.native;
    barrier.offset = 0;
    barrier.size = VK_WHOLE_SIZE;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(transfer, &dependency);
    if (!FinishTransfer()) {
        Release(staging);
        return false;
    }
    for (unsigned y = 0; y < resource->texture.height; ++y)
        std::memcpy(static_cast<std::uint8_t*>(output) + std::size_t(y) * rowPitch,
                    static_cast<const std::uint8_t*>(staging.mapped) + std::size_t(y) * rowPitch,
                    std::size_t(resource->texture.width) * 4);
    Release(staging);
    return true;
}

bool VulkanDevice::SetShaderPipeline(const ShaderPipeline& p) {
    genericReady = genericBound = modelReady = false;
    const auto result = ValidateShaderTargetSupport(*this, p);
    genericError = result.reason;
    const auto view = p.viewport.value_or(ModelViewport{0, 0, RenderWidth(), RenderHeight(), 0, 1});
    if (!result || !Live() || !inFrame ||
        !ValidModelViewport(view, RenderWidth(), RenderHeight()) ||
        ((p.raster.depthTest || p.raster.depthWrite || p.stencil) && !ActiveDepth()))
        return false;
    const auto layout = ValidateShaderAttachments(
        p,
        passes.Active() ? passes.ColorFormats() : std::vector<TextureFormat>{TextureFormat::Rgba8});
    if (!layout) {
        genericError = layout.reason;
        return false;
    }
    if (!PrepareShaderPipeline(p))
        return false;
    auto compiled = genericPrograms.find(p.program->key);
    VkPipeline selected;
    const auto adapter = ShaderRasterAdapter(p);
    if (!MakePipeline(adapter, selected, p.program.get(), &compiled->second))
        return false;
    if (!rendering) {
        PassAttachment c, d;
        c.load = d.load = AttachmentLoad::Load;
        BeginNative(&legacyColor, &legacyDepth, &c, &d, width, height);
    }
    const auto cmd = frames[frameIndex].commands;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, selected);
    const VkViewport nativeView{float(view.x),     float(view.y + view.height),
                                float(view.width), -float(view.height),
                                view.minDepth,     view.maxDepth};
    const VkRect2D scissor{{0, 0}, {RenderWidth(), RenderHeight()}};
    vkCmdSetViewport(cmd, 0, 1, &nativeView);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, adapter.stencilReference);
    pipeline = adapter;
    viewport = view;
    genericPipeline = p;
    genericReady = modelReady = true;
    genericError.clear();
    return true;
}
bool VulkanDevice::BindGenericDescriptors() {
    if (!genericBound || !BindShaderResources(genericBindings))
        return false;
    auto& f = frames[frameIndex];
    if (f.draws >= f.drawCapacity)
        return false;
    const auto align =
        (std::max)(VkDeviceSize(1), properties.limits.minUniformBufferOffsetAlignment);
    VkDescriptorBufferInfo buffers[4]{};
    VkDescriptorImageInfo images[GraphicsTextureSlots]{}, sampling[GraphicsTextureSlots]{};
    const auto upload = [&](VkDescriptorBufferInfo& info, const void* data, std::size_t bytes) {
        const auto offset = (f.offset + align - 1) / align * align;
        if (offset + bytes > f.uniformCapacity)
            return false;
        std::memcpy(static_cast<char*>(f.uniforms.mapped) + offset, data, bytes);
        info = {f.uniforms.native, offset, bytes};
        f.offset = offset + bytes;
        return true;
    };
    const std::array<float, 4> zero{};
    if (!upload(buffers[0], zero.data(), sizeof(zero)))
        return false;
    buffers[1] = buffers[2] = buffers[3] = buffers[0];
    for (const auto& c : genericBindings.constants)
        if (!upload(buffers[c.slot], c.bytes.data(), c.bytes.size()))
            return false;
    for (unsigned i = 0; i < GraphicsTextureSlots; ++i) {
        Resource* r = &white;
        for (const auto& t : genericBindings.textures)
            if (t.slot == i)
                r = Find(t.texture);
        if (!r || r->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            return false;
        r->lastUse = issued + 1;
        images[i].imageView = r->view;
        images[i].imageLayout = r->layout;
        ShaderSamplerBinding binding;
        binding.sampler.min = binding.sampler.mag = binding.sampler.mip = SamplerFilter::Point;
        binding.sampler.u = binding.sampler.v = SamplerAddress::Clamp;
        for (const auto& s : genericBindings.samplers)
            if (s.slot == i) {
                binding = s;
                break;
            }
        sampling[i].sampler = Sampler(binding.sampler, binding.explicitFx9);
        if (!sampling[i].sampler)
            return false;
    }
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = f.descriptors;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &genericDescriptorLayout;
    VkDescriptorSet set;
    if (!Check(vkAllocateDescriptorSets(native, &alloc, &set)))
        return false;
    VkWriteDescriptorSet writes[4 + 2 * GraphicsTextureSlots]{};
    for (unsigned i = 0; i < 4 + 2 * GraphicsTextureSlots; ++i) {
        auto& w = writes[i];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = set;
        w.dstBinding = i;
        w.descriptorCount = 1;
        w.descriptorType = i < 4                          ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                           : i < 4 + GraphicsTextureSlots ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                                          : VK_DESCRIPTOR_TYPE_SAMPLER;
        if (i < 4)
            w.pBufferInfo = &buffers[i];
        else
            w.pImageInfo = i < 4 + GraphicsTextureSlots ? &images[i - 4]
                                                        : &sampling[i - 4 - GraphicsTextureSlots];
    }
    vkUpdateDescriptorSets(native, 4 + 2 * GraphicsTextureSlots, writes, 0, nullptr);
    vkCmdBindDescriptorSets(f.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, genericPipelineLayout, 0,
                            1, &set, 0, nullptr);
    ++f.draws;
    return true;
}
bool VulkanDevice::SetModelPipeline(const ModelPipeline& p) {
    genericReady = genericBound = false;
    modelReady = false;
    textures = {};
    shadow = {};
    const auto view = p.viewport.value_or(ModelViewport{0, 0, RenderWidth(), RenderHeight(), 0, 1});
    const auto& s = p.shader;
    std::array<float, 4> evaluated;
    std::array<std::array<float, 4>, 3> samples{};
    if (!Live() || !inFrame || (p.raster.wireframe && !wireframeSupported) ||
        !ValidPostProcess(p) || !ValidBuiltinShadowState(p.shadow) ||
        (p.shadow.mode != BuiltinShadowMode::None &&
         (!passes.Active() || !ValidBuiltinShadowVertexLayout(p.shadow.mode, p.vertexLayout) ||
          p.topology != PrimitiveTopology::TriangleList)) ||
        !ValidModelViewport(view, RenderWidth(), RenderHeight()) ||
        !ModelVertexStride(p.vertexLayout) || !ModelPrimitiveArity(p.topology) ||
        !ValidateMaterialShaderInputs(s) ||
        !EvaluateMaterialTextureCascade(s.layout, {1, 1, 1, 1}, samples, evaluated) ||
        unsigned(p.raster.depthCompare) > 7 || unsigned(p.raster.cull) > 2 ||
        unsigned(p.raster.sourceBlend) > 10 || unsigned(p.raster.destinationBlend) > 10 ||
        unsigned(p.sourceAlpha) > 10 || unsigned(p.destinationAlpha) > 10 ||
        unsigned(p.colorOperation) < 1 || unsigned(p.colorOperation) > 5 ||
        unsigned(p.alphaOperation) < 1 || unsigned(p.alphaOperation) > 5 || p.colorWriteMask > 15 ||
        unsigned(p.stencilCompare) > 7 || unsigned(p.stencilFail) < 1 ||
        unsigned(p.stencilFail) > 8 || unsigned(p.stencilDepthFail) < 1 ||
        unsigned(p.stencilDepthFail) > 8 || unsigned(p.stencilPass) < 1 ||
        unsigned(p.stencilPass) > 8 || ((p.raster.depthTest || p.stencil) && !ActiveDepth()))
        return false;
    if (p.shadow.mode == BuiltinShadowMode::Depth) {
        if (!ActiveDepth())
            return false;
        if (ActiveColor() && ActiveColor()->format != VK_FORMAT_R32_SFLOAT)
            return false;
    }
    const auto alphaFactor = [](BlendFactor b) {
        return b != BlendFactor::SourceColor && b != BlendFactor::InvSourceColor &&
               b != BlendFactor::DestinationColor && b != BlendFactor::InvDestinationColor &&
               b != BlendFactor::SourceAlphaSaturate;
    };
    if (p.raster.alphaBlend &&
        (!alphaFactor(p.separateAlpha ? p.sourceAlpha : p.raster.sourceBlend) ||
         !alphaFactor(p.separateAlpha ? p.destinationAlpha : p.raster.destinationBlend)))
        return false;
    for (unsigned i = 0; i < 3; ++i) {
        const auto& t = s.layout.stages[i];
        const auto& a = s.samplers[i];
        if (t.role != MaterialTextureRole::None &&
            ((t.coordinates == MaterialCoordinates::MeshUv1 &&
              !AdditionalVertexUvs(p.vertexLayout)) ||
             (p.vertexLayout == VertexLayout::PositionColor &&
              t.coordinates != MaterialCoordinates::MeshUv0) ||
             a.maxAnisotropy > properties.limits.maxSamplerAnisotropy ||
             (a.mip == SamplerFilter::Anisotropic && a.min != SamplerFilter::Anisotropic &&
              a.mag != SamplerFilter::Anisotropic)))
            return false;
    }
    VkPipeline selected;
    if (!MakePipeline(p, selected))
        return false;
    if (!rendering) {
        PassAttachment c, d;
        c.load = d.load = AttachmentLoad::Load;
        BeginNative(&legacyColor, &legacyDepth, &c, &d, width, height);
    }
    const auto cmd = frames[frameIndex].commands;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, selected);
    const float offset = p.shadow.mode == BuiltinShadowMode::None ? 0 : .5f;
    const VkViewport v{float(view.x) + offset, float(view.y + view.height) + offset,
                       float(view.width),      -float(view.height),
                       view.minDepth,          view.maxDepth};
    const VkRect2D scissor{{0, 0}, {RenderWidth(), RenderHeight()}};
    vkCmdSetViewport(cmd, 0, 1, &v);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, p.stencilReference);
    pipeline = p;
    viewport = view;
    modelReady = true;
    return true;
}
VkSampler VulkanDevice::Sampler(const SamplerDesc& d, bool explicitFx9) {
    // TITAN Xp, NVIDIA Windows 576.88. The FX9 16x sampler's mip transition
    // is a quarter level later on D3D. See the measured mip weights in
    // RHI_MME_RAY_MATERIAL.md. Other anisotropy levels have different curves.
#ifdef _WIN32
    const bool qualifiedDriver = properties.vendorID == 0x10de && properties.deviceID == 0x1b02 &&
                                 properties.driverVersion == 0x90160000;
#else
    constexpr bool qualifiedDriver = false;
#endif
    const bool matchFx9 = qualifiedDriver && explicitFx9 && d.mipmaps && d.maxAnisotropy == 16 &&
                          d.min == SamplerFilter::Anisotropic &&
                          d.mag == SamplerFilter::Anisotropic &&
                          d.mip == SamplerFilter::Anisotropic;
    std::ostringstream key;
    for (auto v : {unsigned(d.min), unsigned(d.mag), unsigned(d.mip), unsigned(d.u), unsigned(d.v),
                   d.maxAnisotropy, unsigned(d.mipmaps), unsigned(matchFx9)})
        key << v << ',';
    auto found = samplers.find(key.str());
    if (found != samplers.end())
        return found->second;
    VkSamplerCreateInfo s{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    s.magFilter = d.mag == SamplerFilter::Point ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    s.minFilter = d.min == SamplerFilter::Point ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    s.mipmapMode = d.mip == SamplerFilter::Point ? VK_SAMPLER_MIPMAP_MODE_NEAREST
                                                 : VK_SAMPLER_MIPMAP_MODE_LINEAR;
    const auto address = [](SamplerAddress mode) {
        return mode == SamplerAddress::Wrap    ? VK_SAMPLER_ADDRESS_MODE_REPEAT
               : mode == SamplerAddress::Clamp ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
                                               : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    };
    s.addressModeU = address(d.u);
    s.addressModeV = address(d.v);
    s.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    s.anisotropyEnable = d.min == SamplerFilter::Anisotropic || d.mag == SamplerFilter::Anisotropic;
    s.maxAnisotropy = float(d.maxAnisotropy);
    s.mipLodBias = matchFx9 ? -.25f : 0.f;
    s.maxLod = d.mipmaps ? VK_LOD_CLAMP_NONE : 0;
    VkSampler out;
    if (!Check(vkCreateSampler(native, &s, nullptr, &out)))
        return VK_NULL_HANDLE;
    samplers.emplace(key.str(), out);
    return out;
}
bool VulkanDevice::BindDraw() {
    if (genericReady)
        return BindGenericDescriptors();
    auto& f = frames[frameIndex];
    if (f.draws >= f.drawCapacity)
        return false;
    VkDescriptorImageInfo images[4]{}, samplerInfo[4]{};
    for (unsigned i = 0; i < 4; ++i) {
        const bool active =
            i == 3 ? pipeline.shadow.mode == BuiltinShadowMode::Material
                   : pipeline.shader.layout.stages[i].role != MaterialTextureRole::None;
        Resource* r = &white;
        if (active) {
            const auto h = i == 3 ? shadow : textures[i];
            r = Find(h);
            if (!r || !r->image || !r->uploaded || r->layout != SampledLayout(*r) ||
                (passes.Description(h) && !passes.CanSample(h)) ||
                (i < 3 && (r->format == VK_FORMAT_R8G8B8A8_SRGB) != pipeline.shader.srgbSample[i]))
                return false;
        }
        images[i].imageView = r->view;
        r->lastUse = issued + 1;
        images[i].imageLayout = SampledLayout(*r);
        SamplerDesc a;
        a.min = a.mag = SamplerFilter::Linear;
        a.mip = SamplerFilter::Point;
        a.u = a.v = SamplerAddress::Clamp;
        if (i < 3 && active)
            a = pipeline.shader.samplers[i];
        samplerInfo[i].sampler = Sampler(a);
        if (!samplerInfo[i].sampler)
            return false;
    }
    detail::ModelConstants constants;
    if (!detail::BuildModelConstants(pipeline, viewport, false, constants))
        return false;
    const auto shadowConstants = detail::BuildBuiltinShadowConstants(pipeline, viewport);
    VkDescriptorBufferInfo buffers[4]{};
    const auto align = std::max<VkDeviceSize>(1, properties.limits.minUniformBufferOffsetAlignment);
    auto uniform = [&](unsigned slot, const auto& data) {
        const auto offset = (f.offset + align - 1) / align * align;
        if (offset + sizeof(data) > f.uniformCapacity)
            return false;
        std::memcpy(static_cast<char*>(f.uniforms.mapped) + offset, &data, sizeof(data));
        buffers[slot] = {f.uniforms.native, offset, sizeof(data)};
        f.offset = offset + sizeof(data);
        return true;
    };
    if (!uniform(0, constants.vertex) || !uniform(1, constants.pixel) ||
        !uniform(2, shadowConstants))
        return false;
    buffers[3] = buffers[2];
    if (pipeline.postProcess.mode != PostProcessMode::None &&
        !uniform(3, detail::BuildPostProcessConstants(pipeline)))
        return false;
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = f.descriptors;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &descriptorLayout;
    VkDescriptorSet set;
    if (!Check(vkAllocateDescriptorSets(native, &alloc, &set)))
        return false;
    VkWriteDescriptorSet writes[8]{};
    for (unsigned i = 0; i < 8; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = set;
        writes[i].descriptorCount = 1;
    }
    for (unsigned i = 0; i < 4; ++i) {
        writes[i].dstBinding = i;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[i].pBufferInfo = &buffers[i];
    }
    writes[4].dstBinding = 4;
    writes[4].descriptorCount = 3;
    writes[4].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[4].pImageInfo = images;
    writes[5].dstBinding = 7;
    writes[5].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[5].pImageInfo = images + 3;
    writes[6].dstBinding = 8;
    writes[6].descriptorCount = 3;
    writes[6].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    writes[6].pImageInfo = samplerInfo;
    writes[7].dstBinding = 11;
    writes[7].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    writes[7].pImageInfo = samplerInfo + 3;
    vkUpdateDescriptorSets(native, 8, writes, 0, nullptr);
    vkCmdBindDescriptorSets(f.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &set,
                            0, nullptr);
    ++f.draws;
    return true;
}
bool VulkanDevice::Draw(NonIndexedDraw d) {
    auto* v = Find(d.vertices);
    const auto stride = ModelVertexStride(pipeline.vertexLayout),
               arity = ModelPrimitiveArity(pipeline.topology);
    if (!Live() || !inFrame || !rendering || !modelReady ||
        !IsCurrentSubmission(Status(), d.submission) || !v || !v->buffer.native || !v->uploaded ||
        v->description.usage != BufferUsage::Vertex ||
        (d.layout && *d.layout != pipeline.vertexLayout) || !stride || !arity || !d.vertexCount ||
        d.vertexCount % arity || d.firstVertex > v->description.size / stride ||
        d.vertexCount > v->description.size / stride - d.firstVertex)
        return false;
    if (!BindDraw())
        return false;
    v->lastUse = issued + 1;
    VkDeviceSize offset = 0;
    const auto cmd = frames[frameIndex].commands;
    vkCmdBindVertexBuffers(cmd, 0, 1, &v->buffer.native, &offset);
    vkCmdDraw(cmd, d.vertexCount, 1, d.firstVertex, 0);
    return true;
}
bool VulkanDevice::DrawIndexed(IndexedDraw d) {
    auto* v = Find(d.vertices);
    auto* i = Find(d.indices);
    const auto stride = ModelVertexStride(d.layout), arity = ModelPrimitiveArity(pipeline.topology);
    if (!Live() || !inFrame || !rendering || !modelReady ||
        !IsCurrentSubmission(Status(), d.submission) || !v || !i || !v->buffer.native ||
        !i->buffer.native || !v->uploaded || !i->uploaded ||
        v->description.usage != BufferUsage::Vertex || i->description.usage != BufferUsage::Index ||
        d.layout != pipeline.vertexLayout || !stride || !arity || !d.indexCount ||
        d.indexCount % arity || !d.vertexCount || d.vertexCount > v->description.size / stride)
        return false;
    const auto step = i->description.indexFormat == IndexFormat::UInt16 ? 2u : 4u;
    if (d.firstIndex > i->indices.size() / step ||
        d.indexCount > i->indices.size() / step - d.firstIndex)
        return false;
    if (!i->indices.IndicesFit(d.firstIndex, d.indexCount, step, d.vertexCount))
        return false;
    if (!BindDraw())
        return false;
    v->lastUse = i->lastUse = issued + 1;
    VkDeviceSize offset = 0;
    const auto cmd = frames[frameIndex].commands;
    vkCmdBindVertexBuffers(cmd, 0, 1, &v->buffer.native, &offset);
    vkCmdBindIndexBuffer(cmd, i->buffer.native, 0,
                         step == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cmd, d.indexCount, 1, d.firstIndex, 0, 0);
    return true;
}

} // namespace
VulkanBundle CreateVulkanOffscreenDevice(std::uint32_t width, std::uint32_t height,
                                         VulkanDriver driver, VulkanOptions options) {
    VulkanBundle result;
    auto device = std::make_unique<VulkanDevice>();
    if (!device->Initialize(width, height, driver, options)) {
        result.creationReason = device->reason;
        result.creationError = device->stats.lastError;
        return result;
    }
    result.adapterName = device->properties.deviceName;
    result.device = std::move(device);
    return result;
}
VulkanStats QueryVulkanStats(Device& device) {
    const auto* native = dynamic_cast<const VulkanDevice*>(&device);
    if (!native)
        return {};
    auto stats = native->stats;
    stats.validationErrors = native->validationErrors.load();
    return stats;
}
bool SetVulkanQueueBlockedForTest(Device& base, bool blocked) {
    auto* d = dynamic_cast<VulkanDevice*>(&base);
    if (!d || !d->Live() || d->chain || d->inFrame || blocked == d->gateBlocked)
        return false;
    if (!blocked) {
        VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
        signal.semaphore = d->testGate;
        signal.value = d->gateValue;
        if (!d->Check(d->vkSignalSemaphore(d->native, &signal)))
            return false;
        d->gateBlocked = false;
        return true;
    }
    if (!d->testGate) {
        VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        info.pNext = &type;
        if (!d->Check(d->vkCreateSemaphore(d->native, &info, nullptr, &d->testGate)))
            return false;
    }
    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = d->testGate;
    wait.value = ++d->gateValue;
    wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.waitSemaphoreInfoCount = 1;
    submit.pWaitSemaphoreInfos = &wait;
    if (!d->Check(d->vkQueueSubmit2(d->queue, 1, &submit, VK_NULL_HANDLE)))
        return false;
    d->gateBlocked = true;
    return true;
}
bool DeferVulkanAcquireForTest(Device& base) {
    auto* d = dynamic_cast<VulkanDevice*>(&base);
    if (!d || !d->Live() || d->inFrame || !d->chain || d->presentable ||
        d->Health() != SurfaceHealth::Ready || d->loseAtAcquire || d->loseAtPresent ||
        d->deferAcquire)
        return false;
    d->deferAcquire = true;
    return true;
}
bool LoseVulkanSurfaceForTest(Device& base, VulkanSurfaceLossPoint point) {
    auto* d = dynamic_cast<VulkanDevice*>(&base);
    if (!d || !d->Live() || d->inFrame || !d->chain || d->presentable ||
        d->Health() != SurfaceHealth::Ready || d->loseAtAcquire || d->loseAtPresent)
        return false;
    if (point == VulkanSurfaceLossPoint::Acquire)
        d->loseAtAcquire = true;
    else if (point == VulkanSurfaceLossPoint::Present)
        d->loseAtPresent = true;
    else
        return false;
    return true;
}
bool ReadVulkanPresentation(Device& device, RgbaImage& out) {
    auto* d = dynamic_cast<VulkanDevice*>(&device);
    if (!d || !d->Live() || d->inFrame || !d->presentable || !d->acquiredImage ||
        !d->swapchainReadback)
        return false;
    auto& r = d->swapImages[d->activeImage];
    RgbaImage next;
    next.width = d->presentation.width;
    next.height = d->presentation.height;
    if (!d->Read(r, next.pixels))
        return false;
    if (r.format == VK_FORMAT_B8G8R8A8_UNORM)
        for (std::size_t i = 0; i < next.pixels.size(); i += 4)
            std::swap(next.pixels[i], next.pixels[i + 2]);
    out = std::move(next);
    return true;
}
VulkanBundle CreateVulkanDevice(const SwapchainDesc& desc, VulkanDriver driver,
                                VulkanOptions options) {
    VulkanBundle result;
    auto device = std::make_unique<VulkanDevice>();
    if (!device->Initialize(desc.width, desc.height, driver, options, &desc)) {
        result.creationReason = device->reason;
        result.creationError = device->stats.lastError;
        return result;
    }
    result.adapterName = device->properties.deviceName;
    result.swapchain = std::make_unique<VulkanSwapchain>(*device);
    result.device = std::move(device);
    return result;
}
} // namespace mikudancestudio::rhi
