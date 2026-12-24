#include "vulkan_internal.hpp"
#include "rhi_builtin_spirv.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <sstream>

namespace mikudancestudio::rhi::vk_internal {
namespace {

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

} // namespace

RasterCapabilities VulkanDevice::RasterFeatures() const {
    return {wireframeSupported};
}

ShaderCapabilities VulkanDevice::ShaderFeatures() const {
    auto caps = GraphicsShaderProfile(detail::RuntimeSpirvCompilerAvailable(), true);
    caps.maxConstantBytes =
        (std::min)(caps.maxConstantBytes, properties.limits.maxUniformBufferRange);
    caps.constantAlignment =
        unsigned((std::max)(VkDeviceSize(1), properties.limits.minUniformBufferOffsetAlignment));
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

TextureFormatCapabilities VulkanDevice::FormatFeatures(TextureFormat f) const {
    if (!physical || (!TexturePixelBytes(f) && f != TextureFormat::DepthStencil))
        return {};
    VkFormatProperties data{};
    vkGetPhysicalDeviceFormatProperties(physical, Format(f), &data);
    const auto flags = data.optimalTilingFeatures;
    const bool depth = IsDepthStencil(f);
    VkImageFormatProperties image{};
    const auto usage =
        depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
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

Capabilities VulkanDevice::Features() const {
    return {true,
            true,
            true,
            true,
            true,
            asyncComputeSupported,
            rayQuerySupported,
            properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU,
            shaderInt64AtomicsEnabled,
            shaderFloat16StorageEnabled};
}

RenderTargetLimits VulkanDevice::TargetLimits() const {
    return {(std::min)({16384u, properties.limits.maxImageDimension2D,
                        properties.limits.maxFramebufferWidth}),
            (std::min)({16384u, properties.limits.maxImageDimension2D,
                        properties.limits.maxFramebufferHeight})};
}

DeviceStatus VulkanDevice::Status() const {
    return {identity, epoch,
            lost     ? DeviceState::Removed
            : Live() ? DeviceState::Ready
                     : DeviceState::ResetPending};
}

ResourceLifecycleCapabilities VulkanDevice::ResourceLifecycleFeatures() const {
    return {true, true, true, false, false};
}

ModelCapabilities VulkanDevice::ModelFeatures() const {
    return {true, true, true, true, true, true, true, false, true, true, bool(chain), MaxDraws};
}

bool VulkanDevice::ReserveFrameResources(std::uint32_t draws, std::uint64_t constantBytes) {
    if (draws > MaxDraws || constantBytes > MaxUniformBytes || inFrame || !Live())
        return false;
    while (requiredDraws < draws)
        requiredDraws *= 2;
    while (requiredUniforms < constantBytes)
        requiredUniforms *= 2;
    return true;
}

bool VulkanDevice::AllocateDrawDescriptors(unsigned capacity, VkDescriptorPool& output) {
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

VulkanDevice::~VulkanDevice() {
    if (native) {
        if (gateBlocked) {
            VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
            signal.semaphore = testGate;
            signal.value = gateValue;
            vkSignalSemaphore(native, &signal);
        }
        if (vkDeviceWaitIdle)
            vkDeviceWaitIdle(native);
#ifdef _WIN32
        // Resolve any deferred wait while its timeline and loader are alive.
        if (exportReady.valid())
            exportReady.wait();
        Release(exportBuffer);
#endif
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
            for (auto& buffer : f.imports)
                Release(buffer);
            if (f.timing)
                vkDestroyQueryPool(native, f.timing, nullptr);
            if (f.acquired)
                vkDestroySemaphore(native, f.acquired, nullptr);
            Release(f.uniforms);
            if (f.descriptors)
                vkDestroyDescriptorPool(native, f.descriptors, nullptr);
            for (auto& pair : f.secondary)
                for (auto pool : pair.pools)
                    if (pool)
                        vkDestroyCommandPool(native, pool, nullptr);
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
        if (computeTiming)
            vkDestroyQueryPool(native, computeTiming, nullptr);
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
        for (auto module : {modelVs, modelUvVs, colorVs, modelPs, shadowVs, shadowUvVs, outlineVs,
                            shadowPs, shadowDepthPs, postVs, postPs})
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

void VulkanDevice::Release(Buffer& b) {
    stats.allocatedBytes -= b.allocationBytes;
    if (b.mapped)
        vkUnmapMemory(native, b.memory);
    if (b.native)
        vkDestroyBuffer(native, b.native, nullptr);
    if (b.memory)
        vkFreeMemory(native, b.memory, nullptr);
    b = {};
}

void VulkanDevice::Release(Resource& r) {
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

unsigned VulkanDevice::MemoryType(unsigned bits, VkMemoryPropertyFlags flags) const {
    for (unsigned i = 0; i < memoryProperties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memoryProperties.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    return UINT32_MAX;
}

void VulkanDevice::TrackAllocation(VkDeviceSize bytes, VkDeviceSize& allocationBytes) {
    allocationBytes = bytes;
    stats.allocatedBytes += bytes;
    stats.peakAllocatedBytes = (std::max)(stats.peakAllocatedBytes, stats.allocatedBytes);
}

bool VulkanDevice::AllocateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Buffer& out,
                                  bool deviceLocal) {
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
    const auto type = MemoryType(requirements.memoryTypeBits,
                                 deviceLocal ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                                             : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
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
        (!deviceLocal &&
         !Check(vkMapMemory(native, out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped)))) {
        Release(out);
        return false;
    }
    ++stats.bufferAllocations;
    return true;
}

bool VulkanDevice::AllocateImage(unsigned w, unsigned h, VkFormat format, unsigned mips,
                                 VkImageUsageFlags usage, Resource& out, unsigned samples) {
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
    out.imageUsage = usage;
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
    const auto type = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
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

CompletionToken VulkanDevice::SignalCompletion() {
    return Live() && !inFrame && issued ? CompletionToken{identity, issued} : CompletionToken{};
}

CompletionState VulkanDevice::PollCompletion(CompletionToken token) {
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

bool VulkanDevice::WaitCompletion(CompletionToken token, std::uint32_t timeout) {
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

bool VulkanDevice::CollectTimings(std::uint64_t completed, bool wait) {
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
        stats.gpuNanoseconds +=
            std::uint64_t(double((ticks[1] - ticks[0]) & mask) * properties.limits.timestampPeriod);
        ++stats.gpuFrames;
        frame.timingCompletion = 0;
    }
    return true;
}

bool VulkanDevice::CollectResources(bool waitTimings) {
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

bool VulkanDevice::Idle() {
    if (!issued)
        return true;
    if (PollCompletion({identity, issued}) == CompletionState::Pending)
        ++stats.idleWaits;
    return WaitCompletion({identity, issued}, 5000);
}

bool VulkanDevice::PrepareForReset() {
    if (!Live() || inFrame || !Idle())
        return false;
    pending = true;
    resetPrepared = true;
    ++epoch;
    passes.InvalidateContents();
    legacyInitialized = false;
    return true;
}

bool VulkanDevice::RestoreAfterReset() {
    if (!native || lost || !pending || !resetPrepared || inFrame)
        return false;
    pending = false;
    resetPrepared = false;
    return true;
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
#if defined(MDS_VULKAN_SHARC_FEATURES) && MDS_VULKAN_SHARC_FEATURES
    // These core features are optional and independent of inline ray query.
    // Enable each complete pair; missing features do not affect device selection.
    VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan11Features shaderProbe11{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features shaderProbe12{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 probe{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    probe.pNext = &shaderProbe11;
    shaderProbe11.pNext = &shaderProbe12;
    vkGetPhysicalDeviceFeatures2(physical, &probe);
    features.shaderInt64 = f12.shaderBufferInt64Atomics =
        probe.features.shaderInt64 && shaderProbe12.shaderBufferInt64Atomics;
    f12.shaderFloat16 = f11.storageBuffer16BitAccess =
        shaderProbe12.shaderFloat16 && shaderProbe11.storageBuffer16BitAccess;
    if (f11.storageBuffer16BitAccess) {
        f11.pNext = &f12;
        device.pNext = &f11;
    }
#endif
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
#ifdef _WIN32
    if (hasExtension(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME)) {
        VkPhysicalDeviceExternalBufferInfo info{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO};
        info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkExternalBufferProperties external{VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
        vkGetPhysicalDeviceExternalBufferProperties(physical, &info, &external);
        constexpr auto required =
            VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
        sharedRgbaSupported =
            (external.externalMemoryProperties.externalMemoryFeatures & required) == required;
        if (sharedRgbaSupported) {
            enabledDeviceExtensions.push_back(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
            VkPhysicalDeviceIDProperties ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
            VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            props.pNext = &ids;
            vkGetPhysicalDeviceProperties2(physical, &props);
            std::copy_n(ids.deviceUUID, deviceId.size(), deviceId.begin());
        }
    }
#endif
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
            asScratchAlignment = (std::max)(std::uint32_t(16),
                                            asProps.minAccelerationStructureScratchOffsetAlignment);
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
#if defined(MDS_VULKAN_SHARC_FEATURES) && MDS_VULKAN_SHARC_FEATURES
    shaderInt64AtomicsEnabled = f12.shaderBufferInt64Atomics != VK_FALSE;
    shaderFloat16StorageEnabled = f12.shaderFloat16 != VK_FALSE;
#endif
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
        vkCreateAccelerationStructureKHR = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(
            vkGetDeviceProcAddr(native, "vkCreateAccelerationStructureKHR"));
        vkDestroyAccelerationStructureKHR = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(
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

} // namespace mikudancestudio::rhi::vk_internal

namespace mikudancestudio::rhi {

VulkanBundle CreateVulkanOffscreenDevice(std::uint32_t width, std::uint32_t height,
                                         VulkanDriver driver, VulkanOptions options) {
    VulkanBundle result;
    auto device = std::make_unique<vk_internal::VulkanDevice>();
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
    const auto* native = dynamic_cast<const vk_internal::VulkanDevice*>(&device);
    if (!native)
        return {};
    auto stats = native->stats;
    stats.validationErrors = native->validationErrors.load();
    return stats;
}

bool SetVulkanQueueBlockedForTest(Device& base, bool blocked) {
    auto* d = dynamic_cast<vk_internal::VulkanDevice*>(&base);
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

VulkanBundle CreateVulkanDevice(const SwapchainDesc& desc, VulkanDriver driver,
                                VulkanOptions options) {
    VulkanBundle result;
    auto device = std::make_unique<vk_internal::VulkanDevice>();
    if (!device->Initialize(desc.width, desc.height, driver, options, &desc)) {
        result.creationReason = device->reason;
        result.creationError = device->stats.lastError;
        return result;
    }
    result.adapterName = device->properties.deviceName;
    result.swapchain = std::make_unique<vk_internal::VulkanSwapchain>(*device);
    result.device = std::move(device);
    return result;
}

} // namespace mikudancestudio::rhi
