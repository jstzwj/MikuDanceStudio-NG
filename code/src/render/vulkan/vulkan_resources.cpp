#include "vulkan_internal.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <sstream>

namespace mikudancestudio::rhi::vk_internal {

Handle VulkanDevice::Insert(Resource&& r) {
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

Resource* VulkanDevice::Find(Handle h) {
    return h.device == identity && h.index < resources.size() && resources[h.index].alive &&
                   resources[h.index].generation == h.generation
               ? &resources[h.index]
               : nullptr;
}

Handle VulkanDevice::CreateBuffer(BufferDesc d, const void* initial) {
    if (!Live() || inFrame || !d.size || d.size > UINT32_MAX ||
        (d.usage != BufferUsage::Vertex && d.usage != BufferUsage::Index &&
         d.usage != BufferUsage::Uniform && d.usage != BufferUsage::Storage) ||
        (d.usage == BufferUsage::Index && d.indexFormat != IndexFormat::UInt16 &&
         d.indexFormat != IndexFormat::UInt32))
        return {};
    Resource r;
    r.description = d;
    const auto usage = d.usage == BufferUsage::Vertex  ? VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
                       : d.usage == BufferUsage::Index ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT
                       : d.usage == BufferUsage::Storage
                           ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT
                           : VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    const bool local =
        d.usage == BufferUsage::Storage && d.preferDeviceLocal &&
        AllocateBuffer(d.size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, r.buffer, true);
    if (!local && !AllocateBuffer(d.size, usage, r.buffer))
        return {};
    if (initial) {
        if (local) {
            if (!TransferStorage(r.buffer, 0, d.size, initial, nullptr)) {
                if (pending)
                    failedTransfers.push_back(r.buffer);
                else
                    Release(r.buffer);
                return {};
            }
        } else {
            std::memcpy(r.buffer.mapped, initial, d.size);
        }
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

bool VulkanDevice::Upload(Handle h, std::size_t offset, const void* data, std::size_t size) {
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
    if (r->buffer.mapped)
        std::memcpy(static_cast<char*>(r->buffer.mapped) + offset, data, size);
    else if (!TransferStorage(r->buffer, offset, size, data, nullptr))
        return false;
    if (!r->indices.empty())
        std::memcpy(r->indices.data() + offset, data, size);
    r->indices.Seal();
    r->uploaded = true;
    ++stats.resourceUploads;
    stats.bufferUploadBytes += size;
    return true;
}

bool VulkanDevice::TransferStorage(Buffer& buffer, std::size_t offset, std::size_t size,
                                   const void* upload, void* readback) {
    Buffer staging;
    const auto usage = upload ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (!AllocateBuffer(size, usage, staging))
        return false;
    if (upload)
        std::memcpy(staging.mapped, upload, size);
    bool ok = BeginTransfer();
    if (ok) {
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.memoryBarrierCount = 1;
        dependency.pMemoryBarriers = &barrier;
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.dstAccessMask =
            upload ? VK_ACCESS_2_TRANSFER_WRITE_BIT : VK_ACCESS_2_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier2(transfer, &dependency);
        const VkBufferCopy region{upload ? 0 : offset, upload ? offset : 0, size};
        vkCmdCopyBuffer(transfer, upload ? staging.native : buffer.native,
                        upload ? buffer.native : staging.native, 1, &region);
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask =
            upload ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_2_HOST_BIT;
        barrier.dstAccessMask = upload ? VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT
                                       : VK_ACCESS_2_HOST_READ_BIT;
        vkCmdPipelineBarrier2(transfer, &dependency);
        ok = FinishTransfer({identity, asyncIssued});
    }
    if (ok && readback)
        std::memcpy(readback, staging.mapped, size);
    if (!ok && pending)
        failedTransfers.push_back(staging);
    else
        Release(staging);
    return ok;
}

bool VulkanDevice::UploadImage(Resource& r, const ModelTextureData& data) {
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

Handle VulkanDevice::CreateModelTexture(const ModelTextureData& data) {
    if (!Live() || inFrame || data.levels.empty() || data.levels.size() > 15 || data.generateMips)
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
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                           (data.srgb ? 0 : VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
                       r))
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

Handle VulkanDevice::CreateTexture(TextureDesc d) {
    const bool allowedStorageFormat =
        d.storage && (d.format == TextureFormat::Rgba8 || d.format == TextureFormat::Rgba16Float ||
                      d.format == TextureFormat::R32Float);
    if (!Live() || inFrame || !d.width || !d.height || d.width > 4096 || d.height > 4096 ||
        (!allowedStorageFormat && d.format != TextureFormat::Rgba8) ||
        d.mips != TextureDesc::Mips::SingleLevel)
        return {};
    Resource r;
    r.texture = d;
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                    (d.storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    if (!AllocateImage(d.width, d.height, Format(d.format), 1, usage, r))
        return {};
    if (d.storage)
        r.uploaded = true;
    return Insert(std::move(r));
}

bool VulkanDevice::UploadTexture(Handle h, TexturePixels data) {
    auto* r = Find(h);
    if (!Live() || inFrame || !r || !r->image || passes.Description(h) || !data.data ||
        r->mips != 1 || data.rowPitch < std::size_t(r->texture.width) * 4 ||
        data.rowPitch > SIZE_MAX / r->texture.height ||
        data.bytes < data.rowPitch * (r->texture.height - 1) + std::size_t(r->texture.width) * 4)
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

Handle VulkanDevice::CreateRenderTexture(const RenderTextureDesc& d) {
    if (!Live() || inFrame || !QueryShaderTextureSupport(*this, d))
        return {};
    const bool depth = IsDepthStencil(d.format);
    VkImageUsageFlags usage =
        depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (d.access & unsigned(TextureAccess::Sampled))
        usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (d.access & unsigned(TextureAccess::CopySource))
        usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (d.format == TextureFormat::Rgba8 && d.samples == 1)
        usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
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

bool VulkanDevice::Destroy(Handle h) {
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

bool VulkanDevice::EnsureModelTarget(const HistoryDesc& d) {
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

bool VulkanDevice::EnsurePresentationTarget(const HistoryDesc& d) {
    if (!chain || retired || d.width != presentation.width || d.height != presentation.height ||
        !EnsureModelTarget(d))
        return false;
    presentationOutput = true;
    return true;
}

bool VulkanDevice::MarkTargetInitialized(Handle h) {
    if (!Live() || inFrame || !Find(h))
        return false;
    return passes.MarkInitialized(h);
}

bool VulkanDevice::SetFixedPipeline(FixedPipelineState) {
    genericReady = genericBound = false;
    modelReady = false;
    return false;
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
    const VkViewport nativeView{float(view.x),     float(view.y + view.height),
                                float(view.width), -float(view.height),
                                view.minDepth,     view.maxDepth};
    BindRaster(selected, nativeView, adapter.stencilReference);
    pipeline = adapter;
    viewport = view;
    genericPipeline = p;
    genericReady = modelReady = true;
    genericError.clear();
    return true;
}

bool VulkanDevice::BindShaderResources(const ShaderResourceBindings& values) {
    genericBound = false;
    if (!Live() || !inFrame || !modelReady || !genericReady)
        return false;
    const auto result = ValidateShaderBindings(genericPipeline, values, [&](Handle h) {
        const auto* r = Find(h);
        const auto* t = passes.Description(h);
        return ShaderTextureInfo{r && bool(r->image), r && r->uploaded,
                                 r && (t ? passes.CanSample(h) : r->uploaded),
                                 r && r->format == VK_FORMAT_R8G8B8A8_SRGB,
                                 t ? t->format : (r ? r->texture.format : TextureFormat::Rgba8)};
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
    const float offset = p.shadow.mode == BuiltinShadowMode::None ? 0 : .5f;
    const VkViewport v{float(view.x) + offset, float(view.y + view.height) + offset,
                       float(view.width),      -float(view.height),
                       view.minDepth,          view.maxDepth};
    BindRaster(selected, v, p.stencilReference);
    pipeline = p;
    viewport = view;
    modelReady = true;
    return true;
}

bool VulkanDevice::BindTexture(std::uint32_t slot, Handle h) {
    if (genericReady)
        return false;
    auto* r = Find(h);
    if (!Live() || !inFrame || !modelReady || slot >= 3 ||
        pipeline.shader.layout.stages[slot].role == MaterialTextureRole::None || !r || !r->image ||
        !r->uploaded || (passes.Description(h) && !passes.CanSample(h)))
        return false;
    textures[slot] = h;
    return true;
}

bool VulkanDevice::BindShadowTexture(Handle h) {
    const auto* d = passes.Description(h);
    if (!Live() || !inFrame || !modelReady || pipeline.shadow.mode != BuiltinShadowMode::Material ||
        !Find(h) || !d || (d->format != TextureFormat::R32Float && !IsDepthStencil(d->format)) ||
        !passes.CanSample(h))
        return false;
    shadow = h;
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

} // namespace mikudancestudio::rhi::vk_internal
