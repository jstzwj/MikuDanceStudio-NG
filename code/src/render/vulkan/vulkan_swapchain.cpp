#include "vulkan_internal.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace mikudancestudio::rhi::vk_internal {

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

VulkanSwapchain::VulkanSwapchain(VulkanDevice& native) : device(native) {}

VulkanSwapchain::~VulkanSwapchain() { Retire(); }

SwapchainDesc VulkanSwapchain::Description() const { return device.presentation; }

SwapchainSupport VulkanSwapchain::Query(const SwapchainDesc& d) const {
    SwapchainSupport s;
    if (device.retired || device.lost || device.Health() == SurfaceHealth::Removed ||
        !device.ValidSurface(d))
        return s;
    VkSurfaceCapabilitiesKHR caps{};
    if (device.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device.physical, device.surface, &caps) !=
            VK_SUCCESS ||
        !(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        !(caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ||
        d.width < caps.minImageExtent.width || d.width > caps.maxImageExtent.width ||
        d.height < caps.minImageExtent.height || d.height > caps.maxImageExtent.height)
        return s;
    unsigned count = 0;
    if (device.vkGetPhysicalDeviceSurfacePresentModesKHR(device.physical, device.surface, &count,
                                                         nullptr) != VK_SUCCESS)
        return s;
    std::vector<VkPresentModeKHR> modes(count);
    if (device.vkGetPhysicalDeviceSurfacePresentModesKHR(device.physical, device.surface, &count,
                                                         modes.data()) != VK_SUCCESS)
        return s;
    const auto mode =
        d.present == PresentMode::VSync ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_IMMEDIATE_KHR;
    if (std::find(modes.begin(), modes.end(), mode) == modes.end())
        return s;
    s.supported = s.resize = s.reset = s.controllerOwnsReset = true;
    s.qualityLevels = 1;
    return s;
}

SurfaceHealth VulkanSwapchain::Health() const { return device.Health(); }

std::int64_t VulkanSwapchain::LastNativeError() const { return device.stats.lastError; }

RebuildResult VulkanSwapchain::Rebuild(const SwapchainDesc& d, RebuildReason reason) {
    return reason == RebuildReason::DeviceReplacement ? RebuildResult::ReplacementRequired
                                                      : device.RebuildSurface(d);
}

bool VulkanSwapchain::WaitIdle() {
    if (device.retired || device.lost)
        return true;
    if (device.inFrame || !device.native || !device.vkDeviceWaitIdle)
        return false;
    return device.Check(device.vkDeviceWaitIdle(device.native));
}

bool VulkanSwapchain::Retire() {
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

} // namespace mikudancestudio::rhi::vk_internal

namespace mikudancestudio::rhi {

bool DeferVulkanAcquireForTest(Device& base) {
    auto* d = dynamic_cast<vk_internal::VulkanDevice*>(&base);
    if (!d || !d->Live() || d->inFrame || !d->chain || d->presentable ||
        d->Health() != SurfaceHealth::Ready || d->loseAtAcquire || d->loseAtPresent ||
        d->deferAcquire)
        return false;
    d->deferAcquire = true;
    return true;
}

bool LoseVulkanSurfaceForTest(Device& base, VulkanSurfaceLossPoint point) {
    auto* d = dynamic_cast<vk_internal::VulkanDevice*>(&base);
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
    auto* d = dynamic_cast<vk_internal::VulkanDevice*>(&device);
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

} // namespace mikudancestudio::rhi
