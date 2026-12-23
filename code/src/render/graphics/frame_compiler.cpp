#include "frame_compiler.hpp"
#include "mikudancestudio/rhi_post_process.hpp"
#include "mikudancestudio/rhi_model_pipeline.hpp"
#include <algorithm>
#include <map>
#include <optional>

namespace mikudancestudio::graphics::detail {
namespace {

rhi::AttachmentLoad MapLoad(LoadOp load) {
    switch (load) {
    case LoadOp::Load:
        return rhi::AttachmentLoad::Load;
    case LoadOp::Clear:
        return rhi::AttachmentLoad::Clear;
    case LoadOp::Discard:
        return rhi::AttachmentLoad::Discard;
    }
    return rhi::AttachmentLoad::Clear;
}

rhi::AttachmentStore MapStore(StoreOp store) {
    return store == StoreOp::Store ? rhi::AttachmentStore::Store : rhi::AttachmentStore::Discard;
}

rhi::ClearColor MapClear(Color color) {
    return {color.r, color.g, color.b, color.a};
}

rhi::VertexLayout MapVertexLayout(VertexLayout layout) {
    switch (layout) {
    case VertexLayout::PositionColor:
        return rhi::VertexLayout::PositionColor;
    case VertexLayout::PositionNormalUv:
        return rhi::VertexLayout::PositionNormalUv;
    case VertexLayout::PositionNormalUv1:
        return rhi::VertexLayout::PositionNormalUv1;
    case VertexLayout::PositionNormalUv2:
        return rhi::VertexLayout::PositionNormalUv2;
    case VertexLayout::PositionNormalUv3:
        return rhi::VertexLayout::PositionNormalUv3;
    case VertexLayout::PositionNormalUv4:
        return rhi::VertexLayout::PositionNormalUv4;
    }
    return rhi::VertexLayout::PositionColor;
}

rhi::IndexFormat MapIndexFormat(IndexFormat format) {
    return format == IndexFormat::UInt16 ? rhi::IndexFormat::UInt16 : rhi::IndexFormat::UInt32;
}

rhi::BatchCull MapCull(CullMode cull) {
    switch (cull) {
    case CullMode::None:
        return rhi::BatchCull::None;
    case CullMode::Clockwise:
        return rhi::BatchCull::Clockwise;
    case CullMode::CounterClockwise:
        return rhi::BatchCull::CounterClockwise;
    }
    return rhi::BatchCull::None;
}

rhi::BlendFactor MapBlend(BlendFactor factor) {
    return static_cast<rhi::BlendFactor>(factor);
}

rhi::DepthComparison MapCompare(CompareOp compare) {
    return static_cast<rhi::DepthComparison>(compare);
}

rhi::BatchRasterState MapRaster(const RasterState& raster) {
    rhi::BatchRasterState mapped;
    mapped.depthTest = raster.depthTest;
    mapped.depthWrite = raster.depthWrite;
    mapped.alphaBlend = raster.alphaBlend;
    mapped.depthCompare = MapCompare(raster.depthCompare);
    mapped.sourceBlend = MapBlend(raster.sourceBlend);
    mapped.destinationBlend = MapBlend(raster.destinationBlend);
    mapped.cull = MapCull(raster.cull);
    mapped.wireframe = raster.wireframe;
    return mapped;
}

rhi::ModelViewport MapViewport(const Viewport& viewport) {
    return {viewport.x,      viewport.y,        viewport.width,
            viewport.height, viewport.minDepth, viewport.maxDepth};
}

bool EnsureTarget(rhi::RenderFrame& frame, std::uint64_t id,
                  const rhi::RenderTextureDesc& description, const std::optional<Color>& history,
                  std::string& reason, bool initialized = false) {
    const auto found =
        std::find_if(frame.targets.begin(), frame.targets.end(),
                     [&](const rhi::FrameTarget& target) { return target.id == id; });
    if (found != frame.targets.end()) {
        if (!rhi::EqualRenderTextureDesc(found->description, description)) {
            reason = "target_description_mismatch";
            return false;
        }
        return true;
    }
    rhi::FrameTarget target;
    target.id = id;
    target.description = description;
    if (history)
        target.history = MapClear(*history);
    target.initialized = initialized;
    frame.targets.push_back(std::move(target));
    return true;
}

struct BoundTexture {
    TextureHandle texture;
    RenderTextureHandle target;
    ComputeTextureHandle computeTexture;
    bool isTarget = false;
    bool isCompute = false;
};

struct CompileState {
    rhi::RenderFrame frame;
    const NativeComputeTextureResolver* resolveComputeTexture = nullptr;
    const SampledTextureResolver* resolveSampledTexture = nullptr;
    const std::vector<rhi::ModelReplayResource>* lastProgramResources = nullptr;
    std::string reason;
    std::optional<std::size_t> pass;
    std::uint64_t colors[4]{};
    std::uint32_t colorCount = 0;
    std::uint64_t depth = 0;
    TextureHandle texture0;
    Viewport viewport;
    bool hasViewport = false;
    MaterialHandle pipeline;
    int pipelinePass = -1;
    std::map<std::uint32_t, std::vector<std::uint8_t>> constants;
    std::map<std::uint32_t, BoundTexture> textures;

    bool EnsureHandle(RenderTextureHandle handle, const ResourceRegistry& registry) {
        const auto existing =
            std::find_if(frame.targets.begin(), frame.targets.end(),
                         [&](const rhi::FrameTarget& target) { return target.id == handle.value; });
        if (existing != frame.targets.end())
            return true;
        const auto* record = registry.FindRenderTexture(handle);
        if (!record) {
            reason = "unknown_render_texture";
            return false;
        }
        return EnsureTarget(frame, handle.value, record->description,
                            record->publicDescription.history, reason, record->initialized);
    }

    bool EnsureTemporary(const RecordedCommand& command) {
        return EnsureTarget(frame, command.temporaryHandle.value,
                            MapRenderTextureDesc(command.temporary), command.temporary.history,
                            reason);
    }

    bool StartPass(const rhi::FramePass& pass) {
        frame.passes.push_back(pass);
        this->pass = frame.passes.size() - 1;
        return true;
    }
};

const rhi::FrameTarget* FindTarget(const rhi::RenderFrame& frame, std::uint64_t id) {
    const auto found =
        std::find_if(frame.targets.begin(), frame.targets.end(),
                     [&](const rhi::FrameTarget& target) { return target.id == id; });
    return found == frame.targets.end() ? nullptr : &*found;
}

bool ApplySetTargets(CompileState& state, const RecordedCommand& command,
                     const ResourceRegistry& registry) {
    if (!command.colorCount && !command.hasDepth) {
        state.reason = "target_required";
        return false;
    }
    if (command.colorCount > 4) {
        state.reason = "too_many_color_attachments";
        return false;
    }
    rhi::FramePass pass;
    pass.name = "graphics_target";
    for (std::uint32_t i = 0; i < command.colorCount; ++i) {
        const auto& binding = command.colors[i];
        if (!binding.texture) {
            // Sparse color slot: keep the index, attach nothing. The shader may
            // still write this SV_TargetN; the write is discarded.
            pass.colors.push_back(rhi::FrameAttachment{});
            state.colors[i] = 0;
            continue;
        }
        if (!state.EnsureHandle(binding.texture, registry))
            return false;
        rhi::FrameAttachment attachment;
        attachment.target = binding.texture.value;
        attachment.load = MapLoad(binding.load);
        attachment.store = MapStore(binding.store);
        attachment.clear = MapClear(binding.clear);
        attachment.clearDepth = binding.clearDepth;
        attachment.clearStencil = binding.clearStencil;
        attachment.resolve = binding.resolve.value;
        pass.colors.push_back(attachment);
        state.colors[i] = binding.texture.value;
    }
    for (std::uint32_t i = command.colorCount; i < 4; ++i)
        state.colors[i] = 0;
    state.colorCount = command.colorCount;
    state.depth = 0;
    if (command.hasDepth) {
        if (!state.EnsureHandle(command.depth.texture, registry))
            return false;
        const auto& binding = command.depth;
        rhi::FrameAttachment attachment;
        attachment.target = binding.texture.value;
        attachment.load = MapLoad(binding.load);
        attachment.store = MapStore(binding.store);
        attachment.clear = MapClear(binding.clear);
        attachment.clearDepth = binding.clearDepth;
        attachment.clearStencil = binding.clearStencil;
        attachment.resolve = binding.resolve.value;
        pass.depthStencil = attachment;
        state.depth = binding.texture.value;
    }
    for (auto attachment = pass.colors.rbegin(); attachment != pass.colors.rend(); ++attachment) {
        if (!attachment->target)
            continue; // sparse slot
        // A resolved multisample attachment produces the single-sample final
        // product; the multisample target itself is not CopySource.
        const std::uint64_t candidate =
            attachment->resolve ? attachment->resolve : attachment->target;
        const auto* candidateTarget = FindTarget(state.frame, candidate);
        if (!state.frame.shadowOnly && candidateTarget &&
            candidateTarget->description.format == rhi::TextureFormat::Rgba8 &&
            candidateTarget->description.mips == 1)
            state.frame.finalColor = candidate;
        break;
    }
    return state.StartPass(pass);
}

bool ApplyClear(CompileState& state, const RecordedCommand& command) {
    if (!state.pass) {
        state.reason = "clear_requires_target";
        return false;
    }
    auto& pass = state.frame.passes[*state.pass];
    if (!pass.draws.empty()) {
        state.reason = "clear_after_draw";
        return false;
    }
    const bool clearColor = (command.slot & 1u) != 0;
    const bool clearDepth = (command.slot & 2u) != 0;
    const bool clearStencil = (command.slot & 4u) != 0;
    if (!clearColor && !clearDepth && !clearStencil) {
        state.reason = "clear_nothing";
        return false;
    }
    if (clearColor) {
        if (pass.colors.empty()) {
            state.reason = "clear_requires_color_target";
            return false;
        }
        for (auto& attachment : pass.colors) {
            attachment.load = rhi::AttachmentLoad::Clear;
            attachment.clear = MapClear(command.colors[0].clear);
        }
    }
    if (clearDepth || clearStencil) {
        if (!pass.depthStencil) {
            state.reason = "clear_requires_depth_target";
            return false;
        }
        pass.depthStencil->load = rhi::AttachmentLoad::Clear;
        pass.depthStencil->clearDepth = command.colors[0].clearDepth;
        pass.depthStencil->clearStencil = command.colors[0].clearStencil;
    }
    return true;
}

bool ApplyBlit(CompileState& state, const RecordedCommand& command,
               const ResourceRegistry& registry) {
    if (command.material.value != 0) {
        state.reason = "custom_blit_material_not_implemented";
        return false;
    }
    if (command.sourceTexture.value != 0) {
        state.reason = "blit_texture_source_not_implemented";
        return false;
    }
    if (!state.EnsureHandle(command.sourceTarget, registry) ||
        !state.EnsureHandle(command.destination, registry))
        return false;
    const auto targetDesc = [&](std::uint64_t id) -> const rhi::RenderTextureDesc* {
        const auto found =
            std::find_if(state.frame.targets.begin(), state.frame.targets.end(),
                         [&](const rhi::FrameTarget& target) { return target.id == id; });
        return found == state.frame.targets.end() ? nullptr : &found->description;
    };
    const auto* source = targetDesc(command.sourceTarget.value);
    const auto* destination = targetDesc(command.destination.value);
    if (!source || !destination)
        return false;
    if (source->width != destination->width || source->height != destination->height) {
        state.reason = "blit_size_mismatch";
        return false;
    }
    if (source->format != rhi::TextureFormat::Rgba8 ||
        destination->format != rhi::TextureFormat::Rgba8) {
        state.reason = "blit_requires_rgba8";
        return false;
    }
    if (!rhi::AppendPostProcess(state.frame, command.sourceTarget.value, command.destination.value,
                                source->width, source->height)) {
        state.reason = "append_post_process_failed";
        return false;
    }
    state.pass.reset();
    state.colorCount = 1;
    state.colors[0] = command.destination.value;
    state.depth = 0;
    return true;
}

constexpr std::uint64_t kIndexResourceBit = 1ull << 62;
constexpr std::uint64_t kTextureResourceBit = 1ull << 61;

bool AddResource(rhi::RenderFrame& frame, rhi::ModelReplayResource resource, std::string& reason) {
    const auto existing = std::find_if(
        frame.resources.begin(), frame.resources.end(),
        [&](const rhi::ModelReplayResource& current) { return current.key.id == resource.key.id; });
    if (existing != frame.resources.end()) {
        // SnapshotBytes equality already handles shared storage. A mutable
        // data() lookup here would detach both snapshots just to compare them.
        if (existing->kind != resource.kind || existing->vertexLayout != resource.vertexLayout ||
            existing->indexFormat != resource.indexFormat || existing->bytes != resource.bytes) {
            reason = "resource_key_conflict";
            return false;
        }
        return true;
    }
    frame.resources.push_back(std::move(resource));
    return true;
}

bool ApplyShaderDraw(CompileState& state, const RecordedCommand& command,
                     const MaterialRecord& material, const ShaderProgramRecord& program,
                     const ResourceRegistry& registry) {
    const auto* mesh = registry.FindMesh(command.mesh);
    if (!mesh) {
        state.reason = "unknown_mesh";
        return false;
    }
    const auto layout = mesh->externalReplay ? mesh->externalDraw.pipeline.vertexLayout
                                             : MapVertexLayout(mesh->layout);
    std::uint32_t vertexCount = 0;
    std::uint32_t indexCount = 0;
    if (!mesh->externalReplay) {
        const auto stride = rhi::ModelVertexStride(layout);
        if (!stride || mesh->vertices.size() % stride != 0) {
            state.reason = "invalid_mesh_vertex_bytes";
            return false;
        }
        vertexCount = static_cast<std::uint32_t>(mesh->vertices.size() / stride);
        const std::uint32_t indexWidth = mesh->indexFormat == IndexFormat::UInt16 ? 2u : 4u;
        indexCount = static_cast<std::uint32_t>(mesh->indices.size() / indexWidth);
        if (mesh->indices.size() % indexWidth) {
            state.reason = "invalid_mesh_index_bytes";
            return false;
        }
    }

    rhi::ShaderPipeline pipeline;
    pipeline.program = program.program;
    pipeline.vertexLayout = layout;
    pipeline.topology = rhi::PrimitiveTopology::TriangleList;
    pipeline.raster = MapRaster(material.description.raster);
    pipeline.colorWriteMask = material.description.raster.colorWriteMask;
    if (material.description.raster.stencilEnable) {
        rhi::ShaderStencilState stencil;
        stencil.reference = material.description.raster.stencilRef;
        stencil.readMask = material.description.raster.stencilReadMask;
        stencil.writeMask = material.description.raster.stencilWriteMask;
        stencil.compare = MapCompare(material.description.raster.stencilCompare);
        stencil.fail = static_cast<rhi::ModelStencilOp>(material.description.raster.stencilFail);
        stencil.depthFail =
            static_cast<rhi::ModelStencilOp>(material.description.raster.stencilDepthFail);
        stencil.pass = static_cast<rhi::ModelStencilOp>(material.description.raster.stencilPass);
        pipeline.stencil = stencil;
    }
    pipeline.colorFormats.clear();
    for (std::uint32_t i = 0; i < state.colorCount; ++i) {
        const auto* target = FindTarget(state.frame, state.colors[i]);
        if (!target) {
            state.reason = "unknown_color_target";
            return false;
        }
        pipeline.colorFormats.push_back(target->description.format);
    }
    if (state.hasViewport) {
        pipeline.viewport = MapViewport(state.viewport);
    } else if (state.colorCount && state.colors[0]) {
        if (const auto* first = FindTarget(state.frame, state.colors[0])) {
            pipeline.viewport =
                rhi::ModelViewport{0, 0, first->description.width, first->description.height, 0, 1};
        }
    } else if (state.depth) {
        if (const auto* depth = FindTarget(state.frame, state.depth)) {
            pipeline.viewport =
                rhi::ModelViewport{0, 0, depth->description.width, depth->description.height, 0, 1};
        }
    }
    if (material.description.raster.alphaBlend) {
        const auto toAlphaFactor = [](rhi::BlendFactor factor) {
            switch (factor) {
            case rhi::BlendFactor::SourceColor:
                return rhi::BlendFactor::SourceAlpha;
            case rhi::BlendFactor::InvSourceColor:
                return rhi::BlendFactor::InvSourceAlpha;
            case rhi::BlendFactor::DestinationColor:
                return rhi::BlendFactor::DestinationAlpha;
            case rhi::BlendFactor::InvDestinationColor:
                return rhi::BlendFactor::InvDestinationAlpha;
            case rhi::BlendFactor::SourceAlphaSaturate:
                return rhi::BlendFactor::One;
            default:
                return factor;
            }
        };
        pipeline.alphaBlend = rhi::ShaderAlphaBlend{
            toAlphaFactor(MapBlend(material.description.raster.sourceBlend)),
            toAlphaFactor(MapBlend(material.description.raster.destinationBlend)),
            rhi::ModelBlendOp::Add};
    }
    const auto attachmentCheck = rhi::ValidateShaderAttachments(pipeline, pipeline.colorFormats);
    if (!attachmentCheck) {
        state.reason = "shader_attachment_invalid: " + attachmentCheck.reason;
        return false;
    }

    rhi::ReplayShader shader;
    shader.pipeline = pipeline;
    for (const auto& binding : program.program->description.bindings) {
        if (binding.kind == rhi::ShaderBindingKind::Constants) {
            const auto found = state.constants.find(binding.slot);
            if (found == state.constants.end()) {
                state.reason = "missing_shader_constant";
                return false;
            }
            rhi::ShaderConstantBinding constant;
            constant.slot = binding.slot;
            constant.bytes =
                rhi::SnapshotBytes::CopySealed(found->second.data(), found->second.size());
            shader.constants.push_back(std::move(constant));
            continue;
        }
        if (binding.kind == rhi::ShaderBindingKind::Texture) {
            const auto found = state.textures.find(binding.slot);
            if (found == state.textures.end()) {
                state.reason = "missing_shader_texture";
                return false;
            }
            if (found->second.isTarget) {
                if (!state.EnsureHandle(found->second.target, registry))
                    return false;
                const auto* target = FindTarget(state.frame, found->second.target.value);
                if (!target) {
                    state.reason = "unknown_shader_texture_target";
                    return false;
                }
                rhi::ReplayShaderTextureBinding texture;
                texture.slot = binding.slot;
                texture.target = {target->id, target->description.width,
                                  target->description.height};
                shader.textures.push_back(std::move(texture));
                auto& pass = state.frame.passes[*state.pass];
                if (std::find(pass.sampled.begin(), pass.sampled.end(), target->id) ==
                    pass.sampled.end())
                    pass.sampled.push_back(target->id);
            } else if (found->second.isCompute) {
                const rhi::Handle native =
                    (state.resolveComputeTexture && *state.resolveComputeTexture)
                        ? (*state.resolveComputeTexture)(found->second.computeTexture)
                        : rhi::Handle{};
                if (!native) {
                    state.reason = "unknown_compute_texture";
                    return false;
                }
                rhi::ReplayShaderTextureBinding texture;
                texture.slot = binding.slot;
                texture.residentTexture = native;
                shader.textures.push_back(std::move(texture));
            } else {
                const auto* texture = registry.FindTexture(found->second.texture);
                if (!texture) {
                    state.reason = "unknown_texture";
                    return false;
                }
                if (texture->externalReplay && texture->externalTexture) {
                    if (!AddResource(state.frame, *texture->externalTexture, state.reason))
                        return false;
                    shader.textures.push_back({binding.slot, texture->externalTexture->key, {}});
                } else {
                    if (state.resolveSampledTexture && *state.resolveSampledTexture &&
                        texture->levels.size() == 1 &&
                        texture->description.format == GraphicsFormat::Rgba8Unorm) {
                        const auto native = (*state.resolveSampledTexture)(found->second.texture);
                        if (native) {
                            rhi::ReplayShaderTextureBinding resident;
                            resident.slot = binding.slot;
                            resident.residentTexture = native;
                            shader.textures.push_back(std::move(resident));
                            continue;
                        }
                    }
                    rhi::ModelReplayResource resource;
                    resource.key = {found->second.texture.value | kTextureResourceBit, 1};
                    resource.kind = rhi::ReplayResourceKind::Texture;
                    std::uint32_t levelWidth = texture->description.width;
                    std::uint32_t levelHeight = texture->description.height;
                    for (const auto& level : texture->levels) {
                        rhi::RgbaImage image;
                        image.width = levelWidth;
                        image.height = levelHeight;
                        image.pixels = level;
                        resource.texture.levels.push_back(std::move(image));
                        levelWidth = (std::max)(1u, levelWidth / 2);
                        levelHeight = (std::max)(1u, levelHeight / 2);
                    }
                    resource.texture.generateMips = false;
                    resource.texture.srgb = texture->srgb;
                    if (!AddResource(state.frame, std::move(resource), state.reason))
                        return false;
                    shader.textures.push_back(
                        {binding.slot, {found->second.texture.value | kTextureResourceBit, 1}, {}});
                }
            }
            continue;
        }
        if (binding.kind == rhi::ShaderBindingKind::Sampler) {
            rhi::SamplerDesc sampler;
            sampler.min = sampler.mag = sampler.mip = rhi::SamplerFilter::Linear;
            sampler.u = sampler.v = rhi::SamplerAddress::Clamp;
            sampler.maxAnisotropy = 1;
            for (const auto& pub : program.publicDescription.bindings) {
                if (pub.kind == ShaderBindingKind::Sampler && pub.slot == binding.slot) {
                    const auto filt = pub.filter == SamplerFilterMode::Point
                                          ? rhi::SamplerFilter::Point
                                          : rhi::SamplerFilter::Linear;
                    const auto addr = pub.address == SamplerAddressMode::Wrap
                                          ? rhi::SamplerAddress::Wrap
                                          : rhi::SamplerAddress::Clamp;
                    sampler.min = sampler.mag = sampler.mip = filt;
                    sampler.u = sampler.v = addr;
                    sampler.maxAnisotropy = pub.maxAnisotropy ? pub.maxAnisotropy : 1u;
                    break;
                }
            }
            shader.samplers.push_back({binding.slot, sampler});
        }
    }

    rhi::ModelReplayDraw draw;
    draw.shader = std::move(shader);
    if (mesh->externalReplay) {
        if (!AddResource(state.frame, *mesh->externalVertices, state.reason))
            return false;
        if (mesh->externalDraw.indexed && mesh->externalIndices) {
            if (!AddResource(state.frame, *mesh->externalIndices, state.reason))
                return false;
        }
        draw.vertices = mesh->externalDraw.vertices;
        draw.indices = mesh->externalDraw.indices;
        draw.indexed = mesh->externalDraw.indexed;
        draw.firstIndex = mesh->externalDraw.firstIndex;
        draw.indexCount = mesh->externalDraw.indexCount;
        draw.vertexCount = mesh->externalDraw.vertexCount;
        draw.firstVertex = mesh->externalDraw.firstVertex;
        draw.drawVertexCount = mesh->externalDraw.drawVertexCount;
        draw.pipeline.vertexLayout = layout;
        draw.pipeline.topology = rhi::PrimitiveTopology::TriangleList;
    } else {
        rhi::ModelReplayResource vertices;
        vertices.key = {command.mesh.value, 1};
        vertices.kind = rhi::ReplayResourceKind::Vertices;
        vertices.vertexLayout = layout;
        vertices.bytes = mesh->vertices;
        if (!AddResource(state.frame, std::move(vertices), state.reason))
            return false;
        if (indexCount) {
            rhi::ModelReplayResource indices;
            indices.key = {command.mesh.value | kIndexResourceBit, 1};
            indices.kind = rhi::ReplayResourceKind::Indices;
            indices.vertexLayout = layout;
            indices.indexFormat = MapIndexFormat(mesh->indexFormat);
            indices.bytes = mesh->indices;
            if (!AddResource(state.frame, std::move(indices), state.reason))
                return false;
        }
        draw.vertices = {command.mesh.value, 1};
        draw.indexed = indexCount != 0;
        if (draw.indexed) {
            draw.indices = {command.mesh.value | kIndexResourceBit, 1};
            draw.indexCount = indexCount;
            draw.vertexCount = vertexCount;
        } else {
            draw.firstVertex = 0;
            draw.drawVertexCount = vertexCount;
        }
    }
    auto& pass = state.frame.passes[*state.pass];
    pass.draws.push_back(std::move(draw));
    if (!state.frame.shadowOnly && state.colors[0]) {
        const auto* primary = FindTarget(state.frame, state.colors[0]);
        if (primary && primary->description.format == rhi::TextureFormat::Rgba8 &&
            primary->description.mips == 1)
            state.frame.finalColor = state.colors[0];
    }
    return true;
}

bool ApplyDraw(CompileState& state, const RecordedCommand& command,
               const ResourceRegistry& registry) {
    if (!state.pass) {
        state.reason = "draw_requires_target";
        return false;
    }
    if (!state.colorCount && !state.frame.shadowOnly) {
        state.reason = "draw_requires_color_target";
        return false;
    }
    const auto* material = registry.FindMaterial(command.material);
    if (!material) {
        state.reason = "unknown_material";
        return false;
    }
    if (material->description.programHandle) {
        const auto* program = registry.FindShaderProgram(material->description.programHandle);
        if (!program) {
            state.reason = "unknown_shader_program";
            return false;
        }
        return ApplyShaderDraw(state, command, *material, *program, registry);
    }
    if (material->description.program != 0) {
        const auto* program = registry.FindProgram(material->description.program);
        if (!program) {
            state.reason = "unknown_program";
            return false;
        }
        if (!state.frame.shadowOnly && !FindTarget(state.frame, state.colors[0])) {
            state.reason = "unknown_color_target";
            return false;
        }
        if (!program->resources) {
            state.reason = "program_resources_missing";
            return false;
        }
        // Scene commands share an immutable upload table. The registry owns
        // it throughout compilation and frame resources are only appended.
        if (state.lastProgramResources != program->resources.get()) {
            for (const auto& resource : *program->resources)
                if (!AddResource(state.frame, resource, state.reason))
                    return false;
            state.lastProgramResources = program->resources.get();
        }
        auto& pass = state.frame.passes[*state.pass];
        for (const auto& reference : program->draw.targetTextures) {
            if (reference.target && std::find(pass.sampled.begin(), pass.sampled.end(),
                                              reference.target) == pass.sampled.end())
                pass.sampled.push_back(reference.target);
        }
        if (program->draw.shader) {
            for (const auto& texture : program->draw.shader->textures) {
                const auto target = texture.target.target;
                if (target && std::find(pass.sampled.begin(), pass.sampled.end(), target) ==
                                  pass.sampled.end())
                    pass.sampled.push_back(target);
            }
        }
        pass.draws.push_back(program->draw);
        if (!state.frame.shadowOnly)
            state.frame.finalColor = state.colors[0];
        return true;
    }
    if (state.colorCount != 1) {
        state.reason = "mrt_draw_not_supported";
        return false;
    }
    const auto* mesh = registry.FindMesh(command.mesh);
    if (!mesh) {
        state.reason = "unknown_mesh";
        return false;
    }
    const auto* target = FindTarget(state.frame, state.colors[0]);
    if (!target) {
        state.reason = "unknown_color_target";
        return false;
    }
    if ((material->description.raster.depthTest || material->description.raster.depthWrite) &&
        !state.depth) {
        state.reason = "draw_requires_depth_target";
        return false;
    }
    const auto layout = mesh->externalReplay ? mesh->externalDraw.pipeline.vertexLayout
                                             : MapVertexLayout(mesh->layout);
    std::uint32_t vertexCount = 0;
    std::uint32_t indexCount = 0;
    if (!mesh->externalReplay) {
        const auto stride = rhi::ModelVertexStride(layout);
        if (!stride || mesh->vertices.size() % stride != 0) {
            state.reason = "invalid_mesh_vertex_bytes";
            return false;
        }
        vertexCount = static_cast<std::uint32_t>(mesh->vertices.size() / stride);
        const std::uint32_t indexWidth = mesh->indexFormat == IndexFormat::UInt16 ? 2u : 4u;
        indexCount = static_cast<std::uint32_t>(mesh->indices.size() / indexWidth);
        if (mesh->indices.size() % indexWidth) {
            state.reason = "invalid_mesh_index_bytes";
            return false;
        }
    }

    rhi::ModelReplayResource vertices;
    vertices.key = {command.mesh.value, 1};
    vertices.kind = rhi::ReplayResourceKind::Vertices;
    vertices.vertexLayout = layout;
    vertices.bytes = mesh->vertices;
    if (!AddResource(state.frame, std::move(vertices), state.reason))
        return false;

    if (indexCount) {
        rhi::ModelReplayResource indices;
        indices.key = {command.mesh.value | kIndexResourceBit, 1};
        indices.kind = rhi::ReplayResourceKind::Indices;
        indices.vertexLayout = layout;
        indices.indexFormat = MapIndexFormat(mesh->indexFormat);
        indices.bytes = mesh->indices;
        if (!AddResource(state.frame, std::move(indices), state.reason))
            return false;
    }

    rhi::ModelPipeline pipeline;
    pipeline.vertexLayout = layout;
    pipeline.raster = MapRaster(material->description.raster);
    pipeline.colorWriteMask = material->description.raster.colorWriteMask;
    if (material->description.raster.stencilEnable) {
        pipeline.stencil = true;
        pipeline.stencilReference = material->description.raster.stencilRef;
        pipeline.stencilReadMask = material->description.raster.stencilReadMask;
        pipeline.stencilWriteMask = material->description.raster.stencilWriteMask;
        pipeline.stencilCompare = MapCompare(material->description.raster.stencilCompare);
        pipeline.stencilFail =
            static_cast<rhi::ModelStencilOp>(material->description.raster.stencilFail);
        pipeline.stencilDepthFail =
            static_cast<rhi::ModelStencilOp>(material->description.raster.stencilDepthFail);
        pipeline.stencilPass =
            static_cast<rhi::ModelStencilOp>(material->description.raster.stencilPass);
    }
    pipeline.viewport =
        state.hasViewport
            ? MapViewport(state.viewport)
            : rhi::ModelViewport{0, 0, target->description.width, target->description.height, 0, 1};
    constexpr std::array<float, 16> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const bool zeroWorld = std::all_of(std::begin(command.world.m), std::end(command.world.m),
                                       [](float value) { return value == 0; });
    if (zeroWorld)
        pipeline.shader.world = identity;
    else
        std::copy_n(command.world.m, 16, pipeline.shader.world.begin());
    pipeline.shader.view = identity;
    pipeline.shader.projection = identity;
    pipeline.shader.normalView = identity;
    pipeline.shader.diffuse = {1, 1, 1, 1};
    pipeline.shader.nativeDiffuse = {1, 1, 1, 1};
    pipeline.shader.colorVertex = layout == rhi::VertexLayout::PositionColor;
    pipeline.shader.lighting = false;
    pipeline.topology = rhi::PrimitiveTopology::TriangleList;

    rhi::ModelReplayDraw draw;
    draw.pipeline = pipeline;
    draw.vertices = {command.mesh.value, 1};
    draw.indexed = indexCount != 0;
    if (draw.indexed) {
        draw.indices = {command.mesh.value | kIndexResourceBit, 1};
        draw.indexCount = indexCount;
        draw.vertexCount = vertexCount;
    } else {
        draw.firstVertex = 0;
        draw.drawVertexCount = vertexCount;
    }

    if (state.texture0.value != 0) {
        const auto* texture = registry.FindTexture(state.texture0);
        if (!texture) {
            state.reason = "unknown_texture";
            return false;
        }
        rhi::ModelReplayResource textureResource;
        textureResource.key = {state.texture0.value | kTextureResourceBit, 1};
        textureResource.kind = rhi::ReplayResourceKind::Texture;
        std::uint32_t levelWidth = texture->description.width;
        std::uint32_t levelHeight = texture->description.height;
        for (const auto& level : texture->levels) {
            rhi::RgbaImage image;
            image.width = levelWidth;
            image.height = levelHeight;
            image.pixels = level;
            textureResource.texture.levels.push_back(std::move(image));
            levelWidth = std::max(1u, levelWidth / 2);
            levelHeight = std::max(1u, levelHeight / 2);
        }
        textureResource.texture.generateMips = false;
        textureResource.texture.srgb = texture->srgb;
        if (!AddResource(state.frame, std::move(textureResource), state.reason))
            return false;
        draw.textures[0] = {state.texture0.value | kTextureResourceBit, 1};
        auto& stage = draw.pipeline.shader.layout.stages[0];
        stage.role = rhi::MaterialTextureRole::Base;
        stage.color = rhi::MaterialCombine::Modulate;
        stage.colorArg2 = rhi::MaterialColorSource::LitDiffuse;
        auto& sampler = draw.pipeline.shader.samplers[0];
        sampler.min = sampler.mag = rhi::SamplerFilter::Point;
        sampler.mip = texture->description.mips == TextureMipPolicy::GenerateLinear
                          ? rhi::SamplerFilter::Linear
                          : rhi::SamplerFilter::Point;
        sampler.maxAnisotropy = 1;
        sampler.u = sampler.v = rhi::SamplerAddress::Clamp;
        draw.pipeline.shader.textureTransforms[0] = identity;
        draw.pipeline.shader.srgbSample[0] = texture->srgb;
    }

    state.frame.passes[*state.pass].draws.push_back(std::move(draw));
    if (!state.frame.shadowOnly)
        state.frame.finalColor = state.colors[0];
    return true;
}

bool ApplyCopy(CompileState& state, const RecordedCommand& command,
               const ResourceRegistry& registry) {
    const auto* texture = registry.FindTexture(command.sourceTexture);
    if (!texture) {
        state.reason = "unknown_texture";
        return false;
    }
    if (!state.EnsureHandle(command.destination, registry))
        return false;
    const auto* target = FindTarget(state.frame, command.destination.value);
    if (!target) {
        state.reason = "unknown_copy_destination";
        return false;
    }
    if (texture->description.format != GraphicsFormat::Rgba8Unorm ||
        target->description.format != rhi::TextureFormat::Rgba8 || target->description.mips != 1 ||
        target->description.samples != 1 ||
        (target->description.access & std::uint32_t(rhi::TextureAccess::ColorAttachment)) == 0) {
        state.reason = "invalid_copy_texture_format";
        return false;
    }
    if (target->description.width != texture->description.width ||
        target->description.height != texture->description.height) {
        state.reason = "copy_texture_size_mismatch";
        return false;
    }
    rhi::ModelReplayResource resource;
    resource.key = {command.sourceTexture.value | kTextureResourceBit, 1};
    resource.kind = rhi::ReplayResourceKind::Texture;
    std::uint32_t width = texture->description.width;
    std::uint32_t height = texture->description.height;
    for (const auto& level : texture->levels) {
        rhi::RgbaImage image;
        image.width = width;
        image.height = height;
        image.pixels = level;
        resource.texture.levels.push_back(std::move(image));
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    resource.texture.generateMips = false;
    resource.texture.srgb = false;
    if (!AddResource(state.frame, std::move(resource), state.reason))
        return false;
    rhi::FramePass pass;
    pass.name = "copy_texture";
    pass.copy = rhi::FrameCopy{{command.sourceTexture.value | kTextureResourceBit, 1},
                               command.destination.value};
    state.frame.passes.push_back(std::move(pass));
    state.pass.reset();
    if (!state.frame.shadowOnly)
        state.frame.finalColor = command.destination.value;
    return true;
}

bool ApplyGenerateMips(CompileState& state, const RecordedCommand& command,
                       const ResourceRegistry& registry) {
    if (!state.EnsureHandle(command.destination, registry))
        return false;
    rhi::FramePass pass;
    pass.name = "generate_mips";
    pass.generateMips = command.destination.value;
    state.pass.reset();
    return state.StartPass(pass);
}

} // namespace

bool CompileFrame(const FrameCommandStream& stream, const ResourceRegistry& registry,
                  CompiledFrame& compiled, std::string& reason,
                  const NativeComputeTextureResolver& resolveComputeTexture,
                  const SampledTextureResolver& resolveSampledTexture) {
    // Shadow-only streams intentionally have no RGBA8 final color.
    compiled = {};
    reason.clear();
    CompileState state;
    state.resolveComputeTexture = &resolveComputeTexture;
    state.resolveSampledTexture = &resolveSampledTexture;
    state.frame.shadowOnly = stream.shadowOnly;

    // Temporary targets are declared before use; keep their descriptions even
    // after ReleaseTemporaryRT because the frame may still sample them.
    for (const auto& buffer : stream.buffers) {
        for (const auto& command : buffer.commands) {
            if (command.op == RecordedOp::Temporary && !state.EnsureTemporary(command)) {
                reason = state.reason;
                return false;
            }
        }
    }

    for (const auto& buffer : stream.buffers) {
        for (const auto& command : buffer.commands) {
            switch (command.op) {
            case RecordedOp::SetTargets:
                state.pass.reset();
                if (!ApplySetTargets(state, command, registry)) {
                    reason = state.reason;
                    return false;
                }
                break;
            case RecordedOp::Clear:
                if (!ApplyClear(state, command)) {
                    reason = state.reason;
                    return false;
                }
                break;
            case RecordedOp::Blit:
                state.pass.reset();
                if (!ApplyBlit(state, command, registry)) {
                    reason = state.reason;
                    return false;
                }
                break;
            case RecordedOp::Mips:
                if (!ApplyGenerateMips(state, command, registry)) {
                    reason = state.reason;
                    return false;
                }
                break;
            case RecordedOp::Draw: {
                RecordedCommand draw = command;
                if (draw.material.value == 0)
                    draw.material = state.pipeline;
                if (!ApplyDraw(state, draw, registry)) {
                    reason = state.reason;
                    return false;
                }
                break;
            }
            case RecordedOp::Copy:
                if (!ApplyCopy(state, command, registry)) {
                    reason = state.reason;
                    return false;
                }
                break;
            case RecordedOp::SampleTarget:
                if (state.pass && command.textureTarget.value) {
                    auto& pass = state.frame.passes[*state.pass];
                    if (std::find(pass.sampled.begin(), pass.sampled.end(),
                                  command.textureTarget.value) == pass.sampled.end())
                        pass.sampled.push_back(command.textureTarget.value);
                }
                break;
            case RecordedOp::Texture: {
                BoundTexture binding;
                binding.isTarget = command.textureIsTarget;
                binding.isCompute = command.textureIsCompute;
                binding.texture = command.texture;
                binding.target = command.textureTarget;
                binding.computeTexture = command.textureCompute;
                state.textures[command.slot] = binding;
                if (command.slot == 0 && !command.textureIsTarget && !command.textureIsCompute)
                    state.texture0 = command.texture;
                if (command.textureIsTarget && state.pass) {
                    auto& pass = state.frame.passes[*state.pass];
                    if (std::find(pass.sampled.begin(), pass.sampled.end(),
                                  command.textureTarget.value) == pass.sampled.end())
                        pass.sampled.push_back(command.textureTarget.value);
                }
                break;
            }
            case RecordedOp::Viewport:
                state.viewport = command.viewport;
                state.hasViewport = true;
                break;
            case RecordedOp::Pipeline:
                state.pipeline = command.material;
                state.pipelinePass = command.pass;
                break;
            case RecordedOp::Constants: {
                std::vector<std::uint8_t> bytes;
                if (command.constants.size && command.constants.data) {
                    const auto* data = static_cast<const std::uint8_t*>(command.constants.data);
                    bytes.assign(data, data + command.constants.size);
                }
                if (bytes.empty())
                    state.constants.erase(command.slot);
                else
                    state.constants[command.slot] = std::move(bytes);
                break;
            }
            case RecordedOp::GlobalTexture:
            case RecordedOp::GlobalFloat:
            case RecordedOp::GlobalVector:
            case RecordedOp::BeginSample:
            case RecordedOp::EndSample:
            case RecordedOp::Fence:
            case RecordedOp::WaitFence:
            case RecordedOp::Temporary:
            case RecordedOp::ReleaseTemporary:
                break;
            }
        }
    }

    if (state.frame.passes.empty()) {
        reason = "empty_frame";
        return false;
    }
    for (const auto& target : stream.declaredTargets) {
        const auto found =
            std::find_if(state.frame.targets.begin(), state.frame.targets.end(),
                         [&](const rhi::FrameTarget& current) { return current.id == target.id; });
        if (found == state.frame.targets.end())
            state.frame.targets.push_back(target);
    }
    const auto validation = rhi::ValidateRenderFrame(state.frame);
    if (!validation) {
        reason = "frame_validation_failed: " + validation.reason;
        return false;
    }
    compiled.frame = std::move(state.frame);
    return true;
}

} // namespace mikudancestudio::graphics::detail
