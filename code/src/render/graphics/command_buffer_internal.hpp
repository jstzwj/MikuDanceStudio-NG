#pragma once
#include "mikudancestudio/graphics/command_buffer.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"
#include "resource_registry.hpp"
#include <string>
#include <vector>

namespace mikudancestudio::graphics::detail {

enum class RecordedOp {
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

struct RecordedCommand {
    RecordedOp op = RecordedOp::SetTargets;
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
    TextureHandle sourceTexture{};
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

struct CommandBufferSnapshot {
    std::string name;
    std::vector<RecordedCommand> commands;
};

struct CompiledSceneCommand {
    rhi::RenderFrame frame;
    std::uint64_t logicalScene = 0;
    std::uint64_t renderScene = 0;
    RenderTextureHandle target{};
};

struct CompiledComputeRenderTextureBinding {
    std::uint32_t slot = 0;
    std::uint64_t renderScene = 0;
    RenderTextureHandle texture{};
};

struct CompiledComputeStep {
    std::string name;
    ComputeProgramHandle program;
    ComputeBindings bindings;
    std::vector<CompiledComputeRenderTextureBinding> renderTextures;
    std::vector<ComputeStorageTextureBinding> sampledComputeTextures;
    std::uint32_t groups[3]{};
    bool asyncCompute = false;
    bool rayTracing = false;
};

struct CompiledGraphStep {
    enum class Kind {
        Graphics,
        Compute
    };
    Kind kind = Kind::Graphics;
    CompiledSceneCommand graphics;
    CompiledComputeStep compute;
};

struct FrameCommandStream {
    std::vector<CommandBufferSnapshot> buffers;
    std::vector<CompiledSceneCommand> compiledScenes;
    std::vector<CompiledGraphStep> compiledSteps;
    // Targets referenced by replay programs but not attached in any pass
    // (shadow/history products) must still be declared for validation.
    std::vector<rhi::FrameTarget> declaredTargets;
    bool shadowOnly = false;
};

class CommandBufferAccess {
public:
    static CommandBufferSnapshot Capture(const CommandBuffer& buffer);
    static void AttachCompiledCommands(CommandBuffer& buffer, FrameCommandStream commands,
                                       ResourceRegistry registry, std::uint64_t logicalScene,
                                       std::uint64_t renderScene, RenderTextureHandle target);
    static void AttachCompiledSteps(CommandBuffer& buffer, std::vector<CompiledGraphStep> steps);
    static const FrameCommandStream* CompiledCommands(const CommandBuffer& buffer);
    static const std::vector<CompiledGraphStep>* CompiledSteps(const CommandBuffer& buffer);
    static const ResourceRegistry* CompiledRegistry(const CommandBuffer& buffer);
    static std::uint64_t CompiledLogicalScene(const CommandBuffer& buffer);
    static std::uint64_t CompiledRenderScene(const CommandBuffer& buffer);
    static RenderTextureHandle CompiledTarget(const CommandBuffer& buffer);
    static void SetComputeFences(CommandBuffer& buffer, std::vector<ComputeFence> fences);
    // Append already-recorded commands (used to replay a SceneFrame inside a
    // class-based RenderGraph pass).
    static void Append(CommandBuffer& target, const CommandBuffer& source);
    // Declare a render target consumed by a draw (for example the built-in
    // self-shadow map) without binding it to a texture slot.
    static void DeclareSampledTarget(CommandBuffer& buffer, RenderTextureHandle target);
    static const std::vector<ComputeFence>& ComputeFences(const CommandBuffer& buffer);
};

} // namespace mikudancestudio::graphics::detail
