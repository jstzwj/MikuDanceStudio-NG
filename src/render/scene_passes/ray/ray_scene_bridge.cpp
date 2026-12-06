#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/graphics_frame_compiler.hpp"
#include "mikudancestudio/ray_render_passes.hpp"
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

// Persistent offline RenderGraph compiler & RayProgramLibrary shared by
// live editor Viewport and ExportJob frames. Protected by a mutex so parallel
// export jobs and viewport frames remain thread-safe.
struct CachedDiskTexture {
    TextureHandle handle{};
    float rgbmMaxRange = 0.0f;
};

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

} // namespace

SceneRenderPath ResolveSceneRenderPath(const SceneDisplayOptions& display) {
    if (const char* env = std::getenv("MDS_RENDER_PATH")) {
        std::string v(env);
        for (char& ch : v)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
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

bool BuildRaySceneFrame(const RenderFrame& legacyFrame, const RayConfig& inConfig,
                        std::uint32_t width, std::uint32_t height, RenderFrame& outFrame,
                        std::string& reason) {
    if (!width || !height) {
        reason = "ray_scene_invalid_extent";
        return false;
    }

    auto& bridge = GetBridgeRuntime();
    std::lock_guard<std::mutex> lock(bridge.mutex);
    auto scope = bridge.compiler.Activate();

    if (!bridge.initialized) {
        if (!bridge.programs.Initialize(reason))
            return false;
        bridge.initialized = true;
    }

    // 1. Locate main scene pass ("scene" in SceneFrameProducer, "main" in legacy builders)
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

    // Index legacy resources by id for zero-copy external handle import
    std::unordered_map<std::uint64_t, std::shared_ptr<const ModelReplayResource>> legacyResources;
    legacyResources.reserve(legacyFrame.resources.size());
    for (const auto& res : legacyFrame.resources) {
        legacyResources[res.key.id] = std::make_shared<ModelReplayResource>(res);
    }

    // Track temporary per-frame handles so we clean them up right after compilation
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

    auto importTex = [&](ReplayResourceKey key) -> TextureHandle {
        if (!key.id)
            return {};
        if (const auto it = textureMap.find(key.id); it != textureMap.end())
            return it->second;
        const auto rit = legacyResources.find(key.id);
        if (rit == legacyResources.end() || rit->second->kind != ReplayResourceKind::Texture)
            return {};
        std::string texReason;
        const auto h = bridge.compiler.ImportExternalTexture(rit->second, texReason);
        if (h) {
            textureMap[key.id] = h;
            importedTextures.push_back(h);
        }
        return h;
    };

    RaySceneInputs scene;
    scene.width = width;
    scene.height = height;
    scene.config = inConfig;
    scene.camera.view =
        RayLookAtLH({0.0f, 10.0f, -45.0f}, {0.0f, 10.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    scene.camera.proj =
        RayPerspectiveFovLH(30.0f * 3.14159265f / 180.0f, float(width) / float(height), 0.5f, 1000.0f);
    scene.camera.nearZ = 0.5f;
    scene.camera.farZ = 1000.0f;
    scene.shadowNearZ = 1.0f;
    scene.shadowFarZ = 240.0f;
    scene.camera.tanHalfFovY = std::tan(15.0f * 3.14159265f / 180.0f);
    scene.camera.tanHalfFovX = scene.camera.tanHalfFovY * (float(width) / float(height));
    scene.camera.viewInverse = RayInverseRigid(scene.camera.view);

    // Load optional HDR/LDR equirectangular skybox & per-light IES LUTs configured in `.ray.txt`
    if (!scene.config.skyboxTexturePath.empty()) {
        scene.skyboxTexture = getCachedEnv(scene.config.skyboxTexturePath, scene.skyboxMaxRange);
    }
    for (std::size_t li = 0; li < scene.config.lights.size(); ++li) {
        if (!scene.config.lights[li].iesProfilePath.empty())
            scene.lightIesTextures[li] = getCachedIes(scene.config.lights[li].iesProfilePath);
    }

    bool hasCamera = false;
    std::vector<ModelReplayDraw> groundLineDraws;
    std::vector<std::shared_ptr<const ModelReplayResource>> groundLineResources;

    if (mainPass) {
        for (const auto& d : mainPass->draws) {
            // Preserve MMD ground grid lines (drawn after AA onto finalColor using main depth)
            if (d.sceneObject == 0 && d.pipeline.vertexLayout == rhi::VertexLayout::PositionColor &&
                d.pipeline.topology == PrimitiveTopology::LineList) {
                ModelReplayDraw gd = d;
                gd.pipeline.stencil = false;
                gd.pipeline.raster.cull = BatchCull::None;
                gd.pipeline.raster.depthTest = true;
                gd.pipeline.raster.depthWrite = false;
                gd.pipeline.raster.alphaBlend = false;
                if (const auto it = legacyResources.find(gd.vertices.id); it != legacyResources.end())
                    groundLineResources.push_back(it->second);
                if (gd.indexed) {
                    if (const auto it = legacyResources.find(gd.indices.id);
                        it != legacyResources.end())
                        groundLineResources.push_back(it->second);
                }
                groundLineDraws.push_back(std::move(gd));
                continue;
            }
            // Skip ground/background quads, auxiliary outlines/projected shadows, depth-only passes
            if (d.sceneObject == 0 || d.sceneAuxiliary.has_value() ||
                d.pipeline.shadow.mode == BuiltinShadowMode::Depth ||
                d.pipeline.vertexLayout == rhi::VertexLayout::PositionColor ||
                d.pipeline.raster.cull == BatchCull::Clockwise) {
                continue;
            }

            if (!hasCamera) {
                scene.camera.view = ToMat4(d.pipeline.shader.view);
                scene.camera.viewInverse = RayInverseRigid(scene.camera.view);
                scene.camera.proj = ToMat4(d.pipeline.shader.projection);
                const float p0 = std::fabs(scene.camera.proj.m[0]);
                const float p5 = std::fabs(scene.camera.proj.m[5]);
                if (p0 > 1e-4f)
                    scene.camera.tanHalfFovX = 1.0f / p0;
                if (p5 > 1e-4f)
                    scene.camera.tanHalfFovY = 1.0f / p5;
                hasCamera = true;
                // Sync sun direction with MMD's directional light 0 when active
                if (d.pipeline.shader.lights[0].enabled) {
                    const float lx = -d.pipeline.shader.lights[0].direction[0];
                    const float ly = -d.pipeline.shader.lights[0].direction[1];
                    const float lz = -d.pipeline.shader.lights[0].direction[2];
                    if (lx * lx + ly * ly + lz * lz > 1e-4f)
                        scene.config.sunDirection = RayNormalize3({lx, ly, lz});
                }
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

            const auto& dif = (d.pipeline.shader.nativeDiffuse[3] > 0.005f)
                                  ? d.pipeline.shader.nativeDiffuse
                                  : d.pipeline.shader.diffuse;
            const auto& amb = d.pipeline.shader.materialAmbient;
            const auto& spc = d.pipeline.shader.specular;
            const auto& emi = d.pipeline.shader.emissive;
            const float power = d.pipeline.shader.shininess;
            const float alpha = std::clamp(dif[3], 0.0f, 1.0f);
            if (alpha <= 0.005f)
                continue;

            std::string meshReason;
            const MeshHandle meshHandle =
                bridge.compiler.ImportExternalMesh(d, vIt->second, iRes, meshReason);
            if (!meshHandle)
                continue;
            importedMeshes.push_back(meshHandle);

            RayMeshDraw md;
            md.mesh = meshHandle;
            md.world = ToMat4(d.pipeline.shader.world);
            for (std::size_t st = 0; st < 3; ++st) {
                if (d.pipeline.shader.layout.stages[st].role == MaterialTextureRole::Base &&
                    d.textures[st].id != 0) {
                    md.albedoTexture = importTex(d.textures[st]);
                    break;
                }
            }

            // Auto-convert PMD/PMX material to Ray-MMD PBR G-Buffer parameters
            md.material.albedo = {std::clamp(dif[0] + amb[0] * 0.5f, 0.0f, 1.0f),
                                  std::clamp(dif[1] + amb[1] * 0.5f, 0.0f, 1.0f),
                                  std::clamp(dif[2] + amb[2] * 0.5f, 0.0f, 1.0f), alpha};
            const float specLum = 0.299f * spc[0] + 0.587f * spc[1] + 0.114f * spc[2];
            const float smoothFromPow =
                std::clamp(0.22f + 0.095f * std::log2((std::max)(power, 1.0f)), 0.18f, 0.88f);
            md.material.smoothness =
                std::clamp(smoothFromPow * (0.75f + 0.35f * specLum), 0.15f, 0.90f);
            md.material.metalness =
                (specLum > 0.45f && power >= 18.0f) ? std::clamp((specLum - 0.45f) * 0.75f, 0.0f, 0.60f)
                                                    : 0.0f;
            md.material.specularF0 = {0.04f, 0.04f, 0.04f};
            md.material.ssaoVisibility = 1.0f;
            md.material.doubleSided = (d.pipeline.raster.cull == BatchCull::None);
            md.material.castShadow = true;
            md.material.drawOutline = scene.config.enableOutline && (alpha >= 0.99f);
            md.material.outlineColor = scene.config.outlineColor;
            md.material.outlineWidth = scene.config.outlineWidth;
            md.material.outlineOpacity = scene.config.outlineOpacity;

            md.transparent = (alpha < 0.99f);
            const float emiLum = 0.299f * emi[0] + 0.587f * emi[1] + 0.114f * emi[2];
            if (md.transparent) {
                md.material.shadingModel = RayShadingModel::Default;
                if (specLum > 0.35f && power >= 15.0f) {
                    md.material.shadingModel = RayShadingModel::Glass;
                    md.material.customDataA = 0.35f;
                    md.material.specularF0 = {0.06f, 0.06f, 0.06f};
                }
            } else if (emiLum > 0.75f && specLum < 0.25f) {
                md.material.shadingModel = RayShadingModel::Emissive;
                md.material.emissiveIntensity = std::clamp(emiLum * 0.6f, 0.2f, 2.0f);
                md.material.customDataB = {emi[0], emi[1], emi[2]};
            } else if (dif[0] > dif[2] + 0.06f && dif[0] >= 0.75f && dif[1] >= 0.55f &&
                       dif[2] >= 0.40f && power <= 15.0f) {
                md.material.shadingModel = RayShadingModel::Skin;
                md.material.customDataA = 0.45f;
                md.material.customDataB = {0.95f, 0.45f, 0.32f};
                md.material.smoothness = (std::min)(md.material.smoothness, 0.40f);
            } else {
                md.material.shadingModel = RayShadingModel::Default;
            }

            // Apply optional per-material PBR overrides & texture maps from `.ray.txt`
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
                if (d.sceneSubset >= 0) {
                    if (const auto itSub =
                            scene.config.materialOverrides.find(std::to_string(d.sceneSubset));
                        itSub != scene.config.materialOverrides.end())
                        applyOverride(itSub->second);
                }
            }
            scene.draws.push_back(std::move(md));
        }
    }

    // Cross-frame Halton(2,3) subpixel jitter & persistent history target when TAA is enabled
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

    // 2. Build & compile the complete 19-pass Ray-MMD RenderGraph (single source of truth!)
    graphics::RenderTextureDesc depthDesc;
    depthDesc.width = width;
    depthDesc.height = height;
    depthDesc.format = GraphicsFormat::Depth32FloatStencil8;
    depthDesc.access = static_cast<std::uint32_t>(graphics::TextureAccess::DepthStencilAttachment);
    importedMainDepth = Graphics::CreateRenderTexture(depthDesc, reason);
    if (!importedMainDepth)
        return false;

    RenderGraphOptions graphOpts;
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
    if (useTaa && importedTaaHistory) {
        // Mark the TAA history target as a cross-frame RGBA8 history target so
        // SceneRenderer preserves its contents across frames (and initializes cleanly on frame 0).
        for (auto& t : compiled.targets) {
            if (t.id == importedTaaHistory.value) {
                t.history = ClearColor{0, 0, 0, 1};
                t.initialized = false;
                break;
            }
        }
    }

    compiled.source = legacyFrame.source;

    // 3. Optional MMD ground grid overlay on target 1 (finalColor) with target 2 (mainDepth)
    if (!groundLineDraws.empty()) {
        for (const auto& res : groundLineResources) {
            const bool exists = std::any_of(
                compiled.resources.begin(), compiled.resources.end(),
                [&](const ModelReplayResource& r) { return r.key.id == res->key.id; });
            if (!exists)
                compiled.resources.push_back(*res);
        }
        FramePass p;
        p.name = "ray_ground_grid";
        p.color = FrameAttachment{1u, AttachmentLoad::Load, AttachmentStore::Store, {0, 0, 0, 1}};
        p.depthStencil =
            FrameAttachment{2u, AttachmentLoad::Load, AttachmentStore::Store, {}, 1.0f, 0};
        p.draws = std::move(groundLineDraws);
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

} // namespace mikudancestudio::ray
