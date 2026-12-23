#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/graphics_frame_compiler.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_hybrid_passes.hpp"
#include "mikudancestudio/ray_render_passes.hpp"
#include "ray_texture_io.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace mikudancestudio::ray {

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::rhi;

namespace {

graphics::Matrix4x4 ToMat4(const std::array<float, 16>& a) {
    graphics::Matrix4x4 m{};
    std::memcpy(m.m, a.data(), sizeof(m.m));
    return m;
}

struct ScreenPoint {
    float x, y, depth;
};
struct ScreenBounds {
    float left = 1, bottom = 1, right = -1, top = -1, nearest = 1;
    bool inside = false;
};

// Only admit triangles that are guaranteed to write every covered sample.
// A subset is hidden when its entire projected box is behind one such triangle.
// The pixel guard absorbs subpixel rasterization and floating-point differences.
struct Occluder {
    ScreenPoint a, b, c;
    bool Covers(const ScreenBounds& box, float dx, float dy) const {
        if (std::max({a.depth, b.depth, c.depth}) + 1e-4f >= box.nearest)
            return false;
        auto inside = [&](ScreenPoint p, ScreenPoint q, ScreenPoint opposite) {
            float nx = p.y - q.y, ny = q.x - p.x;
            const float side = nx * (opposite.x - p.x) + ny * (opposite.y - p.y);
            if (side < 0) {
                nx = -nx;
                ny = -ny;
            }
            const float x = nx > 0 ? box.left - dx : box.right + dx;
            const float y = ny > 0 ? box.bottom - dy : box.top + dy;
            return nx * (x - p.x) + ny * (y - p.y) > 0;
        };
        return inside(a, b, c) && inside(b, c, a) && inside(c, a, b);
    }
};

// Index ranges are per material, even when a model shares its posed vertices.
// Project a local AABB instead of transforming each vertex for each pass.
bool ProjectSubset(const render::SceneDrawItem& item, const Matrix4x4& m, ScreenBounds& bounds,
                   std::vector<Occluder>* occluders) {
    const size_t stride = 32u + AdditionalVertexUvs(item.vertexLayout) * 16u;
    const auto& bytes = item.vertices->bytes;
    const size_t count = bytes.size() / stride;
    const bool indexed = item.indices && !item.indices->bytes.empty();
    const size_t elem = indexed && item.indices->indexFormat == rhi::IndexFormat::UInt32 ? 4 : 2;
    const size_t available = indexed ? item.indices->bytes.size() / elem : count;
    if (!item.indexCount || item.firstIndex > available ||
        item.indexCount > available - item.firstIndex)
        return true;
    using Point = std::array<float, 3>;
    const auto position = [&](size_t offset, Point& p) {
        size_t index = item.firstIndex + offset;
        if (indexed) {
            std::uint32_t value = 0;
            std::memcpy(&value, item.indices->bytes.data() + index * elem, elem);
            index = value;
        }
        if (index >= count)
            return false;
        std::memcpy(p.data(), bytes.data() + index * stride, sizeof(float) * 3);
        return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
    };
    Point lo{}, hi{};
    if (!position(0, lo))
        return true;
    hi = lo;
    for (size_t i = 1; i < item.indexCount; ++i) {
        Point p;
        if (!position(i, p))
            return true;
        for (int axis = 0; axis < 3; ++axis) {
            lo[axis] = std::min(lo[axis], p[axis]);
            hi[axis] = std::max(hi[axis], p[axis]);
        }
    }
    auto clip = [&](const Point& p) {
        std::array<float, 4> v;
        for (int i = 0; i < 4; ++i)
            v[i] = p[0] * m.m[i] + p[1] * m.m[4 + i] + p[2] * m.m[8 + i] + m.m[12 + i];
        return v;
    };
    unsigned outside = 63;
    bool enclosed = true;
    for (unsigned i = 0; i < 8; ++i) {
        const auto [x, y, z, w] =
            clip({(i & 1) ? hi[0] : lo[0], (i & 2) ? hi[1] : lo[1], (i & 4) ? hi[2] : lo[2]});
        if (!std::isfinite(x + y + z + w))
            return true;
        const float guard = 1e-5f * std::max(1.f, std::abs(w));
        const float limit = w + guard;
        outside &= (x < -limit ? 1u : 0u) | (x > limit ? 2u : 0u) | (y < -limit ? 4u : 0u) |
                   (y > limit ? 8u : 0u) | (z < -guard ? 16u : 0u) | (z > limit ? 32u : 0u);
        if (w <= guard || z <= guard || z >= w - guard || std::abs(x) >= w - guard ||
            std::abs(y) >= w - guard) {
            enclosed = false;
            continue;
        }
        bounds.left = std::min(bounds.left, x / w);
        bounds.right = std::max(bounds.right, x / w);
        bounds.bottom = std::min(bounds.bottom, y / w);
        bounds.top = std::max(bounds.top, y / w);
        bounds.nearest = std::min(bounds.nearest, z / w);
    }
    if (outside)
        return false;
    bounds.inside = enclosed;
    if (enclosed && occluders) {
        auto project = [&](size_t i) {
            Point p;
            position(i, p);
            auto [x, y, z, w] = clip(p);
            return ScreenPoint{x / w, y / w, z / w};
        };
        // Bound the cost independently of model complexity. Small triangles
        // rarely cover a complete material subset.
        for (size_t i = 0; i + 2 < item.indexCount && occluders->size() < 32; i += 3) {
            Occluder tri{project(i), project(i + 1), project(i + 2)};
            const auto& [a, b, c] = tri;
            if (std::abs((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y)) > .01f)
                occluders->push_back(tri);
        }
    }
    return true;
}

void CullCameraDraws(RaySceneInputs& scene,
                     const std::vector<const render::SceneDrawItem*>& sources,
                     const HiZDispatch& hiz) {
    const auto viewProjection = RayMultiplyMatrix(scene.camera.view, scene.camera.proj);
    std::vector<ScreenBounds> bounds(scene.draws.size());
    std::vector<Occluder> occluders;
    for (size_t i = 0; i < scene.draws.size(); ++i) {
        auto& draw = scene.draws[i];
        const bool solid = draw.material.doubleSided && !draw.transparent && !draw.albedoTexture &&
                           draw.material.albedo[3] == 1.f && !draw.heightTexture;
        draw.cameraVisible =
            ProjectSubset(*sources[i], RayMultiplyMatrix(draw.world, viewProjection), bounds[i],
                          solid ? &occluders : nullptr);
    }
    if (occluders.empty())
        return;
    std::vector<size_t> candidates;
    for (size_t i = 0; i < scene.draws.size(); ++i) {
        auto& draw = scene.draws[i];
        if (!bounds[i].inside || draw.transparent || draw.albedoTexture)
            continue;
        candidates.push_back(i);
    }
    // Avoid a dispatch and readback for a handful of subsets.
    if (hiz && candidates.size() >= 32) {
        std::vector<std::array<float, 4>> rows;
        rows.reserve(1 + 3 * occluders.size() + 2 * candidates.size());
        rows.push_back({2.f / scene.width, 2.f / scene.height, 0, 0});
        for (const auto& triangle : occluders)
            for (auto p : {triangle.a, triangle.b, triangle.c})
                rows.push_back({p.x, p.y, p.depth, 0});
        for (auto i : candidates) {
            const auto& b = bounds[i];
            rows.push_back({b.left, b.bottom, b.right, b.top});
            rows.push_back({b.nearest, 0, 0, 0});
        }
        std::vector<uint32_t> hidden(candidates.size());
        if (hiz(rows, unsigned(occluders.size()), hidden)) {
            for (size_t j = 0; j < candidates.size(); ++j)
                scene.draws[candidates[j]].cameraVisible = !hidden[j];
            return;
        }
    }
    for (auto i : candidates) {
        auto& draw = scene.draws[i];
        for (const auto& blocker : occluders)
            if (blocker.Covers(bounds[i], 2.f / scene.width, 2.f / scene.height)) {
                draw.cameraVisible = false;
                break;
            }
    }
}

struct CachedDiskTexture {
    TextureHandle handle{};
    float rgbmMaxRange = 0.0f;
};

// Persistent offline RenderGraph compiler and RayProgramLibrary shared by live
// editor Viewport and ExportJob frames.
struct BridgeRuntime {
    std::mutex mutex;
    OfflineRenderGraphCompiler compiler;
    RayProgramLibrary programs;
    std::unordered_map<std::string, CachedDiskTexture> envCache;
    std::unordered_map<std::string, TextureHandle> tex2dCache;
    std::unordered_map<std::string, TextureHandle> iesCache;
    std::uint32_t taaFrameIndex = 0;
    bool initialized = false;
};

BridgeRuntime& GetBridgeRuntime() {
    static BridgeRuntime rt;
    return rt;
}

bool WantsHybridRt(const RayConfig& cfg) {
    if (!cfg.hybridRtEnabled || std::getenv("MDS_HYBRID_RT_DISABLE") != nullptr)
        return false;
    return (cfg.hybridRtShadows && cfg.enableShadows) || (cfg.hybridRtao && cfg.enableSSDO) ||
           cfg.hybridSurfelGi || (cfg.hybridSsrPtFallback && cfg.enableSSR);
}

struct HybridReplayTexEntry {
    std::uint64_t version = 0;
    TextureHandle handle{};
};

struct HybridMeshKey {
    std::uint64_t vertexId = 0;
    std::uint64_t vertexVersion = 0;
    std::uint64_t indexId = 0;
    std::uint64_t indexVersion = 0;
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    bool operator==(const HybridMeshKey& o) const {
        return vertexId == o.vertexId && vertexVersion == o.vertexVersion && indexId == o.indexId &&
               indexVersion == o.indexVersion && firstIndex == o.firstIndex &&
               indexCount == o.indexCount;
    }
};

struct HybridMeshKeyHash {
    std::size_t operator()(const HybridMeshKey& k) const noexcept {
        std::uint64_t h = 14695981039346656037ull;
        auto mix = [&](std::uint64_t v) {
            h ^= v;
            h *= 1099511628211ull;
        };
        mix(k.vertexId);
        mix(k.vertexVersion);
        mix(k.indexId);
        mix(k.indexVersion);
        mix((std::uint64_t(k.firstIndex) << 32u) | k.indexCount);
        return static_cast<std::size_t>(h);
    }
};

struct HybridVertexHistory {
    std::uint64_t version = 0;
    std::uint64_t lastSeenFrame = 0;
    bool hasPrev = false;
    std::vector<float> currPositions;
    std::vector<float> prevPositions;
};

struct HybridSubsetMotion {
    graphics::Matrix4x4 prevWorld{};
    bool hasPrevWorld = false;
    std::uint64_t lastSeenFrame = 0;
    std::uint64_t motionVertexVersion = 0;
    MeshHandle motionMesh{};
};

MeshHandle UploadDynamicMotionMesh(const std::shared_ptr<const ModelReplayResource>& vertices,
                                   const std::vector<float>& prevPositions,
                                   const std::shared_ptr<const ModelReplayResource>& indices,
                                   rhi::VertexLayout layout, std::uint32_t firstIndex,
                                   std::uint32_t indexCount, std::string& reason) {
    if (!vertices || vertices->bytes.empty() || !indexCount)
        return {};
    const std::size_t stride = 32u + AdditionalVertexUvs(layout) * 16u;
    if (stride < 32u || (vertices->bytes.size() % stride) != 0u)
        return {};
    const std::size_t vcount = vertices->bytes.size() / stride;
    if (prevPositions.size() != vcount * 3u)
        return {};
    const bool indexed = indices && !indices->bytes.empty();
    const std::size_t elemSize =
        indexed && indices->indexFormat == rhi::IndexFormat::UInt32 ? 4u : 2u;
    const std::size_t available = indexed ? (indices->bytes.size() / elemSize) : vcount;
    if (firstIndex > available || indexCount > available - firstIndex)
        return {};

    std::vector<float> packedVerts;
    std::vector<std::uint32_t> packedIndices;
    packedIndices.reserve(indexCount);

    std::unordered_map<std::uint32_t, std::uint32_t> remap;
    remap.reserve(indexCount);
    for (std::uint32_t i = 0; i < indexCount; ++i) {
        std::uint32_t srcIdx = firstIndex + i;
        if (indexed) {
            srcIdx = 0u;
            std::memcpy(&srcIdx, indices->bytes.data() + std::size_t(firstIndex + i) * elemSize,
                        elemSize);
        }
        if (srcIdx >= vcount)
            return {};
        auto [it, inserted] = remap.emplace(srcIdx, static_cast<std::uint32_t>(remap.size()));
        if (inserted) {
            const std::uint8_t* vp = vertices->bytes.data() + std::size_t(srcIdx) * stride;
            float v[8]{};
            std::memcpy(v, vp, 32u);
            // Pack previous-frame local position into NORMAL for MotionVectorVS.
            v[3] = prevPositions[std::size_t(srcIdx) * 3u + 0u];
            v[4] = prevPositions[std::size_t(srcIdx) * 3u + 1u];
            v[5] = prevPositions[std::size_t(srcIdx) * 3u + 2u];
            packedVerts.insert(packedVerts.end(), v, v + 8);
        }
        packedIndices.push_back(it->second);
    }

    MeshDesc md;
    md.layout = graphics::VertexLayout::PositionNormalUv;
    md.indexFormat = graphics::IndexFormat::UInt32;
    md.vertices = {packedVerts.data(), packedVerts.size() * sizeof(float)};
    md.indices = {packedIndices.data(), packedIndices.size() * sizeof(std::uint32_t)};
    return Graphics::CreateMesh(md, reason);
}

struct HybridBridgeRuntime {
    std::mutex mutex;
    std::unique_ptr<GraphicsHost> host;
    RayProgramLibrary programs;
    RayHybridRtResources hybrid;
    RenderTextureHandle finalTarget{};
    RenderTextureHandle taaHistory{};
    std::uint32_t targetWidth = 0;
    std::uint32_t targetHeight = 0;
    std::uint32_t taaFrameIndex = 0;
    std::uint64_t motionFrameNo = 0;
    bool hasPrevCamera = false;
    graphics::Matrix4x4 prevView{};
    graphics::Matrix4x4 prevViewProj{};
    std::uint64_t cachedGeometryHash = 0;
    std::uint64_t cachedAtlasHash = 0;
    struct PackedAtlasSlot {
        std::array<float, 4> rect{0.0f, 0.0f, 1.0f, 1.0f};
        bool hasAlphaCutout = false;
        bool valid = false;
    };
    std::unordered_map<std::uint64_t, PackedAtlasSlot> cachedAtlasSlots;
    std::unordered_map<std::uint64_t, RayPTMesh> cachedStaticPieces;
    std::unordered_map<std::uint64_t, std::uint64_t> cachedStaticPieceHashes;
    std::unordered_map<std::string, CachedDiskTexture> envCache;
    std::unordered_map<std::string, TextureHandle> tex2dCache;
    std::unordered_map<std::string, TextureHandle> iesCache;
    std::unordered_map<std::uint64_t, HybridReplayTexEntry> replayTexCache;
    std::unordered_map<HybridMeshKey, MeshHandle, HybridMeshKeyHash> meshCache;
    std::unordered_map<std::uint64_t, HybridVertexHistory> motionVerts;
    std::unordered_map<std::uint64_t, HybridSubsetMotion> motionSubsets;
    bool initialized = false;
    bool unavailable = false;

    void ClearMotionLocked() {
        for (auto& kv : motionSubsets) {
            if (kv.second.motionMesh)
                Graphics::Destroy(kv.second.motionMesh);
        }
        motionSubsets.clear();
        motionVerts.clear();
        hasPrevCamera = false;
        motionFrameNo = 0;
    }

    void ClearMeshesLocked() {
        for (auto& kv : meshCache) {
            if (kv.second)
                Graphics::Destroy(kv.second);
        }
        meshCache.clear();
    }

    void ShutdownLocked() {
        if (host) {
            GraphicsHost::BindScope bind(*host);
            ClearMotionLocked();
            ClearMeshesLocked();
            for (auto& kv : replayTexCache) {
                if (kv.second.handle)
                    Graphics::Destroy(kv.second.handle);
            }
            replayTexCache.clear();
            for (auto& kv : envCache) {
                if (kv.second.handle)
                    Graphics::Destroy(kv.second.handle);
            }
            envCache.clear();
            for (auto& kv : tex2dCache) {
                if (kv.second)
                    Graphics::Destroy(kv.second);
            }
            tex2dCache.clear();
            for (auto& kv : iesCache) {
                if (kv.second)
                    Graphics::Destroy(kv.second);
            }
            iesCache.clear();
            if (finalTarget) {
                Graphics::Destroy(finalTarget);
                finalTarget = {};
            }
            if (taaHistory) {
                Graphics::Destroy(taaHistory);
                taaHistory = {};
            }
            hybrid.Release();
            programs.Shutdown();
        }
        host.reset();
        targetWidth = 0;
        targetHeight = 0;
        cachedGeometryHash = 0;
        cachedAtlasHash = 0;
        cachedAtlasSlots.clear();
        cachedStaticPieces.clear();
        cachedStaticPieceHashes.clear();
        initialized = false;
        unavailable = false;
    }

    ~HybridBridgeRuntime() { ShutdownLocked(); }
};

HybridBridgeRuntime& GetHybridBridgeRuntime() {
    static HybridBridgeRuntime rt;
    return rt;
}

std::uint64_t ComputeSceneGeometryHash(const render::SceneRenderList& sceneList,
                                       const RayConfig& cfg) {
    std::uint64_t h = 14695981039346656037ull;
    auto mixBytes = [&](const void* data, std::size_t size) {
        const auto* p = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            h ^= p[i];
            h *= 1099511628211ull;
        }
    };
    const std::uint64_t count = sceneList.draws.size();
    mixBytes(&count, sizeof(count));
    for (const auto& item : sceneList.draws) {
        if (item.vertices) {
            mixBytes(&item.vertices->key.id, sizeof(item.vertices->key.id));
            mixBytes(&item.vertices->key.version, sizeof(item.vertices->key.version));
        }
        if (item.indices) {
            mixBytes(&item.indices->key.id, sizeof(item.indices->key.id));
            mixBytes(&item.indices->key.version, sizeof(item.indices->key.version));
        }
        if (item.material.baseTexture) {
            mixBytes(&item.material.baseTexture->key.id, sizeof(item.material.baseTexture->key.id));
            mixBytes(&item.material.baseTexture->key.version,
                     sizeof(item.material.baseTexture->key.version));
        }
        mixBytes(&item.firstIndex, sizeof(item.firstIndex));
        mixBytes(&item.indexCount, sizeof(item.indexCount));
        mixBytes(item.world.data(), sizeof(item.world));
        mixBytes(item.material.diffuse.data(), sizeof(item.material.diffuse));
        mixBytes(item.material.ambient.data(), sizeof(item.material.ambient));
        mixBytes(item.material.emissive.data(), sizeof(item.material.emissive));
        mixBytes(&item.sceneSubset, sizeof(item.sceneSubset));
    }
    const std::uint64_t ovCount = cfg.materialOverrides.size();
    mixBytes(&ovCount, sizeof(ovCount));
    return h;
}

MeshHandle UploadLiveSliceMesh(const std::shared_ptr<const ModelReplayResource>& vertices,
                               const std::shared_ptr<const ModelReplayResource>& indices,
                               rhi::VertexLayout layout, std::uint32_t firstIndex,
                               std::uint32_t indexCount, std::string& reason) {
    if (!vertices || vertices->bytes.empty() || indexCount < 3u)
        return {};
    const std::size_t stride = 32u + AdditionalVertexUvs(layout) * 16u;
    const std::size_t vcount = vertices->bytes.size() / stride;
    if (vcount < 3u)
        return {};

    const bool indexed = indices && !indices->bytes.empty();
    const std::size_t elemSize =
        indexed && indices->indexFormat == rhi::IndexFormat::UInt32 ? 4u : 2u;
    const std::size_t available = indexed ? (indices->bytes.size() / elemSize) : vcount;
    if (firstIndex > available || indexCount > available - firstIndex)
        return {};

    std::vector<float> packedVerts;
    std::vector<std::uint32_t> packedIndices;
    packedIndices.reserve(indexCount);

    std::unordered_map<std::uint32_t, std::uint32_t> remap;
    remap.reserve(indexCount);
    for (std::uint32_t i = 0; i < indexCount; ++i) {
        std::uint32_t srcIdx = firstIndex + i;
        if (indexed) {
            srcIdx = 0u;
            std::memcpy(&srcIdx, indices->bytes.data() + std::size_t(firstIndex + i) * elemSize,
                        elemSize);
        }
        if (srcIdx >= vcount)
            return {};
        auto [it, inserted] = remap.emplace(srcIdx, static_cast<std::uint32_t>(remap.size()));
        if (inserted) {
            const std::uint8_t* vp = vertices->bytes.data() + std::size_t(srcIdx) * stride;
            float v[8]{};
            std::memcpy(v, vp, 32u);
            packedVerts.insert(packedVerts.end(), v, v + 8);
        }
        packedIndices.push_back(it->second);
    }

    MeshDesc md;
    md.layout = graphics::VertexLayout::PositionNormalUv;
    md.indexFormat = graphics::IndexFormat::UInt32;
    md.vertices = {packedVerts.data(), packedVerts.size() * sizeof(float)};
    md.indices = {packedIndices.data(), packedIndices.size() * sizeof(std::uint32_t)};
    return Graphics::CreateMesh(md, reason);
}

bool TryBuildRayHybridSceneFrame(const render::SceneRenderList& sceneList,
                                 const RayConfig& inConfig, RenderFrame& outFrame,
                                 std::string& reason, const ViewportDisplayBackground* display) {
    const std::uint32_t width = sceneList.camera.width;
    const std::uint32_t height = sceneList.camera.height;
    if (!width || !height || sceneList.draws.empty())
        return false;

    auto& rt = GetHybridBridgeRuntime();
    std::lock_guard<std::mutex> lock(rt.mutex);
    if (rt.unavailable)
        return false;

    if (!rt.host) {
        std::vector<GraphicsDeviceType> order;
        if (const char* pref = std::getenv("MDS_HYBRID_BACKEND")) {
            std::string p(pref);
            for (char& ch : p)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (p == "d3d11")
                order.push_back(GraphicsDeviceType::Direct3D11);
            else if (p == "d3d12")
                order.push_back(GraphicsDeviceType::Direct3D12);
            else if (p == "vulkan")
                order.push_back(GraphicsDeviceType::Vulkan);
        }
        if (order.empty()) {
            order = {GraphicsDeviceType::Vulkan, GraphicsDeviceType::Direct3D12,
                     GraphicsDeviceType::Direct3D11};
        }
        std::string hostReason;
        for (GraphicsDeviceType dev : order) {
            auto candidate = GraphicsHost::CreateOffscreen(width, height, dev, hostReason);
            if (!candidate)
                continue;
            const auto info = candidate->Info();
            if (!info.features.compute ||
                !info.QueryFormat(GraphicsFormat::Rgba16Float, FormatUsage::Render).render) {
                continue;
            }
            rt.host = std::move(candidate);
            break;
        }
        if (!rt.host) {
            rt.unavailable = true;
            return false;
        }
    }

    GraphicsHost::BindScope bind(*rt.host);
    if (!rt.initialized) {
        if (!rt.programs.Initialize(reason)) {
            rt.ShutdownLocked();
            rt.unavailable = true;
            return false;
        }
        rt.initialized = true;
    }

    if (rt.targetWidth != width || rt.targetHeight != height || !rt.finalTarget) {
        if (rt.finalTarget) {
            Graphics::Destroy(rt.finalTarget);
            rt.finalTarget = {};
        }
        if (rt.taaHistory) {
            Graphics::Destroy(rt.taaHistory);
            rt.taaHistory = {};
        }
        graphics::RenderTextureDesc td;
        td.width = width;
        td.height = height;
        td.format = GraphicsFormat::Rgba8Unorm;
        td.access = graphics::TextureAccess::ColorAttachment | graphics::TextureAccess::Sampled |
                    graphics::TextureAccess::CopySource;
        rt.finalTarget = Graphics::CreateRenderTexture(td, reason);
        if (!rt.finalTarget)
            return false;
        rt.targetWidth = width;
        rt.targetHeight = height;
    }

    const bool useTaa = inConfig.aaMode == RayAntiAliasingMode::TAA;
    if (useTaa && !rt.taaHistory) {
        graphics::RenderTextureDesc hd;
        hd.width = width;
        hd.height = height;
        hd.format = GraphicsFormat::Rgba8Unorm;
        hd.access = graphics::TextureAccess::ColorAttachment | graphics::TextureAccess::Sampled |
                    graphics::TextureAccess::CopySource;
        rt.taaHistory = Graphics::CreateRenderTexture(hd, reason);
        if (!rt.taaHistory)
            return false;
    }

    auto getCachedTex2D = [&](const std::string& rawPath) -> TextureHandle {
        if (rawPath.empty())
            return {};
        const auto resolved = ResolveRayTexturePath(rawPath, inConfig.baseDir);
        const std::string key = resolved.u8string();
        if (const auto it = rt.tex2dCache.find(key); it != rt.tex2dCache.end())
            return it->second;
        LoadedRayImage img;
        std::string err;
        if (!LoadRayTextureImage(resolved, img, err))
            return {};
        graphics::TextureDesc td;
        td.width = img.width;
        td.height = img.height;
        td.format = GraphicsFormat::Rgba8Unorm;
        const auto h = Graphics::CreateTexture(td, {img.rgba8.data(), img.rgba8.size()}, err);
        if (h)
            rt.tex2dCache[key] = h;
        return h;
    };

    auto getCachedEnv = [&](const std::string& rawPath, float& outMaxRange) -> TextureHandle {
        outMaxRange = 0.0f;
        if (rawPath.empty())
            return {};
        const auto resolved = ResolveRayTexturePath(rawPath, inConfig.baseDir);
        const std::string key = resolved.u8string();
        if (const auto it = rt.envCache.find(key); it != rt.envCache.end()) {
            outMaxRange = it->second.rgbmMaxRange;
            return it->second.handle;
        }
        LoadedRayImage img;
        std::string err;
        if (!LoadRayEnvironmentImage(resolved, img, err))
            return {};
        graphics::TextureDesc td;
        td.width = img.width;
        td.height = img.height;
        td.format = GraphicsFormat::Rgba8Unorm;
        const auto h = Graphics::CreateTexture(td, {img.rgba8.data(), img.rgba8.size()}, err);
        if (h) {
            rt.envCache[key] = CachedDiskTexture{h, img.rgbmMaxRange};
            outMaxRange = img.rgbmMaxRange;
        }
        return h;
    };

    auto getCachedIes = [&](const std::string& rawPath) -> TextureHandle {
        if (rawPath.empty())
            return {};
        const auto resolved = ResolveRayTexturePath(rawPath, inConfig.baseDir);
        const std::string key = resolved.u8string();
        if (const auto it = rt.iesCache.find(key); it != rt.iesCache.end())
            return it->second;
        LoadedRayImage img;
        std::string err;
        if (!LoadRayIesProfileImage(resolved, img, err))
            return {};
        graphics::TextureDesc td;
        td.width = img.width;
        td.height = img.height;
        td.format = GraphicsFormat::Rgba8Unorm;
        const auto h = Graphics::CreateTexture(td, {img.rgba8.data(), img.rgba8.size()}, err);
        if (h)
            rt.iesCache[key] = h;
        return h;
    };

    auto getReplayTex =
        [&](const std::shared_ptr<const ModelReplayResource>& res) -> TextureHandle {
        if (!res || !res->key.id || res->kind != ReplayResourceKind::Texture ||
            res->texture.levels.empty())
            return {};
        const auto& lvl = res->texture.levels.front();
        if (!lvl.width || !lvl.height || lvl.pixels.empty())
            return {};
        if (const auto it = rt.replayTexCache.find(res->key.id); it != rt.replayTexCache.end()) {
            if (it->second.version == res->key.version)
                return it->second.handle;
            if (it->second.handle)
                Graphics::Destroy(it->second.handle);
            rt.replayTexCache.erase(it);
        }
        graphics::TextureDesc td;
        td.width = lvl.width;
        td.height = lvl.height;
        td.format = GraphicsFormat::Rgba8Unorm;
        std::string texErr;
        const auto h = Graphics::CreateTexture(td, {lvl.pixels.data(), lvl.pixels.size()}, texErr);
        if (h)
            rt.replayTexCache[res->key.id] = HybridReplayTexEntry{res->key.version, h};
        return h;
    };

    const std::uint64_t geomHash = ComputeSceneGeometryHash(sceneList, inConfig);
    const bool rebuildGeometry = (geomHash != rt.cachedGeometryHash) || !rt.hybrid.HasGeometry();
    if (rebuildGeometry) {
        if (rt.meshCache.size() > 512u)
            rt.ClearMeshesLocked();
    }

    RaySceneInputs scene;
    scene.width = width;
    scene.height = height;
    scene.config = inConfig;
    if (!scene.config.transparentForward &&
        std::any_of(sceneList.draws.begin(), sceneList.draws.end(),
                    [](const render::SceneDrawItem& draw) { return draw.material.additive; }))
        scene.config.transparentForward = true;
    scene.camera.view = ToMat4(sceneList.camera.view);
    scene.camera.viewInverse = RayInverseRigid(scene.camera.view);
    scene.camera.proj = ToMat4(sceneList.camera.projection);
    scene.camera.nearZ = sceneList.camera.nearZ;
    scene.camera.farZ = sceneList.camera.farZ;
    scene.shadowNearZ = 1.0f;
    scene.shadowFarZ = 240.0f;
    const float p0 = std::fabs(scene.camera.proj.m[0]);
    const float p5 = std::fabs(scene.camera.proj.m[5]);
    scene.camera.tanHalfFovY = (p5 > 1e-4f) ? (1.0f / p5) : std::tan(15.0f * 3.14159265f / 180.0f);
    scene.camera.tanHalfFovX =
        (p0 > 1e-4f) ? (1.0f / p0) : (scene.camera.tanHalfFovY * (float(width) / float(height)));

    if (sceneList.light.enabled) {
        const float lx = -sceneList.light.direction[0];
        const float ly = -sceneList.light.direction[1];
        const float lz = -sceneList.light.direction[2];
        if (lx * lx + ly * ly + lz * lz > 1e-4f)
            scene.config.sunDirection = RayNormalize3({lx, ly, lz});
    }
    if (!scene.config.skyboxTexturePath.empty())
        scene.skyboxTexture = getCachedEnv(scene.config.skyboxTexturePath, scene.skyboxMaxRange);
    if (ViewportDisplayRaySkyAllowed(display, static_cast<bool>(scene.skyboxTexture),
                                     inConfig.skyColorExplicit))
        scene.displaySkyLinear = ViewportDisplayRaySkyLinear(*display);
    for (std::size_t li = 0; li < scene.config.lights.size(); ++li) {
        if (!scene.config.lights[li].iesProfilePath.empty())
            scene.lightIesTextures[li] = getCachedIes(scene.config.lights[li].iesProfilePath);
    }

    auto srgbToLinear = [](float c) {
        c = std::clamp(c, 0.0f, 1.0f);
        return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };

    const bool profileEnabled = std::getenv("MDS_HYBRID_PROFILE") != nullptr;
    const auto tFrameStart = std::chrono::steady_clock::now();
    auto msSince = [](std::chrono::steady_clock::time_point a,
                      std::chrono::steady_clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    double atlasMs = 0.0;
    double geomMs = 0.0;
    std::vector<RayPTMaterial> staticRtMaterials;
    std::vector<RayPTMaterial> dynamicRtMaterials;
    std::vector<const ModelReplayResource*> staticRtBaseTextures;
    std::vector<const ModelReplayResource*> dynamicRtBaseTextures;
    RayPTMesh staticRtMesh;
    RayPTMesh dynamicRtMesh;
    std::uint64_t staticKey = 14695981039346656037ull;
    auto mixStatic = [&](const void* data, std::size_t size) {
        const auto* p = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            staticKey ^= p[i];
            staticKey *= 1099511628211ull;
        }
    };
    std::uint64_t atlasHash = 14695981039346656037ull;
    auto mixAtlas = [&](std::uint64_t v) {
        atlasHash ^= v;
        atlasHash *= 1099511628211ull;
    };
    const std::uint64_t curMotionFrame = ++rt.motionFrameNo;

    for (const auto& item : sceneList.draws) {
        if (!item.vertices || item.vertices->bytes.empty())
            continue;
        const bool accessory = item.sceneObject >= 257;
        const float colorScale = accessory ? 10.0f : 1.0f;
        std::array<float, 4> dif{};
        std::array<float, 3> amb{};
        std::array<float, 3> spc{};
        for (int c = 0; c < 3; ++c) {
            dif[c] = std::clamp(item.material.diffuse[c] * colorScale, 0.0f, 1.0f);
            amb[c] = std::clamp(item.material.ambient[c] * colorScale, 0.0f, 1.0f);
            spc[c] = std::clamp(item.material.specular[c] * colorScale, 0.0f, 1.0f);
        }
        dif[3] = item.material.diffuse[3];
        const auto& emi = item.material.emissive;
        const float power = item.material.shininess;
        const float alpha = std::clamp(dif[3], 0.0f, 1.0f);
        if (alpha <= 0.005f)
            continue;

        const HybridMeshKey mkey{item.vertices->key.id,
                                 item.vertices->key.version,
                                 item.indices ? item.indices->key.id : 0ull,
                                 item.indices ? item.indices->key.version : 0ull,
                                 item.firstIndex,
                                 item.indexCount};
        MeshHandle meshHandle{};
        if (const auto it = rt.meshCache.find(mkey); it != rt.meshCache.end()) {
            meshHandle = it->second;
        } else {
            std::string meshErr;
            meshHandle = UploadLiveSliceMesh(item.vertices, item.indices, item.vertexLayout,
                                             item.firstIndex, item.indexCount, meshErr);
            if (!meshHandle)
                continue;
            rt.meshCache[mkey] = meshHandle;
        }

        RayMeshDraw md;
        md.mesh = meshHandle;
        md.world = ToMat4(item.world);
        {
            const std::uint64_t vId = item.vertices->key.id;
            const std::uint64_t vVer = item.vertices->key.version;
            const std::size_t stride = 32u + AdditionalVertexUvs(item.vertexLayout) * 16u;
            if (vId != 0ull && stride >= 32u && (item.vertices->bytes.size() % stride) == 0u) {
                const std::size_t vcount = item.vertices->bytes.size() / stride;
                auto& vh = rt.motionVerts[vId];
                if (vh.lastSeenFrame != curMotionFrame) {
                    if (vh.version != vVer || vh.currPositions.size() != vcount * 3u) {
                        const bool sameCount =
                            (vh.currPositions.size() == vcount * 3u) && (vh.lastSeenFrame != 0ull);
                        if (sameCount) {
                            vh.prevPositions.swap(vh.currPositions);
                            vh.hasPrev = true;
                        } else {
                            vh.prevPositions.clear();
                            vh.hasPrev = false;
                        }
                        vh.currPositions.resize(vcount * 3u);
                        for (std::size_t vi = 0; vi < vcount; ++vi) {
                            std::memcpy(vh.currPositions.data() + vi * 3u,
                                        item.vertices->bytes.data() + vi * stride,
                                        3u * sizeof(float));
                        }
                        vh.version = vVer;
                    } else {
                        vh.hasPrev = false;
                    }
                    vh.lastSeenFrame = curMotionFrame;
                }

                const std::uint64_t skey = (std::uint64_t(item.sceneObject) << 32u) |
                                           static_cast<std::uint32_t>(item.sceneSubset);
                auto& sm = rt.motionSubsets[skey];
                md.hasPrevWorld = sm.hasPrevWorld;
                md.prevWorld = sm.hasPrevWorld ? sm.prevWorld : md.world;
                if (vh.hasPrev && !vh.prevPositions.empty()) {
                    if (!sm.motionMesh || sm.motionVertexVersion != vVer) {
                        if (sm.motionMesh) {
                            Graphics::Destroy(sm.motionMesh);
                            sm.motionMesh = {};
                        }
                        std::string mvErr;
                        sm.motionMesh = UploadDynamicMotionMesh(
                            item.vertices, vh.prevPositions, item.indices, item.vertexLayout,
                            item.firstIndex, item.indexCount, mvErr);
                        sm.motionVertexVersion = vVer;
                    }
                    md.motionMesh = sm.motionMesh;
                } else if (sm.motionMesh) {
                    Graphics::Destroy(sm.motionMesh);
                    sm.motionMesh = {};
                    sm.motionVertexVersion = 0u;
                }
                sm.prevWorld = md.world;
                sm.hasPrevWorld = true;
                sm.lastSeenFrame = curMotionFrame;
            }
        }
        if (!accessory && item.material.drawsOutline && item.outlineVertices &&
            !item.outlineVertices->bytes.empty()) {
            const HybridMeshKey okey{item.outlineVertices->key.id,
                                     item.outlineVertices->key.version,
                                     item.indices ? item.indices->key.id : 0ull,
                                     item.indices ? item.indices->key.version : 0ull,
                                     item.firstIndex,
                                     item.indexCount};
            MeshHandle outlineMesh{};
            if (const auto it = rt.meshCache.find(okey); it != rt.meshCache.end()) {
                outlineMesh = it->second;
            } else {
                std::string outErr;
                outlineMesh =
                    UploadLiveSliceMesh(item.outlineVertices, item.indices, item.vertexLayout,
                                        item.firstIndex, item.indexCount, outErr);
                if (outlineMesh)
                    rt.meshCache[okey] = outlineMesh;
            }
            if (outlineMesh)
                md.outlineMesh = outlineMesh;
        }
        if (item.material.baseTexture)
            md.albedoTexture = getReplayTex(item.material.baseTexture);

        md.material.albedo = {std::clamp(dif[0] + amb[0] * 0.5f, 0.0f, 1.0f),
                              std::clamp(dif[1] + amb[1] * 0.5f, 0.0f, 1.0f),
                              std::clamp(dif[2] + amb[2] * 0.5f, 0.0f, 1.0f), alpha};
        const float specLum = 0.299f * spc[0] + 0.587f * spc[1] + 0.114f * spc[2];
        const float smoothFromPow =
            std::clamp(0.22f + 0.095f * std::log2((std::max)(power, 1.0f)), 0.18f, 0.88f);
        md.material.smoothness =
            std::clamp(smoothFromPow * (0.75f + 0.35f * specLum), 0.15f, 0.90f);
        md.material.metalness = (specLum > 0.45f && power >= 18.0f)
                                    ? std::clamp((specLum - 0.45f) * 0.75f, 0.0f, 0.60f)
                                    : 0.0f;
        md.material.specularF0 = {0.04f, 0.04f, 0.04f};
        md.material.ssaoVisibility = 1.0f;
        md.material.doubleSided = item.material.doubleSided;
        md.additive = item.material.additive;
        md.transparent = (alpha < 0.99f) || md.additive;
        md.material.castShadow = !md.additive;
        md.material.drawOutline = scene.config.enableOutline && !md.additive && (alpha >= 0.99f) &&
                                  (accessory || item.material.drawsOutline);
        if (md.material.drawOutline) {
            if (accessory || !item.material.drawsOutline) {
                md.material.outlineColor = scene.config.outlineColor;
                md.material.outlineWidth = scene.config.outlineWidth;
                md.material.outlineOpacity = scene.config.outlineOpacity;
            } else {
                md.material.outlineColor = {item.material.outlineColor[0],
                                            item.material.outlineColor[1],
                                            item.material.outlineColor[2]};
                md.material.outlineOpacity = item.material.outlineColor[3];
                md.material.outlineWidth = md.outlineMesh ? 0.0f : scene.config.outlineWidth;
            }
        }

        const float emiLum = 0.299f * emi[0] + 0.587f * emi[1] + 0.114f * emi[2];
        const float difLum = 0.299f * dif[0] + 0.587f * dif[1] + 0.114f * dif[2];
        if (md.transparent && !md.additive) {
            md.material.shadingModel = RayShadingModel::Default;
            if ((specLum > 0.35f && power >= 15.0f) || (accessory && alpha <= 0.6f)) {
                md.material.shadingModel = RayShadingModel::Glass;
                md.material.customDataA = 0.35f;
                md.material.specularF0 = {0.06f, 0.06f, 0.06f};
            }
        } else if ((emiLum > 0.75f && specLum < 0.25f) ||
                   (accessory && emiLum > 0.1f && difLum < 0.05f)) {
            md.material.shadingModel = RayShadingModel::Emissive;
            const float emiMax = (std::max)({emi[0], emi[1], emi[2], 1.0f});
            md.material.emissiveIntensity = (accessory && difLum < 0.05f)
                                                ? std::clamp(emiLum * 2.5f, 0.5f, 4.0f)
                                                : std::clamp(emiLum * 0.6f, 0.2f, 2.0f);
            md.material.customDataB = {emi[0] / emiMax, emi[1] / emiMax, emi[2] / emiMax};
        } else if (!md.additive && dif[0] > dif[2] + 0.06f && dif[0] >= 0.75f && dif[1] >= 0.55f &&
                   dif[2] >= 0.40f && power <= 15.0f) {
            md.material.shadingModel = RayShadingModel::Skin;
            md.material.customDataA = 0.45f;
            md.material.customDataB = {0.95f, 0.45f, 0.32f};
            md.material.smoothness = (std::min)(md.material.smoothness, 0.40f);
        } else {
            md.material.shadingModel = RayShadingModel::Default;
        }
        if (!md.transparent && accessory)
            md.material.metalness = std::clamp((specLum - 0.15f) * 1.3f, 0.0f, 1.0f);

        auto applyOverride = [&](const RayMaterialOverride& ov) {
            if (ov.shadingModel)
                md.material.shadingModel = *ov.shadingModel;
            if (ov.albedo) {
                md.material.albedo[0] = (*ov.albedo)[0];
                md.material.albedo[1] = (*ov.albedo)[1];
                md.material.albedo[2] = (*ov.albedo)[2];
            }
            if (ov.smoothness)
                md.material.smoothness = std::clamp(*ov.smoothness, 0.0f, 1.0f);
            if (ov.metalness)
                md.material.metalness = std::clamp(*ov.metalness, 0.0f, 1.0f);
            if (ov.emissiveIntensity)
                md.material.emissiveIntensity = (std::max)(*ov.emissiveIntensity, 0.0f);
            if (ov.normalScale)
                md.material.normalScale = *ov.normalScale;
            if (ov.parallaxScale)
                md.material.parallaxScale = *ov.parallaxScale;
            if (!ov.normalMapPath.empty())
                md.normalTexture = getCachedTex2D(ov.normalMapPath);
            if (!ov.roughnessMapPath.empty())
                md.roughnessTexture = getCachedTex2D(ov.roughnessMapPath);
            if (!ov.metallicMapPath.empty())
                md.metallicTexture = getCachedTex2D(ov.metallicMapPath);
            if (!ov.aoMapPath.empty())
                md.aoTexture = getCachedTex2D(ov.aoMapPath);
            if (!ov.emissiveMapPath.empty())
                md.emissiveTexture = getCachedTex2D(ov.emissiveMapPath);
            if (!ov.heightMapPath.empty())
                md.heightTexture = getCachedTex2D(ov.heightMapPath);
        };
        if (!scene.config.materialOverrides.empty()) {
            if (const auto itAll = scene.config.materialOverrides.find("*");
                itAll != scene.config.materialOverrides.end())
                applyOverride(itAll->second);
            if (item.sceneSubset >= 0) {
                if (const auto itSub =
                        scene.config.materialOverrides.find(std::to_string(item.sceneSubset));
                    itSub != scene.config.materialOverrides.end())
                    applyOverride(itSub->second);
            }
        }

        // Keep RT geometry/materials synchronized with resolved PBR & override values.
        if (rebuildGeometry && !md.additive && alpha >= 0.05f) {
            RayPTMaterial ptm;
            ptm.albedo = {srgbToLinear(md.material.albedo[0]), srgbToLinear(md.material.albedo[1]),
                          srgbToLinear(md.material.albedo[2])};
            if (md.material.shadingModel == RayShadingModel::Emissive) {
                ptm.emission = {emi[0], emi[1], emi[2]};
                const float emiMax = (std::max)({emi[0], emi[1], emi[2], 1.0f});
                ptm.emissionScale = md.material.emissiveIntensity / emiMax;
                if (ptm.emission[0] + ptm.emission[1] + ptm.emission[2] <= 1e-4f) {
                    ptm.emission = ptm.albedo;
                    ptm.emissionScale = md.material.emissiveIntensity;
                }
            } else if (accessory) {
                // Only .x accessories carry true self-emission in `item.material.emissive`.
                // PMD/PMX models store ambient color there and must not glow in SurfelGI/SSR-PT.
                ptm.emission = {srgbToLinear(emi[0]), srgbToLinear(emi[1]), srgbToLinear(emi[2])};
            }
            ptm.opacity = alpha;
            ptm.alphaCutout = (alpha < 0.99f);
            if (item.material.baseTexture) {
                mixAtlas(item.material.baseTexture->key.id);
                mixAtlas(item.material.baseTexture->key.version);
            }
            const bool isStatic = accessory;
            auto& dstMesh = isStatic ? staticRtMesh : dynamicRtMesh;
            auto& dstMats = isStatic ? staticRtMaterials : dynamicRtMaterials;
            auto& dstTexs = isStatic ? staticRtBaseTextures : dynamicRtBaseTextures;
            const std::uint32_t matIdx = static_cast<std::uint32_t>(dstMats.size());
            dstMats.push_back(ptm);
            dstTexs.push_back(item.material.baseTexture.get());

            const std::uint64_t pieceKey = (std::uint64_t(item.sceneObject) << 32u) |
                                           static_cast<std::uint32_t>(item.sceneSubset);
            const std::uint64_t pieceHash = [&]() {
                std::uint64_t ph = 14695981039346656037ull;
                auto mixP = [&](const void* data, std::size_t sz) {
                    const auto* bp = static_cast<const std::uint8_t*>(data);
                    for (std::size_t i = 0; i < sz; ++i) {
                        ph ^= bp[i];
                        ph *= 1099511628211ull;
                    }
                };
                if (item.vertices) {
                    mixP(&item.vertices->key.id, sizeof(item.vertices->key.id));
                    mixP(&item.vertices->key.version, sizeof(item.vertices->key.version));
                }
                if (item.indices) {
                    mixP(&item.indices->key.id, sizeof(item.indices->key.id));
                    mixP(&item.indices->key.version, sizeof(item.indices->key.version));
                }
                mixP(&item.firstIndex, sizeof(item.firstIndex));
                mixP(&item.indexCount, sizeof(item.indexCount));
                mixP(item.world.data(), sizeof(item.world));
                return ph;
            }();
            if (isStatic) {
                mixStatic(&pieceKey, sizeof(pieceKey));
                mixStatic(&pieceHash, sizeof(pieceHash));
                mixStatic(ptm.albedo.data(), sizeof(ptm.albedo));
                mixStatic(ptm.emission.data(), sizeof(ptm.emission));
                mixStatic(&ptm.emissionScale, sizeof(ptm.emissionScale));
                mixStatic(&ptm.opacity, sizeof(ptm.opacity));
            }

            const RayPTMesh* piecePtr = nullptr;
            RayPTMesh freshPiece;
            if (isStatic) {
                const auto hIt = rt.cachedStaticPieceHashes.find(pieceKey);
                const auto mIt = rt.cachedStaticPieces.find(pieceKey);
                if (hIt != rt.cachedStaticPieceHashes.end() && hIt->second == pieceHash &&
                    mIt != rt.cachedStaticPieces.end()) {
                    piecePtr = &mIt->second;
                } else {
                    render::SceneRenderList singleItemList;
                    singleItemList.draws.push_back(item);
                    if (ExtractRayPTMeshFromSceneRenderList(singleItemList, freshPiece, nullptr)) {
                        rt.cachedStaticPieceHashes[pieceKey] = pieceHash;
                        rt.cachedStaticPieces[pieceKey] = std::move(freshPiece);
                        piecePtr = &rt.cachedStaticPieces[pieceKey];
                    }
                }
            } else {
                render::SceneRenderList singleItemList;
                singleItemList.draws.push_back(item);
                if (ExtractRayPTMeshFromSceneRenderList(singleItemList, freshPiece, nullptr))
                    piecePtr = &freshPiece;
            }

            if (piecePtr && !piecePtr->indices.empty()) {
                const std::uint32_t baseV =
                    static_cast<std::uint32_t>(dstMesh.positions.size() / 3u);
                dstMesh.positions.insert(dstMesh.positions.end(), piecePtr->positions.begin(),
                                         piecePtr->positions.end());
                dstMesh.normals.insert(dstMesh.normals.end(), piecePtr->normals.begin(),
                                       piecePtr->normals.end());
                dstMesh.uvs.insert(dstMesh.uvs.end(), piecePtr->uvs.begin(), piecePtr->uvs.end());
                for (std::uint32_t idx : piecePtr->indices)
                    dstMesh.indices.push_back(baseV + idx);
                const std::size_t pieceTris = piecePtr->indices.size() / 3u;
                dstMesh.triangleMaterial.insert(dstMesh.triangleMaterial.end(), pieceTris, matIdx);
            }
        }

        scene.draws.push_back(std::move(md));
    }

    for (auto it = rt.motionSubsets.begin(); it != rt.motionSubsets.end();) {
        if (it->second.lastSeenFrame != curMotionFrame) {
            if (it->second.motionMesh)
                Graphics::Destroy(it->second.motionMesh);
            it = rt.motionSubsets.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = rt.motionVerts.begin(); it != rt.motionVerts.end();) {
        if (it->second.lastSeenFrame != curMotionFrame)
            it = rt.motionVerts.erase(it);
        else
            ++it;
    }

    if (rebuildGeometry) {
        if (staticRtMesh.indices.empty() && dynamicRtMesh.indices.empty())
            return false;

        const auto tAtlas0 = std::chrono::steady_clock::now();
        const bool atlasChanged = (atlasHash != rt.cachedAtlasHash) || !rt.hybrid.HasAlbedoAtlas();
        if (atlasChanged) {
            constexpr std::uint32_t kMaxTexDim = 256u;
            constexpr std::uint32_t kAtlasDim = 2048u;
            rt.cachedAtlasSlots.clear();
            std::vector<const ModelReplayResource*> uniqueTextures;
            auto gatherTex = [&](const std::vector<const ModelReplayResource*>& texList) {
                for (const auto* tex : texList) {
                    if (!tex || !tex->key.id || tex->kind != ReplayResourceKind::Texture ||
                        tex->texture.levels.empty())
                        continue;
                    const auto& lvl = tex->texture.levels.front();
                    if (!lvl.width || !lvl.height ||
                        lvl.pixels.size() < std::size_t(lvl.width) * lvl.height * 4u)
                        continue;
                    if (rt.cachedAtlasSlots
                            .emplace(tex->key.id, HybridBridgeRuntime::PackedAtlasSlot{})
                            .second)
                        uniqueTextures.push_back(tex);
                }
            };
            gatherTex(staticRtBaseTextures);
            gatherTex(dynamicRtBaseTextures);
            if (!uniqueTextures.empty()) {
                std::vector<std::uint8_t> atlasRgba(std::size_t(kAtlasDim) * kAtlasDim * 4u, 255u);
                std::uint32_t cursorX = 0u;
                std::uint32_t cursorY = 0u;
                std::uint32_t shelfH = 0u;
                bool anyPacked = false;
                for (const auto* tex : uniqueTextures) {
                    const auto& lvl = tex->texture.levels.front();
                    const std::uint32_t scale =
                        (std::max)(1u, (std::max)(lvl.width, lvl.height) / kMaxTexDim);
                    const std::uint32_t tw = (std::max)(1u, lvl.width / scale);
                    const std::uint32_t th = (std::max)(1u, lvl.height / scale);
                    const std::uint32_t padW = tw + 2u;
                    const std::uint32_t padH = th + 2u;
                    if (cursorX + padW > kAtlasDim) {
                        cursorX = 0u;
                        cursorY += shelfH;
                        shelfH = 0u;
                    }
                    if (cursorY + padH > kAtlasDim)
                        continue;
                    bool hasTransparent = false;
                    for (std::uint32_t y = 0u; y < padH; ++y) {
                        const std::uint32_t wy = (y + th - 1u) % th;
                        const std::uint32_t sy = (std::min)(lvl.height - 1u, wy * scale);
                        for (std::uint32_t x = 0u; x < padW; ++x) {
                            const std::uint32_t wx = (x + tw - 1u) % tw;
                            const std::uint32_t sx = (std::min)(lvl.width - 1u, wx * scale);
                            const std::size_t src = (std::size_t(sy) * lvl.width + sx) * 4u;
                            const std::size_t dst =
                                (std::size_t(cursorY + y) * kAtlasDim + (cursorX + x)) * 4u;
                            atlasRgba[dst + 0u] = lvl.pixels[src + 0u];
                            atlasRgba[dst + 1u] = lvl.pixels[src + 1u];
                            atlasRgba[dst + 2u] = lvl.pixels[src + 2u];
                            atlasRgba[dst + 3u] = lvl.pixels[src + 3u];
                            if (lvl.pixels[src + 3u] < 245u)
                                hasTransparent = true;
                        }
                    }
                    auto& slot = rt.cachedAtlasSlots[tex->key.id];
                    slot.rect = {float(cursorX + 1u) / float(kAtlasDim),
                                 float(cursorY + 1u) / float(kAtlasDim),
                                 float(tw) / float(kAtlasDim), float(th) / float(kAtlasDim)};
                    slot.hasAlphaCutout = hasTransparent;
                    slot.valid = true;
                    cursorX += padW;
                    shelfH = (std::max)(shelfH, padH);
                    anyPacked = true;
                }
                if (anyPacked)
                    rt.hybrid.SetAlbedoAtlas(std::move(atlasRgba), kAtlasDim, kAtlasDim);
                else
                    rt.hybrid.ClearAlbedoAtlas();
            } else {
                rt.hybrid.ClearAlbedoAtlas();
            }
            rt.cachedAtlasHash = atlasHash;
        }
        auto applyAtlasSlots = [&](std::vector<RayPTMaterial>& mats,
                                   const std::vector<const ModelReplayResource*>& texs) {
            for (std::size_t mi = 0; mi < mats.size(); ++mi) {
                const auto* tex = texs[mi];
                if (!tex)
                    continue;
                if (const auto it = rt.cachedAtlasSlots.find(tex->key.id);
                    it != rt.cachedAtlasSlots.end() && it->second.valid) {
                    mats[mi].atlas = true;
                    mats[mi].atlasRect = it->second.rect;
                    if (it->second.hasAlphaCutout)
                        mats[mi].alphaCutout = true;
                }
            }
        };
        applyAtlasSlots(staticRtMaterials, staticRtBaseTextures);
        applyAtlasSlots(dynamicRtMaterials, dynamicRtBaseTextures);
        const auto tGeom0 = std::chrono::steady_clock::now();
        atlasMs = msSince(tAtlas0, tGeom0);

        std::string geomErr;
        if (!rt.hybrid.BuildGeometrySplit(staticRtMesh, staticRtMaterials, staticKey, dynamicRtMesh,
                                          dynamicRtMaterials, atlasChanged, geomErr,
                                          RayPTTraversal::Auto)) {
            return false;
        }
        geomMs = msSince(tGeom0, std::chrono::steady_clock::now());
        rt.cachedGeometryHash = geomHash;
    }

    if (useTaa) {
        const auto jitterUv = RayHaltonJitterUv(rt.taaFrameIndex++, width, height);
        scene.taaJitterUv = jitterUv;
        scene.camera.proj = RayApplyProjectionJitter(scene.camera.proj, jitterUv);
    }
    scene.hasPrevCamera = rt.hasPrevCamera;
    scene.prevView = rt.hasPrevCamera ? rt.prevView : scene.camera.view;
    scene.prevViewProj = rt.hasPrevCamera ? rt.prevViewProj
                                          : RayMultiplyMatrix(scene.camera.view, scene.camera.proj);

    const auto tGraph0 = std::chrono::steady_clock::now();
    RenderGraphOptions graphOpts;
    graphOpts.allowPassCulling = true;
    graphOpts.nativePassBatching = false;
    RenderGraph graph(*rt.host, graphOpts);
    if (!graph.Begin(reason))
        return false;

    RayGraphHandles handles;
    RayPipelineImports imports;
    imports.finalOutput = rt.finalTarget;
    imports.hybrid = &rt.hybrid;
    if (useTaa)
        imports.aaHistory = rt.taaHistory;
    if (!BuildRayPipelineGraph(graph, rt.programs, scene, handles, imports))
        return false;

    if (useTaa && handles.aaHistory) {
        auto copyPass = graph.AddPass("RayTAAHistoryStorePass");
        copyPass.ReadTexture(handles.finalAa);
        copyPass.UseColorBuffer(handles.aaHistory, 0, LoadOp::Clear, StoreOp::Store,
                                Color{0, 0, 0, 1});
        copyPass.AllowPassCulling(false);
        const auto finalHandle = handles.finalAa;
        const auto* libPtr = &rt.programs;
        copyPass.SetRenderFunc([finalHandle, libPtr, width, height](RenderGraphContext& ctx) {
            auto& cmd = ctx.Commands();
            cmd.SetViewport(Viewport{0, 0, width, height, 0.0f, 1.0f});
            cmd.SetTexture(0, ctx.ResolveSampled(finalHandle));
            cmd.DrawMesh(libPtr->FullscreenMesh(), RayIdentityMatrix(), libPtr->CopyMat());
        });
    }

    if (!graph.End(reason))
        return false;

    const auto tExec0 = std::chrono::steady_clock::now();
    GraphicsFence fence;
    const auto exec = graph.Execute(&fence, &reason);
    if (!exec)
        return false;
    if (fence.IsValid() && !fence.Wait(15000)) {
        reason = "ray_hybrid_fence_timeout";
        return false;
    }
    rt.hybrid.CommitFrame();
    rt.prevView = scene.camera.view;
    rt.prevViewProj = RayMultiplyMatrix(scene.camera.view, scene.camera.proj);
    rt.hasPrevCamera = true;

    const auto tRead0 = std::chrono::steady_clock::now();
    RenderTargetReadback rb;
    if (!rt.host->ReadTarget(rt.finalTarget, rb, reason))
        return false;
    if (profileEnabled) {
        const auto tEnd = std::chrono::steady_clock::now();
        std::fprintf(stderr,
                     "[hybrid-profile] mode=%s half=%d slice=%u atlas=%.1fms geom=%.1fms "
                     "graph=%.1fms exec=%.1fms read=%.1fms total=%.1fms\n",
                     rt.hybrid.UsesRayQuery() ? "RayQuery" : "ComputeBVH",
                     scene.config.hybridHalfRes ? 1 : 0, scene.config.hybridSurfelTimeSlice,
                     atlasMs, geomMs, msSince(tGraph0, tExec0), msSince(tExec0, tRead0),
                     msSince(tRead0, tEnd), msSince(tFrameStart, tEnd));
    }

    RenderFrame compiled;
    compiled.source = sceneList.source;
    compiled.finalColor = 1u;
    FrameTarget target;
    target.id = 1u;
    target.description = {width, height, rhi::TextureFormat::Rgba8,
                          rhi::TextureAccess::ColorAttachment | rhi::TextureAccess::CopySource |
                              rhi::TextureAccess::Sampled};
    compiled.targets.push_back(target);

    static std::atomic<std::uint64_t> uploadVersion{1u};
    ModelReplayResource upload;
    upload.key = {0x9200000000000001ull, uploadVersion.fetch_add(1u, std::memory_order_relaxed)};
    upload.kind = ReplayResourceKind::Texture;
    RgbaImage img;
    img.width = width;
    img.height = height;
    img.pixels = std::move(rb.bytes);
    img.pixels.Seal();
    upload.texture.levels.push_back(std::move(img));

    FrameCopy copy{};
    copy.source = upload.key;
    copy.destination = compiled.finalColor;
    compiled.resources.push_back(std::move(upload));

    FramePass copyPass;
    copyPass.name = "ray_hybrid_rt";
    copyPass.copy = std::move(copy);
    compiled.passes.push_back(std::move(copyPass));

    if (!sceneList.groundGrid.lineDraws.empty()) {
        for (const auto& res : sceneList.groundGrid.resources) {
            const bool exists =
                std::any_of(compiled.resources.begin(), compiled.resources.end(),
                            [&](const ModelReplayResource& r) { return r.key.id == res->key.id; });
            if (!exists)
                compiled.resources.push_back(*res);
        }
        FramePass p;
        p.name = "ray_ground_grid";
        p.color = FrameAttachment{1u, AttachmentLoad::Load, AttachmentStore::Store, {0, 0, 0, 1}};
        p.draws = sceneList.groundGrid.lineDraws;
        for (auto& d : p.draws) {
            d.pipeline.raster.depthTest = false;
            d.pipeline.raster.depthWrite = false;
        }
        compiled.passes.push_back(std::move(p));
    }

    const auto valid = ValidateRenderFrame(compiled);
    if (!valid) {
        reason = "ray_hybrid_frame_invalid: " + valid.reason;
        return false;
    }

    outFrame = std::move(compiled);
    reason.clear();
    return true;
}

} // namespace

void ResetRayHybridBridge() {
    auto& rt = GetHybridBridgeRuntime();
    std::lock_guard<std::mutex> lock(rt.mutex);
    rt.ShutdownLocked();
}

bool SupportsRayDefault(const render::SceneRenderList& sceneList) {
    for (const auto& draw : sceneList.draws) {
        if (draw.material.materialTintMorphs)
            return false;
        // Additive accessories are shaded as premultiplied additive layers by
        // the forward transparent pass. An additive MMD model material needs
        // the native second pass (normal + add) that the Ray path does not
        // split, so those scenes keep the legacy pixels.
        if (draw.material.additive && draw.sceneObject < 257u)
            return false;
    }
    return true;
}

std::string RayDefaultUnavailableReason(const render::SceneRenderList& sceneList,
                                        const RayDefaultPathInputs& inputs) {
    if (inputs.wireframe)
        return "wireframe";
    if (inputs.mmeEffects)
        return "mme-effects";
    if (inputs.transparentModels)
        return "transparent-models";
    if (inputs.backgroundVideo)
        return "background-video";
    if (inputs.backgroundPicture)
        return "background-picture";
    if (!inputs.pipelineSupported)
        return "ray-pipeline-unsupported";
    if (!SupportsRayDefault(sceneList))
        return "scene-materials-unsupported";
    return {};
}

SceneRenderPath ResolveSceneRenderPath(const SceneDisplayOptions& display) {
    if (const char* env = std::getenv("MDS_RENDER_PATH")) {
        std::string v(env);
        for (char& ch : v)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (v == "raytracing-gpu")
            return SceneRenderPath::RayTracingGpu;
        if (v == "raytracing" || v == "raytracing-cpu")
            return SceneRenderPath::RayTracing;
        if (v == "legacy" || v == "toon" || v == "mmd")
            return SceneRenderPath::Legacy;
        if (v == "ray" || v == "raydefault" || v == "default")
            return SceneRenderPath::RayDefault;
    }
    return display.renderPath;
}

RayConfig ResolveRayConfig(const SceneDisplayOptions& display,
                           const std::filesystem::path& sceneHintPath) {
    RayConfig cfg;
    if (!display.rayConfigPath.empty()) {
        LoadRayConfigFile(std::filesystem::u8path(display.rayConfigPath), cfg);
    } else if (const char* env = std::getenv("MDS_RAY_CONFIG");
               env && *env && LoadRayConfigFile(std::filesystem::u8path(env), cfg)) {
        // Loaded from MDS_RAY_CONFIG.
    } else {
        LoadRayConfigForScene(sceneHintPath, cfg);
    }
    if (display.hybridRt.overrideActive) {
        cfg.hybridRtEnabled = display.hybridRt.enabled;
        cfg.hybridRtShadows = display.hybridRt.rtShadows;
        cfg.hybridRtao = display.hybridRt.rtao;
        cfg.hybridSurfelGi = display.hybridRt.surfelGi;
        cfg.hybridSsrPtFallback = display.hybridRt.ssrPtFallback;
        cfg.hybridSvgf = display.hybridRt.svgf;
        if (cfg.hybridRtEnabled && cfg.hybridSsrPtFallback)
            cfg.enableSSR = true;
    }
    return cfg;
}

bool BuildRaySceneFrame(const render::SceneRenderList& sceneList, const RayConfig& inConfig,
                        RenderFrame& outFrame, std::string& reason, bool* reusedSchedule,
                        const HiZDispatch& hiz, const ViewportDisplayBackground* display) {
    if (reusedSchedule)
        *reusedSchedule = false;
    const std::uint32_t width = sceneList.camera.width;
    const std::uint32_t height = sceneList.camera.height;
    if (!width || !height) {
        reason = "ray_scene_invalid_extent";
        return false;
    }

    if (WantsHybridRt(inConfig)) {
        std::string hybridReason;
        if (TryBuildRayHybridSceneFrame(sceneList, inConfig, outFrame, hybridReason, display)) {
            reason.clear();
            return true;
        }
        if (std::getenv("MDS_HYBRID_DEBUG"))
            std::fprintf(stderr, "ray_hybrid fallback: %s\n", hybridReason.c_str());
        // Automatic fallback to pure-raster Ray-MMD when Compute is unavailable or empty scene.
    }

    auto& bridge = GetBridgeRuntime();
    std::lock_guard<std::mutex> lock(bridge.mutex);

    auto scope = bridge.compiler.Activate();
    if (!bridge.initialized) {
        if (!bridge.programs.Initialize(reason))
            return false;
        bridge.initialized = true;
    }

    std::vector<MeshHandle> importedMeshes;
    std::vector<TextureHandle> importedTextures;
    std::unordered_map<std::uint64_t, TextureHandle> textureMap;
    RenderTextureHandle importedMainDepth{};
    RenderTextureHandle importedTaaHistory{};

    struct HandleCleanup {
        std::vector<MeshHandle>& meshes;
        std::vector<TextureHandle>& textures;
        RenderTextureHandle& depth;
        RenderTextureHandle& taaHistory;
        ~HandleCleanup() {
            for (auto m : meshes)
                Graphics::Destroy(m);
            for (auto t : textures)
                Graphics::Destroy(t);
            if (depth)
                Graphics::Destroy(depth);
            if (taaHistory)
                Graphics::Destroy(taaHistory);
        }
    } cleanup{importedMeshes, importedTextures, importedMainDepth, importedTaaHistory};

    auto getCachedTex2D = [&](const std::string& rawPath) -> TextureHandle {
        if (rawPath.empty())
            return {};
        const auto resolved = ResolveRayTexturePath(rawPath, inConfig.baseDir);
        const std::string key = resolved.u8string();
        if (const auto it = bridge.tex2dCache.find(key); it != bridge.tex2dCache.end())
            return it->second;
        LoadedRayImage img;
        std::string err;
        if (!LoadRayTextureImage(resolved, img, err))
            return {};
        graphics::TextureDesc td;
        td.width = img.width;
        td.height = img.height;
        td.format = GraphicsFormat::Rgba8Unorm;
        const auto h = Graphics::CreateTexture(td, {img.rgba8.data(), img.rgba8.size()}, err);
        if (h)
            bridge.tex2dCache[key] = h;
        return h;
    };

    auto getCachedEnv = [&](const std::string& rawPath, float& outMaxRange) -> TextureHandle {
        outMaxRange = 0.0f;
        if (rawPath.empty())
            return {};
        const auto resolved = ResolveRayTexturePath(rawPath, inConfig.baseDir);
        const std::string key = resolved.u8string();
        if (const auto it = bridge.envCache.find(key); it != bridge.envCache.end()) {
            outMaxRange = it->second.rgbmMaxRange;
            return it->second.handle;
        }
        LoadedRayImage img;
        std::string err;
        if (!LoadRayEnvironmentImage(resolved, img, err))
            return {};
        graphics::TextureDesc td;
        td.width = img.width;
        td.height = img.height;
        td.format = GraphicsFormat::Rgba8Unorm;
        const auto h = Graphics::CreateTexture(td, {img.rgba8.data(), img.rgba8.size()}, err);
        if (h) {
            bridge.envCache[key] = CachedDiskTexture{h, img.rgbmMaxRange};
            outMaxRange = img.rgbmMaxRange;
        }
        return h;
    };

    auto getCachedIes = [&](const std::string& rawPath) -> TextureHandle {
        if (rawPath.empty())
            return {};
        const auto resolved = ResolveRayTexturePath(rawPath, inConfig.baseDir);
        const std::string key = resolved.u8string();
        if (const auto it = bridge.iesCache.find(key); it != bridge.iesCache.end())
            return it->second;
        LoadedRayImage img;
        std::string err;
        if (!LoadRayIesProfileImage(resolved, img, err))
            return {};
        graphics::TextureDesc td;
        td.width = img.width;
        td.height = img.height;
        td.format = GraphicsFormat::Rgba8Unorm;
        const auto h = Graphics::CreateTexture(td, {img.rgba8.data(), img.rgba8.size()}, err);
        if (h)
            bridge.iesCache[key] = h;
        return h;
    };

    auto importTex = [&](const std::shared_ptr<const ModelReplayResource>& res) -> TextureHandle {
        if (!res || !res->key.id || res->kind != ReplayResourceKind::Texture)
            return {};
        if (const auto it = textureMap.find(res->key.id); it != textureMap.end())
            return it->second;
        std::string texReason;
        const auto h = bridge.compiler.ImportExternalTexture(res, texReason);
        if (h) {
            textureMap[res->key.id] = h;
            importedTextures.push_back(h);
        }
        return h;
    };

    RaySceneInputs scene;
    scene.width = width;
    scene.height = height;
    scene.config = inConfig;
    // Additive layers are resolved by the forward transparent pass; the
    // single-layer deferred alpha path cannot express them.
    if (!scene.config.transparentForward &&
        std::any_of(sceneList.draws.begin(), sceneList.draws.end(),
                    [](const render::SceneDrawItem& draw) { return draw.material.additive; }))
        scene.config.transparentForward = true;
    scene.camera.view = ToMat4(sceneList.camera.view);
    scene.camera.viewInverse = RayInverseRigid(scene.camera.view);
    scene.camera.proj = ToMat4(sceneList.camera.projection);
    scene.camera.nearZ = sceneList.camera.nearZ;
    scene.camera.farZ = sceneList.camera.farZ;
    scene.shadowNearZ = 1.0f;
    scene.shadowFarZ = 240.0f;
    const float p0 = std::fabs(scene.camera.proj.m[0]);
    const float p5 = std::fabs(scene.camera.proj.m[5]);
    scene.camera.tanHalfFovY = (p5 > 1e-4f) ? (1.0f / p5) : std::tan(15.0f * 3.14159265f / 180.0f);
    scene.camera.tanHalfFovX =
        (p0 > 1e-4f) ? (1.0f / p0) : (scene.camera.tanHalfFovY * (float(width) / float(height)));

    if (sceneList.light.enabled) {
        const float lx = -sceneList.light.direction[0];
        const float ly = -sceneList.light.direction[1];
        const float lz = -sceneList.light.direction[2];
        if (lx * lx + ly * ly + lz * lz > 1e-4f)
            scene.config.sunDirection = RayNormalize3({lx, ly, lz});
    }

    if (!scene.config.skyboxTexturePath.empty()) {
        scene.skyboxTexture = getCachedEnv(scene.config.skyboxTexturePath, scene.skyboxMaxRange);
    }
    if (ViewportDisplayRaySkyAllowed(display, static_cast<bool>(scene.skyboxTexture),
                                     inConfig.skyColorExplicit))
        scene.displaySkyLinear = ViewportDisplayRaySkyLinear(*display);
    for (std::size_t li = 0; li < scene.config.lights.size(); ++li) {
        if (!scene.config.lights[li].iesProfilePath.empty())
            scene.lightIesTextures[li] = getCachedIes(scene.config.lights[li].iesProfilePath);
    }

    std::vector<const render::SceneDrawItem*> sources;
    sources.reserve(sceneList.draws.size());
    for (const auto& item : sceneList.draws) {
        if (!item.vertices || item.vertices->bytes.empty())
            continue;
        // X accessories arrive through the DX9-compatible path with their
        // material colours scaled by 0.1 (the original diffuse survives in
        // ambient). Undo that scale so the Ray-MMD G-Buffer matches the
        // path-traced and fixed-function appearance.
        const bool accessory = item.sceneObject >= 257;
        const float colorScale = accessory ? 10.0f : 1.0f;
        std::array<float, 4> dif{};
        std::array<float, 3> amb{};
        std::array<float, 3> spc{};
        for (int c = 0; c < 3; ++c) {
            dif[c] = std::clamp(item.material.diffuse[c] * colorScale, 0.0f, 1.0f);
            amb[c] = std::clamp(item.material.ambient[c] * colorScale, 0.0f, 1.0f);
            spc[c] = std::clamp(item.material.specular[c] * colorScale, 0.0f, 1.0f);
        }
        dif[3] = item.material.diffuse[3];
        const auto& emi = item.material.emissive;
        const float power = item.material.shininess;
        const float alpha = std::clamp(dif[3], 0.0f, 1.0f);
        if (alpha <= 0.005f)
            continue;

        ModelReplayDraw drawDesc;
        drawDesc.vertices = item.vertices->key;
        drawDesc.pipeline.vertexLayout = item.vertexLayout;
        drawDesc.pipeline.topology = PrimitiveTopology::TriangleList;
        const std::size_t vStride = 32u + AdditionalVertexUvs(item.vertexLayout) * 16u;
        drawDesc.vertexCount = static_cast<std::uint32_t>(item.vertices->bytes.size() / vStride);
        if (item.indices && !item.indices->bytes.empty()) {
            drawDesc.indexed = true;
            drawDesc.indices = item.indices->key;
            drawDesc.firstIndex = item.firstIndex;
            drawDesc.indexCount = item.indexCount;
        } else {
            drawDesc.indexed = false;
            drawDesc.firstVertex = item.firstIndex;
            drawDesc.drawVertexCount = item.indexCount;
        }

        std::string meshReason;
        const MeshHandle meshHandle =
            bridge.compiler.ImportExternalMesh(drawDesc, item.vertices, item.indices, meshReason);
        if (!meshHandle)
            continue;
        importedMeshes.push_back(meshHandle);

        RayMeshDraw md;
        md.mesh = meshHandle;
        md.world = ToMat4(item.world);
        // MMD edge geometry arrives pre-expanded in the main vertex layout; the
        // outline pass renders it verbatim (zero shader extrusion).
        if (!accessory && item.material.drawsOutline && item.outlineVertices &&
            !item.outlineVertices->bytes.empty()) {
            ModelReplayDraw outlineDesc = drawDesc;
            outlineDesc.vertices = item.outlineVertices->key;
            outlineDesc.vertexCount =
                static_cast<std::uint32_t>(item.outlineVertices->bytes.size() / vStride);
            if (const MeshHandle outlineMesh = bridge.compiler.ImportExternalMesh(
                    outlineDesc, item.outlineVertices, item.indices, meshReason)) {
                importedMeshes.push_back(outlineMesh);
                md.outlineMesh = outlineMesh;
            }
        }
        if (item.material.baseTexture)
            md.albedoTexture = importTex(item.material.baseTexture);

        // Convert PMD/PMX material to Ray-MMD PBR G-Buffer parameters
        md.material.albedo = {std::clamp(dif[0] + amb[0] * 0.5f, 0.0f, 1.0f),
                              std::clamp(dif[1] + amb[1] * 0.5f, 0.0f, 1.0f),
                              std::clamp(dif[2] + amb[2] * 0.5f, 0.0f, 1.0f), alpha};
        const float specLum = 0.299f * spc[0] + 0.587f * spc[1] + 0.114f * spc[2];
        const float smoothFromPow =
            std::clamp(0.22f + 0.095f * std::log2((std::max)(power, 1.0f)), 0.18f, 0.88f);
        md.material.smoothness =
            std::clamp(smoothFromPow * (0.75f + 0.35f * specLum), 0.15f, 0.90f);
        md.material.metalness = (specLum > 0.45f && power >= 18.0f)
                                    ? std::clamp((specLum - 0.45f) * 0.75f, 0.0f, 0.60f)
                                    : 0.0f;
        md.material.specularF0 = {0.04f, 0.04f, 0.04f};
        md.material.ssaoVisibility = 1.0f;
        md.material.doubleSided = item.material.doubleSided;
        md.additive = item.material.additive;
        md.transparent = (alpha < 0.99f) || md.additive;
        // Additive layers are light, not surfaces: they never write depth,
        // cast shadows or receive the outline treatment.
        md.material.castShadow = !md.additive;
        md.material.drawOutline = scene.config.enableOutline && !md.additive && (alpha >= 0.99f) &&
                                  (accessory || item.material.drawsOutline);
        if (md.material.drawOutline) {
            if (accessory || !item.material.drawsOutline) {
                md.material.outlineColor = scene.config.outlineColor;
                md.material.outlineWidth = scene.config.outlineWidth;
                md.material.outlineOpacity = scene.config.outlineOpacity;
            } else {
                // PMX keeps its material edge colour; PMD shares the document
                // outline colour that extraction already resolved.
                md.material.outlineColor = {item.material.outlineColor[0],
                                            item.material.outlineColor[1],
                                            item.material.outlineColor[2]};
                md.material.outlineOpacity = item.material.outlineColor[3];
                md.material.outlineWidth = md.outlineMesh ? 0.0f : scene.config.outlineWidth;
            }
        }

        const float emiLum = 0.299f * emi[0] + 0.587f * emi[1] + 0.114f * emi[2];
        const float difLum = 0.299f * dif[0] + 0.587f * dif[1] + 0.114f * dif[2];
        if (md.transparent && !md.additive) {
            md.material.shadingModel = RayShadingModel::Default;
            if ((specLum > 0.35f && power >= 15.0f) || (accessory && alpha <= 0.6f)) {
                md.material.shadingModel = RayShadingModel::Glass;
                md.material.customDataA = 0.35f;
                md.material.specularF0 = {0.06f, 0.06f, 0.06f};
            }
        } else if ((emiLum > 0.75f && specLum < 0.25f) ||
                   (accessory && emiLum > 0.1f && difLum < 0.05f)) {
            md.material.shadingModel = RayShadingModel::Emissive;
            const float emiMax = (std::max)({emi[0], emi[1], emi[2], 1.0f});
            md.material.emissiveIntensity = (accessory && difLum < 0.05f)
                                                ? std::clamp(emiLum * 2.5f, 0.5f, 4.0f)
                                                : std::clamp(emiLum * 0.6f, 0.2f, 2.0f);
            md.material.customDataB = {emi[0] / emiMax, emi[1] / emiMax, emi[2] / emiMax};
        } else if (!md.additive && dif[0] > dif[2] + 0.06f && dif[0] >= 0.75f && dif[1] >= 0.55f &&
                   dif[2] >= 0.40f && power <= 15.0f) {
            md.material.shadingModel = RayShadingModel::Skin;
            md.material.customDataA = 0.45f;
            md.material.customDataB = {0.95f, 0.45f, 0.32f};
            md.material.smoothness = (std::min)(md.material.smoothness, 0.40f);
        } else {
            md.material.shadingModel = RayShadingModel::Default;
        }

        // Accessory mirrors encode metallic in the X specular colour (10x
        // scaled on import). Use the recovered luminance so chrome/mirror
        // spheres render as metal instead of glossy dielectrics.
        if (!md.transparent && accessory)
            md.material.metalness = std::clamp((specLum - 0.15f) * 1.3f, 0.0f, 1.0f);

        auto applyOverride = [&](const RayMaterialOverride& ov) {
            if (ov.shadingModel)
                md.material.shadingModel = *ov.shadingModel;
            if (ov.albedo) {
                md.material.albedo[0] = (*ov.albedo)[0];
                md.material.albedo[1] = (*ov.albedo)[1];
                md.material.albedo[2] = (*ov.albedo)[2];
            }
            if (ov.smoothness)
                md.material.smoothness = std::clamp(*ov.smoothness, 0.0f, 1.0f);
            if (ov.metalness)
                md.material.metalness = std::clamp(*ov.metalness, 0.0f, 1.0f);
            if (ov.emissiveIntensity)
                md.material.emissiveIntensity = (std::max)(*ov.emissiveIntensity, 0.0f);
            if (ov.normalScale)
                md.material.normalScale = *ov.normalScale;
            if (ov.parallaxScale)
                md.material.parallaxScale = *ov.parallaxScale;
            if (!ov.normalMapPath.empty())
                md.normalTexture = getCachedTex2D(ov.normalMapPath);
            if (!ov.roughnessMapPath.empty())
                md.roughnessTexture = getCachedTex2D(ov.roughnessMapPath);
            if (!ov.metallicMapPath.empty())
                md.metallicTexture = getCachedTex2D(ov.metallicMapPath);
            if (!ov.aoMapPath.empty())
                md.aoTexture = getCachedTex2D(ov.aoMapPath);
            if (!ov.emissiveMapPath.empty())
                md.emissiveTexture = getCachedTex2D(ov.emissiveMapPath);
            if (!ov.heightMapPath.empty())
                md.heightTexture = getCachedTex2D(ov.heightMapPath);
        };
        if (!scene.config.materialOverrides.empty()) {
            if (const auto itAll = scene.config.materialOverrides.find("*");
                itAll != scene.config.materialOverrides.end())
                applyOverride(itAll->second);
            if (item.sceneSubset >= 0) {
                if (const auto itSub =
                        scene.config.materialOverrides.find(std::to_string(item.sceneSubset));
                    itSub != scene.config.materialOverrides.end())
                    applyOverride(itSub->second);
            }
        }
        sources.push_back(&item);
        scene.draws.push_back(std::move(md));
    }

    const bool useTaa = scene.config.aaMode == RayAntiAliasingMode::TAA;
    if (useTaa) {
        const auto jitterUv = RayHaltonJitterUv(bridge.taaFrameIndex++, width, height);
        scene.taaJitterUv = jitterUv;
        scene.camera.proj = RayApplyProjectionJitter(scene.camera.proj, jitterUv);
        graphics::RenderTextureDesc histDesc;
        histDesc.width = width;
        histDesc.height = height;
        histDesc.format = GraphicsFormat::Rgba8Unorm;
        histDesc.access = graphics::TextureAccess::ColorAttachment |
                          graphics::TextureAccess::Sampled | graphics::TextureAccess::CopySource;
        importedTaaHistory = Graphics::CreateRenderTexture(histDesc, reason);
        if (!importedTaaHistory)
            return false;
    }

    graphics::RenderTextureDesc depthDesc;
    depthDesc.width = width;
    depthDesc.height = height;
    depthDesc.format = GraphicsFormat::Depth32FloatStencil8;
    depthDesc.access = static_cast<std::uint32_t>(graphics::TextureAccess::DepthStencilAttachment);
    importedMainDepth = Graphics::CreateRenderTexture(depthDesc, reason);
    if (!importedMainDepth)
        return false;

    RenderGraphOptions graphOpts;
    CullCameraDraws(scene, sources, hiz);
    graphOpts.allowPassCulling = true;
    graphOpts.nativePassBatching = false;
    graphOpts.trimIntermediateStores = false;
    RenderGraph graph(graphOpts);
    if (!graph.Begin(reason))
        return false;

    RayGraphHandles handles;
    RayPipelineImports imports;
    imports.mainDepth = importedMainDepth;
    if (useTaa)
        imports.aaHistory = importedTaaHistory;
    if (!BuildRayPipelineGraph(graph, bridge.programs, scene, handles, imports)) {
        reason = "ray_pipeline_graph_build_failed";
        return false;
    }
    if (useTaa && handles.aaHistory) {
        auto copyPass = graph.AddPass("RayTAAHistoryStorePass");
        copyPass.ReadTexture(handles.finalAa);
        copyPass.UseColorBuffer(handles.aaHistory, 0, LoadOp::Clear, StoreOp::Store,
                                Color{0, 0, 0, 1});
        copyPass.AllowPassCulling(false);
        const auto finalHandle = handles.finalAa;
        const auto* libPtr = &bridge.programs;
        copyPass.SetRenderFunc([finalHandle, libPtr, width, height](RenderGraphContext& ctx) {
            auto& cmd = ctx.Commands();
            cmd.SetViewport(Viewport{0, 0, width, height, 0.0f, 1.0f});
            cmd.SetTexture(0, ctx.ResolveSampled(finalHandle));
            cmd.DrawMesh(libPtr->FullscreenMesh(), RayIdentityMatrix(), libPtr->CopyMat());
        });
    }
    if (!graph.End(reason))
        return false;

    RenderFrame compiled;
    if (!bridge.compiler.CompileToRenderFrame(graph, importedMainDepth, 1u, 2u, compiled, reason))
        return false;
    if (reusedSchedule)
        *reusedSchedule = graph.Stats().reusedFrameSchedule;
    if (useTaa && importedTaaHistory) {
        for (auto& t : compiled.targets) {
            if (t.id == importedTaaHistory.value) {
                t.history = ClearColor{0, 0, 0, 1};
                t.initialized = false;
                break;
            }
        }
    }

    compiled.source = sceneList.source;

    if (!sceneList.groundGrid.lineDraws.empty()) {
        for (const auto& res : sceneList.groundGrid.resources) {
            const bool exists =
                std::any_of(compiled.resources.begin(), compiled.resources.end(),
                            [&](const ModelReplayResource& r) { return r.key.id == res->key.id; });
            if (!exists)
                compiled.resources.push_back(*res);
        }
        FramePass p;
        p.name = "ray_ground_grid";
        p.color = FrameAttachment{1u, AttachmentLoad::Load, AttachmentStore::Store, {0, 0, 0, 1}};
        p.depthStencil =
            FrameAttachment{2u, AttachmentLoad::Load, AttachmentStore::Store, {}, 1.0f, 0};
        p.draws = sceneList.groundGrid.lineDraws;
        compiled.passes.push_back(std::move(p));
        const auto check = ValidateRenderFrame(compiled);
        if (!check) {
            reason = "ray_scene_ground_grid_invalid: " + check.reason;
            return false;
        }
    }

    outFrame = std::move(compiled);
    reason.clear();
    return true;
}

bool BuildRaySceneFrame(const RenderFrame& legacyFrame, const RayConfig& inConfig,
                        std::uint32_t width, std::uint32_t height, RenderFrame& outFrame,
                        std::string& reason) {
    if (!width || !height) {
        reason = "ray_scene_invalid_extent";
        return false;
    }

    render::SceneRenderList list;
    list.source = legacyFrame.source;
    list.camera.width = width;
    list.camera.height = height;
    const auto defaultView =
        RayLookAtLH({0.0f, 10.0f, -45.0f}, {0.0f, 10.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    const auto defaultProj = RayPerspectiveFovLH(30.0f * 3.14159265f / 180.0f,
                                                 float(width) / float(height), 0.5f, 1000.0f);
    std::memcpy(list.camera.view.data(), defaultView.m, sizeof(defaultView.m));
    std::memcpy(list.camera.projection.data(), defaultProj.m, sizeof(defaultProj.m));

    const FramePass* mainPass = nullptr;
    for (const auto& p : legacyFrame.passes) {
        if (p.name == "scene" || p.name == "main") {
            mainPass = &p;
            break;
        }
    }
    if (!mainPass) {
        for (const auto& p : legacyFrame.passes) {
            if (!mainPass || p.draws.size() > mainPass->draws.size())
                mainPass = &p;
        }
    }

    std::unordered_map<std::uint64_t, std::shared_ptr<const ModelReplayResource>> legacyResources;
    legacyResources.reserve(legacyFrame.resources.size());
    for (const auto& res : legacyFrame.resources) {
        legacyResources[res.key.id] = std::make_shared<ModelReplayResource>(res);
    }

    bool hasCamera = false;
    if (mainPass) {
        for (const auto& d : mainPass->draws) {
            if (d.sceneObject == 0 && d.pipeline.vertexLayout == rhi::VertexLayout::PositionColor &&
                d.pipeline.topology == PrimitiveTopology::LineList) {
                ModelReplayDraw gd = d;
                gd.pipeline.stencil = false;
                gd.pipeline.raster.cull = BatchCull::None;
                gd.pipeline.raster.depthTest = true;
                gd.pipeline.raster.depthWrite = false;
                gd.pipeline.raster.alphaBlend = false;
                if (const auto it = legacyResources.find(gd.vertices.id);
                    it != legacyResources.end())
                    list.groundGrid.resources.push_back(it->second);
                if (gd.indexed) {
                    if (const auto it = legacyResources.find(gd.indices.id);
                        it != legacyResources.end())
                        list.groundGrid.resources.push_back(it->second);
                }
                list.groundGrid.lineDraws.push_back(std::move(gd));
                continue;
            }
            if (d.sceneObject == 0 || d.sceneAuxiliary.has_value() ||
                d.pipeline.shadow.mode == BuiltinShadowMode::Depth ||
                d.pipeline.vertexLayout == rhi::VertexLayout::PositionColor ||
                d.pipeline.raster.cull == BatchCull::Clockwise) {
                continue;
            }
            if (!hasCamera) {
                list.camera.view = d.pipeline.shader.view;
                list.camera.projection = d.pipeline.shader.projection;
                list.camera.world = d.pipeline.shader.world;
                list.light.enabled = d.pipeline.shader.lights[0].enabled;
                list.light.direction = d.pipeline.shader.lights[0].direction;
                hasCamera = true;
            }
            const auto vIt = legacyResources.find(d.vertices.id);
            if (vIt == legacyResources.end())
                continue;
            std::shared_ptr<const ModelReplayResource> iRes;
            if (d.indexed) {
                const auto iIt = legacyResources.find(d.indices.id);
                if (iIt == legacyResources.end())
                    continue;
                iRes = iIt->second;
            }
            render::SceneDrawItem item;
            item.sceneObject = d.sceneObject;
            item.sceneSubset = d.sceneSubset;
            item.world = d.pipeline.shader.world;
            item.vertexLayout = d.pipeline.vertexLayout;
            item.vertices = vIt->second;
            item.indices = iRes;
            item.firstIndex = d.indexed ? d.firstIndex : d.firstVertex;
            item.indexCount = d.indexed ? d.indexCount : d.drawVertexCount;
            const auto& dif = (d.pipeline.shader.nativeDiffuse[3] > 0.005f)
                                  ? d.pipeline.shader.nativeDiffuse
                                  : d.pipeline.shader.diffuse;
            item.material.diffuse = dif;
            item.material.ambient = {d.pipeline.shader.materialAmbient[0],
                                     d.pipeline.shader.materialAmbient[1],
                                     d.pipeline.shader.materialAmbient[2]};
            item.material.specular = {d.pipeline.shader.specular[0], d.pipeline.shader.specular[1],
                                      d.pipeline.shader.specular[2]};
            item.material.emissive = {d.pipeline.shader.emissive[0], d.pipeline.shader.emissive[1],
                                      d.pipeline.shader.emissive[2]};
            item.material.shininess = d.pipeline.shader.shininess;
            item.material.doubleSided = (d.pipeline.raster.cull == BatchCull::None);
            for (std::size_t st = 0; st < 3; ++st) {
                if (d.pipeline.shader.layout.stages[st].role == MaterialTextureRole::Base &&
                    d.textures[st].id != 0) {
                    if (const auto tit = legacyResources.find(d.textures[st].id);
                        tit != legacyResources.end())
                        item.material.baseTexture = tit->second;
                    break;
                }
            }
            list.draws.push_back(std::move(item));
        }
    }

    return BuildRaySceneFrame(list, inConfig, outFrame, reason);
}

} // namespace mikudancestudio::ray
