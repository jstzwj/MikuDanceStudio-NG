#include "mikudancestudio/rhi.hpp"
#include "mikudancestudio/rhi_shader.hpp"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace mikudancestudio::rhi;

namespace {
int Fail(int line, const char* what) {
    std::printf("rhi_compute_contract: line %d: %s\n", line, what);
    return line;
}
#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)
} // namespace

int main() {
    auto device = CreateNullDevice();
    CHECK(device);

    constexpr std::uint32_t Count = 16;
    std::vector<std::uint32_t> initial(Count);
    for (std::uint32_t i = 0; i < Count; ++i)
        initial[i] = i + 7;
    const auto buffer = device->CreateBuffer(
        BufferDesc{BufferUsage::Storage, Count * sizeof(std::uint32_t)}, initial.data());
    CHECK(buffer);

    std::uint32_t dummy[8]{};
    ComputeProgramDesc program;
    program.name = "null_compute";
    program.module.stage = ShaderStage::Compute;
    program.module.hlsl = "RWStructuredBuffer<uint> values : register(u0); [numthreads(1,1,1)] "
                          "void main(uint3 id : SV_DispatchThreadID) { values[0] = id.x; }";
    program.module.spirv = SnapshotBytes::CopySealed(dummy, sizeof dummy);
    ShaderBinding storage;
    storage.kind = ShaderBindingKind::StorageBuffer;
    storage.slot = 0;
    storage.stages = unsigned(ShaderStage::Compute);
    program.bindings.push_back(storage);
    CHECK(device->PrepareComputeProgram(program));

    const ComputeBinding binding{0, buffer};
    CHECK(
        device->DispatchCompute(program, &binding, 1, nullptr, 0, nullptr, 0, nullptr, 0, 1, 1, 1));

    std::vector<std::uint32_t> output(Count, 0);
    CHECK(device->ReadBuffer(buffer, output.data(), output.size() * sizeof(std::uint32_t)));
    for (std::uint32_t i = 0; i < Count; ++i)
        CHECK(output[i] == initial[i]);
    // Texture/sampler compute contract (Null validates resources, no GPU work).
    TextureDesc textureDescription;
    textureDescription.width = 2;
    textureDescription.height = 2;
    textureDescription.format = TextureFormat::Rgba8;
    const auto texture = device->CreateTexture(textureDescription);
    CHECK(texture);
    std::uint8_t pixels[16]{};
    for (std::uint8_t i = 0; i < 16; ++i)
        pixels[i] = i;
    CHECK(device->UploadTexture(texture, TexturePixels{pixels, 8, sizeof pixels}));
    ComputeProgramDesc sampled;
    sampled.name = "null_sample";
    sampled.module.stage = ShaderStage::Compute;
    sampled.module.entry = "main";
    sampled.module.spirv = SnapshotBytes::CopySealed(dummy, sizeof dummy);
    ShaderBinding storageBinding;
    storageBinding.kind = ShaderBindingKind::StorageBuffer;
    storageBinding.slot = 0;
    storageBinding.stages = unsigned(ShaderStage::Compute);
    sampled.bindings.push_back(storageBinding);
    ShaderBinding textureBinding;
    textureBinding.kind = ShaderBindingKind::Texture;
    textureBinding.slot = 1;
    textureBinding.stages = unsigned(ShaderStage::Compute);
    sampled.bindings.push_back(textureBinding);
    ShaderBinding samplerBinding;
    samplerBinding.kind = ShaderBindingKind::Sampler;
    samplerBinding.slot = 2;
    samplerBinding.stages = unsigned(ShaderStage::Compute);
    sampled.bindings.push_back(samplerBinding);
    CHECK(device->PrepareComputeProgram(sampled));
    const ComputeTextureBinding sampledTexture{1, texture};
    const ComputeSamplerBinding sampledSampler{2, {}};
    CHECK(device->DispatchCompute(sampled, &binding, 1, &sampledTexture, 1, nullptr, 0,
                                  &sampledSampler, 1, 1, 1, 1));
    const auto asyncToken = device->DispatchComputeAsync(program, &binding, 1, nullptr, 0, nullptr,
                                                         0, nullptr, 0, 1, 1, 1, {});
    CHECK(asyncToken);
    CHECK(device->PollCompute(asyncToken) == CompletionState::Complete);
    CHECK(device->WaitCompute(asyncToken, 0));
    CHECK(device->Destroy(texture));
    CHECK(device->Destroy(buffer));
    std::puts("rhi_compute_contract passed");
    return 0;
}
