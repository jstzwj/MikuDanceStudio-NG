#include "vulkan_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#include <future>
namespace mikudancestudio::rhi::vk_internal {

void VulkanDevice::Barrier(VkCommandBuffer cmd, Resource& r, VkImageLayout layout,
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

bool VulkanDevice::Submit(VkCommandBuffer command, VkSemaphore waitBinary, VkSemaphore signalBinary,
                          ComputeToken computeWaitArg) {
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

bool VulkanDevice::BeginTransfer() {
    if (!Live() || inFrame)
        return false;
    if (transferCompletion) {
        if (PollCompletion({identity, transferCompletion}) == CompletionState::Pending)
            ++stats.transferWaits;
        if (!WaitCompletion({identity, transferCompletion}, 5000))
            return false;
        transferCompletion = 0;
#ifdef _WIN32
        if (exportReady.valid()) {
            exportReady.wait();
            exportReady = {};
            Release(exportBuffer);
        }
#endif
    }
    if (!Check(vkResetCommandPool(native, transferPool, 0)))
        return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    return Check(vkBeginCommandBuffer(transfer, &begin));
}

bool VulkanDevice::FinishTransfer(ComputeToken wait) {
    if (Submit(transfer, VK_NULL_HANDLE, VK_NULL_HANDLE, wait)) {
        transferCompletion = issued;
        if (PollCompletion({identity, issued}) == CompletionState::Pending)
            ++stats.transferWaits;
        if (WaitCompletion({identity, transferCompletion}, 5000))
            return true;
    }
    pending = true;
    return false;
}

unsigned VulkanDevice::RenderWidth() const {
    if (!passes.Active())
        return width;
    const auto& p = passes.Current();
    return passes.Description(PrimaryAttachment(p)->texture)->width;
}

unsigned VulkanDevice::RenderHeight() const {
    if (!passes.Active())
        return height;
    const auto& p = passes.Current();
    return passes.Description(PrimaryAttachment(p)->texture)->height;
}

Resource* VulkanDevice::ActiveColor() {
    return passes.Active() ? (ColorAttachments(passes.Current()).empty()
                                  ? nullptr
                                  : Find(ColorAttachments(passes.Current())[0].texture))
                           : &legacyColor;
}

Resource* VulkanDevice::ActiveDepth() {
    return passes.Active()
               ? (passes.Current().depthStencil ? Find(passes.Current().depthStencil->texture)
                                                : nullptr)
               : &legacyDepth;
}

void VulkanDevice::BeginNative(Resource* color, Resource* depth, const PassAttachment* c,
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
            info.resolveImageView = resolve.attachmentView ? resolve.attachmentView : resolve.view;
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
    if (parallelPass)
        info.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
    vkCmdBeginRendering(cmd, &info);
    rendering = true;
}

bool VulkanDevice::BeginFrame(ClearColor clear) {
    if (!Live() || inFrame || presentable || !legacyColor.image || !std::isfinite(clear.red) ||
        !std::isfinite(clear.green) || !std::isfinite(clear.blue) || !std::isfinite(clear.alpha))
        return false;
    if (!CollectResources())
        return false;
    auto& f = frames[(frameIndex + 1) % FrameCount];
    if (f.completion && PollCompletion({identity, f.completion}) == CompletionState::Pending)
        ++stats.frameWaits;
    if (f.completion && !WaitCompletion({identity, f.completion}, 5000))
        return false;
    for (auto& buffer : f.imports)
        Release(buffer);
    f.imports.clear();
    f.usedPairs = 0;
    parallelPass = false;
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
        const auto result = deferAcquire ? VK_NOT_READY
                            : loseAtAcquire
                                ? VK_ERROR_SURFACE_LOST_KHR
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

bool VulkanDevice::PrepareSecondaries() {
    auto& f = frames[frameIndex];
    if (f.usedPairs == f.secondary.size())
        f.secondary.emplace_back();
    auto& pair = f.secondary[f.usedPairs];
    for (unsigned i = 0; i < 2; ++i) {
        auto& pool = pair.pools[i];
        if (!pool) {
            VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            info.queueFamilyIndex = family;
            if (vkCreateCommandPool(native, &info, nullptr, &pool) != VK_SUCCESS)
                return false;
        } else if (vkResetCommandPool(native, pool, 0) != VK_SUCCESS)
            return false;
        if (!pair.commands[i]) {
            VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            alloc.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
            alloc.commandBufferCount = 1;
            alloc.commandPool = pool;
            if (vkAllocateCommandBuffers(native, &alloc, &pair.commands[i]) != VK_SUCCESS)
                return false;
        }
    }
    ++f.usedPairs;
    batch.clear();
    return true;
}

void VulkanDevice::BindRaster(VkPipeline selected, VkViewport view, unsigned stencil) {
    const VkRect2D scissor{{0, 0}, {RenderWidth(), RenderHeight()}};
    if (parallelPass) {
        recording.pipeline = selected;
        recording.viewport = view;
        recording.scissor = scissor;
        recording.stencil = stencil;
        return;
    }
    const auto cmd = frames[frameIndex].commands;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, selected);
    vkCmdSetViewport(cmd, 0, 1, &view);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, stencil);
}

bool VulkanDevice::ExecuteSecondaries() {
    if (batch.empty())
        return true;
    auto& f = frames[frameIndex];
    const auto& pair = f.secondary[f.usedPairs - 1];
    std::vector<VkFormat> formats;
    for (const auto& color : ColorAttachments(passes.Current()))
        formats.push_back(Find(color.texture)->format);
    VkCommandBufferInheritanceRenderingInfo renderingInfo{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO};
    renderingInfo.colorAttachmentCount = unsigned(formats.size());
    renderingInfo.pColorAttachmentFormats = formats.data();
    if (auto* depth = ActiveDepth())
        renderingInfo.depthAttachmentFormat = renderingInfo.stencilAttachmentFormat = depth->format;
    renderingInfo.rasterizationSamples = static_cast<VkSampleCountFlagBits>(passes.Samples());
    VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
    inheritance.pNext = &renderingInfo;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT |
                  VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    begin.pInheritanceInfo = &inheritance;
    // Descriptor writes and resource transitions have finished on the owner.
    // Each thread now reads an immutable range and touches only its own pool.
    auto record = [&](unsigned lane) {
        auto cmd = pair.commands[lane];
        if (vkBeginCommandBuffer(cmd, &begin) != VK_SUCCESS)
            return false;
        const VkDeviceSize offset = 0;
        for (size_t i = lane * batch.size() / 2; i < (lane + 1) * batch.size() / 2; ++i) {
            const auto& draw = batch[i];
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, draw.pipeline);
            vkCmdSetViewport(cmd, 0, 1, &draw.viewport);
            vkCmdSetScissor(cmd, 0, 1, &draw.scissor);
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, draw.stencil);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, draw.layout, 0, 1,
                                    &draw.descriptors, 0, nullptr);
            vkCmdBindVertexBuffers(cmd, 0, 1, &draw.vertices, &offset);
            if (draw.indices) {
                vkCmdBindIndexBuffer(cmd, draw.indices, 0, draw.indexType);
                vkCmdDrawIndexed(cmd, draw.count, 1, draw.first, 0, 0);
            } else {
                vkCmdDraw(cmd, draw.count, 1, draw.first, 0);
            }
        }
        return vkEndCommandBuffer(cmd) == VK_SUCCESS;
    };
    auto second = std::async(std::launch::async | std::launch::deferred, record, 1u);
    const bool first = record(0);
    if (!second.get() || !first)
        return false;
    vkCmdExecuteCommands(f.commands, 2, pair.commands);
    return true;
}

bool VulkanDevice::BeginRenderPass(const RenderPassDesc& pass) {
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
        ColorAttachments(pass).size() > ShaderFeatures().maxColorAttachments || !passes.Begin(pass))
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
    parallelPass = pass.drawCountHint >= 64 && PrepareSecondaries();
    BeginNative(ActiveColor(), ActiveDepth(), pass.color ? &*pass.color : nullptr,
                pass.depthStencil ? &*pass.depthStencil : nullptr, RenderWidth(), RenderHeight());
    modelReady = false;
    textures = {};
    shadow = {};
    return true;
}

bool VulkanDevice::EndRenderPass() {
    if (!Live() || !inFrame || !passes.Active() || !rendering)
        return false;
    const bool recorded = !parallelPass || ExecuteSecondaries();
    parallelPass = false;
    vkCmdEndRendering(frames[frameIndex].commands);
    rendering = false;
    modelReady = false;
    textures = {};
    shadow = {};
    return passes.End() && recorded;
}

bool VulkanDevice::CopyToFrameOutput(Handle h) {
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
    Barrier(cmd, legacyColor, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {width, height, 1};
    vkCmdCopyImage(cmd, r->image, r->layout, legacyColor.image, legacyColor.layout, 1, &region);
    Barrier(cmd, *r, layout, stage, access);
    modelReady = false;
    legacyInitialized = true;
    return true;
}

bool VulkanDevice::EndFrame() {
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
        Barrier(frame.commands, target, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_NONE,
                VK_ACCESS_2_NONE);
    }
    if (frame.timing)
        vkCmdWriteTimestamp2(frame.commands, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, frame.timing, 1);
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

bool VulkanDevice::Read(Resource& r, std::vector<std::uint8_t>& bytes) {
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
    const VkImageAspectFlags aspect =
        IsDepthStencil(r.texture.format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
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

bool VulkanDevice::GenerateRenderMips(Handle h) {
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

bool VulkanDevice::ReadRenderTexture(Handle h, AttachmentReadback& out) {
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

bool VulkanDevice::ReadModelTarget(RgbaImage& out) {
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

#ifdef _WIN32
bool VulkanDevice::AllocateSharedBuffer(Buffer& buffer, VkDeviceSize size, HANDLE handle) {
    constexpr auto type = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    external.handleTypes = type;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.pNext = &external;
    info.size = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(native, &info, nullptr, &buffer.native) != VK_SUCCESS)
        return false;
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(native, buffer.native, &requirements);
    VkExportMemoryAllocateInfo out{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
    out.handleTypes = type;
    VkImportMemoryWin32HandleInfoKHR in{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    in.handleType = type;
    in.handle = handle;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.buffer = buffer.native;
    dedicated.pNext = handle ? static_cast<void*>(&in) : static_cast<void*>(&out);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.pNext = &dedicated;
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex =
        MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (allocation.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(native, &allocation, nullptr, &buffer.memory) != VK_SUCCESS ||
        vkBindBufferMemory(native, buffer.native, buffer.memory, 0) != VK_SUCCESS) {
        Release(buffer);
        return false;
    }
    TrackAllocation(requirements.size, buffer.allocationBytes);
    return true;
}

void VulkanDevice::TransferOwnership(VkCommandBuffer cmd, const Buffer& buffer, bool acquire) {
    VkBufferMemoryBarrier2 b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    b.buffer = buffer.native;
    b.size = VK_WHOLE_SIZE;
    b.srcQueueFamilyIndex = acquire ? VK_QUEUE_FAMILY_EXTERNAL : family;
    b.dstQueueFamilyIndex = acquire ? family : VK_QUEUE_FAMILY_EXTERNAL;
    if (acquire) {
        b.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        b.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    } else {
        b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
    }
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

std::shared_ptr<const SharedRgbaBuffer> VulkanDevice::ShareRgba(Handle source, unsigned w,
                                                                unsigned h, bool defer) {
    auto* src = Find(source);
    const VkDeviceSize bytes = VkDeviceSize(w) * h * 4;
    if (!sharedRgbaSupported || !Live() || inFrame || !src || !bytes)
        return {};
    const auto* target = passes.Description(source);
    if (target) {
        if (!src->image || !(src->imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
            !passes.CanRead(source) || src->layout == VK_IMAGE_LAYOUT_UNDEFINED ||
            target->format != TextureFormat::Rgba8 || target->samples != 1 || target->width != w ||
            target->height != h)
            return {};
    } else if (!src->buffer.native || src->description.usage != BufferUsage::Storage ||
               bytes > src->description.size) {
        return {};
    }
    auto getHandle = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(
        vkGetDeviceProcAddr(native, "vkGetMemoryWin32HandleKHR"));
    Buffer buffer;
    if (!getHandle || !AllocateSharedBuffer(buffer, bytes, nullptr))
        return {};
    VkMemoryGetWin32HandleInfoKHR info{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
    info.memory = buffer.memory;
    info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    HANDLE handle = nullptr;
    if (getHandle(native, &info, &handle) != VK_SUCCESS) {
        Release(buffer);
        return {};
    }
    auto result = std::make_shared<SharedRgbaBuffer>();
    result->native = std::shared_ptr<void>(handle, CloseHandle);
    result->deviceId = deviceId;
    result->backend = Backend::Vulkan;
    result->width = w;
    result->height = h;
    if (!BeginTransfer()) {
        Release(buffer);
        return {};
    }
    if (target) {
        const auto layout = src->layout;
        const auto stage = src->stage;
        const auto access = src->access;
        Barrier(transfer, *src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {w, h, 1};
        vkCmdCopyImageToBuffer(transfer, src->image, src->layout, buffer.native, 1, &copy);
        Barrier(transfer, *src, layout, stage, access);
    } else {
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.memoryBarrierCount = 1;
        dependency.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(transfer, &dependency);
        VkBufferCopy copy{0, 0, bytes};
        vkCmdCopyBuffer(transfer, src->buffer.native, buffer.native, 1, &copy);
    }
    TransferOwnership(transfer, buffer, false);
    if (defer && target) {
        if (!Submit(transfer, VK_NULL_HANDLE, VK_NULL_HANDLE, {identity, asyncIssued})) {
            failedTransfers.push_back(buffer);
            return {};
        }
        transferCompletion = issued;
        src->lastUse = issued;
        exportBuffer = buffer;
        // Either the consumer or the next producer transfer resolves this
        // once. Capture only immutable Vulkan handles, never the device object.
        exportReady = std::async(std::launch::deferred, [wait = vkWaitSemaphores, device = native,
                                                         semaphore = timeline, value = issued] {
                          VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
                          info.semaphoreCount = 1;
                          info.pSemaphores = &semaphore;
                          info.pValues = &value;
                          return wait(device, &info, 15000000000ull) == VK_SUCCESS;
                      }).share();
        result->ready = exportReady;
        return result;
    }
    if (!FinishTransfer({identity, asyncIssued})) {
        failedTransfers.push_back(buffer);
        return {};
    }
    // The NT handle owns a reference to the completed allocation.
    Release(buffer);
    return result;
}

bool VulkanDevice::CopySharedRgba(const SharedRgbaBuffer& source, Handle destination) {
    auto* d = Find(destination);
    const auto* target = passes.Description(destination);
    if (!sharedRgbaSupported || !Live() || !inFrame || rendering || passes.Active() || !d ||
        !d->image || !(d->imageUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) || !target ||
        source.backend != Backend::Vulkan || !source.native || deviceId != source.deviceId ||
        target->format != TextureFormat::Rgba8 || target->samples != 1 || target->mips != 1 ||
        target->width != source.width || target->height != source.height)
        return false;
    if (source.ready.valid() && !source.ready.get())
        return false;
    auto& frame = frames[frameIndex];
    Buffer buffer;
    if (!AllocateSharedBuffer(buffer, VkDeviceSize(source.width) * source.height * 4,
                              source.native.get()))
        return false;
    frame.imports.push_back(buffer);
    const auto cmd = frame.commands;
    TransferOwnership(cmd, buffer, true);
    Barrier(cmd, *d, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {source.width, source.height, 1};
    vkCmdCopyBufferToImage(cmd, buffer.native, d->image, d->layout, 1, &copy);
    TransferOwnership(cmd, buffer, false);
    Barrier(cmd, *d, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    return passes.MarkInitialized(destination);
}
#endif

bool VulkanDevice::CopyTexture(Handle source, Handle destination) {
    auto* s = Find(source);
    auto* d = Find(destination);
    const auto* target = passes.Description(destination);
    const auto* sourceTarget = passes.Description(source);
    if (!Live() || !inFrame || rendering || passes.Active() || !s || !d || !s->image || !d->image ||
        !target || s == d || !(s->imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        !(d->imageUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        (sourceTarget ? !passes.CanRead(source) : !s->uploaded) ||
        s->layout == VK_IMAGE_LAYOUT_UNDEFINED || s->format != VK_FORMAT_R8G8B8A8_UNORM ||
        d->format != s->format || target->samples != 1 || target->mips != 1 ||
        target->width != s->texture.width || target->height != s->texture.height)
        return false;
    // A storage snapshot may have been written on the separate compute queue.
    // Producer completion alone is not a device-to-device memory dependency.
    if (s->lastAsyncWrite > computeWait.value)
        computeWait = {identity, s->lastAsyncWrite};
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

bool VulkanDevice::ReadBuffer(Handle handle, void* output, std::size_t bytes) {
    auto* resource = Find(handle);
    if (!resource || !output || !bytes || bytes > resource->description.size ||
        resource->description.usage != BufferUsage::Storage)
        return false;
    if (resource->buffer.mapped)
        std::memcpy(output, resource->buffer.mapped, bytes);
    else if (!TransferStorage(resource->buffer, 0, bytes, nullptr, output))
        return false;
    ++stats.readbacks;
    return true;
}

bool VulkanDevice::ReadTexture(Handle handle, void* output, std::size_t rowPitch,
                               std::size_t bytes) {
    auto* resource = Find(handle);
    const auto pixelBytes = resource ? std::size_t(TexturePixelBytes(resource->texture.format)) : 0;
    if (!resource || !resource->image || !resource->texture.storage || !output || !pixelBytes ||
        resource->layout == VK_IMAGE_LAYOUT_UNDEFINED || !resource->texture.width ||
        !resource->texture.height || resource->texture.width > SIZE_MAX / pixelBytes)
        return false;
    // VkBufferImageCopy uses tight rows; rowPitch describes the caller's buffer.
    const std::size_t tightPitch = std::size_t(resource->texture.width) * pixelBytes;
    const auto height = resource->texture.height;
    if (rowPitch < tightPitch || rowPitch > SIZE_MAX / height ||
        bytes < rowPitch * (height - 1) + tightPitch)
        return false;
    Buffer staging;
    if (!AllocateBuffer(tightPitch * height, VK_BUFFER_USAGE_TRANSFER_DST_BIT, staging))
        return false;
    if (!BeginTransfer()) {
        Release(staging);
        return false;
    }
    const auto previousIssued = issued;
    const auto sourceLayout = resource->layout;
    const auto sourceStage = resource->stage;
    const auto sourceAccess = resource->access;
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
    Barrier(transfer, *resource, sourceLayout, sourceStage, sourceAccess);
    if (!FinishTransfer({identity, resource->lastAsyncWrite})) {
        if (issued != previousIssued)
            resource->lastUse = (std::max)(resource->lastUse, issued);
        failedTransfers.push_back(staging);
        return false;
    }
    for (unsigned y = 0; y < height; ++y)
        std::memcpy(static_cast<std::uint8_t*>(output) + std::size_t(y) * rowPitch,
                    static_cast<const std::uint8_t*>(staging.mapped) + std::size_t(y) * tightPitch,
                    tightPitch);
    Release(staging);
    ++stats.readbacks;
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
    if (parallelPass) {
        recording.layout = genericPipelineLayout;
        recording.descriptors = set;
    } else
        vkCmdBindDescriptorSets(f.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, genericPipelineLayout,
                                0, 1, &set, 0, nullptr);
    ++f.draws;
    return true;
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
    if (parallelPass) {
        recording.layout = pipelineLayout;
        recording.descriptors = set;
    } else
        vkCmdBindDescriptorSets(f.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1,
                                &set, 0, nullptr);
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
    if (parallelPass) {
        recording.vertices = v->buffer.native;
        recording.indices = VK_NULL_HANDLE;
        recording.first = d.firstVertex;
        recording.count = d.vertexCount;
        batch.push_back(recording);
        return true;
    }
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
    if (parallelPass) {
        recording.vertices = v->buffer.native;
        recording.indices = i->buffer.native;
        recording.indexType = step == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
        recording.first = d.firstIndex;
        recording.count = d.indexCount;
        batch.push_back(recording);
        return true;
    }
    VkDeviceSize offset = 0;
    const auto cmd = frames[frameIndex].commands;
    vkCmdBindVertexBuffers(cmd, 0, 1, &v->buffer.native, &offset);
    vkCmdBindIndexBuffer(cmd, i->buffer.native, 0,
                         step == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cmd, d.indexCount, 1, d.firstIndex, 0, 0);
    return true;
}

} // namespace mikudancestudio::rhi::vk_internal
