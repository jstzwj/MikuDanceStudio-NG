#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/graphics_frame_compiler.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_render_passes.hpp"
#include "mikudancestudio/ray_rt_passes.hpp"
#include "ray_texture_io.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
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

// Persistent offline RenderGraph compiler, RayProgramLibrary, and optional
// Lavapipe software RT host shared by live editor Viewport and ExportJob frames.
struct BridgeRuntime {
    std::mutex mutex;
    OfflineRenderGraphCompiler compiler;
    RayProgramLibrary programs;
    std::unordered_map<std::string, CachedDiskTexture> envCache;
    std::unordered_map<std::string, TextureHandle> tex2dCache;
    std::unordered_map<std::string, TextureHandle> iesCache;
    std::uint32_t taaFrameIndex = 0;
    std::uint64_t rtFrameCounter = 1;
    std::unique_ptr<GraphicsHost> rtHost;
    bool rtHostAttempted = false;
    bool initialized = false;
};

BridgeRuntime& GetBridgeRuntime() {
    static BridgeRuntime rt;
    return rt;
}

std::array<float, 3> SampleTextureAverage(const std::shared_ptr<const ModelReplayResource>& tex) {
    if (!tex || tex->texture.levels.empty())
        return {1.0f, 1.0f, 1.0f};
    const auto& lvl = tex->texture.levels.front();
    if (lvl.pixels.size() < 4)
        return {1.0f, 1.0f, 1.0f};
    double r = 0.0, g = 0.0, b = 0.0;
    const std::size_t px = lvl.pixels.size() / 4;
    const std::size_t step = (std::max<std::size_t>)(1, px / 256);
    std::size_t count = 0;
    for (std::size_t i = 0; i < px; i += step) {
        r += double(lvl.pixels[i * 4 + 0]) / 255.0;
        g += double(lvl.pixels[i * 4 + 1]) / 255.0;
        b += double(lvl.pixels[i * 4 + 2]) / 255.0;
        ++count;
    }
    if (!count)
        return {1.0f, 1.0f, 1.0f};
    return {float(r / count), float(g / count), float(b / count)};
}

// Render the SceneRenderList through Lavapipe software ray tracing (pure RT
// RenderGraph, isolated multi-host GraphicsHost) and wrap the RGBA8 result as
// a validated RenderFrame FrameCopy pass onto target 1.
bool TryBuildSoftwareRTFrame(BridgeRuntime& bridge, const render::SceneRenderList& sceneList,
                             const RayConfig& inConfig, RenderFrame& outFrame,
                             std::string& reason) {
    const std::uint32_t width = sceneList.camera.width;
    const std::uint32_t height = sceneList.camera.height;
    if (!width || !height)
        return false;

    if (!bridge.rtHostAttempted) {
        bridge.rtHostAttempted = true;
        std::string hostReason;
        auto candidate =
            GraphicsHost::CreateOffscreenSoftware(64, 64, GraphicsDeviceType::Vulkan, hostReason);
        if (candidate && candidate->Info().features.rayQuery) {
            bridge.rtHost = std::move(candidate);
        }
    }
    if (!bridge.rtHost)
        return false;

    // Build posed world-space triangles + per-subset material albedo.
    RayRTMeshInput sceneMesh;
    sceneMesh.roughness = 0.48f;
    sceneMesh.metallic = 0.04f;
    std::uint32_t baseVertex = 0;
    for (const auto& d : sceneList.draws) {
        if (!d.vertices || d.vertices->bytes.empty() || !d.indices || d.indices->bytes.empty())
            continue;
        if (d.material.diffuse[3] <= 0.05f)
            continue;
        const std::size_t stride = 32u + AdditionalVertexUvs(d.vertexLayout) * 16u;
        const auto* vBytes = reinterpret_cast<const std::uint8_t*>(d.vertices->bytes.data());
        const std::size_t vTotal = d.vertices->bytes.size() / stride;
        if (vTotal < 3)
            continue;
        const bool u32 = (d.indices->indexFormat == rhi::IndexFormat::UInt32);
        const std::size_t elemSize = u32 ? 4u : 2u;
        const std::size_t idxTotal = d.indices->bytes.size() / elemSize;
        if (d.firstIndex >= idxTotal)
            continue;
        const std::uint32_t count =
            (std::min<std::uint32_t>)(d.indexCount, std::uint32_t(idxTotal - d.firstIndex));
        const std::uint32_t tris = count / 3;
        if (!tris)
            continue;

        const auto texTint = SampleTextureAverage(d.material.baseTexture);
        const std::array<float, 3> subAlbedo{
            std::clamp(d.material.diffuse[0] * texTint[0], 0.02f, 1.0f),
            std::clamp(d.material.diffuse[1] * texTint[1], 0.02f, 1.0f),
            std::clamp(d.material.diffuse[2] * texTint[2], 0.02f, 1.0f),
        };
        const auto& w = d.world;
        const auto xformPos = [&](const float* p) -> std::array<float, 3> {
            return {p[0] * w[0] + p[1] * w[4] + p[2] * w[8] + w[12],
                    p[0] * w[1] + p[1] * w[5] + p[2] * w[9] + w[13],
                    p[0] * w[2] + p[1] * w[6] + p[2] * w[10] + w[14]};
        };
        const auto* iBytes = reinterpret_cast<const std::uint8_t*>(d.indices->bytes.data());
        for (std::uint32_t t = 0; t < tris; ++t) {
            std::uint32_t idx[3];
            bool valid = true;
            for (int k = 0; k < 3; ++k) {
                const std::size_t pos = std::size_t(d.firstIndex + t * 3 + k) * elemSize;
                if (u32) {
                    std::memcpy(&idx[k], iBytes + pos, 4);
                } else {
                    std::uint16_t u16 = 0;
                    std::memcpy(&u16, iBytes + pos, 2);
                    idx[k] = u16;
                }
                if (idx[k] >= vTotal) {
                    valid = false;
                    break;
                }
            }
            if (!valid)
                continue;
            std::array<float, 3> nSum{0, 0, 0};
            for (int k = 0; k < 3; ++k) {
                float p[3], nrm[3];
                std::memcpy(p, vBytes + std::size_t(idx[k]) * stride, 12);
                std::memcpy(nrm, vBytes + std::size_t(idx[k]) * stride + 12, 12);
                const auto wp = xformPos(p);
                sceneMesh.positions.push_back(wp[0]);
                sceneMesh.positions.push_back(wp[1]);
                sceneMesh.positions.push_back(wp[2]);
                sceneMesh.indices.push_back(baseVertex++);
                nSum[0] += nrm[0];
                nSum[1] += nrm[1];
                nSum[2] += nrm[2];
            }
            sceneMesh.triangleNormals.push_back(nSum[0]);
            sceneMesh.triangleNormals.push_back(nSum[1]);
            sceneMesh.triangleNormals.push_back(nSum[2]);
            sceneMesh.triangleAlbedos.push_back(subAlbedo[0]);
            sceneMesh.triangleAlbedos.push_back(subAlbedo[1]);
            sceneMesh.triangleAlbedos.push_back(subAlbedo[2]);
        }
    }

    // Add a subtle studio floor so contact shadows and glossy reflections appear even on standalone models.
    RayRTMeshInput floorMesh;
    floorMesh.positions = {-120.0f, 0.0f, -120.0f, 120.0f,  0.0f, -120.0f,
                           120.0f,  0.0f, 120.0f,  -120.0f, 0.0f, 120.0f};
    floorMesh.indices = {0, 2, 1, 0, 3, 2};
    floorMesh.albedo = {0.72f, 0.74f, 0.78f};
    floorMesh.roughness = 0.25f;
    floorMesh.metallic = 0.05f;

    std::vector<RayRTMeshInput> rtMeshes;
    rtMeshes.push_back(std::move(floorMesh));
    if (!sceneMesh.indices.empty())
        rtMeshes.push_back(std::move(sceneMesh));

    RayConfig rtCfg = inConfig;
    if (sceneList.light.enabled) {
        const float lx = -sceneList.light.direction[0];
        const float ly = -sceneList.light.direction[1];
        const float lz = -sceneList.light.direction[2];
        if (lx * lx + ly * ly + lz * lz > 1e-4f)
            rtCfg.sunDirection = RayNormalize3({lx, ly, lz});
    }

    const Matrix4x4 viewInv = RayInverseRigid(ToMat4(sceneList.camera.view));
    const float p5 = std::fabs(sceneList.camera.projection[5]);
    RayRTCamera cam;
    cam.eye = {viewInv.m[12], viewInv.m[13], viewInv.m[14]};
    cam.target = {viewInv.m[12] + viewInv.m[8], viewInv.m[13] + viewInv.m[9],
                  viewInv.m[14] + viewInv.m[10]};
    cam.up = {viewInv.m[4], viewInv.m[5], viewInv.m[6]};
    cam.fovYRadians = (p5 > 1e-4f) ? (2.0f * std::atan(1.0f / p5)) : (30.0f * 3.14159265f / 180.0f);

    std::vector<std::uint8_t> rgba;
    {
        auto bindRT = bridge.rtHost->Bind();
        RayRTSceneResources resources;
        std::string rtErr;
        if (!resources.Build(rtMeshes, width, height, rtErr))
            return false;
        if (!resources.UpdateParams(cam, rtCfg, std::uint32_t(bridge.rtFrameCounter), rtErr))
            return false;

        RenderGraph rtGraph(*bridge.rtHost);
        if (!rtGraph.Begin(rtErr))
            return false;
        const auto rtHandles = ImportRayRTResources(rtGraph, resources);
        rtGraph.AddPass<RayTracedScenePass>("LavapipeSoftwareRTScene", resources, rtHandles);
        if (!rtGraph.End(rtErr))
            return false;

        GraphicsFence fence;
        if (!rtGraph.Execute(&fence, &rtErr) || !fence.Wait(30000))
            return false;
        if (!resources.ReadOutputRgba(rgba, rtErr))
            return false;
    }

    if (rgba.size() != std::size_t(width) * height * 4)
        return false;

    RenderFrame frame;
    frame.source = sceneList.source;
    frame.finalColor = 1u;
    const auto access = rhi::TextureAccess::ColorAttachment | rhi::TextureAccess::Sampled |
                        rhi::TextureAccess::CopySource;
    FrameTarget rtTarget;
    rtTarget.id = 1u;
    rtTarget.description = rhi::RenderTextureDesc{width, height, TextureFormat::Rgba8, access};
    frame.targets.push_back(std::move(rtTarget));

    ModelReplayResource upload;
    upload.key = {0x9000000000000001ull, bridge.rtFrameCounter++};
    upload.kind = ReplayResourceKind::Texture;
    upload.texture.srgb = false;
    RgbaImage img;
    img.width = width;
    img.height = height;
    img.pixels = std::move(rgba);
    upload.texture.levels.push_back(std::move(img));
    frame.resources.push_back(std::move(upload));

    FramePass copyPass;
    copyPass.name = "ray_software_rt_present";
    copyPass.copy = FrameCopy{frame.resources.back().key, 1u};
    frame.passes.push_back(std::move(copyPass));

    const auto check = ValidateRenderFrame(frame);
    if (!check) {
        reason = "ray_software_rt_frame_invalid: " + check.reason;
        return false;
    }
    outFrame = std::move(frame);
    reason.clear();
    return true;
}

} // namespace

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
        return cfg;
    }
    if (const char* env = std::getenv("MDS_RAY_CONFIG")) {
        if (*env && LoadRayConfigFile(std::filesystem::u8path(env), cfg))
            return cfg;
    }
    LoadRayConfigForScene(sceneHintPath, cfg);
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

    auto& bridge = GetBridgeRuntime();
    std::lock_guard<std::mutex> lock(bridge.mutex);

    // Honor `.ray.txt` `rt_enabled = true`: render via Lavapipe software ray
    // tracing on its own isolated GraphicsHost when rayQuery is supported,
    // falling back cleanly to the 19-pass raster Ray-MMD pipeline otherwise.
    if (inConfig.enableSoftwareRT) {
        std::string rtReason;
        if (TryBuildSoftwareRTFrame(bridge, sceneList, inConfig, outFrame, rtReason))
            return true;
    }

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
                                     inConfig.skyColorExplicit, inConfig.enableSoftwareRT))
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
        if (md.transparent && !md.additive) {
            md.material.shadingModel = RayShadingModel::Default;
            if ((specLum > 0.35f && power >= 15.0f) || (accessory && alpha <= 0.6f)) {
                md.material.shadingModel = RayShadingModel::Glass;
                md.material.customDataA = 0.35f;
                md.material.specularF0 = {0.06f, 0.06f, 0.06f};
            }
        } else if (emiLum > 0.75f && specLum < 0.25f) {
            md.material.shadingModel = RayShadingModel::Emissive;
            md.material.emissiveIntensity = std::clamp(emiLum * 0.6f, 0.2f, 2.0f);
            md.material.customDataB = {emi[0], emi[1], emi[2]};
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
