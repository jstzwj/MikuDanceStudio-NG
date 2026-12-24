#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/program.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include <cstdio>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <d3dcompiler.h>
#include <wrl/client.h>
#endif
#if defined(MDS_DXIL_CONTRACT)
// dxc emits the blob as `const BYTE[]`.
typedef unsigned char BYTE;
#include "dxil_contract.hpp"
#endif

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

#if defined(_WIN32)
// D3D compute path: the default Windows backends must run the same portable
// compute contract without SPIR-V fixtures. The program uses HLSL source, so it
// exercises runtime cs_5_0 compilation plus storage buffer, constant buffer and
// storage texture bindings, and the RenderGraph lowering of a compute pass.
int TestD3DCompute(GraphicsDeviceType deviceType, const char* label) {
    std::string reason;
    std::printf("graphics_compute %s: start\n", label);
    auto host = GraphicsHost::CreateOffscreen(32, 32, deviceType, reason);
    if (!host) {
        std::printf("graphics_compute skipped: %s\n", reason.c_str());
        return 77;
    }
    if (!Graphics::Info().features.compute) {
        std::printf("graphics_compute skipped: backend reports no compute\n");
        return 77;
    }
    constexpr std::uint32_t Count = 64;
    std::vector<std::uint32_t> initial(Count), output(Count, 0);
    for (std::uint32_t i = 0; i < Count; ++i)
        initial[i] = i;
    BufferDesc structured;
    structured.usage = BufferUsage::Structured;
    structured.size = Count * sizeof(std::uint32_t);
    structured.stride = sizeof(std::uint32_t);
    const auto values = Graphics::CreateBuffer(
        structured, ByteView{initial.data(), initial.size() * sizeof(std::uint32_t)}, reason);
    if (!values) {
        std::printf("graphics_compute buffer failed: %s\n", reason.c_str());
        return 1;
    }
    struct alignas(16) Params {
        std::uint32_t addend = 0;
        std::uint32_t count = 0;
        std::uint32_t reserved[2]{};
    } params;
    params.addend = 17;
    params.count = Count;
    const auto constants = Graphics::CreateBuffer(BufferDesc{BufferUsage::Constant, sizeof(Params)},
                                                  ByteView{&params, sizeof params}, reason);
    if (!constants) {
        std::printf("graphics_compute constants failed: %s\n", reason.c_str());
        return 1;
    }
    const auto texture = Graphics::CreateComputeTexture(
        ComputeTextureDesc{Count, 1, GraphicsFormat::Rgba8Unorm}, reason);
    if (!texture) {
        std::printf("graphics_compute storage texture failed: %s\n", reason.c_str());
        return 1;
    }

    ComputeProgramDesc description;
    description.name = "compute_d3d11";
    description.hlsl = R"(
cbuffer Params : register(b2) {
    uint addend;
    uint count;
};
RWStructuredBuffer<uint> values : register(u0);
RWTexture2D<float4> target : register(u1);
[numthreads(8, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    values[i] = values[i] * 2 + addend;
    target[uint2(i, 0)] = float4(float(i) / 63.0, 0.25, 0.5, 1.0);
}
)";
    ShaderBinding storage;
    storage.kind = ShaderBindingKind::StorageBuffer;
    storage.slot = 0;
    storage.stages = 4;
    description.bindings.push_back(storage);
    ShaderBinding target;
    target.kind = ShaderBindingKind::StorageTexture;
    target.slot = 1;
    target.stages = 4;
    description.bindings.push_back(target);
    ShaderBinding parameters;
    parameters.kind = ShaderBindingKind::Constants;
    parameters.slot = 2;
    parameters.stages = 4;
    parameters.bytes = sizeof(Params);
    description.bindings.push_back(parameters);
    const auto program = Graphics::CreateComputeProgram(description, reason);
    if (!program) {
        std::printf("graphics_compute program failed: %s\n", reason.c_str());
        return 1;
    }

    ComputeBindings bindings;
    bindings.buffers.push_back({0, values});
    bindings.storageTextures.push_back({1, texture});
    bindings.buffers.push_back({2, constants});
    const auto dispatched = Graphics::DispatchCompute(program, bindings, Count / 8, 1, 1);
    if (!dispatched) {
        std::printf("graphics_compute dispatch failed: %s\n", dispatched.reason.c_str());
        return 1;
    }
    if (!Graphics::ReadBuffer(values, output.data(), output.size() * sizeof(std::uint32_t),
                              reason)) {
        std::printf("graphics_compute readback failed: %s\n", reason.c_str());
        return 1;
    }
    for (std::uint32_t i = 0; i < Count; ++i)
        if (output[i] != initial[i] * 2 + params.addend) {
            std::printf("graphics_compute mismatch at %u: %u\n", i, output[i]);
            return 1;
        }
    std::vector<std::uint8_t> pixels(Count * 4, 0);
    if (!Graphics::ReadComputeTexture(texture, pixels.data(), Count * 4, pixels.size(), reason)) {
        std::printf("graphics_compute texture readback failed: %s\n", reason.c_str());
        return 1;
    }
    for (std::uint32_t i = 0; i < Count; ++i) {
        const int expected = static_cast<int>((i / 63.0f) * 255.0f + 0.5f);
        if (std::abs(static_cast<int>(pixels[i * 4]) - expected) > 1 ||
            std::abs(static_cast<int>(pixels[i * 4 + 1]) - 64) > 1 ||
            std::abs(static_cast<int>(pixels[i * 4 + 2]) - 128) > 1 || pixels[i * 4 + 3] != 255) {
            std::printf("graphics_compute pixel mismatch at %u: %u,%u,%u,%u\n", i, pixels[i * 4],
                        pixels[i * 4 + 1], pixels[i * 4 + 2], pixels[i * 4 + 3]);
            return 1;
        }
    }
    // The same program from a precompiled DXBC container: the graphics layer
    // forwards ComputeProgramDesc::dxbc, so a shipped blob never recompiles.
    std::vector<std::uint8_t> dxbc;
    {
        Microsoft::WRL::ComPtr<ID3DBlob> code, errors;
        if (SUCCEEDED(D3DCompile(description.hlsl.data(), description.hlsl.size(),
                                 "compute_d3d11.hlsl", nullptr, nullptr, "main", "cs_5_0", 0, 0,
                                 &code, &errors))) {
            dxbc.resize(code->GetBufferSize());
            std::memcpy(dxbc.data(), code->GetBufferPointer(), dxbc.size());
        }
    }
    if (dxbc.empty()) {
        std::printf("graphics_compute dxbc fixture unavailable\n");
        return 1;
    }
    ComputeProgramDesc precompiled = description;
    precompiled.name = "compute_d3d11_dxbc";
    precompiled.hlsl.clear();
    precompiled.dxbc = dxbc;
    const auto dxbcProgram = Graphics::CreateComputeProgram(precompiled, reason);
    if (!dxbcProgram) {
        std::printf("graphics_compute dxbc program failed: %s\n", reason.c_str());
        return 1;
    }
    if (!Graphics::WriteBuffer(
            values, ByteView{initial.data(), initial.size() * sizeof(std::uint32_t)}, reason)) {
        std::printf("graphics_compute dxbc reset failed: %s\n", reason.c_str());
        return 1;
    }
    const auto dxbcDispatched = Graphics::DispatchCompute(dxbcProgram, bindings, Count / 8, 1, 1);
    if (!dxbcDispatched) {
        std::printf("graphics_compute dxbc dispatch failed: %s\n", dxbcDispatched.reason.c_str());
        return 1;
    }
    if (!Graphics::ReadBuffer(values, output.data(), output.size() * sizeof(std::uint32_t),
                              reason)) {
        std::printf("graphics_compute dxbc readback failed: %s\n", reason.c_str());
        return 1;
    }
    for (std::uint32_t i = 0; i < Count; ++i)
        if (output[i] != initial[i] * 2 + params.addend) {
            std::printf("graphics_compute dxbc mismatch at %u: %u\n", i, output[i]);
            return 1;
        }

#if defined(MDS_DXIL_CONTRACT)
    // Precompiled DXIL through the public ComputeProgramDesc::dxil field. DXIL
    // has no reflection, so the readOnly hint must place t0/u1/b2; the RHI-level
    // contract test covers D3D11's explicit rejection.
    if (deviceType == GraphicsDeviceType::Direct3D12) {
        const std::uint32_t sourceValues[4] = {11, 22, 33, 44};
        BufferDesc dxilStructured;
        dxilStructured.usage = BufferUsage::Structured;
        dxilStructured.size = sizeof sourceValues;
        dxilStructured.stride = sizeof(std::uint32_t);
        const auto dxilSource = Graphics::CreateBuffer(
            dxilStructured, ByteView{sourceValues, sizeof sourceValues}, reason);
        if (!dxilSource) {
            std::printf("graphics_compute dxil source failed: %s\n", reason.c_str());
            return 1;
        }
        const auto dxilTarget =
            Graphics::CreateBuffer(dxilStructured, ByteView{nullptr, 0}, reason);
        if (!dxilTarget) {
            std::printf("graphics_compute dxil target failed: %s\n", reason.c_str());
            return 1;
        }
        ComputeProgramDesc dxilDescription;
        dxilDescription.name = "compute_d3d12_dxil";
        dxilDescription.entry = "DxilCS";
        dxilDescription.dxil.assign(dxil_contract_cs, dxil_contract_cs + sizeof dxil_contract_cs);
        ShaderBinding dxilSourceBinding;
        dxilSourceBinding.kind = ShaderBindingKind::StorageBuffer;
        dxilSourceBinding.slot = 0;
        dxilSourceBinding.stages = 4;
        dxilSourceBinding.readOnly = true;
        dxilDescription.bindings.push_back(dxilSourceBinding);
        ShaderBinding dxilTargetBinding;
        dxilTargetBinding.kind = ShaderBindingKind::StorageBuffer;
        dxilTargetBinding.slot = 1;
        dxilTargetBinding.stages = 4;
        dxilDescription.bindings.push_back(dxilTargetBinding);
        ShaderBinding dxilParamsBinding;
        dxilParamsBinding.kind = ShaderBindingKind::Constants;
        dxilParamsBinding.slot = 2;
        dxilParamsBinding.stages = 4;
        dxilParamsBinding.bytes = sizeof(Params);
        dxilDescription.bindings.push_back(dxilParamsBinding);
        const auto dxilProgram = Graphics::CreateComputeProgram(dxilDescription, reason);
        if (!dxilProgram) {
            std::printf("graphics_compute dxil program failed: %s\n", reason.c_str());
            return 1;
        }
        ComputeBindings dxilBindings;
        dxilBindings.buffers.push_back({0, dxilSource});
        dxilBindings.buffers.push_back({1, dxilTarget});
        dxilBindings.buffers.push_back({2, constants});
        const auto dxilDispatched = Graphics::DispatchCompute(dxilProgram, dxilBindings, 1, 1, 1);
        if (!dxilDispatched) {
            std::printf("graphics_compute dxil dispatch failed: %s\n",
                        dxilDispatched.reason.c_str());
            return 1;
        }
        std::uint32_t dxilOutput[4] = {};
        if (!Graphics::ReadBuffer(dxilTarget, dxilOutput, sizeof dxilOutput, reason)) {
            std::printf("graphics_compute dxil readback failed: %s\n", reason.c_str());
            return 1;
        }
        for (std::uint32_t i = 0; i < 4; ++i) {
            if (dxilOutput[i] != sourceValues[i] + params.addend) {
                std::printf("graphics_compute dxil mismatch at %u: %u\n", i, dxilOutput[i]);
                return 1;
            }
        }
        Graphics::Destroy(dxilProgram);
        Graphics::Destroy(dxilTarget);
        Graphics::Destroy(dxilSource);
        std::printf("graphics_compute %s: dxil program ok\n", label);
    }
#endif

    // Asynchrony is a capability: a real second queue must complete real work,
    // and an immediate-context backend must reject it instead of faking a token.
    if (Graphics::Info().features.asyncCompute) {
        ComputeFence asyncFence;
        const auto asyncResult =
            Graphics::DispatchComputeAsync(program, bindings, Count / 8, 1, 1, asyncFence);
        if (!asyncResult || !asyncFence.IsValid()) {
            std::printf("graphics_compute async dispatch failed: %s\n", asyncResult.reason.c_str());
            return 1;
        }
        if (!asyncFence.Wait(60000)) {
            std::printf("graphics_compute async wait failed\n");
            return 1;
        }
        std::vector<std::uint32_t> asyncOutput(Count, 0);
        if (!Graphics::ReadBuffer(values, asyncOutput.data(),
                                  asyncOutput.size() * sizeof(std::uint32_t), reason)) {
            std::printf("graphics_compute async readback failed: %s\n", reason.c_str());
            return 1;
        }
        for (std::uint32_t i = 0; i < Count; ++i) {
            const auto once = initial[i] * 2 + params.addend;
            if (asyncOutput[i] != once * 2 + params.addend) {
                std::printf("graphics_compute async mismatch at %u: %u\n", i, asyncOutput[i]);
                return 1;
            }
        }
    } else {
        ComputeFence fence;
        const auto asyncResult =
            Graphics::DispatchComputeAsync(program, bindings, Count / 8, 1, 1, fence);
        if (asyncResult ||
            (!asyncResult.reason.empty() && asyncResult.reason != "async_compute_not_supported")) {
            std::printf("graphics_compute async contract failed: %s\n", asyncResult.reason.c_str());
            return 1;
        }
        if (fence.IsValid()) {
            std::printf("graphics_compute faked an async completion token\n");
            return 1;
        }
    }

    // The RenderGraph compute lowering is backend-agnostic; run the same
    // program as a graph pass so the default Windows backend covers the graph
    // path as well as the direct DispatchCompute path.
    const auto graphTarget = Graphics::CreateRenderTexture(
        RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                          TextureAccess::ColorAttachment | TextureAccess::Sampled |
                              TextureAccess::CopySource},
        reason);
    if (!graphTarget) {
        std::printf("graphics_compute graph target failed: %s\n", reason.c_str());
        return 1;
    }
    if (!Graphics::WriteBuffer(
            values, ByteView{initial.data(), initial.size() * sizeof(std::uint32_t)}, reason)) {
        std::printf("graphics_compute graph reset failed: %s\n", reason.c_str());
        return 1;
    }
    RenderGraph graph;
    if (!graph.Begin(reason)) {
        std::printf("graphics_compute graph begin failed: %s\n", reason.c_str());
        return 1;
    }
    const auto targetHandle = graph.ImportTexture(graphTarget);
    RenderGraphComputeBindings graphBindings;
    graphBindings.buffers.push_back({0, graph.ImportBuffer(values)});
    graphBindings.graphStorageTextures.push_back({1, graph.ImportComputeTexture(texture)});
    graphBindings.buffers.push_back({2, graph.ImportBuffer(constants)});
    graph.AddPass("d3d11_compute").DispatchCompute(program, graphBindings, Count / 8, 1, 1);
    auto clear = graph.AddPass("d3d11_clear");
    clear.UseColorBuffer(targetHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
    graph.SetFinalOutput(targetHandle);
    if (!graph.End(reason)) {
        std::printf("graphics_compute graph end failed: %s\n", reason.c_str());
        return 1;
    }
    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    if (!graph.Compile(commands, finalTarget, reason)) {
        std::printf("graphics_compute graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    if (!host->SubmitCommandBuffer(commands, nullptr, reason)) {
        std::printf("graphics_compute graph submit failed: %s\n", reason.c_str());
        return 1;
    }
    if (!Graphics::ReadBuffer(values, output.data(), output.size() * sizeof(std::uint32_t),
                              reason)) {
        std::printf("graphics_compute graph readback failed: %s\n", reason.c_str());
        return 1;
    }
    for (std::uint32_t i = 0; i < Count; ++i)
        if (output[i] != initial[i] * 2 + params.addend) {
            std::printf("graphics_compute graph mismatch at %u: %u\n", i, output[i]);
            return 1;
        }
    // Alternate raster submission with asynchronous compute so descriptor
    // tables, command allocators and fences are recycled every frame. A leak or
    // a removed device surfaces here instead of in the editor.
    if (Graphics::Info().features.asyncCompute) {
        for (unsigned frame = 0; frame < 100; ++frame) {
            ComputeFence loopFence;
            const auto submitted =
                Graphics::DispatchComputeAsync(program, bindings, Count / 8, 1, 1, loopFence);
            if (!submitted || !loopFence.Wait(60000)) {
                std::printf("graphics_compute async frame %u failed: %s\n", frame,
                            submitted.reason.c_str());
                return 1;
            }
            RenderGraph loopGraph;
            if (!loopGraph.Begin(reason)) {
                std::printf("graphics_compute loop graph begin failed: %s\n", reason.c_str());
                return 1;
            }
            const auto loopTarget = loopGraph.ImportTexture(graphTarget);
            auto loopClear = loopGraph.AddPass("loop_clear");
            loopClear.UseColorBuffer(loopTarget, 0, LoadOp::Clear, StoreOp::Store,
                                     Color{0, 0, 0, 1});
            loopGraph.SetFinalOutput(loopTarget);
            if (!loopGraph.End(reason)) {
                std::printf("graphics_compute loop graph end failed: %s\n", reason.c_str());
                return 1;
            }
            CommandBuffer loopCommands;
            RenderTextureHandle loopFinal;
            if (!loopGraph.Compile(loopCommands, loopFinal, reason)) {
                std::printf("graphics_compute loop graph compile failed: %s\n", reason.c_str());
                return 1;
            }
            if (!host->SubmitCommandBuffer(loopCommands, nullptr, reason)) {
                std::printf("graphics_compute loop submit failed: %s\n", reason.c_str());
                return 1;
            }
        }
        std::printf("graphics_compute %s: 100 async/raster frames ok\n", label);
    }
    Graphics::Destroy(graphTarget);

    Graphics::Destroy(program);
    Graphics::Destroy(dxbcProgram);
    Graphics::Destroy(values);
    Graphics::Destroy(constants);
    Graphics::Destroy(texture);
    std::printf("graphics_compute passed (%s)\n", label);
    return 0;
}
#endif

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#if defined(_WIN32)
    bool d3dPassed = false;
    const std::pair<GraphicsDeviceType, const char*> backends[] = {
        {GraphicsDeviceType::Direct3D11, "D3D11"}, {GraphicsDeviceType::Direct3D12, "D3D12"}};
    for (const auto& backend : backends) {
        const auto result = TestD3DCompute(backend.first, backend.second);
        if (result != 0 && result != 77)
            return result;
        d3dPassed = d3dPassed || result == 0;
    }
#else
    const bool d3dPassed = false;
#endif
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
    // Cross the Vulkan batch boundary. A separate output per dispatch catches
    // both skipped work and premature reuse of a descriptor set.
    BufferDesc local{BufferUsage::Structured, Count * sizeof(std::uint32_t)};
    local.preferDeviceLocal = true;
    std::vector<GraphicsBufferHandle> syncBuffers(33);
    for (auto& syncBuffer : syncBuffers) {
        syncBuffer = Graphics::CreateBuffer(local, ByteView{initial.data(), local.size}, reason);
        CHECK(syncBuffer);
        RenderGraphComputeBindings syncBindings;
        syncBindings.buffers.push_back({0, graph.ImportBuffer(syncBuffer)});
        graph.AddPass("sync_compute").DispatchCompute(program, syncBindings, 1, 1, 1);
    }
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
    CHECK(graph.Stats().computePasses == 1 + syncBuffers.size());
    CHECK(graph.Stats().asyncComputePasses == 1);
    GraphicsFence graphSubmitFence;
    host->SetComputeProfiling(true);
    CHECK(host->SubmitCommandBuffer(commands, &graphSubmitFence, reason));
    host->SetComputeProfiling(false);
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
    for (auto syncBuffer : syncBuffers) {
        CHECK(Graphics::ReadBuffer(syncBuffer, syncOutput.data(), local.size, reason));
        CHECK(syncOutput == graphOutput);
        Graphics::Destroy(syncBuffer);
    }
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
    return d3dPassed ? 0 : 77;
#endif
}
