#include "mikudancestudio/graphics/render_graph.hpp"
#include "command_buffer_internal.hpp"
#include "frame_compiler.hpp"
#include "graphics_context.hpp"
#include "graphics_runtime.hpp"
#include "resource_registry.hpp"
#include "scene_command_compiler.hpp"
#include "scene_frame_internal.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/rhi_render_graph.hpp"
#include <algorithm>
#include <cstring>
#include <atomic>
#include <map>
#include <set>
#include <unordered_map>
#include <utility>

namespace mikudancestudio::graphics {
namespace {
GraphicsFormat MapFrameFormat(rhi::TextureFormat format) {
    switch (format) {
    case rhi::TextureFormat::Rgba8:
        return GraphicsFormat::Rgba8Unorm;
    case rhi::TextureFormat::Depth24Stencil8:
        return GraphicsFormat::Depth24Stencil8;
    case rhi::TextureFormat::DepthStencil:
        return GraphicsFormat::Depth32FloatStencil8;
    case rhi::TextureFormat::R32Float:
        return GraphicsFormat::R32Float;
    case rhi::TextureFormat::Rgba16Float:
        return GraphicsFormat::Rgba16Float;
    case rhi::TextureFormat::R8Unorm:
        return GraphicsFormat::R8Unorm;
    case rhi::TextureFormat::Rg8Unorm:
        return GraphicsFormat::Rg8Unorm;
    case rhi::TextureFormat::R16Float:
        return GraphicsFormat::R16Float;
    }
    return GraphicsFormat::Rgba8Unorm;
}

RenderTextureDesc MapFrameTarget(const rhi::RenderTextureDesc& source) {
    RenderTextureDesc target;
    target.width = source.width;
    target.height = source.height;
    target.format = MapFrameFormat(source.format);
    target.access = source.access;
    target.mips = source.mips;
    target.layers = source.layers;
    target.samples = source.samples;
    return target;
}
} // namespace

namespace {

std::uint64_t NextLogicalScene() {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1);
}

std::uint64_t NextRenderScene() {
    static std::atomic<std::uint64_t> next{0x4000000000000000ull};
    return next.fetch_add(1);
}

struct GraphAttachment {
    RenderGraphTextureHandle texture;
    LoadOp load = LoadOp::Clear;
    StoreOp store = StoreOp::Store;
    Color clear{};
    float clearDepth = 1;
    std::uint8_t clearStencil = 0;
};

struct TextureState {
    RenderGraphTextureHandle handle;
    RenderTextureDesc description;
    RenderTextureHandle imported;
    bool isImported = false;
    bool owned = false;
    bool written = false;
    bool read = false;
    bool used = false;
    std::uint32_t firstPass = 0;
    std::uint32_t lastPass = 0;
};

struct ComputePass {
    ComputeProgramHandle program;
    ComputeBindings bindings;
    std::vector<RenderGraphRenderTextureBinding> renderTextures;
    std::vector<ComputeStorageTextureBinding> sampledComputeTextures;
    std::uint32_t groups[3]{};
};

struct PassState {
    std::string name;
    ComputePass compute;
    bool hasCompute = false;
    bool asyncCompute = false;
    bool rayTracing = false;
    bool barrier = false;
    bool allowMerge = true;
    std::vector<GraphAttachment> colors;
    std::optional<GraphAttachment> depth;
    std::vector<RenderGraphTextureHandle> reads;
    std::vector<RenderGraphTextureHandle> writes;
    RenderGraphTextureHandle mips;
    RenderGraphRenderFunc function;
    const SceneFrame* sceneFrame = nullptr;
    std::size_t scenePass = UINT32_MAX;
    bool allowCulling = true;
};

struct ResolveMap {
    std::unordered_map<std::uint64_t, RenderTextureHandle> targets;
    std::unordered_map<std::uint64_t, RenderTextureHandle> sampled;
};

} // namespace

namespace detail {

// Internal resolver shared with RenderGraphContext. The reference is valid for
// the duration of one render function invocation only.
class RenderGraphResolver {
public:
    explicit RenderGraphResolver(const ResolveMap& map) : map_(map) {}

    RenderTextureHandle Resolve(std::uint64_t id) const {
        const auto found = map_.targets.find(id);
        return found == map_.targets.end() ? RenderTextureHandle{} : found->second;
    }

    RenderTextureHandle ResolveSampled(std::uint64_t id) const {
        const auto found = map_.sampled.find(id);
        return found == map_.sampled.end() ? RenderTextureHandle{} : found->second;
    }

private:
    const ResolveMap& map_;
};

} // namespace detail

struct RenderGraph::Impl {
    explicit Impl(const RenderGraphOptions& selected) : options(selected) {}

    const TextureState* FindTexture(RenderGraphTextureHandle handle) const {
        const auto found = textureIndex.find(handle.value);
        return found == textureIndex.end() ? nullptr : &textures[found->second];
    }

    TextureState* FindTexture(RenderGraphTextureHandle handle) {
        const auto found = textureIndex.find(handle.value);
        return found == textureIndex.end() ? nullptr : &textures[found->second];
    }

    void Fail(const std::string& why) {
        if (error.empty())
            error = why;
    }

    RenderGraphTextureHandle AddTexture(const RenderTextureDesc& description,
                                        RenderTextureHandle imported, bool isImported) {
        if (!isImported &&
            (!description.width || !description.height || description.width > 16384 ||
             description.height > 16384 || !description.access || description.layers != 1 ||
             description.mips == 0 || description.mips > 13 ||
             (description.samples != 1 && description.samples != 2 && description.samples != 4 &&
              description.samples != 8) ||
             (description.samples > 1 && description.mips != 1))) {
            Fail("invalid_render_graph_texture_description");
            return {};
        }
        if (isImported && !imported) {
            Fail("invalid_imported_render_texture");
            return {};
        }
        TextureState state;
        state.handle = RenderGraphTextureHandle{nextTexture++};
        state.description = description;
        state.imported = imported;
        state.isImported = isImported;
        const auto index = textures.size();
        textures.push_back(state);
        textureIndex.emplace(state.handle.value, index);
        return state.handle;
    }

    PassState* Pass(std::uint32_t index) {
        return index < passes.size() ? &passes[index] : nullptr;
    }

    std::shared_ptr<detail::GraphicsRuntime> ResolveRuntime() const {
        if (hasExplicitHost)
            return boundRuntime.lock();
        return detail::ActiveRuntimeShared();
    }

    RenderGraphOptions options;
    std::weak_ptr<detail::GraphicsRuntime> boundRuntime;
    bool hasExplicitHost = false;
    std::weak_ptr<detail::GraphicsRuntime> ownedRuntime;
    std::vector<TextureState> textures;
    std::vector<RenderTextureHandle> ownedTextures;
    struct OwnedBuffer {
        BufferDesc description;
        std::vector<std::uint8_t> initial;
        GraphicsBufferHandle handle;
        bool available = false;
    };
    std::unordered_map<std::uint64_t, GraphicsBufferHandle> graphBuffers;
    std::unordered_map<std::uint64_t, ComputeTextureHandle> graphComputeTextures;
    std::unordered_map<std::uint64_t, TextureHandle> graphSampledTextures;
    std::unordered_map<std::uint64_t, AccelerationStructureHandle> graphAccelerationStructures;
    std::vector<OwnedBuffer> activeOwnedBuffers;
    std::vector<OwnedBuffer> bufferPool;
    std::uint64_t nextOwnedBuffer = (1ull << 63);
    std::uint64_t nextAccelerationStructure = (1ull << 62);
    std::vector<PassState> passes;
    std::unordered_map<std::uint64_t, std::size_t> textureIndex;
    std::uint64_t nextTexture = 1;
    RenderGraphTextureHandle finalOutput;
    bool recording = false;
    bool ended = false;
    std::string error;
    RenderGraphStats stats;
    std::uint64_t sceneNamespace = 0;
    std::vector<RenderGraphComputeFence> computeFences;
};

RenderGraph::RenderGraph(const RenderGraphOptions& options)
    : impl_(std::make_unique<Impl>(options)) {
}

RenderGraph::RenderGraph(GraphicsHost& host, const RenderGraphOptions& options)
    : impl_(std::make_unique<Impl>(options)) {
    impl_->boundRuntime = detail::HostRuntime(host);
    impl_->hasExplicitHost = true;
}

RenderGraph::~RenderGraph() {
    if (!impl_)
        return;
    if (auto owned = impl_->ownedRuntime.lock()) {
        detail::RuntimeBindGuard guard(owned);
        for (const auto texture : impl_->ownedTextures)
            Graphics::Destroy(texture);
        for (const auto& buffer : impl_->activeOwnedBuffers)
            Graphics::Destroy(buffer.handle);
        for (const auto& buffer : impl_->bufferPool)
            Graphics::Destroy(buffer.handle);
    }
}
RenderGraph::RenderGraph(RenderGraph&&) noexcept = default;
RenderGraph& RenderGraph::operator=(RenderGraph&&) noexcept = default;

bool RenderGraph::Begin(std::string& reason) {
    if (!impl_) {
        reason = "render_graph_invalid";
        return false;
    }
    if (impl_->recording && !impl_->ended) {
        reason = "render_graph_already_recording";
        return false;
    }
    if (impl_->options.recycleOwnedBuffers) {
        for (auto& buffer : impl_->activeOwnedBuffers) {
            buffer.available = true;
            impl_->bufferPool.push_back(std::move(buffer));
        }
    } else if (!impl_->activeOwnedBuffers.empty()) {
        if (auto owned = impl_->ownedRuntime.lock()) {
            detail::RuntimeBindGuard guard(owned);
            for (auto& buffer : impl_->activeOwnedBuffers)
                Graphics::Destroy(buffer.handle);
        }
    }
    impl_->activeOwnedBuffers.clear();
    impl_->graphBuffers.clear();
    impl_->graphComputeTextures.clear();
    impl_->graphSampledTextures.clear();
    impl_->graphAccelerationStructures.clear();
    impl_->textures.clear();
    impl_->passes.clear();
    impl_->textureIndex.clear();
    impl_->nextTexture = 1;
    impl_->finalOutput = {};
    impl_->error.clear();
    impl_->stats = {};
    impl_->recording = true;
    impl_->ended = false;
    reason.clear();
    return true;
}

bool RenderGraph::End(std::string& reason) {
    if (!impl_ || !impl_->recording) {
        reason = "render_graph_not_recording";
        return false;
    }
    if (impl_->ended) {
        reason = "render_graph_already_ended";
        return false;
    }
    impl_->ended = true;
    reason.clear();
    return true;
}

RenderGraphBufferHandle RenderGraph::ImportBuffer(GraphicsBufferHandle buffer) {
    if (!impl_ || !impl_->recording || impl_->ended) {
        if (impl_)
            impl_->Fail("render_graph_not_recording");
        return {};
    }
    if (!buffer) {
        impl_->Fail("invalid_render_graph_buffer");
        return {};
    }
    const auto found = impl_->graphBuffers.find(buffer.value);
    if (found != impl_->graphBuffers.end())
        return RenderGraphBufferHandle{found->first};
    impl_->graphBuffers.emplace(buffer.value, buffer);
    ++impl_->stats.importedBuffers;
    return RenderGraphBufferHandle{buffer.value};
}

RenderGraphBufferHandle RenderGraph::CreateBuffer(const BufferDesc& description, ByteView initial) {
    if (!impl_ || !impl_->recording || impl_->ended) {
        if (impl_)
            impl_->Fail("render_graph_not_recording");
        return {};
    }
    const auto sameInitial = [&](const Impl::OwnedBuffer& buffer) {
        return buffer.initial.size() == initial.size &&
               (initial.size == 0 ||
                std::memcmp(buffer.initial.data(), initial.data, initial.size) == 0);
    };
    auto* reused = static_cast<Impl::OwnedBuffer*>(nullptr);
    if (impl_->options.recycleOwnedBuffers) {
        for (auto& buffer : impl_->bufferPool) {
            if (!buffer.available || buffer.description.usage != description.usage ||
                buffer.description.size != description.size ||
                buffer.description.dynamic != description.dynamic ||
                buffer.description.stride != description.stride || !sameInitial(buffer))
                continue;
            reused = &buffer;
            break;
        }
    }
    GraphicsBufferHandle buffer;
    if (reused) {
        reused->available = false;
        buffer = reused->handle;
        impl_->activeOwnedBuffers.push_back(std::move(*reused));
        impl_->bufferPool.erase(impl_->bufferPool.begin() + (reused - impl_->bufferPool.data()));
        ++impl_->stats.reusedBuffers;
    } else {
        auto runtime = impl_->ResolveRuntime();
        if (!runtime) {
            impl_->Fail("graphics_not_initialized");
            return {};
        }
        detail::RuntimeBindGuard guard(runtime);
        std::string reason;
        buffer = Graphics::CreateBuffer(description, initial, reason);
        if (!buffer) {
            impl_->Fail(reason.empty() ? "render_graph_buffer_allocation_failed" : reason);
            return {};
        }
        impl_->ownedRuntime = runtime;
        std::vector<std::uint8_t> bytes;
        if (initial.size)
            bytes.assign(static_cast<const std::uint8_t*>(initial.data),
                         static_cast<const std::uint8_t*>(initial.data) + initial.size);
        impl_->activeOwnedBuffers.push_back(
            Impl::OwnedBuffer{description, std::move(bytes), buffer, false});
        ++impl_->stats.transientBuffers;
    }
    const RenderGraphBufferHandle handle{impl_->nextOwnedBuffer++};
    impl_->graphBuffers.emplace(handle.value, buffer);
    return handle;
}

ComputeTextureHandle RenderGraph::ImportComputeTexture(ComputeTextureHandle texture) {
    if (!impl_ || !impl_->recording || impl_->ended) {
        if (impl_)
            impl_->Fail("render_graph_not_recording");
        return {};
    }
    if (!texture) {
        impl_->Fail("invalid_render_graph_compute_texture");
        return {};
    }
    if (impl_->graphComputeTextures.find(texture.value) == impl_->graphComputeTextures.end()) {
        impl_->graphComputeTextures.emplace(texture.value, texture);
        ++impl_->stats.importedComputeTextures;
    }
    return texture;
}

RenderGraphAccelerationStructureHandle
RenderGraph::ImportAccelerationStructure(AccelerationStructureHandle accelerationStructure) {
    if (!impl_ || !impl_->recording || impl_->ended) {
        if (impl_)
            impl_->Fail("render_graph_not_recording");
        return {};
    }
    if (!accelerationStructure) {
        impl_->Fail("invalid_render_graph_acceleration_structure");
        return {};
    }
    const RenderGraphAccelerationStructureHandle handle{impl_->nextAccelerationStructure++};
    impl_->graphAccelerationStructures.emplace(handle.value, accelerationStructure);
    ++impl_->stats.importedAccelerationStructures;
    return handle;
}

AccelerationStructureHandle RenderGraph::ResolveAccelerationStructure(
    RenderGraphAccelerationStructureHandle accelerationStructure) const {
    if (!impl_ || !accelerationStructure)
        return {};
    const auto found = impl_->graphAccelerationStructures.find(accelerationStructure.value);
    return found == impl_->graphAccelerationStructures.end() ? AccelerationStructureHandle{}
                                                             : found->second;
}

GraphicsBufferHandle RenderGraph::ResolveBuffer(RenderGraphBufferHandle buffer) const {
    if (!impl_ || !buffer)
        return {};
    const auto found = impl_->graphBuffers.find(buffer.value);
    return found == impl_->graphBuffers.end() ? GraphicsBufferHandle{} : found->second;
}

TextureHandle RenderGraph::ImportTexture(TextureHandle texture) {
    if (!impl_ || !impl_->recording || impl_->ended) {
        if (impl_)
            impl_->Fail("render_graph_not_recording");
        return {};
    }
    if (!texture) {
        impl_->Fail("invalid_render_graph_sampled_texture");
        return {};
    }
    if (impl_->graphSampledTextures.find(texture.value) == impl_->graphSampledTextures.end()) {
        impl_->graphSampledTextures.emplace(texture.value, texture);
        ++impl_->stats.importedSampledTextures;
    }
    return texture;
}

RenderGraphTextureHandle RenderGraph::ImportTexture(RenderTextureHandle texture) {
    if (!impl_ || !impl_->recording || impl_->ended) {
        if (impl_)
            impl_->Fail("render_graph_not_recording");
        return {};
    }
    if (!texture) {
        impl_->Fail("invalid_imported_render_texture");
        return {};
    }
    return impl_->AddTexture({}, texture, true);
}

RenderGraphTextureHandle RenderGraph::ImportSceneFrame(const SceneFrame& frame,
                                                       std::string& reason) {
    if (!impl_) {
        reason = "render_graph_invalid";
        return {};
    }
    auto runtime = impl_->ResolveRuntime();
    if (!runtime || !runtime->context) {
        reason = "graphics_not_initialized";
        return {};
    }
    for (const auto& target : detail::SceneFrameAccess::Targets(frame)) {
        std::string ignored;
        runtime->context->Registry().AddRenderTexture(RenderTextureHandle{target.id},
                                                      MapFrameTarget(target.description), ignored,
                                                      target.initialized);
    }
    return ImportTexture(frame.FinalTarget());
}

RenderGraphTextureHandle RenderGraph::CreateTexture(const RenderTextureDesc& description) {
    if (!impl_ || !impl_->recording || impl_->ended) {
        if (impl_)
            impl_->Fail("render_graph_not_recording");
        return {};
    }
    return impl_->AddTexture(description, {}, false);
}

void RenderGraph::SetSceneNamespace(std::uint64_t scene) {
    if (impl_)
        impl_->sceneNamespace = scene;
}

RenderGraphTextureHandle
RenderGraph::CreatePersistentTexture(const RenderTextureDesc& description) {
    if (!impl_ || !impl_->recording || impl_->ended) {
        if (impl_)
            impl_->Fail("render_graph_not_recording");
        return {};
    }
    auto runtime = impl_->ResolveRuntime();
    if (!runtime) {
        impl_->Fail("graphics_not_initialized");
        return {};
    }
    detail::RuntimeBindGuard guard(runtime);
    std::string reason;
    const auto texture = Graphics::CreateRenderTexture(description, reason);
    if (!texture) {
        impl_->Fail(reason.empty() ? "render_graph_persistent_texture_failed" : reason);
        return {};
    }
    const auto handle = impl_->AddTexture(description, texture, true);
    if (!handle) {
        Graphics::Destroy(texture);
        return {};
    }
    impl_->ownedRuntime = runtime;
    if (auto* state = impl_->FindTexture(handle))
        state->owned = true;
    impl_->ownedTextures.push_back(texture);
    ++impl_->stats.persistentTextures;
    return handle;
}

RenderTextureHandle RenderGraph::ExportTexture(RenderGraphTextureHandle texture) const {
    if (!impl_)
        return {};
    const auto* state = impl_->FindTexture(texture);
    return state && state->isImported ? state->imported : RenderTextureHandle{};
}

std::vector<RenderTextureHandle> RenderGraph::ProducedTextures() const {
    std::vector<RenderTextureHandle> result;
    if (!impl_)
        return result;
    for (const auto& texture : impl_->textures)
        if (texture.owned)
            result.push_back(texture.imported);
    return result;
}

std::vector<RenderTextureHandle> RenderGraph::ImportedTextures() const {
    std::vector<RenderTextureHandle> result;
    if (!impl_)
        return result;
    for (const auto& texture : impl_->textures)
        if (texture.isImported)
            result.push_back(texture.imported);
    return result;
}

RenderGraphPassBuilder RenderGraph::AddPass(std::string name) {
    if (!impl_ || !impl_->recording || impl_->ended) {
        if (impl_)
            impl_->Fail("render_graph_not_recording");
        return RenderGraphPassBuilder(this, UINT32_MAX);
    }
    PassState pass;
    pass.name = std::move(name);
    impl_->passes.push_back(std::move(pass));
    return RenderGraphPassBuilder(this, static_cast<std::uint32_t>(impl_->passes.size() - 1));
}

RenderGraphPassBuilder RenderGraph::AddBarrier(std::string name, RenderGraphTextureHandle texture) {
    auto pass = AddPass(std::move(name));
    pass.UseColorBuffer(texture, 0, LoadOp::Load, StoreOp::Store);
    pass.MarkBarrier();
    return pass;
}

RenderGraphPassBuilder RenderGraph::AddDepthBarrier(std::string name,
                                                    RenderGraphTextureHandle texture) {
    auto pass = AddPass(std::move(name));
    pass.UseDepthBuffer(texture, LoadOp::Load, StoreOp::Store);
    pass.MarkBarrier();
    return pass;
}

void RenderGraph::SetFinalOutput(RenderGraphTextureHandle texture) {
    if (!impl_) {
        return;
    }
    if (!texture || !impl_->FindTexture(texture))
        impl_->Fail("invalid_render_graph_final_output");
    else
        impl_->finalOutput = texture;
}

const std::vector<RenderGraphComputeFence>& RenderGraph::ComputeFences() const {
    static const std::vector<RenderGraphComputeFence> empty;
    return impl_ ? impl_->computeFences : empty;
}

RenderGraphStats RenderGraph::Stats() const {
    return impl_ ? impl_->stats : RenderGraphStats{};
}

const RenderGraphOptions& RenderGraph::Options() const {
    static const RenderGraphOptions defaults;
    return impl_ ? impl_->options : defaults;
}

void RenderGraphContext::AppendSceneFrame(const SceneFrame& frame) {
    const auto commands = detail::SceneFrameAccess::Commands(frame);
    if (commands)
        detail::CommandBufferAccess::Append(*commands_, *commands);
}

// ---------------------------------------------------------------------------
// Pass builder
// ---------------------------------------------------------------------------

RenderGraphTextureHandle RenderGraphPassBuilder::ReadTexture(RenderGraphTextureHandle texture) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return {};
    }
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !graph_->impl_->FindTexture(texture)) {
        graph_->impl_->Fail("unknown_render_graph_texture");
        return {};
    }
    pass->reads.push_back(texture);
    return texture;
}

RenderGraphTextureHandle RenderGraphPassBuilder::WriteTexture(RenderGraphTextureHandle texture) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return {};
    }
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !graph_->impl_->FindTexture(texture)) {
        graph_->impl_->Fail("unknown_render_graph_texture");
        return {};
    }
    pass->writes.push_back(texture);
    return texture;
}

RenderGraphTextureHandle RenderGraphPassBuilder::UseColorBuffer(RenderGraphTextureHandle texture,
                                                                std::uint32_t index, LoadOp load,
                                                                StoreOp store, Color clear,
                                                                float clearDepth,
                                                                std::uint8_t clearStencil) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return {};
    }
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !texture || index >= 4 || !graph_->impl_->FindTexture(texture)) {
        graph_->impl_->Fail("invalid_render_graph_color_buffer");
        return {};
    }
    if (index < pass->colors.size()) {
        graph_->impl_->Fail("duplicate_render_graph_color_buffer");
        return {};
    }
    // Sparse MRT: a higher slot may be used while lower slots stay unbound (ray
    // binds RT1..RT3 with RT0 empty). Pad the gap with holes so the slot index
    // the shader writes (SV_TargetN) is preserved; a hole has no texture.
    while (pass->colors.size() < index)
        pass->colors.push_back(GraphAttachment{});
    pass->colors.push_back(GraphAttachment{texture, load, store, clear, clearDepth, clearStencil});
    pass->writes.push_back(texture);
    return texture;
}

RenderGraphTextureHandle RenderGraphPassBuilder::UseDepthBuffer(RenderGraphTextureHandle texture,
                                                                LoadOp load, StoreOp store,
                                                                float clearDepth,
                                                                std::uint8_t clearStencil) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return {};
    }
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !graph_->impl_->FindTexture(texture)) {
        graph_->impl_->Fail("invalid_render_graph_depth_buffer");
        return {};
    }
    if (pass->depth) {
        graph_->impl_->Fail("duplicate_render_graph_depth_buffer");
        return {};
    }
    pass->depth = GraphAttachment{texture, load, store, {}, clearDepth, clearStencil};
    pass->writes.push_back(texture);
    return texture;
}

RenderGraphTextureHandle
RenderGraphPassBuilder::CreateTransientTexture(const RenderTextureDesc& description) {
    if (!graph_) {
        return {};
    }
    return graph_->CreateTexture(description);
}

void RenderGraphPassBuilder::GenerateMips(RenderGraphTextureHandle texture) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !graph_->impl_->FindTexture(texture)) {
        graph_->impl_->Fail("invalid_render_graph_mips_texture");
        return;
    }
    pass->mips = texture;
    pass->reads.push_back(texture);
    pass->writes.push_back(texture);
}

void RenderGraphPassBuilder::DispatchCompute(ComputeProgramHandle program,
                                             const RenderGraphComputeBindings& bindings,
                                             std::uint32_t groupsX, std::uint32_t groupsY,
                                             std::uint32_t groupsZ) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !program || !groupsX || !groupsY || !groupsZ) {
        if (graph_->impl_)
            graph_->impl_->Fail("invalid_render_graph_compute_pass");
        return;
    }
    ComputeBindings resolved;
    for (const auto& binding : bindings.buffers) {
        const auto found = graph_->impl_->graphBuffers.find(binding.buffer.value);
        if (found == graph_->impl_->graphBuffers.end()) {
            graph_->impl_->Fail("unknown_render_graph_buffer");
            return;
        }
        resolved.buffers.push_back({binding.slot, found->second});
    }
    resolved.textures = bindings.textures;
    resolved.storageTextures = bindings.storageTextures;
    for (const auto& binding : bindings.graphStorageTextures) {
        const auto found = graph_->impl_->graphComputeTextures.find(binding.texture.value);
        if (found == graph_->impl_->graphComputeTextures.end()) {
            graph_->impl_->Fail("unknown_render_graph_compute_texture");
            return;
        }
        resolved.storageTextures.push_back({binding.slot, found->second});
    }
    for (const auto& binding : bindings.graphTextures) {
        const auto found = graph_->impl_->graphSampledTextures.find(binding.texture.value);
        if (found == graph_->impl_->graphSampledTextures.end()) {
            graph_->impl_->Fail("unknown_render_graph_sampled_texture");
            return;
        }
        resolved.textures.push_back({binding.slot, found->second});
    }
    std::vector<RenderGraphRenderTextureBinding> resolvedRenderTextures;
    for (const auto& binding : bindings.graphRenderTextures) {
        if (!graph_->impl_->FindTexture(binding.texture)) {
            graph_->impl_->Fail("unknown_render_graph_texture");
            return;
        }
        resolvedRenderTextures.push_back(binding);
    }
    std::vector<ComputeStorageTextureBinding> resolvedSampledCompute;
    for (const auto& binding : bindings.graphSampledComputeTextures) {
        const auto found = graph_->impl_->graphComputeTextures.find(binding.texture.value);
        if (found == graph_->impl_->graphComputeTextures.end()) {
            graph_->impl_->Fail("unknown_render_graph_compute_texture");
            return;
        }
        resolvedSampledCompute.push_back({binding.slot, found->second});
    }
    resolved.samplers = bindings.samplers;
    for (const auto& binding : bindings.accelerationStructures) {
        const auto found =
            graph_->impl_->graphAccelerationStructures.find(binding.accelerationStructure.value);
        if (found == graph_->impl_->graphAccelerationStructures.end()) {
            graph_->impl_->Fail("unknown_render_graph_acceleration_structure");
            return;
        }
        resolved.accelerationStructures.push_back({binding.slot, found->second});
    }
    if (resolved.buffers.empty() && resolved.textures.empty() && resolved.storageTextures.empty() &&
        resolved.samplers.empty() && resolved.accelerationStructures.empty() &&
        resolvedRenderTextures.empty() && resolvedSampledCompute.empty()) {
        graph_->impl_->Fail("invalid_render_graph_compute_pass");
        return;
    }
    pass->hasCompute = true;
    if (!resolved.accelerationStructures.empty())
        pass->rayTracing = true;
    pass->allowMerge = false;
    pass->compute.program = program;
    pass->compute.bindings = std::move(resolved);
    pass->compute.renderTextures = std::move(resolvedRenderTextures);
    pass->compute.sampledComputeTextures = std::move(resolvedSampledCompute);
    pass->compute.groups[0] = groupsX;
    pass->compute.groups[1] = groupsY;
    pass->compute.groups[2] = groupsZ;
    for (const auto& binding : pass->compute.renderTextures)
        pass->reads.push_back(binding.texture);
}

void RenderGraphPassBuilder::DispatchCompute(ComputeProgramHandle program,
                                             const ComputeBufferBinding* bindings,
                                             std::uint32_t bindingCount, std::uint32_t groupsX,
                                             std::uint32_t groupsY, std::uint32_t groupsZ) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !program || !bindings || !bindingCount || !groupsX || !groupsY || !groupsZ) {
        if (graph_->impl_)
            graph_->impl_->Fail("invalid_render_graph_compute_pass");
        return;
    }
    pass->hasCompute = true;
    pass->allowMerge = false;
    pass->compute.program = program;
    pass->compute.bindings.buffers.assign(bindings, bindings + bindingCount);
    pass->compute.groups[0] = groupsX;
    pass->compute.groups[1] = groupsY;
    pass->compute.groups[2] = groupsZ;
}

void RenderGraphPassBuilder::DispatchCompute(ComputeProgramHandle program,
                                             const ComputeBindings& bindings, std::uint32_t groupsX,
                                             std::uint32_t groupsY, std::uint32_t groupsZ) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !program || !groupsX || !groupsY || !groupsZ ||
        (bindings.buffers.empty() && bindings.textures.empty() &&
         bindings.storageTextures.empty() && bindings.samplers.empty() &&
         bindings.accelerationStructures.empty())) {
        if (graph_->impl_)
            graph_->impl_->Fail("invalid_render_graph_compute_pass");
        return;
    }
    pass->hasCompute = true;
    if (!bindings.accelerationStructures.empty())
        pass->rayTracing = true;
    pass->allowMerge = false;
    pass->compute.program = program;
    pass->compute.bindings = bindings;
    pass->compute.groups[0] = groupsX;
    pass->compute.groups[1] = groupsY;
    pass->compute.groups[2] = groupsZ;
}

void RenderGraphPassBuilder::DispatchComputeAsync(ComputeProgramHandle program,
                                                  const RenderGraphComputeBindings& bindings,
                                                  std::uint32_t groupsX, std::uint32_t groupsY,
                                                  std::uint32_t groupsZ) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    DispatchCompute(program, bindings, groupsX, groupsY, groupsZ);
    if (auto* pass = graph_->impl_->Pass(pass_); pass && pass->hasCompute)
        pass->asyncCompute = true;
}

void RenderGraphPassBuilder::DispatchRayQuery(ComputeProgramHandle program,
                                              const RenderGraphComputeBindings& bindings,
                                              std::uint32_t groupsX, std::uint32_t groupsY,
                                              std::uint32_t groupsZ) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    DispatchCompute(program, bindings, groupsX, groupsY, groupsZ);
    if (auto* pass = graph_->impl_->Pass(pass_))
        pass->rayTracing = true;
}

void RenderGraphPassBuilder::DispatchRayQuery(ComputeProgramHandle program,
                                              const ComputeBindings& bindings,
                                              std::uint32_t groupsX, std::uint32_t groupsY,
                                              std::uint32_t groupsZ) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    DispatchCompute(program, bindings, groupsX, groupsY, groupsZ);
    if (auto* pass = graph_->impl_->Pass(pass_))
        pass->rayTracing = true;
}

bool RenderGraphPassBuilder::HasComputeWork() const {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX)
        return false;
    const auto* pass = graph_->impl_->Pass(pass_);
    return pass && pass->hasCompute;
}

void RenderGraphPassBuilder::MarkBarrier() {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    auto* pass = graph_->impl_->Pass(pass_);
    if (pass) {
        pass->barrier = true;
        pass->allowMerge = false;
    } else if (graph_->impl_)
        graph_->impl_->Fail("invalid_render_graph_barrier");
}

void RenderGraphPassBuilder::AllowMerge(bool allow) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    if (auto* pass = graph_->impl_->Pass(pass_))
        pass->allowMerge = allow;
}

void RenderGraphPassBuilder::DispatchComputeAsync(ComputeProgramHandle program,
                                                  const ComputeBindings& bindings,
                                                  std::uint32_t groupsX, std::uint32_t groupsY,
                                                  std::uint32_t groupsZ) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !program || !groupsX || !groupsY || !groupsZ ||
        (bindings.buffers.empty() && bindings.textures.empty() &&
         bindings.storageTextures.empty() && bindings.samplers.empty() &&
         bindings.accelerationStructures.empty())) {
        if (graph_->impl_)
            graph_->impl_->Fail("invalid_render_graph_compute_pass");
        return;
    }
    pass->hasCompute = true;
    pass->asyncCompute = true;
    if (!bindings.accelerationStructures.empty())
        pass->rayTracing = true;
    pass->allowMerge = false;
    pass->compute.program = program;
    pass->compute.bindings = bindings;
    pass->compute.groups[0] = groupsX;
    pass->compute.groups[1] = groupsY;
    pass->compute.groups[2] = groupsZ;
}

void RenderGraphPassBuilder::UseSceneFrame(const SceneFrame& frame,
                                           RenderGraphTextureHandle finalTarget) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX)
        return;
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !graph_->impl_->FindTexture(finalTarget)) {
        graph_->impl_->Fail("invalid_scene_frame_final_target");
        return;
    }
    pass->sceneFrame = &frame;
    pass->scenePass = UINT32_MAX;
    pass->writes.push_back(finalTarget);
    pass->allowCulling = false;
}

void RenderGraphPassBuilder::UseSceneFramePass(const SceneFrame& frame, std::size_t scenePass,
                                               RenderGraphTextureHandle finalTarget) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX)
        return;
    auto* pass = graph_->impl_->Pass(pass_);
    if (!pass || !graph_->impl_->FindTexture(finalTarget)) {
        graph_->impl_->Fail("invalid_scene_frame_final_target");
        return;
    }
    pass->sceneFrame = &frame;
    pass->scenePass = scenePass;
    pass->writes.push_back(finalTarget);
    pass->allowCulling = false;
}

void RenderGraphPassBuilder::SetRenderFunc(RenderGraphRenderFunc function) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    if (auto* pass = graph_->impl_->Pass(pass_)) {
        pass->function = std::move(function);
        if (pass->function)
            pass->allowMerge = false;
    }
}

void RenderGraphPassBuilder::AllowPassCulling(bool allow) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    if (auto* pass = graph_->impl_->Pass(pass_))
        pass->allowCulling = allow;
}

void RenderGraphPassBuilder::SetName(std::string name) {
    if (!graph_ || !graph_->impl_ || pass_ == UINT32_MAX) {
        return;
    }
    if (auto* pass = graph_->impl_->Pass(pass_))
        pass->name = std::move(name);
}

// ---------------------------------------------------------------------------
// Execution context
// ---------------------------------------------------------------------------

RenderTextureHandle RenderGraphContext::Resolve(RenderGraphTextureHandle texture) const {
    if (!resolver_ || !texture)
        return {};
    return resolver_->Resolve(texture.value);
}

RenderTextureHandle RenderGraphContext::ResolveSampled(RenderGraphTextureHandle texture) const {
    if (!resolver_ || !texture)
        return {};
    return resolver_->ResolveSampled(texture.value);
}

// ---------------------------------------------------------------------------
// Compilation
// ---------------------------------------------------------------------------

bool RenderGraph::Compile(CommandBuffer& commands, RenderTextureHandle& finalTarget,
                          std::string& reason) {
    return CompileImpl(commands, finalTarget, reason, nullptr);
}

bool RenderGraph::CompileImpl(CommandBuffer& commands, RenderTextureHandle& finalTarget,
                              std::string& reason, detail::OfflineGraphOutput* offline) {
    finalTarget = {};
    if (!impl_) {
        reason = "render_graph_invalid";
        return false;
    }
    if (!impl_->recording) {
        reason = "render_graph_not_recording";
        return false;
    }
    if (!impl_->ended)
        End(reason);
    if (!impl_->error.empty()) {
        reason = impl_->error;
        return false;
    }
    if (impl_->passes.empty()) {
        reason = "render_graph_no_passes";
        return false;
    }
    bool hasComputePass = false;
    bool hasGraphicsPass = false;
    for (const auto& pass : impl_->passes) {
        if (pass.hasCompute)
            hasComputePass = true;
        else
            hasGraphicsPass = true;
    }
    if (hasGraphicsPass || !hasComputePass) {
        if (!impl_->finalOutput || !impl_->FindTexture(impl_->finalOutput)) {
            reason = "render_graph_no_final_output";
            return false;
        }
    } else if (impl_->finalOutput && !impl_->FindTexture(impl_->finalOutput)) {
        reason = "render_graph_no_final_output";
        return false;
    }
    for (const auto& pass : impl_->passes) {
        if (pass.hasCompute) {
            if (pass.mips || pass.function || !pass.colors.empty() || pass.depth) {
                reason = "render_graph_compute_pass_has_render_work";
                return false;
            }
            continue;
        }
        if (pass.mips) {
            if (!pass.colors.empty() || pass.depth || pass.function) {
                reason = "render_graph_mips_pass_has_attachments_or_function";
                return false;
            }
        } else if (!pass.function && pass.colors.empty() && !pass.depth) {
            reason = "render_graph_pass_without_work";
            return false;
        }
        for (const auto& color : pass.colors) {
            if (!color.texture)
                continue; // sparse slot
            if (!impl_->FindTexture(color.texture)) {
                reason = "unknown_render_graph_color_texture";
                return false;
            }
        }
        if (pass.depth && !impl_->FindTexture(pass.depth->texture)) {
            reason = "unknown_render_graph_depth_texture";
            return false;
        }
        for (const auto& read : pass.reads)
            if (!impl_->FindTexture(read)) {
                reason = "unknown_render_graph_read_texture";
                return false;
            }
    }
    auto runtime = impl_->ResolveRuntime();
    if (!runtime || !runtime->context) {
        reason = "graphics_not_initialized";
        return false;
    }
    detail::RuntimeBindGuard runtimeGuard(runtime);

    const auto& passes = impl_->passes;

    // Pure compute / ray-tracing graphs need neither a dummy graphics target
    // nor SetFinalOutput: lower directly into an ordered compute step schedule.
    if (!hasGraphicsPass && hasComputePass) {
        impl_->stats.declaredPasses = static_cast<std::uint32_t>(passes.size());
        impl_->stats.culledPasses = 0;
        impl_->stats.compiledPasses = 0;
        impl_->stats.computePasses = 0;
        impl_->stats.asyncComputePasses = 0;
        impl_->stats.rayTracingPasses = 0;
        impl_->computeFences.clear();

        std::vector<detail::CompiledGraphStep> steps;
        steps.reserve(passes.size());
        for (const auto& pass : passes) {
            if (pass.rayTracing && !runtime->context->Info().features.rayQuery) {
                reason = "ray_query_not_supported";
                return false;
            }
            if (!pass.compute.renderTextures.empty()) {
                reason = "compute_render_texture_requires_graphics_pass";
                return false;
            }
            detail::CompiledGraphStep step;
            step.kind = detail::CompiledGraphStep::Kind::Compute;
            step.compute.name = pass.name;
            step.compute.program = pass.compute.program;
            step.compute.bindings = pass.compute.bindings;
            step.compute.sampledComputeTextures = pass.compute.sampledComputeTextures;
            step.compute.groups[0] = pass.compute.groups[0];
            step.compute.groups[1] = pass.compute.groups[1];
            step.compute.groups[2] = pass.compute.groups[2];
            step.compute.asyncCompute = pass.asyncCompute;
            step.compute.rayTracing = pass.rayTracing;
            steps.push_back(std::move(step));
            ++impl_->stats.computePasses;
            ++impl_->stats.compiledPasses;
            if (pass.asyncCompute)
                ++impl_->stats.asyncComputePasses;
            if (pass.rayTracing)
                ++impl_->stats.rayTracingPasses;
        }
        detail::CommandBufferAccess::AttachCompiledSteps(commands, std::move(steps));
        finalTarget = {};
        reason.clear();
        return true;
    }

    // Resolve imported descriptions from the live resource registry. The graph
    // itself never owns these resources.
    auto& contextRegistry = runtime->context->Registry();
    for (auto& texture : impl_->textures) {
        if (!texture.isImported)
            continue;
        const auto* record = contextRegistry.FindRenderTexture(texture.imported);
        if (!record) {
            reason = "unknown_imported_render_texture";
            return false;
        }
        texture.description = record->publicDescription;
    }

    // Graph-level culling: a pass is needed when one of its writes is reachable
    // from the final output or is an imported side effect. Load attachments are
    // reads; ReadTexture and mip generation are explicit reads.
    std::vector<bool> needed(passes.size(), true);
    if (impl_->options.allowPassCulling) {
        std::fill(needed.begin(), needed.end(), false);
        std::set<std::uint64_t> wanted;
        wanted.insert(impl_->finalOutput.value);
        for (std::size_t i = 0; i < passes.size(); ++i) {
            bool rooted = passes[i].hasCompute;
            for (const auto write : passes[i].writes) {
                const auto* texture = impl_->FindTexture(write);
                if (texture && texture->isImported)
                    rooted = true;
            }
            if (!passes[i].allowCulling)
                rooted = true;
            if (rooted) {
                needed[i] = true;
                for (const auto read : passes[i].reads)
                    wanted.insert(read.value);
                for (const auto& color : passes[i].colors)
                    if (color.texture && color.load == LoadOp::Load)
                        wanted.insert(color.texture.value);
                if (passes[i].depth && passes[i].depth->load == LoadOp::Load)
                    wanted.insert(passes[i].depth->texture.value);
            }
        }
        bool changed = true;
        while (changed) {
            changed = false;
            for (std::size_t i = 0; i < passes.size(); ++i) {
                if (needed[i])
                    continue;
                bool writesWanted = false;
                for (const auto write : passes[i].writes)
                    if (wanted.count(write.value))
                        writesWanted = true;
                if (!writesWanted)
                    continue;
                needed[i] = true;
                changed = true;
                for (const auto read : passes[i].reads)
                    wanted.insert(read.value);
                for (const auto& color : passes[i].colors)
                    if (color.load == LoadOp::Load)
                        wanted.insert(color.texture.value);
                if (passes[i].depth && passes[i].depth->load == LoadOp::Load)
                    wanted.insert(passes[i].depth->texture.value);
            }
        }
    }

    // Lifetime bookkeeping for allocation/aliasing diagnostics.
    for (auto& texture : impl_->textures)
        texture.used = false;
    std::uint32_t kept = 0;
    std::vector<std::size_t> keptOriginal;
    for (std::size_t i = 0; i < passes.size(); ++i) {
        if (!needed[i])
            continue;
        keptOriginal.push_back(i);
        for (const auto& color : passes[i].colors)
            if (auto* texture = impl_->FindTexture(color.texture)) {
                if (!texture->used) {
                    texture->firstPass = kept;
                    texture->used = true;
                }
                texture->lastPass = kept;
                texture->written = true;
            }
        if (passes[i].depth)
            if (auto* texture = impl_->FindTexture(passes[i].depth->texture)) {
                if (!texture->used) {
                    texture->firstPass = kept;
                    texture->used = true;
                }
                texture->lastPass = kept;
                texture->written = true;
            }
        for (const auto read : passes[i].reads)
            if (auto* texture = impl_->FindTexture(read)) {
                if (!texture->used) {
                    texture->firstPass = kept;
                    texture->used = true;
                }
                texture->lastPass = kept;
                texture->read = true;
            }
        // Explicit WriteTexture operations (for example a Blit destination)
        // are writes without an attachment. They still need an allocation and
        // must participate in lifetime tracking.
        for (const auto write : passes[i].writes)
            if (auto* texture = impl_->FindTexture(write)) {
                if (!texture->used) {
                    texture->firstPass = kept;
                    texture->used = true;
                }
                texture->lastPass = kept;
                texture->written = true;
            }
        ++kept;
    }
    impl_->stats.declaredPasses = static_cast<std::uint32_t>(passes.size());
    impl_->stats.culledPasses = static_cast<std::uint32_t>(passes.size() - kept);

    bool seenGraphicsPass = false;
    bool hasComputeAfterGraphics = false;
    for (std::size_t i = 0; i < passes.size(); ++i) {
        if (!needed[i])
            continue;
        if (passes[i].hasCompute) {
            if (seenGraphicsPass)
                hasComputeAfterGraphics = true;
        } else {
            seenGraphicsPass = true;
        }
    }

    // Interleaved graphics <-> compute/ray-tracing schedule: partition kept
    // passes into maximal contiguous graphics segments separated by compute/RT
    // steps. Any non-imported texture whose lifetime spans across a compute
    // boundary is promoted to a graph-owned persistent render target so its
    // GPU contents survive across segments without CPU readback.
    if (hasComputePass && hasComputeAfterGraphics) {
        const auto logicalScene =
            impl_->sceneNamespace ? impl_->sceneNamespace : NextLogicalScene();
        const auto renderScene = impl_->sceneNamespace ? impl_->sceneNamespace : NextRenderScene();

        struct Run {
            bool isCompute = false;
            std::vector<std::size_t> passIndices;
        };
        std::vector<Run> runs;
        std::vector<int> passSegment(passes.size(), -1);
        int nextSegment = 0;
        for (std::size_t i = 0; i < passes.size(); ++i) {
            if (!needed[i])
                continue;
            if (passes[i].hasCompute) {
                Run run;
                run.isCompute = true;
                run.passIndices.push_back(i);
                runs.push_back(std::move(run));
            } else {
                if (runs.empty() || runs.back().isCompute) {
                    Run run;
                    run.isCompute = false;
                    runs.push_back(std::move(run));
                    ++nextSegment;
                }
                runs.back().passIndices.push_back(i);
                passSegment[i] = nextSegment - 1;
            }
        }

        // Promote transient textures spanning multiple graphics segments or
        // consumed by a compute pass as Texture2D SRVs.
        std::set<std::uint64_t> readByCompute;
        std::unordered_map<std::uint64_t, int> lastRunUsingTexture;
        for (std::size_t runIdx = 0; runIdx < runs.size(); ++runIdx) {
            for (const auto idx : runs[runIdx].passIndices) {
                const auto& pass = passes[idx];
                const auto touchRun = [&](RenderGraphTextureHandle h) {
                    if (h)
                        lastRunUsingTexture[h.value] = static_cast<int>(runIdx);
                };
                for (const auto& color : pass.colors)
                    touchRun(color.texture);
                if (pass.depth)
                    touchRun(pass.depth->texture);
                for (const auto r : pass.reads)
                    touchRun(r);
                for (const auto w : pass.writes)
                    touchRun(w);
                touchRun(pass.mips);
                for (const auto& rt : pass.compute.renderTextures) {
                    readByCompute.insert(rt.texture.value);
                    touchRun(rt.texture);
                }
            }
        }
        std::set<std::uint64_t> initializedTargets;
        for (auto& texture : impl_->textures) {
            if (texture.isImported) {
                initializedTargets.insert(texture.imported.value);
                continue;
            }
            if (!texture.used)
                continue;
            int minSeg = -1;
            int maxSeg = -1;
            const auto touch = [&](int seg) {
                if (seg < 0)
                    return;
                if (minSeg < 0 || seg < minSeg)
                    minSeg = seg;
                if (seg > maxSeg)
                    maxSeg = seg;
            };
            for (std::size_t i = 0; i < passes.size(); ++i) {
                if (!needed[i] || passSegment[i] < 0)
                    continue;
                for (const auto& color : passes[i].colors)
                    if (color.texture.value == texture.handle.value)
                        touch(passSegment[i]);
                if (passes[i].depth && passes[i].depth->texture.value == texture.handle.value)
                    touch(passSegment[i]);
                for (const auto r : passes[i].reads)
                    if (r.value == texture.handle.value)
                        touch(passSegment[i]);
                for (const auto w : passes[i].writes)
                    if (w.value == texture.handle.value)
                        touch(passSegment[i]);
                if (passes[i].mips.value == texture.handle.value)
                    touch(passSegment[i]);
            }
            if ((minSeg >= 0 && minSeg != maxSeg) || readByCompute.count(texture.handle.value)) {
                std::string allocReason;
                const auto persistent =
                    Graphics::CreateRenderTexture(texture.description, allocReason);
                if (!persistent) {
                    reason = allocReason.empty() ? "render_graph_persistent_texture_failed"
                                                 : allocReason;
                    return false;
                }
                impl_->ownedRuntime = runtime;
                impl_->ownedTextures.push_back(persistent);
                texture.imported = persistent;
                texture.isImported = true;
                texture.owned = true;
                ++impl_->stats.persistentTextures;
            }
        }

        impl_->computeFences.clear();
        impl_->stats.compiledPasses = 0;
        impl_->stats.nativePassBatches = 0;
        impl_->stats.dependencyEdges = 0;
        impl_->stats.mergedPasses = 0;
        impl_->stats.trimmedStores = 0;
        impl_->stats.maxLiveTargets = 0;
        impl_->stats.computePasses = 0;
        impl_->stats.asyncComputePasses = 0;
        impl_->stats.rayTracingPasses = 0;

        std::vector<detail::CompiledGraphStep> steps;
        RenderTextureHandle resolvedFinal{};

        const auto resolveComputeTexture = [&](ComputeTextureHandle h) {
            return runtime->context->NativeComputeTexture(h);
        };
        // Explicitly imported inputs live through execution. Share their GPU
        // allocation across compute and raster segments, including later frames.
        const auto resolveSampledTexture = [&](TextureHandle texture) {
            if (!impl_->graphSampledTextures.count(texture.value))
                return rhi::Handle{};
            std::string ignored;
            return runtime->context->EnsureTexture(texture, ignored);
        };
        for (std::size_t runIdx = 0; runIdx < runs.size(); ++runIdx) {
            const auto& run = runs[runIdx];
            if (run.isCompute) {
                const auto& pass = passes[run.passIndices.front()];
                if (pass.rayTracing && !runtime->context->Info().features.rayQuery) {
                    reason = "ray_query_not_supported";
                    return false;
                }
                detail::CompiledGraphStep step;
                step.kind = detail::CompiledGraphStep::Kind::Compute;
                step.compute.name = pass.name;
                step.compute.program = pass.compute.program;
                step.compute.bindings = pass.compute.bindings;
                step.compute.sampledComputeTextures = pass.compute.sampledComputeTextures;
                for (const auto& rt : pass.compute.renderTextures) {
                    const auto* tex = impl_->FindTexture(rt.texture);
                    if (!tex || !tex->isImported || !tex->imported) {
                        reason = "unresolved_compute_render_texture";
                        return false;
                    }
                    step.compute.renderTextures.push_back({rt.slot, renderScene, tex->imported});
                }
                step.compute.groups[0] = pass.compute.groups[0];
                step.compute.groups[1] = pass.compute.groups[1];
                step.compute.groups[2] = pass.compute.groups[2];
                step.compute.asyncCompute = pass.asyncCompute;
                step.compute.rayTracing = pass.rayTracing;
                steps.push_back(std::move(step));
                ++impl_->stats.computePasses;
                ++impl_->stats.compiledPasses;
                if (pass.asyncCompute)
                    ++impl_->stats.asyncComputePasses;
                if (pass.rayTracing)
                    ++impl_->stats.rayTracingPasses;
                continue;
            }

            ResolveMap segResolved;
            CommandBuffer segRecorded;
            std::set<std::uint64_t> segTextures;
            for (const auto idx : run.passIndices) {
                const auto& pass = passes[idx];
                for (const auto& color : pass.colors)
                    if (color.texture)
                        segTextures.insert(color.texture.value);
                if (pass.depth)
                    segTextures.insert(pass.depth->texture.value);
                for (const auto r : pass.reads)
                    segTextures.insert(r.value);
                for (const auto w : pass.writes)
                    segTextures.insert(w.value);
                if (pass.mips)
                    segTextures.insert(pass.mips.value);
            }
            for (const auto& texture : impl_->textures) {
                if (!segTextures.count(texture.handle.value))
                    continue;
                if (texture.isImported) {
                    segResolved.targets.emplace(texture.handle.value, texture.imported);
                    continue;
                }
                const auto handle = segRecorded.GetTemporaryRT(texture.description);
                if (!handle) {
                    reason = "render_graph_temporary_allocation_failed";
                    return false;
                }
                segResolved.targets.emplace(texture.handle.value, handle);
                ++impl_->stats.transientTextures;
            }
            segResolved.sampled = segResolved.targets;
            detail::RenderGraphResolver segResolver(segResolved);

            for (const auto idx : run.passIndices) {
                const auto& pass = passes[idx];
                if (pass.mips) {
                    const auto found = segResolved.targets.find(pass.mips.value);
                    if (found == segResolved.targets.end()) {
                        reason = "render_graph_mips_failed";
                        return false;
                    }
                    segRecorded.GenerateMips(found->second);
                    ++impl_->stats.drawCalls;
                    continue;
                }
                if (!pass.colors.empty() || pass.depth) {
                    RenderTargetBinding colors[4]{};
                    for (std::size_t c = 0; c < pass.colors.size(); ++c) {
                        if (!pass.colors[c].texture) {
                            colors[c].load = LoadOp::Load;
                            colors[c].store = StoreOp::Discard;
                            continue;
                        }
                        const auto found = segResolved.targets.find(pass.colors[c].texture.value);
                        if (found == segResolved.targets.end()) {
                            reason = "render_graph_unresolved_color_attachment";
                            return false;
                        }
                        colors[c].texture = found->second;
                        colors[c].load = pass.colors[c].load;
                        colors[c].store = pass.colors[c].store;
                        colors[c].clear = pass.colors[c].clear;
                        colors[c].clearDepth = pass.colors[c].clearDepth;
                        colors[c].clearStencil = pass.colors[c].clearStencil;
                    }
                    RenderTargetBinding depth{};
                    RenderTargetBinding* depthPtr = nullptr;
                    if (pass.depth) {
                        const auto found = segResolved.targets.find(pass.depth->texture.value);
                        if (found == segResolved.targets.end()) {
                            reason = "render_graph_unresolved_depth_attachment";
                            return false;
                        }
                        depth.texture = found->second;
                        depth.load = pass.depth->load;
                        depth.store = pass.depth->store;
                        depth.clear = pass.depth->clear;
                        depth.clearDepth = pass.depth->clearDepth;
                        depth.clearStencil = pass.depth->clearStencil;
                        depthPtr = &depth;
                    }
                    segRecorded.SetRenderTargets(colors, pass.colors.size(), depthPtr);
                    for (const auto& color : pass.colors)
                        if (color.texture)
                            ++impl_->stats.colorAttachments;
                }
                if (pass.function) {
                    RenderGraphContext context(segRecorded, &segResolver);
                    pass.function(context);
                }
            }

            std::set<std::uint64_t> segReleased;
            for (const auto& entry : segResolved.targets)
                if ((entry.second.value & (1ull << 63)) != 0 &&
                    segReleased.insert(entry.second.value).second)
                    segRecorded.ReleaseTemporaryRT(entry.second);

            detail::FrameCommandStream segStream;
            segStream.buffers.push_back(detail::CommandBufferAccess::Capture(segRecorded));
            for (const auto idx : run.passIndices) {
                const auto& pass = passes[idx];
                if (!pass.sceneFrame)
                    continue;
                const CommandBuffer* sceneCommands = nullptr;
                if (pass.scenePass == UINT32_MAX) {
                    const auto full = detail::SceneFrameAccess::Commands(*pass.sceneFrame);
                    sceneCommands = full.get();
                } else {
                    sceneCommands = detail::SceneFrameAccess::ScenePassCommands(*pass.sceneFrame,
                                                                                pass.scenePass);
                }
                if (!sceneCommands)
                    continue;
                const auto* compiledScene =
                    detail::CommandBufferAccess::CompiledCommands(*sceneCommands);
                if (!compiledScene)
                    continue;
                for (const auto& buffer : compiledScene->buffers)
                    segStream.buffers.push_back(buffer);
                for (const auto& target : compiledScene->declaredTargets)
                    segStream.declaredTargets.push_back(target);
            }

            detail::ResourceRegistry segRegistry;
            segRegistry.CopyAssetsFrom(contextRegistry);
            for (const auto idx : run.passIndices)
                if (passes[idx].sceneFrame)
                    if (const auto* sceneRegistry =
                            detail::SceneFrameAccess::Registry(*passes[idx].sceneFrame))
                        segRegistry.CopyAllFrom(*sceneRegistry);
            for (const auto& texture : impl_->textures) {
                if (!texture.isImported)
                    continue;
                const auto* record = contextRegistry.FindRenderTexture(texture.imported);
                if (!record) {
                    reason = "unknown_imported_render_texture";
                    return false;
                }
                const bool isInit = initializedTargets.count(texture.imported.value) != 0;
                if (segRegistry.FindRenderTexture(texture.imported)) {
                    if (isInit)
                        segRegistry.MarkRenderTextureInitialized(texture.imported);
                    continue;
                }
                std::string ignored;
                if (!segRegistry.AddRenderTexture(texture.imported, record->publicDescription,
                                                  ignored, isInit)) {
                    reason = "duplicate_imported_render_texture";
                    return false;
                }
            }

            detail::CompiledFrame segCompiled;
            if (!detail::CompileFrame(segStream, segRegistry, segCompiled, reason,
                                      resolveComputeTexture, resolveSampledTexture))
                return false;

            // Keep previously initialized persistent targets that later
            // graphics or compute runs still read alive in this scene.
            for (const auto& texture : impl_->textures) {
                if (!texture.isImported || !initializedTargets.count(texture.imported.value))
                    continue;
                const auto lastIt = lastRunUsingTexture.find(texture.handle.value);
                if (lastIt == lastRunUsingTexture.end() ||
                    lastIt->second <= static_cast<int>(runIdx))
                    continue;
                const bool present = std::any_of(
                    segCompiled.frame.targets.begin(), segCompiled.frame.targets.end(),
                    [&](const rhi::FrameTarget& t) { return t.id == texture.imported.value; });
                if (present)
                    continue;
                if (const auto* record = contextRegistry.FindRenderTexture(texture.imported)) {
                    rhi::FrameTarget keep;
                    keep.id = texture.imported.value;
                    keep.description = record->description;
                    keep.initialized = true;
                    segCompiled.frame.targets.push_back(std::move(keep));
                }
            }

            RenderTextureHandle segFinalTarget{};
            const auto segFinalIt = segResolved.targets.find(impl_->finalOutput.value);
            if (segFinalIt != segResolved.targets.end()) {
                for (const auto& target : segCompiled.frame.targets) {
                    if (target.id == segFinalIt->second.value) {
                        segCompiled.frame.finalColor = segFinalIt->second.value;
                        segFinalTarget = segFinalIt->second;
                        resolvedFinal = segFinalIt->second;
                        break;
                    }
                }
            } else {
                segCompiled.frame.finalColor = 0;
            }
            for (auto& target : segCompiled.frame.targets)
                if (initializedTargets.count(target.id))
                    target.initialized = true;

            auto validation = rhi::ValidateRenderFrame(segCompiled.frame);
            if (!validation) {
                reason = validation.reason;
                return false;
            }
            if (impl_->options.samples > 1) {
                const auto multisampled =
                    rhi::ApplyFrameMultisampling(segCompiled.frame, impl_->options.samples);
                if (!multisampled) {
                    reason = multisampled.reason;
                    return false;
                }
            }

            rhi::FrameGraphOptions graphOptions;
            graphOptions.reorder = false;
            bool segMergeable = true;
            for (const auto idx : run.passIndices) {
                if (passes[idx].barrier) {
                    ++impl_->stats.barriers;
                    segMergeable = false;
                }
                segMergeable = segMergeable && passes[idx].allowMerge;
            }
            graphOptions.mergePasses =
                (impl_->options.mergeAdjacentPasses || impl_->options.nativePassBatching) &&
                segMergeable;
            graphOptions.cullEmptyPasses = true;
            graphOptions.trimIntermediateStores = impl_->options.trimIntermediateStores;
            graphOptions.preserveExternalTargets = true;
            rhi::FrameGraphPlan plan;
            const auto optimized = rhi::CompileRenderGraph(segCompiled.frame, graphOptions, plan);
            if (!optimized) {
                reason = optimized.reason;
                return false;
            }
            segCompiled.frame = std::move(plan.frame);
            impl_->stats.compiledPasses +=
                static_cast<std::uint32_t>(segCompiled.frame.passes.size());
            for (const auto& pass : segCompiled.frame.passes)
                if (!pass.copy && !pass.generateMips)
                    ++impl_->stats.nativePassBatches;
            impl_->stats.dependencyEdges += static_cast<std::uint32_t>(plan.edges.size());
            impl_->stats.mergedPasses += plan.stats.mergedPasses;
            impl_->stats.trimmedStores += plan.stats.trimmedStores;
            impl_->stats.maxLiveTargets =
                std::max(impl_->stats.maxLiveTargets, plan.stats.maxLiveTargets);

            for (const auto& target : segCompiled.frame.targets)
                initializedTargets.insert(target.id);

            detail::CompiledGraphStep step;
            step.kind = detail::CompiledGraphStep::Kind::Graphics;
            step.graphics.frame = std::move(segCompiled.frame);
            step.graphics.logicalScene = logicalScene;
            step.graphics.renderScene = renderScene;
            step.graphics.target = segFinalTarget;
            steps.push_back(std::move(step));
        }

        // Preserve replay resources whose lifetime spans across an intermediate
        // graphics segment sharing the same renderScene, so SceneRenderer::Prepare
        // does not prematurely retire a resource in segment M that segment B > M
        // still references.
        std::vector<std::size_t> graphicsStepIndices;
        for (std::size_t i = 0; i < steps.size(); ++i)
            if (steps[i].kind == detail::CompiledGraphStep::Kind::Graphics)
                graphicsStepIndices.push_back(i);
        if (graphicsStepIndices.size() >= 3u) {
            struct ResourceSpan {
                std::size_t first = 0;
                std::size_t last = 0;
                std::size_t sampleIndex = 0;
            };
            std::map<rhi::ReplayResourceKey, ResourceSpan> spans;
            for (std::size_t gi = 0; gi < graphicsStepIndices.size(); ++gi) {
                const auto& resList = steps[graphicsStepIndices[gi]].graphics.frame.resources;
                for (std::size_t ri = 0; ri < resList.size(); ++ri) {
                    auto it = spans.find(resList[ri].key);
                    if (it == spans.end()) {
                        spans.emplace(resList[ri].key, ResourceSpan{gi, gi, ri});
                    } else {
                        it->second.last = gi;
                    }
                }
            }
            std::vector<std::vector<rhi::ModelReplayResource>> keepAlive(
                graphicsStepIndices.size());
            for (std::size_t gi = 1; gi + 1 < graphicsStepIndices.size(); ++gi) {
                const auto& resList = steps[graphicsStepIndices[gi]].graphics.frame.resources;
                std::set<rhi::ReplayResourceKey> present;
                for (const auto& r : resList)
                    present.insert(r.key);
                for (const auto& [key, span] : spans) {
                    if (span.first < gi && gi < span.last && !present.count(key)) {
                        const auto& src = steps[graphicsStepIndices[span.first]]
                                              .graphics.frame.resources[span.sampleIndex];
                        keepAlive[gi].push_back(src);
                    }
                }
            }
            for (std::size_t gi = 1; gi + 1 < graphicsStepIndices.size(); ++gi) {
                auto& dst = steps[graphicsStepIndices[gi]].graphics.frame.resources;
                for (auto& r : keepAlive[gi])
                    dst.push_back(std::move(r));
            }
        }

        if (!resolvedFinal) {
            if (const auto* finalTex = impl_->FindTexture(impl_->finalOutput);
                finalTex && finalTex->isImported) {
                resolvedFinal = finalTex->imported;
            }
        }
        detail::CommandBufferAccess::AttachCompiledSteps(commands, std::move(steps));
        finalTarget = resolvedFinal;
        reason.clear();
        return true;
    }

    // Allocate graph-owned temporaries after culling so culled work does not
    // consume frame resources. Imported textures keep their public handle.
    ResolveMap resolved;
    CommandBuffer recorded;
    struct TemporaryGroup {
        RenderTextureDesc description;
        std::uint32_t lastPass = 0;
        RenderTextureHandle handle;
    };
    std::vector<TemporaryGroup> temporaryGroups;
    const auto sameDescription = [](const RenderTextureDesc& a, const RenderTextureDesc& b) {
        const auto mappedA = detail::MapRenderTextureDesc(a);
        const auto mappedB = detail::MapRenderTextureDesc(b);
        return rhi::EqualRenderTextureDesc(mappedA, mappedB);
    };
    const auto startsWithClear = [&](const TextureState& texture) {
        if (!texture.used || texture.firstPass >= keptOriginal.size())
            return false;
        const auto& first = passes[keptOriginal[texture.firstPass]];
        for (const auto& color : first.colors)
            if (color.texture.value == texture.handle.value && color.load == LoadOp::Clear)
                return true;
        return first.depth && first.depth->texture.value == texture.handle.value &&
               first.depth->load == LoadOp::Clear;
    };
    for (const auto& texture : impl_->textures) {
        if (!texture.used)
            continue;
        if (texture.isImported) {
            resolved.targets.emplace(texture.handle.value, texture.imported);
            continue;
        }
        bool aliased = false;
        if (impl_->options.aliasTransientTextures && impl_->options.samples == 1 &&
            startsWithClear(texture)) {
            for (auto& group : temporaryGroups) {
                if (group.lastPass >= texture.firstPass ||
                    !sameDescription(group.description, texture.description))
                    continue;
                resolved.targets.emplace(texture.handle.value, group.handle);
                group.lastPass = texture.lastPass;
                ++impl_->stats.aliasedTextures;
                aliased = true;
                break;
            }
        }
        if (aliased)
            continue;
        const auto handle = recorded.GetTemporaryRT(texture.description);
        if (!handle) {
            reason = "render_graph_temporary_allocation_failed";
            return false;
        }
        temporaryGroups.push_back({texture.description, texture.lastPass, handle});
        resolved.targets.emplace(texture.handle.value, handle);
        ++impl_->stats.transientTextures;
    }
    impl_->stats.aliasCandidates = impl_->stats.transientTextures + impl_->stats.aliasedTextures;

    // Every graph target can also be sampled by a later pass. The render-target
    // binding path resolves dimensions from the frame target description.
    resolved.sampled = resolved.targets;
    detail::RenderGraphResolver resolver(resolved);
    for (std::size_t i = 0; i < passes.size(); ++i) {
        if (!needed[i])
            continue;
        const auto& pass = passes[i];
        if (pass.mips) {
            const auto found = resolved.targets.find(pass.mips.value);
            if (found == resolved.targets.end()) {
                reason = "render_graph_mips_failed";
                return false;
            }
            recorded.GenerateMips(found->second);
            ++impl_->stats.drawCalls;
            continue;
        }

        if (!pass.colors.empty() || pass.depth) {
            RenderTargetBinding colors[4]{};
            for (std::size_t c = 0; c < pass.colors.size(); ++c) {
                if (!pass.colors[c].texture) {
                    // Sparse slot: keep the index, bind no texture.
                    colors[c].load = LoadOp::Load;
                    colors[c].store = StoreOp::Discard;
                    continue;
                }
                const auto found = resolved.targets.find(pass.colors[c].texture.value);
                if (found == resolved.targets.end()) {
                    reason = "render_graph_unresolved_color_attachment";
                    return false;
                }
                colors[c].texture = found->second;
                colors[c].load = pass.colors[c].load;
                colors[c].store = pass.colors[c].store;
                colors[c].clear = pass.colors[c].clear;
                colors[c].clearDepth = pass.colors[c].clearDepth;
                colors[c].clearStencil = pass.colors[c].clearStencil;
            }
            RenderTargetBinding depth{};
            RenderTargetBinding* depthPtr = nullptr;
            if (pass.depth) {
                const auto found = resolved.targets.find(pass.depth->texture.value);
                if (found == resolved.targets.end()) {
                    reason = "render_graph_unresolved_depth_attachment";
                    return false;
                }
                depth.texture = found->second;
                depth.load = pass.depth->load;
                depth.store = pass.depth->store;
                depth.clear = pass.depth->clear;
                depth.clearDepth = pass.depth->clearDepth;
                depth.clearStencil = pass.depth->clearStencil;
                depthPtr = &depth;
            }
            recorded.SetRenderTargets(colors, pass.colors.size(), depthPtr);
            for (const auto& color : pass.colors)
                if (color.texture)
                    ++impl_->stats.colorAttachments;
        }

        if (pass.function) {
            RenderGraphContext context(recorded, &resolver);
            pass.function(context);
        }
    }

    std::set<std::uint64_t> releasedTemporaries;
    for (const auto& entry : resolved.targets)
        if ((entry.second.value & (1ull << 63)) != 0 &&
            releasedTemporaries.insert(entry.second.value).second)
            recorded.ReleaseTemporaryRT(entry.second);

    // Lower the recorded command stream into the existing IR, then let the
    // deterministic frame graph compiler perform store trimming and culling.
    auto snapshot = detail::CommandBufferAccess::Capture(recorded);
    detail::FrameCommandStream stream;
    stream.buffers.push_back(std::move(snapshot));
    for (const auto& pass : passes) {
        if (!pass.sceneFrame)
            continue;
        const CommandBuffer* commands = nullptr;
        if (pass.scenePass == UINT32_MAX) {
            const auto full = detail::SceneFrameAccess::Commands(*pass.sceneFrame);
            commands = full.get();
        } else {
            commands =
                detail::SceneFrameAccess::ScenePassCommands(*pass.sceneFrame, pass.scenePass);
        }
        if (!commands)
            continue;
        const auto* compiled = detail::CommandBufferAccess::CompiledCommands(*commands);
        if (!compiled)
            continue;
        for (const auto& buffer : compiled->buffers)
            stream.buffers.push_back(buffer);
        for (const auto& target : compiled->declaredTargets)
            stream.declaredTargets.push_back(target);
    }

    detail::ResourceRegistry compileRegistry;
    compileRegistry.CopyAssetsFrom(contextRegistry);
    for (const auto& pass : passes)
        if (pass.sceneFrame)
            if (const auto* sceneRegistry = detail::SceneFrameAccess::Registry(*pass.sceneFrame))
                compileRegistry.CopyAllFrom(*sceneRegistry);
    // Imported render targets are needed by CompileFrame's attachment lookup.
    // Copy them explicitly instead of copying compiled programs/materials.
    for (const auto& texture : impl_->textures) {
        if (!texture.isImported)
            continue;
        const auto* record = contextRegistry.FindRenderTexture(texture.imported);
        if (!record) {
            reason = "unknown_imported_render_texture";
            return false;
        }
        if (compileRegistry.FindRenderTexture(texture.imported)) {
            compileRegistry.MarkRenderTextureInitialized(texture.imported);
            continue;
        }
        std::string ignored;
        if (!compileRegistry.AddRenderTexture(texture.imported, record->publicDescription, ignored,
                                              true)) {
            reason = "duplicate_imported_render_texture";
            return false;
        }
    }

    detail::CompiledFrame compiled;
    const auto resolveComputeTexture = [&](ComputeTextureHandle h) {
        return runtime->context->NativeComputeTexture(h);
    };
    if (!detail::CompileFrame(stream, compileRegistry, compiled, reason, resolveComputeTexture))
        return false;

    const auto finalResolved = resolved.targets.find(impl_->finalOutput.value);
    if (finalResolved == resolved.targets.end()) {
        reason = "render_graph_final_not_resolved";
        return false;
    }
    compiled.frame.finalColor = finalResolved->second.value;
    // Imported/persistent targets already contain valid contents when the
    // graph begins. This is what lets a MainGraph sample a ShadowGraph output
    // without inserting a fake clear/load-before-write pass.
    for (const auto& texture : impl_->textures) {
        if (!texture.isImported)
            continue;
        for (auto& target : compiled.frame.targets)
            if (target.id == texture.imported.value)
                target.initialized = true;
    }
    auto validation = rhi::ValidateRenderFrame(compiled.frame);
    if (!validation) {
        reason = validation.reason;
        return false;
    }

    if (impl_->options.samples > 1) {
        const auto multisampled =
            rhi::ApplyFrameMultisampling(compiled.frame, impl_->options.samples);
        if (!multisampled) {
            reason = multisampled.reason;
            return false;
        }
    }

    rhi::FrameGraphOptions graphOptions;
    graphOptions.reorder = false;
    impl_->stats.barriers = 0;
    for (const auto& pass : passes)
        if (pass.barrier)
            ++impl_->stats.barriers;
    const bool hasBarrier = impl_->stats.barriers != 0;
    bool allMergeable = !hasBarrier;
    for (const auto& pass : passes)
        allMergeable = allMergeable && pass.allowMerge;
    graphOptions.mergePasses =
        (impl_->options.mergeAdjacentPasses || impl_->options.nativePassBatching) && allMergeable;
    graphOptions.cullEmptyPasses = true;
    graphOptions.trimIntermediateStores = impl_->options.trimIntermediateStores;
    graphOptions.preserveExternalTargets = true;
    rhi::FrameGraphStats scheduleStats;
    const auto previousHits = offline ? offline->cache.Hits() : 0;
    const auto optimized =
        offline && !hasComputePass
            ? offline->cache.Compile(compiled.frame, graphOptions, scheduleStats)
            : rhi::CompileRenderGraph(compiled.frame, graphOptions, &scheduleStats);
    if (!optimized) {
        reason = optimized.reason;
        return false;
    }
    impl_->stats.compiledPasses = static_cast<std::uint32_t>(compiled.frame.passes.size());
    // Native-pass batches are the passes the renderer opens as one backend
    // render pass (Vulkan vkCmdBeginRendering / D3D11 OMSetRenderTargets).
    // Copy and mip-generation passes run outside a render pass, so they are
    // not batches. This is the real count, not compiledPasses.
    impl_->stats.nativePassBatches = 0;
    for (const auto& pass : compiled.frame.passes)
        if (!pass.copy && !pass.generateMips)
            ++impl_->stats.nativePassBatches;
    impl_->stats.reusedFrameSchedule = offline && offline->cache.Hits() != previousHits;
    impl_->stats.dependencyEdges = scheduleStats.edges;
    impl_->stats.mergedPasses = scheduleStats.mergedPasses;
    impl_->stats.trimmedStores = scheduleStats.trimmedStores;
    impl_->stats.maxLiveTargets = scheduleStats.maxLiveTargets;

    impl_->computeFences.clear();
    const auto logicalScene = impl_->sceneNamespace ? impl_->sceneNamespace : NextLogicalScene();
    const auto renderScene = impl_->sceneNamespace ? impl_->sceneNamespace : NextRenderScene();

    if (hasComputePass) {
        std::vector<detail::CompiledGraphStep> steps;
        for (std::size_t i = 0; i < passes.size(); ++i) {
            if (!needed[i] || !passes[i].hasCompute)
                continue;
            if (passes[i].rayTracing && !runtime->context->Info().features.rayQuery) {
                reason = "ray_query_not_supported";
                return false;
            }
            if (!passes[i].compute.renderTextures.empty()) {
                reason = "compute_render_texture_requires_prior_graphics_pass";
                return false;
            }
            detail::CompiledGraphStep step;
            step.kind = detail::CompiledGraphStep::Kind::Compute;
            step.compute.name = passes[i].name;
            step.compute.program = passes[i].compute.program;
            step.compute.bindings = passes[i].compute.bindings;
            step.compute.sampledComputeTextures = passes[i].compute.sampledComputeTextures;
            step.compute.groups[0] = passes[i].compute.groups[0];
            step.compute.groups[1] = passes[i].compute.groups[1];
            step.compute.groups[2] = passes[i].compute.groups[2];
            step.compute.asyncCompute = passes[i].asyncCompute;
            step.compute.rayTracing = passes[i].rayTracing;
            steps.push_back(std::move(step));
            ++impl_->stats.computePasses;
            if (passes[i].asyncCompute)
                ++impl_->stats.asyncComputePasses;
            if (passes[i].rayTracing)
                ++impl_->stats.rayTracingPasses;
        }
        detail::CompiledGraphStep graphicsStep;
        graphicsStep.kind = detail::CompiledGraphStep::Kind::Graphics;
        graphicsStep.graphics.frame = std::move(compiled.frame);
        graphicsStep.graphics.logicalScene = logicalScene;
        graphicsStep.graphics.renderScene = renderScene;
        graphicsStep.graphics.target = finalResolved->second;
        steps.push_back(std::move(graphicsStep));
        detail::CommandBufferAccess::AttachCompiledSteps(commands, std::move(steps));
        finalTarget = finalResolved->second;
        reason.clear();
        return true;
    }

    if (offline) {
        offline->frame = std::move(compiled.frame);
        finalTarget = finalResolved->second;
        reason.clear();
        return true;
    }

    detail::FrameCommandStream outputStream;
    detail::ResourceRegistry outputRegistry;
    outputRegistry.CopyAssetsFrom(contextRegistry);
    if (!detail::CompileSceneCommands(compiled.frame, outputStream, outputRegistry, reason))
        return false;
    for (const auto& texture : impl_->textures)
        if (texture.isImported)
            outputRegistry.MarkRenderTextureInitialized(texture.imported);

    detail::CommandBufferAccess::AttachCompiledCommands(commands, std::move(outputStream),
                                                        std::move(outputRegistry), logicalScene,
                                                        renderScene, finalResolved->second);
    finalTarget = finalResolved->second;
    reason.clear();
    return true;
}

GraphicsResult RenderGraph::Execute(GraphicsFence* fence, std::string* reason) {
    std::string local;
    auto runtime = impl_ ? impl_->ResolveRuntime() : nullptr;
    if (!runtime || !runtime->context) {
        local = "graphics_not_initialized";
        if (reason)
            *reason = local;
        return {false, local};
    }
    detail::RuntimeBindGuard runtimeGuard(runtime);
    CommandBuffer commands;
    RenderTextureHandle target;
    if (!Compile(commands, target, local)) {
        if (reason)
            *reason = local;
        return {false, local};
    }
    if (runtime->frameBegun) {
        local = "frame_in_progress";
        if (reason)
            *reason = local;
        return {false, local};
    }
    runtime->stream = {};
    runtime->frameBegun = true;
    const auto scheduled = Graphics::ExecuteCommandBuffer(commands);
    if (!scheduled) {
        runtime->frameBegun = false;
        runtime->stream = {};
        if (reason)
            *reason = scheduled.reason;
        return scheduled;
    }
    GraphicsFence submitted;
    const auto result = Graphics::Submit(&submitted);
    runtime->frameBegun = false;
    runtime->stream = {};
    if (!result) {
        if (reason)
            *reason = result.reason;
        return result;
    }
    if (fence)
        *fence = submitted;
    if (reason)
        reason->clear();
    return {true, {}};
}

struct RenderGraphSequence::Impl {
    explicit Impl(std::uint64_t scene) : sceneNamespace(scene) {}
    std::uint64_t sceneNamespace = 0;
    std::vector<RenderGraph*> graphs;
};

RenderGraphSequence::RenderGraphSequence(std::uint64_t sceneNamespace)
    : impl_(std::make_unique<Impl>(sceneNamespace)) {
}
RenderGraphSequence::~RenderGraphSequence() = default;

bool RenderGraphSequence::Add(RenderGraph& graph, std::string& reason) {
    if (!impl_) {
        reason = "render_graph_sequence_invalid";
        return false;
    }
    impl_->graphs.push_back(&graph);
    reason.clear();
    return true;
}

bool RenderGraphSequence::Execute(GraphicsHost& host, std::uint32_t timeoutMs,
                                  GraphicsFence* finalFence, std::string& reason) {
    if (finalFence)
        *finalFence = {};
    if (!impl_) {
        reason = "render_graph_sequence_invalid";
        return false;
    }
    if (impl_->graphs.empty()) {
        reason = "render_graph_sequence_empty";
        return false;
    }
    std::vector<std::size_t> order(impl_->graphs.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    std::vector<std::vector<std::size_t>> edges(order.size());
    std::vector<std::size_t> indegree(order.size(), 0);
    for (std::size_t producer = 0; producer < order.size(); ++producer) {
        const auto produced = impl_->graphs[producer]->ProducedTextures();
        for (std::size_t consumer = 0; consumer < order.size(); ++consumer) {
            if (producer == consumer)
                continue;
            const auto imported = impl_->graphs[consumer]->ImportedTextures();
            bool depends = false;
            for (const auto target : produced)
                for (const auto input : imported)
                    depends = depends || (target.value != 0 && target.value == input.value);
            if (depends) {
                edges[producer].push_back(consumer);
                ++indegree[consumer];
            }
        }
    }
    std::vector<std::size_t> scheduled;
    std::set<std::size_t> ready;
    for (std::size_t i = 0; i < order.size(); ++i)
        if (!indegree[i])
            ready.insert(i);
    while (!ready.empty()) {
        const auto next = *ready.begin();
        ready.erase(ready.begin());
        scheduled.push_back(next);
        for (const auto consumer : edges[next])
            if (--indegree[consumer] == 0)
                ready.insert(consumer);
    }
    if (scheduled.size() != order.size()) {
        reason = "render_graph_sequence_cycle";
        return false;
    }

    auto bind = host.Bind();
    for (const auto index : scheduled) {
        auto* graph = impl_->graphs[index];
        if (!graph) {
            reason = "render_graph_sequence_null_graph";
            return false;
        }
        if (impl_->sceneNamespace)
            graph->SetSceneNamespace(impl_->sceneNamespace);
        CommandBuffer commands;
        RenderTextureHandle target;
        if (!graph->Compile(commands, target, reason))
            return false;
        GraphicsFence completion;
        if (!host.SubmitCommandBuffer(commands, &completion, reason))
            return false;
        if (!completion.Wait(timeoutMs)) {
            reason = "render_graph_sequence_timeout";
            return false;
        }
        if (finalFence)
            *finalFence = completion;
    }
    reason.clear();
    return true;
}

std::size_t RenderGraphSequence::Size() const {
    return impl_ ? impl_->graphs.size() : 0;
}

void RenderGraphSequence::Clear() {
    if (impl_)
        impl_->graphs.clear();
}

void SceneFrameCommandPass::Setup(RenderGraphPassBuilder& builder) {
    builder.UseSceneFramePass(frame_, scenePass_, finalTarget_);
}

void SceneFramePass::Setup(RenderGraphPassBuilder& builder) {
    builder.UseSceneFrame(frame_, finalTarget_);
}

void SceneFramePass::Execute(RenderGraphContext&) {
    // The compiled SceneFrame stream is merged by RenderGraph::Compile so the
    // graph's final-color and registry lowering stay unified.
}

void ConfigureSceneRTPass::Setup(RenderGraphPassBuilder& builder) {
    builder.UseColorBuffer(targets_.color, 0, LoadOp::Clear, StoreOp::Store, clear_);
    builder.UseDepthBuffer(targets_.depth, LoadOp::Clear, StoreOp::Store);
}

void DrawSceneObjectPass::Setup(RenderGraphPassBuilder& builder) {
    builder.UseColorBuffer(targets_.color, 0, LoadOp::Load, StoreOp::Store);
    builder.UseDepthBuffer(targets_.depth, LoadOp::Load, StoreOp::Store);
}

void DrawSceneObjectPass::Execute(RenderGraphContext& context) {
    if (!draws_)
        return;
    for (const auto& item : draws_->Items()) {
        if (item.opaque != opaque_)
            continue;
        context.Commands().DrawMesh(item.mesh, item.transform, item.material);
    }
}

SceneRenderGraph::SceneRenderGraph(const RenderGraphOptions& options) : RenderGraph(options) {
}

bool SceneRenderGraph::BeginSceneFrame(const SceneFrame& frame, std::string& reason) {
    if (!Begin(reason))
        return false;
    sceneFrame_ = &frame;
    targets_.color = ImportSceneFrame(frame, reason);
    if (!targets_.color) {
        reason = "scene_frame_import_failed";
        return false;
    }
    reason.clear();
    return true;
}

bool SceneRenderGraph::BeginScene(const RenderTextureDesc& color, const RenderTextureDesc& depth,
                                  std::string& reason) {
    if (!Begin(reason))
        return false;
    targets_.color = CreatePersistentTexture(color);
    targets_.depth = CreatePersistentTexture(depth);
    if (!targets_.color || !targets_.depth) {
        reason = "scene_render_target_failed";
        return false;
    }
    reason.clear();
    return true;
}

void SceneRenderGraph::CollectPasses(Color clear) {
    if (sceneFrame_) {
        const auto passCount = detail::SceneFrameAccess::ScenePassCount(*sceneFrame_);
        for (std::size_t i = 0; i < passCount; ++i) {
            auto name = detail::SceneFrameAccess::ScenePassName(*sceneFrame_, i);
            if (name.empty())
                name = "scene_pass_" + std::to_string(i);
            AddPass<SceneFrameCommandPass>(name, *sceneFrame_, i, targets_.color);
        }
        if (!passCount)
            AddPass<SceneFramePass>("SceneFrame", *sceneFrame_, targets_.color);
        SetFinalOutput(targets_.color);
        return;
    }
    AddPass<ConfigureSceneRTPass>("ConfigureSceneRT", targets_, clear);
    AddPass<DrawSceneObjectPass>("SceneOpaque", targets_, draws_, true);
    AddPass<DrawSceneObjectPass>("SceneTransparent", targets_, draws_, false);
    SetFinalOutput(targets_.color);
}
} // namespace mikudancestudio::graphics
