#include "mikudancestudio/graphics.hpp"
#include <cstdint>
#include <cstdio>
#include <string>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_contract: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

int TestRecordingAndValidation() {
    CommandBuffer buffer;
    std::string reason;
    CHECK(buffer.Empty());
    CHECK(buffer.Validate(reason));
    CHECK(buffer.SizeInBytes() == 0);

    buffer.SetRenderTarget(RenderTextureHandle{1}, RenderTextureHandle{2});
    buffer.ClearRenderTarget(true, true, false, Color{0, 0, 0, 1}, 1.0f, 0);
    buffer.SetViewport(Viewport{0, 0, 64, 64, 0, 1});
    buffer.SetPipeline(MaterialHandle{3});
    buffer.SetTexture(0, TextureHandle{4});
    const float constants[4] = {1, 2, 3, 4};
    buffer.SetConstantBuffer(0, ByteView{constants, sizeof constants});
    buffer.DrawMesh(MeshHandle{5}, Matrix4x4{}, MaterialHandle{3});
    buffer.BeginSample("contract");
    buffer.EndSample();
    CHECK(buffer.Validate(reason));
    CHECK(buffer.SizeInBytes() > 0);

    const auto result = Graphics::ExecuteCommandBuffer(buffer);
    CHECK(!result);
    CHECK(result.reason == "graphics_not_initialized");

    buffer.Clear();
    CHECK(buffer.Empty());
    CHECK(buffer.SizeInBytes() == 0);
    return 0;
}

int TestInvalidCommands() {
    std::string reason;

    {
        CommandBuffer buffer;
        buffer.SetPipeline(MaterialHandle{1});
        buffer.DrawMesh(MeshHandle{2}, Matrix4x4{}, MaterialHandle{1});
        CHECK(!buffer.Validate(reason));
        CHECK(reason == "draw_requires_target");
    }
    {
        CommandBuffer buffer;
        buffer.ClearRenderTarget(true, false, false, Color{0, 0, 0, 1}, 1, 0);
        CHECK(!buffer.Validate(reason));
        CHECK(reason == "clear_requires_target");
    }
    {
        CommandBuffer buffer;
        buffer.SetRenderTarget(RenderTextureHandle{}, RenderTextureHandle{});
        CHECK(!buffer.Validate(reason));
        CHECK(reason == "target_required" || reason == "invalid_color_attachment");
    }
    {
        CommandBuffer buffer;
        RenderTargetBinding colors[5];
        for (std::uint64_t i = 0; i < 5; ++i)
            colors[i].texture = RenderTextureHandle{10 + i};
        buffer.SetRenderTargets(colors, 5);
        CHECK(!buffer.Validate(reason));
        CHECK(reason == "too_many_color_attachments");
    }
    {
        CommandBuffer buffer;
        buffer.SetRenderTargets(nullptr, 1);
        CHECK(!buffer.Validate(reason));
        CHECK(reason == "invalid_color_attachment");
    }
    {
        CommandBuffer buffer;
        buffer.SetRenderTarget(RenderTextureHandle{1});
        buffer.Blit(TextureHandle{2}, RenderTextureHandle{2});
        CHECK(!buffer.Validate(reason));
        CHECK(reason == "invalid_blit_self");
    }
    {
        CommandBuffer buffer;
        buffer.SetRenderTarget(RenderTextureHandle{1});
        buffer.CopyTexture(TextureHandle{2}, RenderTextureHandle{2});
        CHECK(!buffer.Validate(reason));
        CHECK(reason == "invalid_copy_self");
    }
    {
        CommandBuffer buffer;
        buffer.SetViewport(Viewport{0, 0, 0, 64, 0, 1});
        CHECK(!buffer.Validate(reason));
        CHECK(reason == "invalid_viewport");
    }
    {
        CommandBuffer buffer;
        buffer.BeginSample("unclosed");
        CHECK(!buffer.Validate(reason));
        CHECK(reason == "unclosed_sample");
    }
    return 0;
}

int TestTemporaryTextures() {
    std::string reason;
    CommandBuffer buffer;
    RenderTextureDesc description;
    description.width = 64;
    description.height = 64;
    description.format = GraphicsFormat::Rgba8Unorm;
    description.access = TextureAccess::ColorAttachment | TextureAccess::Sampled |
                          TextureAccess::CopySource;
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    const auto temporary = buffer.GetTemporaryRT(description);
    CHECK(temporary.value != 0);
    buffer.SetRenderTarget(temporary);
    buffer.SetPipeline(MaterialHandle{3});
    buffer.DrawMesh(MeshHandle{4}, Matrix4x4{}, MaterialHandle{3});
    buffer.ReleaseTemporaryRT(temporary);
    CHECK(buffer.Validate(reason));

    CommandBuffer released;
    const auto stale = released.GetTemporaryRT(description);
    released.SetRenderTarget(stale);
    released.ReleaseTemporaryRT(stale);
    released.SetPipeline(MaterialHandle{3});
    released.DrawMesh(MeshHandle{4}, Matrix4x4{}, MaterialHandle{3});
    CHECK(!released.Validate(reason));
    CHECK(reason == "released_temporary_texture");

    CommandBuffer invalid;
    invalid.GetTemporaryRT(RenderTextureDesc{});
    CHECK(!invalid.Validate(reason));
    CHECK(reason == "invalid_temporary_texture");
    return 0;
}

int TestFencesAndBlit() {
    std::string reason;
    CommandBuffer buffer;
    buffer.SetRenderTarget(RenderTextureHandle{1});
    const auto fence = buffer.CreateGraphicsFence(GraphicsFenceType::GraphicsQueueSynchronisation,
                                                  SynchronisationStage::PixelProcessing);
    CHECK(fence.IsValid());
    buffer.WaitOnGraphicsFence(fence);
    buffer.Blit(TextureHandle{7}, RenderTextureHandle{8});
    buffer.DrawMesh(MeshHandle{9}, Matrix4x4{}, MaterialHandle{10});
    CHECK(buffer.Validate(reason));

    CommandBuffer waitOnly;
    waitOnly.WaitOnGraphicsFence(fence);
    CHECK(!waitOnly.Validate(reason));
    CHECK(reason == "wait_before_fence");
    return 0;
}

int TestPool() {
    auto* first = CommandBufferPool::Get("first");
    CHECK(first != nullptr);
    CHECK(first->Empty());
    CHECK(first->Name() == "first");
    first->SetRenderTarget(RenderTextureHandle{1});
    CHECK(CommandBufferPool::Release(first));
    CHECK(!CommandBufferPool::Release(first));

    auto* second = CommandBufferPool::Get("second");
    CHECK(second != nullptr);
    CHECK(second == first);
    CHECK(second->Empty());
    CHECK(second->Name() == "second");
    CHECK(CommandBufferPool::Release(second));

    const auto stats = CommandBufferPool::Stats();
    CHECK(stats.gets >= 2);
    CHECK(stats.releases >= 2);
    CHECK(stats.reuses >= 1);
    CHECK(stats.allocations >= 1);
    return 0;
}

int TestSystemInfoAndStubs() {
    const auto& info = SystemInfo::Current();
    CHECK(info.deviceType == GraphicsDeviceType::Unknown);
    CHECK(info.limits.maxColorAttachments == 0);
    CHECK(!info.features.compute);
    CHECK(!info.QueryFormat(GraphicsFormat::Rgba8Unorm, FormatUsage::Render).known);
    CHECK(info.QueryMsaaSamples(GraphicsFormat::Rgba8Unorm) == 0);
    CHECK(!info.SupportsMsaa(GraphicsFormat::Rgba8Unorm, 4));

    std::string reason;
    CHECK(!SystemInfo::Refresh(reason));
    CHECK(reason == "graphics_not_initialized");

    CHECK(Graphics::CreateMesh(MeshDesc{}, reason).value == 0);
    CHECK(reason == "graphics_not_initialized");
    CHECK(Graphics::CreateRenderTexture(RenderTextureDesc{}, reason).value == 0);
    CHECK(reason == "graphics_not_initialized");

    CommandBuffer buffer;
    CHECK(!Graphics::Submit());
    CHECK(!Graphics::ExecuteCommandBufferAsync(buffer, ComputeQueueType::Default));
    return 0;
}

} // namespace

int main() {
    if (const int code = TestRecordingAndValidation())
        return code;
    if (const int code = TestInvalidCommands())
        return code;
    if (const int code = TestTemporaryTextures())
        return code;
    if (const int code = TestFencesAndBlit())
        return code;
    if (const int code = TestPool())
        return code;
    if (const int code = TestSystemInfoAndStubs())
        return code;
    std::printf("graphics_api_contract passed\n");
    return 0;
}
