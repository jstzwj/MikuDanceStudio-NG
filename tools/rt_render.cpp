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

struct Float3 {
    float x = 0, y = 0, z = 0;
};

Float3 ToFloat3(const float* v) { return {v[0], v[1], v[2]}; }

bool ConvertFrame(const rhi::RenderFrame& frame, const ray::RayConfig& config,
                  std::uint32_t width, std::uint32_t height, rt::RtScene& scene,
                  std::string& reason) {
    std::unordered_map<std::uint64_t, const rhi::ModelReplayResource*> resources;
    for (const auto& resource : frame.resources)
        resources[resource.key.id] = &resource;

    std::map<std::uint64_t, int> textureIndex; // resource id -> scene texture slot
    auto findTexture = [&](std::uint64_t id) -> int {
        if (!id)
            return -1;
        const auto existing = textureIndex.find(id);
        if (existing != textureIndex.end())
            return existing->second;
        const auto found = resources.find(id);
        if (found == resources.end() || !found->second ||
            found->second->texture.levels.empty())
            return -1;
        const auto& level = found->second->texture.levels.front();
        if (level.width == 0 || level.height == 0 || level.pixels.empty())
            return -1;
        rt::RtTexture texture;
        texture.width = level.width;
        texture.height = level.height;
        texture.rgba = level.pixels;
        scene.textures.push_back(std::move(texture));
        const int index = int(scene.textures.size()) - 1;
        textureIndex[id] = index;
        return index;
    };

    bool cameraInitialized = false;
    std::uint32_t triangleCount = 0;

    for (const auto& pass : frame.passes) {
        if (pass.copy || pass.generateMips)
            continue;
        for (const auto& draw : pass.draws) {
            if (draw.sceneObject == 0 || draw.sceneAuxiliary.has_value() ||
                draw.pipeline.shadow.mode == rhi::BuiltinShadowMode::Depth ||
                draw.pipeline.vertexLayout == rhi::VertexLayout::PositionColor ||
                draw.pipeline.topology != rhi::PrimitiveTopology::TriangleList)
                continue;
            const auto& shader = draw.pipeline.shader;
            if (!cameraInitialized && shader.projection[5] != 0.0f) {
                // D3DX-style row-major, row-vector view matrix.
                const auto& v = shader.view;
                const rt::Float3 right{v[0], v[4], v[8]};
                const rt::Float3 up{v[1], v[5], v[9]};
                const rt::Float3 forward{v[2], v[6], v[10]};
                const rt::Float3 translation{v[12], v[13], v[14]};
                rt::Float3 eye{
                    -(translation[0] * right[0] + translation[1] * up[0] + translation[2] * forward[0]),
                    -(translation[0] * right[1] + translation[1] * up[1] + translation[2] * forward[1]),
                    -(translation[0] * right[2] + translation[1] * up[2] + translation[2] * forward[2]),
                };
                scene.camera.eye = eye;
                scene.camera.target = {eye[0] + forward[0], eye[1] + forward[1],
                                       eye[2] + forward[2]};
                scene.camera.up = up;
                const float tanHalf = 1.0f / shader.projection[5];
                scene.camera.fovYRadians = 2.0f * std::atan(std::abs(tanHalf));
                cameraInitialized = true;
            }

            const auto vertexIt = resources.find(draw.vertices.id);
            if (vertexIt == resources.end() || !vertexIt->second ||
                vertexIt->second->bytes.empty())
                continue;
            const std::size_t stride =
                32u + rhi::AdditionalVertexUvs(draw.pipeline.vertexLayout) * 16u;
            const std::size_t vertexCount = vertexIt->second->bytes.size() / stride;
            if (vertexCount < 3)
                continue;
            const auto* vertices =
                reinterpret_cast<const std::uint8_t*>(vertexIt->second->bytes.data());

            const auto& diffuse = (shader.nativeDiffuse[3] > 0.005f) ? shader.nativeDiffuse
                                                                     : shader.diffuse;
            if (diffuse[3] <= 0.01f && shader.emissive[0] + shader.emissive[1] +
                                               shader.emissive[2] <=
                                               0.0f)
                continue; // fully transparent and not emissive

            rt::RtMaterial material;
            // Accessory materials arrive through the DX9-compatible path: the
            // diffuse and specular channels are scaled by 0.1 while the original
            // diffuse is preserved in materialAmbient. Models keep nativeDiffuse.
            const bool accessory = draw.sceneObject >= 257;
            const float* baseColor = accessory ? shader.materialAmbient.data()
                                               : (shader.nativeDiffuse[3] > 0.005f
                                                      ? shader.nativeDiffuse.data()
                                                      : shader.diffuse.data());
            const float colorScale = accessory ? 1.0f : 1.0f;
            material.albedo = {std::clamp(baseColor[0] * colorScale, 0.0f, 1.0f),
                               std::clamp(baseColor[1] * colorScale, 0.0f, 1.0f),
                               std::clamp(baseColor[2] * colorScale, 0.0f, 1.0f)};
            material.emission = {std::max(0.0f, shader.emissive[0]),
                                 std::max(0.0f, shader.emissive[1]),
                                 std::max(0.0f, shader.emissive[2])};
            material.emissionScale = 5.0f;
            const float specularScale = accessory ? 10.0f : 1.0f;
            // Opaque X materials encode metallic in specular.r/g and the index
            // of refraction in specular.b as (ior - 1) / 1.8.
            const float metallic =
                shader.materialSpecular[0] * specularScale;
            const float iorCode = shader.materialSpecular[2] * specularScale;
            material.smoothness = std::clamp(shader.shininess / 64.0f, 0.0f, 1.0f);
            material.metallic = accessory ? std::clamp(metallic, 0.0f, 1.0f) : 0.0f;
            material.ior = accessory
                               ? std::clamp(1.0f + iorCode * 1.8f, 1.0f, 2.8f)
                               : 1.5f;
            const float alpha = accessory ? shader.nativeDiffuse[3] : shader.nativeDiffuse[3];
            if (alpha < 0.99f) {
                material.transmission = 1.0f;
                material.metallic = 0.0f;
                material.roughness = std::clamp(1.0f - shader.shininess / 128.0f, 0.0f, 0.35f);
                // specular.b encodes extinction / 20; zero keeps the default.
                const float extinction =
                    shader.materialSpecular[2] * specularScale * 20.0f;
                material.extinction = {extinction > 0.05f ? extinction : 2.0f,
                                       extinction > 0.05f ? extinction : 2.0f,
                                       extinction > 0.05f ? extinction : 2.0f};
                material.smoothness = 1.0f;
                // Example dielectric assets encode the index of refraction in
                // specular.g: ior = 1 + specular.g * 1.8.
                material.ior = std::clamp(
                    1.0f + shader.materialSpecular[1] * specularScale * 1.8f, 1.0f, 2.8f);
            }
            for (std::size_t stage = 0; stage < 3; ++stage) {
                if (shader.layout.stages[stage].role == rhi::MaterialTextureRole::Base &&
                    draw.textures[stage].id != 0) {
                    material.texture = findTexture(draw.textures[stage].id);
                    break;
                }
            }

            const auto& world = shader.world;
            auto transform = [&](const float* p) -> rt::Float3 {
                return {p[0] * world[0] + p[1] * world[4] + p[2] * world[8] + world[12],
                        p[0] * world[1] + p[1] * world[5] + p[2] * world[9] + world[13],
                        p[0] * world[2] + p[1] * world[6] + p[2] * world[10] + world[14]};
            };

            std::vector<std::uint32_t> indices;
            if (draw.indexed) {
                const auto indexIt = resources.find(draw.indices.id);
                if (indexIt == resources.end() || !indexIt->second ||
                    indexIt->second->bytes.empty())
                    continue;
                const bool u32 = indexIt->second->indexFormat == rhi::IndexFormat::UInt32;
                const std::size_t elementSize = u32 ? 4u : 2u;
                const auto* bytes =
                    reinterpret_cast<const std::uint8_t*>(indexIt->second->bytes.data());
                const std::size_t total = indexIt->second->bytes.size() / elementSize;
                for (std::uint32_t n = 0; n < draw.indexCount; ++n) {
                    const std::size_t position = std::size_t(draw.firstIndex + n);
                    if (position >= total)
                        break;
                    std::uint32_t index = 0;
                    if (u32) {
                        std::memcpy(&index, bytes + position * 4, 4);
                    } else {
                        std::uint16_t small = 0;
                        std::memcpy(&small, bytes + position * 2, 2);
                        index = small;
                    }
                    if (index < vertexCount)
                        indices.push_back(index);
                }
            } else {
                for (std::uint32_t n = 0; n < draw.drawVertexCount; ++n) {
                    const std::uint32_t index = draw.firstVertex + n;
                    if (index < vertexCount)
                        indices.push_back(index);
                }
            }

            const std::uint32_t materialIndex = std::uint32_t(scene.materials.size());
            scene.materials.push_back(material);
            for (std::size_t n = 0; n + 2 < indices.size(); n += 3) {
                rt::RtTriangle triangle;
                triangle.material = materialIndex;
                for (int k = 0; k < 3; ++k) {
                    const std::uint8_t* vertex = vertices + std::size_t(indices[n + k]) * stride;
                    float position[3], normal[3], uv[2];
                    std::memcpy(position, vertex, 12);
                    std::memcpy(normal, vertex + 12, 12);
                    std::memcpy(uv, vertex + 24, 8);
                    const rt::Float3 p = transform(position);
                    triangle.position[k] = p;
                    const rt::Float3 nrm{normal[0] * world[0] + normal[1] * world[4] +
                                             normal[2] * world[8],
                                         normal[0] * world[1] + normal[1] * world[5] +
                                             normal[2] * world[9],
                                         normal[0] * world[2] + normal[1] * world[6] +
                                             normal[2] * world[10]};
                    const float length =
                        std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
                    triangle.normal[k] = length > 1e-20f
                                             ? rt::Float3{nrm[0] / length, nrm[1] / length,
                                                          nrm[2] / length}
                                             : rt::Float3{0.0f, 1.0f, 0.0f};
                    triangle.uv[k] = {uv[0], uv[1]};
                }
                scene.triangles.push_back(triangle);
                ++triangleCount;
            }
        }
    }
    if (!triangleCount) {
        reason = "no_renderable_triangles";
        return false;
    }
    if (!cameraInitialized) {
        reason = "camera_not_found";
        return false;
    }

    scene.sky.zenith = config.skyZenithColor;
    scene.sky.horizon = config.skyHorizonColor;
    scene.sky.ground = config.skyGroundColor;
    scene.sky.intensity = std::max(0.0f, config.iblIntensity);
    const float sunLength = std::sqrt(config.sunDirection[0] * config.sunDirection[0] +
                                      config.sunDirection[1] * config.sunDirection[1] +
                                      config.sunDirection[2] * config.sunDirection[2]);
    if (sunLength > 1e-6f) {
        scene.sky.sunDirection = {config.sunDirection[0] / sunLength,
                                  config.sunDirection[1] / sunLength,
                                  config.sunDirection[2] / sunLength};
    }
    scene.sky.sunColor = config.sunColor;
    scene.sky.sunIntensity = std::max(0.0f, config.sunIntensity);
    (void)width;
    (void)height;
    return true;
}

// GPU path: upload the converted CPU scene as a merged RayPTMesh and trace it
// with the VK_KHR_ray_query compute pass.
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

// Minimal Radiance RGBE (.hdr) decoder with 2x2..8x8 box downsampling so the
// committed environment maps stay small. Only the standard RLE layout used by
// the Unity reference assets is supported.
bool LoadRadianceHdr(const std::filesystem::path& path, rt::RtEnvMap& out,
                     std::string& reason) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        reason = "env_map_open_failed";
        return false;
    }
    std::string line;
    bool rleFormat = false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            break;
        if (line.rfind("FORMAT=", 0) == 0)
            rleFormat = line.find("32-bit_rle_rgbe") != std::string::npos;
    }
    int height = 0, width = 0;
    if (!std::getline(stream, line))
        return reason = "env_map_resolution_missing", false;
    if (std::sscanf(line.c_str(), "-Y %d +X %d", &height, &width) != 2 || width <= 0 ||
        height <= 0) {
        reason = "env_map_resolution_unsupported";
        return false;
    }
    const int factor = (std::max)(1, width / 1024);
    const int outWidth = width / factor;
    const int outHeight = height / factor;
    std::vector<double> sums(std::size_t(outWidth) * std::size_t(outHeight) * 3, 0.0);
    std::vector<std::uint32_t> counts(std::size_t(outWidth) * std::size_t(outHeight), 0);
    std::vector<std::uint8_t> scanline(std::size_t(width) * 4);
    auto decodePixel = [&](const std::uint8_t* rgbe, int x, int y) {
        if (rgbe[3] == 0)
            return;
        const float scale = std::ldexp(1.0f, int(rgbe[3]) - (128 + 8));
        const int bx = (std::min)(x / factor, outWidth - 1);
        const int by = (std::min)(y / factor, outHeight - 1);
        const std::size_t block = std::size_t(by) * outWidth + std::size_t(bx);
        const std::size_t offset = block * 3;
        sums[offset + 0] += double(rgbe[0]) * scale;
        sums[offset + 1] += double(rgbe[1]) * scale;
        sums[offset + 2] += double(rgbe[2]) * scale;
        ++counts[block];
    };
    for (int y = 0; y < height; ++y) {
        std::uint8_t head[4] = {};
        stream.read(reinterpret_cast<char*>(head), 4);
        if (!stream)
            return reason = "env_map_truncated", false;
        const bool newRle = head[0] == 2 && head[1] == 2 && ((head[2] << 8) | head[3]) == width;
        if (newRle) {
            for (int c = 0; c < 4; ++c) {
                int x = 0;
                while (x < width) {
                    std::uint8_t code = 0;
                    stream.read(reinterpret_cast<char*>(&code), 1);
                    if (code > 128) {
                        const int run = code - 128;
                        std::uint8_t value = 0;
                        stream.read(reinterpret_cast<char*>(&value), 1);
                        for (int k = 0; k < run && x < width; ++k)
                            scanline[std::size_t(x++) * 4 + c] = value;
                    } else {
                        for (int k = 0; k < code && x < width; ++k) {
                            std::uint8_t value = 0;
                            stream.read(reinterpret_cast<char*>(&value), 1);
                            scanline[std::size_t(x++) * 4 + c] = value;
                        }
                    }
                }
            }
            for (int x = 0; x < width; ++x)
                decodePixel(&scanline[std::size_t(x) * 4], x, y);
        } else {
            if (!rleFormat)
                return reason = "env_map_legacy_format", false;
            // Old flat format: the first pixel was already read into `head`.
            decodePixel(head, 0, y);
            for (int x = 1; x < width; ++x) {
                std::uint8_t rgbe[4] = {};
                stream.read(reinterpret_cast<char*>(rgbe), 4);
                decodePixel(rgbe, x, y);
            }
        }
    }
    out.width = std::uint32_t(outWidth);
    out.height = std::uint32_t(outHeight);
    out.rgb.assign(std::size_t(outWidth) * std::size_t(outHeight) * 3, 0.0f);
    for (std::size_t i = 0; i < counts.size(); ++i) {
        const double inv = counts[i] ? 1.0 / double(counts[i]) : 0.0;
        out.rgb[i * 3 + 0] = float(sums[i * 3 + 0] * inv);
        out.rgb[i * 3 + 1] = float(sums[i * 3 + 1] * inv);
        out.rgb[i * 3 + 2] = float(sums[i * 3 + 2] * inv);
    }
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
                         "fov=%d\n",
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
    rhi::RenderFrame frame;
    if (!producer.BuildLegacy(session.Runtime(), settings, frame, reason)) {
        std::fprintf(stderr, "BuildLegacy failed: %s\n", reason.c_str());
        return 1;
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
    if (!ConvertFrame(frame, config, options.width, options.height, scene, reason)) {
        std::fprintf(stderr, "ConvertFrame failed: %s\n", reason.c_str());
        return 1;
    }

    // Optional explicit RT camera in the sidecar. The PMM camera keeps the
    // editor preview, while this override lets offline stills frame the scene
    // independently of MMD's orbit-camera conventions.
    float emissionScale = 0.0f;
    {
        std::filesystem::path sidecar = options.scene;
        sidecar.replace_extension(".ray.txt");
        std::ifstream stream(sidecar);
        std::string line;
        while (std::getline(stream, line)) {
            const auto comment = line.find('#');
            if (comment != std::string::npos)
                line.resize(comment);
            const auto eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            auto key = line.substr(0, eq);
            auto value = line.substr(eq + 1);
            auto trim = [](std::string& text) {
                while (!text.empty() && (text.back() == ' ' || text.back() == '\t' ||
                                         text.back() == '\r'))
                    text.pop_back();
                std::size_t start = 0;
                while (start < text.size() && (text[start] == ' ' || text[start] == '\t'))
                    ++start;
                text = text.substr(start);
            };
            trim(key);
            trim(value);
            auto parseVec = [](const std::string& text, rt::Float3& out) {
                float a = 0, b = 0, c = 0;
                char extra = 0;
                if (std::sscanf(text.c_str(), "%f,%f,%f%c", &a, &b, &c, &extra) != 3)
                    return false;
                out = {a, b, c};
                return true;
            };
            if (key == "rt_camera_eye")
                parseVec(value, scene.camera.eye);
            else if (key == "rt_camera_target")
                parseVec(value, scene.camera.target);
            else if (key == "rt_camera_fov")
                scene.camera.fovYRadians =
                    float(std::atof(value.c_str())) * 3.14159265f / 180.0f;
            else if (key == "rt_camera_up")
                parseVec(value, scene.camera.up);
            else if (key == "rt_emission_scale")
                emissionScale = float(std::atof(value.c_str()));
            else if (key == "rt_env_map") {
                std::filesystem::path envPath = value;
                if (envPath.is_relative())
                    envPath = sidecar.parent_path() / envPath;
                rt::RtEnvMap envMap;
                std::string envReason;
                if (LoadRadianceHdr(envPath, envMap, envReason)) {
                    scene.environments.push_back(std::move(envMap));
                    scene.sky.environmentTexture = int(scene.environments.size()) - 1;
                } else {
                    std::fprintf(stderr, "rt_env_map '%s' failed: %s\n", envPath.string().c_str(),
                                 envReason.c_str());
                }
            } else if (key == "rt_env_intensity")
                scene.sky.intensity = float(std::atof(value.c_str()));
        }
        if (emissionScale > 0.0f)
            for (auto& material : scene.materials)
                material.emissionScale = emissionScale;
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

