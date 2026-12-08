// Offline CPU path tracer for PMM scenes.
//
// Loads a PMM document through the shared editor scene pipeline, converts the
// resulting portable frame into a triangle soup with per-material shading data,
// runs the Monte-Carlo path tracer and writes a PNG still.
//
// Usage:
//   mds_rt_render <scene.pmm> <out.png> [--width N] [--height N] [--samples N]
//                 [--seed N] [--threads N] [--exposure F] [--bounces N]
//                 [--gpu | --gpu-software | --raster]
#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/pmm_scene_evaluation.hpp"
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/ray_pt_passes.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/rhi_assets.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

using namespace mikudancestudio;

namespace {

struct Options {
    std::filesystem::path scene;
    std::filesystem::path output;
    std::uint32_t width = 960;
    std::uint32_t height = 540;
    std::uint32_t samples = 64;
    std::uint32_t seed = 1;
    std::uint32_t threads = 0;
    std::uint32_t bounces = 6;
    float exposure = 0.0f; // 0 = use the .ray.txt / default
    bool gpu = false;
    bool gpuSoftware = false;
    bool raster = false;
};

bool Parse(int argc, char** argv, Options& options, std::string& reason) {
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&](const char* name) -> std::string {
            if (i + 1 >= argc) {
                reason = std::string("missing value for ") + name;
                return {};
            }
            return argv[++i];
        };
        if (arg == "--width") {
            options.width = std::uint32_t(std::atoi(value("--width").c_str()));
        } else if (arg == "--height") {
            options.height = std::uint32_t(std::atoi(value("--height").c_str()));
        } else if (arg == "--samples") {
            options.samples = std::uint32_t(std::atoi(value("--samples").c_str()));
        } else if (arg == "--seed") {
            options.seed = std::uint32_t(std::atoi(value("--seed").c_str()));
        } else if (arg == "--threads") {
            options.threads = std::uint32_t(std::atoi(value("--threads").c_str()));
        } else if (arg == "--bounces") {
            options.bounces = std::uint32_t(std::atoi(value("--bounces").c_str()));
        } else if (arg == "--exposure") {
            options.exposure = float(std::atof(value("--exposure").c_str()));
        } else if (arg == "--gpu") {
            options.gpu = true;
        } else if (arg == "--gpu-software") {
            options.gpu = true;
            options.gpuSoftware = true;
        } else if (arg == "--raster") {
            options.raster = true;
        } else if (arg.rfind("--", 0) == 0) {
            reason = "unknown option " + arg;
            return false;
        } else {
            positional.push_back(arg);
        }
    }
    if (positional.size() != 2) {
        reason = "usage: mds_rt_render <scene.pmm> <out.png> [options]";
        return false;
    }
    options.scene = std::filesystem::u8path(positional[0]);
    options.output = std::filesystem::u8path(positional[1]);
    return true;
}

bool RenderGpu(const rt::RtScene& scene, const rt::RtRenderOptions& render, bool software,
               std::vector<std::uint8_t>& outRgba, std::string& reason) {
    using namespace mikudancestudio::graphics;
    auto host = software ? GraphicsHost::CreateOffscreenSoftware(
                               render.width, render.height, GraphicsDeviceType::Vulkan, reason)
                         : GraphicsHost::CreateOffscreen(
                               render.width, render.height, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::fprintf(stderr, "gpu host creation failed: %s\n", reason.c_str());
        return false;
    }
    if (!SystemInfo::Current().features.rayQuery) {
        reason = "ray_query_not_supported";
        return false;
    }

    ray::RayPTMesh mesh;
    mesh.positions.reserve(scene.triangles.size() * 9);
    mesh.normals.reserve(scene.triangles.size() * 9);
    mesh.uvs.reserve(scene.triangles.size() * 6);
    mesh.indices.reserve(scene.triangles.size() * 3);
    mesh.triangleMaterial.reserve(scene.triangles.size());
    for (const auto& triangle : scene.triangles) {
        for (int k = 0; k < 3; ++k) {
            const auto& p = triangle.position[k];
            const auto& n = triangle.normal[k];
            const auto& uv = triangle.uv[k];
            mesh.positions.insert(mesh.positions.end(), {p[0], p[1], p[2]});
            mesh.normals.insert(mesh.normals.end(), {n[0], n[1], n[2]});
            mesh.uvs.insert(mesh.uvs.end(), {uv[0], uv[1]});
            mesh.indices.push_back(std::uint32_t(mesh.indices.size()));
        }
        mesh.triangleMaterial.push_back(triangle.material);
    }
    std::vector<ray::RayPTMaterial> materials;
    materials.reserve(scene.materials.size());
    for (const auto& m : scene.materials) {
        ray::RayPTMaterial material;
        material.albedo = m.albedo;
        material.emission = m.emission;
        material.smoothness = m.smoothness;
        material.metallic = m.metallic;
        material.ior = m.ior;
        material.transmission = m.transmission;
        material.roughness = m.roughness;
        material.extinction = m.extinction;
        material.emissionScale = m.emissionScale;
        // The GPU shader has no texture sampling yet; textured materials show
        // the checkerboard approximation instead.
        material.checker = m.checker || m.texture >= 0;
        materials.push_back(material);
    }

    ray::RayPTSceneResources resources;
    if (!resources.Build(mesh, materials, render.width, render.height, reason)) {
        std::fprintf(stderr, "gpu Build failed: %s\n", reason.c_str());
        return false;
    }
    ray::RayPTCamera camera;
    camera.eye = scene.camera.eye;
    camera.target = scene.camera.target;
    camera.up = scene.camera.up;
    camera.fovYRadians = scene.camera.fovYRadians;
    ray::RayPTSky sky;
    sky.zenith = scene.sky.zenith;
    sky.horizon = scene.sky.horizon;
    sky.ground = scene.sky.ground;
    sky.intensity = scene.sky.intensity;
    sky.sunDirection = scene.sky.sunDirection;
    sky.sunColor = scene.sky.sunColor;
    sky.sunIntensity = scene.sky.sunIntensity;
    std::vector<ray::RayPTAreaLight> lights;
    for (const auto& light : scene.areaLights) {
        ray::RayPTAreaLight converted;
        converted.corner = light.corner;
        converted.edgeU = light.edgeU;
        converted.edgeV = light.edgeV;
        converted.emission = light.emission;
        converted.normal = light.normal;
        lights.push_back(converted);
    }
    ray::RayPTOptions options;
    options.samplesPerPixel = render.samples;
    options.maxOpaqueBounces = render.maxOpaqueBounces;
    options.maxTransparentBounces = render.maxTransparentBounces;
    options.seed = render.seed;
    options.exposure = render.exposure;
    if (!resources.UpdateParams(camera, sky, lights, options, reason)) {
        std::fprintf(stderr, "gpu UpdateParams failed: %s\n", reason.c_str());
        return false;
    }

    auto dummyTarget = Graphics::CreateRenderTexture(
        RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                          TextureAccess::ColorAttachment | TextureAccess::Sampled |
                              TextureAccess::CopySource},
        reason);
    if (!dummyTarget)
        return false;
    RenderGraph graph;
    if (!graph.Begin(reason))
        return false;
    const auto handles = ray::ImportRayPTResources(graph, resources);
    graph.AddPass<ray::RayTracedPathTracePass>("RayTracedPath", resources, handles);
    const auto finalHandle = graph.ImportTexture(dummyTarget);
    auto present = graph.AddPass("PresentStub");
    present.UseColorBuffer(finalHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
    graph.SetFinalOutput(finalHandle);
    if (!graph.End(reason))
        return false;
    CommandBuffer commands;
    RenderTextureHandle resolved;
    if (!graph.Compile(commands, resolved, reason)) {
        std::fprintf(stderr, "gpu compile failed: %s\n", reason.c_str());
        return false;
    }
    GraphicsFence fence;
    if (!host->SubmitCommandBuffer(commands, &fence, reason)) {
        std::fprintf(stderr, "gpu submit failed: %s\n", reason.c_str());
        return false;
    }
    if (!fence.Wait(600000)) {
        reason = "gpu_path_timeout";
        return false;
    }
    const bool read = resources.ReadOutputRgba(outRgba, reason);
    Graphics::Destroy(dummyTarget);
    return read;
}

// Editor preview path: compile the Ray-MMD RenderGraph frame from the legacy
// scene frame and render it through the portable RHI SceneRenderer.
bool RenderRaster(const rhi::RenderFrame& legacyFrame, const ray::RayConfig& config,
                  std::uint32_t width, std::uint32_t height, std::vector<std::uint8_t>& outRgba,
                  std::string& reason) {
    rhi::BackendOptions backendOptions;
    backendOptions.backend = rhi::Backend::Vulkan;
    auto backend = rhi::CreateOffscreenBackendDevice(width, height, backendOptions);
    if (!backend) {
        std::fprintf(stderr, "raster backend unavailable: %s\n", backend.reason.c_str());
        return false;
    }
    rhi::RenderFrame rayFrame;
    if (!ray::BuildRaySceneFrame(legacyFrame, config, width, height, rayFrame, reason)) {
        std::fprintf(stderr, "BuildRaySceneFrame failed: %s\n", reason.c_str());
        return false;
    }
    rhi::SceneRenderer renderer(*backend.device);
    rhi::PreparedModelFrame prepared;
    rhi::CompletionToken token;
    auto result = renderer.Prepare(1, rayFrame, prepared);
    if (result)
        result = renderer.Submit(prepared, token);
    if (!result) {
        reason = result.reason;
        std::fprintf(stderr, "raster submit failed: %s\n", reason.c_str());
        return false;
    }
    rhi::AttachmentReadback readback;
    if (!renderer.ReadTarget(1, rayFrame.finalColor, readback)) {
        reason = "raster_readback_failed";
        return false;
    }
    outRgba = std::move(readback.bytes);
    return true;
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    std::string reason;
    if (!Parse(argc, argv, options, reason)) {
        std::fprintf(stderr, "%s\n", reason.c_str());
        return 2;
    }
    if (!std::filesystem::is_regular_file(options.scene)) {
        std::fprintf(stderr, "scene not found: %s\n", options.scene.string().c_str());
        return 2;
    }

    editor::EditorSession session;
    if (!session.Open(options.scene, reason)) {
        std::fprintf(stderr, "Open failed: %s\n", reason.c_str());
        return 1;
    }
    if (!session.PrepareView(reason)) {
        std::fprintf(stderr, "PrepareView failed: %s\n", reason.c_str());
        return 1;
    }

    const auto assetsDir = std::filesystem::current_path() / "res" / "assets";
    rhi::FileAssetSource builtins(assetsDir);
    render::SceneRenderSources sources;
    sources.models = session.Assets().modelPaths;
    for (const auto& [slot, path] : session.Assets().modelTexturePaths)
        sources.models[slot] = path;
    sources.accessories = session.Assets().accessoryPaths;
    sources.modelToons = session.Assets().modelToons;
    sources.sharedToons = assetsDir;

    render::SceneFrameProducer producer;
    if (!producer.Load(session.Runtime(), sources, builtins, reason)) {
        std::fprintf(stderr, "producer.Load failed: %s\n", reason.c_str());
        return 1;
    }

    render::SceneRenderSettings settings;
    settings.width = options.width;
    settings.height = options.height;
    settings.editorModel = 255;
    {
        format::PmmEvaluatedCamera camera;
        if (format::EvaluatePmmCameraTrack(session.Document().cameraKeys, 0,
                                           format::PmmCameraInterpolation::Seek, camera)) {
            std::fprintf(stderr,
                         "pmm camera pos=(%.2f,%.2f,%.2f) rot=(%.2f,%.2f,%.2f) dist=%.2f "
                         "fov=%.1f\n",
                         camera.position[0], camera.position[1], camera.position[2],
                         camera.rotation[0], camera.rotation[1], camera.rotation[2],
                         camera.distance, camera.fov);
            settings.camera = camera;
        }
        const auto& key = session.Document().cameraKeys.dense.front();
        std::fprintf(stderr,
                     "camera key eye=(%.2f,%.2f,%.2f) target=(%.2f,%.2f,%.2f) dist=%.2f "
                     "fov=%d\n",
                     key.eye[0], key.eye[1], key.eye[2], key.target[0], key.target[1],
                     key.target[2], key.distance, key.fov);
    }
    ray::RayConfig config;
    {
        // Prefer `<scene-stem>.ray.txt` so the example stays readable, then fall
        // back to the shared sidecar search (`<scene>.ray.txt`, ray.txt, ...).
        std::filesystem::path sidecar = options.scene;
        sidecar.replace_extension(".ray.txt");
        if (!std::filesystem::is_regular_file(sidecar) ||
            !ray::LoadRayConfigFile(sidecar, config))
            ray::LoadRayConfigForScene(options.scene, config);
    }

    if (options.raster) {
    rhi::RenderFrame frame;
    if (!producer.BuildLegacy(session.Runtime(), settings, frame, reason)) {
        std::fprintf(stderr, "BuildLegacy failed: %s\n", reason.c_str());
        return 1;
    }


        std::fprintf(stderr, "rendering editor Ray-MMD path (raster)\n");
        std::vector<std::uint8_t> pixels;
        if (!RenderRaster(frame, config, options.width, options.height, pixels, reason)) {
            std::fprintf(stderr, "raster render failed: %s\n", reason.c_str());
            return 1;
        }
        std::filesystem::create_directories(options.output.parent_path());
        if (!rt::WriteRtPng(options.output.string(), options.width, options.height, pixels,
                            reason)) {
            std::fprintf(stderr, "WritePng failed: %s\n", reason.c_str());
            return 1;
        }
        std::printf("wrote %s (%ux%u, raster)\n", options.output.string().c_str(),
                    options.width, options.height);
        return 0;
    }

    rt::RtScene scene;
    render::SceneRenderList list;
    auto sidecar = options.scene;
    sidecar.replace_extension(".ray.txt");
    if (!producer.ExtractScene(session.Runtime(), settings, list, reason, false) ||
        !render::BuildReferenceScene(list, config, scene, reason) ||
        !render::ReadReferenceSettings(sidecar, true, scene, reason)) {
        std::fprintf(stderr, "reference scene: %s\n", reason.c_str());
        return 1;
    }

    rt::RtRenderOptions render;
    render.width = options.width;
    render.height = options.height;
    render.samples = options.samples;
    render.seed = options.seed;
    render.threads = options.threads;
    render.maxOpaqueBounces = options.bounces;
    render.maxTransparentBounces = options.bounces + 2;
    render.exposure = options.exposure > 0.0f ? options.exposure : config.exposure;
    render.tonemap = true;

    std::fprintf(stderr,
                 "scene: %zu triangles, %zu materials, %zu textures, %ux%u, %u spp, "
                 "bounces=%u, exposure=%.2f\n",
                 scene.triangles.size(), scene.materials.size(), scene.textures.size(),
                 render.width, render.height, render.samples, render.maxOpaqueBounces,
                 render.exposure);
    std::fprintf(stderr, "camera eye=(%.2f,%.2f,%.2f) target=(%.2f,%.2f,%.2f) fov=%.1fdeg\n",
                 scene.camera.eye[0], scene.camera.eye[1], scene.camera.eye[2],
                 scene.camera.target[0], scene.camera.target[1], scene.camera.target[2],
                 scene.camera.fovYRadians * 180.0f / 3.14159265f);
    {
        std::size_t glass = 0, textured = 0, emissive = 0;
        for (const auto& m : scene.materials) {
            glass += m.transmission > 0.5f ? 1 : 0;
            textured += m.texture >= 0 ? 1 : 0;
            emissive += (m.emission[0] + m.emission[1] + m.emission[2]) > 0.0f ? 1 : 0;
        }
        std::fprintf(stderr, "materials: glass=%zu textured=%zu emissive=%zu\n", glass, textured,
                     emissive);
    }
    for (std::size_t i = 0; i < scene.materials.size() && i < 6; ++i) {
        const auto& m = scene.materials[i];
        std::fprintf(stderr,
                     "material[%zu] albedo=(%.2f,%.2f,%.2f) emission=(%.2f,%.2f,%.2f) "
                     "smooth=%.2f metal=%.2f transmission=%.2f texture=%d\n",
                     i, m.albedo[0], m.albedo[1], m.albedo[2], m.emission[0], m.emission[1],
                     m.emission[2], m.smoothness, m.metallic, m.transmission, m.texture);
    }
    if (!scene.triangles.empty()) {
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
        for (const auto& tri : scene.triangles)
            for (int k = 0; k < 3; ++k)
                for (int c = 0; c < 3; ++c) {
                    lo[c] = (std::min)(lo[c], tri.position[k][c]);
                    hi[c] = (std::max)(hi[c], tri.position[k][c]);
                }
        std::fprintf(stderr, "bounds: (%.2f,%.2f,%.2f) .. (%.2f,%.2f,%.2f) sky=%.2f sun=%.2f\n",
                     lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], scene.sky.intensity,
                     scene.sky.sunIntensity);
    }

    std::vector<std::uint8_t> rgba;
    if (options.gpu) {
        std::fprintf(stderr, "rendering on GPU (VK_KHR_ray_query, %s)\n",
                     options.gpuSoftware ? "software device required" : "default device");
        if (!RenderGpu(scene, render, options.gpuSoftware, rgba, reason)) {
            std::fprintf(stderr, "GPU render failed: %s\n", reason.c_str());
            return 1;
        }
    } else if (!rt::RenderRtScene(scene, render, rgba, reason,
                                  [](double progress) {
                                      std::fprintf(stderr, "\rprogress: %3.0f%%",
                                                   progress * 100.0);
                                      std::fflush(stderr);
                                  })) {
        std::fprintf(stderr, "\nRender failed: %s\n", reason.c_str());
        return 1;
    }
    std::fprintf(stderr, "\n");
    std::filesystem::create_directories(options.output.parent_path());
    if (!rt::WriteRtPng(options.output.string(), render.width, render.height, rgba, reason)) {
        std::fprintf(stderr, "WritePng failed: %s\n", reason.c_str());
        return 1;
    }
    std::printf("wrote %s (%ux%u, %u spp)\n", options.output.string().c_str(), render.width,
                render.height, render.samples);
    return 0;
}

