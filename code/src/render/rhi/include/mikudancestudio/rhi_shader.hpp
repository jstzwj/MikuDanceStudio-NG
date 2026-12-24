#pragma once
#include "rhi_model_pipeline.hpp"
#include "rhi_render_pass.hpp"
#include <functional>
#include <string>

namespace mikudancestudio::rhi {
enum class ShaderStage : unsigned {
    Vertex = 1,
    Pixel = 2,
    Compute = 4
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
struct ShaderConstantMember {
    std::string name;
    ShaderValueType type = ShaderValueType::Float4;
    unsigned offset = 0;
    // Matrices are explicitly row-major float4 rows. Arrays use a 16-byte
    // stride (64 bytes for float4x4); no native C++ packing is inferred.
    unsigned count = 1;
};
struct ShaderBinding {
    ShaderBindingKind kind = ShaderBindingKind::Constants;
    unsigned slot = 0, stages = unsigned(ShaderStage::Pixel), bytes = 0;
    std::vector<ShaderConstantMember> members;
    bool srgb = false;
    // DXIL has no D3DReflect path, so a precompiled shader carries its own
    // namespace hint: a read-only StorageBuffer binds as an SRV (t#), a
    // writable one as a UAV (u#). Reflection-based DXBC/HLSL paths ignore it.
    bool readOnly = false;
    // Optional declaration name for reflection-based D3D resolution. D3D11
    // resolves a named binding by its reflected variable/cbuffer name, so the
    // portable slot may differ from the native t/u/b/s register (for example
    // the photon splat at slot 13 -> u7). Vulkan ignores this field; the
    // precompiled DXIL path has no reflection and must not use names.
    std::string name;
};
struct ShaderVertexInput {
    std::string semantic;
    unsigned semanticIndex = 0, location = 0, offset = 0;
    ShaderVertexFormat format = ShaderVertexFormat::Float3;
};
struct ShaderModule {
    ShaderStage stage = ShaderStage::Vertex;
    std::string entry = "main", hlsl;
    SnapshotBytes spirv;
    // FX9 expressions use the legacy component-wise conditional operators.
    bool legacyHlsl = false;
    // Precompiled DXBC container (D3D11 cs_5_0 and D3D12 DXBC). Preferred over
    // `hlsl` by the D3D backends; Vulkan ignores it. Empty means "compile the
    // HLSL source". A nonempty blob that is not a DXBC container is rejected.
    SnapshotBytes dxbc;
    // Precompiled DXIL container (D3D12 cs_6_x, required for inline ray query).
    // Takes precedence over `dxbc` and `hlsl`; D3D11 has no DXIL path and rejects
    // it, and Vulkan ignores it.
    SnapshotBytes dxil;
};
struct ShaderProgramDesc {
    std::string name;
    ShaderModule vertex;
    ShaderModule pixel{ShaderStage::Pixel, "main", {}, {}, false};
    std::vector<ShaderBinding> bindings;
    std::vector<ShaderVertexInput> inputs;
    // Number of float components written to each dense SV_TargetN output.
    std::vector<unsigned> colorOutputs{4};
};

// Compute program contract. Constants (uniform buffers), storage buffers,
// sampled textures, storage textures and samplers are supported by the Vulkan
// compute backend.
struct ComputeProgramDesc {
    std::string name;
    ShaderModule module{ShaderStage::Compute, "main", {}, {}, false};
    std::vector<ShaderBinding> bindings;
};
struct ComputeBinding {
    unsigned slot = 0;
    Handle buffer;
};
struct ComputeTextureBinding {
    unsigned slot = 0;
    Handle texture;
};
struct ComputeStorageTextureBinding {
    unsigned slot = 0;
    Handle texture;
};
struct ComputeSamplerBinding {
    unsigned slot = 0;
    SamplerDesc sampler;
};
struct ComputeAccelerationStructureBinding {
    unsigned slot = 0;
    Handle accelerationStructure;
};
struct ComputeDispatch {
    const ComputeProgramDesc* program = nullptr; // borrowed for the synchronous call
    std::array<std::uint32_t, 3> groups{};
    std::vector<ComputeBinding> buffers;
    std::vector<ComputeTextureBinding> textures;
    std::vector<ComputeStorageTextureBinding> storageTextures;
    std::vector<ComputeSamplerBinding> samplers;
    std::vector<ComputeAccelerationStructureBinding> accelerationStructures;
};

// Immutable CPU description. Native program caches belong to each Device;
// replacement recompiles/recreates from this snapshot, never native pointers.
class ShaderProgram {
public:
    explicit ShaderProgram(ShaderProgramDesc);
    const ShaderProgramDesc description;
    const std::string key;
};
struct ShaderStencilState {
    std::uint8_t reference = 0, readMask = 255, writeMask = 255;
    DepthComparison compare = DepthComparison::Always;
    ModelStencilOp fail = ModelStencilOp::Keep, depthFail = ModelStencilOp::Keep,
                   pass = ModelStencilOp::Keep;
};
struct ShaderAlphaBlend {
    BlendFactor source, destination;
    ModelBlendOp operation;
};
struct ShaderPipeline {
    std::shared_ptr<const ShaderProgram> program;
    VertexLayout vertexLayout = VertexLayout::PositionNormalUv;
    PrimitiveTopology topology = PrimitiveTopology::TriangleList;
    BatchRasterState raster;
    std::optional<ModelViewport> viewport;
    std::uint8_t colorWriteMask = 15;
    std::vector<TextureFormat> colorFormats{TextureFormat::Rgba8};
    std::optional<ShaderStencilState> stencil;
    std::optional<ShaderAlphaBlend> alphaBlend;
};
struct ShaderConstantBinding {
    unsigned slot = 0;
    SnapshotBytes bytes;
};
struct ShaderTextureBinding {
    unsigned slot = 0;
    Handle texture;
};
struct ShaderSamplerBinding {
    unsigned slot = 0;
    SamplerDesc sampler{SamplerFilter::Linear, SamplerFilter::Linear, SamplerFilter::Linear};
    // Set by the FX9 importer for an authored sampler_state block.
    bool explicitFx9 = false;
};
struct ShaderResourceBindings {
    std::vector<ShaderConstantBinding> constants;
    std::vector<ShaderTextureBinding> textures;
    std::vector<ShaderSamplerBinding> samplers;
};
struct ShaderResult {
    bool supported = false;
    std::string reason;
    explicit operator bool() const { return supported; }
};
struct ShaderTextureInfo {
    bool valid = false, initialized = false, sampleable = false, srgb = false;
    TextureFormat format = TextureFormat::Rgba8;
};
ShaderCapabilities GraphicsShaderProfile(bool hlsl, bool spirv);
ShaderResult ValidateShaderPipeline(const ShaderPipeline&, ShaderCapabilities);
// Validate compiled layout and VS/PS linkage without a device or native API.
ShaderResult ValidateSpirvProgram(const ShaderProgramDesc&);
ShaderResult ValidateShaderTargetSupport(const Device&, const ShaderPipeline&);
ShaderResult ValidateShaderAttachments(const ShaderPipeline&, const std::vector<TextureFormat>&);
std::uint64_t ShaderConstantBytes(const ShaderPipeline&, ShaderCapabilities);
ShaderResult ValidateShaderBindings(const ShaderPipeline&, const ShaderResourceBindings&,
                                    const std::function<ShaderTextureInfo(Handle)>&);
// Allocation-time query for the first graphics profile, with explicit reasons.
ShaderResult QueryShaderTextureSupport(const Device&, const RenderTextureDesc&);
std::vector<ShaderVertexInput> StandardShaderInputs(VertexLayout);
// Reuse existing native raster/depth/blend implementations during migration.
// Material arithmetic and bindings are not part of the generic shader program.
ModelPipeline ShaderRasterAdapter(const ShaderPipeline&);
}
