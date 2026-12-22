#pragma once
#include "types.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace mikudancestudio::graphics {

// Public generic shader program description. It mirrors the portable RHI
// shader contract but contains only standard-library types. A program is
// immutable after creation; DrawMesh/Blit resolve it through MaterialDesc.
enum class ShaderStage {
    Vertex,
    Pixel,
    Compute
};
enum class ShaderBindingKind {
    Constants,
    Texture,
    Sampler,
    StorageBuffer,
    StorageTexture,
    AccelerationStructure
};
enum class ShaderValueType {
    Float,
    Float2,
    Float3,
    Float4,
    Int,
    UInt,
    Matrix4x4
};
enum class ShaderVertexFormat {
    Float2,
    Float3,
    Float4,
    Rgba8
};
// Texture sampling filter mode for public generic shader sampler bindings.
enum class SamplerFilterMode {
    Point,
    Linear
};
// Texture coordinate addressing mode for public generic shader sampler bindings.
enum class SamplerAddressMode {
    Clamp,
    Wrap
};

struct ShaderConstantMember {
    std::string name;
    ShaderValueType type = ShaderValueType::Float4;
    unsigned offset = 0;
    // Matrices are row-major float4 rows. Arrays use a 16-byte stride.
    unsigned count = 1;
};

struct ShaderBinding {
    ShaderBindingKind kind = ShaderBindingKind::Constants;
    std::uint32_t slot = 0;
    // Bit set: Vertex = 1, Pixel = 2, Compute = 4.
    std::uint32_t stages = 2;
    std::uint32_t bytes = 0;
    std::vector<ShaderConstantMember> members;
    bool srgb = false;
    SamplerFilterMode filter = SamplerFilterMode::Linear;
    SamplerAddressMode address = SamplerAddressMode::Clamp;
    std::uint32_t maxAnisotropy = 1;
    // DXIL namespace hint: read-only StorageBuffer binds as an SRV (t#),
    // writable as a UAV (u#). Reflection-based DXBC/HLSL paths ignore it.
    bool readOnly = false;
    // Optional declaration name for reflection-based D3D11 binding resolution.
    // It must match the HLSL variable/cbuffer name when set; the portable slot
    // remains the key used by dispatch bindings and the other backends.
    std::string name;
};

struct ShaderVertexInput {
    std::string semantic;
    std::uint32_t semanticIndex = 0, location = 0, offset = 0;
    ShaderVertexFormat format = ShaderVertexFormat::Float3;
};

struct ShaderModule {
    ShaderStage stage = ShaderStage::Vertex;
    std::string entry = "main";
    // DX11/DX12/Null consume HLSL. Vulkan/Metal consume SPIR-V; supply both
    // when the same program is intended to run on several backends.
    std::string hlsl;
    std::vector<std::uint8_t> spirv;
};

struct ProgramDesc {
    std::string name;
    ShaderModule vertex{ShaderStage::Vertex, "main", {}, {}};
    ShaderModule pixel{ShaderStage::Pixel, "main", {}, {}};
    std::vector<ShaderBinding> bindings;
    std::vector<ShaderVertexInput> inputs;
    // Number of float components written to each SV_TargetN output.
    std::vector<std::uint32_t> colorOutputs{4};
};

struct ComputeProgramDesc {
    std::string name;
    std::string entry = "main";
    std::string hlsl;
    std::vector<std::uint8_t> spirv;
    // Precompiled DXBC container for the D3D backends; ignored by Vulkan.
    std::vector<std::uint8_t> dxbc;
    // Precompiled DXIL container (D3D12 cs_6_x, needed for inline ray query).
    std::vector<std::uint8_t> dxil;
    // Constants, StorageBuffer, Texture, StorageTexture and Sampler bindings.
    // Sampled textures use ComputeTextureBinding; storage textures use
    // ComputeStorageTextureBinding; sampler state uses ComputeSamplerBinding.
    std::vector<ShaderBinding> bindings;
};

struct ComputeBufferBinding {
    std::uint32_t slot = 0;
    GraphicsBufferHandle buffer{};
};
struct ComputeTextureBinding {
    std::uint32_t slot = 0;
    TextureHandle texture{};
};
struct ComputeStorageTextureBinding {
    std::uint32_t slot = 0;
    ComputeTextureHandle texture{};
};
struct ComputeSamplerBinding {
    std::uint32_t slot = 0;
    bool linear = true;
    bool clamp = true;
};
struct ComputeAccelerationStructureBinding {
    std::uint32_t slot = 0;
    AccelerationStructureHandle accelerationStructure{};
};
struct ComputeBindings {
    std::vector<ComputeBufferBinding> buffers;
    std::vector<ComputeTextureBinding> textures;
    std::vector<ComputeStorageTextureBinding> storageTextures;
    std::vector<ComputeSamplerBinding> samplers;
    std::vector<ComputeAccelerationStructureBinding> accelerationStructures;
};

} // namespace mikudancestudio::graphics
