#pragma once

#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/rhi_backend.hpp"

namespace mikudancestudio::graphics::detail {

// Synchronous compute only. Use and destroy on the device owner thread, before
// destroying the device. This does not acquire or present a swapchain image.
std::unique_ptr<GraphicsHost> BorrowComputeHost(rhi::Device&, GraphicsDeviceType);
rhi::Handle NativeComputeTexture(GraphicsHost&, ComputeTextureHandle);

} // namespace mikudancestudio::graphics::detail
