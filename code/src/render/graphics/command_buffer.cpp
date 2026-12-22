#include "mikudancestudio/graphics/command_buffer.hpp"
#include "command_buffer_internal.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace mikudancestudio::graphics {
namespace {

constexpr std::uint64_t kTemporaryHandleBit = 1ull << 63;

bool IsTemporary(RenderTextureHandle handle) {
    return (handle.value & kTemporaryHandleBit) != 0;
}

bool ValidTemporaryDesc(const RenderTextureDesc& d) {
    if (!d.width || !d.height || d.width > 4096 || d.height > 4096 || !d.access || d.layers != 1 ||
        d.mips == 0 || d.mips > 13)
        return false;
    if (d.samples != 1 && d.samples != 2 && d.samples != 4 && d.samples != 8)
        return false;
    if (d.samples > 1 && d.mips != 1)
        return false;
    return true;
}

} // namespace

struct CommandBuffer::Impl {
    enum class Type {
        SetTargets,
        Clear,
        Viewport,
        Pipeline,
        Texture,
        SampleTarget,
        Constants,
        Draw,
        Blit,
        Copy,
        Mips,
        Temporary,
        ReleaseTemporary,
        GlobalTexture,
        GlobalFloat,
        GlobalVector,
        BeginSample,
        EndSample,
        Fence,
        WaitFence
    };

    struct Command {
        Type type = Type::SetTargets;
        RenderTargetBinding colors[4]{};
        std::uint32_t colorCount = 0;
        RenderTargetBinding depth{};
        bool hasDepth = false;
        Viewport viewport{};
        MaterialHandle material{};
        int pass = -1;
        std::uint32_t slot = 0;
        TextureHandle texture{};
        RenderTextureHandle textureTarget{};
        ComputeTextureHandle textureCompute{};
        bool textureIsTarget = false;
        bool textureIsCompute = false;
        ByteView constants{};
        std::vector<std::uint8_t> constantsStorage;
        MeshHandle mesh{};
        Matrix4x4 world{};
        std::uint32_t submesh = 0;
        TextureHandle source{};
        RenderTextureHandle sourceTarget{};
        RenderTextureHandle destination{};
        RenderTextureDesc temporary{};
        RenderTextureHandle temporaryHandle{};
        std::uint32_t name = 0;
        float value = 0;
        float vector[4]{};
        GraphicsFence fence{};
        std::string sample;
    };

    std::vector<Command> commands;
    std::string name;
    bool hasTarget = false;
    RenderTextureHandle targetColors[4]{};
    std::uint32_t targetColorCount = 0;
    RenderTextureHandle targetDepth{};
    std::uint64_t nextTemporary = 1;
    std::uint64_t nextFence = 1;
    std::vector<GraphicsFence> fences;
    std::uint32_t sampleDepth = 0;
    std::optional<detail::FrameCommandStream> compiledCommands;
    std::optional<std::vector<detail::CompiledGraphStep>> compiledSteps;
    std::optional<detail::ResourceRegistry> compiledRegistry;
    std::uint64_t compiledLogicalScene = 0;
    std::uint64_t compiledRenderScene = 0;
    RenderTextureHandle compiledTarget{};
    std::vector<ComputeFence> computeFences;
    std::size_t stringBytes = 0;
    std::size_t constantBytes = 0;

    void ResetState() {
        compiledCommands.reset();
        compiledSteps.reset();
        compiledRegistry.reset();
        compiledLogicalScene = 0;
        compiledRenderScene = 0;
        compiledTarget = {};
        computeFences.clear();
        hasTarget = false;
        targetColorCount = 0;
        targetDepth = {};
        nextTemporary = 1;
        nextFence = 1;
        fences.clear();
        sampleDepth = 0;
        stringBytes = 0;
        constantBytes = 0;
    }

    Command& Push(Type type) {
        commands.push_back(Command{});
        commands.back().type = type;
        return commands.back();
    }
};

CommandBuffer::CommandBuffer() : impl_(std::make_unique<Impl>()) {
}
CommandBuffer::~CommandBuffer() = default;
CommandBuffer::CommandBuffer(CommandBuffer&&) noexcept = default;
CommandBuffer& CommandBuffer::operator=(CommandBuffer&&) noexcept = default;

void CommandBuffer::SetRenderTarget(RenderTextureHandle color, RenderTextureHandle depth,
                                    LoadOp colorLoad, StoreOp colorStore, LoadOp depthLoad,
                                    StoreOp depthStore, Color clear, float clearDepth,
                                    std::uint8_t clearStencil) {
    RenderTargetBinding binding;
    binding.texture = color;
    binding.load = colorLoad;
    binding.store = colorStore;
    binding.clear = clear;
    binding.clearDepth = clearDepth;
    binding.clearStencil = clearStencil;
    RenderTargetBinding depthBinding;
    depthBinding.texture = depth;
    depthBinding.load = depthLoad;
    depthBinding.store = depthStore;
    depthBinding.clearDepth = clearDepth;
    depthBinding.clearStencil = clearStencil;
    SetRenderTargets(&binding, 1, depth.value != 0 ? &depthBinding : nullptr);
}

void CommandBuffer::SetRenderTargets(const RenderTargetBinding* colors, std::size_t colorCount,
                                     const RenderTargetBinding* depth) {
    auto& command = impl_->Push(Impl::Type::SetTargets);
    // Preserve the requested count so Validate rejects >4 instead of silently
    // clamping. Only the first four bindings fit in the recorded command.
    command.colorCount = static_cast<std::uint32_t>(colorCount);
    if (colorCount && !colors) {
        command.colorCount = 1;
        command.hasDepth = false;
        impl_->hasTarget = true;
        impl_->targetColorCount = 1;
        impl_->targetColors[0] = {};
        impl_->targetDepth = {};
        return;
    }
    for (std::uint32_t i = 0; i < command.colorCount && i < 4; ++i)
        command.colors[i] = colors[i];
    command.hasDepth = depth != nullptr;
    if (depth)
        command.depth = *depth;
    impl_->hasTarget = colorCount != 0 || depth != nullptr;
    impl_->targetColorCount = std::min<std::uint32_t>(command.colorCount, 4);
    for (std::uint32_t i = 0; i < impl_->targetColorCount; ++i)
        impl_->targetColors[i] = command.colors[i].texture;
    for (std::uint32_t i = impl_->targetColorCount; i < 4; ++i)
        impl_->targetColors[i] = {};
    impl_->targetDepth = depth ? depth->texture : RenderTextureHandle{};
}

void CommandBuffer::ClearRenderTarget(bool color, bool depth, bool stencil, Color clear,
                                      float clearDepth, std::uint8_t clearStencil) {
    auto& command = impl_->Push(Impl::Type::Clear);
    command.slot = (color ? 1u : 0u) | (depth ? 2u : 0u) | (stencil ? 4u : 0u);
    command.colors[0].clear = clear;
    command.colors[0].clearDepth = clearDepth;
    command.colors[0].clearStencil = clearStencil;
}

void CommandBuffer::SetViewport(Viewport viewport) {
    impl_->Push(Impl::Type::Viewport).viewport = viewport;
}

void CommandBuffer::SetPipeline(MaterialHandle material, int pass) {
    auto& command = impl_->Push(Impl::Type::Pipeline);
    command.material = material;
    command.pass = pass;
}

void CommandBuffer::SetTexture(std::uint32_t slot, TextureHandle texture) {
    auto& command = impl_->Push(Impl::Type::Texture);
    command.slot = slot;
    command.texture = texture;
    command.textureIsTarget = false;
    command.textureIsCompute = false;
}

void CommandBuffer::SetTexture(std::uint32_t slot, RenderTextureHandle texture) {
    auto& command = impl_->Push(Impl::Type::Texture);
    command.slot = slot;
    command.textureTarget = texture;
    command.textureIsTarget = true;
    command.textureIsCompute = false;
}

void CommandBuffer::SetTexture(std::uint32_t slot, ComputeTextureHandle texture) {
    auto& command = impl_->Push(Impl::Type::Texture);
    command.slot = slot;
    command.textureCompute = texture;
    command.textureIsTarget = false;
    command.textureIsCompute = true;
}

void detail::CommandBufferAccess::DeclareSampledTarget(CommandBuffer& buffer,
                                                       RenderTextureHandle target) {
    auto& command = buffer.impl_->Push(CommandBuffer::Impl::Type::SampleTarget);
    command.textureTarget = target;
}

void CommandBuffer::SetConstantBuffer(std::uint32_t slot, ByteView bytes) {
    auto& command = impl_->Push(Impl::Type::Constants);
    command.slot = slot;
    command.constants = bytes;
    if (bytes.data && bytes.size) {
        const auto* src = static_cast<const std::uint8_t*>(bytes.data);
        command.constantsStorage.assign(src, src + bytes.size);
        command.constants = {command.constantsStorage.data(), command.constantsStorage.size()};
    }
    impl_->constantBytes += bytes.size;
}

void CommandBuffer::DrawMesh(MeshHandle mesh, const Matrix4x4& world, MaterialHandle material,
                             std::uint32_t submesh, int pass) {
    auto& command = impl_->Push(Impl::Type::Draw);
    command.mesh = mesh;
    command.world = world;
    command.material = material;
    command.submesh = submesh;
    command.pass = pass;
}

void CommandBuffer::Blit(TextureHandle source, RenderTextureHandle destination,
                         MaterialHandle material) {
    auto& command = impl_->Push(Impl::Type::Blit);
    command.source = source;
    command.destination = destination;
    command.material = material;
    // Blit changes the active target, matching Unity's documented behavior.
    impl_->hasTarget = destination.value != 0;
    impl_->targetColorCount = destination.value != 0 ? 1 : 0;
    impl_->targetColors[0] = destination;
    for (std::uint32_t i = 1; i < 4; ++i)
        impl_->targetColors[i] = {};
    impl_->targetDepth = {};
}

void CommandBuffer::Blit(RenderTextureHandle source, RenderTextureHandle destination,
                         MaterialHandle material) {
    auto& command = impl_->Push(Impl::Type::Blit);
    command.sourceTarget = source;
    command.destination = destination;
    command.material = material;
    impl_->hasTarget = destination.value != 0;
    impl_->targetColorCount = destination.value != 0 ? 1 : 0;
    impl_->targetColors[0] = destination;
    for (std::uint32_t i = 1; i < 4; ++i)
        impl_->targetColors[i] = {};
    impl_->targetDepth = {};
}

void CommandBuffer::CopyTexture(TextureHandle source, RenderTextureHandle destination) {
    auto& command = impl_->Push(Impl::Type::Copy);
    command.source = source;
    command.destination = destination;
}

void CommandBuffer::GenerateMips(RenderTextureHandle texture) {
    impl_->Push(Impl::Type::Mips).destination = texture;
}

TemporaryTextureId CommandBuffer::GetTemporaryRT(const RenderTextureDesc& description) {
    const RenderTextureHandle handle{kTemporaryHandleBit | impl_->nextTemporary++};
    auto& command = impl_->Push(Impl::Type::Temporary);
    command.temporary = description;
    command.temporaryHandle = handle;
    return handle;
}

void CommandBuffer::ReleaseTemporaryRT(TemporaryTextureId texture) {
    impl_->Push(Impl::Type::ReleaseTemporary).temporaryHandle = texture;
}

void CommandBuffer::SetGlobalTexture(std::uint32_t name, TextureHandle texture) {
    auto& command = impl_->Push(Impl::Type::GlobalTexture);
    command.name = name;
    command.texture = texture;
}

void CommandBuffer::SetGlobalFloat(std::uint32_t name, float value) {
    auto& command = impl_->Push(Impl::Type::GlobalFloat);
    command.name = name;
    command.value = value;
}

void CommandBuffer::SetGlobalVector(std::uint32_t name, float x, float y, float z, float w) {
    auto& command = impl_->Push(Impl::Type::GlobalVector);
    command.name = name;
    command.vector[0] = x;
    command.vector[1] = y;
    command.vector[2] = z;
    command.vector[3] = w;
}

void CommandBuffer::BeginSample(const char* name) {
    auto& command = impl_->Push(Impl::Type::BeginSample);
    command.sample = name ? name : "";
    impl_->stringBytes += command.sample.size();
}

void CommandBuffer::EndSample() {
    impl_->Push(Impl::Type::EndSample);
}

GraphicsFence CommandBuffer::CreateGraphicsFence(GraphicsFenceType, SynchronisationStage) {
    const GraphicsFence fence{impl_->nextFence++};
    impl_->fences.push_back(fence);
    impl_->Push(Impl::Type::Fence).fence = fence;
    return fence;
}

void CommandBuffer::WaitOnGraphicsFence(GraphicsFence fence) {
    impl_->Push(Impl::Type::WaitFence).fence = fence;
}

void CommandBuffer::Clear() {
    impl_->commands.clear();
    impl_->ResetState();
}

bool CommandBuffer::Empty() const {
    return impl_->commands.empty() && !impl_->compiledCommands;
}

std::size_t CommandBuffer::SizeInBytes() const {
    return impl_->commands.size() * sizeof(Impl::Command) + impl_->name.size() +
           impl_->stringBytes + impl_->constantBytes;
}

void CommandBuffer::SetName(const std::string& name) {
    impl_->name = name;
}

const std::string& CommandBuffer::Name() const {
    return impl_->name;
}

bool CommandBuffer::Validate(std::string& reason) const {
    reason.clear();
    if (impl_->compiledCommands || impl_->compiledSteps)
        return true;
    bool hasTarget = false;
    RenderTextureHandle colors[4]{};
    std::uint32_t colorCount = 0;
    RenderTextureHandle depth{};
    std::vector<RenderTextureHandle> temporaries;
    std::vector<std::uint64_t> fences;
    std::uint32_t sampleDepth = 0;
    MaterialHandle currentPipeline;

    const auto active = [&](RenderTextureHandle handle) {
        return !IsTemporary(handle) || std::find_if(temporaries.begin(), temporaries.end(),
                                                    [&](RenderTextureHandle candidate) {
                                                        return candidate.value == handle.value;
                                                    }) != temporaries.end();
    };
    const auto targetsActive = [&]() {
        for (std::uint32_t i = 0; i < colorCount; ++i)
            if (!active(colors[i]))
                return false;
        return depth.value == 0 || active(depth);
    };

    const auto fail = [&](const char* why) {
        reason = why;
        return false;
    };

    for (const auto& command : impl_->commands) {
        switch (command.type) {
        case Impl::Type::SetTargets: {
            if (!command.colorCount && !command.hasDepth)
                return fail("target_required");
            if (command.colorCount > 4)
                return fail("too_many_color_attachments");
            for (std::uint32_t i = 0; i < command.colorCount && i < 4; ++i) {
                if (command.colors[i].texture.value == 0)
                    return fail("invalid_color_attachment");
                if (!active(command.colors[i].texture))
                    return fail("released_temporary_texture");
            }
            if (command.hasDepth && command.depth.texture.value == 0)
                return fail("invalid_depth_attachment");
            if (command.hasDepth && !active(command.depth.texture))
                return fail("released_temporary_texture");
            colorCount = command.colorCount;
            for (std::uint32_t i = 0; i < 4; ++i)
                colors[i] = i < colorCount ? command.colors[i].texture : RenderTextureHandle{};
            depth = command.hasDepth ? command.depth.texture : RenderTextureHandle{};
            hasTarget = true;
            break;
        }
        case Impl::Type::Clear: {
            if (!hasTarget)
                return fail("clear_requires_target");
            if (!targetsActive())
                return fail("released_temporary_texture");
            const bool clearColor = (command.slot & 1u) != 0;
            const bool clearDepth = (command.slot & 2u) != 0;
            const bool clearStencil = (command.slot & 4u) != 0;
            if (!clearColor && !clearDepth && !clearStencil)
                return fail("clear_nothing");
            if (clearColor && !colorCount)
                return fail("clear_requires_color_target");
            if ((clearDepth || clearStencil) && depth.value == 0)
                return fail("clear_requires_depth_target");
            for (float channel : {command.colors[0].clear.r, command.colors[0].clear.g,
                                  command.colors[0].clear.b, command.colors[0].clear.a})
                if (!std::isfinite(channel))
                    return fail("invalid_clear_color");
            if (!std::isfinite(command.colors[0].clearDepth) || command.colors[0].clearDepth < 0 ||
                command.colors[0].clearDepth > 1)
                return fail("invalid_clear_depth");
            break;
        }
        case Impl::Type::Viewport: {
            const auto& v = command.viewport;
            if (!v.width || !v.height || !std::isfinite(v.minDepth) || !std::isfinite(v.maxDepth) ||
                v.minDepth < 0 || v.maxDepth > 1 || v.minDepth > v.maxDepth)
                return fail("invalid_viewport");
            break;
        }
        case Impl::Type::Pipeline:
            if (command.material.value == 0)
                return fail("invalid_material");
            if (command.pass < -1)
                return fail("invalid_pass");
            currentPipeline = command.material;
            break;
        case Impl::Type::Texture:
            if (command.textureIsTarget) {
                if (command.textureTarget.value == 0)
                    return fail("invalid_texture");
            } else if (command.textureIsCompute) {
                if (command.textureCompute.value == 0)
                    return fail("invalid_texture");
            } else if (command.texture.value == 0) {
                return fail("invalid_texture");
            }
            break;
        case Impl::Type::Constants:
            if (!command.constants.size || !command.constants.data)
                return fail("invalid_constants");
            break;
        case Impl::Type::Draw:
            if (!hasTarget)
                return fail("draw_requires_target");
            if (!targetsActive())
                return fail("released_temporary_texture");
            if (command.mesh.value == 0 ||
                (command.material.value == 0 && currentPipeline.value == 0))
                return fail("invalid_draw_resource");
            if (command.pass < -1)
                return fail("invalid_pass");
            break;
        case Impl::Type::Blit: {
            const bool hasSourceTexture = command.source.value != 0;
            const bool hasSourceTarget = command.sourceTarget.value != 0;
            if (command.destination.value == 0 || hasSourceTexture == hasSourceTarget)
                return fail("invalid_blit_resource");
            if (hasSourceTexture && command.source.value == command.destination.value)
                return fail("invalid_blit_self");
            if (hasSourceTarget && command.sourceTarget.value == command.destination.value)
                return fail("invalid_blit_self");
            if (!active(command.destination))
                return fail("released_temporary_texture");
            hasTarget = true;
            colorCount = 1;
            colors[0] = command.destination;
            for (std::uint32_t i = 1; i < 4; ++i)
                colors[i] = {};
            depth = {};
            break;
        }
        case Impl::Type::Copy:
            if (command.source.value == 0 || command.destination.value == 0)
                return fail("invalid_copy_resource");
            if (command.source.value == command.destination.value)
                return fail("invalid_copy_self");
            if (!active(command.destination))
                return fail("released_temporary_texture");
            break;
        case Impl::Type::Mips:
            if (command.destination.value == 0)
                return fail("invalid_mip_target");
            if (!active(command.destination))
                return fail("released_temporary_texture");
            break;
        case Impl::Type::Temporary: {
            if (!ValidTemporaryDesc(command.temporary))
                return fail("invalid_temporary_texture");
            if (std::find_if(temporaries.begin(), temporaries.end(), [&](RenderTextureHandle h) {
                    return h.value == command.temporaryHandle.value;
                }) != temporaries.end())
                return fail("duplicate_temporary_texture");
            temporaries.push_back(command.temporaryHandle);
            break;
        }
        case Impl::Type::ReleaseTemporary: {
            if (!IsTemporary(command.temporaryHandle))
                return fail("invalid_temporary_texture");
            const auto found =
                std::find_if(temporaries.begin(), temporaries.end(), [&](RenderTextureHandle h) {
                    return h.value == command.temporaryHandle.value;
                });
            if (found == temporaries.end())
                return fail("released_temporary_texture");
            temporaries.erase(found);
            break;
        }
        case Impl::Type::GlobalTexture:
            if (command.texture.value == 0)
                return fail("invalid_global_texture");
            break;
        case Impl::Type::GlobalFloat:
        case Impl::Type::GlobalVector:
            break;
        case Impl::Type::BeginSample:
            ++sampleDepth;
            break;
        case Impl::Type::EndSample:
            if (!sampleDepth)
                return fail("unbalanced_sample");
            --sampleDepth;
            break;
        case Impl::Type::Fence:
            if (!command.fence.IsValid())
                return fail("invalid_fence");
            fences.push_back(command.fence.value);
            break;
        case Impl::Type::WaitFence:
            if (!command.fence.IsValid() ||
                std::find(fences.begin(), fences.end(), command.fence.value) == fences.end())
                return fail("wait_before_fence");
            break;
        }
    }

    if (sampleDepth)
        return fail("unclosed_sample");
    return true;
}

namespace detail {

void CommandBufferAccess::AttachCompiledCommands(CommandBuffer& buffer, FrameCommandStream commands,
                                                 ResourceRegistry registry,
                                                 std::uint64_t logicalScene,
                                                 std::uint64_t renderScene,
                                                 RenderTextureHandle target) {
    buffer.impl_->commands.clear();
    buffer.impl_->ResetState();
    buffer.impl_->compiledCommands = std::move(commands);
    buffer.impl_->compiledRegistry = std::move(registry);
    buffer.impl_->compiledLogicalScene = logicalScene;
    buffer.impl_->compiledRenderScene = renderScene;
    buffer.impl_->compiledTarget = target;
}

void CommandBufferAccess::AttachCompiledSteps(CommandBuffer& buffer,
                                              std::vector<CompiledGraphStep> steps) {
    buffer.impl_->commands.clear();
    buffer.impl_->ResetState();
    buffer.impl_->compiledSteps = std::move(steps);
}

void CommandBufferAccess::Append(CommandBuffer& target, const CommandBuffer& source) {
    if (!source.impl_)
        return;
    for (const auto& command : source.impl_->commands) {
        auto& appended = target.impl_->Push(command.type);
        appended = command;
    }
}

void CommandBufferAccess::SetComputeFences(CommandBuffer& buffer,
                                           std::vector<ComputeFence> fences) {
    buffer.impl_->computeFences = std::move(fences);
}

const std::vector<ComputeFence>& CommandBufferAccess::ComputeFences(const CommandBuffer& buffer) {
    static const std::vector<ComputeFence> empty;
    return buffer.impl_ ? buffer.impl_->computeFences : empty;
}

const FrameCommandStream* CommandBufferAccess::CompiledCommands(const CommandBuffer& buffer) {
    return buffer.impl_->compiledCommands ? &*buffer.impl_->compiledCommands : nullptr;
}

const std::vector<CompiledGraphStep>*
CommandBufferAccess::CompiledSteps(const CommandBuffer& buffer) {
    return buffer.impl_->compiledSteps ? &*buffer.impl_->compiledSteps : nullptr;
}

const ResourceRegistry* CommandBufferAccess::CompiledRegistry(const CommandBuffer& buffer) {
    return buffer.impl_->compiledRegistry ? &*buffer.impl_->compiledRegistry : nullptr;
}

std::uint64_t CommandBufferAccess::CompiledLogicalScene(const CommandBuffer& buffer) {
    return buffer.impl_->compiledLogicalScene;
}

std::uint64_t CommandBufferAccess::CompiledRenderScene(const CommandBuffer& buffer) {
    return buffer.impl_->compiledRenderScene;
}

RenderTextureHandle CommandBufferAccess::CompiledTarget(const CommandBuffer& buffer) {
    return buffer.impl_->compiledTarget;
}

CommandBufferSnapshot CommandBufferAccess::Capture(const CommandBuffer& buffer) {
    const auto mapOp = [](CommandBuffer::Impl::Type type) {
        switch (type) {
        case CommandBuffer::Impl::Type::SetTargets:
            return RecordedOp::SetTargets;
        case CommandBuffer::Impl::Type::Clear:
            return RecordedOp::Clear;
        case CommandBuffer::Impl::Type::Viewport:
            return RecordedOp::Viewport;
        case CommandBuffer::Impl::Type::Pipeline:
            return RecordedOp::Pipeline;
        case CommandBuffer::Impl::Type::Texture:
            return RecordedOp::Texture;
        case CommandBuffer::Impl::Type::SampleTarget:
            return RecordedOp::SampleTarget;
        case CommandBuffer::Impl::Type::Constants:
            return RecordedOp::Constants;
        case CommandBuffer::Impl::Type::Draw:
            return RecordedOp::Draw;
        case CommandBuffer::Impl::Type::Blit:
            return RecordedOp::Blit;
        case CommandBuffer::Impl::Type::Copy:
            return RecordedOp::Copy;
        case CommandBuffer::Impl::Type::Mips:
            return RecordedOp::Mips;
        case CommandBuffer::Impl::Type::Temporary:
            return RecordedOp::Temporary;
        case CommandBuffer::Impl::Type::ReleaseTemporary:
            return RecordedOp::ReleaseTemporary;
        case CommandBuffer::Impl::Type::GlobalTexture:
            return RecordedOp::GlobalTexture;
        case CommandBuffer::Impl::Type::GlobalFloat:
            return RecordedOp::GlobalFloat;
        case CommandBuffer::Impl::Type::GlobalVector:
            return RecordedOp::GlobalVector;
        case CommandBuffer::Impl::Type::BeginSample:
            return RecordedOp::BeginSample;
        case CommandBuffer::Impl::Type::EndSample:
            return RecordedOp::EndSample;
        case CommandBuffer::Impl::Type::Fence:
            return RecordedOp::Fence;
        case CommandBuffer::Impl::Type::WaitFence:
            return RecordedOp::WaitFence;
        }
        return RecordedOp::SetTargets;
    };
    CommandBufferSnapshot snapshot;
    snapshot.name = buffer.impl_->name;
    snapshot.commands.reserve(buffer.impl_->commands.size());
    for (const auto& command : buffer.impl_->commands) {
        RecordedCommand recorded;
        recorded.op = mapOp(command.type);
        recorded.colorCount = command.colorCount;
        for (std::uint32_t i = 0; i < 4; ++i)
            recorded.colors[i] = command.colors[i];
        recorded.depth = command.depth;
        recorded.hasDepth = command.hasDepth;
        recorded.viewport = command.viewport;
        recorded.material = command.material;
        recorded.pass = command.pass;
        recorded.slot = command.slot;
        recorded.texture = command.texture;
        recorded.textureTarget = command.textureTarget;
        recorded.textureCompute = command.textureCompute;
        recorded.textureIsTarget = command.textureIsTarget;
        recorded.textureIsCompute = command.textureIsCompute;
        recorded.mesh = command.mesh;
        recorded.world = command.world;
        recorded.submesh = command.submesh;
        recorded.sourceTexture = command.source;
        recorded.sourceTarget = command.sourceTarget;
        recorded.destination = command.destination;
        recorded.temporary = command.temporary;
        recorded.temporaryHandle = command.temporaryHandle;
        recorded.name = command.name;
        recorded.value = command.value;
        for (std::uint32_t i = 0; i < 4; ++i)
            recorded.vector[i] = command.vector[i];
        recorded.fence = command.fence;
        recorded.sample = command.sample;
        if (!command.constantsStorage.empty()) {
            recorded.constantsStorage = command.constantsStorage;
            recorded.constants = {recorded.constantsStorage.data(),
                                  recorded.constantsStorage.size()};
        } else if (command.constants.size && command.constants.data) {
            const auto* bytes = static_cast<const std::uint8_t*>(command.constants.data);
            recorded.constantsStorage.assign(bytes, bytes + command.constants.size);
            recorded.constants = {recorded.constantsStorage.data(),
                                  recorded.constantsStorage.size()};
        }
        snapshot.commands.push_back(std::move(recorded));
    }
    return snapshot;
}

} // namespace detail

} // namespace mikudancestudio::graphics
