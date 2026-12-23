#pragma once
#include "command_buffer.hpp"
#include "program.hpp"
#include "types.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace mikudancestudio::graphics {

namespace detail {
class RenderGraphResolver;
struct OfflineGraphOutput;
}

// Graph-local texture identity. Handles are only valid between Begin and End
// (or Compile) of the owning RenderGraph and never expose render-texture IDs
// to the caller.
struct RenderGraphTextureHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};

struct RenderGraphBufferHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};

struct RenderGraphAccelerationStructureHandle {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
};

struct RenderGraphBufferBinding {
    std::uint32_t slot = 0;
    RenderGraphBufferHandle buffer{};
};

struct RenderGraphAccelerationStructureBinding {
    std::uint32_t slot = 0;
    RenderGraphAccelerationStructureHandle accelerationStructure{};
};

struct RenderGraphComputeTextureBinding {
    std::uint32_t slot = 0;
    ComputeTextureHandle texture{};
};

struct RenderGraphSampledTextureBinding {
    std::uint32_t slot = 0;
    TextureHandle texture{};
};

struct RenderGraphRenderTextureBinding {
    std::uint32_t slot = 0;
    RenderGraphTextureHandle texture{};
};

struct RenderGraphComputeBindings {
    std::vector<RenderGraphBufferBinding> buffers;
    std::vector<ComputeTextureBinding> textures;
    std::vector<ComputeStorageTextureBinding> storageTextures;
    std::vector<RenderGraphComputeTextureBinding> graphStorageTextures;
    std::vector<RenderGraphSampledTextureBinding> graphTextures;
    // Graph render targets (e.g. G-Buffer color attachments) read by this
    // compute pass as Texture2D SRVs without CPU readback.
    std::vector<RenderGraphRenderTextureBinding> graphRenderTextures;
    // Same-device compute textures bound as read-only Texture2D SRVs.
    std::vector<RenderGraphComputeTextureBinding> graphSampledComputeTextures;
    std::vector<ComputeSamplerBinding> samplers;
    std::vector<RenderGraphAccelerationStructureBinding> accelerationStructures;
};

struct RenderGraphOptions {
    // Remove passes whose outputs cannot reach the final output. Passes that
    // write imported textures or opt out with AllowPassCulling(false) are roots.
    bool allowPassCulling = true;
    // Merge adjacent passes with compatible attachments. Off by default:
    // render funcs are opaque and may contain side effects.
    bool mergeAdjacentPasses = false;
    // Reduce platform native-render-pass boundaries (Vulkan VkRendering batches)
    // by merging compatible adjacent passes. This is not a Vulkan subpass; it
    // batches dynamic-rendering passes into fewer attachments switches.
    bool nativePassBatching = true;
    // Turn an intermediate Store into Discard when no later pass reads it.
    bool trimIntermediateStores = true;
    // Multisample the compiled frame and resolve back to single-sample targets.
    std::uint32_t samples = 1;
    // Reuse one temporary allocation for graph textures with disjoint
    // lifetimes and identical descriptions. Diagnostic until enabled.
    bool aliasTransientTextures = false;
    // Recycle graph-owned buffers at the next Begin. The caller must ensure
    // previous GPU work completed (for example GraphicsHost::WaitForPending).
    bool recycleOwnedBuffers = false;
};

struct RenderGraphComputeFence {
    std::string name;
    ComputeFence fence;
};

struct RenderGraphStats {
    std::uint32_t declaredPasses = 0, compiledPasses = 0, culledPasses = 0;
    std::uint32_t transientTextures = 0, aliasCandidates = 0, aliasedTextures = 0;
    std::uint32_t colorAttachments = 0, drawCalls = 0, computePasses = 0;
    // Backend render-pass boundaries in the compiled frame: the passes the
    // renderer opens as one native render pass (Vulkan vkCmdBeginRendering /
    // D3D11 OMSetRenderTargets). Copy and mip-generation passes run outside a
    // render pass and are excluded, so this can be lower than compiledPasses.
    std::uint32_t nativePassBatches = 0, barriers = 0, asyncComputePasses = 0;
    std::uint32_t importedBuffers = 0, transientBuffers = 0, reusedBuffers = 0;
    std::uint32_t importedComputeTextures = 0, importedSampledTextures = 0;
    std::uint32_t persistentTextures = 0;
    std::uint32_t rayTracingPasses = 0, importedAccelerationStructures = 0;
    // Diagnostics from the internal frame-graph compiler. They describe the
    // dependency/barrier planning work already performed by the backend.
    std::uint32_t dependencyEdges = 0, mergedPasses = 0, trimmedStores = 0;
    std::uint32_t maxLiveTargets = 0;
    bool reusedFrameSchedule = false;
};

class RenderGraph;
class RenderGraphPassBuilder;
class SceneFrame;
class GraphicsHost;

// Execution context handed to a pass render function. Commands are recorded
// into the frame's command stream; graph resources resolve only during this
// call. The context is invalid after the render function returns.
class RenderGraphContext {
public:
    CommandBuffer& Commands() const { return *commands_; }

    // Resolve a graph texture for use as a color/depth attachment or blit
    // destination. Returns an invalid handle for unknown/imported failures.
    RenderTextureHandle Resolve(RenderGraphTextureHandle texture) const;

    // Resolve a graph texture for sampled reads through the render-target
    // texture binding path. The handle is valid only while the render function
    // is executing.
    RenderTextureHandle ResolveSampled(RenderGraphTextureHandle texture) const;
    // Replay an already-compiled SceneFrame inside this pass. Used while the
    // MMD draw-list bridge is migrated to native graph draws.
    void AppendSceneFrame(const SceneFrame& frame);

private:
    friend class RenderGraph;
    RenderGraphContext(CommandBuffer& commands, const detail::RenderGraphResolver* resolver)
        : commands_(&commands), resolver_(resolver) {}
    CommandBuffer* commands_ = nullptr;
    const detail::RenderGraphResolver* resolver_ = nullptr;
};

using RenderGraphRenderFunc = std::function<void(RenderGraphContext&)>;

// Class-based authoring layer. Setup declares resources/dependencies on the
// pass builder; Execute records only draw/copy work. The graph owns attachment
// begin/end and barrier scheduling.
class RenderGraphPass {
public:
    virtual ~RenderGraphPass() = default;
    virtual void Setup(RenderGraphPassBuilder& builder) = 0;
    virtual void Execute(RenderGraphContext& context) = 0;
};

// Fluent pass description. The builder borrows the graph; do not keep it past
// the graph's End/Compile call.
class RenderGraphPassBuilder {
public:
    RenderGraphPassBuilder() = default;

    RenderGraphTextureHandle ReadTexture(RenderGraphTextureHandle texture);
    RenderGraphTextureHandle WriteTexture(RenderGraphTextureHandle texture);
    RenderGraphTextureHandle UseColorBuffer(RenderGraphTextureHandle texture,
                                            std::uint32_t index = 0, LoadOp load = LoadOp::Clear,
                                            StoreOp store = StoreOp::Store,
                                            Color clear = {0, 0, 0, 1}, float clearDepth = 1,
                                            std::uint8_t clearStencil = 0);
    RenderGraphTextureHandle UseDepthBuffer(RenderGraphTextureHandle texture,
                                            LoadOp load = LoadOp::Clear,
                                            StoreOp store = StoreOp::Store, float clearDepth = 1,
                                            std::uint8_t clearStencil = 0);

    // Graph-owned render target. Its lifetime is derived from the passes that
    // reference it; transient textures are allocated as temporary render
    // targets during Compile.
    RenderGraphTextureHandle CreateTransientTexture(const RenderTextureDesc& description);

    // Independent mip-chain operation. When set, the pass must not have color
    // or depth attachments, sampled reads, or a render function.
    void GenerateMips(RenderGraphTextureHandle texture);

    // Synchronous compute dispatch. In the first graph-compute contract all
    // compute passes execute, in declaration order, after the render commands
    // are compiled and before the frame is submitted. Buffers are external
    // GraphicsBufferHandles; the graph does not own them. A compute pass cannot
    // have color/depth attachments or a render function.
    void DispatchCompute(ComputeProgramHandle program, const ComputeBufferBinding* bindings,
                         std::uint32_t bindingCount, std::uint32_t groupsX, std::uint32_t groupsY,
                         std::uint32_t groupsZ);
    void DispatchCompute(ComputeProgramHandle program, const ComputeBindings& bindings,
                         std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ);
    void DispatchCompute(ComputeProgramHandle program, const RenderGraphComputeBindings& bindings,
                         std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ);
    // Queue this compute pass on the async compute queue. The caller receives
    // ComputeFence objects after Compile and must wait before consuming results
    // from graphics work.
    void DispatchComputeAsync(ComputeProgramHandle program, const ComputeBindings& bindings,
                              std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ);
    void DispatchComputeAsync(ComputeProgramHandle program,
                              const RenderGraphComputeBindings& bindings, std::uint32_t groupsX,
                              std::uint32_t groupsY, std::uint32_t groupsZ);
    // Inline ray-tracing dispatch (VK_KHR_ray_query on Lavapipe or RT-capable GPUs).
    // Validates rayQuery capability and tracks the pass in RenderGraphStats::rayTracingPasses.
    void DispatchRayQuery(ComputeProgramHandle program, const ComputeBindings& bindings,
                          std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ);
    void DispatchRayQuery(ComputeProgramHandle program, const RenderGraphComputeBindings& bindings,
                          std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ);
    bool HasComputeWork() const;

    // Marks this pass as an explicit execution barrier: it keeps Load/Store
    // attachments and prevents adjacent-pass merging across it. Backend layout
    // barriers are still derived from resource use.
    void MarkBarrier();
    // Allow native-pass batching across this pass. Passes with a render func
    // default to false because render funcs are opaque.
    void AllowMerge(bool allow);

    void SetRenderFunc(RenderGraphRenderFunc function);
    // Mark this pass as a replay of a compiled SceneFrame. The pass writes the
    // final graph texture; the frame's own target attachments are replayed.
    void UseSceneFrame(const SceneFrame& frame, RenderGraphTextureHandle finalTarget);
    // Replay one optimized SceneFrame pass (self_shadow/main/post_process).
    void UseSceneFramePass(const SceneFrame& frame, std::size_t scenePass,
                           RenderGraphTextureHandle finalTarget);
    void AllowPassCulling(bool allow);
    void SetName(std::string name);

private:
    friend class RenderGraph;
    RenderGraphPassBuilder(RenderGraph* graph, std::uint32_t pass) : graph_(graph), pass_(pass) {}
    RenderGraph* graph_ = nullptr;
    std::uint32_t pass_ = 0;
};

// Public authoring front end for the deterministic frame graph compiler.
//
// A graph is built from imported/graph-owned render textures and ordered
// passes. Compile lowers the graph through the existing Graphics command
// compiler into one command buffer; Execute is the convenience compile+submit
// path. The graph never owns a Device or a SceneRenderer.
class RenderGraph {
public:
    explicit RenderGraph(const RenderGraphOptions& options = {});
    // Explicitly bind this graph to a specific GraphicsHost instead of the
    // calling thread's ambient active runtime.
    explicit RenderGraph(GraphicsHost& host, const RenderGraphOptions& options = {});
    ~RenderGraph();
    RenderGraph(RenderGraph&&) noexcept;
    RenderGraph& operator=(RenderGraph&&) noexcept;
    RenderGraph(const RenderGraph&) = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;

    // A graph is rebuilt every frame. Begin resets all handles and passes.
    bool Begin(std::string& reason);
    bool End(std::string& reason);

    // Use one SceneRenderer namespace across graphs that share exported
    // persistent targets. Default: each Compile allocates a new namespace.
    void SetSceneNamespace(std::uint64_t scene);
    // Imported textures are owned by the caller and must stay alive until the
    // submitted frame completes. The graph does not destroy them.
    RenderGraphTextureHandle ImportTexture(RenderTextureHandle texture);
    // Register all targets of a compiled SceneFrame and import its final
    // target. Used by SceneRenderGraph's full-scene bridge.
    RenderGraphTextureHandle ImportSceneFrame(const SceneFrame& frame, std::string& reason);
    // Keep sampled textures alive through compute and interleaved raster execution.
    TextureHandle ImportTexture(TextureHandle texture);
    RenderGraphBufferHandle ImportBuffer(GraphicsBufferHandle buffer);
    // Import an existing compute (sampled or storage) texture. Ownership stays
    // with the caller; only a graph-local handle is created.
    ComputeTextureHandle ImportComputeTexture(ComputeTextureHandle texture);
    // Import an existing acceleration structure (TLAS) for ray-query passes.
    RenderGraphAccelerationStructureHandle
    ImportAccelerationStructure(AccelerationStructureHandle accelerationStructure);
    AccelerationStructureHandle ResolveAccelerationStructure(
        RenderGraphAccelerationStructureHandle accelerationStructure) const;
    // Graph-owned transient buffer. Allocated immediately and destroyed with
    // the graph; the caller must keep the graph alive until submitted work
    // completes.
    RenderGraphBufferHandle CreateBuffer(const BufferDesc& description, ByteView initial = {});
    // Resolve an imported/transient graph buffer to its public handle. Valid
    // after ImportBuffer/CreateBuffer.
    GraphicsBufferHandle ResolveBuffer(RenderGraphBufferHandle buffer) const;
    // Graph-owned transient texture.
    RenderGraphTextureHandle CreateTexture(const RenderTextureDesc& description);
    // Graph-owned persistent texture. Allocated immediately so it can be
    // exported and imported into another RenderGraph; destroyed with this
    // graph after submitted work completes.
    RenderGraphTextureHandle CreatePersistentTexture(const RenderTextureDesc& description);
    // Export an imported/persistent graph texture as a public handle. Returns
    // an invalid handle for transients that are not allocated until Compile.
    RenderTextureHandle ExportTexture(RenderGraphTextureHandle texture) const;
    // Persistent/owned targets produced by this graph, and public targets
    // imported into it. RenderGraphSequence uses these to infer producer ->
    // consumer edges between graphs.
    std::vector<RenderTextureHandle> ProducedTextures() const;
    std::vector<RenderTextureHandle> ImportedTextures() const;

    RenderGraphPassBuilder AddPass(std::string name);
    // Class-pass overload. Setup runs immediately so attachment/read/write
    // declarations are available to the graph compiler; Execute is captured as
    // the pass render function.
    template <class Pass, class... Args>
    RenderGraphPassBuilder AddPass(std::string name, Args&&... args) {
        auto pass = std::make_shared<Pass>(std::forward<Args>(args)...);
        auto builder = AddPass(std::move(name));
        pass->Setup(builder);
        if (!builder.HasComputeWork())
            builder.SetRenderFunc([pass](RenderGraphContext& context) { pass->Execute(context); });
        return builder;
    }
    // Convenience barrier pass: Load+Store the texture and mark it as a merge
    // boundary.
    RenderGraphPassBuilder AddBarrier(std::string name, RenderGraphTextureHandle texture);
    RenderGraphPassBuilder AddDepthBarrier(std::string name, RenderGraphTextureHandle texture);
    void SetFinalOutput(RenderGraphTextureHandle texture);

    // Lower the graph into commands. The output command buffer can be handed
    // to GraphicsHost::SubmitCommandBuffer or Graphics::ExecuteCommandBuffer.
    bool Compile(CommandBuffer& commands, RenderTextureHandle& finalTarget, std::string& reason);

    // Compile and submit without an active GraphicsHost::BeginFrame. Returns
    // frame_in_progress if a frame is already open.
    GraphicsResult Execute(GraphicsFence* fence = nullptr, std::string* reason = nullptr);

    RenderGraphStats Stats() const;
    const std::vector<RenderGraphComputeFence>& ComputeFences() const;
    const RenderGraphOptions& Options() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    friend class RenderGraphPassBuilder;
    friend class RenderGraphContext;
    friend class OfflineRenderGraphCompiler;
    bool CompileImpl(CommandBuffer&, RenderTextureHandle&, std::string&,
                     detail::OfflineGraphOutput*);
};

struct SceneRenderTargets {
    RenderGraphTextureHandle color;
    RenderGraphTextureHandle depth;
};

struct SceneDrawItem {
    MeshHandle mesh;
    MaterialHandle material;
    Matrix4x4 transform;
    bool opaque = true;
};

class SceneDrawList {
public:
    void Clear() { items_.clear(); }
    void Add(SceneDrawItem item) { items_.push_back(std::move(item)); }
    const std::vector<SceneDrawItem>& Items() const { return items_; }

private:
    std::vector<SceneDrawItem> items_;
};

class SceneFramePass : public RenderGraphPass {
public:
    SceneFramePass(const SceneFrame& frame, RenderGraphTextureHandle finalTarget)
        : frame_(frame), finalTarget_(finalTarget) {}
    void Setup(RenderGraphPassBuilder& builder) override;
    void Execute(RenderGraphContext& context) override;

private:
    const SceneFrame& frame_;
    RenderGraphTextureHandle finalTarget_;
};

class SceneFrameCommandPass : public RenderGraphPass {
public:
    SceneFrameCommandPass(const SceneFrame& frame, std::size_t scenePass,
                          RenderGraphTextureHandle finalTarget)
        : frame_(frame), scenePass_(scenePass), finalTarget_(finalTarget) {}
    void Setup(RenderGraphPassBuilder& builder) override;
    void Execute(RenderGraphContext&) override {}

private:
    const SceneFrame& frame_;
    std::size_t scenePass_ = 0;
    RenderGraphTextureHandle finalTarget_;
};

class ConfigureSceneRTPass : public RenderGraphPass {
public:
    ConfigureSceneRTPass(SceneRenderTargets targets, Color clear)
        : targets_(targets), clear_(clear) {}
    void Setup(RenderGraphPassBuilder& builder) override;
    void Execute(RenderGraphContext&) override {}

private:
    SceneRenderTargets targets_;
    Color clear_;
};

class DrawSceneObjectPass : public RenderGraphPass {
public:
    DrawSceneObjectPass(SceneRenderTargets targets, const SceneDrawList* draws, bool opaque)
        : targets_(targets), draws_(draws), opaque_(opaque) {}
    void Setup(RenderGraphPassBuilder& builder) override;
    void Execute(RenderGraphContext& context) override;

private:
    SceneRenderTargets targets_;
    const SceneDrawList* draws_ = nullptr;
    bool opaque_ = true;
};

// Scene-level class-pass graph. BeginScene owns the color/depth targets;
// CollectPasses adds the screenshot-style pass sequence.
class SceneRenderGraph : public RenderGraph {
public:
    explicit SceneRenderGraph(const RenderGraphOptions& options = {});
    bool BeginScene(const RenderTextureDesc& color, const RenderTextureDesc& depth,
                    std::string& reason);
    // Full-scene bridge: replay a compiled SceneFrame as a class pass. This is
    // the migration seam until MMD exposes a native scene render list.
    bool BeginSceneFrame(const SceneFrame& frame, std::string& reason);
    void SetDrawList(const SceneDrawList* draws) { draws_ = draws; }
    void CollectPasses(Color clear = {0, 0, 0, 1});
    const SceneRenderTargets& Targets() const { return targets_; }

private:
    SceneRenderTargets targets_;
    const SceneDrawList* draws_ = nullptr;
    const SceneFrame* sceneFrame_ = nullptr;
};

// Minimal multi-graph scheduler. Graphs are compiled and submitted in Add
// order; every graph completes before the next begins. This is the explicit
// ShadowGraph -> MainGraph scheduling contract until cross-graph dependency
// analysis is available. Added graphs remain owned by the caller.
class RenderGraphSequence {
public:
    explicit RenderGraphSequence(std::uint64_t sceneNamespace = 0);
    ~RenderGraphSequence();
    RenderGraphSequence(const RenderGraphSequence&) = delete;
    RenderGraphSequence& operator=(const RenderGraphSequence&) = delete;

    bool Add(RenderGraph& graph, std::string& reason);
    // Compile and submit every graph in Add order. Each submission is waited
    // for before the next graph is compiled/submitted.
    bool Execute(GraphicsHost& host, std::uint32_t timeoutMs, GraphicsFence* finalFence,
                 std::string& reason);
    std::size_t Size() const;
    void Clear();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mikudancestudio::graphics
