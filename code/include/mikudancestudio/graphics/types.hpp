#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mikudancestudio::graphics {

enum class GraphicsDeviceType {
    Unknown,
    Null,
    Direct3D9,
    Direct3D11,
    Direct3D12,
    Vulkan,
    Metal
};
enum class GraphicsFormat {
    Rgba8Unorm,
    Rgba8Srgb,
    R8Unorm,
    R32Float,
    Rgba16Float,
    Depth24Stencil8,
    Depth32FloatStencil8,
    // Ray-MMD target formats: A8L8 is two-channel 8-bit (SMAA edge / EdgeEdge,
    // EdgeEdgeMap) and R16F is a single half-float channel (EyeLumMap,
    // AutoFocalMap). Appended so existing enum values stay stable.
    Rg8Unorm,
    R16Float
};
enum class FormatUsage {
    Render,
    Sample,
    Blend,
    Readback
};
enum class LoadOp {
    Load,
    Clear,
    Discard
};
enum class StoreOp {
    Store,
    Discard
};
enum class VertexLayout {
    PositionColor,
    PositionNormalUv,
    PositionNormalUv1,
    PositionNormalUv2,
    PositionNormalUv3,
    PositionNormalUv4
};
enum class IndexFormat {
    UInt16,
    UInt32
};
enum class BufferUsage {
    Vertex,
    Index,
    Constant,
    Structured
};
enum class CompareOp {
    Never,
    Less,
    Equal,
    LessEqual,
    Greater,
    NotEqual,
    GreaterEqual,
    Always
};
// Stencil operation for fail / depth-fail / pass. Values match the RHI and
// backend enumerations (Keep = 1) so the public state maps without a table.
enum class StencilOp {
    Keep = 1,
    Zero,
    Replace,
    IncrementSaturate,
    DecrementSaturate,
    Invert,
    IncrementWrap,
    DecrementWrap
};
enum class BlendFactor {
    Zero,
    One,
    SourceColor,
    InvSourceColor,
    SourceAlpha,
    InvSourceAlpha,
    DestinationAlpha,
    InvDestinationAlpha,
    DestinationColor,
    InvDestinationColor,
    SourceAlphaSaturate
};
enum class CullMode {
    None,
    Clockwise,
    CounterClockwise
};
enum class MaterialKind {
    BuiltinModel,
    Program
};
enum class ComputeQueueType {
    Default,
    Background,
    Urgent
};
enum class GraphicsFenceType {
    GraphicsQueueSynchronisation,
    AsyncQueueSynchronisation
};
enum class SynchronisationStage {
    VertexProcessing,
    PixelProcessing
};

enum class TextureAccess : std::uint32_t {
    ColorAttachment = 1,
    DepthStencilAttachment = 2,
    Sampled = 4,
    CopySource = 8
};
constexpr std::uint32_t operator|(TextureAccess a, TextureAccess b) {
    return std::uint32_t(a) | std::uint32_t(b);
}
constexpr std::uint32_t operator|(std::uint32_t a, TextureAccess b) {
    return a | std::uint32_t(b);
}

struct ByteView {
    const void* data = nullptr;
    std::size_t size = 0;
};

struct Color {
    float r = 0, g = 0, b = 0, a = 1;
};

struct Viewport {
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    float minDepth = 0, maxDepth = 1;
};

// Row-major, row-vector convention, matching the portable RHI boundary.
struct Matrix4x4 {
    float m[16]{};
};

enum class TextureMipPolicy {
    SingleLevel,
    GenerateLinear
};

struct TextureDesc {
    std::uint32_t width = 0, height = 0;
    GraphicsFormat format = GraphicsFormat::Rgba8Unorm;
    TextureMipPolicy mips = TextureMipPolicy::SingleLevel;
};

struct RasterState {
    bool depthTest = true, depthWrite = true, alphaBlend = true;
    CompareOp depthCompare = CompareOp::LessEqual;
    BlendFactor sourceBlend = BlendFactor::SourceAlpha;
    BlendFactor destinationBlend = BlendFactor::InvSourceAlpha;
    CullMode cull = CullMode::CounterClockwise;
    bool wireframe = false;
    // Stencil test. Ray's SSSS chain enables it with color writes off, so the
    // per-pass color write mask is part of the same state.
    bool stencilEnable = false;
    CompareOp stencilCompare = CompareOp::Always;
    StencilOp stencilFail = StencilOp::Keep;
    StencilOp stencilDepthFail = StencilOp::Keep;
    StencilOp stencilPass = StencilOp::Keep;
    std::uint8_t stencilRef = 0, stencilReadMask = 0xFF, stencilWriteMask = 0;
    // Bit i enables SV_Target i. 0 renders stencil/depth only.
    std::uint8_t colorWriteMask = 0xF;
};

struct MeshHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};
struct TextureHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};
struct RenderTextureHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};
struct MaterialHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};
struct GraphicsBufferHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};
struct ProgramHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};
struct ComputeProgramHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};
struct ComputeTextureHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};
struct AccelerationStructureHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};
struct AccelerationStructureTriangleGeometry {
    const float* positions = nullptr;
    std::uint32_t vertexCount = 0;
    std::uint32_t vertexStride = 12;
    const std::uint32_t* indices = nullptr;
    std::uint32_t indexCount = 0;
    bool opaque = true;
};
struct AccelerationStructureInstance {
    AccelerationStructureHandle blas{};
    float transform[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::uint32_t customIndex = 0;
    std::uint8_t mask = 0xFF;
    bool forceOpaque = true;
};
using TemporaryTextureId = RenderTextureHandle;

struct ComputeTextureDesc {
    std::uint32_t width = 0, height = 0;
    // Compute storage textures currently support Rgba8Unorm only.
    GraphicsFormat format = GraphicsFormat::Rgba8Unorm;
};

struct RenderTextureDesc {
    std::uint32_t width = 0, height = 0;
    GraphicsFormat format = GraphicsFormat::Rgba8Unorm;
    std::uint32_t access =
        TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    std::uint32_t mips = 1, layers = 1, samples = 1;
    // Optional cross-frame history; only RGBA8 targets can declare it.
    std::optional<Color> history;
};

struct MeshDesc {
    VertexLayout layout = VertexLayout::PositionNormalUv;
    IndexFormat indexFormat = IndexFormat::UInt16;
    ByteView vertices;
    ByteView indices;
};

struct MaterialDesc {
    MaterialKind kind = MaterialKind::BuiltinModel;
    RasterState raster;
    // Legacy scene-program id. Applications should use programHandle below;
    // this value remains for internal compiled-scene transport.
    std::uint32_t program = 0;
    // Public custom shader program. Nonzero selects the generic shader path.
    ProgramHandle programHandle{};
};

struct BufferDesc {
    BufferUsage usage = BufferUsage::Constant;
    std::size_t size = 0;
    bool dynamic = false;
    // Element stride for BufferUsage::Structured. Nonzero declares a structured
    // buffer to the backend; zero keeps a raw byte view.
    std::uint32_t stride = 0;
    bool preferDeviceLocal = false;
};

struct RenderTargetBinding {
    RenderTextureHandle texture;
    LoadOp load = LoadOp::Clear;
    StoreOp store = StoreOp::Store;
    Color clear{0, 0, 0, 1};
    float clearDepth = 1;
    std::uint8_t clearStencil = 0;
    // Optional single-sample resolve destination, used by multisampled graph
    // transport. Zero means no resolve.
    RenderTextureHandle resolve{};
};

struct FormatSupport {
    bool known = false;
    bool render = false, sample = false, blend = false, readback = false;
    // Bit set for each supported sample count: 1 | 2 | 4 | 8.
    std::uint32_t sampleCounts = 1;
};

struct DeviceLimits {
    std::uint32_t maxTextureSize = 0, maxRenderTargetSize = 0, maxColorAttachments = 0;
    std::uint32_t constantBufferAlignment = 16;
    std::uint64_t maxConstantBufferBytes = 0, maxFrameConstantBytes = 0;
};

struct GraphicsFeatures {
    bool compute = false, instancing = false, asyncCompute = false;
    bool multisampledTextures = false, wireframe = false;
    bool offscreen = false, presentation = false, history = false;
    bool copyTexture = false, graphicsFence = false;
    bool rayQuery = false, softwareDevice = false;
    // Enabled shader features, not just adapter support.
    bool shaderInt64Atomics = false;
    bool shaderFloat16Storage = false;
};

struct GraphicsResult {
    bool success = false;
    std::string reason;
    explicit operator bool() const { return success; }
};

struct GraphicsStats {
    std::uint64_t executions = 0, compiledFrames = 0, validationFailures = 0;
    std::uint64_t commandsRecorded = 0, compiledPasses = 0;
    std::size_t poolBytes = 0;
};

struct PoolStats {
    std::uint64_t gets = 0, releases = 0, reuses = 0, allocations = 0;
    std::size_t bytes = 0;
};

struct RenderTargetReadback {
    std::uint32_t width = 0, height = 0;
    GraphicsFormat format = GraphicsFormat::Rgba8Unorm;
    std::vector<std::uint8_t> bytes;
};

struct GraphicsFence {
    std::uint64_t value = 0;
    std::uint64_t runtimeId = 0;
    bool IsValid() const;
    bool IsComplete() const;
    bool Wait(std::uint32_t timeoutMs);
};

struct ComputeFence {
    std::uint64_t value = 0;
    std::uint64_t runtimeId = 0;
    bool IsValid() const;
    bool IsComplete() const;
    bool Wait(std::uint32_t timeoutMs) const;
};

} // namespace mikudancestudio::graphics
