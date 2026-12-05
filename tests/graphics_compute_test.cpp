#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/program.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_compute: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

bool LoadFile(const char* path, std::vector<std::uint8_t>& bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !bytes.empty();
}

#ifdef MDS_COMPUTE_COMBINE_SPV
int TestMultiResourceCompute(GraphicsHost& host, std::string& reason) {
    std::vector<std::uint8_t> spirv;
    CHECK(LoadFile(MDS_COMPUTE_COMBINE_SPV, spirv));
    constexpr std::uint32_t Count = 64;
    std::vector<std::uint32_t> input(Count), output(Count, 0);
    for (std::uint32_t i = 0; i < Count; ++i)
        input[i] = 10 + i;
    struct Params {
        std::uint32_t addend;
        std::uint32_t count;
    } params{100, Count};

    const auto inputBuffer = Graphics::CreateBuffer(
        BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)},
        ByteView{input.data(), input.size() * sizeof(std::uint32_t)}, reason);
    const auto outputBuffer = Graphics::CreateBuffer(
        BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)},
        ByteView{output.data(), output.size() * sizeof(std::uint32_t)}, reason);
    const auto parameterBuffer =
        Graphics::CreateBuffer(BufferDesc{BufferUsage::Constant, sizeof(Params)},
                               ByteView{&params, sizeof params}, reason);
    CHECK(inputBuffer);
    CHECK(outputBuffer);
    CHECK(parameterBuffer);

    ComputeProgramDesc description;
    description.name = "compute_combine";
    description.spirv = std::move(spirv);
    ShaderBinding inputBinding;
    inputBinding.kind = ShaderBindingKind::StorageBuffer;
    inputBinding.slot = 0;
    inputBinding.stages = 4;
    description.bindings.push_back(inputBinding);
    ShaderBinding outputBinding;
    outputBinding.kind = ShaderBindingKind::StorageBuffer;
    outputBinding.slot = 1;
    outputBinding.stages = 4;
    description.bindings.push_back(outputBinding);
    ShaderBinding parameters;
    parameters.kind = ShaderBindingKind::Constants;
    parameters.slot = 2;
    parameters.stages = 4;
    parameters.bytes = sizeof(Params);
    description.bindings.push_back(parameters);
    const auto program = Graphics::CreateComputeProgram(description, reason);
    if (!program) {
        std::printf("graphics_compute combine program failed: %s\n", reason.c_str());
        return 1;
    }

    const ComputeBufferBinding bindings[3] = {
        {0, inputBuffer}, {1, outputBuffer}, {2, parameterBuffer}};
    if (!Graphics::DispatchCompute(program, bindings, 3, 1, 1, 1)) {
        std::printf("graphics_compute combine dispatch failed\n");
        return 1;
    }
    CHECK(Graphics::ReadBuffer(outputBuffer, output.data(), output.size() * sizeof(std::uint32_t),
                               reason));
    for (std::uint32_t i = 0; i < Count; ++i)
        CHECK(output[i] == input[i] + 100);

    // Update the constant buffer and re-dispatch with the same program.
    params.addend = 200;
    CHECK(Graphics::WriteBuffer(parameterBuffer, ByteView{&params, sizeof params}, reason));
    if (!Graphics::DispatchCompute(program, bindings, 3, 1, 1, 1)) {
        std::printf("graphics_compute combine re-dispatch failed\n");
        return 1;
    }
    CHECK(Graphics::ReadBuffer(outputBuffer, output.data(), output.size() * sizeof(std::uint32_t),
                               reason));
    for (std::uint32_t i = 0; i < Count; ++i)
        CHECK(output[i] == input[i] + 200);

    Graphics::Destroy(program);
    Graphics::Destroy(inputBuffer);
    Graphics::Destroy(outputBuffer);
    Graphics::Destroy(parameterBuffer);
    return 0;
}
#endif

#ifdef MDS_COMPUTE_SAMPLE_SPV
int TestComputeTexture(GraphicsHost& host, std::string& reason) {
    std::vector<std::uint8_t> spirv;
    CHECK(LoadFile(MDS_COMPUTE_SAMPLE_SPV, spirv));
    constexpr std::uint32_t Count = 64;
    std::vector<std::uint8_t> pixels(Count * 4);
    for (std::uint32_t i = 0; i < Count; ++i) {
        pixels[i * 4 + 0] = static_cast<std::uint8_t>(i * 4);
        pixels[i * 4 + 1] = 0;
        pixels[i * 4 + 2] = 0;
        pixels[i * 4 + 3] = 255;
    }
    TextureDesc textureDescription;
    textureDescription.width = Count;
    textureDescription.height = 1;
    textureDescription.format = GraphicsFormat::Rgba8Unorm;
    textureDescription.mips = TextureMipPolicy::SingleLevel;
    const auto texture =
        Graphics::CreateTexture(textureDescription, ByteView{pixels.data(), pixels.size()}, reason);
    CHECK(texture);

    std::vector<std::uint32_t> initial(Count, 0);
    const auto output = Graphics::CreateBuffer(
        BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)},
        ByteView{initial.data(), initial.size() * sizeof(std::uint32_t)}, reason);
    CHECK(output);

    ComputeProgramDesc description;
    description.name = "compute_sample";
    description.spirv = std::move(spirv);
    ShaderBinding outputBinding;
    outputBinding.kind = ShaderBindingKind::StorageBuffer;
    outputBinding.slot = 0;
    outputBinding.stages = 4;
    description.bindings.push_back(outputBinding);
    ShaderBinding textureBinding;
    textureBinding.kind = ShaderBindingKind::Texture;
    textureBinding.slot = 1;
    textureBinding.stages = 4;
    description.bindings.push_back(textureBinding);
    ShaderBinding samplerBinding;
    samplerBinding.kind = ShaderBindingKind::Sampler;
    samplerBinding.slot = 2;
    samplerBinding.stages = 4;
    description.bindings.push_back(samplerBinding);
    const auto program = Graphics::CreateComputeProgram(description, reason);
    if (!program) {
        std::printf("graphics_compute sample program failed: %s\n", reason.c_str());
        return 1;
    }

    ComputeBindings bindings;
    bindings.buffers.push_back({0, output});
    bindings.textures.push_back({1, texture});
    bindings.samplers.push_back({2, true, true});
    const auto dispatched = Graphics::DispatchCompute(program, bindings, 1, 1, 1);
    if (!dispatched) {
        std::printf("graphics_compute sample dispatch failed: %s\n", dispatched.reason.c_str());
        return 1;
    }
    std::vector<std::uint32_t> result(Count, 0);
    CHECK(
        Graphics::ReadBuffer(output, result.data(), result.size() * sizeof(std::uint32_t), reason));
    for (std::uint32_t i = 0; i < Count; ++i) {
        const int expected = static_cast<int>(i * 4);
        if (static_cast<int>(result[i]) < expected - 1 ||
            static_cast<int>(result[i]) > expected + 1) {
            std::printf("graphics_compute sample mismatch at %u: %u (expected %d)\n", i, result[i],
                        expected);
            return 1;
        }
    }
    // Graph lowering must preserve the same texture/sampler binding set.
    auto target = Graphics::CreateRenderTexture(
        RenderTextureDesc{16, 16, GraphicsFormat::Rgba8Unorm,
                          TextureAccess::ColorAttachment | TextureAccess::Sampled |
                              TextureAccess::CopySource},
        reason);
    if (!target) {
        std::printf("graphics_compute sample target failed: %s\n", reason.c_str());
        return 1;
    }
    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto targetHandle = graph.ImportTexture(target);
    auto samplePass = graph.AddPass("sample");
    RenderGraphComputeBindings graphBindings;
    graphBindings.graphTextures.push_back({1, graph.ImportTexture(texture)});
    graphBindings.buffers.push_back({0, graph.ImportBuffer(output)});
    graphBindings.samplers = bindings.samplers;
    samplePass.DispatchCompute(program, graphBindings, 1, 1, 1);
    auto clearPass = graph.AddPass("clear");
    clearPass.UseColorBuffer(targetHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 1, 1});
    graph.SetFinalOutput(targetHandle);
    CHECK(graph.End(reason));
    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    if (!graph.Compile(commands, finalTarget, reason)) {
        std::printf("graphics_compute sample graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(host.SubmitCommandBuffer(commands, nullptr, reason));
    std::vector<std::uint32_t> graphResult(Count, 0);
    CHECK(Graphics::ReadBuffer(output, graphResult.data(),
                               graphResult.size() * sizeof(std::uint32_t), reason));
    for (std::uint32_t i = 0; i < Count; ++i) {
        const int expected = static_cast<int>(i * 4);
        if (static_cast<int>(graphResult[i]) < expected - 1 ||
            static_cast<int>(graphResult[i]) > expected + 1) {
            std::printf("graphics_compute sample graph mismatch at %u: %u (expected %d)\n", i,
                        graphResult[i], expected);
            return 1;
        }
    }
    Graphics::Destroy(target);

    Graphics::Destroy(program);
    Graphics::Destroy(texture);
    Graphics::Destroy(output);
    return 0;
}
#endif

#ifdef MDS_COMPUTE_STORAGE_SPV
int TestComputeStorageTexture(GraphicsHost& host, std::string& reason) {
    std::vector<std::uint8_t> spirv;
    CHECK(LoadFile(MDS_COMPUTE_STORAGE_SPV, spirv));
    constexpr std::uint32_t Count = 64;
    const auto texture = Graphics::CreateComputeTexture(
        ComputeTextureDesc{Count, 1, GraphicsFormat::Rgba8Unorm}, reason);
    CHECK(texture);
    std::vector<std::uint32_t> initial(Count, 0);
    const auto output = Graphics::CreateBuffer(
        BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)},
        ByteView{initial.data(), initial.size() * sizeof(std::uint32_t)}, reason);
    CHECK(output);

    ComputeProgramDesc description;
    description.name = "compute_storage";
    description.spirv = std::move(spirv);
    ShaderBinding textureBinding;
    textureBinding.kind = ShaderBindingKind::StorageTexture;
    textureBinding.slot = 0;
    textureBinding.stages = 4;
    description.bindings.push_back(textureBinding);
    ShaderBinding outputBinding;
    outputBinding.kind = ShaderBindingKind::StorageBuffer;
    outputBinding.slot = 1;
    outputBinding.stages = 4;
    description.bindings.push_back(outputBinding);
    const auto program = Graphics::CreateComputeProgram(description, reason);
    if (!program) {
        std::printf("graphics_compute storage program failed: %s\n", reason.c_str());
        return 1;
    }

    ComputeBindings bindings;
    bindings.storageTextures.push_back({0, texture});
    bindings.buffers.push_back({1, output});
    const auto dispatched = Graphics::DispatchCompute(program, bindings, 1, 1, 1);
    if (!dispatched) {
        std::printf("graphics_compute storage dispatch failed: %s\n", dispatched.reason.c_str());
        return 1;
    }

    std::vector<std::uint8_t> pixels(Count * 4);
    CHECK(Graphics::ReadComputeTexture(texture, pixels.data(), Count * 4, pixels.size(), reason));
    for (std::uint32_t i = 0; i < Count; ++i) {
        const int expected = static_cast<int>((i / 63.0f) * 255.0f);
        if (std::abs(static_cast<int>(pixels[i * 4]) - expected) > 1 ||
            std::abs(static_cast<int>(pixels[i * 4 + 1]) - 128) > 1 ||
            std::abs(static_cast<int>(pixels[i * 4 + 2]) - 64) > 1 || pixels[i * 4 + 3] != 255) {
            std::printf("graphics_compute storage pixel mismatch at %u: %u,%u,%u,%u\n", i,
                        pixels[i * 4], pixels[i * 4 + 1], pixels[i * 4 + 2], pixels[i * 4 + 3]);
            return 1;
        }
    }
    std::vector<std::uint32_t> values(Count, 0);
    CHECK(
        Graphics::ReadBuffer(output, values.data(), values.size() * sizeof(std::uint32_t), reason));
    for (std::uint32_t i = 0; i < Count; ++i)
        CHECK(values[i] == i * 3 + 1);

    // The same storage bindings must survive RenderGraph lowering.
    auto target = Graphics::CreateRenderTexture(
        RenderTextureDesc{16, 16, GraphicsFormat::Rgba8Unorm,
                          TextureAccess::ColorAttachment | TextureAccess::Sampled |
                              TextureAccess::CopySource},
        reason);
    CHECK(target);
    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto targetHandle = graph.ImportTexture(target);
    const auto graphStorage = graph.ImportComputeTexture(texture);
    const auto graphOutput = graph.ImportBuffer(output);
    auto storagePass = graph.AddPass("storage");
    RenderGraphComputeBindings storageBindings;
    storageBindings.graphStorageTextures.push_back({0, graphStorage});
    storageBindings.buffers.push_back({1, graphOutput});
    storagePass.DispatchCompute(program, storageBindings, 1, 1, 1);
    auto clearPass = graph.AddPass("clear");
    clearPass.UseColorBuffer(targetHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
    graph.SetFinalOutput(targetHandle);
    CHECK(graph.End(reason));
    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    if (!graph.Compile(commands, finalTarget, reason)) {
        std::printf("graphics_compute storage graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(host.SubmitCommandBuffer(commands, nullptr, reason));
    std::vector<std::uint8_t> graphPixels(Count * 4);
    CHECK(Graphics::ReadComputeTexture(texture, graphPixels.data(), Count * 4, graphPixels.size(),
                                       reason));
    for (std::uint32_t i = 0; i < Count; ++i) {
        const int expected = static_cast<int>((i / 63.0f) * 255.0f);
        if (std::abs(static_cast<int>(graphPixels[i * 4]) - expected) > 1) {
            std::printf("graphics_compute storage graph pixel mismatch at %u: %u\n", i,
                        graphPixels[i * 4]);
            return 1;
        }
    }
    Graphics::Destroy(target);

    Graphics::Destroy(program);
    Graphics::Destroy(texture);
    Graphics::Destroy(output);
    return 0;
}
#endif

} // namespace

int main() {
#ifdef MDS_COMPUTE_FILL_SPV
    std::vector<std::uint8_t> spirv;
    if (!LoadFile(MDS_COMPUTE_FILL_SPV, spirv)) {
        std::printf("graphics_compute skipped: missing spirv fixture\n");
        return 77;
    }
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(32, 32, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_compute skipped: %s\n", reason.c_str());
        return 77;
    }

    constexpr std::uint32_t Count = 64;
    std::vector<std::uint32_t> initial(Count, 0);
    const auto buffer = Graphics::CreateBuffer(
        BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)},
        ByteView{initial.data(), initial.size() * sizeof(std::uint32_t)}, reason);
    if (!buffer) {
        std::printf("graphics_compute buffer failed: %s\n", reason.c_str());
        return 1;
    }

    ComputeProgramDesc description;
    description.name = "compute_fill";
    description.spirv = std::move(spirv);
    ShaderBinding storage;
    storage.kind = ShaderBindingKind::StorageBuffer;
    storage.slot = 0;
    storage.stages = 4;
    description.bindings.push_back(storage);
    const auto program = Graphics::CreateComputeProgram(description, reason);
    if (!program) {
        std::printf("graphics_compute program failed: %s\n", reason.c_str());
        return 1;
    }

    const ComputeBufferBinding binding{0, buffer};
    const auto dispatched = Graphics::DispatchCompute(program, &binding, 1, 1, 1, 1);
    if (!dispatched) {
        std::printf("graphics_compute dispatch failed: %s\n", dispatched.reason.c_str());
        return 1;
    }

    std::vector<std::uint32_t> output(Count, 0);
    if (!Graphics::ReadBuffer(buffer, output.data(), output.size() * sizeof(std::uint32_t),
                              reason)) {
        std::printf("graphics_compute readback failed: %s\n", reason.c_str());
        return 1;
    }
    for (std::uint32_t i = 0; i < Count; ++i) {
        if (output[i] != i * 2 + 1) {
            std::printf("graphics_compute mismatch at %u: %u\n", i, output[i]);
            return 1;
        }
    }

    if (Graphics::Info().features.asyncCompute) {
        const auto asyncBuffer = Graphics::CreateBuffer(
            BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)},
            ByteView{initial.data(), initial.size() * sizeof(std::uint32_t)}, reason);
        CHECK(asyncBuffer);
        const ComputeBufferBinding asyncBinding{0, asyncBuffer};
        ComputeFence fence;
        const auto asyncResult = Graphics::DispatchComputeAsync(
            program, ComputeBindings{{asyncBinding}, {}, {}, {}}, 1, 1, 1, fence);
        if (!asyncResult) {
            std::printf("graphics_compute async dispatch failed: %s\n", asyncResult.reason.c_str());
            return 1;
        }
        CHECK(fence.IsValid());
        CHECK(fence.Wait(5000));
        CHECK(fence.IsComplete());
        std::vector<std::uint32_t> asyncOutput(Count, 0);
        CHECK(Graphics::ReadBuffer(asyncBuffer, asyncOutput.data(),
                                   asyncOutput.size() * sizeof(std::uint32_t), reason));
        for (std::uint32_t i = 0; i < Count; ++i)
            CHECK(asyncOutput[i] == i * 2 + 1);
        auto waitTarget = Graphics::CreateRenderTexture(
            RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                              TextureAccess::ColorAttachment | TextureAccess::Sampled |
                                  TextureAccess::CopySource},
            reason);
        CHECK(waitTarget);
        RenderGraph waitGraph;
        CHECK(waitGraph.Begin(reason));
        const auto waitTargetHandle = waitGraph.ImportTexture(waitTarget);
        auto waitClear = waitGraph.AddPass("wait_clear");
        waitClear.UseColorBuffer(waitTargetHandle, 0, LoadOp::Clear, StoreOp::Store,
                                 Color{0, 1, 0, 1});
        waitGraph.SetFinalOutput(waitTargetHandle);
        CHECK(waitGraph.End(reason));
        CommandBuffer waitCommands;
        RenderTextureHandle waitFinal;
        if (!waitGraph.Compile(waitCommands, waitFinal, reason)) {
            std::printf("graphics_compute wait compile failed: %s\n", reason.c_str());
            return 1;
        }
        GraphicsFence waitFence;
        if (!host->SubmitCommandBuffer(waitCommands, &waitFence, reason)) {
            std::printf("graphics_compute wait submit failed: %s\n", reason.c_str());
            return 1;
        }
        ComputeFence waitedFence;
        const auto waited = Graphics::DispatchComputeAsync(
            program, ComputeBindings{{asyncBinding}, {}, {}, {}}, 1, 1, 1, &waitFence, waitedFence);
        if (!waited) {
            std::printf("graphics_compute async wait dispatch failed: %s\n", waited.reason.c_str());
            return 1;
        }
        CHECK(waitedFence.Wait(5000));
        CHECK(Graphics::ReadBuffer(asyncBuffer, asyncOutput.data(),
                                   asyncOutput.size() * sizeof(std::uint32_t), reason));
        for (std::uint32_t i = 0; i < Count; ++i)
            CHECK(asyncOutput[i] == i * 2 + 1);
        // Host-side compute -> graphics dependency: submit graphics only after
        // the outstanding asynchronous compute fence completes.
        ComputeFence pendingCompute;
        const auto pending = Graphics::DispatchComputeAsync(
            program, ComputeBindings{{asyncBinding}, {}, {}, {}}, 1, 1, 1, pendingCompute);
        if (!pending) {
            std::printf("graphics_compute pending async failed: %s\n", pending.reason.c_str());
            return 1;
        }
        auto syncTarget = Graphics::CreateRenderTexture(
            RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                              TextureAccess::ColorAttachment | TextureAccess::Sampled |
                                  TextureAccess::CopySource},
            reason);
        CHECK(syncTarget);
        RenderGraph syncGraph;
        CHECK(syncGraph.Begin(reason));
        const auto syncHandle = syncGraph.ImportTexture(syncTarget);
        auto syncClear = syncGraph.AddPass("sync_clear");
        syncClear.UseColorBuffer(syncHandle, 0, LoadOp::Clear, StoreOp::Store, Color{1, 0, 0, 1});
        syncGraph.SetFinalOutput(syncHandle);
        CHECK(syncGraph.End(reason));
        CommandBuffer syncCommands;
        RenderTextureHandle syncFinal;
        CHECK(syncGraph.Compile(syncCommands, syncFinal, reason));
        GraphicsFence syncFence;
        if (!host->SubmitCommandBuffer(syncCommands, &syncFence, &pendingCompute, reason)) {
            std::printf("graphics_compute sync submit failed: %s\n", reason.c_str());
            return 1;
        }
        CHECK(syncFence.Wait(5000));
        CHECK(Graphics::ReadBuffer(asyncBuffer, asyncOutput.data(),
                                   asyncOutput.size() * sizeof(std::uint32_t), reason));
        for (std::uint32_t i = 0; i < Count; ++i)
            CHECK(asyncOutput[i] == i * 2 + 1);
        Graphics::Destroy(syncTarget);

        Graphics::Destroy(waitTarget);
        std::puts("graphics_compute async path exercised");
        Graphics::Destroy(asyncBuffer);
    } else {
        std::printf("graphics_compute async skipped: no async compute queue\n");
    }

    // The graph API exposes the same compute dispatch as a synchronous pass
    // before render recording. Validate the full graph lowering path too.
    const auto graphBuffer = Graphics::CreateBuffer(
        BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)},
        ByteView{initial.data(), initial.size() * sizeof(std::uint32_t)}, reason);
    if (!graphBuffer) {
        std::printf("graphics_compute graph buffer failed: %s\n", reason.c_str());
        return 1;
    }
    auto target = Graphics::CreateRenderTexture(
        RenderTextureDesc{16, 16, GraphicsFormat::Rgba8Unorm,
                          TextureAccess::ColorAttachment | TextureAccess::Sampled |
                              TextureAccess::CopySource},
        reason);
    if (!target) {
        std::printf("graphics_compute target failed: %s\n", reason.c_str());
        return 1;
    }
    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto targetHandle = graph.ImportTexture(target);
    const auto graphBufferHandle = graph.ImportBuffer(graphBuffer);
    auto compute = graph.AddPass("compute");
    RenderGraphComputeBindings graphBindings;
    graphBindings.buffers.push_back({0, graphBufferHandle});
    compute.DispatchComputeAsync(program, graphBindings, 1, 1, 1);
    const auto syncBuffer = Graphics::CreateBuffer(
        BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)},
        ByteView{initial.data(), initial.size() * sizeof(std::uint32_t)}, reason);
    CHECK(syncBuffer);
    const auto syncBufferHandle = graph.ImportBuffer(syncBuffer);
    auto syncPass = graph.AddPass("sync_compute");
    RenderGraphComputeBindings syncBindings;
    syncBindings.buffers.push_back({0, syncBufferHandle});
    syncPass.DispatchCompute(program, syncBindings, 1, 1, 1);
    auto clear = graph.AddPass("clear");
    clear.UseColorBuffer(targetHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 1, 0, 1});
    graph.SetFinalOutput(targetHandle);
    CHECK(graph.End(reason));
    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    if (!graph.Compile(commands, finalTarget, reason)) {
        std::printf("graphics_compute graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(graph.Stats().computePasses == 2);
    CHECK(graph.Stats().asyncComputePasses == 1);
    GraphicsFence graphSubmitFence;
    CHECK(host->SubmitCommandBuffer(commands, &graphSubmitFence, reason));
    CHECK(graphSubmitFence.Wait(5000));
    std::vector<std::uint32_t> graphOutput(Count, 0);
    if (!Graphics::ReadBuffer(graphBuffer, graphOutput.data(),
                              graphOutput.size() * sizeof(std::uint32_t), reason)) {
        std::printf("graphics_compute graph readback failed: %s\n", reason.c_str());
        return 1;
    }
    for (std::uint32_t i = 0; i < Count; ++i) {
        if (graphOutput[i] != i * 2 + 1) {
            std::printf("graphics_compute graph mismatch at %u: %u\n", i, graphOutput[i]);
            return 1;
        }
    }
    std::vector<std::uint32_t> syncOutput(Count, 0);
    CHECK(Graphics::ReadBuffer(syncBuffer, syncOutput.data(),
                               syncOutput.size() * sizeof(std::uint32_t), reason));
    for (std::uint32_t i = 0; i < Count; ++i)
        CHECK(syncOutput[i] == i * 2 + 1);
    Graphics::Destroy(syncBuffer);
    Graphics::Destroy(target);
    Graphics::Destroy(graphBuffer);

#ifdef MDS_COMPUTE_COMBINE_SPV
    if (const auto result = TestMultiResourceCompute(*host, reason))
        return result;
#endif
#ifdef MDS_COMPUTE_SAMPLE_SPV
    if (const auto result = TestComputeTexture(*host, reason))
        return result;
#endif
#ifdef MDS_COMPUTE_STORAGE_SPV
    if (const auto result = TestComputeStorageTexture(*host, reason))
        return result;
#endif

    {
        RenderGraphOptions recycleOptions;
        recycleOptions.recycleOwnedBuffers = true;
        RenderGraph recycleGraph(recycleOptions);
        CHECK(recycleGraph.Begin(reason));
        const auto first = recycleGraph.CreateBuffer(
            BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)});
        CHECK(first);
        CHECK(recycleGraph.End(reason));
        CHECK(recycleGraph.Begin(reason));
        const auto second = recycleGraph.CreateBuffer(
            BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)});
        CHECK(second);
        CHECK(recycleGraph.Stats().reusedBuffers == 1);
        CHECK(recycleGraph.ResolveBuffer(second));
        CHECK(recycleGraph.End(reason));
    }

    {
        auto transientTarget = Graphics::CreateRenderTexture(
            RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                              TextureAccess::ColorAttachment | TextureAccess::Sampled |
                                  TextureAccess::CopySource},
            reason);
        CHECK(transientTarget);
        RenderGraph transientGraph;
        CHECK(transientGraph.Begin(reason));
        const auto transientTargetHandle = transientGraph.ImportTexture(transientTarget);
        const auto transientBuffer = transientGraph.CreateBuffer(
            BufferDesc{BufferUsage::Structured, Count * sizeof(std::uint32_t)},
            ByteView{initial.data(), initial.size() * sizeof(std::uint32_t)});
        CHECK(transientBuffer);
        RenderGraphComputeBindings transientBindings;
        transientBindings.buffers.push_back({0, transientBuffer});
        auto transientPass = transientGraph.AddPass("transient_compute");
        transientPass.DispatchCompute(program, transientBindings, 1, 1, 1);
        auto transientClear = transientGraph.AddPass("transient_clear");
        transientClear.UseColorBuffer(transientTargetHandle, 0, LoadOp::Clear, StoreOp::Store,
                                      Color{0, 0, 1, 1});
        transientGraph.SetFinalOutput(transientTargetHandle);
        CHECK(transientGraph.End(reason));
        CommandBuffer transientCommands;
        RenderTextureHandle transientFinal;
        CHECK(transientGraph.Compile(transientCommands, transientFinal, reason));
        GraphicsFence transientFence;
        CHECK(host->SubmitCommandBuffer(transientCommands, &transientFence, reason));
        CHECK(transientFence.Wait(5000));
        const auto resolved = transientGraph.ResolveBuffer(transientBuffer);
        CHECK(resolved);
        std::vector<std::uint32_t> transientOutput(Count, 0);
        CHECK(Graphics::ReadBuffer(resolved, transientOutput.data(),
                                   transientOutput.size() * sizeof(std::uint32_t), reason));
        for (std::uint32_t i = 0; i < Count; ++i)
            CHECK(transientOutput[i] == i * 2 + 1);
        Graphics::Destroy(transientTarget);
    }

    auto asyncFrameTarget = Graphics::CreateRenderTexture(
        RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                          TextureAccess::ColorAttachment | TextureAccess::Sampled |
                              TextureAccess::CopySource},
        reason);
    CHECK(asyncFrameTarget);
    RenderGraph asyncFrameGraph;
    CHECK(asyncFrameGraph.Begin(reason));
    const auto asyncFrameHandle = asyncFrameGraph.ImportTexture(asyncFrameTarget);
    auto asyncFrameClear = asyncFrameGraph.AddPass("async_frame_clear");
    asyncFrameClear.UseColorBuffer(asyncFrameHandle, 0, LoadOp::Clear, StoreOp::Store,
                                   Color{0, 1, 0, 1});
    asyncFrameGraph.SetFinalOutput(asyncFrameHandle);
    CHECK(asyncFrameGraph.End(reason));
    CommandBuffer asyncFrameCommands;
    RenderTextureHandle asyncFrameFinal;
    CHECK(asyncFrameGraph.Compile(asyncFrameCommands, asyncFrameFinal, reason));
    GraphicsFence asyncFrameCompletion;
    const auto asyncFrameSubmitted = Graphics::ExecuteCommandBufferAsync(
        asyncFrameCommands, ComputeQueueType::Default, asyncFrameCompletion);
    if (!asyncFrameSubmitted) {
        std::printf("graphics_compute async frame failed: %s\n",
                    asyncFrameSubmitted.reason.c_str());
        return 1;
    }
    CHECK(asyncFrameCompletion.IsValid());
    CHECK(asyncFrameCompletion.Wait(5000));
    CHECK(host->WaitForPending(5000, reason));
    CHECK(Graphics::WaitForPending(5000, reason));
    RenderTargetReadback asyncReadback;
    CHECK(host->ReadTarget(asyncFrameTarget, asyncReadback, reason));
    Graphics::Destroy(asyncFrameTarget);

    Graphics::Destroy(program);
    Graphics::Destroy(buffer);
    std::puts("graphics_compute passed");
    return 0;
#else
    std::printf("graphics_compute skipped: Vulkan SPIR-V fixture not built\n");
    return 77;
#endif
}
