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

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

// Lightweight bilateral pass for the interactive preview. Tonemapping is
// concave, so filtering the linear film would brighten the frame; the legacy
// SVG filter works on displayed values, and so does this one.
void DenoiseToRgba(const std::vector<float>& linear, std::uint32_t width, std::uint32_t height,
                   float exposure, std::vector<std::uint8_t>& rgba) {
    const std::size_t pixels = std::size_t(width) * height;
    std::vector<float> display(pixels * 3, 0.0f);
    const auto tonemap = [](float value) {
        const float x = (std::max)(value, 0.0f);
        const float mapped = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
        const float clamped = (std::min)((std::max)(mapped, 0.0f), 1.0f);
        return std::pow(clamped, 1.0f / 2.2f) * 255.0f;
    };
    for (std::size_t i = 0; i < pixels; ++i) {
        display[i * 3 + 0] = tonemap(linear[i * 3 + 0] * exposure);
        display[i * 3 + 1] = tonemap(linear[i * 3 + 1] * exposure);
        display[i * 3 + 2] = tonemap(linear[i * 3 + 2] * exposure);
    }
    const auto luminance = [&](std::uint32_t x, std::uint32_t y) {
        const std::size_t index = (std::size_t(y) * width + x) * 3;
        return 0.2126f * display[index] + 0.7152f * display[index + 1] +
               0.0722f * display[index + 2];
    };
    rgba.assign(pixels * 4, 0);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const float center = luminance(x, y);
            float sum[3] = {0.0f, 0.0f, 0.0f};
            float total = 0.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int sx = int(x) + dx;
                    const int sy = int(y) + dy;
                    if (sx < 0 || sy < 0 || sx >= int(width) || sy >= int(height))
                        continue;
                    const float difference =
                        std::abs(luminance(std::uint32_t(sx), std::uint32_t(sy)) - center);
                    // 8-bit luminance units: ~12 levels tolerance keeps edges.
                    float tolerance = 0.08f;
                    if (const char* value = std::getenv("MDS_SCHEME3_DENOISE_WEIGHT"))
                        tolerance = float(std::atof(value));
                    const float weight = 1.0f / (1.0f + difference * tolerance);
                    const std::size_t index = (std::size_t(sy) * width + std::uint32_t(sx)) * 3;
                    sum[0] += display[index + 0] * weight;
                    sum[1] += display[index + 1] * weight;
                    sum[2] += display[index + 2] * weight;
                    total += weight;
                }
            }
            const std::size_t out = (std::size_t(y) * width + x) * 4;
            for (int c = 0; c < 3; ++c)
                rgba[out + c] =
                    std::uint8_t(std::lround((std::min)((std::max)(sum[c] / total, 0.0f), 255.0f)));
            rgba[out + 3] = 255;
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

// Packs every used albedo texture into one RGBA8 atlas (each scaled to at most
// kMaxTexture) and rewrites the mesh UVs into atlas space. Returns false when
// the scene has no usable textures.
bool PrepareAtlas(const RtScene& scene, ray::RayPTMesh& mesh,
                  std::vector<ray::RayPTMaterial>& materials, std::vector<std::uint8_t>& rgba,
                  std::uint32_t& atlasWidth, std::uint32_t& atlasHeight) {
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
    bool rewritten = false;
    for (std::size_t tri = 0; tri < mesh.triangleMaterial.size(); ++tri) {
        const std::uint32_t materialIndex = mesh.triangleMaterial[tri];
        if (materialIndex >= materials.size() || materialIndex >= scene.materials.size())
            continue;
        const int textureIndex = scene.materials[materialIndex].texture;
        if (textureIndex < 0 || std::size_t(textureIndex) >= rects.size() ||
            !rects[std::size_t(textureIndex)].valid)
            continue;
        const AtlasRect& rect = rects[std::size_t(textureIndex)];
        materials[materialIndex].atlas = true;
        for (int corner = 0; corner < 3; ++corner) {
            const std::size_t offset = (tri * 3 + std::size_t(corner)) * 2;
            float u = mesh.uvs[offset] - std::floor(mesh.uvs[offset]);
            float v = mesh.uvs[offset + 1] - std::floor(mesh.uvs[offset + 1]);
            mesh.uvs[offset] = (float(rect.x) + u * float(rect.w)) / float(atlasWidth);
            mesh.uvs[offset + 1] = (float(rect.y) + v * float(rect.h)) / float(atlasHeight);
        }
        rewritten = true;
    }
    return rewritten;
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
    ray::RayPTMesh mesh;
    std::vector<ray::RayPTMaterial> materials;
    Flatten(scene, mesh, materials);

    std::vector<std::uint8_t> atlas;
    std::uint32_t atlasWidth = 0, atlasHeight = 0;
    if (PrepareAtlas(scene, mesh, materials, atlas, atlasWidth, atlasHeight)) {
        resources.SetAlbedoAtlas(std::move(atlas), atlasWidth, atlasHeight);
        mesh.triangleAlbedos.clear();
    }

    std::vector<ray::RayPTSpotLight> spots;
    spots.reserve(scene.spotLights.size());
    for (const auto& light : scene.spotLights) {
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
    BuildLightCatalogue(scene, lights);
    resources.SetLightTriangles(lights);

    const int environmentIndex = scene.sky.environmentTexture;
    if (environmentIndex >= 0 && environmentIndex < static_cast<int>(scene.environments.size())) {
        const auto& environment = scene.environments[std::size_t(environmentIndex)];
        if (environment.width && environment.height &&
            environment.rgb.size() == std::size_t(environment.width) * environment.height * 3) {
            resources.SetEnvironment(environment.rgb, environment.width, environment.height);
        }
    }
    return resources.Build(mesh, materials, width, height, reason, traversal);
}

int RenderScene(const RtScene& scene, const RtRenderOptions& options,
                graphics::GraphicsDeviceType deviceType, std::vector<std::uint8_t>& rgba,
                std::string& engine, std::string& reason, const std::atomic_bool* cancelled,
                std::vector<Float3>* linear) {
    auto host =
        GraphicsHost::CreateOffscreenSoftware(options.width, options.height, deviceType, reason);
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
    lights.reserve(scene.areaLights.size());
    for (const auto& light : scene.areaLights) {
        ray::RayPTAreaLight out;
        out.corner = light.corner;
        out.edgeU = light.edgeU;
        out.edgeV = light.edgeV;
        out.emission = light.emission;
        out.normal = light.normal;
        out.doubleSided = light.doubleSided;
        lights.push_back(out);
    }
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
                 !std::getenv("MDS_SCHEME3_NO_PHOTONS"))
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
    std::unique_ptr<GraphicsHost> host;
    GraphicsDeviceType device = GraphicsDeviceType::Unknown;
    std::uint32_t width = 0, height = 0;
    ray::RayPTSceneResources resources;
    std::uint64_t fingerprint = 0;
    bool hasScene = false;
    ray::RayPTCamera camera;
    ray::RayPTSky sky;
    std::vector<ray::RayPTAreaLight> lights;
    std::uint32_t backendKind = 0;
};

namespace {

bool AdvancePreviewFrame(Scheme3Preview::State& state, const RtRenderOptions& options,
                         std::vector<std::uint8_t>& rgba, std::string& reason) {
    auto target = Graphics::CreateRenderTexture(RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                                                                  TextureAccess::ColorAttachment |
                                                                      TextureAccess::Sampled |
                                                                      TextureAccess::CopySource},
                                                reason);
    if (!target)
        return false;
    bool ok = false;
    RenderGraph graph;
    if (graph.Begin(reason)) {
        const auto handles = ray::ImportRayPTResources(graph, state.resources);
        graph.AddPass<ray::RayTracedPathTracePass>("Scheme3Preview", state.resources, handles);
        const auto presentTarget = graph.ImportTexture(target);
        auto present = graph.AddPass("Scheme3PreviewPresent");
        present.UseColorBuffer(presentTarget, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
        graph.SetFinalOutput(presentTarget);
        if (graph.End(reason)) {
            CommandBuffer commands;
            RenderTextureHandle resolved;
            if (graph.Compile(commands, resolved, reason)) {
                GraphicsFence fence;
                ok =
                    state.host->SubmitCommandBuffer(commands, &fence, reason) && fence.Wait(600000);
                if (ok) {
                    const bool denoise =
                        (options.previewDenoise || options.suppressPreviewFireflies) &&
                        !std::getenv("MDS_SCHEME3_NO_DENOISE");
                    std::vector<float> linear;
                    if (denoise && state.resources.ReadOutputLinear(linear, reason)) {
                        DenoiseToRgba(linear, state.width, state.height, options.exposure, rgba);
                    } else {
                        ok = state.resources.ReadOutputRgba(rgba, reason);
                    }
                }
            }
        }
    }
    Graphics::Destroy(target);
    return ok;
}

} // namespace

bool CanRenderWithScheme3(const RtScene& scene, std::string* reason) {
    std::string local;
    const bool ok = !Unsupported(scene, local);
    if (reason)
        *reason = local;
    return ok;
}

bool AdvanceScheme3Preview(Scheme3Preview& preview, const RtScene* newScene,
                           const RtRenderOptions& options, const rhi::BackendOptions& backend,
                           std::vector<std::uint8_t>& rgba, std::string& engine,
                           std::string& reason, const std::atomic_bool* cancelled, bool restart) {
    reason.clear();
    if (cancelled && cancelled->load()) {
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
        if (!newScene) {
            reason = "scheme3_preview_scene_required";
            return false;
        }
        if (Unsupported(*newScene, reason))
            return false;
        if (!state.host || state.device != deviceType || state.width != options.width ||
            state.height != options.height) {
            state.host = GraphicsHost::CreateOffscreenSoftware(options.width, options.height,
                                                               deviceType, reason);
            if (!state.host)
                return false;
            state.device = deviceType;
            state.width = options.width;
            state.height = options.height;
        }
        state.host->MakeCurrent();
        state.resources.Release();
        if (!PrepareResources(*newScene, state.resources, options.width, options.height, reason))
            return false;
        state.camera.eye = newScene->camera.eye;
        state.camera.target = newScene->camera.target;
        state.camera.up = newScene->camera.up;
        state.camera.fovYRadians = newScene->camera.fovYRadians;
        state.camera.orthographicHalfHeight = newScene->camera.orthographicHalfHeight;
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
        state.sky.sunAngularRadius = newScene->sky.sunAngularRadius;
        state.sky.sunColor = newScene->sky.sunColor;
        // Same as RenderScene: the sun is independent of the sky switch.
        state.sky.sunIntensity = newScene->sky.sunIntensity;
        state.lights.clear();
        state.lights.reserve(newScene->areaLights.size());
        for (const auto& light : newScene->areaLights) {
            ray::RayPTAreaLight out;
            out.corner = light.corner;
            out.edgeU = light.edgeU;
            out.edgeV = light.edgeV;
            out.emission = light.emission;
            out.normal = light.normal;
            state.lights.push_back(out);
        }
        state.hasScene = true;
        state.resources.ResetPreview();
        preview.samples = 0;
    }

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
    if (!state.resources.AdvancePreview(state.camera, state.sky, state.lights, ptOptions, reason))
        return false;
    preview.samples += ptOptions.samplesPerPixel;
    engine = state.resources.UsesRayQuery() ? "RayTracing (GPU, scheme3 ray-query)"
                                            : "RayTracing (GPU, scheme3 compute-bvh)";
    if (!AdvancePreviewFrame(state, options, rgba, reason))
        return false;
    if (cancelled && cancelled->load()) {
        reason = "reference-render-cancelled";
        return false;
    }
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
    const int result =
        RenderScene(scene, options, deviceType, rgba, engine, reason, cancelled, linear);
    return result != 0;
}

} // namespace mikudancestudio::rt
