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
    std::uint32_t sourceHeight = 0;
};

using EnvironmentCache = std::unordered_map<std::string, CachedDiskTexture>;

// The replay compiler and native renderer own different devices. Build
// the same atlas once per path in each device's own texture cache.
void BindEnvironment(RaySceneInputs& scene, EnvironmentCache& cache) {
    const auto& config = scene.config;
    if (config.skyboxTexturePath.empty())
        return;
    const auto path = ResolveRayTexturePath(config.skyboxTexturePath, config.baseDir);
    const auto key = path.u8string();
    auto it = cache.find(key);
    if (it == cache.end()) {
        LoadedRayImage image;
        std::string reason;
        if (!LoadRayEnvironmentImage(path, image, reason))
            return;
        auto sourceHeight = PrefilterRayEnvironment(image);
        const auto upload = [&](std::uint32_t height) {
            graphics::TextureDesc desc;
            desc.width = image.width;
            desc.height = height;
            desc.format = GraphicsFormat::Rgba8Unorm;
            return Graphics::CreateTexture(
                desc, {image.rgba8.data(), std::size_t(image.width) * height * 4}, reason);
        };
        auto handle = upload(image.height);
        if (!handle && sourceHeight) {
            handle = upload(sourceHeight);
            sourceHeight = 0;
        }
        if (!handle)
            return;
        it = cache.emplace(key, CachedDiskTexture{handle, image.rgbmMaxRange, sourceHeight}).first;
    }
    scene.skyboxTexture = it->second.handle;
    scene.skyboxMaxRange = it->second.rgbmMaxRange;
    scene.skyboxSourceHeight = it->second.sourceHeight;
}

// Persistent offline RenderGraph compiler and RayProgramLibrary shared by live
// editor Viewport and ExportJob frames.
bool HistoryDiscontinuous(const HistoryIdentity& source, const HistoryIdentity& previous) {
    return source.scene != previous.scene || source.sourceDevice != previous.sourceDevice ||
           source.deviceEpoch != previous.deviceEpoch || source.frame < previous.frame ||
           source.frame - previous.frame > 1;
}

struct BridgeRuntime {
    RenderTextureHandle gtaoHistory{};
    std::uint32_t gtaoFrameIndex = 0;
    bool previousCortao = false;
    std::uint32_t width = 0, height = 0;
    HistoryIdentity previousSource{};
    graphics::Matrix4x4 prevView{}, prevViewProj{};
    std::unordered_map<std::uint64_t, graphics::Matrix4x4> prevWorld;
    std::unordered_map<std::uint64_t, std::shared_ptr<const ModelReplayResource>> prevVertices;
    std::mutex mutex;
    OfflineRenderGraphCompiler compiler;
    RayProgramLibrary programs;
    EnvironmentCache envCache;
    std::unordered_map<std::string, TextureHandle> tex2dCache;
    std::unordered_map<std::string, TextureHandle> iesCache;
    std::uint32_t taaFrameIndex = 0;
    bool initialized = false;
};

BridgeRuntime& GetBridgeRuntime() {
    static BridgeRuntime rt;
    return rt;
}

bool WantsHybridRt(const RayConfig& cfg, const render::SceneRenderList& scene) {
    if (!cfg.hybridRtEnabled || std::getenv("MDS_HYBRID_RT_DISABLE") != nullptr)
        return false;
    return (cfg.hybridRtShadows && cfg.enableShadows) || (cfg.hybridRtao && cfg.enableSSDO) ||
           cfg.hybridSurfelGi || (cfg.hybridSsrPtFallback && cfg.enableSSR) ||
           (cfg.transparentForward &&
            std::any_of(scene.draws.begin(), scene.draws.end(), [&](const auto& draw) {
                const float alpha = draw.material.diffuse[3];
                return alpha > .005f && alpha < .99f && !draw.material.additive &&
                       ResolveSceneMaterial(draw, cfg).shadingModel == RayShadingModel::Glass;
            }));
}

struct HybridReplayTexEntry {
    std::uint64_t version = 0;
    TextureHandle handle{};
};

using HybridBuffer = std::shared_ptr<const ModelReplayResource>;

struct HybridVertexHistory {
    std::uint64_t version = 0;
    std::uint64_t lastSeenFrame = 0;
    HybridBuffer current;
    HybridBuffer motion;
};

struct HybridSubsetMotion {
    graphics::Matrix4x4 prevWorld{};
    std::uint64_t lastSeenFrame = 0;
};

bool NeedsScreen(const render::SceneRenderList& list) {
    return std::any_of(list.draws.begin(), list.draws.end(),
                       [](const auto& item) { return item.material.screenUv[0] > 0.f; });
}

struct HybridBridgeRuntime {
    std::unique_ptr<GraphicsHost> host;
    RayProgramLibrary programs;
    RayHybridRtResources hybrid;
    RenderTextureHandle finalTarget{};
    RenderTextureHandle taaHistory{};
    RenderTextureHandle gtaoHistory{};
    std::uint32_t gtaoFrameIndex = 0;
    bool previousCortao = false;
    std::uint32_t targetWidth = 0;
    std::uint32_t targetHeight = 0;
    std::uint32_t taaFrameIndex = 0;
    std::uint64_t motionFrameNo = 0;
    bool hasPrevCamera = false;
    HistoryIdentity previousSource{};
    bool frameComplete = true;
    bool previousPlaying = false;
    float previousFov = 0.0f;
    std::shared_future<bool> pendingExport;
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
    EnvironmentCache envCache;
    std::unordered_map<std::string, TextureHandle> tex2dCache;
    std::unordered_map<std::string, TextureHandle> iesCache;
    std::unordered_map<std::uint64_t, HybridReplayTexEntry> replayTexCache;
    std::unordered_map<std::uint64_t, HybridVertexHistory> motionVerts;
    std::unordered_map<std::uint64_t, HybridSubsetMotion> motionSubsets;
    bool initialized = false;
    bool unavailable = false;

    void ClearMotionLocked() {
        motionSubsets.clear();
        motionVerts.clear();
        hasPrevCamera = false;
        motionFrameNo = 0;
    }

    void ClearSceneAssetsLocked() {
        for (auto& kv : replayTexCache)
            if (kv.second.handle)
                Graphics::Destroy(kv.second.handle);
        replayTexCache.clear();
        cachedStaticPieceHashes.clear();
        cachedStaticPieces.clear();
        cachedAtlasSlots.clear();
        cachedGeometryHash = 0;
        cachedAtlasHash = 0;
    }

    void ShutdownLocked() {
        if (host) {
            GraphicsHost::BindScope bind(*host);
            if (pendingExport.valid()) {
                pendingExport.wait();
                pendingExport = {};
                std::string ignored;
                host->WaitForPending(15000, ignored);
            }
            ClearMotionLocked();
            ClearSceneAssetsLocked();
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
            if (gtaoHistory) {
                Graphics::Destroy(gtaoHistory);
                gtaoHistory = {};
                gtaoFrameIndex = 0;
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
        previousSource = {};
        frameComplete = true;
        taaFrameIndex = 0;
        initialized = false;
        unavailable = false;
    }

    ~HybridBridgeRuntime() { ShutdownLocked(); }
};

// Test the effective camera after WorldSpaceScene has folded in the orbit.
// Reject large changes even when two adjacent keys encode a hard cut.
bool HybridCameraCut(const HybridBridgeRuntime& rt, const render::SceneCameraSnapshot& camera) {
    if (!rt.hasPrevCamera)
        return false;
    const auto delta = RayMultiplyMatrix(RayInverseRigid(ToMat4(camera.view)), rt.prevView);
    const float travel = std::hypot(delta.m[12], delta.m[13], delta.m[14]);
    const float rotationTrace = delta.m[0] + delta.m[5] + delta.m[10];
    // Roughly one MMD character height, 45 degrees, or a 1.5x change of FOV.
    return travel > 16.0f || rotationTrace < 2.414214f ||
           camera.fovDegrees > 1.5f * rt.previousFov || rt.previousFov > 1.5f * camera.fovDegrees;
}

HybridBridgeRuntime& GetHybridBridgeRuntime() {
    // Temporal images and motion streams belong to one render worker. A
    // simultaneous export must not advance or retire the viewport's history.
    thread_local HybridBridgeRuntime rt;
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
    mixBytes(&cfg.emissionScale, sizeof(cfg.emissionScale));
    mixBytes(&cfg.packedXMaterials, sizeof(cfg.packedXMaterials));
    const float glassIor = cfg.glassIorOverride.value_or(0.f);
    mixBytes(&glassIor, sizeof(glassIor));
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
        mixBytes(item.material.specular.data(), sizeof(item.material.specular));
        mixBytes(&item.material.additive, sizeof(item.material.additive));
        mixBytes(item.material.screenUv.data(), sizeof(item.material.screenUv));
        mixBytes(&item.material.shininess, sizeof(item.material.shininess));
        mixBytes(&item.material.objectOpacity, sizeof(item.material.objectOpacity));
        mixBytes(&item.vertexLayout, sizeof(item.vertexLayout));
        mixBytes(&item.sceneObject, sizeof(item.sceneObject));
        mixBytes(&item.animatedPlacement, sizeof(item.animatedPlacement));
        mixBytes(&item.sceneSubset, sizeof(item.sceneSubset));
    }
    const std::uint64_t ovCount = cfg.materialOverrides.size();
    mixBytes(&ovCount, sizeof(ovCount));
    // These overrides change the lighting buffer even on a paused pose.
    for (const auto& [name, material] : cfg.materialOverrides) {
        mixBytes(name.data(), name.size());
        const auto mixValue = [&](const auto& value) {
            const bool present = value.has_value();
            mixBytes(&present, sizeof(present));
            if (present)
                mixBytes(&*value, sizeof(*value));
        };
        mixValue(material.shadingModel);
        mixValue(material.albedo);
        mixValue(material.emissiveIntensity);
        mixValue(material.smoothness);
    }
    return h;
}

// All material ranges of a model share one vertex and index upload per frame.
// The bridge retires this host's scene after each readback, so local replay IDs
// can be reused next frame. Keep them apart from Graphics mesh/texture keys.
class HybridFrameMeshes {
public:
    ~HybridFrameMeshes() {
        for (const auto mesh : handles_)
            Graphics::Destroy(mesh);
    }

    HybridBuffer Vertices(const ModelReplayResource& source, rhi::VertexLayout layout) {
        const std::size_t stride = VertexStride + AdditionalVertexUvs(layout) * 16u;
        if (source.bytes.size() % stride != 0)
            return {};
        auto& cached = buffers_[&source];
        if (!cached) {
            auto buffer = NewBuffer(ReplayResourceKind::Vertices);
            if (stride == VertexStride) {
                buffer->bytes = source.bytes;
            } else {
                // Hybrid shaders consume the base position, normal and UV only.
                const std::size_t count = source.bytes.size() / stride;
                buffer->bytes.resize(count * VertexStride);
                auto* dst = buffer->bytes.data();
                for (std::size_t i = 0; i < count; ++i)
                    std::memcpy(dst + i * VertexStride, source.bytes.data() + i * stride,
                                VertexStride);
            }
            buffer->bytes.Seal();
            cached = std::move(buffer);
        }
        return cached;
    }

    HybridBuffer Motion(const ModelReplayResource& current, const ModelReplayResource& previous,
                        std::size_t stride = VertexStride,
                        std::optional<rhi::VertexLayout> layout = {}) {
        // MotionVectorVS reads previous local position from NORMAL.
        auto buffer = NewBuffer(ReplayResourceKind::Vertices);
        if (layout) {
            buffer->vertexLayout = *layout;
            buffer->key.version = current.key.version;
        }
        buffer->bytes = current.bytes;
        auto* dst = buffer->bytes.data();
        for (std::size_t i = 0; i < current.bytes.size(); i += stride)
            std::memcpy(dst + i + 3 * sizeof(float), previous.bytes.data() + i, 3 * sizeof(float));
        buffer->bytes.Seal();
        return buffer;
    }

    MeshHandle Import(const render::SceneDrawItem& item, const HybridBuffer& vertices) {
        if (!vertices || item.indexCount < 3u)
            return {};
        ModelReplayDraw draw;
        draw.vertices = vertices->key;
        draw.pipeline.vertexLayout = vertices->vertexLayout;
        draw.pipeline.topology = PrimitiveTopology::TriangleList;
        draw.vertexCount = static_cast<std::uint32_t>(vertices->bytes.size() / VertexStride);
        HybridBuffer indices;
        if (item.indices && !item.indices->bytes.empty()) {
            auto& cached = buffers_[item.indices.get()];
            if (!cached) {
                auto buffer = NewBuffer(ReplayResourceKind::Indices);
                buffer->indexFormat = item.indices->indexFormat;
                buffer->bytes = item.indices->bytes;
                buffer->bytes.Seal();
                cached = std::move(buffer);
            }
            indices = cached;
            const unsigned step = indices->indexFormat == rhi::IndexFormat::UInt32 ? 4u : 2u;
            if (!indices->bytes.IndicesFit(item.firstIndex, item.indexCount, step,
                                           draw.vertexCount))
                return {};
            draw.indexed = true;
            draw.indices = indices->key;
            draw.firstIndex = item.firstIndex;
            draw.indexCount = item.indexCount;
        } else {
            if (item.firstIndex > draw.vertexCount ||
                item.indexCount > draw.vertexCount - item.firstIndex)
                return {};
            draw.indexed = false;
            draw.firstVertex = item.firstIndex;
            draw.drawVertexCount = item.indexCount;
        }
        std::string error;
        const auto mesh = graphics::ImportFrameMesh(draw, vertices, indices, error);
        if (mesh)
            handles_.push_back(mesh);
        return mesh;
    }

private:
    std::shared_ptr<ModelReplayResource> NewBuffer(ReplayResourceKind kind) {
        auto buffer = std::make_shared<ModelReplayResource>();
        buffer->key = {nextId_++, 1};
        buffer->kind = kind;
        return buffer;
    }

    static constexpr std::size_t VertexStride = 8u * sizeof(float);
    std::uint64_t nextId_ = 1ull << 60;
    std::unordered_map<const ModelReplayResource*, HybridBuffer> buffers_;
    std::vector<MeshHandle> handles_;
};

template <class ImportTexture>
void ImportSurfaceTextures(const render::SceneMaterialSnapshot& material, RayMeshDraw& draw,
                           const ImportTexture& importTexture) {
    if (material.baseTexture)
        draw.albedoTexture = importTexture(material.baseTexture);
    if (material.sphereTexture && material.sphereMode) {
        draw.sphereTexture = importTexture(material.sphereTexture);
        draw.material.sphereMode = material.sphereMode;
        draw.material.sphereMultiply = material.sphereMultiply;
        draw.material.sphereAdd = material.sphereAdd;
    }
}

template <class Apply>
void ForMaterialOverrides(const RayConfig& config, const render::SceneDrawItem& item, Apply apply) {
    if (config.materialOverrides.empty())
        return;
    const auto lookup = [&](const std::string& key) {
        if (const auto it = config.materialOverrides.find(key);
            it != config.materialOverrides.end())
            apply(it->second);
    };
    lookup("*");
    if (item.sceneSubset >= 0)
        lookup(std::to_string(item.sceneSubset));
}

template <class TextureLookup>
void PrepareSurface(const render::SceneDrawItem& item, const RayConfig& config, RayMeshDraw& md,
                    TextureLookup getCachedTex2D) {
    md.material = ResolveSceneMaterial(item, config);
    const bool accessory = item.sceneObject >= 257;
    const float alpha = md.material.albedo[3];
    md.additive = item.material.additive;
    md.transparent = alpha < .99f || md.additive;
    md.material.drawOutline = config.enableOutline && !md.additive && (alpha >= 0.99f) &&
                              (accessory || item.material.drawsOutline);
    if (md.material.drawOutline) {
        if (accessory || !item.material.drawsOutline) {
            md.material.outlineColor = config.outlineColor;
            md.material.outlineWidth = config.outlineWidth;
            md.material.outlineOpacity = config.outlineOpacity;
        } else {
            md.material.outlineColor = {item.material.outlineColor[0],
                                        item.material.outlineColor[1],
                                        item.material.outlineColor[2]};
            md.material.outlineOpacity = item.material.outlineColor[3];
            md.material.outlineWidth = md.outlineMesh ? 0.0f : config.outlineWidth;
        }
    }

    ForMaterialOverrides(config, item, [&](const RayMaterialOverride& ov) {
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
    });
}

bool TryBuildRayHybridSceneFrame(const render::SceneRenderList& sceneList,
                                 const RayConfig& inConfig, RenderFrame& outFrame,
                                 std::string& reason, const ViewportDisplayBackground* display,
                                 std::optional<std::array<std::uint8_t, 16>> sharedDevice) {
    const std::uint32_t width = sceneList.camera.width;
    const std::uint32_t height = sceneList.camera.height;
    if (!width || !height || sceneList.draws.empty())
        return false;

    auto& rt = GetHybridBridgeRuntime();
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
            candidate->SetTargetPoolBudget(128u * 1024u * 1024u);
            candidate->SetReplayPoolBudget(96u * 1024u * 1024u);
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

    constexpr std::uint64_t frameScene = 1;
    using Clock = std::chrono::steady_clock;
    const auto tFrameStart = Clock::now();
    const auto msSince = [](Clock::time_point a, Clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    double previousWaitMs = 0, previousRetireMs = 0;
    const auto retirePrevious = [&](bool keep) {
        const auto start = Clock::now();
        if (rt.pendingExport.valid() && !rt.pendingExport.get()) {
            reason = "ray_hybrid_export_timeout";
            rt.ShutdownLocked();
            return false;
        }
        rt.pendingExport = {};
        if (!rt.host->WaitForPending(15000, reason))
            return false;
        const auto retired = Clock::now();
        previousWaitMs = msSince(start, retired);
        if (rt.host->LiveFrameCount() &&
            !rt.host->UnloadScene(frameScene, reason, keep ? rt.taaHistory : RenderTextureHandle{},
                                  keep ? rt.gtaoHistory : RenderTextureHandle{}))
            return false;
        previousRetireMs = msSince(retired, Clock::now());
        return true;
    };
    const auto& source = sceneList.source;
    // Keep brief dropped-frame intervals (up to 200 ms) during continuous
    // playback. Scrubs, loops and long stalls must start a fresh history.
    const auto maxStep = sceneList.playing && rt.previousPlaying ? 6u : 1u;
    const bool seek =
        source.frame < rt.previousSource.frame || source.frame - rt.previousSource.frame > maxStep;
    const bool resized = rt.targetWidth != width || rt.targetHeight != height;
    const bool sceneChanged = source.scene != rt.previousSource.scene ||
                              source.sourceDevice != rt.previousSource.sourceDevice ||
                              source.deviceEpoch != rt.previousSource.deviceEpoch;
    const bool useTaa = inConfig.aaMode == RayAntiAliasingMode::TAA;
    const bool keepHistory = useTaa || NeedsScreen(sceneList);
    const bool useScreenAo = inConfig.enableSSDO && !inConfig.hybridRtao;
    const bool invalidateWorld = !rt.frameComplete || resized || sceneChanged || seek;
    if (invalidateWorld || HybridCameraCut(rt, sceneList.camera) ||
        useScreenAo != bool(rt.gtaoHistory) || keepHistory != bool(rt.taaHistory)) {
        if (!retirePrevious(false)) {
            rt.frameComplete = false;
            return false;
        }
        if (sceneChanged)
            rt.ClearSceneAssetsLocked();
        rt.ClearMotionLocked();
        rt.hybrid.ResetHistory(inConfig.freezeSurfels && !invalidateWorld);
        rt.taaFrameIndex = 0;
        rt.gtaoFrameIndex = 0;
        if (rt.gtaoHistory) {
            Graphics::Destroy(rt.gtaoHistory);
            rt.gtaoHistory = {};
        }
        if (rt.taaHistory) {
            Graphics::Destroy(rt.taaHistory);
            rt.taaHistory = {};
        }
    }
    // An aborted build may already have updated motion vertices and stamps.
    rt.frameComplete = false;
    if (resized || !rt.finalTarget) {
        if (rt.finalTarget) {
            Graphics::Destroy(rt.finalTarget);
            rt.finalTarget = {};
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

    if ((keepHistory && !rt.taaHistory) || (useScreenAo && !rt.gtaoHistory)) {
        graphics::RenderTextureDesc hd;
        hd.width = width;
        hd.height = height;
        hd.format = GraphicsFormat::Rgba8Unorm;
        hd.access = graphics::TextureAccess::ColorAttachment | graphics::TextureAccess::Sampled |
                    graphics::TextureAccess::CopySource;
        if (keepHistory && !rt.taaHistory) {
            rt.taaHistory = Graphics::CreateRenderTexture(hd, reason);
            if (!rt.taaHistory)
                return false;
        }
        if (useScreenAo && !rt.gtaoHistory) {
            hd.format = GraphicsFormat::Rgba16Float;
            rt.gtaoHistory = Graphics::CreateRenderTexture(hd, reason);
            if (!rt.gtaoHistory)
                return false;
        }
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

    RaySceneInputs scene;
    scene.width = width;
    scene.height = height;
    scene.config = inConfig;
    ApplySceneLight(sceneList.light, scene.config);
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
    BindEnvironment(scene, rt.envCache);
    if (ViewportDisplayRaySkyAllowed(display, static_cast<bool>(scene.skyboxTexture),
                                     inConfig.skyColorExplicit))
        scene.displaySkyLinear = ViewportDisplayRaySkyLinear(*display);
    for (std::size_t li = 0; li < scene.config.lights.size(); ++li) {
        if (!scene.config.lights[li].iesProfilePath.empty())
            scene.lightIesTextures[li] = getCachedIes(scene.config.lights[li].iesProfilePath);
    }

    const bool profileEnabled = std::getenv("MDS_HYBRID_PROFILE") != nullptr;
    rt.host->SetComputeProfiling(profileEnabled);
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
    HybridFrameMeshes meshes;

    for (const auto& item : sceneList.draws) {
        if (!item.vertices || item.vertices->bytes.empty())
            continue;
        const bool accessory = item.sceneObject >= 257;
        const float alpha = std::clamp(item.material.diffuse[3], 0.f, 1.f);
        if (alpha <= 0.005f)
            continue;

        const auto vertices = meshes.Vertices(*item.vertices, item.vertexLayout);
        RayMeshDraw md;
        md.mesh = meshes.Import(item, vertices);
        if (!md.mesh)
            continue;
        md.world = ToMat4(item.world);
        const auto vertexId = item.vertices->key.id;
        if (vertexId) {
            auto& history = rt.motionVerts[vertexId];
            if (history.lastSeenFrame != curMotionFrame) {
                history.motion.reset();
                if (history.current && history.version != item.vertices->key.version &&
                    history.current->bytes.size() == vertices->bytes.size())
                    history.motion = meshes.Motion(*vertices, *history.current);
                history.current = vertices;
                history.version = item.vertices->key.version;
                history.lastSeenFrame = curMotionFrame;
            }

            const auto subsetId = (std::uint64_t(item.sceneObject) << 32u) |
                                  static_cast<std::uint32_t>(item.sceneSubset);
            auto& subset = rt.motionSubsets[subsetId];
            md.hasPrevWorld = subset.lastSeenFrame != 0;
            md.prevWorld = md.hasPrevWorld ? subset.prevWorld : md.world;
            if (md.hasPrevWorld && history.motion)
                md.motionMesh = meshes.Import(item, history.motion);
            subset.prevWorld = md.world;
            subset.lastSeenFrame = curMotionFrame;
        }
        if (!accessory && item.material.drawsOutline && item.outlineVertices &&
            !item.outlineVertices->bytes.empty()) {
            md.outlineMesh =
                meshes.Import(item, meshes.Vertices(*item.outlineVertices, item.vertexLayout));
        }
        PrepareSurface(item, scene.config, md, getCachedTex2D);
        ImportSurfaceTextures(item.material, md, getReplayTex);
        if (rt.hasPrevCamera)
            md.screenUv = item.material.screenUv;

        // Keep RT geometry/materials synchronized with resolved PBR & override values.
        const bool glass = md.transparent && md.material.shadingModel == RayShadingModel::Glass;
        if (rebuildGeometry && !md.additive) {
            RayPTMaterial ptm;
            ptm.albedo = LinearAlbedo(md.material);
            if (md.material.shadingModel == RayShadingModel::Default) {
                ptm.metallic = md.material.metalness;
                const bool mixture = md.material.customDataA > .5f;
                ptm.smoothness = mixture ? md.material.smoothness : 0.f;
                if (mixture) {
                    const float r = std::sqrt(std::clamp(md.material.specularF0[0], 0.f, .25f));
                    ptm.ior = (1.f + r) / (1.f - r);
                }
            }
            if (md.material.shadingModel == RayShadingModel::Emissive) {
                ptm.emission = md.material.customDataB;
                ptm.emissionScale = md.material.emissiveIntensity;
            }
            if (glass) {
                ptm.transmission = 1.f;
                ptm.ior = md.material.glassIor;
                ptm.roughness = 1.f - md.material.smoothness;
                ptm.extinction.fill(md.material.glassExtinction);
            }
            ptm.opacity = alpha;
            ptm.alphaCutout = (alpha < 0.99f);
            if (item.material.baseTexture) {
                mixAtlas(item.material.baseTexture->key.id);
                mixAtlas(item.material.baseTexture->key.version);
            }
            // Attached and keyframed accessories move just like deformed meshes.
            // Keep their topology in the key, but refit their changing pose.
            const bool isStatic = accessory && !item.animatedPlacement;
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
            // Extracted triangles have local indices. Keep their source identity
            // in the compatibility key, excluding pose-dependent vertex versions.
            mixStatic(&pieceKey, sizeof(pieceKey));
            mixStatic(&isStatic, sizeof(isStatic));
            mixStatic(&vertexId, sizeof(vertexId));
            if (item.indices) {
                mixStatic(&item.indices->key.id, sizeof(item.indices->key.id));
                mixStatic(&item.indices->key.version, sizeof(item.indices->key.version));
            }
            mixStatic(&item.firstIndex, sizeof(item.firstIndex));
            mixStatic(&item.indexCount, sizeof(item.indexCount));
            if (isStatic) {
                mixStatic(&pieceHash, sizeof(pieceHash));
                mixStatic(ptm.albedo.data(), sizeof(ptm.albedo));
                mixStatic(&ptm.metallic, sizeof(ptm.metallic));
                mixStatic(&ptm.smoothness, sizeof(ptm.smoothness));
                mixStatic(ptm.emission.data(), sizeof(ptm.emission));
                mixStatic(&ptm.emissionScale, sizeof(ptm.emissionScale));
                mixStatic(&ptm.opacity, sizeof(ptm.opacity));
                mixStatic(&ptm.transmission, sizeof(ptm.transmission));
                mixStatic(&ptm.ior, sizeof(ptm.ior));
                mixStatic(&ptm.roughness, sizeof(ptm.roughness));
                mixStatic(ptm.extinction.data(), sizeof(ptm.extinction));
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

    // Pose extraction, motion streams and triangle packing can overlap the
    // previous frame's final graphics work. Drain before reusing GPU buffers.
    if (rt.pendingExport.valid() && !retirePrevious(true))
        return false;
    if (rebuildGeometry) {
        if (staticRtMesh.indices.empty() && dynamicRtMesh.indices.empty())
            return false;

        const auto tAtlas0 = std::chrono::steady_clock::now();
        const bool atlasChanged = atlasHash != rt.cachedAtlasHash || !rt.hybrid.HasGeometry();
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
        rt.cachedAtlasHash = atlasHash;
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
    // Retire frame-local targets once their readback or export completes.
    graph.SetSceneNamespace(frameScene);
    for (const auto& draw : scene.draws) {
        if (draw.albedoTexture)
            graph.ImportTexture(draw.albedoTexture);
        if (draw.sphereTexture)
            graph.ImportTexture(draw.sphereTexture);
    }

    RayGraphHandles handles;
    RayPipelineImports imports;
    imports.finalOutput = rt.finalTarget;
    imports.hybrid = &rt.hybrid;
    scene.gtaoFrameIndex = rt.previousCortao == inConfig.useCortao ? rt.gtaoFrameIndex : 0;
    imports.gtaoHistory = rt.gtaoHistory;
    if (keepHistory)
        imports.aaHistory = rt.taaHistory;
    if (!BuildRayPipelineGraph(graph, rt.programs, scene, handles, imports))
        return false;

    if (handles.aaHistory) {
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

    // Inspect surfels after storing the unmodified TAA / screen history.
    if (handles.hybridGiTex && scene.config.surfelDebug != SurfelDebugView::Off) {
        const auto diagnostics = rt.hybrid.SurfelDebugTexture(scene.config.surfelDebug);
        auto debug = graph.AddPass("RaySurfelDebugView");
        debug.UseColorBuffer(handles.finalAa, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
        debug.AllowPassCulling(false);
        const auto* lib = &rt.programs;
        debug.SetRenderFunc([diagnostics, lib, width, height](RenderGraphContext& ctx) {
            auto& cmd = ctx.Commands();
            cmd.SetViewport(Viewport{0, 0, width, height, 0.f, 1.f});
            cmd.SetTexture(0, diagnostics);
            cmd.DrawMesh(lib->FullscreenMesh(), RayIdentityMatrix(), lib->CopyMat());
        });
    }

    if (!graph.End(reason))
        return false;

    const auto tExec0 = std::chrono::steady_clock::now();
    GraphicsFence fence;
    const auto exec = graph.Execute(&fence, &reason);
    if (!exec)
        return false;

    // Keep one frame's transient attachments available for the next replay.
    // With several shadow faces the old fixed limit evicted the first targets
    // before they could be reused. This is an idle cache ceiling, not a reservation.
    constexpr std::size_t mib = 1024u * 1024u;
    const auto stats = graph.Stats();
    const auto targetCount = stats.transientTextures + stats.persistentTextures;
    const auto frameBytes = std::size_t(width) * height * 8u * targetCount;
    rt.host->SetTargetPoolBudget(std::clamp(frameBytes, 128 * mib, 384 * mib));
    if (!sharedDevice && fence.IsValid() && !fence.Wait(15000)) {
        reason = "ray_hybrid_fence_timeout";
        return false;
    }
    const auto tRead0 = std::chrono::steady_clock::now();
    FrameCopy copy{};
    if (sharedDevice)
        copy.shared = graphics::ShareFrameTarget(rt.finalTarget, width, height, *sharedDevice);
    if (copy.shared && copy.shared->ready.valid())
        rt.pendingExport = copy.shared->ready;
    RenderTargetReadback rb;
    if (!copy.shared && !rt.host->ReadTarget(rt.finalTarget, rb, reason))
        return false;
    const auto tRetire = std::chrono::steady_clock::now();
    // Keep just the previous film. Replay IDs are local to this frame.
    if (!rt.pendingExport.valid() &&
        !rt.host->UnloadScene(frameScene, reason, rt.taaHistory, rt.gtaoHistory))
        return false;
    rt.hybrid.CommitFrame();
    rt.prevView = scene.camera.view;
    rt.prevViewProj = RayMultiplyMatrix(scene.camera.view, scene.camera.proj);
    rt.hasPrevCamera = true;
    if (profileEnabled) {
        const auto tEnd = std::chrono::steady_clock::now();
        const auto memory = rt.host->MemoryStats();
        std::fprintf(
            stderr,
            "[hybrid-profile] mode=%s half=%d slice=%u atlas=%.1fms geom=%.1fms "
            "graph=%.1fms exec=%.1fms read=%.1fms retire=%.1fms total=%.1fms historyFrame=%u "
            "created=%llu reused=%llu idleMiB=%.2f targets=%u transfer=%s deferred=%d previousWait=%.2fms "
            "uploads=%llu replayHits=%llu replayMiB=%.2f\n",
            rt.hybrid.UsesRayQuery() ? "RayQuery" : "ComputeBVH",
            scene.config.hybridHalfRes ? 1 : 0, scene.config.hybridSurfelTimeSlice, atlasMs, geomMs,
            msSince(tGraph0, tExec0), msSince(tExec0, tRead0), msSince(tRead0, tRetire),
            previousRetireMs + msSince(tRetire, tEnd), msSince(tFrameStart, tEnd),
            rt.hybrid.FrameIndex(), static_cast<unsigned long long>(memory.targetCreations),
            static_cast<unsigned long long>(memory.targetReuses),
            double(memory.pooledTargetBytes) / (1024 * 1024), targetCount,
            copy.shared ? "gpu" : "cpu", rt.pendingExport.valid() ? 1 : 0, previousWaitMs,
            static_cast<unsigned long long>(memory.replayUploads),
            static_cast<unsigned long long>(memory.replayReuses),
            double(memory.pooledReplayBytes) / (1024 * 1024));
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

    if (!copy.shared) {
        static std::atomic<std::uint64_t> uploadVersion{1u};
        ModelReplayResource upload;
        upload.key = {0x9200000000000001ull,
                      uploadVersion.fetch_add(1u, std::memory_order_relaxed)};
        upload.kind = ReplayResourceKind::Texture;
        RgbaImage img;
        img.width = width;
        img.height = height;
        img.pixels = std::move(rb.bytes);
        img.pixels.Seal();
        upload.texture.levels.push_back(std::move(img));
        copy.source = upload.key;
        compiled.resources.push_back(std::move(upload));
    }
    copy.destination = compiled.finalColor;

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

    if (useScreenAo) {
        rt.previousCortao = inConfig.useCortao;
        rt.gtaoFrameIndex = scene.gtaoFrameIndex + 1;
    }
    rt.previousSource = source;
    rt.previousPlaying = sceneList.playing;
    rt.previousFov = sceneList.camera.fovDegrees;
    rt.frameComplete = true;
    outFrame = std::move(compiled);
    reason.clear();
    return true;
}

} // namespace

void ApplySceneLight(const render::SceneLightSnapshot& light, RayConfig& config) {
    if (!light.enabled) {
        config.sunIntensity = 0;
        return;
    }
    // Use the MMD light's peak channel as the implicit environment strength.
    // This keeps the sky's chromaticity even under a saturated key light.
    const bool implicitSky = !config.iblExplicit && !config.HasIblColors() &&
                             !config.skyColorExplicit && config.skyboxTexturePath.empty();
    const float ambient = std::max(0.f, *std::max_element(light.color.begin(), light.color.end()));
    for (int c = 0; c < 3; ++c) {
        const float tint = std::max(0.f, light.color[c]);
        config.sunColor[c] *= tint;
        if (implicitSky) {
            config.skyZenithColor[c] *= ambient;
            config.skyHorizonColor[c] *= ambient;
            config.skyGroundColor[c] *= ambient;
            config.fogColor[c] *= ambient;
        }
    }
}

std::array<float, 3> LinearAlbedo(const RayMaterialParams& material) {
    std::array<float, 3> result{};
    for (int c = 0; c < 3; ++c) {
        const float v = std::clamp(material.albedo[c], 0.f, 1.f);
        result[c] = v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
    }
    return result;
}

float DecodeAccessoryIor(float channel) {
    return std::clamp(1.f + 18.f * channel, 1.f, 2.8f);
}

RayMaterialParams ResolveSceneMaterial(const render::SceneDrawItem& item, const RayConfig& config) {
    const auto& m = item.material;
    const bool accessory = item.sceneObject >= 257;
    RayMaterialParams out;
    out.doubleSided = m.doubleSided;
    out.castShadow = !m.additive;
    // The .x importer keeps the original diffuse in ambient. The fixed
    // function lighting scale applies to diffuse and specular only.
    for (int c = 0; c < 3; ++c)
        out.albedo[c] = std::clamp(accessory ? m.ambient[c] : m.diffuse[c], 0.f, 1.f);
    out.albedo[3] = std::clamp(m.diffuse[3], 0.f, 1.f);
    const float specular =
        std::clamp((.299f * m.specular[0] + .587f * m.specular[1] + .114f * m.specular[2]) *
                       (accessory ? 10.f : 1.f),
                   0.f, 1.f);
    const float power = std::log2(std::max(1.f, m.shininess));
    out.smoothness = std::clamp((.22f + .095f * power) * (.75f + .35f * specular), .15f, .9f);
    if (accessory)
        out.metalness = std::clamp(m.specular[0] * 10.f, 0.f, 1.f);
    else if (m.shininess >= 18.f)
        out.metalness = std::clamp((specular - .45f) * .75f, 0.f, .6f);

    const bool glass = accessory && !m.additive && m.diffuse[3] < .99f * m.objectOpacity &&
                       (m.specular[1] > 0.f || m.specular[2] > 0.f);
    const bool monitor = m.screenUv[0] > 0.f;
    if (accessory && m.additive) {
        // The accessory's emissive colour is the source for Add. The camera
        // layer applies its own texture alpha and never enters the light list.
        if (*std::max_element(m.emissive.begin(), m.emissive.end()) > 0.f)
            std::copy_n(m.emissive.data(), 3, out.albedo.begin());
    } else if (glass) {
        out.shadingModel = RayShadingModel::Glass;
        // The accessory importer scales specular RGB by 0.1. The example
        // encoder stores power = 128 - 512 * perceptual roughness.
        out.glassIor = config.glassIorOverride.value_or(DecodeAccessoryIor(m.specular[1]));
        out.glassExtinction = std::max(0.f, m.specular[2] * 200.f);
        out.smoothness = 1.f - std::clamp((128.f - m.shininess) / 512.f, 0.f, 1.f);
        out.customDataA = 1.f - 1.f / out.glassIor;
        out.metalness = 0.f;
        const float r = (out.glassIor - 1.f) / (out.glassIor + 1.f);
        out.specularF0.fill(r * r);
    } else if (accessory && !monitor && !m.additive &&
               *std::max_element(m.emissive.begin(), m.emissive.end()) > 0.f) {
        out.shadingModel = RayShadingModel::Emissive;
        const float peak = std::max(1.f, *std::max_element(m.emissive.begin(), m.emissive.end()));
        out.emissiveIntensity = peak * std::max(0.f, config.emissionScale);
        for (int c = 0; c < 3; ++c) {
            const float v = std::max(0.f, m.emissive[c]);
            out.customDataB[c] = (v >= 1.f ? v : std::pow(v, 2.2f)) / peak;
        }
    } else if (accessory && config.packedXMaterials && !monitor) {
        // Packed opaque accessories encode independent smoothness and IOR.
        // The ordinary Phong conversion above couples power to specular RGB.
        out.smoothness = std::clamp(m.shininess / 128.f, 0.f, 1.f);
        const float ior = DecodeAccessoryIor(m.specular[2]);
        const float r = (ior - 1.f) / (ior + 1.f);
        out.specularF0.fill(r * r);
    } else if (!accessory && m.diffuse[0] > m.diffuse[2] + .06f && m.diffuse[0] >= .75f &&
               m.diffuse[1] >= .55f && m.diffuse[2] >= .4f && m.shininess <= 15.f) {
        out.shadingModel = RayShadingModel::Skin;
        out.customDataA = .45f;
        out.customDataB = {.95f, .45f, .32f};
        out.smoothness = std::min(out.smoothness, .4f);
    }
    ForMaterialOverrides(config, item, [&](const RayMaterialOverride& ov) {
        if (ov.shadingModel) {
            out.shadingModel = *ov.shadingModel;
            if (*ov.shadingModel == RayShadingModel::Emissive)
                out.customDataB = {};
        }
        if (ov.albedo)
            std::copy_n(ov.albedo->data(), 3, out.albedo.begin());
        if (ov.smoothness)
            out.smoothness = std::clamp(*ov.smoothness, 0.f, 1.f);
        if (ov.metalness)
            out.metalness = std::clamp(*ov.metalness, 0.f, 1.f);
        if (ov.emissiveIntensity)
            out.emissiveIntensity = std::max(*ov.emissiveIntensity, 0.f);
        if (ov.normalScale)
            out.normalScale = *ov.normalScale;
        if (ov.parallaxScale)
            out.parallaxScale = *ov.parallaxScale;
    });
    // The input encoding chooses how to decode smoothness. Hybrid shading
    // must then use the same dielectric/conductor mixture as the path tracer.
    if ((config.hybridRtEnabled || (accessory && config.packedXMaterials)) && !monitor &&
        !m.additive && out.shadingModel == RayShadingModel::Default)
        out.customDataA = 1.f;
    if (out.shadingModel == RayShadingModel::Emissive && out.customDataB == std::array<float, 3>{})
        out.customDataB = LinearAlbedo(out);
    return out;
}

void ResetRayHybridBridge() {
    auto& rt = GetHybridBridgeRuntime();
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
    cfg.tonemapOperator = RayTonemapOperator::ACES;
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
        cfg.hybridSurfelGi = display.hybridRt.surfelGi;
        cfg.hybridSsrPtFallback = display.hybridRt.ssrPtFallback;
        cfg.hybridSvgf = display.hybridRt.svgf;
        ApplyHybridQuality(cfg, display.hybridRt.quality);
        if (cfg.hybridRtEnabled && cfg.hybridSsrPtFallback)
            cfg.enableSSR = true;
    }
    if (cfg.hybridRtEnabled && cfg.hybridSurfelGi) {
        cfg.surfelDebug = display.hybridRt.surfelDebug;
        cfg.freezeSurfels = display.hybridRt.freezeSurfels;
    }
    cfg.SetAoMode(display.hybridRt.ao);
    return cfg;
}

// MMD bakes its camera pivot and rotation into each world matrix. Restore
// PMM space before fitting lights, evaluating height fog and building the BVH.
static render::SceneRenderList WorldSpaceScene(const render::SceneRenderList& source) {
    auto scene = source;
    const auto orbit = ToMat4(source.camera.world);
    const auto inverse = RayInverseRigid(orbit);
    const auto view = RayMultiplyMatrix(orbit, ToMat4(source.camera.view));
    std::copy_n(view.m, 16, scene.camera.view.begin());
    scene.camera.world = render::SceneCameraSnapshot{}.world;
    for (auto& draw : scene.draws) {
        if (draw.accessoryPlacement) {
            draw.world = *draw.accessoryPlacement;
        } else if (draw.world == source.camera.world) {
            draw.world = scene.camera.world;
        } else {
            const auto world = RayMultiplyMatrix(ToMat4(draw.world), inverse);
            std::copy_n(world.m, 16, draw.world.begin());
        }
    }
    const auto& d = source.light.direction;
    for (int i = 0; i < 3; ++i)
        scene.light.direction[i] =
            d[0] * inverse.m[i] + d[1] * inverse.m[4 + i] + d[2] * inverse.m[8 + i];
    return scene;
}

bool BuildRaySceneFrame(const render::SceneRenderList& source, const RayConfig& inConfig,
                        RenderFrame& outFrame, std::string& reason, bool* reusedSchedule,
                        const HiZDispatch& hiz, const ViewportDisplayBackground* display,
                        std::optional<std::array<std::uint8_t, 16>> sharedDevice) {
    std::optional<render::SceneRenderList> normalized;
    if (source.camera.world != render::SceneCameraSnapshot{}.world)
        normalized = WorldSpaceScene(source);
    const auto& sceneList = normalized ? *normalized : source;
    if (reusedSchedule)
        *reusedSchedule = false;
    const std::uint32_t width = sceneList.camera.width;
    const std::uint32_t height = sceneList.camera.height;
    if (!width || !height) {
        reason = "ray_scene_invalid_extent";
        return false;
    }

    // A switch between live and replay rendering breaks the motion history
    // even if both renders target the same timeline frame.
    thread_local bool previousHybrid = false;
    if (WantsHybridRt(inConfig, sceneList)) {
        std::string hybridReason;
        if (TryBuildRayHybridSceneFrame(sceneList, inConfig, outFrame, hybridReason, display,
                                        sharedDevice)) {
            previousHybrid = true;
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

    const bool useScreenAo = inConfig.enableSSDO;
    if (previousHybrid)
        GetHybridBridgeRuntime().frameComplete = false;
    if (previousHybrid || !useScreenAo || bridge.width != width || bridge.height != height ||
        HistoryDiscontinuous(sceneList.source, bridge.previousSource)) {
        if (bridge.gtaoHistory)
            Graphics::Destroy(bridge.gtaoHistory);
        bridge.gtaoHistory = {};
        bridge.gtaoFrameIndex = 0;
        bridge.prevWorld.clear();
        bridge.prevVertices.clear();
    }
    previousHybrid = false;
    HybridFrameMeshes motionMeshes;
    decltype(bridge.prevWorld) worlds;
    decltype(bridge.prevVertices) vertices, motion;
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
    ApplySceneLight(sceneList.light, scene.config);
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

    BindEnvironment(scene, bridge.envCache);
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
        const bool accessory = item.sceneObject >= 257;
        const float alpha = std::clamp(item.material.diffuse[3], 0.f, 1.f);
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
        if (useScreenAo) {
            const auto subset = (std::uint64_t(item.sceneObject) << 32u) |
                                static_cast<std::uint32_t>(item.sceneSubset);
            worlds[subset] = md.world;
            if (const auto prev = bridge.prevWorld.find(subset); prev != bridge.prevWorld.end()) {
                md.prevWorld = prev->second;
                md.hasPrevWorld = true;
            }
            const auto id = item.vertices->key.id;
            if (vertices.emplace(id, item.vertices).second) {
                auto prev = bridge.prevVertices.find(id);
                if (prev != bridge.prevVertices.end() &&
                    prev->second->key.version != item.vertices->key.version &&
                    prev->second->bytes.size() == item.vertices->bytes.size() &&
                    item.vertices->bytes.size() % vStride == 0)
                    motion[id] = motionMeshes.Motion(*item.vertices, *prev->second, vStride,
                                                     item.vertexLayout);
            }
            if (auto m = motion.find(id); md.hasPrevWorld && m != motion.end()) {
                auto motionDraw = drawDesc;
                motionDraw.vertices = m->second->key;
                md.motionMesh = bridge.compiler.ImportExternalMesh(motionDraw, m->second,
                                                                   item.indices, meshReason);
                if (md.motionMesh)
                    importedMeshes.push_back(md.motionMesh);
            }
        }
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
        PrepareSurface(item, scene.config, md, getCachedTex2D);
        ImportSurfaceTextures(item.material, md, importTex);
        md.screenUv = item.material.screenUv;
        sources.push_back(&item);
        scene.draws.push_back(std::move(md));
    }

    const bool useTaa = scene.config.aaMode == RayAntiAliasingMode::TAA;
    if (useTaa) {
        const auto jitterUv = RayHaltonJitterUv(bridge.taaFrameIndex++, width, height);
        scene.taaJitterUv = jitterUv;
        scene.camera.proj = RayApplyProjectionJitter(scene.camera.proj, jitterUv);
    }
    const bool keepHistory = useTaa || NeedsScreen(sceneList);
    if (keepHistory || (useScreenAo && !bridge.gtaoHistory)) {
        graphics::RenderTextureDesc histDesc;
        histDesc.width = width;
        histDesc.height = height;
        histDesc.format = GraphicsFormat::Rgba8Unorm;
        histDesc.access = graphics::TextureAccess::ColorAttachment |
                          graphics::TextureAccess::Sampled | graphics::TextureAccess::CopySource;
        if (keepHistory) {
            importedTaaHistory = Graphics::CreateRenderTexture(histDesc, reason);
            if (!importedTaaHistory)
                return false;
        }
        if (useScreenAo && !bridge.gtaoHistory) {
            histDesc.format = GraphicsFormat::Rgba16Float;
            bridge.gtaoHistory = Graphics::CreateRenderTexture(histDesc, reason);
            if (!bridge.gtaoHistory)
                return false;
        }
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
    imports.gtaoHistory = bridge.gtaoHistory;
    scene.gtaoFrameIndex = bridge.previousCortao == inConfig.useCortao ? bridge.gtaoFrameIndex : 0;
    scene.hasPrevCamera = scene.gtaoFrameIndex != 0;
    scene.prevView = bridge.prevView;
    scene.prevViewProj = bridge.prevViewProj;
    bridge.gtaoFrameIndex = 0;
    if (keepHistory)
        imports.aaHistory = importedTaaHistory;
    if (!BuildRayPipelineGraph(graph, bridge.programs, scene, handles, imports)) {
        reason = "ray_pipeline_graph_build_failed";
        return false;
    }
    if (handles.aaHistory) {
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
    for (auto& t : compiled.targets) {
        if (t.id == importedTaaHistory.value || t.id == bridge.gtaoHistory.value) {
            t.history = ClearColor{0, 0, 0, t.id == importedTaaHistory.value ? 1.f : 0.f};
            t.initialized = false;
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

    if (useScreenAo) {
        bridge.previousCortao = inConfig.useCortao;
        bridge.gtaoFrameIndex = scene.gtaoFrameIndex + 1;
        bridge.previousSource = sceneList.source;
        bridge.width = width;
        bridge.height = height;
        bridge.prevView = scene.camera.view;
        bridge.prevViewProj = RayMultiplyMatrix(scene.camera.view, scene.camera.proj);
        bridge.prevWorld = std::move(worlds);
        bridge.prevVertices = std::move(vertices);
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
