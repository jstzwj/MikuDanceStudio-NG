#pragma once
#include "mikudancestudio/graphics/command_buffer.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"
#include <string>
#include <vector>

namespace mikudancestudio::graphics::detail {

enum class RecordedOp {
    SetTargets,
    Clear,
    Viewport,
    Pipeline,
    Texture,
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

struct FrameCommandStream {
    std::vector<CommandBufferSnapshot> buffers;
    std::vector<CompiledSceneCommand> compiledScenes;
};

class CommandBufferAccess {
public:
    static CommandBufferSnapshot Capture(const CommandBuffer& buffer);
    static void AttachCompiledScene(CommandBuffer& buffer, rhi::RenderFrame frame,
                                    std::uint64_t logicalScene, std::uint64_t renderScene,
                                    RenderTextureHandle target);
    static const rhi::RenderFrame* CompiledSceneFrame(const CommandBuffer& buffer);
    static std::uint64_t CompiledLogicalScene(const CommandBuffer& buffer);
    static std::uint64_t CompiledRenderScene(const CommandBuffer& buffer);
    static RenderTextureHandle CompiledTarget(const CommandBuffer& buffer);
};

} // namespace mikudancestudio::graphics::detail
