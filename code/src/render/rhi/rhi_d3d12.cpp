#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include "mikudancestudio/rhi_d3d12.hpp"
#include "mikudancestudio/rhi_render_pass.hpp"
#include "rhi_model_constants.hpp"
#include "rhi_model_shaders.hpp"
#include "rhi_shader_d3d.hpp"
#include "rhi_format_d3d.hpp"
#include "rhi_compute_d3d.hpp"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace mikudancestudio::rhi {
namespace {
constexpr unsigned FrameCount = 3, BackbufferCount = 2, InitialDraws = 512, MaxDraws = 8192,
                   MaxResources = 8192;
constexpr UINT64 ConstantBytes = 2 * 1024 * 1024;
constexpr UINT64 MaxConstantBytes = 32 * 1024 * 1024;
D3D12_HEAP_PROPERTIES Heap(D3D12_HEAP_TYPE type) {
    D3D12_HEAP_PROPERTIES p{};
    p.Type = type;
    p.CreationNodeMask = p.VisibleNodeMask = 1;
    return p;
}
D3D12_RESOURCE_DESC Buffer(UINT64 bytes) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = d.DepthOrArraySize = d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return d;
}
D3D12_RESOURCE_DESC Texture(unsigned w, unsigned h, DXGI_FORMAT format, unsigned mips = 1) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = 1;
    d.MipLevels = static_cast<UINT16>(mips);
    d.Format = format;
    d.SampleDesc.Count = 1;
    return d;
}
DXGI_FORMAT Depth(SurfaceDepth d) {
    return d == SurfaceDepth::Depth16 ? DXGI_FORMAT_D16_UNORM : DXGI_FORMAT_D24_UNORM_S8_UINT;
}
D3D12_BLEND Blend(BlendFactor b) {
    static constexpr D3D12_BLEND values[] = {D3D12_BLEND_ZERO,         D3D12_BLEND_ONE,
                                             D3D12_BLEND_SRC_COLOR,    D3D12_BLEND_INV_SRC_COLOR,
                                             D3D12_BLEND_SRC_ALPHA,    D3D12_BLEND_INV_SRC_ALPHA,
                                             D3D12_BLEND_DEST_ALPHA,   D3D12_BLEND_INV_DEST_ALPHA,
                                             D3D12_BLEND_DEST_COLOR,   D3D12_BLEND_INV_DEST_COLOR,
                                             D3D12_BLEND_SRC_ALPHA_SAT};
    return unsigned(b) < std::size(values) ? values[unsigned(b)] : static_cast<D3D12_BLEND>(0);
}
bool AlphaFactor(BlendFactor b) {
    return b != BlendFactor::SourceColor && b != BlendFactor::InvSourceColor &&
           b != BlendFactor::DestinationColor && b != BlendFactor::InvDestinationColor &&
           b != BlendFactor::SourceAlphaSaturate;
}
constexpr UINT64 AlignUp(UINT64 value, UINT64 alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}
// Compute descriptor tables expose slots 0..15 of each namespace, so a portable
// slot maps straight to the descriptor-table index and the shader's register.
constexpr unsigned ComputeTableSize = 16;
constexpr unsigned ComputeCbvBase = 0, ComputeSrvBase = 16, ComputeUavBase = 32;
constexpr unsigned ComputeViewCount = ComputeUavBase + ComputeTableSize;
D3D12_SAMPLER_DESC ComputeSamplerDesc(const SamplerDesc& sampler) {
    D3D12_SAMPLER_DESC d{};
    const auto filter = [](SamplerFilter f) {
        return f == SamplerFilter::Point ? 0u : f == SamplerFilter::Linear ? 1u : 2u;
    };
    const unsigned min = filter(sampler.min), mag = filter(sampler.mag), mip = filter(sampler.mip);
    const unsigned anisotropy = std::max(1u, sampler.maxAnisotropy);
    if (min == 2 || mag == 2 || mip == 2) {
        d.Filter = anisotropy > 1 ? D3D12_FILTER_ANISOTROPIC : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        d.MaxAnisotropy = anisotropy;
    } else {
        d.Filter = D3D12_FILTER(0x10 * min + 0x4 * mag + mip);
        d.MaxAnisotropy = 1;
    }
    const auto address = [](SamplerAddress a) {
        return a == SamplerAddress::Clamp  ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP
               : a == SamplerAddress::Wrap ? D3D12_TEXTURE_ADDRESS_MODE_WRAP
                                           : D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    };
    d.AddressU = address(sampler.u);
    d.AddressV = address(sampler.v);
    d.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    d.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    d.MaxLOD = sampler.mipmaps ? D3D12_FLOAT32_MAX : 0;
    return d;
}
struct Resource {
    std::uint32_t generation = 1;
    bool alive = false, texture = false, srgb = false, uploaded = false;
    // Acceleration-structure storage; no views, only a GPU virtual address.
    bool acceleration = false;
    BufferDesc buffer{};
    TextureDesc image{};
    SnapshotBytes indices;
    ComPtr<ID3D12Resource> native;
    ComPtr<ID3D12Resource> dynamicUpload;
    UINT64 uploadUse = 0;
    // Constant-buffer views must be 256-byte sized; the allocation is padded but
    // the portable size stays in `buffer.size`.
    UINT64 cbvBytes = 0;
    bool uploadQueued = false;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COPY_DEST;
};
struct UploadJob {
    ComPtr<ID3D12Resource> destination, source;
    Handle retainedSource;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints;
    UINT64 offset = 0, bytes = 0;
    D3D12_RESOURCE_STATES before = D3D12_RESOURCE_STATE_COPY_DEST,
                          after = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
};
struct Retirement {
    UINT64 fence = 0;
    ComPtr<IUnknown> object;
};
struct BundleDraw {
    ID3D12PipelineState* pipeline = nullptr;
    D3D12_VERTEX_BUFFER_VIEW vertices{};
    D3D12_INDEX_BUFFER_VIEW indices{};
    D3D12_GPU_VIRTUAL_ADDRESS constants[4]{};
    D3D12_GPU_DESCRIPTOR_HANDLE views{}, samplers{};
    D3D12_PRIMITIVE_TOPOLOGY topology{};
    UINT first = 0, count = 0;
};
struct Bundle {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commands;
};
struct Frame {
    std::vector<Bundle> bundles;
    size_t usedBundles = 0;
    unsigned drawCapacity = InitialDraws;
    UINT64 constantCapacity = ConstantBytes;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commands;
    ComPtr<ID3D12DescriptorHeap> views, samplers;
    ComPtr<ID3D12Resource> constants;
    std::uint8_t* mapped = nullptr;
    UINT64 fence = 0, constantOffset = 0;
    unsigned drawCount = 0, samplerCount = 0;
    std::map<std::string, unsigned> samplerTables;
    std::vector<ComPtr<ID3D12Resource>> uploads;
};
class D3D12Device final : public Device {
public:
    ComPtr<ID3D12Device> native;
    ComPtr<IDXGISwapChain3> chain;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12InfoQueue> debug;
    ComPtr<ID3D12InfoQueue1> debugCallback;
    DWORD debugCookie = 0;
    ComPtr<ID3D12DescriptorHeap> rtvs, dsvs, cpuViews;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12RootSignature> genericRoot, mipRoot;
    ComPtr<ID3D12PipelineState> mipPipeline;
    bool PrepareMipPipeline();
    std::map<std::string, detail::D3DShaderProgram> genericPrograms;
    ShaderPipeline genericPipeline;
    ShaderResourceBindings genericBindings;
    bool genericReady = false, genericBound = false;
    bool parallelPass = false;
    BundleDraw recording{};
    D3D12_VIEWPORT batchViewport{};
    unsigned batchStencil = 0;
    std::vector<BundleDraw> batch;

    // Bundles inherit the parent viewport, scissor, stencil reference and
    // attachments. All remaining bindings are explicit per draw.
    void FlushBundles() {
        if (batch.empty())
            return;
        auto& f = frames[frameIndex];
        auto emit = [&](ID3D12GraphicsCommandList* list, size_t start, size_t end) {
            list->SetGraphicsRootSignature(genericRoot.Get());
            for (size_t i = start; i < end; ++i) {
                const auto& draw = batch[i];
                list->SetPipelineState(draw.pipeline);
                list->IASetPrimitiveTopology(draw.topology);
                for (unsigned j = 0; j < 4; ++j)
                    list->SetGraphicsRootConstantBufferView(j, draw.constants[j]);
                list->SetGraphicsRootDescriptorTable(4, draw.views);
                list->SetGraphicsRootDescriptorTable(5, draw.samplers);
                list->IASetVertexBuffers(0, 1, &draw.vertices);
                if (draw.indices.BufferLocation) {
                    list->IASetIndexBuffer(&draw.indices);
                    list->DrawIndexedInstanced(draw.count, 1, draw.first, 0, 0);
                } else
                    list->DrawInstanced(draw.count, 1, draw.first, 0);
            }
        };
        if (batch.size() < 64) {
            emit(f.commands.Get(), 0, batch.size());
            batch.clear();
            return;
        }
        if (f.bundles.size() < f.usedBundles + 2)
            f.bundles.resize(f.usedBundles + 2);
        auto* bundles = f.bundles.data() + f.usedBundles;
        f.usedBundles += 2;
        auto record = [&](size_t lane) {
            auto& b = bundles[lane];
            constexpr auto type = D3D12_COMMAND_LIST_TYPE_BUNDLE;
            if (!b.allocator &&
                FAILED(native->CreateCommandAllocator(type, IID_PPV_ARGS(&b.allocator))))
                return false;
            if (!b.commands) {
                if (FAILED(native->CreateCommandList(0, type, b.allocator.Get(), nullptr,
                                                     IID_PPV_ARGS(&b.commands))))
                    return false;
            } else if (FAILED(b.allocator->Reset()) ||
                       FAILED(b.commands->Reset(b.allocator.Get(), nullptr)))
                return false;
            ID3D12DescriptorHeap* heaps[] = {f.views.Get(), f.samplers.Get()};
            b.commands->SetDescriptorHeaps(2, heaps);
            emit(b.commands.Get(), lane * batch.size() / 2, (lane + 1) * batch.size() / 2);
            return SUCCEEDED(b.commands->Close());
        };
        auto second = std::async(std::launch::async | std::launch::deferred, record, 1u);
        const bool first = record(0);
        const bool ok = second.get() && first;
        if (ok) {
            f.commands->ExecuteBundle(bundles[0].commands.Get());
            f.commands->ExecuteBundle(bundles[1].commands.Get());
        } else {
            emit(f.commands.Get(), 0, batch.size());
        }
        batch.clear();
    }
    std::string genericError;
    RasterCapabilities RasterFeatures() const override { return {true}; }
    ShaderCapabilities ShaderFeatures() const override {
        auto caps = GraphicsShaderProfile(true, false);
        caps.maxColorAttachments = 4;
        caps.constantAlignment = 256;
        caps.legacyDrawConstantBytes = 4096;
        caps.maxFrameConstantBytes = MaxConstantBytes;
        return caps;
    }
    TextureFormatCapabilities FormatFeatures(TextureFormat f) const override {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT data{detail::DxgiFormat(f)};
        if (!native ||
            FAILED(native->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &data, sizeof(data))))
            return {};
        const bool depth = IsDepthStencil(f);
        unsigned samples = 1;
        for (unsigned count : {2u, 4u, 8u}) {
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS quality{
                detail::DxgiFormat(f), count, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE};
            if ((depth || (data.Support1 & D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RESOLVE)) &&
                SUCCEEDED(native->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,
                                                      &quality, sizeof quality)) &&
                quality.NumQualityLevels)
                samples |= count;
        }
        return {bool(data.Support1 & (depth ? D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL
                                            : D3D12_FORMAT_SUPPORT1_RENDER_TARGET)),
                !depth && bool(data.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE),
                !depth && bool(data.Support1 & D3D12_FORMAT_SUPPORT1_BLENDABLE),
                !depth && bool(data.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D),
                f == TextureFormat::Rgba8 && bool(data.Support1 & D3D12_FORMAT_SUPPORT1_MIP),
                samples};
    }
    const char* ShaderDiagnostic() const override { return genericError.c_str(); }
    bool PrepareShaderPipeline(const ShaderPipeline&) override;
    bool SetShaderPipeline(const ShaderPipeline&) override;
    bool BindShaderResources(const ShaderResourceBindings& values) override {
        genericBound = false;
        if (!Live() || !inFrame || !modelReady || !genericReady)
            return false;
        const auto result = ValidateShaderBindings(genericPipeline, values, [&](Handle h) {
            const auto* r = Find(h);
            const auto* t = passes.Description(h);
            return ShaderTextureInfo{r && r->texture, r && r->uploaded,
                                     r && (t ? passes.CanSample(h) : r->uploaded), r && r->srgb,
                                     t ? t->format : (r ? r->image.format : TextureFormat::Rgba8)};
        });
        genericError = result.reason;
        if (!result)
            return false;
        genericBindings = values;
        genericBound = true;
        return true;
    }
    bool SamplerTable(const D3D12_SAMPLER_DESC* descriptions, unsigned count,
                      D3D12_GPU_DESCRIPTOR_HANDLE& gpu) {
        auto& f = frames[frameIndex];
        const std::string key(reinterpret_cast<const char*>(descriptions),
                              count * sizeof(*descriptions));
        auto found = f.samplerTables.find(key);
        if (found == f.samplerTables.end()) {
            if (f.samplerCount + count > 2048)
                return false;
            const auto offset = f.samplerCount;
            auto cpu = f.samplers->GetCPUDescriptorHandleForHeapStart();
            cpu.ptr += SIZE_T(offset) * samplerStride;
            for (unsigned n = 0; n < count; ++n) {
                native->CreateSampler(&descriptions[n], cpu);
                cpu.ptr += samplerStride;
            }
            f.samplerCount += count;
            found = f.samplerTables.emplace(key, offset).first;
        }
        gpu = f.samplers->GetGPUDescriptorHandleForHeapStart();
        gpu.ptr += UINT64(found->second) * samplerStride;
        return true;
    }
    bool BindGenericDescriptors() {
        if (!genericBound || !BindShaderResources(genericBindings))
            return false;
        auto& f = frames[frameIndex];
        if (f.drawCount >= f.drawCapacity)
            return false;
        const std::array<float, 4> zero{};
        const auto empty = Constants(zero.data(), sizeof(zero));
        if (!empty)
            return false;
        for (unsigned i = 0; i < 4; ++i)
            recording.constants[i] = empty;
        for (const auto& c : genericBindings.constants) {
            const auto address = Constants(c.bytes.data(), c.bytes.size());
            if (!address)
                return false;
            recording.constants[c.slot] = address;
        }
        auto views = f.views->GetCPUDescriptorHandleForHeapStart(),
             samplers = f.samplers->GetCPUDescriptorHandleForHeapStart();
        D3D12_SAMPLER_DESC samplerSet[GraphicsTextureSlots]{};
        const auto offset = f.drawCount * GraphicsTextureSlots;
        views.ptr += SIZE_T(offset) * viewStride;
        samplers.ptr += SIZE_T(offset) * samplerStride;
        for (unsigned i = 0; i < GraphicsTextureSlots; ++i) {
            Handle h;
            for (const auto& t : genericBindings.textures)
                if (t.slot == i)
                    h = t.texture;
            if (h)
                native->CopyDescriptorsSimple(1, views, CpuView(h.index),
                                              D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            else {
                D3D12_SHADER_RESOURCE_VIEW_DESC v{};
                v.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                v.Texture2D.MipLevels = 1;
                native->CreateShaderResourceView(nullptr, &v, views);
            }
            SamplerDesc a;
            a.min = a.mag = a.mip = SamplerFilter::Point;
            for (const auto& s : genericBindings.samplers)
                if (s.slot == i)
                    a = s.sampler;
            D3D12_SAMPLER_DESC s{};
            s.Filter = a.min == SamplerFilter::Anisotropic || a.mag == SamplerFilter::Anisotropic
                           ? D3D12_FILTER_ANISOTROPIC
                           : D3D12_FILTER((a.min == SamplerFilter::Linear ? 16 : 0) |
                                          (a.mag == SamplerFilter::Linear ? 4 : 0) |
                                          (a.mip == SamplerFilter::Linear ? 1 : 0));
            const auto address = [](SamplerAddress mode) {
                return mode == SamplerAddress::Wrap    ? D3D12_TEXTURE_ADDRESS_MODE_WRAP
                       : mode == SamplerAddress::Clamp ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP
                                                       : D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            };
            s.AddressU = address(a.u);
            s.AddressV = address(a.v);
            s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            s.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            s.MaxAnisotropy = a.maxAnisotropy;
            s.MaxLOD = a.mipmaps ? D3D12_FLOAT32_MAX : 0;
            samplerSet[i] = s;
            views.ptr += viewStride;
            samplers.ptr += samplerStride;
        }
        auto gpuViews = f.views->GetGPUDescriptorHandleForHeapStart(),
             gpuSamplers = f.samplers->GetGPUDescriptorHandleForHeapStart();
        gpuViews.ptr += UINT64(offset) * viewStride;
        if (!SamplerTable(samplerSet, GraphicsTextureSlots, gpuSamplers))
            return false;
        if (parallelPass) {
            recording.views = gpuViews;
            recording.samplers = gpuSamplers;
        } else {
            for (unsigned j = 0; j < 4; ++j)
                f.commands->SetGraphicsRootConstantBufferView(j, recording.constants[j]);
            f.commands->SetGraphicsRootDescriptorTable(4, gpuViews);
            f.commands->SetGraphicsRootDescriptorTable(5, gpuSamplers);
        }
        ++f.drawCount;
        return true;
    }
    ComPtr<ID3DBlob> vertex, uvVertex, colorVertex, pixel;
    ComPtr<ID3DBlob> screenVertex, screenPixel, shadowVertex, shadowUvVertex, shadowOutlineVertex,
        shadowPixel;
    ComPtr<ID3DBlob> postVertex, postPixel;
    Handle shadowTexture;
    std::map<std::string, ComPtr<ID3D12PipelineState>> pipelines;
    std::array<Frame, FrameCount> frames;
    std::array<ComPtr<ID3D12Resource>, BackbufferCount> backbuffers;
    ComPtr<ID3D12Resource> offscreen, depth;
    std::vector<Resource> resources;
    RenderPassState passes;
    unsigned RenderWidth() const {
        const auto& p = passes.Current();
        const auto* d =
            passes.Description(PrimaryAttachment(p) ? PrimaryAttachment(p)->texture : Handle{});
        return d ? d->width : targetWidth;
    }
    unsigned RenderHeight() const {
        const auto& p = passes.Current();
        const auto* d =
            passes.Description(PrimaryAttachment(p) ? PrimaryAttachment(p)->texture : Handle{});
        return d ? d->height : targetHeight;
    }
    DXGI_FORMAT ActiveDepthFormat() const {
        if (passes.Active())
            return passes.Current().depthStencil ? DXGI_FORMAT_D24_UNORM_S8_UINT
                                                 : DXGI_FORMAT_UNKNOWN;
        return depth ? depth->GetDesc().Format : DXGI_FORMAT_UNKNOWN;
    }
    std::vector<DXGI_FORMAT> ActiveColorFormats() const {
        if (!passes.Active())
            return {DXGI_FORMAT_R8G8B8A8_UNORM};
        std::vector<DXGI_FORMAT> result;
        for (auto f : passes.ColorFormats())
            result.push_back(detail::DxgiFormat(f));
        return result;
    }
    DXGI_FORMAT ActiveColorFormat() const {
        const auto f = ActiveColorFormats();
        return f.empty() ? DXGI_FORMAT_UNKNOWN : f[0];
    }
    std::vector<unsigned> freeSlots;
    std::vector<UploadJob> pendingUploads;
    std::vector<Retirement> retiring;
    // Compute stage state (plan S2). The synchronous contract uses a dedicated
    // direct-queue allocator/list and waits for its fence; the asynchronous
    // contract owns a real D3D12 compute queue, allocator and fence.
    struct ComputeProgram {
        ComPtr<ID3D12PipelineState> pipeline;
        std::vector<ShaderBinding> bindings;
        std::vector<detail::D3DComputeRegister> registers; // parallel to bindings
    };
    struct ComputeUse {
        char space = 't';
        unsigned index = 0;
        Resource* resource = nullptr;
        bool texture = false;
        bool acceleration = false;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        D3D12_SAMPLER_DESC sampler{};
    };
    std::map<std::uint64_t, ComputeProgram> computePrograms;
    ComPtr<ID3D12RootSignature> computeRoot;
    ComPtr<ID3D12DescriptorHeap> computeViews, computeSamplers;
    ComPtr<ID3D12DescriptorHeap> asyncViews, asyncSamplers;
    ComPtr<ID3D12CommandAllocator> computeAllocator, asyncAllocator;
    ComPtr<ID3D12GraphicsCommandList> computeList, asyncList;
    ComPtr<ID3D12CommandQueue> computeQueue;
    ComPtr<ID3D12Fence> computeFence;
    ComPtr<ID3D12Resource> computeDummy;
    HANDLE computeEvent = nullptr;
    UINT64 computeIssued = 0;
    bool computeReady = false, asyncSupported = false, asyncBusy = false;
    bool rayQuerySupported = false, rayQueryChecked = false;
    // Why ray query is unavailable; kept so a later call can explain it.
    std::string rayQueryReason;
    ComPtr<ID3D12Device5> rayDevice;
    ComputeToken computeWait{};
    SwapchainDesc desc;
    ModelSupport support;
    ModelPipeline pipeline;
    std::array<Handle, 3> textures{};
    std::array<D3D12_SAMPLER_DESC, 4> samplerDescriptions{};
    HANDLE completionEvent = nullptr;
    HRESULT lastError = S_OK;
    UINT64 identity = detail::NextDeviceIdentity(), epoch = 1, issued = 0;
    unsigned frameIndex = FrameCount - 1, activeBackbuffer = 0, lastBackbuffer = 0, targetWidth = 0,
             targetHeight = 0;
    unsigned viewStride = 0, samplerStride = 0, rtvStride = 0;
    bool inFrame = false, pending = false, retired = false, modelReady = false, presentable = false,
         untracked = false, screenReady = false;
    D3D12Stats stats;
    ~D3D12Device() override {
        if (!inFrame && issued)
            WaitCompletion({identity, issued}, 5000);
        if (computeFence && computeIssued && computeEvent) {
            computeFence->SetEventOnCompletion(computeIssued, computeEvent);
            WaitForSingleObject(computeEvent, 5000);
        }
        for (auto& f : frames)
            if (f.mapped && f.constants)
                f.constants->Unmap(0, nullptr);
        if (completionEvent)
            CloseHandle(completionEvent);
        if (computeEvent)
            CloseHandle(computeEvent);
        if (debugCallback && debugCookie)
            debugCallback->UnregisterMessageCallback(debugCookie);
    }
    bool Live() const {
        return !pending && !retired && native && native->GetDeviceRemovedReason() == S_OK;
    }
    Backend BackendType() const override { return Backend::D3D12; }
    Capabilities Features() const override {
        return {true, true, true, true, true, asyncSupported, rayQuerySupported, false};
    }
    RenderTargetLimits TargetLimits() const override {
        return {D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION};
    }
    DeviceStatus Status() const override {
        return {identity, epoch,
                native && native->GetDeviceRemovedReason() != S_OK ? DeviceState::Removed
                : Live()                                           ? DeviceState::Ready
                                                                   : DeviceState::ResetPending};
    }
    ResourceLifecycleCapabilities ResourceLifecycleFeatures() const override {
        return {true, true, true, false, true};
    }
    ModelCapabilities ModelFeatures() const override {
        return {true, true, true, true, true, true, true, false, true, true, bool(chain), MaxDraws};
    }
    unsigned requiredDraws = InitialDraws;
    UINT64 requiredConstants = ConstantBytes;
    bool ReserveFrameResources(std::uint32_t draws, std::uint64_t constantBytes) override {
        if (draws > MaxDraws || constantBytes > MaxConstantBytes || inFrame || !Live())
            return false;
        while (requiredDraws < draws)
            requiredDraws *= 2;
        while (requiredConstants < constantBytes)
            requiredConstants *= 2;
        return true;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE CpuView(unsigned n) const {
        auto h = cpuViews->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(n) * viewStride;
        return h;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE Rtv(unsigned n) const {
        auto h = rtvs->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(n) * rtvStride;
        return h;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE Dsv(unsigned n = 0) const {
        auto h = dsvs->GetCPUDescriptorHandleForHeapStart();
        h.ptr +=
            SIZE_T(n) * native->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        return h;
    }
    Handle CreateRenderTexture(const RenderTextureDesc& d) override {
        if (!Live() || inFrame || !QueryShaderTextureSupport(*this, d))
            return {};
        const bool isDepth = IsDepthStencil(d.format);
        const auto format = detail::DxgiFormat(d.format);
        if (d.mips > 1 && !PrepareMipPipeline())
            return {};
        auto desc = Texture(d.width, d.height, format, d.mips);
        desc.SampleDesc.Count = d.samples;
        desc.Flags = isDepth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL
                             : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = format;
        if (isDepth)
            clear.DepthStencil.Depth = 1;
        Resource r;
        r.texture = true;
        r.uploaded = true;
        r.image = {d.width, d.height, d.format};
        r.state = isDepth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (!Allocate(desc, D3D12_HEAP_TYPE_DEFAULT, r.state, r.native, &clear))
            return {};
        const auto h = Insert(std::move(r));
        if (!h)
            return {};
        if (isDepth)
            native->CreateDepthStencilView(Find(h)->native.Get(), nullptr, Dsv(h.index + 1));
        else
            native->CreateRenderTargetView(Find(h)->native.Get(), nullptr,
                                           Rtv(BackbufferCount + 1 + h.index));
        if (d.access & std::uint32_t(TextureAccess::Sampled))
            MakeView(h, d.mips);
        return passes.Register(h, d) ? h : Handle{};
    }
    bool MarkTargetInitialized(Handle h) override {
        return Live() && !inFrame && passes.Description(h) && passes.MarkInitialized(h);
    }
    bool BeginRenderPass(const RenderPassDesc& p) override {
        if (!Live() || !inFrame || !passes.Begin(p))
            return false;
        parallelPass = p.drawCountHint >= 64;
        auto* list = frames[frameIndex].commands.Get();
        for (auto h : p.sampled) {
            auto& r = *Find(h);
            Barrier(list, r.native.Get(), r.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            r.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE ds{};
        const auto colors = ColorAttachments(p);
        std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> rt;
        for (const auto& a : colors) {
            auto& r = *Find(a.texture);
            Barrier(list, r.native.Get(), r.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            r.state = D3D12_RESOURCE_STATE_RENDER_TARGET;
            rt.push_back(Rtv(BackbufferCount + 1 + a.texture.index));
        }
        if (p.depthStencil)
            ds = Dsv(p.depthStencil->texture.index + 1);
        list->OMSetRenderTargets(UINT(rt.size()), rt.data(), FALSE, p.depthStencil ? &ds : nullptr);
        for (std::size_t i = 0; i < colors.size(); ++i)
            if (colors[i].load == AttachmentLoad::Clear) {
                const auto& c = colors[i].clear;
                const float clear[] = {c.red, c.green, c.blue, c.alpha};
                list->ClearRenderTargetView(rt[i], clear, 0, nullptr);
            }
        if (p.depthStencil && p.depthStencil->load == AttachmentLoad::Clear)
            list->ClearDepthStencilView(
                ds,
                static_cast<D3D12_CLEAR_FLAGS>(D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL),
                p.depthStencil->clearDepth, p.depthStencil->clearStencil, 0, nullptr);
        const D3D12_RECT scissor{0, 0, LONG(RenderWidth()), LONG(RenderHeight())};
        list->RSSetScissorRects(1, &scissor);
        modelReady = screenReady = false;
        textures = {};
        return true;
    }
    bool EndRenderPass() override {
        if (!inFrame || !passes.Active())
            return false;
        FlushBundles();
        parallelPass = false;
        frames[frameIndex].commands->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        auto* list = frames[frameIndex].commands.Get();
        for (const auto& a : ColorAttachments(passes.Current()))
            if (a.resolve) {
                auto& source = *Find(a.texture);
                auto& destination = *Find(a.resolve);
                Barrier(list, source.native.Get(), source.state,
                        D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
                Barrier(list, destination.native.Get(), destination.state,
                        D3D12_RESOURCE_STATE_RESOLVE_DEST);
                source.state = D3D12_RESOURCE_STATE_RESOLVE_SOURCE;
                destination.state = D3D12_RESOURCE_STATE_RESOLVE_DEST;
                list->ResolveSubresource(destination.native.Get(), 0, source.native.Get(), 0,
                                         detail::DxgiFormat(passes.Description(a.texture)->format));
            }
        modelReady = screenReady = false;
        textures = {};
        return passes.End();
    }
    bool GenerateRenderMips(Handle h) override {
        if (!Live() || !inFrame || !passes.CanGenerateMips(h) || !mipPipeline)
            return false;
        const auto& d = *passes.Description(h);
        auto& f = frames[frameIndex];
        if (f.drawCount + d.mips - 1 > f.drawCapacity)
            return false;
        auto& r = *Find(h);
        auto* list = f.commands.Get();
        Barrier(list, r.native.Get(), r.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        r.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        list->SetPipelineState(mipPipeline.Get());
        list->SetGraphicsRootSignature(mipRoot.Get());
        ID3D12DescriptorHeap* heaps[] = {f.views.Get(), f.samplers.Get()};
        list->SetDescriptorHeaps(2, heaps);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const auto target = Rtv(BackbufferCount + 1 + h.index);
        for (unsigned mip = 1; mip < d.mips; ++mip) {
            Barrier(list, r.native.Get(), r.state, D3D12_RESOURCE_STATE_RENDER_TARGET, mip);
            const auto offset = f.drawCount++ * GraphicsTextureSlots;
            auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
            cpu.ptr += SIZE_T(offset) * viewStride;
            auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
            gpu.ptr += UINT64(offset) * viewStride;
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MostDetailedMip = mip - 1;
            srv.Texture2D.MipLevels = 1;
            native->CreateShaderResourceView(r.native.Get(), &srv, cpu);
            D3D12_RENDER_TARGET_VIEW_DESC rtv{};
            rtv.Format = srv.Format;
            rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            rtv.Texture2D.MipSlice = mip;
            native->CreateRenderTargetView(r.native.Get(), &rtv, target);
            list->OMSetRenderTargets(1, &target, FALSE, nullptr);
            const auto w = (std::max)(1u, d.width >> mip), ht = (std::max)(1u, d.height >> mip);
            const D3D12_VIEWPORT viewport{0, 0, FLOAT(w), FLOAT(ht), 0, 1};
            const D3D12_RECT scissor{0, 0, LONG(w), LONG(ht)};
            list->RSSetViewports(1, &viewport);
            list->RSSetScissorRects(1, &scissor);
            list->SetGraphicsRootDescriptorTable(0, gpu);
            list->DrawInstanced(3, 1, 0, 0);
            Barrier(list, r.native.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, r.state, mip);
        }
        list->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        native->CreateRenderTargetView(r.native.Get(), nullptr, target);
        modelReady = screenReady = genericReady = genericBound = false;
        textures = {};
        return passes.GenerateMips(h);
    }
    bool ReadRenderTexture(Handle h, AttachmentReadback& out) override {
        if (!Live() || inFrame || !passes.CanRead(h))
            return false;
        // Read() copies format-sized texels without color conversion. Native
        // D24S8 is planar in DX12 and deliberately not exposed by this path.
        const auto d = *passes.Description(h);
        if (IsDepthStencil(d.format))
            return false;
        RgbaImage bytes;
        auto& r = *Find(h);
        if (!Read(r.native.Get(), r.state, bytes, TexturePixelBytes(d.format)))
            return false;
        out = {d, std::move(bytes.pixels)};
        return true;
    }
    Resource* Find(Handle h) {
        return h && h.device == identity && h.index < resources.size() &&
                       resources[h.index].alive && resources[h.index].generation == h.generation
                   ? &resources[h.index]
                   : nullptr;
    }
    Handle Insert(Resource r) {
        unsigned n;
        if (freeSlots.empty()) {
            if (resources.size() >= MaxResources)
                return {};
            n = static_cast<unsigned>(resources.size());
            resources.push_back(std::move(r));
        } else {
            n = freeSlots.back();
            freeSlots.pop_back();
            r.generation = resources[n].generation;
            resources[n] = std::move(r);
        }
        resources[n].alive = true;
        return {n, resources[n].generation, identity};
    }
    bool Allocate(const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state,
                  ComPtr<ID3D12Resource>& out, const D3D12_CLEAR_VALUE* clear = nullptr) {
        const auto heap = Heap(type);
        lastError = native->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, clear,
                                                    IID_PPV_ARGS(&out));
        if (SUCCEEDED(lastError)) {
            if (d.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
                stats.bufferAllocations += type == D3D12_HEAP_TYPE_DEFAULT;
                stats.uploadBufferAllocations += type == D3D12_HEAP_TYPE_UPLOAD;
            }
            const auto name = std::wstring(type == D3D12_HEAP_TYPE_UPLOAD     ? L"Upload"
                                           : type == D3D12_HEAP_TYPE_READBACK ? L"Readback"
                                                                              : L"Default") +
                              L"_" + std::to_wstring(d.Width) + L"x" + std::to_wstring(d.Height);
            out->SetName(name.c_str());
        }
        return SUCCEEDED(lastError);
    }
    void Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES before,
                 D3D12_RESOURCE_STATES after,
                 UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
        if (before == after)
            return;
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {r, subresource, before, after};
        list->ResourceBarrier(1, &b);
    }
    void Defer(ComPtr<IUnknown> object, UINT64 point) {
        if (object)
            retiring.push_back({point, std::move(object)});
    }
    bool Collect() {
        if (native->GetDeviceRemovedReason() != S_OK) {
            retiring.clear();
            return true;
        }
        if (untracked)
            return false;
        const auto completed = fence->GetCompletedValue();
        if (completed == UINT64_MAX)
            return false;
        retiring.erase(std::remove_if(retiring.begin(), retiring.end(),
                                      [&](const Retirement& r) { return r.fence <= completed; }),
                       retiring.end());
        return true;
    }
    bool WriteUpload(ID3D12Resource* upload, const void* data, UINT64 bytes) {
        void* mapped = nullptr;
        D3D12_RANGE read{0, 0};
        lastError = upload->Map(0, &read, &mapped);
        if (FAILED(lastError))
            return false;
        if (data)
            std::memcpy(mapped, data, static_cast<std::size_t>(bytes));
        upload->Unmap(0, nullptr);
        stats.uploadBytes += data ? bytes : 0;
        return true;
    }
    bool UploadData(ComPtr<ID3D12Resource>& upload, const void* data, UINT64 bytes) {
        return Allocate(Buffer(bytes), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                        upload) &&
               WriteUpload(upload.Get(), data, bytes);
    }
    Handle CreateBuffer(BufferDesc d, const void* initial) override {
        if (!Live() || inFrame || !d.size || d.size > UINT_MAX)
            return {};
        if (d.usage == BufferUsage::Index &&
            (d.indexFormat != IndexFormat::UInt16 && d.indexFormat != IndexFormat::UInt32))
            return {};
        if (d.usage == BufferUsage::Index &&
            d.size % (d.indexFormat == IndexFormat::UInt16 ? 2 : 4))
            return {};
        // Constant buffers are 16-byte aligned and at most 64 KiB; their views
        // are 256-byte sized, so the allocation is padded but the portable size
        // stays exact.
        if (d.usage == BufferUsage::Uniform && (d.size % 16 || d.size > 64u * 1024u))
            return {};
        if (d.usage == BufferUsage::Storage) {
            if (d.stride && (d.stride % 4 || d.size % d.stride))
                return {};
            if (!d.stride && d.size % 4)
                return {};
        }
        Resource r;
        r.buffer = d;
        r.uploaded = initial != nullptr;
        auto description = Buffer(d.size);
        if (d.usage == BufferUsage::Storage) {
            // The element stride lives in the views, not the resource desc.
            description.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        } else if (d.usage == BufferUsage::Uniform) {
            description.Width = AlignUp(d.size, 256);
            r.cbvBytes = description.Width;
        }
        if (!Allocate(description, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST,
                      r.native))
            return {};
        if (initial && d.usage == BufferUsage::Index)
            r.indices.assign(static_cast<const std::uint8_t*>(initial),
                             static_cast<const std::uint8_t*>(initial) + d.size);
        r.indices.Seal();
        UploadJob job;
        job.destination = r.native;
        job.bytes = d.size;
        job.after = d.usage == BufferUsage::Index ? D3D12_RESOURCE_STATE_INDEX_BUFFER
                    : d.usage == BufferUsage::Storage
                        ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS
                        : D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        if (initial && !UploadData(job.source, initial, d.size))
            return {};
        if (initial && d.dynamic) {
            r.dynamicUpload = job.source;
            r.uploadQueued = true;
        }
        r.state = initial ? job.after : D3D12_RESOURCE_STATE_COPY_DEST;
        const auto h = Insert(std::move(r));
        if (!h)
            return {};
        if (initial) {
            if (d.dynamic)
                job.retainedSource = h;
            pendingUploads.push_back(std::move(job));
            ++stats.resourceUploads;
        }
        return h;
    }
    bool Upload(Handle h, std::size_t offset, const void* data, std::size_t bytes) override {
        auto* r = Find(h);
        if (!Live() || inFrame || !r || r->texture || !data || !bytes || offset > r->buffer.size ||
            bytes > r->buffer.size - offset)
            return false;
        // Compute buffers are not dynamic: their updates are recorded and
        // completed immediately so the next dispatch observes them.
        if (!r->buffer.dynamic) {
            if ((r->buffer.usage != BufferUsage::Uniform &&
                 r->buffer.usage != BufferUsage::Storage) ||
                offset || !computeReady)
                return false;
            ComPtr<ID3D12Resource> staging;
            if (!UploadData(staging, data, bytes))
                return false;
            UploadJob job;
            job.destination = r->native;
            job.source = staging;
            job.before = r->state;
            job.offset = 0;
            job.bytes = bytes;
            job.after = r->buffer.usage == BufferUsage::Uniform
                            ? D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER
                            : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            const auto after = job.after;
            r->state = after;
            pendingUploads.push_back(std::move(job));
            r->uploaded = true;
            ++stats.resourceUploads;
            return FlushUploadsNow();
        }
        UploadJob job;
        job.destination = r->native;
        job.before = r->state;
        job.after = r->buffer.usage == BufferUsage::Index
                        ? D3D12_RESOURCE_STATE_INDEX_BUFFER
                        : D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        job.offset = offset;
        job.bytes = bytes;
        // Each reusable DEFAULT buffer retains a matching upload allocation.
        // An unfinished copy or another queued update must keep its source
        // immutable; direct busy/partial callers get a separate upload job.
        const auto completed = fence->GetCompletedValue();
        const bool reusable = !offset && bytes == r->buffer.size && !r->uploadQueued &&
                              completed != UINT64_MAX && r->uploadUse <= completed && !untracked;
        if (reusable) {
            if (r->dynamicUpload) {
                if (!WriteUpload(r->dynamicUpload.Get(), data, bytes))
                    return false;
                ++stats.uploadBufferReuses;
            } else if (!UploadData(r->dynamicUpload, data, bytes))
                return false;
            job.source = r->dynamicUpload;
            job.retainedSource = h;
            r->uploadQueued = true;
        } else if (!UploadData(job.source, data, bytes))
            return false;
        if (r->buffer.usage == BufferUsage::Index) {
            if (r->indices.empty())
                r->indices.resize(r->buffer.size);
            std::memcpy(r->indices.data() + offset, data, bytes);
            r->indices.Seal();
        }
        pendingUploads.push_back(std::move(job));
        r->state = pendingUploads.back().after;
        r->uploaded = true;
        ++stats.resourceUploads;
        return true;
    }
    Handle CreateTexture(TextureDesc d) override {
        // Storage textures are compute outputs: no mips and only the formats
        // D3D12 exposes as UAVs without a typeless detour.
        const bool storageFormat = d.format == TextureFormat::Rgba8 ||
                                   d.format == TextureFormat::Rgba16Float ||
                                   d.format == TextureFormat::R32Float;
        if (!Live() || inFrame || !storageFormat || d.mips != TextureDesc::Mips::SingleLevel ||
            (!d.storage && d.format != TextureFormat::Rgba8) || !d.width || !d.height ||
            d.width > 16384 || d.height > 16384)
            return {};
        Resource r;
        r.texture = true;
        r.image = d;
        auto description = Texture(d.width, d.height, detail::DxgiFormat(d.format));
        if (d.storage) {
            description.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            r.uploaded = true;
            r.state = D3D12_RESOURCE_STATE_COMMON;
        }
        if (!Allocate(description, D3D12_HEAP_TYPE_DEFAULT, r.state, r.native))
            return {};
        const auto h = Insert(std::move(r));
        if (h)
            MakeView(h, 1);
        return h;
    }
    void MakeView(Handle h, unsigned levels) {
        auto* r = Find(h);
        D3D12_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format = r->srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : detail::DxgiFormat(r->image.format);
        v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        v.Texture2D.MipLevels = levels;
        native->CreateShaderResourceView(r->native.Get(), &v, CpuView(h.index));
    }
    bool QueueTexture(Resource& r, const std::vector<RgbaImage>& levels) {
        UploadJob job;
        job.destination = r.native;
        job.before = r.state;
        job.footprints.resize(levels.size());
        std::vector<UINT> rows(levels.size());
        std::vector<UINT64> lengths(levels.size());
        UINT64 total = 0;
        const auto d = r.native->GetDesc();
        native->GetCopyableFootprints(&d, 0, static_cast<UINT>(levels.size()), 0,
                                      job.footprints.data(), rows.data(), lengths.data(), &total);
        if (!Allocate(Buffer(total), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                      job.source))
            return false;
        void* mapped = nullptr;
        D3D12_RANGE read{0, 0};
        lastError = job.source->Map(0, &read, &mapped);
        if (FAILED(lastError))
            return false;
        for (unsigned i = 0; i < levels.size(); ++i)
            for (unsigned y = 0; y < levels[i].height; ++y)
                std::memcpy(static_cast<std::uint8_t*>(mapped) + job.footprints[i].Offset +
                                SIZE_T(y) * job.footprints[i].Footprint.RowPitch,
                            levels[i].pixels.data() + SIZE_T(y) * levels[i].width * 4,
                            SIZE_T(levels[i].width) * 4);
        job.source->Unmap(0, nullptr);
        pendingUploads.push_back(std::move(job));
        r.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        r.uploaded = true;
        ++stats.resourceUploads;
        return true;
    }
    Handle CreateModelTexture(const ModelTextureData& data) override {
        // Explicit mip contents are portable. API-specific automatic filtering
        // has no equivalence contract and is deliberately not accepted here.
        if (!Live() || inFrame || data.generateMips || data.levels.empty() ||
            data.levels.size() > 15)
            return {};
        unsigned w = data.levels[0].width, h = data.levels[0].height;
        if (!w || !h || w > 16384 || h > 16384)
            return {};
        for (unsigned i = 0; i < data.levels.size(); ++i) {
            const auto& l = data.levels[i];
            if (l.width != w || l.height != h || l.pixels.size() != UINT64(w) * h * 4 ||
                (w == 1 && h == 1 && i + 1 < data.levels.size()))
                return {};
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
        }
        const auto& top = data.levels[0];
        Resource r;
        r.texture = true;
        r.srgb = data.srgb;
        r.image = {top.width, top.height};
        if (!Allocate(
                Texture(top.width, top.height,
                        data.srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM,
                        static_cast<unsigned>(data.levels.size())),
                D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, r.native))
            return {};
        const auto handle = Insert(std::move(r));
        if (!handle)
            return {};
        if (!QueueTexture(*Find(handle), data.levels)) {
            Destroy(handle);
            return {};
        }
        MakeView(handle, static_cast<unsigned>(data.levels.size()));
        return handle;
    }
    bool UploadTexture(Handle h, TexturePixels pixels) override {
        auto* r = Find(h);
        if (!Live() || inFrame || !r || !r->texture || r->native->GetDesc().MipLevels != 1 ||
            r->image.format != TextureFormat::Rgba8 || !pixels.data ||
            pixels.rowPitch < SIZE_T(r->image.width) * 4 ||
            pixels.bytes <
                SIZE_T(r->image.height - 1) * pixels.rowPitch + SIZE_T(r->image.width) * 4)
            return false;
        RgbaImage image{r->image.width, r->image.height, {}};
        image.pixels.resize(SIZE_T(image.width) * image.height * 4);
        for (unsigned y = 0; y < image.height; ++y)
            std::memcpy(image.pixels.data() + SIZE_T(y) * image.width * 4,
                        static_cast<const std::uint8_t*>(pixels.data) + SIZE_T(y) * pixels.rowPitch,
                        SIZE_T(image.width) * 4);
        return QueueTexture(*r, {std::move(image)});
    }
    bool Destroy(Handle h) override {
        auto* r = Find(h);
        if (inFrame || !r)
            return false;
        WaitForCompute();
        pendingUploads.erase(std::remove_if(pendingUploads.begin(), pendingUploads.end(),
                                            [&](const UploadJob& job) {
                                                return job.destination.Get() == r->native.Get();
                                            }),
                             pendingUploads.end());
        if (passes.Description(h))
            passes.Erase(h);
        Defer(r->native, issued + (inFrame ? 1 : 0));
        Defer(r->dynamicUpload, r->uploadUse);
        r->dynamicUpload.Reset();
        r->native.Reset();
        r->indices.clear();
        r->alive = false;
        if (++r->generation == 0)
            ++r->generation;
        freeSlots.push_back(h.index);
        Collect();
        return true;
    }
    CompletionState PollCompletion(CompletionToken t) override {
        if (t.device != identity || !t.value || t.value > issued)
            return CompletionState::Invalid;
        const auto value = fence->GetCompletedValue();
        if (value == UINT64_MAX || native->GetDeviceRemovedReason() != S_OK)
            return CompletionState::DeviceLost;
        Collect();
        return value >= t.value ? CompletionState::Complete : CompletionState::Pending;
    }
    bool WaitCompletion(CompletionToken t, std::uint32_t timeout) override {
        const auto state = PollCompletion(t);
        if (state == CompletionState::Complete)
            return true;
        if (state != CompletionState::Pending)
            return false;
        lastError = fence->SetEventOnCompletion(t.value, completionEvent);
        if (FAILED(lastError))
            return false;
        return WaitForSingleObject(completionEvent, timeout) == WAIT_OBJECT_0 &&
               PollCompletion(t) == CompletionState::Complete;
    }
    bool SignalQueue() {
        lastError = queue->Signal(fence.Get(), issued + 1);
        if (FAILED(lastError)) {
            untracked = true;
            return false;
        }
        ++issued;
        untracked = false;
        return true;
    }
    bool WaitIdle() { return SignalQueue() && WaitCompletion({identity, issued}, 5000); }
    CompletionToken SignalCompletion() override {
        return !inFrame && !untracked && issued ? CompletionToken{identity, issued}
                                                : CompletionToken{};
    }
    bool InitializeFrames() {
        for (auto& f : frames) {
            lastError = native->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                       IID_PPV_ARGS(&f.allocator));
            if (FAILED(lastError))
                return false;
            lastError =
                native->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, f.allocator.Get(),
                                          nullptr, IID_PPV_ARGS(&f.commands));
            if (FAILED(lastError))
                return false;
            lastError = f.commands->Close();
            if (FAILED(lastError))
                return false;
            D3D12_DESCRIPTOR_HEAP_DESC d{};
            d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            d.NumDescriptors = f.drawCapacity * GraphicsTextureSlots;
            d.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            lastError = native->CreateDescriptorHeap(&d, IID_PPV_ARGS(&f.views));
            if (FAILED(lastError))
                return false;
            d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
            d.NumDescriptors = 2048;
            lastError = native->CreateDescriptorHeap(&d, IID_PPV_ARGS(&f.samplers));
            if (FAILED(lastError))
                return false;
            if (!Allocate(Buffer(f.constantCapacity), D3D12_HEAP_TYPE_UPLOAD,
                          D3D12_RESOURCE_STATE_GENERIC_READ, f.constants))
                return false;
            D3D12_RANGE read{0, 0};
            lastError = f.constants->Map(0, &read, reinterpret_cast<void**>(&f.mapped));
            if (FAILED(lastError))
                return false;
        }
        return true;
    }
    bool MakeTargets(bool model, unsigned width, unsigned height, SurfaceDepth format) {
        offscreen.Reset();
        depth.Reset();
        for (auto& b : backbuffers)
            b.Reset();
        modelReady = presentable = false;
        for (unsigned i = 0; chain && i < BackbufferCount; ++i) {
            lastError = chain->GetBuffer(i, IID_PPV_ARGS(&backbuffers[i]));
            if (FAILED(lastError))
                return false;
            native->CreateRenderTargetView(backbuffers[i].Get(), nullptr, Rtv(i));
        }
        if (model) {
            auto d = Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM);
            d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE clear{};
            clear.Format = d.Format;
            clear.Color[3] = 1;
            if (!Allocate(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, offscreen,
                          &clear))
                return false;
            native->CreateRenderTargetView(offscreen.Get(), nullptr, Rtv(BackbufferCount));
        }
        if (format != SurfaceDepth::None) {
            auto d = Texture(width, height, Depth(format));
            d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            D3D12_CLEAR_VALUE clear{};
            clear.Format = d.Format;
            clear.DepthStencil.Depth = 1;
            if (!Allocate(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_DEPTH_WRITE, depth,
                          &clear))
                return false;
            native->CreateDepthStencilView(depth.Get(), nullptr, Dsv());
        }
        targetWidth = width;
        targetHeight = height;
        return true;
    }
    bool PrepareForReset() override {
        if (inFrame || retired || pending)
            return false;
        pending = true;
        passes.InvalidateContents();
        presentable = modelReady = false;
        textures = {};
        // Present can enqueue work after the frame fence. Establish a new
        // queue boundary before releasing any DXGI-owned backbuffer.
        WaitForCompute();
        if (!WaitIdle())
            return false;
        for (auto& f : frames)
            f.uploads.clear();
        offscreen.Reset();
        depth.Reset();
        for (auto& b : backbuffers)
            b.Reset();
        return true;
    }
    bool RestoreAfterReset() override {
        if (!pending || retired || (!backbuffers[0] && !offscreen) ||
            native->GetDeviceRemovedReason() != S_OK)
            return false;
        pending = false;
        if (++epoch == 0)
            ++epoch;
        return true;
    }
    bool EnsureModelTarget(const HistoryDesc& d) override {
        if (!ValidHistoryDesc(d) || d.samples != 1 ||
            d.representation != HistoryRepresentation::SingleSample || !d.color || !d.depth ||
            !d.stencil || d.width > 4096 || d.height > 4096 || inFrame || !Live())
            return false;
        if (offscreen && d.width == targetWidth && d.height == targetHeight)
            return true;
        return PrepareForReset() &&
               MakeTargets(true, d.width, d.height, SurfaceDepth::Depth24Stencil8) &&
               RestoreAfterReset();
    }
    bool EnsurePresentationTarget(const HistoryDesc& d) override {
        if (!ValidHistoryDesc(d) || d.samples != 1 ||
            d.representation != HistoryRepresentation::SingleSample || !d.color || !d.depth ||
            !d.stencil || d.width != desc.width || d.height != desc.height ||
            desc.depth != SurfaceDepth::Depth24Stencil8 || !Live() || inFrame)
            return false;
        if (!offscreen && backbuffers[0])
            return true;
        return PrepareForReset() && MakeTargets(false, desc.width, desc.height, desc.depth) &&
               RestoreAfterReset();
    }
    bool BeginFrame(ClearColor color) override {
        if (!Live() || inFrame || (!backbuffers[0] && !offscreen) ||
            (!offscreen && IsIconic(reinterpret_cast<HWND>(desc.window.handle))))
            return false;
        for (float c : {color.red, color.green, color.blue, color.alpha})
            if (!std::isfinite(c) || c < 0 || c > 1)
                return false;
        const auto index = (frameIndex + 1) % FrameCount;
        auto& f = frames[index];
        if (f.fence && !WaitCompletion({identity, f.fence}, 5000))
            return false;
        f.usedBundles = 0;
        batch.clear();
        parallelPass = false;
        if (f.drawCapacity < requiredDraws) {
            D3D12_DESCRIPTOR_HEAP_DESC description{};
            description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            description.NumDescriptors = requiredDraws * GraphicsTextureSlots;
            description.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            ComPtr<ID3D12DescriptorHeap> replacement;
            lastError = native->CreateDescriptorHeap(&description, IID_PPV_ARGS(&replacement));
            if (FAILED(lastError))
                return false;
            f.views = std::move(replacement);
            f.drawCapacity = requiredDraws;
        }
        if (f.constantCapacity < requiredConstants) {
            ComPtr<ID3D12Resource> replacement;
            if (!Allocate(Buffer(requiredConstants), D3D12_HEAP_TYPE_UPLOAD,
                          D3D12_RESOURCE_STATE_GENERIC_READ, replacement))
                return false;
            void* mapped = nullptr;
            D3D12_RANGE read{0, 0};
            lastError = replacement->Map(0, &read, &mapped);
            if (FAILED(lastError))
                return false;
            f.constants->Unmap(0, nullptr);
            f.constants = std::move(replacement);
            f.mapped = static_cast<std::uint8_t*>(mapped);
            f.constantCapacity = requiredConstants;
        }
        f.uploads.clear();
        f.constantOffset = 0;
        f.drawCount = f.samplerCount = 0;
        f.samplerTables.clear();
        lastError = f.allocator->Reset();
        if (SUCCEEDED(lastError))
            lastError = f.commands->Reset(f.allocator.Get(), nullptr);
        if (FAILED(lastError))
            return false;
        frameIndex = index;
        auto* list = f.commands.Get();
        for (auto& job : pendingUploads) {
            Barrier(list, job.destination.Get(), job.before, D3D12_RESOURCE_STATE_COPY_DEST);
            if (job.footprints.empty())
                list->CopyBufferRegion(job.destination.Get(), job.offset, job.source.Get(), 0,
                                       job.bytes);
            else
                for (unsigned i = 0; i < job.footprints.size(); ++i) {
                    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
                    dst.pResource = job.destination.Get();
                    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    dst.SubresourceIndex = i;
                    src.pResource = job.source.Get();
                    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    src.PlacedFootprint = job.footprints[i];
                    list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
                }
            Barrier(list, job.destination.Get(), D3D12_RESOURCE_STATE_COPY_DEST, job.after);
            if (auto* r = Find(job.retainedSource)) {
                r->uploadQueued = false;
                r->uploadUse = issued + 1;
            }
            f.uploads.push_back(std::move(job.source));
            f.uploads.push_back(std::move(job.destination));
        }
        pendingUploads.clear();
        activeBackbuffer = chain ? chain->GetCurrentBackBufferIndex() : 0;
        if (!offscreen)
            Barrier(list, backbuffers[activeBackbuffer].Get(), D3D12_RESOURCE_STATE_PRESENT,
                    D3D12_RESOURCE_STATE_RENDER_TARGET);
        auto rtv = Rtv(offscreen ? BackbufferCount : activeBackbuffer);
        auto dsv = Dsv();
        list->OMSetRenderTargets(1, &rtv, FALSE, depth ? &dsv : nullptr);
        const float clear[] = {color.red, color.green, color.blue, color.alpha};
        list->ClearRenderTargetView(rtv, clear, 0, nullptr);
        if (depth)
            list->ClearDepthStencilView(
                dsv,
                static_cast<D3D12_CLEAR_FLAGS>(
                    D3D12_CLEAR_FLAG_DEPTH |
                    (depth->GetDesc().Format == DXGI_FORMAT_D24_UNORM_S8_UINT
                         ? D3D12_CLEAR_FLAG_STENCIL
                         : 0)),
                1, 0, 0, nullptr);
        ID3D12DescriptorHeap* heaps[] = {f.views.Get(), f.samplers.Get()};
        list->SetDescriptorHeaps(2, heaps);
        list->SetGraphicsRootSignature(root.Get());
        const D3D12_RECT rect{0, 0, static_cast<LONG>(targetWidth),
                              static_cast<LONG>(targetHeight)};
        list->RSSetScissorRects(1, &rect);
        inFrame = true;
        presentable = modelReady = screenReady = false;
        textures = {};
        return true;
    }
    bool CopyToFrameOutput(Handle h) override {
        auto* r = Find(h);
        const auto* t = passes.Description(h);
        if (!Live() || !inFrame || !r || !t || t->format != TextureFormat::Rgba8 ||
            t->width != targetWidth || t->height != targetHeight || !passes.CanRead(h))
            return false;
        auto* output = offscreen ? offscreen.Get() : backbuffers[activeBackbuffer].Get();
        if (!output)
            return false;
        auto* cmd = frames[frameIndex].commands.Get();
        Barrier(cmd, r->native.Get(), r->state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Barrier(cmd, output, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
        cmd->CopyResource(output, r->native.Get());
        Barrier(cmd, r->native.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, r->state);
        Barrier(cmd, output, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
        modelReady = false;
        return true;
    }
    bool EndFrame() override {
        if (!inFrame || passes.Active())
            return false;
        auto& f = frames[frameIndex];
        if (!offscreen)
            Barrier(f.commands.Get(), backbuffers[activeBackbuffer].Get(),
                    D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        lastError = f.commands->Close();
        inFrame = modelReady = false;
        if (FAILED(lastError)) {
            pending = true;
            return false;
        }
        ID3D12CommandList* lists[] = {f.commands.Get()};
        if (!ApplyComputeWait(queue.Get())) {
            pending = true;
            return false;
        }
        queue->ExecuteCommandLists(1, lists);
        if (!SignalQueue()) {
            pending = true;
            return false;
        }
        f.fence = issued;
        lastBackbuffer = activeBackbuffer;
        presentable = true;
        ++stats.submissions;
        return native->GetDeviceRemovedReason() == S_OK;
    }
    bool Present() override {
        if (!Live() || offscreen || inFrame || !presentable ||
            IsIconic(reinterpret_cast<HWND>(desc.window.handle)))
            return false;
        lastError = chain->Present(desc.present == PresentMode::VSync ? 1 : 0, 0);
        presentable = false;
        if (SUCCEEDED(lastError))
            SignalQueue();
        if (FAILED(lastError))
            pending = true;
        return SUCCEEDED(lastError);
    }
    bool SetFixedPipeline(FixedPipelineState) override;
    bool CopySharedRgba(const SharedRgbaBuffer& source, Handle destination) override {
        auto* d = Find(destination);
        const auto* target = passes.Description(destination);
        if (!Live() || !inFrame || passes.Active() || !d || !d->native || !target ||
            source.backend != Backend::D3D12 || !source.native ||
            target->format != TextureFormat::Rgba8 || target->samples != 1 ||
            target->width != source.width || target->height != source.height)
            return false;
        ComPtr<ID3D12Resource> buffer;
        if (FAILED(native->OpenSharedHandle(source.native.get(), IID_PPV_ARGS(&buffer))))
            return false;
        const UINT pitch = (source.width * 4 + 255) & ~255u;
        const auto desc = buffer->GetDesc();
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
            desc.Width < UINT64(pitch) * source.height)
            return false;
        auto& frame = frames[frameIndex];
        auto* cmd = frame.commands.Get();
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = buffer.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, source.width, source.height, 1,
                                         pitch};
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = d->native.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        frame.uploads.push_back(std::move(buffer));
        Barrier(cmd, d->native.Get(), d->state, D3D12_RESOURCE_STATE_COPY_DEST);
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        Barrier(cmd, d->native.Get(), D3D12_RESOURCE_STATE_COPY_DEST, d->state);
        return passes.MarkInitialized(destination);
    }
    bool CopyTexture(Handle source, Handle destination) override {
        auto* s = Find(source);
        auto* d = Find(destination);
        const auto* target = passes.Description(destination);
        if (!Live() || !inFrame || passes.Active() || !s || !d || !s->texture || !d->texture ||
            !s->uploaded || !s->native || !d->native || !target || passes.Description(source) ||
            s == d)
            return false;
        const auto sd = s->native->GetDesc();
        const auto dd = d->native->GetDesc();
        if (sd.Width != dd.Width || sd.Height != dd.Height || sd.Format != dd.Format ||
            sd.SampleDesc.Count != 1 || dd.SampleDesc.Count != 1 || sd.DepthOrArraySize != 1 ||
            dd.DepthOrArraySize != 1)
            return false;
        auto* cmd = frames[frameIndex].commands.Get();
        if (!cmd)
            return false;
        const auto sourceState = s->state;
        const auto destinationState = d->state;
        Barrier(cmd, s->native.Get(), sourceState, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Barrier(cmd, d->native.Get(), destinationState, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = s->native.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = d->native.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = 0;
        const D3D12_BOX box{0, 0, 0, sd.Width, sd.Height, 1};
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        Barrier(cmd, d->native.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_RENDER_TARGET);
        Barrier(cmd, s->native.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, sourceState);
        s->state = sourceState;
        d->state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        return passes.MarkInitialized(destination);
    }
    bool BindTexture(std::uint32_t slot, Handle h) override {
        if (genericReady)
            return false;
        auto* r = Find(h);
        if (!inFrame || !modelReady || slot >= 3 || (screenReady && slot) || !r || !r->texture ||
            (passes.Description(h) ? !passes.CanSample(h) : !r->uploaded) ||
            r->srgb != pipeline.shader.srgbSample[slot])
            return false;
        textures[slot] = h;
        return true;
    }
    D3D12_GPU_VIRTUAL_ADDRESS Constants(const void* data, UINT64 bytes) {
        auto& f = frames[frameIndex];
        const auto allocated = (bytes + 255) & ~UINT64(255);
        if (f.constantOffset + allocated > f.constantCapacity)
            return 0;
        std::memcpy(f.mapped + f.constantOffset, data, static_cast<std::size_t>(bytes));
        const auto address = f.constants->GetGPUVirtualAddress() + f.constantOffset;
        f.constantOffset += allocated;
        return address;
    }
    bool MakeShaders() {
        const bool measured = support.selected == ModelCompatibility::Dx9Measured;
        const std::string source =
            measured ? std::string(modelDx9CompatibilitySource) + modelVertexSource
                     : std::string(modelVertexSource);
        ComPtr<ID3DBlob> errors;
        const D3D_SHADER_MACRO vs[] = {
            {"MDS_MODEL_DX9_COMPATIBILITY", measured ? "1" : "0"},
            {"MDS_MODEL_TEXTURE_FMA_DIAGNOSTIC", support.diagnosticTextureFma ? "1" : "0"},
            {"MDS_MODEL_SPECULAR_FMA_DIAGNOSTIC", support.diagnosticSpecularFma ? "1" : "0"},
            {nullptr, nullptr}};
        const D3D_SHADER_MACRO uvs[] = {
            {"MDS_MODEL_EXTRA_UV", "1"},
            {"MDS_MODEL_DX9_COMPATIBILITY", measured ? "1" : "0"},
            {"MDS_MODEL_TEXTURE_FMA_DIAGNOSTIC", support.diagnosticTextureFma ? "1" : "0"},
            {"MDS_MODEL_SPECULAR_FMA_DIAGNOSTIC", support.diagnosticSpecularFma ? "1" : "0"},
            {nullptr, nullptr}};
        const D3D_SHADER_MACRO cvs[] = {
            {"MDS_MODEL_VERTEX_COLOR", "1"},
            {"MDS_MODEL_DX9_COMPATIBILITY", measured ? "1" : "0"},
            {"MDS_MODEL_TEXTURE_FMA_DIAGNOSTIC", support.diagnosticTextureFma ? "1" : "0"},
            {"MDS_MODEL_SPECULAR_FMA_DIAGNOSTIC", support.diagnosticSpecularFma ? "1" : "0"},
            {nullptr, nullptr}};
        const D3D_SHADER_MACRO ps[] = {
            {"MDS_MODEL_SPECULAR", "1"},
            {"MDS_MODEL_DX9_COMPATIBILITY", measured ? "1" : "0"},
            {"MDS_MODEL_ALPHA12_DIAGNOSTIC", support.diagnosticAlpha12 ? "1" : "0"},
            {nullptr, nullptr}};
        lastError = D3DCompile(source.data(), source.size(), nullptr, vs, nullptr, "main", "vs_5_0",
                               D3DCOMPILE_IEEE_STRICTNESS, 0, &vertex, &errors);
        if (SUCCEEDED(lastError))
            lastError = D3DCompile(source.data(), source.size(), nullptr, uvs, nullptr, "main",
                                   "vs_5_0", D3DCOMPILE_IEEE_STRICTNESS, 0, &uvVertex, &errors);
        if (SUCCEEDED(lastError))
            lastError = D3DCompile(source.data(), source.size(), nullptr, cvs, nullptr, "main",
                                   "vs_5_0", D3DCOMPILE_IEEE_STRICTNESS, 0, &colorVertex, &errors);
        if (SUCCEEDED(lastError))
            lastError =
                D3DCompile(modelPixelSource, std::strlen(modelPixelSource), nullptr, ps, nullptr,
                           "main", "ps_5_0", D3DCOMPILE_IEEE_STRICTNESS, 0, &pixel, &errors);
        if (SUCCEEDED(lastError))
            lastError = D3DCompile(fixedScreenSource, std::strlen(fixedScreenSource), nullptr,
                                   nullptr, nullptr, "vs", "vs_4_0", 0, 0, &screenVertex, &errors);
        if (SUCCEEDED(lastError))
            lastError = D3DCompile(fixedScreenSource, std::strlen(fixedScreenSource), nullptr,
                                   nullptr, nullptr, "ps", "ps_4_0", 0, 0, &screenPixel, &errors);
        if (SUCCEEDED(lastError))
            lastError = D3DCompile(builtinShadowSource, std::strlen(builtinShadowSource), nullptr,
                                   nullptr, nullptr, "shadow_vs", "vs_5_0",
                                   D3DCOMPILE_IEEE_STRICTNESS, 0, &shadowVertex, &errors);
        if (SUCCEEDED(lastError))
            lastError = D3DCompile(builtinShadowSource, std::strlen(builtinShadowSource), nullptr,
                                   nullptr, nullptr, "shadow_uv_vs", "vs_5_0",
                                   D3DCOMPILE_IEEE_STRICTNESS, 0, &shadowUvVertex, &errors);
        if (SUCCEEDED(lastError))
            lastError = D3DCompile(builtinShadowSource, std::strlen(builtinShadowSource), nullptr,
                                   nullptr, nullptr, "shadow_outline_vs", "vs_5_0",
                                   D3DCOMPILE_IEEE_STRICTNESS, 0, &shadowOutlineVertex, &errors);
        if (SUCCEEDED(lastError))
            lastError = D3DCompile(builtinShadowSource, std::strlen(builtinShadowSource), nullptr,
                                   nullptr, nullptr, "shadow_ps", "ps_5_0",
                                   D3DCOMPILE_IEEE_STRICTNESS, 0, &shadowPixel, &errors);
        if (SUCCEEDED(lastError))
            lastError = D3DCompile(postProcessSource, std::strlen(postProcessSource), nullptr,
                                   nullptr, nullptr, "post_vs", "vs_5_0",
                                   D3DCOMPILE_IEEE_STRICTNESS, 0, &postVertex, &errors);
        if (SUCCEEDED(lastError))
            lastError = D3DCompile(postProcessSource, std::strlen(postProcessSource), nullptr,
                                   nullptr, nullptr, "post_ps", "ps_5_0",
                                   D3DCOMPILE_IEEE_STRICTNESS, 0, &postPixel, &errors);
        if (FAILED(lastError)) {
            if (errors)
                std::fprintf(stderr, "builtin shader: %s\n",
                             static_cast<const char*>(errors->GetBufferPointer()));
            return false;
        }
        D3D12_DESCRIPTOR_RANGE ranges[2]{};
        ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 4, 0, 0, 0};
        ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 4, 0, 0, 0};
        D3D12_ROOT_PARAMETER parameters[6]{};
        for (unsigned i = 0; i < 3; ++i) {
            parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            parameters[i].Descriptor.ShaderRegister = i == 2 ? 1 : 0;
            parameters[i].ShaderVisibility =
                i == 1 ? D3D12_SHADER_VISIBILITY_PIXEL : D3D12_SHADER_VISIBILITY_VERTEX;
        }
        for (unsigned i = 0; i < 2; ++i) {
            parameters[i + 3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[i + 3].DescriptorTable = {1, &ranges[i]};
            parameters[i + 3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }
        parameters[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[5].Descriptor.ShaderRegister = 2;
        parameters[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters = 6;
        signature.pParameters = parameters;
        signature.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ComPtr<ID3DBlob> blob;
        lastError =
            D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
        if (SUCCEEDED(lastError))
            lastError = native->CreateRootSignature(0, blob->GetBufferPointer(),
                                                    blob->GetBufferSize(), IID_PPV_ARGS(&root));
        return SUCCEEDED(lastError);
    }
    bool BindShadowTexture(Handle h) override {
        const auto* d = passes.Description(h);
        if (!Live() || !inFrame || !modelReady ||
            pipeline.shadow.mode != BuiltinShadowMode::Material || !passes.CanSample(h) || !d ||
            d->format != TextureFormat::R32Float || !Find(h))
            return false;
        shadowTexture = h;
        return true;
    }
    bool SetModelPipeline(const ModelPipeline& p) override;
    bool UsePipeline(const ModelPipeline&, VertexLayout, ID3DBlob*, ID3DBlob*,
                     const ShaderProgram* = nullptr);
    bool BindDrawDescriptors() {
        if (genericReady)
            return BindGenericDescriptors();
        auto& f = frames[frameIndex];
        if (f.drawCount >= f.drawCapacity)
            return false;
        const unsigned offset = f.drawCount * GraphicsTextureSlots;
        auto views = f.views->GetCPUDescriptorHandleForHeapStart(),
             samplers = f.samplers->GetCPUDescriptorHandleForHeapStart();
        views.ptr += SIZE_T(offset) * viewStride;
        samplers.ptr += SIZE_T(offset) * samplerStride;
        for (unsigned i = 0; i < 4; ++i) {
            const bool shadow = i == 3;
            if (shadow ? pipeline.shadow.mode != BuiltinShadowMode::Material
                       : pipeline.shader.layout.stages[i].role == MaterialTextureRole::None) {
                D3D12_SHADER_RESOURCE_VIEW_DESC d{};
                d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                d.Texture2D.MipLevels = 1;
                native->CreateShaderResourceView(nullptr, &d, views);
            } else {
                const auto h = shadow ? shadowTexture : textures[i];
                auto* r = Find(h);
                if (!r || !r->uploaded || !r->texture ||
                    (shadow ? !passes.CanSample(h) : r->srgb != pipeline.shader.srgbSample[i]))
                    return false;
                native->CopyDescriptorsSimple(1, views, CpuView(h.index),
                                              D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }

            views.ptr += viewStride;
            samplers.ptr += samplerStride;
        }
        auto gpuViews = f.views->GetGPUDescriptorHandleForHeapStart(),
             gpuSamplers = f.samplers->GetGPUDescriptorHandleForHeapStart();
        gpuViews.ptr += UINT64(offset) * viewStride;
        if (!SamplerTable(samplerDescriptions.data(), 4, gpuSamplers))
            return false;
        f.commands->SetGraphicsRootDescriptorTable(3, gpuViews);
        f.commands->SetGraphicsRootDescriptorTable(4, gpuSamplers);
        ++f.drawCount;
        return true;
    }
    bool Draw(NonIndexedDraw d) override {
        auto* v = Find(d.vertices);
        const auto stride = screenReady ? 28u : ModelVertexStride(pipeline.vertexLayout),
                   arity = ModelPrimitiveArity(pipeline.topology);
        if (!Live() || !inFrame || !modelReady || !IsCurrentSubmission(Status(), d.submission) ||
            !v || v->texture || !v->uploaded || v->buffer.usage != BufferUsage::Vertex ||
            (d.layout && *d.layout != (screenReady ? VertexLayout::ScreenPositionColorUv
                                                   : pipeline.vertexLayout)) ||
            !stride || !arity || !d.vertexCount || d.vertexCount % arity ||
            d.firstVertex > v->buffer.size / stride ||
            d.vertexCount > v->buffer.size / stride - d.firstVertex)
            return false;
        if (!BindDrawDescriptors())
            return false;
        D3D12_VERTEX_BUFFER_VIEW vb{v->native->GetGPUVirtualAddress(),
                                    static_cast<UINT>(v->buffer.size), stride};
        if (parallelPass && genericReady) {
            recording.vertices = vb;
            recording.indices = {};
            recording.first = d.firstVertex;
            recording.count = d.vertexCount;
            batch.push_back(recording);
            return true;
        }
        auto* list = frames[frameIndex].commands.Get();
        list->IASetVertexBuffers(0, 1, &vb);
        list->DrawInstanced(d.vertexCount, 1, d.firstVertex, 0);
        return true;
    }
    bool DrawIndexed(IndexedDraw d) override {
        auto* v = Find(d.vertices);
        auto* i = Find(d.indices);
        const auto stride = ModelVertexStride(d.layout),
                   arity = ModelPrimitiveArity(pipeline.topology);
        if (!Live() || !inFrame || !modelReady || screenReady ||
            !IsCurrentSubmission(Status(), d.submission) || !v || !i || v->texture || i->texture ||
            !v->uploaded || !i->uploaded || v->buffer.usage != BufferUsage::Vertex ||
            i->buffer.usage != BufferUsage::Index || d.layout != pipeline.vertexLayout || !stride ||
            !arity || !d.indexCount || d.indexCount % arity || !d.vertexCount ||
            d.vertexCount > v->buffer.size / stride)
            return false;
        const auto step = i->buffer.indexFormat == IndexFormat::UInt16 ? 2u : 4u;
        if (d.firstIndex > i->indices.size() / step ||
            d.indexCount > i->indices.size() / step - d.firstIndex)
            return false;
        if (!i->indices.IndicesFit(d.firstIndex, d.indexCount, step, d.vertexCount))
            return false;
        if (!BindDrawDescriptors())
            return false;
        D3D12_VERTEX_BUFFER_VIEW vb{v->native->GetGPUVirtualAddress(),
                                    static_cast<UINT>(v->buffer.size), stride};
        D3D12_INDEX_BUFFER_VIEW ib{i->native->GetGPUVirtualAddress(),
                                   static_cast<UINT>(i->buffer.size),
                                   step == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT};
        if (parallelPass && genericReady) {
            recording.vertices = vb;
            recording.indices = ib;
            recording.first = d.firstIndex;
            recording.count = d.indexCount;
            batch.push_back(recording);
            return true;
        }
        auto* list = frames[frameIndex].commands.Get();
        list->IASetVertexBuffers(0, 1, &vb);
        list->IASetIndexBuffer(&ib);
        list->DrawIndexedInstanced(d.indexCount, 1, d.firstIndex, 0, 0);
        return true;
    }
    bool Read(ID3D12Resource* image, D3D12_RESOURCE_STATES state, RgbaImage& out,
              unsigned pixelBytes = 4) {
        out = {};
        if (!Live() || inFrame || !image)
            return false;
        const auto d = image->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows = 0;
        UINT64 rowBytes = 0, total = 0;
        native->GetCopyableFootprints(&d, 0, 1, 0, &footprint, &rows, &rowBytes, &total);
        ComPtr<ID3D12Resource> cpu;
        if (!Allocate(Buffer(total), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, cpu))
            return false;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        lastError = native->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                   IID_PPV_ARGS(&allocator));
        if (SUCCEEDED(lastError))
            lastError = native->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                  allocator.Get(), nullptr, IID_PPV_ARGS(&list));
        if (FAILED(lastError))
            return false;
        Barrier(list.Get(), image, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION source{}, target{};
        source.pResource = image;
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        target.pResource = cpu.Get();
        target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        target.PlacedFootprint = footprint;
        list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
        Barrier(list.Get(), image, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
        lastError = list->Close();
        if (FAILED(lastError))
            return false;
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        if (!SignalQueue()) {
            pending = true;
            Defer(cpu, issued + 1);
            Defer(allocator, issued + 1);
            Defer(list, issued + 1);
            return false;
        }
        if (!WaitCompletion({identity, issued}, 5000)) {
            Defer(cpu, issued);
            Defer(allocator, issued);
            Defer(list, issued);
            return false;
        }
        void* mapped = nullptr;
        D3D12_RANGE read{0, static_cast<SIZE_T>(total)};
        lastError = cpu->Map(0, &read, &mapped);
        if (FAILED(lastError))
            return false;
        out.width = static_cast<unsigned>(d.Width);
        out.height = d.Height;
        out.pixels.resize(SIZE_T(out.width) * out.height * pixelBytes);
        for (unsigned y = 0; y < out.height; ++y)
            std::memcpy(out.pixels.data() + SIZE_T(y) * out.width * pixelBytes,
                        static_cast<const std::uint8_t*>(mapped) + footprint.Offset +
                            SIZE_T(y) * footprint.Footprint.RowPitch,
                        SIZE_T(out.width) * pixelBytes);
        D3D12_RANGE written{0, 0};
        cpu->Unmap(0, &written);
        return true;
    }
    bool ReadModelTarget(RgbaImage& out) override {
        return Read(offscreen.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, out);
    }
    // ---------------------------------------------------------------------
    // Compute contract (plan S2). Synchronous dispatch runs on a dedicated
    // direct-queue allocator/list and waits for its fence; the asynchronous
    // contract owns a real D3D12 compute queue with a pollable fence. Slot
    // numbers are identical to the descriptor-table indices and to the shader's
    // register indices, so a program's portable layout never has to be guessed.
    // ---------------------------------------------------------------------
    static std::uint64_t ComputeKey(const ComputeProgramDesc& description) {
        std::uint64_t hash = 1469598103934665603ull;
        const auto mix = [&](const void* data, std::size_t size) {
            const auto* bytes = static_cast<const std::uint8_t*>(data);
            for (std::size_t i = 0; i < size; ++i) {
                hash ^= bytes[i];
                hash *= 1099511628211ull;
            }
        };
        mix(description.name.data(), description.name.size());
        mix(description.module.entry.data(), description.module.entry.size());
        for (const auto& binding : description.bindings) {
            const unsigned slot = binding.slot;
            mix(&slot, sizeof slot);
            const auto kind = static_cast<unsigned>(binding.kind);
            mix(&kind, sizeof kind);
            const bool readOnly = binding.readOnly;
            mix(&readOnly, sizeof readOnly);
            mix(binding.name.data(), binding.name.size());
        }
        mix(description.module.hlsl.data(), description.module.hlsl.size());
        mix(description.module.spirv.data(), description.module.spirv.size());
        mix(description.module.dxbc.data(), description.module.dxbc.size());
        return hash;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE ViewCpu(ID3D12DescriptorHeap* heap, unsigned index) const {
        auto h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(index) * viewStride;
        return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE ViewGpu(ID3D12DescriptorHeap* heap, unsigned index) const {
        auto h = heap->GetGPUDescriptorHandleForHeapStart();
        h.ptr += UINT64(index) * viewStride;
        return h;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE SamplerCpu(ID3D12DescriptorHeap* heap, unsigned index) const {
        auto h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(index) * samplerStride;
        return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE SamplerGpu(ID3D12DescriptorHeap* heap, unsigned index) const {
        auto h = heap->GetGPUDescriptorHandleForHeapStart();
        h.ptr += UINT64(index) * samplerStride;
        return h;
    }
    bool InitializeCompute() {
        if (computeReady)
            return true;
        if (!native)
            return false;
        D3D12_DESCRIPTOR_RANGE ranges[4]{
            {D3D12_DESCRIPTOR_RANGE_TYPE_CBV, ComputeTableSize, 0, 0, 0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, ComputeTableSize, 0, 0, 0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, ComputeTableSize, 0, 0, 0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, ComputeTableSize, 0, 0, 0}};
        D3D12_ROOT_PARAMETER parameters[4]{};
        for (unsigned i = 0; i < 4; ++i) {
            parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[i].DescriptorTable.NumDescriptorRanges = 1;
            parameters[i].DescriptorTable.pDescriptorRanges = &ranges[i];
            parameters[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        }
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters = 4;
        signature.pParameters = parameters;
        ComPtr<ID3DBlob> serialized, errors;
        if (FAILED(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1,
                                               &serialized, &errors)) ||
            FAILED(lastError = native->CreateRootSignature(0, serialized->GetBufferPointer(),
                                                           serialized->GetBufferSize(),
                                                           IID_PPV_ARGS(&computeRoot)))) {
            genericError = "compute_root_signature_failed";
            return false;
        }
        const auto makeViews = [&](ComPtr<ID3D12DescriptorHeap>& heap) {
            D3D12_DESCRIPTOR_HEAP_DESC d{};
            d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            d.NumDescriptors = ComputeViewCount;
            d.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            lastError = native->CreateDescriptorHeap(&d, IID_PPV_ARGS(&heap));
            return SUCCEEDED(lastError);
        };
        const auto makeSamplers = [&](ComPtr<ID3D12DescriptorHeap>& heap) {
            D3D12_DESCRIPTOR_HEAP_DESC d{};
            d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
            d.NumDescriptors = ComputeTableSize;
            d.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            lastError = native->CreateDescriptorHeap(&d, IID_PPV_ARGS(&heap));
            return SUCCEEDED(lastError);
        };
        if (!makeViews(computeViews) || !makeSamplers(computeSamplers)) {
            genericError = "compute_descriptors_failed";
            return false;
        }
        if (!Allocate(Buffer(256), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                      computeDummy)) {
            genericError = "compute_dummy_constants_failed";
            return false;
        }
        void* mapped = nullptr;
        const D3D12_RANGE readRange{0, 0};
        if (FAILED(lastError = computeDummy->Map(0, &readRange, &mapped))) {
            genericError = "compute_dummy_constants_failed";
            return false;
        }
        std::memset(mapped, 0, 256);
        const D3D12_RANGE wrote{0, 256};
        computeDummy->Unmap(0, &wrote);
        if (FAILED(lastError = native->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                              IID_PPV_ARGS(&computeAllocator))) ||
            FAILED(lastError = native->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                         computeAllocator.Get(), nullptr,
                                                         IID_PPV_ARGS(&computeList))) ||
            FAILED(lastError = computeList->Close())) {
            genericError = "compute_command_list_failed";
            return false;
        }
        // The asynchronous pair is optional: losing it only clears
        // asyncCompute; synchronous compute stays available.
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
        asyncSupported =
            SUCCEEDED(native->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&computeQueue))) &&
            SUCCEEDED(native->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&computeFence))) &&
            SUCCEEDED(native->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE,
                                                     IID_PPV_ARGS(&asyncAllocator))) &&
            SUCCEEDED(native->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE,
                                                asyncAllocator.Get(), nullptr,
                                                IID_PPV_ARGS(&asyncList))) &&
            makeViews(asyncViews) && makeSamplers(asyncSamplers);
        if (asyncSupported)
            asyncSupported = SUCCEEDED(asyncList->Close());
        if (asyncSupported) {
            computeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            asyncSupported = computeEvent != nullptr;
        }
        if (!asyncSupported) {
            asyncList.Reset();
            asyncAllocator.Reset();
            computeQueue.Reset();
            computeFence.Reset();
            asyncViews.Reset();
            asyncSamplers.Reset();
            if (computeEvent) {
                CloseHandle(computeEvent);
                computeEvent = nullptr;
            }
        }
        // Unused table entries must still be legal descriptors; the shader never
        // reads them because every declared binding was validated by reflection.
        const D3D12_CONSTANT_BUFFER_VIEW_DESC cbv{computeDummy->GetGPUVirtualAddress(), 256};
        D3D12_SHADER_RESOURCE_VIEW_DESC nullSrv{};
        nullSrv.Format = DXGI_FORMAT_R32_UINT;
        nullSrv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        nullSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        nullSrv.Buffer = D3D12_BUFFER_SRV{0, 1, 0, D3D12_BUFFER_SRV_FLAG_NONE};
        D3D12_UNORDERED_ACCESS_VIEW_DESC nullUav{};
        nullUav.Format = DXGI_FORMAT_R32_UINT;
        nullUav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        nullUav.Buffer = D3D12_BUFFER_UAV{0, 1, 0, 0, D3D12_BUFFER_UAV_FLAG_NONE};
        const auto defaultSampler = ComputeSamplerDesc({});
        for (auto* views : {computeViews.Get(), asyncViews.Get()}) {
            if (!views)
                continue;
            for (unsigned i = 0; i < ComputeTableSize; ++i) {
                native->CreateConstantBufferView(&cbv, ViewCpu(views, ComputeCbvBase + i));
                native->CreateShaderResourceView(nullptr, &nullSrv,
                                                 ViewCpu(views, ComputeSrvBase + i));
                native->CreateUnorderedAccessView(nullptr, nullptr, &nullUav,
                                                  ViewCpu(views, ComputeUavBase + i));
            }
        }
        for (auto* samplers : {computeSamplers.Get(), asyncSamplers.Get()}) {
            if (!samplers)
                continue;
            for (unsigned i = 0; i < ComputeTableSize; ++i)
                native->CreateSampler(&defaultSampler, SamplerCpu(samplers, i));
        }
        computeReady = true;
        AccelerationStructureSupport();
        genericError.clear();
        return true;
    }
    // DXR tier 1.1 plus shader model 6.5 are both required for inline ray
    // queries; the capability is reported only when the device really has them.
    bool AccelerationStructureSupport() {
        if (rayQueryChecked) {
            if (!rayQuerySupported && !rayQueryReason.empty())
                genericError = rayQueryReason;
            return rayQuerySupported;
        }
        rayQueryChecked = true;
        ComPtr<ID3D12Device5> device5;
        if (FAILED(native.As(&device5))) {
            rayQueryReason = "ray_query_device5_unavailable";
            return false;
        }
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        if (FAILED(native->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options,
                                               sizeof options)) ||
            options.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) {
            rayQueryReason = "ray_query_tier_below_1_1";
            return false;
        }
        D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_5};
        if (FAILED(native->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof model)) ||
            model.HighestShaderModel < D3D_SHADER_MODEL_6_5) {
            rayQueryReason = "ray_query_shader_model_below_6_5";
            return false;
        }
        rayDevice = device5;
        rayQuerySupported = true;
        return true;
    }
    // Uploads CPU data into a DEFAULT buffer and completes before returning, so
    // acceleration-structure builds never consume half-written vertex data.
    bool UploadNow(ComPtr<ID3D12Resource>& destination, const void* data, UINT64 bytes,
                   D3D12_RESOURCE_STATES after) {
        if (!computeReady || !bytes || !data)
            return false;
        ComPtr<ID3D12Resource> upload;
        if (!UploadData(upload, data, bytes))
            return false;
        auto description = Buffer(bytes);
        description.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (!Allocate(description, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST,
                      destination))
            return false;
        if (FAILED(lastError = computeAllocator->Reset()) ||
            FAILED(lastError = computeList->Reset(computeAllocator.Get(), nullptr)))
            return false;
        auto* list = computeList.Get();
        list->CopyBufferRegion(destination.Get(), 0, upload.Get(), 0, bytes);
        Barrier(list, destination.Get(), D3D12_RESOURCE_STATE_COPY_DEST, after);
        if (FAILED(lastError = list->Close()))
            return false;
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        if (!SignalQueue() || !WaitCompletion({identity, issued}, 60000)) {
            pending = true;
            return false;
        }
        Defer(upload, issued);
        return true;
    }
    bool BuildAcceleration(const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs,
                           ID3D12Resource* scratch, ID3D12Resource* result) {
        if (FAILED(lastError = computeAllocator->Reset()) ||
            FAILED(lastError = computeList->Reset(computeAllocator.Get(), nullptr))) {
            genericError = "acceleration_reset_failed";
            return false;
        }
        ComPtr<ID3D12GraphicsCommandList4> list;
        if (FAILED(lastError = computeList.As(&list))) {
            genericError = "ray_query_not_supported";
            return false;
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC description{};
        description.Inputs = inputs;
        description.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
        description.DestAccelerationStructureData = result->GetGPUVirtualAddress();
        list->BuildRaytracingAccelerationStructure(&description, 0, nullptr);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = result;
        list->ResourceBarrier(1, &barrier);
        if (FAILED(lastError = list->Close())) {
            genericError = "acceleration_build_record_failed";
            return false;
        }
        ID3D12CommandList* lists[] = {computeList.Get()};
        queue->ExecuteCommandLists(1, lists);
        if (!SignalQueue() || !WaitCompletion({identity, issued}, 60000)) {
            pending = true;
            return false;
        }
        return true;
    }
    Handle
    BuildAccelerationResource(const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs,
                              const std::vector<ComPtr<ID3D12Resource>>& keepAlive) {
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
        rayDevice->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
        if (!info.ResultDataMaxSizeInBytes || !info.ScratchDataSizeInBytes) {
            genericError = "acceleration_build_info_failed";
            return {};
        }
        auto scratchDescription = Buffer(AlignUp(info.ScratchDataSizeInBytes, 256));
        scratchDescription.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> scratch;
        if (!Allocate(scratchDescription, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
                      scratch)) {
            genericError = "acceleration_scratch_failed";
            return {};
        }
        auto resultDescription = Buffer(AlignUp(info.ResultDataMaxSizeInBytes, 256));
        resultDescription.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> result;
        if (!Allocate(resultDescription, D3D12_HEAP_TYPE_DEFAULT,
                      D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, result)) {
            genericError = "acceleration_resource_failed";
            return {};
        }
        if (!BuildAcceleration(inputs, scratch.Get(), result.Get()))
            return {};
        Resource resource;
        resource.alive = true;
        resource.acceleration = true;
        resource.uploaded = true;
        resource.native = result;
        resource.state = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
        const auto handle = Insert(std::move(resource));
        Defer(scratch, issued);
        for (const auto& input : keepAlive)
            Defer(input, issued);
        return handle;
    }
    Handle CreateBottomLevelAS(const AccelerationStructureGeometry* geometries,
                               std::size_t count) override {
        if (!Live() || inFrame || !geometries || !count) {
            genericError = "invalid_blas_input";
            return {};
        }
        if (!AccelerationStructureSupport()) {
            genericError = rayQueryReason.empty() ? "ray_query_not_supported" : rayQueryReason;
            return {};
        }
        std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> descriptions(count);
        std::vector<ComPtr<ID3D12Resource>> inputs;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& geometry = geometries[i];
            if (!geometry.positions || !geometry.vertexCount || geometry.vertexStride < 12 ||
                geometry.vertexStride % 4) {
                genericError = "invalid_blas_input";
                return {};
            }
            ComPtr<ID3D12Resource> vertices;
            if (!UploadNow(vertices, geometry.positions,
                           UINT64(geometry.vertexCount) * geometry.vertexStride,
                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                return {};
            inputs.push_back(vertices);
            auto& description = descriptions[i];
            description = {};
            description.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
            description.Flags = geometry.opaque ? D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE
                                                : D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
            description.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
            description.Triangles.VertexCount = geometry.vertexCount;
            description.Triangles.VertexBuffer = D3D12_GPU_VIRTUAL_ADDRESS_AND_STRIDE{
                vertices->GetGPUVirtualAddress(), geometry.vertexStride};
            if (geometry.indices && geometry.indexCount) {
                ComPtr<ID3D12Resource> indices;
                if (!UploadNow(indices, geometry.indices,
                               UINT64(geometry.indexCount) * sizeof(std::uint32_t),
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                    return {};
                inputs.push_back(indices);
                description.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
                description.Triangles.IndexBuffer = indices->GetGPUVirtualAddress();
                description.Triangles.IndexCount = geometry.indexCount;
            }
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS build{};
        build.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        build.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        build.NumDescs = UINT(count);
        build.pGeometryDescs = descriptions.data();
        build.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        return BuildAccelerationResource(build, inputs);
    }
    Handle CreateTopLevelAS(const AccelerationStructureInstance* instances,
                            std::size_t count) override {
        if (!Live() || inFrame || !instances || !count) {
            genericError = "invalid_tlas_input";
            return {};
        }
        if (!AccelerationStructureSupport()) {
            genericError = rayQueryReason.empty() ? "ray_query_not_supported" : rayQueryReason;
            return {};
        }
        std::vector<D3D12_RAYTRACING_INSTANCE_DESC> descriptions(count);
        for (std::size_t i = 0; i < count; ++i) {
            auto* blas = Find(instances[i].blas);
            if (!blas || !blas->acceleration || !blas->native) {
                genericError = "unknown_blas_handle";
                return {};
            }
            auto& description = descriptions[i];
            description = {};
            std::memcpy(description.Transform, instances[i].transform,
                        sizeof description.Transform);
            description.InstanceID = instances[i].customIndex;
            description.InstanceMask = instances[i].mask;
            description.InstanceContributionToHitGroupIndex = 0;
            description.Flags = instances[i].forceOpaque
                                    ? D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_OPAQUE
                                    : D3D12_RAYTRACING_INSTANCE_FLAG_NONE;
            description.AccelerationStructure = blas->native->GetGPUVirtualAddress();
        }
        ComPtr<ID3D12Resource> buffer;
        if (!UploadNow(buffer, descriptions.data(),
                       descriptions.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
            return {};
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS build{};
        build.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        build.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        build.NumDescs = UINT(count);
        build.InstanceDescs = buffer->GetGPUVirtualAddress();
        build.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        return BuildAccelerationResource(build, {buffer});
    }
    bool PrepareComputeProgram(const ComputeProgramDesc& description) override {
        if (!Live() || !computeReady) {
            genericError = "compute_not_supported";
            return false;
        }
        const auto key = ComputeKey(description);
        if (computePrograms.count(key))
            return true;
        ComPtr<ID3DBlob> code;
        std::string error;
        if (!detail::CompileD3DCompute(description, true, code, error)) {
            genericError = error;
            return false;
        }
        detail::D3DComputeLayout layout;
        if (!detail::ResolveD3DComputeBindings(description, code.Get(), layout, error)) {
            genericError = error;
            return false;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC state{};
        state.pRootSignature = computeRoot.Get();
        state.CS = {code->GetBufferPointer(), code->GetBufferSize()};
        ComPtr<ID3D12PipelineState> pipeline;
        if (FAILED(lastError =
                       native->CreateComputePipelineState(&state, IID_PPV_ARGS(&pipeline)))) {
            genericError = "compute_pipeline_failed";
            return false;
        }
        ComputeProgram program;
        program.pipeline = pipeline;
        program.bindings = std::move(layout.bindings);
        program.registers = std::move(layout.registers);
        computePrograms.emplace(key, std::move(program));
        genericError.clear();
        return true;
    }
    bool FlushUploadsNow() {
        if (pendingUploads.empty())
            return true;
        if (!Live() || inFrame || !computeReady)
            return false;
        if (FAILED(lastError = computeAllocator->Reset()) ||
            FAILED(lastError = computeList->Reset(computeAllocator.Get(), nullptr))) {
            genericError = "compute_upload_reset_failed";
            return false;
        }
        auto* list = computeList.Get();
        for (auto& job : pendingUploads) {
            Barrier(list, job.destination.Get(), job.before, D3D12_RESOURCE_STATE_COPY_DEST);
            if (job.footprints.empty())
                list->CopyBufferRegion(job.destination.Get(), job.offset, job.source.Get(), 0,
                                       job.bytes);
            else
                for (unsigned i = 0; i < job.footprints.size(); ++i) {
                    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
                    dst.pResource = job.destination.Get();
                    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    dst.SubresourceIndex = i;
                    src.pResource = job.source.Get();
                    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    src.PlacedFootprint = job.footprints[i];
                    list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
                }
            Barrier(list, job.destination.Get(), D3D12_RESOURCE_STATE_COPY_DEST, job.after);
            if (auto* retained = Find(job.retainedSource)) {
                retained->uploadQueued = false;
                retained->uploadUse = issued + 1;
            }
        }
        if (FAILED(lastError = list->Close())) {
            genericError = "compute_upload_record_failed";
            return false;
        }
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        if (!SignalQueue()) {
            pending = true;
            return false;
        }
        if (!WaitCompletion({identity, issued}, 60000)) {
            genericError = "compute_dispatch_timeout";
            pending = true;
            return false;
        }
        for (auto& job : pendingUploads)
            Defer(job.source, issued);
        pendingUploads.clear();
        return true;
    }
    bool ApplyComputeWait(ID3D12CommandQueue* target) {
        if (!computeWait)
            return true;
        if (!computeFence || computeWait.device != identity || computeWait.value > computeIssued) {
            genericError = "compute_wait_invalid";
            return false;
        }
        if (FAILED(lastError = target->Wait(computeFence.Get(), computeWait.value))) {
            genericError = "compute_wait_failed";
            return false;
        }
        computeWait = {};
        return true;
    }
    bool ResolveCompute(const ComputeProgram& program, const ComputeBinding* bindings,
                        std::size_t bindingCount, const ComputeTextureBinding* textures,
                        std::size_t textureCount,
                        const ComputeStorageTextureBinding* storageTextures,
                        std::size_t storageTextureCount,
                        const ComputeSamplerBinding* samplerBindings, std::size_t samplerCount,
                        const ComputeAccelerationStructureBinding* accelerationStructures,
                        std::size_t accelerationStructureCount, std::vector<ComputeUse>& uses) {
        std::size_t expectedBuffers = 0, expectedTextures = 0, expectedStorageTextures = 0,
                    expectedSamplers = 0, expectedAccelerations = 0;
        for (const auto& binding : program.bindings) {
            if (binding.kind == ShaderBindingKind::Constants ||
                binding.kind == ShaderBindingKind::StorageBuffer)
                ++expectedBuffers;
            else if (binding.kind == ShaderBindingKind::Texture)
                ++expectedTextures;
            else if (binding.kind == ShaderBindingKind::StorageTexture)
                ++expectedStorageTextures;
            else if (binding.kind == ShaderBindingKind::Sampler)
                ++expectedSamplers;
            else if (binding.kind == ShaderBindingKind::AccelerationStructure)
                ++expectedAccelerations;
        }
        if (bindingCount != expectedBuffers || textureCount != expectedTextures ||
            storageTextureCount != expectedStorageTextures || samplerCount != expectedSamplers ||
            accelerationStructureCount != expectedAccelerations || (expectedBuffers && !bindings) ||
            (expectedTextures && !textures) || (expectedStorageTextures && !storageTextures) ||
            (expectedSamplers && !samplerBindings) ||
            (expectedAccelerations && !accelerationStructures)) {
            genericError = "compute_binding_count_mismatch";
            return false;
        }
        const auto findBuffer = [&](unsigned slot) -> const ComputeBinding* {
            for (std::size_t i = 0; i < bindingCount; ++i)
                if (bindings[i].slot == slot)
                    return &bindings[i];
            return nullptr;
        };
        const auto findTexture = [&](unsigned slot) -> const ComputeTextureBinding* {
            for (std::size_t i = 0; i < textureCount; ++i)
                if (textures[i].slot == slot)
                    return &textures[i];
            return nullptr;
        };
        const auto findStorageTexture = [&](unsigned slot) -> const ComputeStorageTextureBinding* {
            for (std::size_t i = 0; i < storageTextureCount; ++i)
                if (storageTextures[i].slot == slot)
                    return &storageTextures[i];
            return nullptr;
        };
        const auto findSampler = [&](unsigned slot) -> const ComputeSamplerBinding* {
            for (std::size_t i = 0; i < samplerCount; ++i)
                if (samplerBindings[i].slot == slot)
                    return &samplerBindings[i];
            return nullptr;
        };
        const auto findAcceleration =
            [&](unsigned slot) -> const ComputeAccelerationStructureBinding* {
            for (std::size_t i = 0; i < accelerationStructureCount; ++i)
                if (accelerationStructures[i].slot == slot)
                    return &accelerationStructures[i];
            return nullptr;
        };
        uses.clear();
        for (std::size_t i = 0; i < program.bindings.size(); ++i) {
            const auto& binding = program.bindings[i];
            const auto& reg = program.registers[i];
            ComputeUse use;
            use.space = reg.space;
            use.index = reg.index;
            switch (binding.kind) {
            case ShaderBindingKind::Constants: {
                const auto* value = findBuffer(binding.slot);
                auto* resource = value ? Find(value->buffer) : nullptr;
                if (!resource || !resource->native || resource->texture ||
                    resource->buffer.usage != BufferUsage::Uniform) {
                    genericError = "compute_constant_buffer_required";
                    return false;
                }
                use.resource = resource;
                use.state = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
                break;
            }
            case ShaderBindingKind::StorageBuffer: {
                const auto* value = findBuffer(binding.slot);
                auto* resource = value ? Find(value->buffer) : nullptr;
                if (!resource || !resource->native || resource->texture ||
                    resource->buffer.usage != BufferUsage::Storage) {
                    genericError = "compute_storage_buffer_required";
                    return false;
                }
                if (!resource->buffer.stride) {
                    genericError = "compute_buffer_stride_required";
                    return false;
                }
                use.resource = resource;
                use.state = reg.space == 'u' ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS
                                             : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                break;
            }
            case ShaderBindingKind::Texture: {
                const auto* value = findTexture(binding.slot);
                auto* resource = value ? Find(value->texture) : nullptr;
                const auto* target = value ? passes.Description(value->texture) : nullptr;
                if (!resource || !resource->native || !resource->texture ||
                    (target ? !passes.CanSampleOutsidePass(value->texture)
                            : (!resource->uploaded || IsDepthStencil(resource->image.format)))) {
                    genericError = "compute_sampled_texture_required";
                    return false;
                }
                use.resource = resource;
                use.texture = true;
                use.state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                break;
            }
            case ShaderBindingKind::StorageTexture: {
                const auto* value = findStorageTexture(binding.slot);
                auto* resource = value ? Find(value->texture) : nullptr;
                if (!resource || !resource->native || !resource->texture ||
                    !resource->image.storage) {
                    genericError = "compute_storage_texture_required";
                    return false;
                }
                use.resource = resource;
                use.texture = true;
                use.state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                break;
            }
            case ShaderBindingKind::Sampler: {
                const auto* value = findSampler(binding.slot);
                if (!value) {
                    genericError = "compute_sampler_required";
                    return false;
                }
                use.sampler = ComputeSamplerDesc(value->sampler);
                break;
            }
            case ShaderBindingKind::AccelerationStructure: {
                const auto* value = findAcceleration(binding.slot);
                auto* resource = value ? Find(value->accelerationStructure) : nullptr;
                if (!rayQuerySupported || !resource || !resource->acceleration ||
                    !resource->native) {
                    genericError = "compute_acceleration_structure_required";
                    return false;
                }
                use.resource = resource;
                use.acceleration = true;
                use.state = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
                break;
            }
            default:
                genericError = "invalid_compute_binding";
                return false;
            }
            uses.push_back(use);
        }
        genericError.clear();
        return true;
    }
    bool RecordCompute(ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator,
                       ID3D12DescriptorHeap* views, ID3D12DescriptorHeap* samplers,
                       const ComputeProgram& program, const std::vector<ComputeUse>& uses,
                       std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ) {
        if (FAILED(lastError = allocator->Reset()) ||
            FAILED(lastError = list->Reset(allocator, nullptr))) {
            genericError = "compute_list_reset_failed";
            return false;
        }
        ID3D12DescriptorHeap* heaps[] = {views, samplers};
        list->SetDescriptorHeaps(2, heaps);
        list->SetComputeRootSignature(computeRoot.Get());
        list->SetPipelineState(program.pipeline.Get());
        for (const auto& use : uses) {
            if (use.space == 'b') {
                const auto bytes =
                    static_cast<UINT>(use.resource->cbvBytes ? use.resource->cbvBytes : 256);
                const D3D12_CONSTANT_BUFFER_VIEW_DESC cbv{
                    use.resource->native->GetGPUVirtualAddress(), bytes};
                native->CreateConstantBufferView(&cbv, ViewCpu(views, ComputeCbvBase + use.index));
            } else if (use.space == 's') {
                native->CreateSampler(&use.sampler, SamplerCpu(samplers, use.index));
            } else if (use.space == 'u') {
                D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
                if (use.texture) {
                    uav.Format = detail::DxgiFormat(use.resource->image.format);
                    uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                    uav.Texture2D = D3D12_TEX2D_UAV{0, 0};
                } else {
                    const auto& b = use.resource->buffer;
                    if (b.stride) {
                        uav.Format = DXGI_FORMAT_UNKNOWN;
                        uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                        uav.Buffer = D3D12_BUFFER_UAV{0, UINT(b.size / b.stride), b.stride, 0,
                                                      D3D12_BUFFER_UAV_FLAG_NONE};
                    } else {
                        uav.Format = DXGI_FORMAT_R32_UINT;
                        uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                        uav.Buffer =
                            D3D12_BUFFER_UAV{0, UINT(b.size / 4), 0, 0, D3D12_BUFFER_UAV_FLAG_RAW};
                    }
                }
                native->CreateUnorderedAccessView(use.resource->native.Get(), nullptr, &uav,
                                                  ViewCpu(views, ComputeUavBase + use.index));
            } else {
                D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
                if (use.acceleration) {
                    // Raw GPU virtual address: the descriptor names no resource.
                    srv.Format = DXGI_FORMAT_UNKNOWN;
                    srv.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
                    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    srv.RaytracingAccelerationStructure.Location =
                        use.resource->native->GetGPUVirtualAddress();
                    native->CreateShaderResourceView(nullptr, &srv,
                                                     ViewCpu(views, ComputeSrvBase + use.index));
                    continue;
                }
                if (use.texture) {
                    srv.Format = use.resource->srgb
                                     ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                                     : detail::DxgiFormat(use.resource->image.format);
                    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    srv.Texture2D = D3D12_TEX2D_SRV{0, 1, 0, 0.0f};
                } else {
                    const auto& b = use.resource->buffer;
                    if (b.stride) {
                        srv.Format = DXGI_FORMAT_UNKNOWN;
                        srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                        srv.Buffer = D3D12_BUFFER_SRV{0, UINT(b.size / b.stride), b.stride,
                                                      D3D12_BUFFER_SRV_FLAG_NONE};
                    } else {
                        srv.Format = DXGI_FORMAT_R32_UINT;
                        srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                        srv.Buffer =
                            D3D12_BUFFER_SRV{0, UINT(b.size / 4), 0, D3D12_BUFFER_SRV_FLAG_RAW};
                    }
                }
                native->CreateShaderResourceView(use.resource->native.Get(), &srv,
                                                 ViewCpu(views, ComputeSrvBase + use.index));
            }
        }
        // One transition per resource, and a binding must not ask for both read
        // and write access to the same resource in one dispatch.
        std::vector<std::pair<Resource*, D3D12_RESOURCE_STATES>> transitions;
        for (const auto& use : uses) {
            if (!use.resource)
                continue;
            bool seen = false;
            for (auto& t : transitions)
                if (t.first == use.resource) {
                    if (t.second != use.state) {
                        genericError = "compute_binding_conflict";
                        return false;
                    }
                    seen = true;
                }
            if (!seen)
                transitions.push_back({use.resource, use.state});
        }
        for (auto& t : transitions) {
            Barrier(list, t.first->native.Get(), t.first->state, t.second);
            t.first->state = t.second;
        }
        list->SetComputeRootDescriptorTable(0, ViewGpu(views, ComputeCbvBase));
        list->SetComputeRootDescriptorTable(1, ViewGpu(views, ComputeSrvBase));
        list->SetComputeRootDescriptorTable(2, ViewGpu(views, ComputeUavBase));
        list->SetComputeRootDescriptorTable(3, SamplerGpu(samplers, 0));
        list->Dispatch(groupsX, groupsY, groupsZ);
        D3D12_RESOURCE_BARRIER uav{};
        uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav.UAV.pResource = nullptr;
        list->ResourceBarrier(1, &uav);
        // Transition written storage textures back to COMMON so both direct-queue
        // pixel shader reads (implicit promotion + decay) and async compute-queue
        // reuses stay valid without queue-incompatible state transitions.
        for (const auto& use : uses) {
            if (use.space == 'u' && use.texture && use.resource) {
                Barrier(list, use.resource->native.Get(), use.resource->state,
                        D3D12_RESOURCE_STATE_COMMON);
                use.resource->state = D3D12_RESOURCE_STATE_COMMON;
            }
        }
        if (FAILED(lastError = list->Close())) {
            genericError = "compute_record_failed";
            return false;
        }
        return true;
    }
    bool DispatchCompute(const ComputeProgramDesc& description, const ComputeBinding* bindings,
                         std::size_t bindingCount, const ComputeTextureBinding* textureBindings,
                         std::size_t textureCount,
                         const ComputeStorageTextureBinding* storageTextures,
                         std::size_t storageTextureCount,
                         const ComputeSamplerBinding* samplerBindings, std::size_t samplerCount,
                         std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ,
                         const ComputeAccelerationStructureBinding* accelerationStructures,
                         std::size_t accelerationStructureCount) override {
        if (!Live() || inFrame || !computeReady) {
            genericError = !Live()   ? "compute_dispatch_device_not_live"
                           : inFrame ? "compute_dispatch_in_frame"
                                     : "compute_dispatch_not_ready";
            return false;
        }
        const auto found = computePrograms.find(ComputeKey(description));
        if (found == computePrograms.end() || !groupsX || !groupsY || !groupsZ) {
            genericError = "compute_dispatch_not_supported";
            return false;
        }
        std::vector<ComputeUse> uses;
        if (!ResolveCompute(found->second, bindings, bindingCount, textureBindings, textureCount,
                            storageTextures, storageTextureCount, samplerBindings, samplerCount,
                            accelerationStructures, accelerationStructureCount, uses))
            return false;
        if (!FlushUploadsNow()) {
            genericError = "compute_dispatch_upload_flush_failed";
            return false;
        }
        if (!ApplyComputeWait(queue.Get()))
            return false;
        if (!RecordCompute(computeList.Get(), computeAllocator.Get(), computeViews.Get(),
                           computeSamplers.Get(), found->second, uses, groupsX, groupsY, groupsZ))
            return false;
        ID3D12CommandList* lists[] = {computeList.Get()};
        queue->ExecuteCommandLists(1, lists);
        if (!SignalQueue()) {
            pending = true;
            return false;
        }
        if (!WaitCompletion({identity, issued}, 60000)) {
            genericError = "compute_dispatch_timeout";
            pending = true;
            return false;
        }
        ++stats.submissions;
        return native->GetDeviceRemovedReason() == S_OK;
    }
    ComputeToken DispatchComputeAsync(
        const ComputeProgramDesc& description, const ComputeBinding* bindings,
        std::size_t bindingCount, const ComputeTextureBinding* textureBindings,
        std::size_t textureCount, const ComputeStorageTextureBinding* storageTextures,
        std::size_t storageTextureCount, const ComputeSamplerBinding* samplerBindings,
        std::size_t samplerCount, std::uint32_t groupsX, std::uint32_t groupsY,
        std::uint32_t groupsZ, CompletionToken waitFor,
        const ComputeAccelerationStructureBinding* accelerationStructures,
        std::size_t accelerationStructureCount) override {
        (void)waitFor;
        if (!Live() || inFrame || !computeReady || !asyncSupported || asyncBusy) {
            genericError = asyncSupported ? "compute_async_busy" : "async_compute_not_supported";
            return {};
        }
        const auto found = computePrograms.find(ComputeKey(description));
        if (found == computePrograms.end() || !groupsX || !groupsY || !groupsZ) {
            genericError = "async_compute_not_supported";
            return {};
        }
        std::vector<ComputeUse> uses;
        if (!ResolveCompute(found->second, bindings, bindingCount, textureBindings, textureCount,
                            storageTextures, storageTextureCount, samplerBindings, samplerCount,
                            accelerationStructures, accelerationStructureCount, uses))
            return {};
        if (!FlushUploadsNow())
            return {};
        if (!ApplyComputeWait(computeQueue.Get()))
            return {};
        // The compute queue must not read memory the direct queue is still
        // writing; order it behind every submission issued so far.
        if (issued && FAILED(lastError = computeQueue->Wait(fence.Get(), issued))) {
            genericError = "compute_async_wait_failed";
            return {};
        }
        if (!RecordCompute(asyncList.Get(), asyncAllocator.Get(), asyncViews.Get(),
                           asyncSamplers.Get(), found->second, uses, groupsX, groupsY, groupsZ))
            return {};
        ID3D12CommandList* lists[] = {asyncList.Get()};
        computeQueue->ExecuteCommandLists(1, lists);
        if (FAILED(lastError = computeQueue->Signal(computeFence.Get(), computeIssued + 1))) {
            genericError = "compute_async_signal_failed";
            return {};
        }
        ++computeIssued;
        asyncBusy = true;
        genericError.clear();
        return {identity, computeIssued};
    }
    CompletionState PollCompute(ComputeToken token) override {
        if (token.device != identity || !token.value || token.value > computeIssued ||
            !computeFence)
            return CompletionState::Invalid;
        const auto value = computeFence->GetCompletedValue();
        if (value == UINT64_MAX || native->GetDeviceRemovedReason() != S_OK)
            return CompletionState::DeviceLost;
        if (value < token.value)
            return CompletionState::Pending;
        if (token.value == computeIssued)
            asyncBusy = false;
        return CompletionState::Complete;
    }
    bool WaitCompute(ComputeToken token, std::uint32_t timeout) override {
        const auto state = PollCompute(token);
        if (state == CompletionState::Complete)
            return true;
        if (state != CompletionState::Pending || !computeEvent)
            return false;
        if (FAILED(lastError = computeFence->SetEventOnCompletion(token.value, computeEvent)))
            return false;
        return WaitForSingleObject(computeEvent, timeout) == WAIT_OBJECT_0 &&
               PollCompute(token) == CompletionState::Complete;
    }
    void SetComputeWait(ComputeToken token) override {
        computeWait = token && token.device == identity && token.value <= computeIssued
                          ? token
                          : ComputeToken{};
    }
    // CPU wait for the asynchronous compute queue; used before releasing or
    // rebuilding resources the compute queue may still reference.
    void WaitForCompute() {
        if (!asyncBusy || !computeFence || !computeEvent)
            return;
        computeFence->SetEventOnCompletion(computeIssued, computeEvent);
        WaitForSingleObject(computeEvent, 60000);
        asyncBusy = false;
    }
    bool ReadBuffer(Handle h, void* output, std::size_t bytes) override {
        auto* r = Find(h);
        if (!Live() || inFrame || !r || !r->native || !output || !bytes || bytes % 4 ||
            bytes > r->buffer.size || r->texture || r->buffer.usage != BufferUsage::Storage ||
            !computeReady) {
            genericError = "compute_readback_not_supported";
            return false;
        }
        if (!FlushUploadsNow()) {
            genericError = "compute_dispatch_upload_flush_failed";
            return false;
        }
        if (!ApplyComputeWait(queue.Get()))
            return false;
        ComPtr<ID3D12Resource> readback;
        if (!Allocate(Buffer(bytes), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST,
                      readback)) {
            genericError = "compute_readback_staging_failed";
            return false;
        }
        if (FAILED(lastError = computeAllocator->Reset()) ||
            FAILED(lastError = computeList->Reset(computeAllocator.Get(), nullptr))) {
            genericError = "compute_readback_reset_failed";
            return false;
        }
        auto* list = computeList.Get();
        const auto state = r->state;
        Barrier(list, r->native.Get(), state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyBufferRegion(readback.Get(), 0, r->native.Get(), 0, bytes);
        Barrier(list, r->native.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, state);
        if (FAILED(lastError = list->Close())) {
            genericError = "compute_readback_record_failed";
            return false;
        }
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        if (!SignalQueue() || !WaitCompletion({identity, issued}, 60000)) {
            pending = true;
            Defer(readback, issued + 1);
            return false;
        }
        void* mapped = nullptr;
        const D3D12_RANGE readRange{0, static_cast<SIZE_T>(bytes)};
        if (FAILED(lastError = readback->Map(0, &readRange, &mapped))) {
            Defer(readback, issued);
            return false;
        }
        std::memcpy(output, mapped, bytes);
        const D3D12_RANGE wrote{0, 0};
        readback->Unmap(0, &wrote);
        Defer(readback, issued);
        return true;
    }
    bool ReadTexture(Handle h, void* output, std::size_t rowPitch, std::size_t bytes) override {
        auto* r = Find(h);
        const auto pixelBytes = r ? TexturePixelBytes(r->image.format) : 0u;
        if (!Live() || inFrame || !r || !r->native || !r->texture || !output || !rowPitch ||
            !r->image.storage || !pixelBytes || !r->image.height) {
            genericError =
                inFrame ? "compute_readback_pending" : "compute_texture_readback_not_supported";
            return false;
        }
        const auto rowBytes = std::size_t(r->image.width) * pixelBytes;
        if (rowPitch < rowBytes ||
            rowPitch > std::numeric_limits<std::size_t>::max() / r->image.height ||
            bytes < rowPitch * (r->image.height - 1) + rowBytes) {
            genericError = "compute_texture_readback_not_supported";
            return false;
        }
        if (!FlushUploadsNow()) {
            genericError = "compute_dispatch_upload_flush_failed";
            return false;
        }
        if (!ApplyComputeWait(queue.Get()))
            return false;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows = 0;
        UINT64 rowSize = 0, total = 0;
        const auto textureDescription = r->native->GetDesc();
        native->GetCopyableFootprints(&textureDescription, 0, 1, 0, &footprint, &rows, &rowSize,
                                      &total);
        ComPtr<ID3D12Resource> readback;
        if (!Allocate(Buffer(total), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST,
                      readback)) {
            genericError = "compute_texture_readback_staging_failed";
            return false;
        }
        if (FAILED(lastError = computeAllocator->Reset()) ||
            FAILED(lastError = computeList->Reset(computeAllocator.Get(), nullptr))) {
            genericError = "compute_texture_readback_reset_failed";
            return false;
        }
        auto* list = computeList.Get();
        const auto state = r->state;
        Barrier(list, r->native.Get(), state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = readback.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = footprint;
        src.pResource = r->native.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        Barrier(list, r->native.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, state);
        if (FAILED(lastError = list->Close())) {
            genericError = "compute_texture_readback_record_failed";
            return false;
        }
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        if (!SignalQueue() || !WaitCompletion({identity, issued}, 60000)) {
            pending = true;
            Defer(readback, issued + 1);
            return false;
        }
        void* mapped = nullptr;
        const D3D12_RANGE readRange{0, static_cast<SIZE_T>(total)};
        if (FAILED(lastError = readback->Map(0, &readRange, &mapped))) {
            Defer(readback, issued);
            return false;
        }
        for (unsigned y = 0; y < r->image.height; ++y)
            std::memcpy(static_cast<std::uint8_t*>(output) + std::size_t(y) * rowPitch,
                        static_cast<const std::uint8_t*>(mapped) + footprint.Offset +
                            std::size_t(y) * footprint.Footprint.RowPitch,
                        rowBytes);
        const D3D12_RANGE wrote{0, 0};
        readback->Unmap(0, &wrote);
        Defer(readback, issued);
        return true;
    }
};

bool D3D12Device::PrepareMipPipeline() {
    if (mipPipeline)
        return true;
    static constexpr char source[] = R"(
Texture2D image : register(t0); SamplerState linearClamp : register(s0);
struct V { float4 position : SV_Position; float2 uv : TEXCOORD0; };
V VS(uint id : SV_VertexID) {
    V v; v.uv = float2((id << 1) & 2, id & 2);
    v.position = float4(v.uv * float2(2,-2) + float2(-1,1), 0, 1); return v;
}
float4 PS(V v) : SV_Target { return image.SampleLevel(linearClamp, v.uv, 0); }
)";
    ComPtr<ID3DBlob> vs, ps, blob, errors;
    if (FAILED(D3DCompile(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "VS", "vs_5_0", 0,
                          0, &vs, &errors)) ||
        FAILED(D3DCompile(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "PS", "ps_5_0", 0,
                          0, &ps, &errors)))
        return false;
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.DescriptorTable = {1, &range};
    parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC signature{
        1, &parameter, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    if (FAILED(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob,
                                           &errors)) ||
        FAILED(native->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                           IID_PPV_ARGS(&mipRoot))))
        return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = mipRoot.Get();
    p.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    auto& blend = p.BlendState.RenderTarget[0];
    blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_ZERO;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.RasterizerState.DepthClipEnable = TRUE;
    p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    p.SampleMask = UINT_MAX;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.NumRenderTargets = 1;
    p.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    p.SampleDesc.Count = 1;
    lastError = native->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&mipPipeline));
    return SUCCEEDED(lastError);
}

bool D3D12Device::UsePipeline(const ModelPipeline& p, VertexLayout layout, ID3DBlob* vs,
                              ID3DBlob* pixel, const ShaderProgram* generic) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d;
    std::memset(&d, 0, sizeof(d));
    d.pRootSignature = generic ? genericRoot.Get() : root.Get();
    d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    d.PS = {pixel->GetBufferPointer(), pixel->GetBufferSize()};
    auto& b = d.BlendState.RenderTarget[0];
    b.BlendEnable = p.raster.alphaBlend;
    b.SrcBlend = b.SrcBlendAlpha = Blend(p.raster.sourceBlend);
    b.DestBlend = b.DestBlendAlpha = Blend(p.raster.destinationBlend);
    b.BlendOp = static_cast<D3D12_BLEND_OP>(p.colorOperation);
    b.BlendOpAlpha =
        static_cast<D3D12_BLEND_OP>(p.separateAlpha ? p.alphaOperation : p.colorOperation);
    if (p.separateAlpha) {
        b.SrcBlendAlpha = Blend(p.sourceAlpha);
        b.DestBlendAlpha = Blend(p.destinationAlpha);
    }
    b.LogicOp = D3D12_LOGIC_OP_NOOP;
    b.RenderTargetWriteMask = p.colorWriteMask;
    d.RasterizerState.FillMode =
        p.raster.wireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode =
        p.raster.cull == BatchCull::None ? D3D12_CULL_MODE_NONE : D3D12_CULL_MODE_BACK;
    d.RasterizerState.FrontCounterClockwise = p.raster.cull == BatchCull::Clockwise;
    d.RasterizerState.DepthClipEnable = TRUE;
    auto& ds = d.DepthStencilState;
    ds.DepthEnable = p.raster.depthTest;
    ds.DepthWriteMask =
        p.raster.depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = static_cast<D3D12_COMPARISON_FUNC>(unsigned(p.raster.depthCompare) + 1);
    ds.StencilEnable = p.stencil;
    ds.StencilReadMask = p.stencilReadMask;
    ds.StencilWriteMask = p.stencilWriteMask;
    ds.FrontFace = {static_cast<D3D12_STENCIL_OP>(p.stencilFail),
                    static_cast<D3D12_STENCIL_OP>(p.stencilDepthFail),
                    static_cast<D3D12_STENCIL_OP>(p.stencilPass),
                    static_cast<D3D12_COMPARISON_FUNC>(unsigned(p.stencilCompare) + 1)};
    ds.BackFace = ds.FrontFace;
    d.SampleMask = UINT_MAX;
    d.PrimitiveTopologyType = p.topology == PrimitiveTopology::LineList
                                  ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE
                                  : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    const auto formats = ActiveColorFormats();
    d.NumRenderTargets = UINT(formats.size());
    for (std::size_t i = 0; i < formats.size(); ++i)
        d.RTVFormats[i] = formats[i];
    d.DSVFormat = ActiveDepthFormat();
    d.SampleDesc.Count = passes.Samples();
    const D3D12_INPUT_ELEMENT_DESC elements[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
                                                  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                                 {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12,
                                                  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                                 {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24,
                                                  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                                 {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0,
                                                  32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,
                                                  0}};
    const D3D12_INPUT_ELEMENT_DESC colors[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
                                                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                               {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 12,
                                                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    const D3D12_INPUT_ELEMENT_DESC screen[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,
                                                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                               {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16,
                                                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                               {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 20,
                                                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    // Descriptors are fully zero-initialized before fields are written. The key
    // excludes pointers, constants, texture identities and dynamic stencil ref.
    std::string key;
    auto append = [&](const auto& v) { key.append(reinterpret_cast<const char*>(&v), sizeof(v)); };
    append(d.BlendState);
    append(d.RasterizerState);
    append(d.DepthStencilState);
    append(d.PrimitiveTopologyType);
    append(d.DSVFormat);
    for (auto format : d.RTVFormats)
        append(format);
    append(d.NumRenderTargets);
    append(d.SampleDesc);
    append(layout);
    append(p.shadow.mode);
    append(p.postProcess.mode);
    if (generic)
        key.append(generic->key);
    auto state = pipelines.find(key);
    if (state == pipelines.end()) {
        d.InputLayout =
            layout == VertexLayout::ScreenPositionColorUv ? D3D12_INPUT_LAYOUT_DESC{screen, 3}
            : layout == VertexLayout::PositionColor
                ? D3D12_INPUT_LAYOUT_DESC{colors, 2}
                : D3D12_INPUT_LAYOUT_DESC{elements, AdditionalVertexUvs(layout) ? 4u : 3u};
        std::vector<D3D12_INPUT_ELEMENT_DESC> genericInputs;
        if (generic) {
            for (const auto& i : generic->description.inputs) {
                const auto format =
                    i.format == ShaderVertexFormat::Float2   ? DXGI_FORMAT_R32G32_FLOAT
                    : i.format == ShaderVertexFormat::Float3 ? DXGI_FORMAT_R32G32B32_FLOAT
                    : i.format == ShaderVertexFormat::Float4 ? DXGI_FORMAT_R32G32B32A32_FLOAT
                                                             : DXGI_FORMAT_R8G8B8A8_UNORM;
                genericInputs.push_back({i.semantic.c_str(), i.semanticIndex, format, 0, i.offset,
                                         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
            }
            d.InputLayout = {genericInputs.data(), UINT(genericInputs.size())};
        }
        ComPtr<ID3D12PipelineState> created;
        lastError = native->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&created));
        if (FAILED(lastError))
            return false;
        state = pipelines.emplace(std::move(key), std::move(created)).first;
        ++stats.pipelineCreations;
    }
    recording.pipeline = state->second.Get();
    frames[frameIndex].commands->SetPipelineState(recording.pipeline);
    return true;
}

bool D3D12Device::PrepareShaderPipeline(const ShaderPipeline& p) {
    const auto result = ValidateShaderTargetSupport(*this, p);
    genericError = result.reason;
    if (!result || !Live())
        return false;
    if (!genericRoot) {
        D3D12_ROOT_PARAMETER parameters[6]{};
        D3D12_DESCRIPTOR_RANGE ranges[2]{};
        for (unsigned i = 0; i < 4; ++i) {
            parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            parameters[i].Descriptor.ShaderRegister = i;
            parameters[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        }
        ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, GraphicsTextureSlots, 0, 0, 0};
        ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, GraphicsTextureSlots, 0, 0, 0};
        for (unsigned i = 0; i < 2; ++i) {
            parameters[i + 4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[i + 4].DescriptorTable = {1, &ranges[i]};
            parameters[i + 4].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters = 6;
        signature.pParameters = parameters;
        signature.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ComPtr<ID3DBlob> blob, errors;
        lastError =
            D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
        if (SUCCEEDED(lastError))
            lastError = native->CreateRootSignature(
                0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&genericRoot));
        if (FAILED(lastError)) {
            genericError = "shader_root_layout_failed";
            return false;
        }
    }
    auto compiled = genericPrograms.find(p.program->key);
    if (compiled == genericPrograms.end()) {
        detail::D3DShaderProgram binary;
        if (!detail::CompileD3DProgram(*p.program, binary, genericError))
            return false;
        compiled = genericPrograms.emplace(p.program->key, std::move(binary)).first;
    }
    genericError.clear();
    return true;
}
bool D3D12Device::SetShaderPipeline(const ShaderPipeline& p) {
    genericReady = genericBound = modelReady = screenReady = false;
    const auto result = ValidateShaderTargetSupport(*this, p);
    genericError = result.reason;
    const auto view = p.viewport.value_or(ModelViewport{0, 0, RenderWidth(), RenderHeight(), 0, 1});
    if (!result || !Live() || !inFrame ||
        !ValidModelViewport(view, RenderWidth(), RenderHeight()) ||
        ((p.raster.depthTest || p.raster.depthWrite || p.stencil) &&
         ActiveDepthFormat() == DXGI_FORMAT_UNKNOWN))
        return false;
    const auto layout = ValidateShaderAttachments(
        p,
        passes.Active() ? passes.ColorFormats() : std::vector<TextureFormat>{TextureFormat::Rgba8});
    if (!layout) {
        genericError = layout.reason;
        return false;
    }
    if (!PrepareShaderPipeline(p))
        return false;
    auto compiled = genericPrograms.find(p.program->key);
    const auto adapter = ShaderRasterAdapter(p);
    if (!UsePipeline(adapter, p.vertexLayout, compiled->second.vertex.Get(),
                     compiled->second.pixel.Get(), p.program.get()))
        return false;
    auto* list = frames[frameIndex].commands.Get();
    list->SetGraphicsRootSignature(genericRoot.Get());
    list->IASetPrimitiveTopology(p.topology == PrimitiveTopology::LineList
                                     ? D3D_PRIMITIVE_TOPOLOGY_LINELIST
                                     : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_VIEWPORT viewport{float(view.x),      float(view.y), float(view.width),
                            float(view.height), view.minDepth, view.maxDepth};
    if (parallelPass) {
        if (batchStencil != adapter.stencilReference ||
            std::memcmp(&batchViewport, &viewport, sizeof(viewport)))
            FlushBundles();
        batchViewport = viewport;
        batchStencil = adapter.stencilReference;
        recording.topology = p.topology == PrimitiveTopology::LineList
                                 ? D3D_PRIMITIVE_TOPOLOGY_LINELIST
                                 : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    }
    list->RSSetViewports(1, &viewport);
    list->OMSetStencilRef(adapter.stencilReference);
    pipeline = adapter;
    genericPipeline = p;
    genericReady = modelReady = true;
    genericError.clear();
    return true;
}
bool D3D12Device::SetModelPipeline(const ModelPipeline& p) {
    FlushBundles();
    genericReady = genericBound = false;
    if (ActiveColorFormats().size() > 1)
        return false;
    if (inFrame)
        frames[frameIndex].commands->SetGraphicsRootSignature(root.Get());
    modelReady = screenReady = false;
    textures = {};
    shadowTexture = {};
    const auto& s = p.shader;
    const auto view = p.viewport.value_or(ModelViewport{0, 0, RenderWidth(), RenderHeight(), 0, 1});
    std::array<float, 4> evaluated;
    std::array<std::array<float, 4>, 3> samples{};
    if (!Live() || !inFrame || !ValidPostProcess(p) || !ValidBuiltinShadowState(p.shadow) ||
        (p.shadow.mode != BuiltinShadowMode::None &&
         (!passes.Active() || !ValidBuiltinShadowVertexLayout(p.shadow.mode, p.vertexLayout) ||
          p.topology != PrimitiveTopology::TriangleList)) ||
        !ValidModelViewport(view, RenderWidth(), RenderHeight()) ||
        !ModelVertexStride(p.vertexLayout) || !ModelPrimitiveArity(p.topology) ||
        !ValidateMaterialShaderInputs(s) ||
        !EvaluateMaterialTextureCascade(s.layout, {1, 1, 1, 1}, samples, evaluated) ||
        unsigned(p.raster.depthCompare) > 7 || unsigned(p.raster.cull) > 2 ||
        !Blend(p.raster.sourceBlend) || !Blend(p.raster.destinationBlend) ||
        !Blend(p.sourceAlpha) || !Blend(p.destinationAlpha) || unsigned(p.colorOperation) < 1 ||
        unsigned(p.colorOperation) > 5 || unsigned(p.alphaOperation) < 1 ||
        unsigned(p.alphaOperation) > 5 || p.colorWriteMask > 15 || unsigned(p.stencilCompare) > 7 ||
        unsigned(p.stencilFail) < 1 || unsigned(p.stencilFail) > 8 ||
        unsigned(p.stencilDepthFail) < 1 || unsigned(p.stencilDepthFail) > 8 ||
        unsigned(p.stencilPass) < 1 || unsigned(p.stencilPass) > 8 ||
        ((p.raster.depthTest || p.stencil) && ActiveDepthFormat() == DXGI_FORMAT_UNKNOWN) ||
        (p.stencil && ActiveDepthFormat() != DXGI_FORMAT_D24_UNORM_S8_UINT))
        return false;
    if (p.raster.alphaBlend &&
        (!AlphaFactor(p.separateAlpha ? p.sourceAlpha : p.raster.sourceBlend) ||
         !AlphaFactor(p.separateAlpha ? p.destinationAlpha : p.raster.destinationBlend)))
        return false;
    for (unsigned i = 0; i < 3; ++i) {
        const auto& t = s.layout.stages[i];
        const auto& a = s.samplers[i];
        D3D12_SAMPLER_DESC d{};
        if (t.role != MaterialTextureRole::None &&
            ((t.coordinates == MaterialCoordinates::MeshUv1 &&
              !AdditionalVertexUvs(p.vertexLayout)) ||
             a.maxAnisotropy > 16 ||
             (p.vertexLayout == VertexLayout::PositionColor &&
              t.coordinates != MaterialCoordinates::MeshUv0)))
            return false;
        d.Filter = a.min == SamplerFilter::Anisotropic || a.mag == SamplerFilter::Anisotropic
                       ? D3D12_FILTER_ANISOTROPIC
                       : static_cast<D3D12_FILTER>((a.min == SamplerFilter::Linear ? 16 : 0) |
                                                   (a.mag == SamplerFilter::Linear ? 4 : 0) |
                                                   (a.mip == SamplerFilter::Linear ? 1 : 0));
        if (t.role != MaterialTextureRole::None && a.mip == SamplerFilter::Anisotropic &&
            d.Filter != D3D12_FILTER_ANISOTROPIC)
            return false;
        d.AddressU = a.u == SamplerAddress::Wrap ? D3D12_TEXTURE_ADDRESS_MODE_WRAP
                                                 : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        d.AddressV = a.v == SamplerAddress::Wrap ? D3D12_TEXTURE_ADDRESS_MODE_WRAP
                                                 : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        d.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        d.MaxAnisotropy = std::clamp(a.maxAnisotropy, 1u, 16u);
        d.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        d.MaxLOD = a.mipmaps ? D3D12_FLOAT32_MAX : 0;
        samplerDescriptions[i] = d;
    }
    auto* vs = p.vertexLayout == VertexLayout::PositionColor ? colorVertex.Get()
               : AdditionalVertexUvs(p.vertexLayout)         ? uvVertex.Get()
                                                             : vertex.Get();
    if (p.shadow.mode != BuiltinShadowMode::None)
        vs = p.shadow.mode == BuiltinShadowMode::Outline ? shadowOutlineVertex.Get()
             : AdditionalVertexUvs(p.vertexLayout)       ? shadowUvVertex.Get()
                                                         : shadowVertex.Get();
    const bool post = p.postProcess.mode != PostProcessMode::None;
    if (!UsePipeline(p, p.vertexLayout, post ? postVertex.Get() : vs,
                     post                                       ? postPixel.Get()
                     : p.shadow.mode == BuiltinShadowMode::None ? pixel.Get()
                                                                : shadowPixel.Get()))
        return false;
    detail::ModelConstants constants;
    const bool measured = support.selected == ModelCompatibility::Dx9Measured;
    if (!detail::BuildModelConstants(p, view, measured, constants))
        return false;
    const auto vc = Constants(&constants.vertex, sizeof(constants.vertex)),
               pc = Constants(&constants.pixel, sizeof(constants.pixel)),
               combined = Constants(&constants.compatibility, sizeof(constants.compatibility));
    if (!vc || !pc || !combined)
        return false;
    auto* list = frames[frameIndex].commands.Get();
    list->SetGraphicsRootConstantBufferView(0, vc);
    list->SetGraphicsRootConstantBufferView(1, pc);
    list->SetGraphicsRootConstantBufferView(2, combined);
    if (post) {
        const auto c = detail::BuildPostProcessConstants(p);
        const auto cb = Constants(&c, sizeof(c));
        if (!cb)
            return false;
        list->SetGraphicsRootConstantBufferView(5, cb);
    }
    if (p.shadow.mode != BuiltinShadowMode::None) {
        const auto shadow = detail::BuildBuiltinShadowConstants(p, view);
        const auto cb = Constants(&shadow, sizeof(shadow));
        if (!cb)
            return false;
        list->SetGraphicsRootConstantBufferView(5, cb);
    }
    D3D12_SAMPLER_DESC shadowSampler{};
    shadowSampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    shadowSampler.AddressU = shadowSampler.AddressV = shadowSampler.AddressW =
        D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    shadowSampler.MaxAnisotropy = 1;
    shadowSampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    samplerDescriptions[3] = shadowSampler;
    list->IASetPrimitiveTopology(p.topology == PrimitiveTopology::LineList
                                     ? D3D_PRIMITIVE_TOPOLOGY_LINELIST
                                     : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->OMSetStencilRef(p.stencilReference);
    D3D12_VIEWPORT viewport{float(view.x),      float(view.y), float(view.width),
                            float(view.height), view.minDepth, view.maxDepth};
    if (p.postProcess.mode == PostProcessMode::None &&
        (measured || p.shadow.mode != BuiltinShadowMode::None)) {
        viewport.TopLeftX += .5f;
        viewport.TopLeftY += .5f;
    }
    list->RSSetViewports(1, &viewport);
    pipeline = p;
    modelReady = true;
    return true;
}
bool D3D12Device::SetFixedPipeline(FixedPipelineState f) {
    FlushBundles();
    genericReady = genericBound = false;
    if (ActiveColorFormats().size() > 1)
        return false;
    if (inFrame)
        frames[frameIndex].commands->SetGraphicsRootSignature(root.Get());
    if (passes.Active())
        return false;
    modelReady = screenReady = false;
    textures = {};
    if (!Live() || !inFrame || f.topology != PrimitiveTopology::TriangleList ||
        f.layout != VertexLayout::ScreenPositionColorUv || f.lighting || f.alphaTest ||
        f.stencilTest || f.cull != RasterCull::None ||
        f.colorStage != FixedColorStage::TextureDiffuseModulate ||
        (f.depthCompare != CompareOp::Always && f.depthCompare != CompareOp::LessEqual) ||
        (f.depthTest && !depth) ||
        (f.sampler.min != SamplerFilter::Point && f.sampler.min != SamplerFilter::Linear) ||
        (f.sampler.mag != SamplerFilter::Point && f.sampler.mag != SamplerFilter::Linear) ||
        (f.sampler.mip != SamplerFilter::Point && f.sampler.mip != SamplerFilter::Linear) ||
        (f.sampler.u != SamplerAddress::Wrap && f.sampler.u != SamplerAddress::Clamp) ||
        (f.sampler.v != SamplerAddress::Wrap && f.sampler.v != SamplerAddress::Clamp))
        return false;
    ModelPipeline p;
    p.raster = {f.depthTest,
                f.depthWrite,
                f.alphaBlend,
                f.depthCompare == CompareOp::Always ? DepthComparison::Always
                                                    : DepthComparison::LessEqual,
                BlendFactor::SourceAlpha,
                BlendFactor::InvSourceAlpha,
                BatchCull::None};
    p.shader.layout.stages[0].role = MaterialTextureRole::Base;
    if (!UsePipeline(p, VertexLayout::ScreenPositionColorUv, screenVertex.Get(), screenPixel.Get()))
        return false;
    D3D12_SAMPLER_DESC s{};
    s.Filter = static_cast<D3D12_FILTER>((f.sampler.min == SamplerFilter::Linear ? 16 : 0) |
                                         (f.sampler.mag == SamplerFilter::Linear ? 4 : 0) |
                                         (f.sampler.mip == SamplerFilter::Linear ? 1 : 0));
    s.AddressU = f.sampler.u == SamplerAddress::Wrap ? D3D12_TEXTURE_ADDRESS_MODE_WRAP
                                                     : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.AddressV = f.sampler.v == SamplerAddress::Wrap ? D3D12_TEXTURE_ADDRESS_MODE_WRAP
                                                     : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.MaxAnisotropy = 1;
    s.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    s.MaxLOD = f.sampler.mipmaps ? D3D12_FLOAT32_MAX : 0;
    samplerDescriptions.fill(s);
    const float dims[] = {float(targetWidth), float(targetHeight), 0, 0};
    const auto constant = Constants(dims, sizeof(dims));
    if (!constant)
        return false;
    auto* list = frames[frameIndex].commands.Get();
    list->SetGraphicsRootConstantBufferView(0, constant);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->OMSetStencilRef(0);
    const D3D12_VIEWPORT v{0, 0, float(targetWidth), float(targetHeight), 0, 1};
    list->RSSetViewports(1, &v);
    pipeline = p;
    modelReady = screenReady = true;
    return true;
}

class D3D12Swapchain final : public Swapchain {
    D3D12Device& device;
    bool retired = false;

public:
    explicit D3D12Swapchain(D3D12Device& d) : device(d) {}
    SwapchainDesc Description() const override { return device.desc; }
    std::int64_t LastNativeError() const override { return device.lastError; }
    SwapchainSupport Query(const SwapchainDesc& d) const override {
        SwapchainSupport out;
        if (!ValidSwapchainDesc(d) || d.window.system != WindowSystem::Win32 ||
            !IsWindow(reinterpret_cast<HWND>(d.window.handle)) ||
            d.window.handle != device.desc.window.handle || d.color != SurfaceColor::Rgba8 ||
            d.depth == SurfaceDepth::Depth24 || !d.windowed || d.swap != SurfaceSwap::Discard ||
            d.samples != 1 || d.quality || d.width > 16384 || d.height > 16384)
            return out;
        out.supported = out.resize = out.controllerOwnsReset = true;
        out.qualityLevels = 1;
        return out;
    }
    SurfaceHealth Health() const override {
        if (retired || device.native->GetDeviceRemovedReason() != S_OK)
            return SurfaceHealth::Removed;
        return IsIconic(reinterpret_cast<HWND>(device.desc.window.handle))
                   ? SurfaceHealth::Suspended
                   : SurfaceHealth::Ready;
    }
    RebuildResult Rebuild(const SwapchainDesc& d, RebuildReason reason) override {
        if (retired)
            return RebuildResult::ReplacementRequired;
        if (reason == RebuildReason::DeviceReplacement)
            return Retire() ? RebuildResult::ReplacementRequired : RebuildResult::Busy;
        if (device.native->GetDeviceRemovedReason() != S_OK) {
            device.pending = true;
            return RebuildResult::ReplacementRequired;
        }
        if (!ValidSwapchainDesc(d))
            return RebuildResult::Invalid;
        if (!Query(d).supported || reason != RebuildReason::Resize)
            return RebuildResult::Unsupported;
        if (Health() == SurfaceHealth::Suspended)
            return RebuildResult::RetryLater;
        if (device.inFrame)
            return RebuildResult::Busy;
        if (!device.pending && !device.PrepareForReset())
            return RebuildResult::Failed;
        if (!device.WaitIdle())
            return RebuildResult::Failed;
        // No allocator or frame descriptor retains a backbuffer view. All
        // submitted lists are complete before releasing these native buffers.
        device.offscreen.Reset();
        device.depth.Reset();
        for (auto& b : device.backbuffers)
            b.Reset();
        device.lastError = device.chain->ResizeBuffers(BackbufferCount, d.width, d.height,
                                                       DXGI_FORMAT_R8G8B8A8_UNORM, 0);
        if (FAILED(device.lastError))
            return RebuildResult::Failed;
        if (!device.MakeTargets(false, d.width, d.height, d.depth))
            return RebuildResult::Failed;
        device.desc = d;
        return device.RestoreAfterReset() ? RebuildResult::Success : RebuildResult::Failed;
    }
    bool Retire() override {
        if (device.inFrame)
            return false;
        if (device.native->GetDeviceRemovedReason() != S_OK) {
            device.pending = device.retired = retired = true;
            return true;
        }
        if (!device.pending && !device.PrepareForReset())
            return false;
        if (!device.WaitIdle())
            return false;
        retired = device.retired = true;
        return true;
    }
};
bool ValidCreation(const SwapchainDesc& d) {
    return ValidSwapchainDesc(d) && d.window.system == WindowSystem::Win32 &&
           IsWindow(reinterpret_cast<HWND>(d.window.handle)) && d.color == SurfaceColor::Rgba8 &&
           d.depth != SurfaceDepth::Depth24 && d.windowed && d.samples == 1 && !d.quality &&
           d.swap == SurfaceSwap::Discard && d.width <= 16384 && d.height <= 16384;
}
std::string AdapterName(const wchar_t* name) {
    const auto bytes = WideCharToMultiByte(CP_UTF8, 0, name, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1)
        return {};
    std::string out(bytes, '\0');
    WideCharToMultiByte(CP_UTF8, 0, name, -1, out.data(), bytes, nullptr, nullptr);
    out.pop_back();
    return out;
}
HRESULT ConfigureDebug(bool requested) {
    // EnableDebugLayer after a device exists can remove that device, including
    // when replacing it. Debug configuration is a process startup decision.
    static std::mutex mutex;
    static bool configured = false, enabled = false;
    std::lock_guard<std::mutex> guard(mutex);
    if (configured)
        return requested && !enabled ? DXGI_ERROR_INVALID_CALL : S_OK;
    if (requested) {
        ComPtr<ID3D12Debug> debug;
        const auto hr = D3D12GetDebugInterface(IID_PPV_ARGS(&debug));
        if (FAILED(hr))
            return hr;
        debug->EnableDebugLayer();
        enabled = true;
    }
    configured = true;
    return S_OK;
}
void WINAPI DebugMessage(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity,
                         D3D12_MESSAGE_ID id, LPCSTR message, void*) {
    if (severity == D3D12_MESSAGE_SEVERITY_ERROR || severity == D3D12_MESSAGE_SEVERITY_CORRUPTION)
        std::fprintf(stderr, "DX12 validation %u: %s\n", unsigned(id), message);
}
}
static D3D12Bundle CreateD3D12DeviceInternal(const SwapchainDesc& desc, D3D12Driver driver,
                                             D3D12Options options, bool headless) {
    D3D12Bundle out;
    out.creationError = E_INVALIDARG;
    if ((!headless && !ValidCreation(desc)) || !desc.width || !desc.height || desc.width > 4096 ||
        desc.height > 4096 || (driver != D3D12Driver::Hardware && driver != D3D12Driver::Warp)) {
        out.creationReason = "unsupported_parameters";
        return out;
    }
    if (options.model.diagnosticAlpha12 &&
        options.model.compatibility != ModelCompatibility::Dx9Measured) {
        out.stage = D3D12CreationStage::Compatibility;
        out.creationReason = "diagnostic_alpha_requires_dx9_measured";
        return out;
    }
    if (options.model.diagnosticSpecularFma &&
        options.model.compatibility != ModelCompatibility::Dx9Measured) {
        out.stage = D3D12CreationStage::Compatibility;
        out.creationReason = "diagnostic_specular_requires_dx9_measured";
        return out;
    }
    if (options.model.diagnosticTextureFma &&
        options.model.compatibility != ModelCompatibility::Dx9Measured) {
        out.stage = D3D12CreationStage::Compatibility;
        out.creationReason = "diagnostic_texture_requires_dx9_measured";
        return out;
    }
    if (CheckModelCompatibility(options.model.compatibility, true) ==
        ModelCompatibilityResult::InvalidMode) {
        out.stage = D3D12CreationStage::Compatibility;
        out.creationReason = "invalid_model_compatibility";
        return out;
    }
    out.creationError = ConfigureDebug(options.debugLayer);
    if (FAILED(out.creationError)) {
        out.creationReason = out.creationError == DXGI_ERROR_INVALID_CALL
                                 ? "debug_layer_requires_first_device"
                                 : "debug_layer_unavailable";
        return out;
    }
    auto device = std::make_unique<D3D12Device>();
    device->desc = desc;
    auto fail = [&](const char* reason) {
        out.creationError = device->lastError;
        out.creationReason = reason;
        return std::move(out);
    };
    out.stage = D3D12CreationStage::NativeDevice;
    ComPtr<IDXGIFactory4> factory;
    device->lastError = CreateDXGIFactory2(options.debugLayer ? DXGI_CREATE_FACTORY_DEBUG : 0,
                                           IID_PPV_ARGS(&factory));
    if (FAILED(device->lastError))
        return fail("factory_failed");
    ComPtr<IDXGIAdapter1> adapter;
    if (driver == D3D12Driver::Warp) {
        device->lastError = factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter));
        if (FAILED(device->lastError))
            return fail("warp_unavailable");
    } else {
        // Prefer a discrete/high-performance adapter. The first DXGI adapter
        // is commonly the integrated GPU on laptops; ray tracing should not
        // silently land there when a faster D3D12 adapter is available.
        ComPtr<IDXGIAdapter1> preferred;
        for (unsigned n = 0;; ++n) {
            ComPtr<IDXGIAdapter1> candidate;
            const auto hr = factory->EnumAdapters1(n, &candidate);
            if (hr == DXGI_ERROR_NOT_FOUND)
                break;
            if (FAILED(hr))
                break;
            DXGI_ADAPTER_DESC1 a{};
            candidate->GetDesc1(&a);
            if (a.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                continue;
            if (a.VendorId != 0x8086) {
                preferred = candidate;
                break;
            }
        }
        if (preferred && SUCCEEDED(D3D12CreateDevice(preferred.Get(), D3D_FEATURE_LEVEL_11_0,
                                                     __uuidof(ID3D12Device), nullptr)))
            adapter = preferred;
    }
    if (!adapter && driver != D3D12Driver::Warp) {
        for (unsigned n = 0;; ++n) {
            ComPtr<IDXGIAdapter1> candidate;
            const auto hr = factory->EnumAdapters1(n, &candidate);
            if (hr == DXGI_ERROR_NOT_FOUND)
                break;
            if (FAILED(hr)) {
                device->lastError = hr;
                return fail("adapter_enumeration_failed");
            }
            DXGI_ADAPTER_DESC1 a{};
            candidate->GetDesc1(&a);
            if (a.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                continue;
            if (SUCCEEDED(D3D12CreateDevice(candidate.Get(), D3D_FEATURE_LEVEL_11_0,
                                            __uuidof(ID3D12Device), nullptr))) {
                adapter = candidate;
                break;
            }
        }
    }
    if (!adapter) {
        device->lastError = DXGI_ERROR_UNSUPPORTED;
        return fail("hardware_unavailable");
    }
    DXGI_ADAPTER_DESC1 a{};
    adapter->GetDesc1(&a);
    out.adapterName = AdapterName(a.Description);
    out.vendorId = a.VendorId;
    out.deviceId = a.DeviceId;
    device->lastError =
        D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device->native));
    if (FAILED(device->lastError))
        return fail("device_failed");
    if (options.debugLayer) {
        device->native.As(&device->debug);
        if (device->debug) {
            device->debug->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
            device->debug->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE);
        }
        if (SUCCEEDED(device->native.As(&device->debugCallback)))
            device->debugCallback->RegisterMessageCallback(
                DebugMessage, D3D12_MESSAGE_CALLBACK_FLAG_NONE, nullptr, &device->debugCookie);
    }
    D3D12_FEATURE_DATA_D3D12_OPTIONS features{};
    device->lastError = device->native->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &features,
                                                            sizeof(features));
    if (FAILED(device->lastError))
        return fail("feature_query_failed");
    device->support.shaderDoubles = features.DoublePrecisionFloatShaderOps != FALSE;
    device->support.selected = options.model.compatibility;
    device->support.diagnosticAlpha12 = options.model.diagnosticAlpha12;
    device->support.diagnosticTextureFma = options.model.diagnosticTextureFma;
    device->support.diagnosticSpecularFma = options.model.diagnosticSpecularFma;
    device->support.requestedSupport =
        CheckModelCompatibility(options.model.compatibility, device->support.shaderDoubles);
    out.modelSupport = device->support;
    if (device->support.requestedSupport != ModelCompatibilityResult::Supported) {
        out.stage = D3D12CreationStage::Compatibility;
        device->lastError = DXGI_ERROR_UNSUPPORTED;
        return fail("shader_doubles_required");
    }
    out.stage = D3D12CreationStage::Queue;
    D3D12_COMMAND_QUEUE_DESC q{};
    q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    device->lastError = device->native->CreateCommandQueue(&q, IID_PPV_ARGS(&device->queue));
    if (FAILED(device->lastError))
        return fail("queue_failed");
    device->lastError =
        device->native->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&device->fence));
    if (FAILED(device->lastError))
        return fail("fence_failed");
    device->completionEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!device->completionEvent) {
        device->lastError = HRESULT_FROM_WIN32(GetLastError());
        return fail("fence_event_failed");
    }
    device->viewStride =
        device->native->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    device->samplerStride =
        device->native->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    device->rtvStride =
        device->native->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    if (!device->InitializeFrames())
        return fail("frame_resources_failed");
    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap.NumDescriptors = MaxResources;
    device->lastError =
        device->native->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&device->cpuViews));
    if (FAILED(device->lastError))
        return fail("cpu_descriptors_failed");
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap.NumDescriptors = BackbufferCount + 1 + MaxResources;
    device->lastError = device->native->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&device->rtvs));
    if (FAILED(device->lastError))
        return fail("rtv_descriptors_failed");
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    heap.NumDescriptors = 1 + MaxResources;
    device->lastError = device->native->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&device->dsvs));
    if (FAILED(device->lastError))
        return fail("dsv_descriptors_failed");
    out.stage = D3D12CreationStage::Shaders;
    if (!device->MakeShaders())
        return fail("shared_shaders_failed");
    if (!device->InitializeCompute())
        return fail("compute_resources_failed");
    out.stage = D3D12CreationStage::Targets;
    if (!headless) {
        DXGI_SWAP_CHAIN_DESC1 surface{};
        surface.Width = desc.width;
        surface.Height = desc.height;
        surface.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        surface.SampleDesc.Count = 1;
        surface.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        surface.BufferCount = BackbufferCount;
        surface.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> chain;
        device->lastError = factory->CreateSwapChainForHwnd(
            device->queue.Get(), reinterpret_cast<HWND>(desc.window.handle), &surface, nullptr,
            nullptr, &chain);
        if (FAILED(device->lastError))
            return fail("swapchain_failed");
        device->lastError = chain.As(&device->chain);
        if (FAILED(device->lastError))
            return fail("swapchain_interface_failed");
        factory->MakeWindowAssociation(reinterpret_cast<HWND>(desc.window.handle),
                                       DXGI_MWA_NO_ALT_ENTER);
    }
    if (!device->MakeTargets(headless, desc.width, desc.height, desc.depth))
        return fail("targets_failed");
    out.creationError = S_OK;
    out.stage = D3D12CreationStage::Ready;
    out.creationReason = "ready";
    if (!headless)
        out.swapchain = std::make_unique<D3D12Swapchain>(*device);
    out.device = std::move(device);
    return out;
}
D3D12Bundle CreateD3D12Device(const SwapchainDesc& d, D3D12Driver driver, D3D12Options options) {
    return CreateD3D12DeviceInternal(d, driver, options, false);
}
D3D12Bundle CreateD3D12OffscreenDevice(std::uint32_t width, std::uint32_t height,
                                       D3D12Driver driver, D3D12Options options) {
    SwapchainDesc d;
    d.width = width;
    d.height = height;
    return CreateD3D12DeviceInternal(d, driver, options, true);
}
D3D12Stats QueryD3D12Stats(Device& base) {
    auto* d = dynamic_cast<D3D12Device*>(&base);
    if (!d)
        return {};
    auto out = d->stats;
    out.completed = d->fence->GetCompletedValue();
    out.retiringResources = d->retiring.size();
    if (d->debug)
        for (UINT64 i = 0; i < d->debug->GetNumStoredMessagesAllowedByRetrievalFilter(); ++i) {
            SIZE_T bytes = 0;
            d->debug->GetMessage(i, nullptr, &bytes);
            std::vector<std::uint8_t> storage(bytes);
            auto* m = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            if (SUCCEEDED(d->debug->GetMessage(i, m, &bytes)) &&
                (m->Severity == D3D12_MESSAGE_SEVERITY_ERROR ||
                 m->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION))
                ++out.debugErrors;
        }
    return out;
}
bool ReadD3D12Swapchain(Device& base, RgbaImage& out) {
    auto* d = dynamic_cast<D3D12Device*>(&base);
    if (!d || d->offscreen) {
        out = {};
        return false;
    }
    return d->Read(d->backbuffers[d->lastBackbuffer].Get(), D3D12_RESOURCE_STATE_PRESENT, out);
}
bool RemoveD3D12DeviceForTest(Device& base) {
    auto* d = dynamic_cast<D3D12Device*>(&base);
    if (!d || d->inFrame)
        return false;
    ComPtr<ID3D12Device5> diagnostic;
    if (FAILED(d->native.As(&diagnostic)))
        return false;
    diagnostic->RemoveDevice();
    return d->Status().state == DeviceState::Removed;
}
}
