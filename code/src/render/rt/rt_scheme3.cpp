// Scheme-3 backend for the legacy RtScene entry points.
//
// The editor and the example renderer describe work as an rt::RtScene. This
// bridge converts that description into the RenderGraph path-tracer resources
// (RayPTSceneResources + RayTracedPathTracePass) so callers can move off the
// scheme-2 worker without rewriting their scene plumbing. Scenes that use
// features the scheme-3 pass does not implement yet (textures, environments,
// spot lights, dispersion, fractional opacity) are rejected with a reason so
// the caller can keep the legacy worker as a temporary fallback.
#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/rhi_backend.hpp"

#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_pt_passes.hpp"
#include "mikudancestudio/ray_pt_preview_denoise.hpp"
#include "mikudancestudio/ray_pt_preview_svgf.hpp"
#include "../graphics/borrowed_compute_host.hpp"
#include "area_light_geometry.inl"
#include "rt_resident_preview.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace mikudancestudio::rt {
namespace {

using graphics::Color;
using graphics::CommandBuffer;
using graphics::Graphics;
using graphics::GraphicsDeviceType;
using graphics::GraphicsFence;
using graphics::GraphicsFormat;
using graphics::GraphicsHost;
using graphics::LoadOp;
using graphics::RenderGraph;
using graphics::RenderTextureDesc;
using graphics::RenderTextureHandle;
using graphics::StoreOp;
using graphics::TextureAccess;

bool Unsupported(const RtScene& scene, std::string& reason) {

    for (const auto& material : scene.materials) {
        if (material.texture >= 0 && material.texture >= static_cast<int>(scene.textures.size()))
            return reason = "scheme3_invalid_texture_index", true;
        // Dispersion (abbeNumber) is ignored: the RGB transport has no spectral
        // split, so the scene renders as plain glass instead of falling back to
        // the legacy worker. Documented approximation for the migration.
    }
    return false;
}

graphics::GraphicsDeviceType DeviceFor(rhi::Backend backend) {
    switch (backend) {
    case rhi::Backend::D3D11:
        return GraphicsDeviceType::Direct3D11;
    case rhi::Backend::D3D12:
        return GraphicsDeviceType::Direct3D12;
    case rhi::Backend::Vulkan:
        return GraphicsDeviceType::Vulkan;
    case rhi::Backend::Metal:
        return GraphicsDeviceType::Metal;
    default:
        return GraphicsDeviceType::Unknown;
    }
}

// Use the same driver selection as the caller's backend. Software-only output
// remains available for CI, but an explicit hardware request must not silently
// become Lavapipe/WARP. A default request may still fall back when the machine
// has no hardware device, which keeps the offline parity tools portable.
std::unique_ptr<GraphicsHost> CreateScheme3Host(const RtRenderOptions& options,
                                                GraphicsDeviceType deviceType,
                                                rhi::BackendDriver backendDriver,
                                                std::string& reason) {
    if (backendDriver != rhi::BackendDriver::Software) {
        if (auto host =
                GraphicsHost::CreateOffscreen(options.width, options.height, deviceType, reason))
            return host;
        const char* driver = std::getenv("MDS_GPU_DRIVER");
        if (driver && std::string(driver) == "hardware")
            return nullptr;
        reason.clear();
    }
    return GraphicsHost::CreateOffscreenSoftware(options.width, options.height, deviceType, reason);
}

float SrgbToLinear(float value) {
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

Float3 SampleTriangleAlbedo(const RtScene& scene, const RtMaterial& material,
                            const RtTriangle& triangle) {
    if (material.texture < 0 || material.texture >= static_cast<int>(scene.textures.size()))
        return material.albedo;
    const auto& texture = scene.textures[std::size_t(material.texture)];
    if (!texture.width || !texture.height ||
        texture.rgba.size() < std::size_t(texture.width) * texture.height * 4)
        return material.albedo;
    Float3 sum{0.0f, 0.0f, 0.0f};
    for (const auto& uv : triangle.uv) {
        float u = uv[0] - std::floor(uv[0]);
        float v = uv[1] - std::floor(uv[1]);
        const int x = std::min<int>(texture.width - 1, int(u * texture.width));
        const int y = std::min<int>(texture.height - 1, int(v * texture.height));
        const std::size_t pixel = (std::size_t(y) * texture.width + std::size_t(x)) * 4;
        for (int c = 0; c < 3; ++c)
            sum[std::size_t(c)] += SrgbToLinear(texture.rgba[pixel + std::size_t(c)] / 255.0f);
    }
    return {sum[0] / 3.0f * material.albedo[0], sum[1] / 3.0f * material.albedo[1],
            sum[2] / 3.0f * material.albedo[2]};
}

void BuildLightCatalogue(const RtScene& scene, std::vector<ray::RayPTLightTriangle>& lights) {
    lights.clear();
    if (!scene.areaLights.empty())
        return; // analytic lights take precedence to avoid double counting
    for (const auto& triangle : scene.triangles) {
        if (triangle.material >= scene.materials.size())
            continue;
        const auto& material = scene.materials[triangle.material];
        const float emissionScale = material.emissionScale;
        const float r = material.emission[0] * emissionScale;
        const float g = material.emission[1] * emissionScale;
        const float b = material.emission[2] * emissionScale;
        if (r <= 0.0f && g <= 0.0f && b <= 0.0f)
            continue;
        ray::RayPTLightTriangle light;
        light.p0 = triangle.position[0];
        light.p1 = triangle.position[1];
        light.p2 = triangle.position[2];
        light.emission = {r, g, b};
        light.doubleSided = !material.oneSidedEmission;
        lights.push_back(light);
    }
}

float PreviewDenoiseTolerance() {
    if (const char* value = std::getenv("MDS_SCHEME3_DENOISE_WEIGHT"))
        return (std::max)(0.0f, float(std::atof(value)));
    return 0.08f; // ~12 display levels of luminance difference.
}

// Filter the shader's display output, not the accumulated linear film. This
// keeps its exact exposure, sRGB transform and coverage and halves readback.
void DenoisePreview(std::vector<std::uint8_t>& rgba, std::uint32_t width, std::uint32_t height) {
    const auto display = rgba;
    const auto luminance = [&](std::size_t index) {
        return 0.2126f * display[index] + 0.7152f * display[index + 1] +
               0.0722f * display[index + 2];
    };
    const float tolerance = PreviewDenoiseTolerance();
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t out = (std::size_t(y) * width + x) * 4;
            const float center = luminance(out);
            float sum[3] = {0.0f, 0.0f, 0.0f};
            float total = 0.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int sx = int(x) + dx;
                    const int sy = int(y) + dy;
                    if (sx < 0 || sy < 0 || sx >= int(width) || sy >= int(height))
                        continue;
                    const std::size_t index = (std::size_t(sy) * width + std::uint32_t(sx)) * 4;
                    if (display[index + 3] != display[out + 3])
                        continue;
                    const float difference = std::abs(luminance(index) - center);
                    const float weight = 1.0f / (1.0f + difference * tolerance);
                    sum[0] += display[index + 0] * weight;
                    sum[1] += display[index + 1] * weight;
                    sum[2] += display[index + 2] * weight;
                    total += weight;
                }
            }
            for (int c = 0; c < 3; ++c)
                rgba[out + c] =
                    std::uint8_t(std::lround((std::min)((std::max)(sum[c] / total, 0.0f), 255.0f)));
        }
    }
}

// Preview firefly clamp; MDS_SCHEME3_CLAMP overrides it for A/B tuning.
float FireflyClamp() {
    if (const char* value = std::getenv("MDS_SCHEME3_CLAMP"))
        return float(std::atof(value));
    // 4.0 keeps the emitter itself (about 4 in the editor Cornell scene)
    // unclipped while removing glass/gloss fireflies.
    return 4.0f;
}

struct AtlasRect {
    std::uint32_t x = 0, y = 0, w = 0, h = 0;
    bool valid = false;
};

// Keep mesh UVs unwrapped: a triangle may span many repeats even when its
// three vertices have the same fractional UV. Map into the atlas at the hit.
bool PrepareAtlas(const RtScene& scene, std::vector<ray::RayPTMaterial>& materials,
                  std::vector<std::uint8_t>& rgba, std::uint32_t& atlasWidth,
                  std::uint32_t& atlasHeight) {
    constexpr std::uint32_t kMaxTexture = 256;
    constexpr std::uint32_t kAtlas = 2048;
    std::vector<AtlasRect> rects(scene.textures.size());
    std::vector<std::pair<std::uint32_t, std::uint32_t>> order; // texture, scaled height
    for (std::size_t i = 0; i < scene.textures.size(); ++i) {
        const auto& texture = scene.textures[i];
        if (!texture.width || !texture.height ||
            texture.rgba.size() < std::size_t(texture.width) * texture.height * 4)
            continue;
        const std::uint32_t scale =
            (std::max)(1u, (std::max)(texture.width, texture.height) / kMaxTexture);
        order.emplace_back(std::uint32_t(i), texture.height / scale);
    }
    if (order.empty())
        return false;
    rgba.assign(std::size_t(kAtlas) * kAtlas * 4, 0);
    std::uint32_t cursorX = 0, cursorY = 0, shelfHeight = 0;
    bool any = false;
    for (const auto& [index, scaledHeight] : order) {
        const auto& texture = scene.textures[index];
        const std::uint32_t scale =
            (std::max)(1u, (std::max)(texture.width, texture.height) / kMaxTexture);
        const std::uint32_t tw = (std::max)(1u, texture.width / scale);
        const std::uint32_t th = (std::max)(1u, texture.height / scale);
        // One texel of wrapped padding on every side. Without it the bilinear
        // taps at a rect's right/bottom edge read the neighbouring atlas region
        // (unpacked, i.e. black), which darkened every texture border and made
        // CPU/GPU means differ by several percent on high-frequency textures.
        const std::uint32_t padW = tw + 2, padH = th + 2;
        if (cursorX + padW > kAtlas) {
            cursorX = 0;
            cursorY += shelfHeight;
            shelfHeight = 0;
        }
        if (cursorY + padH > kAtlas)
            continue; // no room: materials fall back to their flat albedo
        for (std::uint32_t y = 0; y < padH; ++y) {
            const std::uint32_t wy = (y + th - 1) % th; // wrapped source row
            const std::uint32_t sy = (std::min)(texture.height - 1, wy * scale);
            for (std::uint32_t x = 0; x < padW; ++x) {
                const std::uint32_t wx = (x + tw - 1) % tw;
                const std::uint32_t sx = (std::min)(texture.width - 1, wx * scale);
                const std::size_t src = (std::size_t(sy) * texture.width + sx) * 4;
                const std::size_t dst = (std::size_t(cursorY + y) * kAtlas + (cursorX + x)) * 4;
                rgba[dst + 0] = texture.rgba[src + 0];
                rgba[dst + 1] = texture.rgba[src + 1];
                rgba[dst + 2] = texture.rgba[src + 2];
                rgba[dst + 3] = 255;
            }
        }
        rects[index] = {cursorX + 1, cursorY + 1, tw, th, true};
        cursorX += padW;
        shelfHeight = (std::max)(shelfHeight, padH);
        any = true;
    }
    if (!any)
        return false;
    atlasWidth = atlasHeight = kAtlas;
    bool used = false;
    for (std::size_t materialIndex = 0; materialIndex < materials.size(); ++materialIndex) {
        const int textureIndex = scene.materials[materialIndex].texture;
        if (textureIndex < 0 || std::size_t(textureIndex) >= rects.size() ||
            !rects[std::size_t(textureIndex)].valid)
            continue;
        const AtlasRect& rect = rects[std::size_t(textureIndex)];
        materials[materialIndex].atlas = true;
        materials[materialIndex].atlasRect = {
            float(rect.x) / atlasWidth, float(rect.y) / atlasHeight, float(rect.w) / atlasWidth,
            float(rect.h) / atlasHeight};
        used = true;
    }
    return used;
}

void Flatten(const RtScene& scene, ray::RayPTMesh& mesh,
             std::vector<ray::RayPTMaterial>& materials) {
    mesh.positions.clear();
    mesh.normals.clear();
    mesh.uvs.clear();
    mesh.indices.clear();
    mesh.triangleMaterial.clear();
    mesh.positions.reserve(scene.triangles.size() * 9);
    mesh.normals.reserve(scene.triangles.size() * 9);
    mesh.uvs.reserve(scene.triangles.size() * 6);
    mesh.indices.reserve(scene.triangles.size() * 3);
    mesh.triangleMaterial.reserve(scene.triangles.size());
    for (const auto& triangle : scene.triangles) {
        const std::uint32_t base = static_cast<std::uint32_t>(mesh.positions.size() / 3);
        for (int corner = 0; corner < 3; ++corner) {
            mesh.positions.push_back(triangle.position[corner][0]);
            mesh.positions.push_back(triangle.position[corner][1]);
            mesh.positions.push_back(triangle.position[corner][2]);
            mesh.normals.push_back(triangle.normal[corner][0]);
            mesh.normals.push_back(triangle.normal[corner][1]);
            mesh.normals.push_back(triangle.normal[corner][2]);
            mesh.uvs.push_back(triangle.uv[corner][0]);
            mesh.uvs.push_back(triangle.uv[corner][1]);
        }
        mesh.indices.push_back(base + 0);
        mesh.indices.push_back(base + 1);
        mesh.indices.push_back(base + 2);
        mesh.triangleMaterial.push_back(triangle.material);
    }
    const bool anyTextured =
        std::any_of(scene.materials.begin(), scene.materials.end(),
                    [](const RtMaterial& material) { return material.texture >= 0; });
    if (anyTextured) {
        mesh.triangleAlbedos.reserve(scene.triangles.size() * 3);
        for (const auto& triangle : scene.triangles) {
            const auto& material = scene.materials[triangle.material];
            const Float3 albedo = SampleTriangleAlbedo(scene, material, triangle);
            mesh.triangleAlbedos.insert(mesh.triangleAlbedos.end(), albedo.begin(), albedo.end());
        }
    }
    materials.clear();
    materials.reserve(scene.materials.size());
    for (const auto& material : scene.materials) {
        ray::RayPTMaterial out;
        out.albedo = material.albedo;
        out.emission = material.emission;
        out.emissionScale = material.emissionScale;
        out.smoothness = material.smoothness;
        out.metallic = material.metallic;
        out.ior = material.ior;
        out.abbeNumber = material.abbeNumber;
        out.transmission = material.transmission;
        out.roughness = material.roughness;
        out.extinction = material.extinction;
        out.checker = material.checker;
        out.oneSidedEmission = material.oneSidedEmission;
        out.checkerColor[0] = material.checkerColor[0];
        out.checkerColor[1] = material.checkerColor[1];
        out.checkerColor[2] = material.checkerColor[2];
        out.checkerScale = material.checkerScale;
        out.opacity = material.opacity;
        materials.push_back(out);
    }
}

bool PrepareResources(const RtScene& scene, ray::RayPTSceneResources& resources,
                      std::uint32_t width, std::uint32_t height, std::string& reason,
                      ray::RayPTTraversal traversal = ray::RayPTTraversal::Auto) {
    // Match the CPU reference and scheme-2 worker: rectangle lights participate
    // in the same geometry, visibility and emitter-MIS path as authored
    // emissive triangles. Keeping them analytic here only allowed NEE, which
    // made glossy_area variance-limited.
    RtScene tessellated;
    const RtScene* source = &scene;
    if (!scene.areaLights.empty()) {
        tessellated = scene;
        TessellateAreaLights(tessellated);
        source = &tessellated;
    }
    ray::RayPTMesh mesh;
    std::vector<ray::RayPTMaterial> materials;
    Flatten(*source, mesh, materials);

    std::vector<std::uint8_t> atlas;
    std::uint32_t atlasWidth = 0, atlasHeight = 0;
    if (PrepareAtlas(*source, materials, atlas, atlasWidth, atlasHeight)) {
        resources.SetAlbedoAtlas(std::move(atlas), atlasWidth, atlasHeight);
        mesh.triangleAlbedos.clear();
    }

    std::vector<ray::RayPTSpotLight> spots;
    spots.reserve(source->spotLights.size());
    for (const auto& light : source->spotLights) {
        ray::RayPTSpotLight out;
        out.position = light.position;
        out.direction = light.direction;
        out.color = light.intensity;
        out.intensity = 1.0f;
        out.innerConeCos = light.innerConeCos;
        out.outerConeCos = light.outerConeCos;
        out.range = light.range;
        out.castShadow = light.castShadow;
        spots.push_back(out);
    }
    resources.SetSpotLights(spots);

    std::vector<ray::RayPTLightTriangle> lights;
    BuildLightCatalogue(*source, lights);
    resources.SetLightTriangles(lights);

    const int environmentIndex = source->sky.environmentTexture;
    if (environmentIndex >= 0 && environmentIndex < static_cast<int>(source->environments.size())) {
        const auto& environment = source->environments[std::size_t(environmentIndex)];
        if (environment.width && environment.height &&
            environment.rgb.size() == std::size_t(environment.width) * environment.height * 3) {
            resources.SetEnvironment(environment.rgb, environment.width, environment.height);
        }
    }
    return resources.Build(mesh, materials, width, height, reason, traversal);
}

int RenderScene(const RtScene& scene, const RtRenderOptions& options,
                graphics::GraphicsDeviceType deviceType, rhi::BackendDriver driver,
                std::vector<std::uint8_t>& rgba, std::string& engine, std::string& reason,
                const std::atomic_bool* cancelled, std::vector<Float3>* linear) {
    auto host = CreateScheme3Host(options, deviceType, driver, reason);
    if (!host)
        return false;
    host->MakeCurrent();
    ray::RayPTSceneResources resources;
    if (!PrepareResources(scene, resources, options.width, options.height, reason))
        return false;
    engine = resources.UsesRayQuery() ? "RayTracing (GPU, scheme3 ray-query)"
                                      : "RayTracing (GPU, scheme3 compute-bvh)";

    ray::RayPTCamera camera;
    camera.eye = scene.camera.eye;
    camera.target = scene.camera.target;
    camera.up = scene.camera.up;
    camera.fovYRadians = scene.camera.fovYRadians;
    camera.orthographicHalfHeight = scene.camera.orthographicHalfHeight;
    ray::RayPTSky sky;
    sky.zenith = scene.sky.zenith;
    sky.horizon = scene.sky.horizon;
    sky.ground = scene.sky.ground;
    if (!scene.useSky) {
        // No sky: the legacy worker returns the flat background colour, which the
        // gradient reproduces when all three bands share it.
        sky.zenith = scene.backgroundColor;
        sky.horizon = scene.backgroundColor;
        sky.ground = scene.backgroundColor;
        sky.intensity = 1.0f;
    } else {
        sky.intensity = scene.sky.intensity;
    }
    sky.sunDirection = scene.sky.sunDirection;
    sky.sunAngularRadius = scene.sky.sunAngularRadius;
    sky.sunColor = scene.sky.sunColor;
    // useSky only switches the gradient/environment; the sun is an independent
    // light in the CPU reference (`PtLighting` always takes sky.sunIntensity).
    // Zeroing it here made every sun-only scene render black.
    sky.sunIntensity = scene.sky.sunIntensity;
    std::vector<ray::RayPTAreaLight> lights;
    // Area lights are tessellated into emissive geometry by PrepareResources so
    // they take part in BSDF-hit MIS; no analytic area lights are passed here.
    ray::RayPTOptions ptOptions;
    ptOptions.samplesPerPixel = (std::max)(1u, options.samples);
    ptOptions.maxOpaqueBounces =
        options.maxOpaqueBounces == UINT32_MAX ? 12u : options.maxOpaqueBounces;
    ptOptions.maxTransparentBounces =
        options.maxTransparentBounces == UINT32_MAX ? 6u : options.maxTransparentBounces;
    ptOptions.seed = options.seed;
    ptOptions.exposure = options.exposure;
    ptOptions.transparentBackground = options.transparentBackground;
    ptOptions.maxSampleRadiance = (options.suppressPreviewFireflies || options.previewDenoise ||
                                   std::getenv("MDS_SCHEME3_FORCE_CLAMP"))
                                      ? FireflyClamp()
                                      : 0.0f;

    // A single very large sample count exceeds the dispatch timeout of software
    // devices (llvmpipe/WARP). Accumulate in batches in the same HDR film: the
    // first AdvancePreview restarts the film, later ones blend and bump the seed.
    const std::uint32_t totalSamples = (std::max)(1u, ptOptions.samplesPerPixel);
    // Keep one dispatch short enough for the software device watchdog
    // ("compute_dispatch_failed"). The cost of a dispatch is roughly
    // pixels x samples x scene complexity, so scale the pixel-sample budget by
    // the triangle count instead of using the frame area alone.
    const std::uint64_t pixels = std::uint64_t((std::max)(1u, options.width)) *
                                 std::uint64_t((std::max)(1u, options.height));
    const std::uint64_t triangles =
        (std::max)(std::uint64_t(1), std::uint64_t(scene.triangles.size()));
    std::size_t glassMaterials = 0;
    for (const auto& material : scene.materials)
        glassMaterials += material.transmission > 0.5f ? 1 : 0;
    // Refraction chains are several times more expensive than opaque bounces.
    const std::uint64_t glassFactor = glassMaterials ? 4ull : 1ull;
    const std::uint64_t complexity =
        (std::max)(std::uint64_t(1), triangles / std::uint64_t(200000)) * glassFactor;
    const std::uint64_t budget = 2000000ull / complexity;
    const std::uint32_t batchCap =
        std::uint32_t((std::max)(std::uint64_t(1), (std::min)(std::uint64_t(16), budget / pixels)));
    // Start minimal and grow to a measured ~1 s dispatch: the a-priori estimate
    // cannot see per-scene costs such as refraction chains, and overshooting the
    // RHI fence timeout loses the device.
    std::uint32_t batchSamples = 1;
    auto render = [&]() {
        if (cancelled && cancelled->load()) {
            reason = "reference-render-cancelled";
            return false;
        }
        resources.ResetPreview();
        auto target = Graphics::CreateRenderTexture(
            RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                              TextureAccess::ColorAttachment | TextureAccess::Sampled |
                                  TextureAccess::CopySource},
            reason);
        if (!target)
            return false;
        bool ok = true;
        const auto submit = [&](bool photons) {
            bool submitted = false;
            RenderGraph graph;
            if (graph.Begin(reason)) {
                const auto handles = ray::ImportRayPTResources(graph, resources);
                if (photons)
                    graph.AddPass<ray::RayTracedPhotonPass>("RtScenePhotons", resources, handles);
                else
                    graph.AddPass<ray::RayTracedPathTracePass>("RtSceneScheme3", resources,
                                                               handles);
                const auto presentTarget = graph.ImportTexture(target);
                auto present = graph.AddPass("RtSceneScheme3Present");
                present.UseColorBuffer(presentTarget, 0, LoadOp::Clear, StoreOp::Store,
                                       Color{0, 0, 0, 1});
                graph.SetFinalOutput(presentTarget);
                if (graph.End(reason)) {
                    CommandBuffer commands;
                    RenderTextureHandle resolved;
                    if (graph.Compile(commands, resolved, reason)) {
                        GraphicsFence fence;
                        submitted = host->SubmitCommandBuffer(commands, &fence, reason) &&
                                    fence.Wait(600000);
                    }
                }
            }
            return submitted;
        };
        for (std::uint32_t done = 0; ok && done < totalSamples;) {
            if (cancelled && cancelled->load()) {
                reason = "reference-render-cancelled";
                ok = false;
                break;
            }
            // Advance the offset by the batch that is actually dispatched, not by
            // the self-tuned value: the old `done += batchSamples` increment used
            // the *next* batch size, so the loop skipped samples (8 spp dispatched
            // 1+2+2 and still reported done=8) and the seed offset drifted away
            // from previewSamples_, which the shader uses as its blend weight.
            const std::uint32_t batchCount = (std::min)(batchSamples, totalSamples - done);
            ray::RayPTOptions batch = ptOptions;
            batch.samplesPerPixel = batchCount;
            batch.seed = ptOptions.seed + done;
            const auto batchStart = std::chrono::steady_clock::now();
            // One particle per camera sample, as the legacy worker does.
            const std::uint32_t photonSamples =
                (batch.photonSamplesPerPixel > 0u && resources.PhotonProgram() &&
                 glassMaterials > 0u && !std::getenv("MDS_SCHEME3_NO_PHOTONS"))
                    ? batch.samplesPerPixel
                    : 0u;
            if (photonSamples > 0u) {
                // Clear the splat buffer, trace this batch's particles, then let
                // the camera pass add them (legacy particle ordering).
                resources.SetPhotonBatch(0u, batch.seed, true);
                ok = resources.UpdateParams(camera, sky, lights, batch, reason) && submit(true);
                if (ok) {
                    resources.SetPhotonBatch(photonSamples, batch.seed, false);
                    ok = resources.UpdateParams(camera, sky, lights, batch, reason) && submit(true);
                }
            }
            if (ok) {
                resources.SetPhotonBatch(photonSamples, batch.seed, false);
                ok = resources.AdvancePreview(camera, sky, lights, batch, reason) && submit(false);
            }
            // Parity debugging: MDS_SCHEME3_TRACE_BATCHES reports the linear
            // film at the frame centre after every dispatch, which tells a
            // normalisation defect (value drifts with the batch count) from a
            // transport difference.
            if (ok && std::getenv("MDS_SCHEME3_TRACE_BATCHES")) {
                std::vector<float> trace;
                std::string traceReason;
                if (resources.ReadOutputLinear(trace, traceReason)) {
                    const std::size_t traceWidth = (std::max)(1u, options.width);
                    const std::size_t traceHeight = (std::max)(1u, options.height);
                    const std::size_t index = ((traceHeight / 2) * traceWidth + traceWidth / 2) * 3;
                    double sum = 0.0, lo = 1e30, hi = -1e30;
                    for (float value : trace) {
                        sum += value;
                        lo = (std::min)(lo, double(value));
                        hi = (std::max)(hi, double(value));
                    }
                    const double mean = trace.empty() ? 0.0 : sum / double(trace.size());
                    std::fprintf(stderr,
                                 "[scheme3] done=%u batch=%u centre=(%g,%g,%g) mean=%g "
                                 "min=%g max=%g\n",
                                 done, batch.samplesPerPixel,
                                 index + 2 < trace.size() ? double(trace[index]) : -1.0,
                                 index + 2 < trace.size() ? double(trace[index + 1]) : -1.0,
                                 index + 2 < trace.size() ? double(trace[index + 2]) : -1.0, mean,
                                 lo, hi);
                }
            }
            // Self-tune to the device watchdog: long dispatches shrink the next
            // batch, short ones grow it again (bounded by the budget above).
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - batchStart)
                    .count();
            // Keep one dispatch near a second: halve when it gets close to the
            // fence timeout, double only while a doubled dispatch would stay
            // under the target.
            if (seconds > 2.5)
                batchSamples = (std::max)(1u, batchSamples / 2);
            else if (seconds < 1.0)
                batchSamples = (std::min)(batchCap, batchSamples * 2);
            done += batchCount;
        }
        Graphics::Destroy(target);
        return ok;
    };

    // Lavapipe can return empty traversals for a freshly built TLAS; retry the
    // whole resources object a few times before giving up.
    bool rendered = false;
    std::vector<std::uint8_t> frame;
    for (int attempt = 0; attempt < 4 && !rendered; ++attempt) {
        if (!render())
            return false;
        if (!resources.ReadOutputRgba(frame, reason))
            return false;
        double total = 0.0;
        for (std::size_t i = 0; i + 3 < frame.size(); i += 4)
            total += frame[i] + frame[i + 1] + frame[i + 2];
        rendered = !frame.empty() && total > 0.5;
        if (!rendered) {
            resources.Release();
            if (!PrepareResources(scene, resources, options.width, options.height, reason))
                return false;
        }
    }
    if (!rendered) {
        reason = "scheme3_empty_traversals";
        return false;
    }
    // A driver can report inline ray query yet return empty traversals (the
    // frame then contains the background only). Detect that degenerate result
    // and rebuild the scene with the compute BVH before reporting success.
    const auto featureless = [](const std::vector<std::uint8_t>& pixels) {
        if (pixels.size() < 64)
            return false;
        double sum = 0.0, sumSquares = 0.0;
        std::size_t count = 0;
        for (std::size_t i = 0; i + 2 < pixels.size(); i += 4) {
            for (int c = 0; c < 3; ++c) {
                const double value = pixels[i + c];
                sum += value;
                sumSquares += value * value;
                ++count;
            }
        }
        const double mean = sum / double(count);
        return sumSquares / double(count) - mean * mean < 1.0;
    };
    if (resources.UsesRayQuery() && featureless(frame)) {
        resources.Release();
        if (!PrepareResources(scene, resources, options.width, options.height, reason,
                              ray::RayPTTraversal::ComputeBvh))
            return false;
        frame.clear();
        if (!render() || !resources.ReadOutputRgba(frame, reason))
            return false;
        engine = "RayTracing (GPU, scheme3 compute-bvh)";
    }
    rgba = std::move(frame);
    if (linear) {
        std::vector<float> linearRgb;
        if (!resources.ReadOutputLinear(linearRgb, reason))
            return false;
        linear->clear();
        linear->reserve(linearRgb.size() / 3);
        for (std::size_t i = 0; i + 2 < linearRgb.size(); i += 3)
            linear->push_back({linearRgb[i], linearRgb[i + 1], linearRgb[i + 2]});
    }
    reason.clear();
    return true;
}

std::uint64_t Fnv(std::uint64_t hash, const void* data, std::size_t bytes) {
    const auto* values = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        hash ^= values[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

std::uint64_t SceneFingerprint(const RtScene& scene) {
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](const void* data, std::size_t bytes) { hash = Fnv(hash, data, bytes); };
    const std::uint64_t triangles = scene.triangles.size();
    const std::uint64_t materials = scene.materials.size();
    const std::uint64_t lights = scene.areaLights.size();
    mix(&triangles, sizeof(triangles));
    mix(&materials, sizeof(materials));
    mix(&lights, sizeof(lights));
    for (const auto& light : scene.areaLights) {
        mix(light.corner.data(), sizeof(float) * 3);
        mix(light.edgeU.data(), sizeof(float) * 3);
        mix(light.edgeV.data(), sizeof(float) * 3);
        mix(light.emission.data(), sizeof(float) * 3);
        mix(light.normal.data(), sizeof(float) * 3);
        mix(&light.doubleSided, sizeof(light.doubleSided));
    }
    mix(scene.camera.eye.data(), sizeof(float) * 3);
    mix(scene.camera.target.data(), sizeof(float) * 3);
    mix(&scene.camera.fovYRadians, sizeof(float));
    if (!scene.triangles.empty())
        mix(scene.triangles.front().position.data(), sizeof(float) * 9);
    if (!scene.environments.empty()) {
        const std::uint64_t size = scene.environments.front().rgb.size();
        mix(&size, sizeof(size));
    }
    return hash;
}

} // namespace

struct Scheme3Preview::State {
    std::shared_ptr<GraphicsHost> host;
    GraphicsDeviceType device = GraphicsDeviceType::Unknown;
    rhi::BackendDriver driver = rhi::BackendDriver::Hardware;
    std::uint32_t width = 0, height = 0;
    ray::RayPTSceneResources resources;
    ray::RayPTPreviewDenoiseResources denoiser;
    ray::RayPTPreviewSvgfResources svgf;
    bool svgfUnavailable = false;
    bool sharcDispatchFailed = false;
    std::uint32_t filmSeed = 1;
    std::uint64_t fingerprint = 0;
    bool hasScene = false;
    RtRenderOptions sceneOptions;
    ray::RayPTCamera camera;
    ray::RayPTSky sky;
    Float3 sharcSunDirection{};
    std::vector<ray::RayPTAreaLight> lights;
    std::uint32_t backendKind = 0;

    ~State() {
        if (host) {
            GraphicsHost::BindScope binding(*host);
            svgf.Release();
            denoiser.Release();
            resources.Release();
        }
    }
};

namespace {

struct SnapshotOutput {
    const ray::RayPTPreviewScaleResources& scale;
    graphics::ComputeTextureHandle texture;
    unsigned width, height;
};

ray::RayPTCamera PreviewCamera(const RtCamera& camera) {
    return {camera.eye, camera.target, camera.up, camera.fovYRadians,
            camera.orthographicHalfHeight};
}

bool PreviewHostMatches(const Scheme3Preview::State& state, const RtRenderOptions& options,
                        const rhi::BackendOptions& backend,
                        const std::shared_ptr<GraphicsHost>& borrowed) {
    return state.host && (!borrowed || state.host == borrowed) &&
           state.device == DeviceFor(backend.backend) && state.driver == backend.driver &&
           state.width == options.width && state.height == options.height;
}

bool WantsSvgf(const RtRenderOptions& options) {
    return options.previewHistoryMax && !options.transparentBackground &&
           !std::getenv("MDS_SCHEME3_NO_DENOISE");
}

bool WantsSharc(const RtRenderOptions& options) {
    return options.previewSharc && !options.transparentBackground;
}

const char* SharcFailureReason(const std::string& reason) {
    return reason.empty() ? "unknown error" : reason.c_str();
}

void ReportSharcUnavailable(const std::string& reason) {
    std::fprintf(stderr, "Scheme 3 preview: SHaRC unavailable (%s)\n", SharcFailureReason(reason));
}

void InvalidatePreviewFilm(Scheme3Preview& preview) {
    preview.samples = 0;
    if (preview.state) {
        preview.state->resources.ResetPreview();
        preview.state->svgf.InvalidateHistory();
    }
}

void InvalidatePreview(Scheme3Preview& preview) {
    InvalidatePreviewFilm(preview);
    if (preview.state)
        preview.state->resources.ResetPreviewSharc();
}

enum class PreviewFrameResult {
    NotSubmitted,
    SubmissionFailed,
    ReadbackFailed,
    Complete
};

PreviewFrameResult AdvancePreviewFrame(Scheme3Preview::State& state, const RtRenderOptions& options,
                                       std::vector<std::uint8_t>& rgba, std::string& reason,
                                       const SnapshotOutput* snapshot, bool svgf, bool sharc) {
    const bool denoise = !svgf && (options.previewDenoise || options.suppressPreviewFireflies) &&
                         !std::getenv("MDS_SCHEME3_NO_DENOISE");
    if (snapshot && denoise &&
        ((!state.denoiser.Valid() && !state.denoiser.Build(state.width, state.height, reason)) ||
         !state.denoiser.UpdateParams(options.exposure, PreviewDenoiseTolerance(), reason)))
        return PreviewFrameResult::NotSubmitted;
    RenderGraph graph;
    if (!graph.Begin(reason))
        return PreviewFrameResult::NotSubmitted;
    const auto handles = ray::ImportRayPTResources(graph, state.resources, svgf, sharc);
    if (sharc) {
        if (!state.resources.PreviewSharcFrames())
            graph.AddPass<ray::RayPTSharcPass>("Scheme3PreviewSharcClear", state.resources, handles,
                                               ray::RayPTSharcStage::Clear);
        graph.AddPass<ray::RayPTSharcPass>("Scheme3PreviewSharcUpdate", state.resources, handles,
                                           ray::RayPTSharcStage::Update);
        graph.AddPass<ray::RayPTSharcPass>("Scheme3PreviewSharcResolve", state.resources, handles,
                                           ray::RayPTSharcStage::Resolve);
    }
    graph.AddPass<ray::RayTracedPathTracePass>("Scheme3Preview", state.resources, handles);
    auto source = handles.outputTexture;
    if (svgf) {
        graph.AddPass<ray::RayPTGuidePass>("Scheme3PreviewGuides", state.resources, handles);
        source = ray::AddRayPTPreviewSvgfPasses(graph, state.svgf, handles.linearTexture,
                                                handles.guidePosition, handles.guideNormal);
        if (!source) {
            reason = "scheme3_preview_svgf_graph";
            return PreviewFrameResult::NotSubmitted;
        }
    }
    if (snapshot) {
        if (denoise) {
            const auto filter = ray::ImportRayPTPreviewDenoiseResources(graph, state.denoiser);
            graph.AddPass<ray::RayPTPreviewDenoisePass>("Scheme3PreviewDenoise", state.denoiser,
                                                        handles.linearTexture, filter);
            source = filter.output;
        }
        const auto dest = graph.ImportComputeTexture(snapshot->texture);
        graph.AddPass<ray::RayPTPreviewScalePass>("Scheme3PreviewSnapshot", snapshot->scale, source,
                                                  dest, snapshot->width, snapshot->height);
    }
    CommandBuffer commands;
    RenderTextureHandle resolved;
    if (!graph.End(reason) || !graph.Compile(commands, resolved, reason))
        return PreviewFrameResult::NotSubmitted;
    GraphicsFence fence;
    if (!state.host->SubmitCommandBuffer(commands, &fence, reason))
        return PreviewFrameResult::SubmissionFailed;
    if (!fence.Wait(600000)) {
        reason = "scheme3_preview_fence_wait_failed";
        return PreviewFrameResult::SubmissionFailed;
    }
    if (!snapshot) {
        bool ok;
        if (svgf) {
            ok = state.svgf.ReadOutputRgba(rgba, reason);
        } else {
            ok = state.resources.ReadOutputRgba(rgba, reason);
            if (ok && denoise)
                DenoisePreview(rgba, state.width, state.height);
        }
        if (!ok)
            return PreviewFrameResult::ReadbackFailed;
    }
    return PreviewFrameResult::Complete;
}

bool TracePreviewSamples(Scheme3Preview& preview, std::vector<std::uint8_t>& rgba,
                         std::string& engine, std::string& reason,
                         const std::atomic_bool* cancelled, const SnapshotOutput* snapshot) {
    auto& state = *preview.state;
    // Continuation and camera-only frames retain the sidecar's film settings.
    const auto& render = state.sceneOptions;
    ray::RayPTOptions ptOptions;
    ptOptions.samplesPerPixel = (std::max)(1u, render.samples);
    ptOptions.maxOpaqueBounces =
        render.maxOpaqueBounces == UINT32_MAX ? 12u : render.maxOpaqueBounces;
    ptOptions.maxTransparentBounces =
        render.maxTransparentBounces == UINT32_MAX ? 6u : render.maxTransparentBounces;
    ptOptions.exposure = render.exposure;
    ptOptions.transparentBackground = render.transparentBackground;
    ptOptions.maxSampleRadiance = (render.suppressPreviewFireflies || render.previewDenoise ||
                                   std::getenv("MDS_SCHEME3_FORCE_CLAMP"))
                                      ? FireflyClamp()
                                      : 0.0f;
    GraphicsHost::BindScope binding(*state.host);
    bool sharc = state.resources.HasPreviewSharc();
    const bool sharcReady = state.resources.PreviewSharcReady();
    bool svgf = false;
    const auto prepareSvgf = [&] {
        if (!WantsSvgf(render) || state.svgfUnavailable)
            return false;
        const ray::RayPTPreviewSvgfSettings settings{
            render.previewHistoryMax, render.previewDepthRel, render.previewNormalDot,
            render.previewAlphaMin};
        // The stationary film already contains all samples for this view.
        // Use it directly, not as an additional independent temporal sample.
        if (!state.resources.EnablePreviewGuides(reason) ||
            (!state.svgf.Valid() && !state.svgf.Build(state.width, state.height, reason)) ||
            !state.svgf.UpdateParams(state.camera, render.exposure, reason, preview.samples == 0,
                                     preview.samples + ptOptions.samplesPerPixel, settings)) {
            state.svgf.Release();
            state.resources.ReleasePreviewGuides();
            state.svgfUnavailable = true;
            reason.clear(); // Keep the existing preview on devices without SVGF resources.
            return false;
        }
        return true;
    };
    const auto trace = [&] {
        svgf = prepareSvgf();
        // New camera films get fresh jitter/path samples under SVGF. The tracer adds the
        // current film's sample offset; subtract it here to keep one RNG stream.
        ptOptions.seed = svgf ? state.filmSeed - preview.samples : render.seed;
        if (!state.resources.AdvancePreview(state.camera, state.sky, state.lights, ptOptions,
                                            reason))
            return PreviewFrameResult::NotSubmitted;
        return AdvancePreviewFrame(state, render, rgba, reason, snapshot, svgf, sharc);
    };
    auto result = trace();
    if (sharc && result == PreviewFrameResult::NotSubmitted && !(cancelled && cancelled->load())) {
        // No graph work was submitted. Drop both histories before retrying the
        // baseline, so it cannot accumulate into earlier cache-estimated samples.
        ReportSharcUnavailable(reason);
        InvalidatePreview(preview);
        state.resources.ReleasePreviewSharc();
        sharc = false;
        reason.clear();
        result = trace();
    } else if (sharc && result == PreviewFrameResult::SubmissionFailed) {
        // An error can occur after partial submission. Do not retry another
        // graph into this film or switch preview paths in this call.
        state.sharcDispatchFailed = true;
        ReportSharcUnavailable(reason);
        reason =
            std::string("scheme3_preview_sharc_dispatch_failed: ") + SharcFailureReason(reason);
    }
    if (result != PreviewFrameResult::Complete || (cancelled && cancelled->load())) {
        // A failed dispatch/readback must not be continued as a published film.
        InvalidatePreview(preview);
        if (cancelled && cancelled->load())
            reason = "reference-render-cancelled";
        return false;
    }
    if (svgf) {
        state.svgf.CommitFrame();
        state.filmSeed += ptOptions.samplesPerPixel;
    }
    if (sharc)
        state.resources.CommitPreviewSharc();
    preview.samples += ptOptions.samplesPerPixel;
    engine = state.resources.UsesRayQuery() ? "RayTracing (GPU, scheme3 ray-query"
                                            : "RayTracing (GPU, scheme3 compute-bvh";
    if (svgf)
        engine += ", SVGF";
    if (sharc)
        engine += sharcReady ? ", SHaRC" : ", SHaRC warmup";
    else if (WantsSharc(render))
        engine += ", SHaRC unavailable";
    if (snapshot)
        engine += ", resident";
    engine += ')';
    return true;
}

} // namespace

bool CanRenderWithScheme3(const RtScene& scene, std::string* reason) {
    std::string local;
    const bool ok = !Unsupported(scene, local);
    if (reason)
        *reason = local;
    return ok;
}

namespace {

bool AdvanceScheme3PreviewImpl(Scheme3Preview& preview, const RtScene* newScene,
                               const RtRenderOptions& options, const rhi::BackendOptions& backend,
                               std::vector<std::uint8_t>& rgba, std::string& engine,
                               std::string& reason, const std::atomic_bool* cancelled, bool restart,
                               const std::shared_ptr<GraphicsHost>& borrowed,
                               const SnapshotOutput* snapshot) {
    reason.clear();
    if (cancelled && cancelled->load()) {
        InvalidatePreview(preview);
        reason = "reference-render-cancelled";
        return false;
    }
    if (!preview.state)
        preview.state = std::make_shared<Scheme3Preview::State>();
    auto& state = *preview.state;
    const auto deviceType = DeviceFor(backend.backend);
    if (deviceType == GraphicsDeviceType::Unknown) {
        reason = "scheme3_unsupported_backend";
        return false;
    }

    const bool rebuild = restart || !state.hasScene || newScene != nullptr;
    if (rebuild) {
        InvalidatePreview(preview);
        state.hasScene = false;
        if (!newScene) {
            reason = "scheme3_preview_scene_required";
            return false;
        }
        if (Unsupported(*newScene, reason))
            return false;
        if (!PreviewHostMatches(state, options, backend, borrowed)) {
            if (state.host) {
                GraphicsHost::BindScope binding(*state.host);
                state.svgf.Release();
                state.denoiser.Release();
                state.resources.Release();
            }
            if (borrowed)
                state.host = borrowed;
            else
                state.host = CreateScheme3Host(options, deviceType, backend.driver, reason);
            if (!state.host)
                return false;
            state.device = deviceType;
            state.driver = backend.driver;
            state.width = options.width;
            state.height = options.height;
            state.sharcDispatchFailed = false;
        }
        GraphicsHost::BindScope binding(*state.host);
        if (!WantsSvgf(options))
            state.svgf.Release();
        state.svgfUnavailable = false;
        state.resources.Release();
        if (!PrepareResources(*newScene, state.resources, options.width, options.height, reason))
            return false;
#ifdef __ANDROID__
        // Compute-BVH must not take over the Android presentation queue if
        // resource creation selected it despite ray-query device support.
        if (snapshot && !state.resources.UsesRayQuery())
            return reason = "scheme3_resident_requires_ray_query", false;
#endif
        if (WantsSharc(options) && !state.sharcDispatchFailed) {
            if (options.maxOpaqueBounces < 3u)
                ReportSharcUnavailable("requires at least three opaque bounces");
            else if (!state.resources.EnablePreviewSharc(reason))
                ReportSharcUnavailable(reason);
            reason.clear();
        }
        state.camera = PreviewCamera(newScene->camera);
        state.sky.zenith = newScene->sky.zenith;
        state.sky.horizon = newScene->sky.horizon;
        state.sky.ground = newScene->sky.ground;
        if (!newScene->useSky) {
            state.sky.zenith = newScene->backgroundColor;
            state.sky.horizon = newScene->backgroundColor;
            state.sky.ground = newScene->backgroundColor;
            state.sky.intensity = 1.0f;
        } else {
            state.sky.intensity = newScene->sky.intensity;
        }
        state.sky.sunDirection = newScene->sky.sunDirection;
        state.sharcSunDirection = state.sky.sunDirection;
        state.sky.sunAngularRadius = newScene->sky.sunAngularRadius;
        state.sky.sunColor = newScene->sky.sunColor;
        // Same as RenderScene: the sun is independent of the sky switch.
        state.sky.sunIntensity = newScene->sky.sunIntensity;
        state.lights.clear();
        // PrepareResources tessellates areaLights into emissive geometry.
        state.sceneOptions = options;
        state.filmSeed = options.seed;
        state.hasScene = true;
        state.resources.ResetPreview();
    } else if (!preview.samples || !PreviewHostMatches(state, options, backend, borrowed)) {
        reason = "scheme3_preview_scene_required";
        return false;
    }
    return TracePreviewSamples(preview, rgba, engine, reason, cancelled, snapshot);
}

bool AdvanceScheme3PreviewCameraImpl(Scheme3Preview& preview, const RtCamera& camera,
                                     const Float3& sunDirection, const RtRenderOptions& options,
                                     const rhi::BackendOptions& backend,
                                     std::vector<std::uint8_t>& rgba, std::string& engine,
                                     std::string& reason, const std::atomic_bool* cancelled,
                                     const std::shared_ptr<GraphicsHost>& borrowed,
                                     const SnapshotOutput* snapshot) {
    reason.clear();
    if (cancelled && cancelled->load()) {
        InvalidatePreview(preview);
        return reason = "reference-render-cancelled", false;
    }
    if (!preview.state || !preview.samples || !preview.state->hasScene ||
        !PreviewHostMatches(*preview.state, options, backend, borrowed))
        return reason = "scheme3_preview_scene_required", false;
    auto& state = *preview.state;
    const auto& render = state.sceneOptions;
    if (render.samples != options.samples || render.seed != options.seed ||
        render.exposure != options.exposure || render.previewDenoise != options.previewDenoise ||
        render.previewHistoryMax != options.previewHistoryMax ||
        render.previewDepthRel != options.previewDepthRel ||
        render.previewNormalDot != options.previewNormalDot ||
        render.previewAlphaMin != options.previewAlphaMin ||
        render.previewSharc != options.previewSharc ||
        render.transparentBackground != options.transparentBackground ||
        render.maxOpaqueBounces != options.maxOpaqueBounces ||
        render.maxTransparentBounces != options.maxTransparentBounces)
        return reason = "scheme3_preview_scene_required", false;

    const auto sameDirection = [](float a, float b) {
        return std::abs(a - b) <= 1e-4f * (std::max)({1.f, std::abs(a), std::abs(b)});
    };
    if (state.sky.sunIntensity > 0.f && !std::equal(sunDirection.begin(), sunDirection.end(),
                                                    state.sky.sunDirection.begin(), sameDirection))
        state.svgf.InvalidateHistory();
    if (state.resources.HasPreviewSharc() && state.sky.sunIntensity > 0.f &&
        !std::equal(sunDirection.begin(), sunDirection.end(), state.sharcSunDirection.begin(),
                    sameDirection)) {
        state.resources.ResetPreviewSharc();
        state.sharcSunDirection = sunDirection;
    }
    state.camera = PreviewCamera(camera);
    state.sky.sunDirection = sunDirection;
    // At weight zero the shader overwrites every pixel; it never reads old radiance.
    state.resources.ResetPreview();
    preview.samples = 0;
    return TracePreviewSamples(preview, rgba, engine, reason, cancelled, snapshot);
}

} // namespace

bool AdvanceScheme3Preview(Scheme3Preview& preview, const RtScene* newScene,
                           const RtRenderOptions& options, const rhi::BackendOptions& backend,
                           std::vector<std::uint8_t>& rgba, std::string& engine,
                           std::string& reason, const std::atomic_bool* cancelled, bool restart) {
    return AdvanceScheme3PreviewImpl(preview, newScene, options, backend, rgba, engine, reason,
                                     cancelled, restart, {}, nullptr);
}

bool AdvanceScheme3PreviewCamera(Scheme3Preview& preview, const RtCamera& camera,
                                 const Float3& sunDirection, const RtRenderOptions& options,
                                 const rhi::BackendOptions& backend,
                                 std::vector<std::uint8_t>& rgba, std::string& engine,
                                 std::string& reason, const std::atomic_bool* cancelled) {
    return AdvanceScheme3PreviewCameraImpl(preview, camera, sunDirection, options, backend, rgba,
                                           engine, reason, cancelled, {}, nullptr);
}

struct ResidentScheme3Preview::Impl {
    explicit Impl(rhi::Device& d) : device(d) {}
    rhi::Device& device;
    std::shared_ptr<GraphicsHost> host;
    Scheme3Preview film;
    std::weak_ptr<ReferencePreview> owner;
    ray::RayPTPreviewScaleResources scale;
    struct Slot {
        graphics::ComputeTextureHandle texture;
        unsigned width, height;
        std::weak_ptr<const rhi::ResidentRgbaTexture> lease;
    };
    std::vector<Slot> slots;

    void CollectSlots(unsigned keepWidth = 0, unsigned keepHeight = 0) {
        slots.erase(std::remove_if(slots.begin(), slots.end(),
                                   [&](const auto& slot) {
                                       if ((slot.width == keepWidth && slot.height == keepHeight) ||
                                           !slot.lease.expired())
                                           return false;
                                       Graphics::Destroy(slot.texture);
                                       return true;
                                   }),
                    slots.end());
    }

    ~Impl() {
        if (host) {
            GraphicsHost::BindScope binding(*host);
            film = {};
            scale.Release();
            for (const auto& slot : slots)
                Graphics::Destroy(slot.texture);
        }
    }
};

ResidentScheme3Preview::ResidentScheme3Preview(rhi::Device& device)
    : impl_(std::make_unique<Impl>(device)) {
}

ResidentScheme3Preview::~ResidentScheme3Preview() = default;

void ResidentScheme3Preview::Collect() {
    auto& state = *impl_;
    if (!state.host || state.device.Status().state != rhi::DeviceState::Ready)
        return;
    GraphicsHost::BindScope binding(*state.host);
    if (state.owner.expired())
        state.film = {};
    state.CollectSlots();
}

bool ResidentScheme3Preview::Advance(const std::shared_ptr<ReferencePreview>& owner,
                                     const RtScene* scene, const RtCamera* camera,
                                     const Float3* sun, const RtRenderOptions& options,
                                     const rhi::BackendOptions& backend, unsigned width,
                                     unsigned height, Result& result, std::string& engine,
                                     std::string& reason, const std::atomic_bool* cancelled) {
    result = {};
    auto& state = *impl_;
    if (!owner || !width || !height || (camera && !sun) ||
        backend.backend != rhi::Backend::Vulkan || state.device.BackendType() != backend.backend ||
        state.device.Status().state != rhi::DeviceState::Ready)
        return reason = "scheme3_resident_device_unavailable", false;
    if (cancelled && cancelled->load()) {
        if (state.owner.lock() == owner)
            InvalidatePreview(state.film);
        return reason = "reference-render-cancelled", false;
    }
    if (state.owner.lock() != owner) {
        state.film = {};
        state.owner = owner;
    }
    if (!scene && !state.film.samples)
        return reason = "scheme3_preview_scene_required", false;
    if (!state.host)
        state.host = graphics::detail::BorrowComputeHost(state.device, GraphicsDeviceType::Vulkan);
    GraphicsHost::BindScope binding(*state.host);
    if (!state.scale.Valid() && !state.scale.Build(reason))
        return false;

    // Slot reuse is ordered on the graphics queue. All CPU frames, including
    // the prepared renderer frame, keep a lease until they stop recording it.
    state.CollectSlots(width, height);
    auto slot = std::find_if(state.slots.begin(), state.slots.end(), [&](const auto& item) {
        return item.width == width && item.height == height && item.lease.expired();
    });
    if (slot == state.slots.end()) {
        const auto texture = Graphics::CreateComputeTexture({width, height}, reason);
        if (!texture)
            return false;
        state.slots.push_back({texture, width, height, {}});
        slot = state.slots.end() - 1;
    }
    const auto native = graphics::detail::NativeComputeTexture(*state.host, slot->texture);
    if (!native)
        return reason = "scheme3_resident_texture_unavailable", false;
    auto lease = std::make_shared<const rhi::ResidentRgbaTexture>(
        rhi::ResidentRgbaTexture{native, width, height});
    const SnapshotOutput snapshot{state.scale, slot->texture, width, height};
    std::vector<std::uint8_t> unused;
    const bool ok =
        camera
            ? AdvanceScheme3PreviewCameraImpl(state.film, *camera, *sun, options, backend, unused,
                                              engine, reason, cancelled, state.host, &snapshot)
            : AdvanceScheme3PreviewImpl(state.film, scene, options, backend, unused, engine, reason,
                                        cancelled, scene != nullptr, state.host, &snapshot);
    if (!ok)
        return false;
    slot->lease = lease;
    result = {std::move(lease), state.film.samples};
    return true;
}

bool RenderRtSceneScheme3(const RtScene& scene, const RtRenderOptions& options,
                          const rhi::BackendOptions& backend, std::vector<std::uint8_t>& rgba,
                          std::string& engine, std::string& reason,
                          const std::atomic_bool* cancelled, std::vector<Float3>* linear) {
    reason.clear();
    if (Unsupported(scene, reason))
        return false;
    const auto deviceType = DeviceFor(backend.backend);
    if (deviceType == GraphicsDeviceType::Unknown) {
        reason = "scheme3_unsupported_backend";
        return false;
    }
    const int result = RenderScene(scene, options, deviceType, backend.driver, rgba, engine, reason,
                                   cancelled, linear);
    return result != 0;
}

} // namespace mikudancestudio::rt
