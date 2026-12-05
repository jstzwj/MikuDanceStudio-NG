#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_d3d11.hpp"
#include "mikudancestudio/rhi_d3d12.hpp"
#include "mikudancestudio/rhi_vulkan.hpp"
#include "mikudancestudio/rhi_metal.hpp"
namespace mikudancestudio::rhi {
Backend DefaultBackend() {
#ifdef MIKUDANCESTUDIO_RHI_METAL
    return Backend::Metal;
#elif defined(MIKUDANCESTUDIO_RHI_D3D11)
    // Windows supplies DX11; a Vulkan SDK at build time does not imply that
    // the user's machine has a Vulkan driver installed.
    return Backend::D3D11;
#elif defined(MIKUDANCESTUDIO_RHI_VULKAN)
    return Backend::Vulkan;
#else
    return Backend::D3D11;
#endif
}
bool BackendAvailable(Backend backend) {
    switch (backend) {
    case Backend::Null:
        return true;
#ifdef MIKUDANCESTUDIO_RHI_METAL
    case Backend::Metal:
        return true;
#endif
#ifdef MIKUDANCESTUDIO_RHI_VULKAN
    case Backend::Vulkan:
        return true;
#endif
#ifdef MIKUDANCESTUDIO_RHI_D3D11
    case Backend::D3D11:
        return true;
#endif
#ifdef MIKUDANCESTUDIO_RHI_D3D12
    case Backend::D3D12:
        return true;
#endif
    default:
        return false;
    }
}
BackendDevice CreateBackendDevice(const SwapchainDesc& desc, const BackendOptions& options) {
    BackendDevice result;
    if (options.surface && (!ValidWindowSurface(*options.surface) ||
                            options.surface->window.system != desc.window.system ||
                            options.surface->window.handle != desc.window.handle)) {
        result.reason = "invalid_window_surface";
        return result;
    }
    if (options.driver != BackendDriver::Hardware && options.driver != BackendDriver::Software) {
        result.reason = "invalid_driver";
        return result;
    }
    switch (options.backend) {
    case Backend::Null:
        result.device = CreateNullDevice();
        result.adapter = "Null";
        break;
#ifdef MIKUDANCESTUDIO_RHI_METAL
    case Backend::Metal:
        result = CreateMetalDevice(desc, options);
        break;
#endif
#ifdef MIKUDANCESTUDIO_RHI_D3D11
    case Backend::D3D11: {
        auto native = CreateD3D11Device(
            desc,
            options.driver == BackendDriver::Software ? D3D11Driver::Warp : D3D11Driver::Hardware,
            options.model);
        result.device = std::move(native.device);
        result.swapchain = std::move(native.swapchain);
        result.reason = std::move(native.creationReason);
        result.adapter = std::move(native.adapterName);
        result.nativeError = native.creationError;
        break;
    }
#endif
#ifdef MIKUDANCESTUDIO_RHI_D3D12
    case Backend::D3D12: {
        auto native = CreateD3D12Device(
            desc,
            options.driver == BackendDriver::Software ? D3D12Driver::Warp : D3D12Driver::Hardware,
            {options.model, options.debugLayer});
        result.device = std::move(native.device);
        result.swapchain = std::move(native.swapchain);
        result.reason = std::move(native.creationReason);
        result.adapter = std::move(native.adapterName);
        result.nativeError = native.creationError;
        break;
    }
#endif
#ifdef MIKUDANCESTUDIO_RHI_VULKAN
    case Backend::Vulkan: {
        auto surface =
            options.surface ? CreateVulkanSurface(options.surface, result.reason) : nullptr;
        if (options.surface && !surface)
            return result;
        auto native = CreateVulkanDevice(
            desc,
            options.driver == BackendDriver::Software ? VulkanDriver::Software
                                                      : VulkanDriver::Hardware,
            {options.model, options.debugLayer, options.vulkanLibrary, surface, options.profiling});
        result.device = std::move(native.device);
        result.swapchain = std::move(native.swapchain);
        result.reason = std::move(native.creationReason);
        result.adapter = std::move(native.adapterName);
        result.nativeError = native.creationError;
        break;
    }
#endif
    default:
        result.reason = "backend_not_built";
        break;
    }
    if (result.device)
        result.device->presentationHost_ = options.surface;
    return result;
}
OffscreenBackendDevice CreateOffscreenBackendDevice(std::uint32_t width, std::uint32_t height,
                                                    const BackendOptions& options) {
    OffscreenBackendDevice result;
    if (options.driver != BackendDriver::Hardware && options.driver != BackendDriver::Software) {
        result.reason = "invalid_driver";
        return result;
    }
    switch (options.backend) {
    case Backend::Null:
        result.device = CreateNullDevice();
        result.adapter = "Null";
        break;
#ifdef MIKUDANCESTUDIO_RHI_METAL
    case Backend::Metal:
        return CreateMetalOffscreenDevice(width, height, options);
#endif
#ifdef MIKUDANCESTUDIO_RHI_D3D11
    case Backend::D3D11: {
        auto native = CreateD3D11OffscreenDevice(
            width, height,
            options.driver == BackendDriver::Software ? D3D11Driver::Warp : D3D11Driver::Hardware,
            options.model);
        result.device = std::move(native.device);
        result.reason = std::move(native.creationReason);
        result.adapter = std::move(native.adapterName);
        result.nativeError = native.creationError;
        break;
    }
#endif
#ifdef MIKUDANCESTUDIO_RHI_D3D12
    case Backend::D3D12: {
        auto native = CreateD3D12OffscreenDevice(
            width, height,
            options.driver == BackendDriver::Software ? D3D12Driver::Warp : D3D12Driver::Hardware,
            {options.model, options.debugLayer});
        result.device = std::move(native.device);
        result.reason = std::move(native.creationReason);
        result.adapter = std::move(native.adapterName);
        result.nativeError = native.creationError;
        break;
    }
#endif
#ifdef MIKUDANCESTUDIO_RHI_VULKAN
    case Backend::Vulkan: {
        auto native = CreateVulkanOffscreenDevice(
            width, height,
            options.driver == BackendDriver::Software ? VulkanDriver::Software
                                                      : VulkanDriver::Hardware,
            {options.model, options.debugLayer, options.vulkanLibrary, {}, options.profiling});
        result.device = std::move(native.device);
        result.reason = std::move(native.creationReason);
        result.adapter = std::move(native.adapterName);
        result.nativeError = native.creationError;
        break;
    }
#endif
    default:
        result.reason = "backend_not_built";
        break;
    }
    return result;
}
bool ReadBackendPresentation(Backend backend, Device& device, RgbaImage& image) {
    switch (backend) {
#ifdef MIKUDANCESTUDIO_RHI_METAL
    case Backend::Metal:
        return ReadMetalPresentation(device, image);
#endif
#ifdef MIKUDANCESTUDIO_RHI_VULKAN
    case Backend::Vulkan:
        return ReadVulkanPresentation(device, image);
#endif
#ifdef MIKUDANCESTUDIO_RHI_D3D11
    case Backend::D3D11:
        return ReadD3D11Swapchain(device, image);
#endif
#ifdef MIKUDANCESTUDIO_RHI_D3D12
    case Backend::D3D12:
        return ReadD3D12Swapchain(device, image);
#endif
    default:
        return false;
    }
}
}
