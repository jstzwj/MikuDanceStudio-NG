// Scheme 2 vs scheme 3 A/B contract test.
//
// Both renderers consume the same Cornell Box (same triangles, materials,
// camera, sky and area light) through different paths:
//   * baseline: rt::RenderRtScene, the CPU integrator (originally the legacy
//     GPU worker, retired with the scheme-3 migration)
//   * scheme 3: ray::RayPTSceneResources + RayTracedPathTracePass on a
//     RenderGraph, forced to the compute-BVH traversal so the check runs on
//     devices without inline ray query.
//
// The samplers differ (stratified vs hash), so the assertions compare region
// means and colour polarity, plus a loose per-pixel MAD bound: the test is a
// parity contract, not a bit-exact golden image.
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_pt_passes.hpp"
#include "mikudancestudio/rhi.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/graphics/system_info.hpp"
#include "mikudancestudio/rt_scene.hpp"

#ifdef MIKUDANCESTUDIO_RHI_VULKAN
#include "../../../src/render/rt/rt_resident_preview.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/rhi_vulkan.hpp"
#include "rhi_test_platform.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {

struct Vertex {
    std::array<float, 3> position;
    std::array<float, 3> normal;
    std::array<float, 2> uv;
};

struct Triangle {
    std::array<Vertex, 3> vertices;
    std::uint32_t material = 0;
};

constexpr float kScale = 0.01f; // unit-scale box: the scheme-3 shadow bias is
                                // fixed at 0.0015 and self-shadows at 555 units.
constexpr float kLightScale = 15.0f;

struct SceneBuild {
    std::vector<Triangle> triangles;
    std::array<float, 3> cameraEye{};
    std::array<float, 3> cameraTarget{};
    float fovYRadians = 0.698131701f; // 40 degrees
};

void Quad(SceneBuild& scene, const std::array<float, 3>& a, const std::array<float, 3>& b,
          const std::array<float, 3>& c, const std::array<float, 3>& d,
          const std::array<float, 3>& normal, std::uint32_t material) {
    const std::array<std::array<float, 3>, 4> points{a, b, c, d};
    std::array<Vertex, 4> vertices;
    for (int i = 0; i < 4; ++i) {
        vertices[i].position = {points[i][0] * kScale, points[i][1] * kScale,
                                points[i][2] * kScale};
        vertices[i].normal = normal;
        vertices[i].uv = {static_cast<float>(i & 1), static_cast<float>((i >> 1) & 1)};
    }
    scene.triangles.push_back({{vertices[0], vertices[1], vertices[2]}, material});
    scene.triangles.push_back({{vertices[0], vertices[2], vertices[3]}, material});
}

void Box(SceneBuild& scene, const std::array<float, 3>& center, const std::array<float, 3>& half,
         float rotationY, std::uint32_t material) {
    const float c = std::cos(rotationY), s = std::sin(rotationY);
    const auto rotate = [&](float x, float z) {
        return std::array<float, 3>{center[0] + x * c - z * s, center[1] + 0.0f,
                                    center[2] + x * s + z * c};
    };
    const float hx = half[0], hz = half[2];
    const std::array<float, 3> p0 = rotate(-hx, -hz);
    const std::array<float, 3> p1 = rotate(hx, -hz);
    const std::array<float, 3> p2 = rotate(hx, hz);
    const std::array<float, 3> p3 = rotate(-hx, hz);
    const float y0 = 0.0f, y1 = half[1] * 2.0f;
    const auto at = [&](const std::array<float, 3>& p, float y) {
        return std::array<float, 3>{p[0], y, p[2]};
    };
    const std::array<float, 3> up{0.0f, 1.0f, 0.0f};
    // Top.
    Quad(scene, at(p0, y1), at(p1, y1), at(p2, y1), at(p3, y1), up, material);
    // Four sides (normals point outward; the path tracer is two-sided).
    Quad(scene, at(p0, y0), at(p1, y0), at(p1, y1), at(p0, y1), {0.0f, 0.0f, -1.0f}, material);
    Quad(scene, at(p1, y0), at(p2, y0), at(p2, y1), at(p1, y1), {1.0f, 0.0f, 0.0f}, material);
    Quad(scene, at(p2, y0), at(p3, y0), at(p3, y1), at(p2, y1), {0.0f, 0.0f, 1.0f}, material);
    Quad(scene, at(p3, y0), at(p0, y0), at(p0, y1), at(p3, y1), {-1.0f, 0.0f, 0.0f}, material);
}

SceneBuild BuildCornell() {
    SceneBuild scene;
    const float room = 555.0f;
    // Left (red), right (green), floor, ceiling, back.
    Quad(scene, {0, 0, 0}, {0, 0, room}, {0, room, room}, {0, room, 0}, {1, 0, 0}, 1);
    Quad(scene, {room, 0, 0}, {room, room, 0}, {room, room, room}, {room, 0, room}, {-1, 0, 0}, 2);
    Quad(scene, {0, 0, 0}, {room, 0, 0}, {room, 0, room}, {0, 0, room}, {0, 1, 0}, 0);
    Quad(scene, {0, room, 0}, {0, room, room}, {room, room, room}, {room, room, 0}, {0, -1, 0}, 0);
    Quad(scene, {0, 0, room}, {room, 0, room}, {room, room, room}, {0, room, room}, {0, 0, -1}, 0);
    // Ceiling light, facing down into the room.
    Quad(scene, {213, 554, 227}, {343, 554, 227}, {343, 554, 332}, {213, 554, 332}, {0, -1, 0}, 3);
    Box(scene, {185.0f, 110.0f, 215.0f}, {82.5f, 110.0f, 82.5f}, -0.31f, 0);
    Box(scene, {368.0f, 60.0f, 360.0f}, {82.5f, 60.0f, 82.5f}, 0.31f, 0);
    scene.cameraEye = {278.0f * kScale, 278.0f * kScale, -800.0f * kScale};
    scene.cameraTarget = {278.0f * kScale, 278.0f * kScale, 278.0f * kScale};
    return scene;
}

rt::RtScene MakeScheme2Scene(const SceneBuild& build, std::uint32_t width, std::uint32_t height) {
    rt::RtScene scene;
    scene.triangles.reserve(build.triangles.size());
    for (const auto& triangle : build.triangles) {
        rt::RtTriangle out;
        for (int i = 0; i < 3; ++i) {
            out.position[i] = {triangle.vertices[i].position[0], triangle.vertices[i].position[1],
                               triangle.vertices[i].position[2]};
            out.normal[i] = {triangle.vertices[i].normal[0], triangle.vertices[i].normal[1],
                             triangle.vertices[i].normal[2]};
            out.uv[i] = {triangle.vertices[i].uv[0], triangle.vertices[i].uv[1]};
        }
        out.material = triangle.material;
        scene.triangles.push_back(out);
    }
    rt::RtMaterial white;
    white.albedo = {0.73f, 0.73f, 0.73f};
    rt::RtMaterial red;
    red.albedo = {0.65f, 0.05f, 0.05f};
    rt::RtMaterial green;
    green.albedo = {0.12f, 0.45f, 0.15f};
    rt::RtMaterial light;
    light.emission = {1.0f, 1.0f, 1.0f};
    light.emissionScale = kLightScale;
    scene.materials = {white, red, green, light};

    scene.camera.eye = {build.cameraEye[0], build.cameraEye[1], build.cameraEye[2]};
    scene.camera.target = {build.cameraTarget[0], build.cameraTarget[1], build.cameraTarget[2]};
    scene.camera.up = {0.0f, 1.0f, 0.0f};
    scene.camera.fovYRadians = build.fovYRadians;
    scene.sky.intensity = 0.0f;
    scene.sky.sunIntensity = 0.0f;
    scene.useSky = false;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
    rt::RtScene::AreaLight areaLight;
    areaLight.corner = {213 * kScale, 554 * kScale, 227 * kScale};
    areaLight.edgeU = {130 * kScale, 0.0f, 0.0f};
    areaLight.edgeV = {0.0f, 0.0f, 105 * kScale};
    areaLight.emission = {kLightScale, kLightScale, kLightScale};
    areaLight.normal = {0.0f, -1.0f, 0.0f};
    scene.areaLights.push_back(areaLight);
    (void)width;
    (void)height;
    return scene;
}

void MakeScheme3Scene(const SceneBuild& build, std::vector<float>& positions,
                      std::vector<float>& normals, std::vector<float>& uvs,
                      std::vector<std::uint32_t>& indices,
                      std::vector<std::uint32_t>& triangleMaterial,
                      std::vector<ray::RayPTMaterial>& materials) {
    positions.clear();
    normals.clear();
    uvs.clear();
    indices.clear();
    triangleMaterial.clear();
    for (const auto& triangle : build.triangles) {
        const std::uint32_t base = static_cast<std::uint32_t>(positions.size() / 3);
        for (const auto& vertex : triangle.vertices) {
            positions.insert(positions.end(), vertex.position.begin(), vertex.position.end());
            normals.insert(normals.end(), vertex.normal.begin(), vertex.normal.end());
            uvs.insert(uvs.end(), vertex.uv.begin(), vertex.uv.end());
        }
        indices.push_back(base + 0);
        indices.push_back(base + 1);
        indices.push_back(base + 2);
        triangleMaterial.push_back(triangle.material);
    }
    ray::RayPTMaterial white;
    white.albedo = {0.73f, 0.73f, 0.73f};
    ray::RayPTMaterial red;
    red.albedo = {0.65f, 0.05f, 0.05f};
    ray::RayPTMaterial green;
    green.albedo = {0.12f, 0.45f, 0.15f};
    ray::RayPTMaterial light;
    light.emission = {1.0f, 1.0f, 1.0f};
    light.emissionScale = kLightScale;
    materials = {white, red, green, light};
}

struct RegionMeans {
    double left = 0.0;
    double right = 0.0;
    double center = 0.0;
    double overall = 0.0;
    double leftRedness = 0.0;
    double rightGreenness = 0.0;
};

RegionMeans Measure(const std::vector<std::uint8_t>& rgba, std::uint32_t width,
                    std::uint32_t height) {
    RegionMeans means;
    double total[3] = {0, 0, 0};
    double left[3] = {0, 0, 0}, right[3] = {0, 0, 0}, center[3] = {0, 0, 0};
    std::size_t leftCount = 0, rightCount = 0, centerCount = 0;
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t i = (std::size_t(y) * width + x) * 4;
            for (int c = 0; c < 3; ++c)
                total[c] += rgba[i + c];
            const double fx = double(x) / double(width), fy = double(y) / double(height);
            if (fy > 0.30 && fy < 0.70 && fx > 0.10 && fx < 0.22) {
                for (int c = 0; c < 3; ++c)
                    left[c] += rgba[i + c];
                ++leftCount;
            } else if (fy > 0.30 && fy < 0.70 && fx > 0.78 && fx < 0.90) {
                for (int c = 0; c < 3; ++c)
                    right[c] += rgba[i + c];
                ++rightCount;
            } else if (fy > 0.30 && fy < 0.45 && fx > 0.42 && fx < 0.58) {
                for (int c = 0; c < 3; ++c)
                    center[c] += rgba[i + c];
                ++centerCount;
            }
        }
    }
    const double pixels = double(width) * double(height);
    means.overall = (total[0] + total[1] + total[2]) / (pixels * 3.0);
    const auto meanOf = [](const double* v, std::size_t n) {
        return n ? (v[0] + v[1] + v[2]) / (double(n) * 3.0) : 0.0;
    };
    means.left = meanOf(left, leftCount);
    means.right = meanOf(right, rightCount);
    means.center = meanOf(center, centerCount);
    if (leftCount)
        means.leftRedness = (left[0] - left[1]) / double(leftCount);
    if (rightCount)
        means.rightGreenness = (right[1] - right[0]) / double(rightCount);
    return means;
}

int Fail(const char* message, const std::string& detail = {}) {
    if (detail.empty())
        std::printf("rt_scheme_ab_test FAILED: %s\n", message);
    else
        std::printf("rt_scheme_ab_test FAILED: %s (%s)\n", message, detail.c_str());
    return 1;
}

int RunResident(std::string_view mode) {
#ifdef MIKUDANCESTUDIO_RHI_VULKAN
    constexpr unsigned width = 48, height = 32;
    rhi::BackendOptions backend;
    backend.backend = rhi::Backend::Vulkan;
    ConfigureVulkanTest(backend, std::string(mode));
    auto output = rhi::CreateOffscreenBackendDevice(width, height, backend);
    if (!output) {
        // Native VkResult; the RHI does not expose the Vulkan headers to its consumers.
        constexpr auto incompatibleDriver = -9; // VK_ERROR_INCOMPATIBLE_DRIVER (no usable ICD).
        if (output.reason == "vulkan_loader_unavailable" ||
            (output.reason == "instance_creation_failed" &&
             output.nativeError == incompatibleDriver) ||
            output.reason == "physical_device_unavailable" ||
            output.reason.rfind("software_device_unavailable:", 0) == 0 ||
            output.reason.rfind("vulkan_1_3_features_unavailable:", 0) == 0) {
            std::printf("SKIP: resident preview requires an offscreen Vulkan adapter (%s)\n",
                        output.reason.c_str());
            return 77;
        }
        return Fail("resident preview could not create Vulkan device", output.reason);
    }
    auto& device = *output.device;
    const auto features = device.Features();
    if (features.softwareDevice != (backend.driver == rhi::BackendDriver::Software))
        return Fail("resident preview Vulkan driver did not match the requested driver");

    render::SceneRenderList list;
    list.camera.width = width;
    list.camera.height = height;
    // Identity orthographic camera: leave the sky visible around a red emissive triangle.
    const std::array<float, 24> vertices{
        -.8f, -.8f, 2.f, 0.f, 0.f, -1.f, 0.f, 0.f, // Bottom left.
        0.f,  .8f,  2.f, 0.f, 0.f, -1.f, .5f, 1.f, // Top.
        .8f,  -.8f, 2.f, 0.f, 0.f, -1.f, 1.f, 0.f, // Bottom right.
    };
    const std::array<std::uint16_t, 3> indices{0, 1, 2};
    auto vertex = std::make_shared<rhi::ModelReplayResource>();
    vertex->bytes = rhi::SnapshotBytes::CopySealed(vertices.data(), sizeof vertices);
    auto index = std::make_shared<rhi::ModelReplayResource>();
    index->kind = rhi::ReplayResourceKind::Indices;
    index->bytes = rhi::SnapshotBytes::CopySealed(indices.data(), sizeof indices);
    auto& draw = list.draws.emplace_back();
    draw.sceneObject = 257; // Accessory convention enables authored emissive RGB.
    draw.vertices = std::move(vertex);
    draw.indices = std::move(index);
    draw.indexCount = 3;
    draw.material.emissive = {4.f, 0.f, 0.f};

    SceneDisplayOptions display;
    display.renderPath = SceneRenderPath::RayTracingGpu;
    const char* sharcOption = std::getenv("MDS_SCHEME3_SHARC");
    const bool sharc = sharcOption && std::string_view(sharcOption) == "1";
    auto owner = std::make_shared<rt::ReferencePreview>();
    owner->allowTemporalDenoise = sharc;
    rt::ResidentScheme3Preview preview(device);
    rhi::SceneRenderer renderer(device);
    const auto initialReadbacks = rhi::QueryVulkanStats(device).readbacks;
    // The first two SHaRC frames warm the cache; the third uses its query shader.
    std::vector<rhi::RenderFrame> frames(sharc ? 3 : 2);
    unsigned previousSamples = 0;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        auto& frame = frames[i];
        std::string reason, residentFailure;
        const rt::ResidentPreviewDispatch dispatch = [&](const auto& run) {
            const bool ok = run(preview);
            if (!ok)
                residentFailure = reason; // Production may clear the error before fallback.
            return ok;
        };
        if (!render::TraceSceneFrameResident(list, display, {}, frame, reason, backend, nullptr,
                                             owner, i == 0, false, dispatch))
            return Fail("resident scene-frame trace failed", reason + " " + residentFailure);
        if (!frame.resources.empty() || frame.passes.size() != 1 || !frame.passes[0].copy)
            return Fail("resident preview did not produce a copy-only frame", residentFailure);
        const auto& pass = frame.passes[0];
        const auto& copy = *pass.copy;
        if (!copy.resident || copy.shared || copy.source.id || copy.source.version ||
            !frame.finalColor || copy.destination != frame.finalColor)
            return Fail("resident preview fell back to a CPU or shared-buffer image",
                        pass.name + " " + residentFailure);
        const bool rayQuery = features.rayQuery && !features.softwareDevice;
        const char* traversal = rayQuery ? "scheme3 ray-query" : "scheme3 compute-bvh";
        if (pass.name.find(traversal) == std::string::npos ||
            pass.name.find(", resident)") == std::string::npos)
            return Fail("unexpected resident preview traversal", pass.name);
        const char* sharcPhase = i < 2 ? ", SHaRC warmup, resident)" : ", SHaRC, resident)";
        if (sharc && pass.name.find(sharcPhase) == std::string::npos)
            return Fail("opt-in resident SHaRC preview did not reach expected warmup/query phase",
                        pass.name);
        if (copy.resident->width != width || copy.resident->height != height ||
            !copy.resident->texture || copy.resident->texture.device != device.Status().identity)
            return Fail("resident source is not a full-size texture on the renderer device");
        if (owner->samples <= previousSamples)
            return Fail("resident preview did not accumulate progressive samples");
        previousSamples = owner->samples;
        for (std::size_t j = 0; j < i; ++j) {
            const auto first = frames[j].passes[0].copy->resident->texture;
            const auto next = copy.resident->texture;
            if (first.index == next.index && first.generation == next.generation)
                return Fail("resident preview overwrote a leased source texture");
        }

        const auto beforeCopy = rhi::QueryVulkanStats(device);
        const auto beforeTextureUploads = renderer.Stats().textureUploads;
        rhi::PreparedModelFrame prepared;
        rhi::CompletionToken token;
        auto result = renderer.Prepare(i + 1, frame, prepared);
        if (result)
            result = renderer.Submit(prepared, token);
        if (!result)
            return Fail("same-device resident copy failed", result.reason);
        const auto afterCopy = rhi::QueryVulkanStats(device);
        if (afterCopy.readbacks != initialReadbacks)
            return Fail("resident tracing or copying performed a GPU readback");
        if (afterCopy.resourceUploads != beforeCopy.resourceUploads ||
            renderer.Stats().textureUploads != beforeTextureUploads)
            return Fail("SceneRenderer uploaded a resident preview image");
    }

    // Only now do diagnostics read the GPU. Keep the snapshots and their target namespaces
    // alive across advances, so equality also catches writes to an already-published frame.
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const auto& frame = frames[i];
        rhi::AttachmentReadback pixels;
        if (!renderer.ReadTarget(i + 1, frame.finalColor, pixels) ||
            pixels.description.width != width || pixels.description.height != height ||
            pixels.description.format != rhi::TextureFormat::Rgba8 ||
            pixels.bytes.size() != width * height * 4)
            return Fail("resident copy target readback has the wrong dimensions or format");
        const auto& source = frame.passes[0].copy->resident;
        std::vector<std::uint8_t> rgba(pixels.bytes.size());
        if (!device.ReadTexture(source->texture, rgba.data(), width * 4, rgba.size()) ||
            rgba != pixels.bytes)
            return Fail("resident image and renderer target are not byte-identical");
        const auto center = ((height / 2) * width + width / 2) * 4;
        const auto describePixel = [&](std::size_t offset) {
            return std::to_string(rgba[offset]) + "," + std::to_string(rgba[offset + 1]) + "," +
                   std::to_string(rgba[offset + 2]) + "," + std::to_string(rgba[offset + 3]);
        };
        if (rgba[center] <= (std::max)(rgba[center + 1], rgba[center + 2]) + 32 ||
            rgba[1] <= rgba[center + 1] + 32 || rgba[center + 3] != 255 || rgba[3] != 255)
            return Fail("resident preview did not render the opaque red triangle against sky",
                        output.adapter + ": center=" + describePixel(center) +
                            "; corner=" + describePixel(0));
    }
    if (rhi::QueryVulkanStats(device).readbacks != initialReadbacks + 2 * frames.size())
        return Fail("Vulkan readback telemetry did not count the diagnostic reads");
    std::printf("%s: %s (%u samples, no preview readback or upload)\n", output.adapter.c_str(),
                frames.back().passes[0].name.c_str(), owner->samples);
    return 0;
#else
    (void)mode;
    std::printf("SKIP: resident preview regression requires Vulkan support\n");
    return 77;
#endif
}

rhi::BackendOptions BridgeBackend() {
    rhi::BackendOptions backend;
    backend.backend = rhi::Backend::D3D12;
    return backend;
}

bool CheckSharcQueries(std::string& reason) {
    using namespace ray;
    constexpr unsigned side = 128;
    auto host =
        GraphicsHost::CreateOffscreenSoftware(side, side, GraphicsDeviceType::Vulkan, reason);
    if (!host)
        return false;
    GraphicsHost::BindScope binding(*host);
    RayPTMesh mesh;
    const auto quad = [&](float x0, float y0, float x1, float y1, float z, bool front) {
        const auto first = std::uint32_t(mesh.positions.size() / 3);
        mesh.positions.insert(mesh.positions.end(), {x0, y0, z, x1, y0, z, x1, y1, z, x0, y1, z});
        for (int i = 0; i < 4; ++i) {
            mesh.normals.insert(mesh.normals.end(), {0.0f, 0.0f, front ? 1.0f : -1.0f});
            mesh.uvs.insert(mesh.uvs.end(), {0.0f, 0.0f});
        }
        if (front)
            mesh.indices.insert(mesh.indices.end(),
                                {first, first + 1, first + 2, first, first + 2, first + 3});
        else
            mesh.indices.insert(mesh.indices.end(),
                                {first, first + 2, first + 1, first, first + 3, first + 2});
        mesh.triangleMaterial.insert(mesh.triangleMaterial.end(), {0, 0});
    };
    // Look through the opening at the back plate. Diffuse bounces then often
    // reach the front plate, yielding nearby training and query hits.
    quad(-7, -7, 7, 7, 3, false);
    quad(-7, -7, -0.55f, 7, 0, true);
    quad(0.55f, -7, 7, 7, 0, true);
    quad(-0.55f, -7, 0.55f, -0.55f, 0, true);
    quad(-0.55f, 0.55f, 0.55f, 7, 0, true);
    RayPTMaterial material;
    material.albedo = {0.94f, 0.85f, 0.7f};
    RayPTSpotLight spot;
    spot.position = {0.7f, 1.1f, 1.8f};
    spot.direction = {0, 0, -1};
    spot.color = {1.0f, 0.7f, 0.28f};
    spot.intensity = 16.0f;
    spot.innerConeCos = 0.89f;
    spot.outerConeCos = 0.5f;
    spot.castShadow = false;
    RayPTCamera camera;
    camera.eye = {0, 0, -11};
    camera.target = {0, 0, 3};
    camera.orthographicHalfHeight = 0.5f;
    RayPTSky sky;
    sky.intensity = 0.7f;
    RayPTOptions options;
    options.seed = 133;
    options.samplesPerPixel = 1;
    options.maxOpaqueBounces = 6;
    options.photonSamplesPerPixel = 0;

    for (const auto traversal : {RayPTTraversal::ComputeBvh, RayPTTraversal::RayQuery}) {
        if (traversal == RayPTTraversal::RayQuery && !host->Info().features.rayQuery)
            continue;
        RayPTSceneResources resources;
        resources.SetSpotLights({spot});
        if (!resources.Build(mesh, {material}, side, side, reason, traversal) ||
            !resources.EnablePreviewSharc(reason))
            return false;
        if (resources.UsesRayQuery() != (traversal == RayPTTraversal::RayQuery)) {
            reason = "unexpected SHaRC test traversal";
            return false;
        }
        const auto dispatch = [&](bool clear, bool train, bool render) {
            RenderGraph graph;
            if (!resources.UpdateParams(camera, sky, {}, options, reason) || !graph.Begin(reason))
                return false;
            const auto handles = ImportRayPTResources(graph, resources, false, true);
            if (clear)
                graph.AddPass<RayPTSharcPass>("clear", resources, handles, RayPTSharcStage::Clear);
            if (train) {
                graph.AddPass<RayPTSharcPass>("update", resources, handles,
                                              RayPTSharcStage::Update);
                graph.AddPass<RayPTSharcPass>("resolve", resources, handles,
                                              RayPTSharcStage::Resolve);
            }
            if (render)
                graph.AddPass<RayTracedPathTracePass>("film", resources, handles);
            CommandBuffer commands;
            RenderTextureHandle target;
            GraphicsFence fence;
            if (!graph.End(reason) || !graph.Compile(commands, target, reason) ||
                !host->SubmitCommandBuffer(commands, &fence, reason))
                return false;
            if (!fence.Wait(60000)) {
                reason = "SHaRC test fence wait failed";
                return false;
            }
            if (train)
                resources.CommitPreviewSharc();
            return true;
        };
        for (int i = 0; i < 8; ++i)
            if (!dispatch(i == 0, true, false))
                return false;
        // Compare the same query shader with the same seed and cache age.
        // Clearing the buffers is the only difference in the second render.
        std::vector<float> warm, empty;
        if (!dispatch(false, false, true) || !resources.ReadOutputLinear(warm, reason) ||
            !dispatch(true, false, true) || !resources.ReadOutputLinear(empty, reason))
            return false;
        if (warm.size() != empty.size() || warm.empty()) {
            reason = "invalid SHaRC test film size";
            return false;
        }
        bool changed = false;
        for (std::size_t i = 0; i < warm.size(); ++i) {
            if (!std::isfinite(warm[i]) || !std::isfinite(empty[i])) {
                reason = "non-finite SHaRC test film";
                return false;
            }
            changed |= std::abs(warm[i] - empty[i]) > 1e-4f;
        }
        if (!changed) {
            reason = "warmed and empty SHaRC caches produced identical film";
            return false;
        }
    }
    return true;
}

// Vulkan-only test. The active mode requires an SDK-enabled build and a
// capable software ICD; the fallback mode expects unsupported hardware.
int RunSharc(bool expectFallback) {
    rt::RtRenderOptions options;
    options.width = 128;
    options.height = 96;
    options.samples = 1;
    options.maxOpaqueBounces = 8;
    options.seed = 7;
    rt::RtScene scene = MakeScheme2Scene(BuildCornell(), options.width, options.height);
    // A nonzero sun allows the camera API to exercise lighting invalidation.
    scene.sky.sunIntensity = 0.25f;
    rhi::BackendOptions backend;
    backend.backend = rhi::Backend::Vulkan;
    backend.driver = expectFallback ? rhi::BackendDriver::Hardware : rhi::BackendDriver::Software;

    rt::RtRenderOptions requested = options;
    requested.previewSharc = true;
    rt::RtRenderOptions continuation;
    continuation.width = options.width;
    continuation.height = options.height;
    rt::Scheme3Preview baseline, cached;
    std::vector<std::uint8_t> baselineFrame, cachedFrame;
    std::string baselineEngine, cachedEngine, reason;
    const auto warmup = [&] { return cachedEngine.find(", SHaRC warmup") != std::string::npos; };
    const auto active = [&] { return cachedEngine.find(", SHaRC)") != std::string::npos; };
    for (unsigned i = 0; i < (expectFallback ? 2u : 3u); ++i) {
        const auto* newScene = i == 0 ? &scene : nullptr;
        if (!rt::AdvanceScheme3Preview(baseline, newScene, i == 0 ? options : continuation, backend,
                                       baselineFrame, baselineEngine, reason) ||
            !rt::AdvanceScheme3Preview(cached, newScene, i == 0 ? requested : continuation, backend,
                                       cachedFrame, cachedEngine, reason))
            return Fail("SHaRC Vulkan preview failed", reason);
        if (cached.samples != (i + 1) * options.samples)
            return Fail("SHaRC update paths contributed to film sample count");
        if (expectFallback) {
            if (!reason.empty() || cachedFrame != baselineFrame ||
                cachedEngine.find(", SHaRC unavailable") == std::string::npos)
                return Fail("expected SHaRC to fall back without changing Vulkan preview",
                            cachedEngine);
        } else if (i < 2) {
            if (!warmup() || cachedFrame != baselineFrame)
                return Fail("SHaRC warmup must keep the uncached camera path", cachedEngine);
        } else if (!active())
            return Fail("SHaRC Vulkan cache did not activate", cachedEngine);
    }
    if (expectFallback) {
        std::printf("rt_scheme_ab_test: SHaRC Vulkan fallback passed\n");
        return 0;
    }
    auto camera = scene.camera;
    camera.eye[0] += 0.1f;
    if (rt::AdvanceScheme3PreviewCamera(cached, camera, scene.sky.sunDirection, options, backend,
                                        cachedFrame, cachedEngine, reason) ||
        reason != "scheme3_preview_scene_required")
        return Fail("SHaRC mode change must require a new scene", reason);
    if (!rt::AdvanceScheme3PreviewCamera(cached, camera, scene.sky.sunDirection, requested, backend,
                                         cachedFrame, cachedEngine, reason) ||
        !active() || cached.samples != options.samples)
        return Fail("SHaRC camera move must reset the film but keep the cache",
                    reason + cachedEngine);

    scene.sky.sunDirection = {-0.7f, 0.4f, 0.5f};
    if (!rt::AdvanceScheme3PreviewCamera(cached, camera, scene.sky.sunDirection, requested, backend,
                                         cachedFrame, cachedEngine, reason) ||
        !warmup() || cached.samples != options.samples)
        return Fail("SHaRC sun change must invalidate the cache", reason + cachedEngine);
    if (!rt::AdvanceScheme3Preview(cached, &scene, requested, backend, cachedFrame, cachedEngine,
                                   reason, nullptr, true) ||
        !warmup() || cached.samples != options.samples)
        return Fail("SHaRC restart must invalidate the cache", reason + cachedEngine);

    std::vector<rt::Float3> baselineLinear, requestedLinear;
    if (!rt::RenderRtSceneScheme3(scene, options, backend, baselineFrame, baselineEngine, reason,
                                  nullptr, &baselineLinear) ||
        !rt::RenderRtSceneScheme3(scene, requested, backend, cachedFrame, cachedEngine, reason,
                                  nullptr, &requestedLinear) ||
        cachedFrame != baselineFrame || requestedLinear != baselineLinear ||
        cachedEngine != baselineEngine)
        return Fail("SHaRC flag changed offline output on a compatible device", reason);
    requested.transparentBackground = true;
    if (!rt::AdvanceScheme3Preview(cached, &scene, requested, backend, cachedFrame, cachedEngine,
                                   reason) ||
        cachedEngine.find("SHaRC") != std::string::npos)
        return Fail("SHaRC did not bypass transparent preview", reason + cachedEngine);
    if (!CheckSharcQueries(reason))
        return Fail("SHaRC Vulkan cache query probe failed", reason);
    std::printf(
        "rt_scheme_ab_test: SHaRC Vulkan lifecycle, cache queries, and offline isolation passed\n");
    return 0;
}

int Run() {
    // The legacy GPU worker was retired: the A/B baseline is now the CPU
    // integrator, which still runs the original transport shader.
    const std::uint32_t width = 96, height = 72, samples = 32;
    const SceneBuild build = BuildCornell();
    // Scheme 2.
    rt::RtScene scene2 = MakeScheme2Scene(build, width, height);
    rt::RtRenderOptions options2;
    options2.width = width;
    options2.height = height;
    options2.samples = samples;
    options2.maxOpaqueBounces = 8;
    options2.maxTransparentBounces = 4;
    options2.seed = 7;
    options2.exposure = 1.0f;
    options2.tonemap = true;
    std::vector<std::uint8_t> rgba2;
    std::vector<rt::Float3> linear2;
    std::string engine;
    std::string reason;
    if (!rt::RenderRtScene(scene2, options2, rgba2, reason, {}, nullptr, &linear2))
        return Fail("cpu reference render failed", reason);
    std::printf("cpu reference: engine=%s\n", "RayTracing (CPU)");
    const auto backend = BridgeBackend();

    // Scheme 3 through the RenderGraph, forced to the compute-BVH traversal.
    auto host =
        GraphicsHost::CreateOffscreen(width, height, GraphicsDeviceType::Direct3D12, reason);
    if (!host) {
        reason.clear();
        host = GraphicsHost::CreateOffscreenSoftware(width, height, GraphicsDeviceType::Direct3D12,
                                                     reason);
    }
    if (!host)
        return Fail("scheme 3 offscreen D3D12 unavailable", reason);
    const auto system = SystemInfo::Current();
    std::printf("scheme 3: device=%s rayQuery=%d\n", system.adapterName.c_str(),
                int(system.features.rayQuery));

    std::vector<float> positions, normals, uvs;
    std::vector<std::uint32_t> indices, triangleMaterial;
    std::vector<ray::RayPTMaterial> materials;
    MakeScheme3Scene(build, positions, normals, uvs, indices, triangleMaterial, materials);
    ray::RayPTMesh mesh;
    mesh.positions = std::move(positions);
    mesh.normals = std::move(normals);
    mesh.uvs = std::move(uvs);
    mesh.indices = std::move(indices);
    mesh.triangleMaterial = std::move(triangleMaterial);

    ray::RayPTSceneResources resources;
    std::fprintf(stderr, "AB: build start\n");
    if (!resources.Build(mesh, materials, width, height, reason, ray::RayPTTraversal::ComputeBvh))
        return Fail("scheme 3 Build failed", reason);
    std::fprintf(stderr, "AB: build ok\n");
    if (resources.UsesRayQuery())
        return Fail("scheme 3 forced compute traversal but reported ray query");

    ray::RayPTCamera camera;
    camera.eye = {build.cameraEye[0], build.cameraEye[1], build.cameraEye[2]};
    camera.target = {build.cameraTarget[0], build.cameraTarget[1], build.cameraTarget[2]};
    camera.up = {0.0f, 1.0f, 0.0f};
    camera.fovYRadians = build.fovYRadians;
    ray::RayPTSky sky;
    sky.intensity = 0.0f;
    sky.sunIntensity = 0.0f;
    ray::RayPTAreaLight areaLight;
    areaLight.corner = {213 * kScale, 554 * kScale, 227 * kScale};
    areaLight.edgeU = {130 * kScale, 0.0f, 0.0f};
    areaLight.edgeV = {0.0f, 0.0f, 105 * kScale};
    areaLight.emission = {kLightScale, kLightScale, kLightScale};
    areaLight.normal = {0.0f, -1.0f, 0.0f};
    ray::RayPTOptions options3;
    options3.samplesPerPixel = samples;
    options3.maxOpaqueBounces = 8;
    options3.maxTransparentBounces = 4;
    options3.seed = 7;
    options3.exposure = 1.0f;
    if (!resources.UpdateParams(camera, sky, {areaLight}, options3, reason))
        return Fail("scheme 3 UpdateParams failed", reason);

    const auto renderScheme3 = [&](ray::RayPTSceneResources& target, float exposure,
                                   std::vector<std::uint8_t>& out, bool advance = false) {
        options3.exposure = exposure;
        if (advance) {
            if (!target.AdvancePreview(camera, sky, {areaLight}, options3, reason))
                return false;
        } else if (!target.UpdateParams(camera, sky, {areaLight}, options3, reason)) {
            return false;
        }
        for (int attempt = 0; attempt < 4; ++attempt) {
            auto dummyTarget = Graphics::CreateRenderTexture(
                RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                                  TextureAccess::ColorAttachment | TextureAccess::Sampled |
                                      TextureAccess::CopySource},
                reason);
            if (!dummyTarget)
                return false;
            RenderGraph graph;
            bool ok = graph.Begin(reason);
            if (ok) {
                const auto handles = ray::ImportRayPTResources(graph, target);
                graph.AddPass<ray::RayTracedPathTracePass>("ABPathTrace", target, handles);
                const auto finalHandle = graph.ImportTexture(dummyTarget);
                auto present = graph.AddPass("ABPresentStub");
                present.UseColorBuffer(finalHandle, 0, LoadOp::Clear, StoreOp::Store,
                                       Color{0, 0, 0, 1});
                graph.SetFinalOutput(finalHandle);
                ok = graph.End(reason);
                if (ok) {
                    CommandBuffer commands;
                    RenderTextureHandle resolved;
                    ok = graph.Compile(commands, resolved, reason);
                    if (ok) {
                        GraphicsFence fence;
                        ok = host->SubmitCommandBuffer(commands, &fence, reason) &&
                             fence.Wait(600000) && target.ReadOutputRgba(out, reason);
                    }
                }
            }
            Graphics::Destroy(dummyTarget);
            if (!ok)
                return false;
            if (Measure(out, width, height).overall > 0.2)
                return true;
            std::printf("scheme 3: empty traversals, retrying\n");
        }
        return false;
    };

    // Scheme 2 and scheme 3 normalise area-light sampling differently, so match
    // exposure before the pixel comparison: this A/B pins structure and colour
    // balance, not the historic exposure convention of the rhi worker. The
    // display transform is non-linear, so iterate on the byte means.
    const RegionMeans scheme2First = Measure(rgba2, width, height);
    std::vector<std::uint8_t> rgba3;
    float exposure3 = 1.0f;
    if (!renderScheme3(resources, exposure3, rgba3))
        return Fail("scheme 3 render failed", reason);
    for (int iteration = 0; iteration < 4; ++iteration) {
        const double current = Measure(rgba3, width, height).overall;
        if (current <= 1.0)
            break;
        const double ratio = scheme2First.overall / current;
        if (std::fabs(ratio - 1.0) < 0.03)
            break;
        exposure3 = std::clamp(float(exposure3 * ratio), 0.05f, 40.0f);
        if (!renderScheme3(resources, exposure3, rgba3))
            return Fail("scheme 3 render failed (matched exposure)", reason);
    }
    std::printf("scheme 3 matched exposure=%.3f\n", exposure3);

    const RegionMeans a = Measure(rgba2, width, height);
    const RegionMeans b = Measure(rgba3, width, height);
    std::printf("cpu reference: overall=%.1f left=%.1f right=%.1f center=%.1f redness=%.1f "
                "greenness=%.1f\n",
                a.overall, a.left, a.right, a.center, a.leftRedness, a.rightGreenness);
    std::printf("scheme 3: overall=%.1f left=%.1f right=%.1f center=%.1f redness=%.1f "
                "greenness=%.1f\n",
                b.overall, b.left, b.right, b.center, b.leftRedness, b.rightGreenness);

    const auto close = [](double x, double y, double tolerance) {
        const double scale = std::max(2.0, std::max(std::fabs(x), std::fabs(y)));
        return std::fabs(x - y) <= tolerance * scale;
    };
    if (!(b.overall > 2.0))
        return Fail("scheme 3 produced a black frame");
    if (!(b.leftRedness > 5.0 && b.rightGreenness > 5.0))
        return Fail("scheme 3 lost the Cornell wall polarity");
    if (!(a.leftRedness > 5.0 && a.rightGreenness > 5.0))
        return Fail("scheme 2 lost the Cornell wall polarity");
    const auto ratio = [](double part, double whole) { return whole > 1e-6 ? part / whole : 0.0; };
    if (!close(ratio(a.left, a.overall), ratio(b.left, b.overall), 0.30) ||
        !close(ratio(a.right, a.overall), ratio(b.right, b.overall), 0.30) ||
        !close(ratio(a.center, a.overall), ratio(b.center, b.overall), 0.30))
        return Fail("normalised region ratios differ beyond 30%");
    if (!close(a.overall, b.overall, 0.30))
        return Fail("exposure matching did not converge");

    double mad = 0.0;
    for (std::size_t i = 0; i + 3 < rgba2.size(); i += 4)
        for (int c = 0; c < 3; ++c)
            mad += std::fabs(double(rgba2[i + c]) - double(rgba3[i + c]));
    mad /= double(rgba2.size() / 4) * 3.0;
    std::printf("cpu-vs-scheme3 MAD=%.1f/255\n", mad);
    if (mad > 45.0)
        return Fail("per-pixel MAD above 45/255");

    if (system.features.rayQuery) {
        ray::RayPTSceneResources queryResources;
        if (queryResources.Build(mesh, materials, width, height, reason,
                                 ray::RayPTTraversal::RayQuery) &&
            queryResources.UsesRayQuery()) {
            std::vector<std::uint8_t> queryImage;
            if (renderScheme3(queryResources, exposure3, queryImage) &&
                Measure(queryImage, width, height).overall > 1.0) {
                double queryMad = 0.0;
                for (std::size_t i = 0; i + 3 < rgba3.size(); i += 4)
                    for (int c = 0; c < 3; ++c)
                        queryMad += std::fabs(double(rgba3[i + c]) - double(queryImage[i + c]));
                queryMad /= double(rgba3.size() / 4) * 3.0;
                std::printf("scheme3 query-vs-BVH MAD=%.1f/255\n", queryMad);
                if (queryMad > 20.0)
                    return Fail("scheme 3 query and BVH traversals disagree");
            } else {
                std::printf("scheme3 query-vs-BVH skipped: query frame unavailable\n");
            }
        }
    } else {
        std::printf("scheme3 query-vs-BVH skipped: device lacks inline ray query\n");
    }

    // HDR film parity: both renderers expose unexposed linear radiance. Linear
    // pixels carry the full Monte-Carlo variance, so compare region means (the
    // tonemapped image already covers per-pixel structure).
    std::vector<float> linear3;
    if (!resources.ReadOutputLinear(linear3, reason))
        return Fail("scheme 3 linear film readback failed", reason);
    if (linear2.size() * 3 != linear3.size())
        return Fail("linear film size mismatch");
    const auto linearMeans = [&](const auto& values) {
        double overall = 0.0, left = 0.0, right = 0.0, center = 0.0;
        std::size_t leftCount = 0, rightCount = 0, centerCount = 0;
        for (std::uint32_t y = 0; y < height; ++y)
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::size_t index = std::size_t(y) * width + x;
                double value;
                if constexpr (std::is_same_v<std::decay_t<decltype(values[index])>, float>) {
                    value = values[index];
                } else {
                    value = (values[index][0] + values[index][1] + values[index][2]) / 3.0;
                }
                overall += value;
                const double fx = double(x) / double(width), fy = double(y) / double(height);
                if (fy > 0.30 && fy < 0.70 && fx > 0.10 && fx < 0.22) {
                    left += value;
                    ++leftCount;
                } else if (fy > 0.30 && fy < 0.70 && fx > 0.78 && fx < 0.90) {
                    right += value;
                    ++rightCount;
                } else if (fy > 0.30 && fy < 0.45 && fx > 0.42 && fx < 0.58) {
                    center += value;
                    ++centerCount;
                }
            }
        const double pixels = double(width) * double(height);
        struct Means {
            double overall, left, right, center;
        } means{};
        means.overall = overall / pixels;
        means.left = leftCount ? left / double(leftCount) : 0.0;
        means.right = rightCount ? right / double(rightCount) : 0.0;
        means.center = centerCount ? center / double(centerCount) : 0.0;
        return means;
    };
    const auto film2 = linearMeans(linear2);
    const auto film3 = linearMeans(linear3);
    std::printf("linear film: scheme2 mean=%.4f (L=%.4f R=%.4f C=%.4f) scheme3 mean=%.4f "
                "(L=%.4f R=%.4f C=%.4f) ratio=%.2f\n",
                film2.overall, film2.left, film2.right, film2.center, film3.overall, film3.left,
                film3.right, film3.center,
                film3.overall > 1e-6 ? film2.overall / film3.overall : 0.0);
    if (!(film2.overall > 1e-4 && film3.overall > 1e-4))
        return Fail("linear film is empty");
    const double linearRatio = film2.overall / film3.overall;
    if (linearRatio < 0.25 || linearRatio > 6.0)
        return Fail("linear film exposure ratio out of range");
    // Downsample to a coarse grid and compare structure by correlation: the
    // legacy estimator and this one disagree on absolute near-light radiance,
    // but the geometry/materials must line up.
    constexpr int kGridX = 16, kGridY = 12;
    std::array<double, kGridX * kGridY> grid2{}, grid3{};
    std::array<int, kGridX * kGridY> counts{};
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x) {
            const int cell = std::min(kGridY - 1, int(y) * kGridY / int(height)) * kGridX +
                             std::min(kGridX - 1, int(x) * kGridX / int(width));
            const std::size_t index = std::size_t(y) * width + x;
            grid2[cell] += (linear2[index][0] + linear2[index][1] + linear2[index][2]) / 3.0;
            grid3[cell] +=
                (linear3[index * 3] + linear3[index * 3 + 1] + linear3[index * 3 + 2]) / 3.0;
            ++counts[cell];
        }
    double sum2 = 0.0, sum3 = 0.0;
    for (int cell = 0; cell < kGridX * kGridY; ++cell) {
        grid2[cell] /= std::max(counts[cell], 1);
        grid3[cell] /= std::max(counts[cell], 1);
        sum2 += grid2[cell];
        sum3 += grid3[cell];
    }
    const double mean2 = sum2 / (kGridX * kGridY), mean3 = sum3 / (kGridX * kGridY);
    double covariance = 0.0, variance2 = 0.0, variance3 = 0.0;
    for (int cell = 0; cell < kGridX * kGridY; ++cell) {
        covariance += (grid2[cell] - mean2) * (grid3[cell] - mean3);
        variance2 += (grid2[cell] - mean2) * (grid2[cell] - mean2);
        variance3 += (grid3[cell] - mean3) * (grid3[cell] - mean3);
    }
    const double correlation = covariance / std::sqrt(std::max(variance2 * variance3, 1e-12));
    std::printf("linear film correlation=%.3f\n", correlation);
    if (correlation < 0.80)
        return Fail("linear film structure correlation below 0.80");

    // Progressive preview: repeated advances must accumulate samples and
    // reduce per-pixel noise on a flat wall.
    const auto wallRoughness = [&](const std::vector<std::uint8_t>& image) {
        double total = 0.0;
        std::size_t count = 0;
        const std::uint32_t y0 = height * 35 / 100, y1 = height * 60 / 100;
        const std::uint32_t x0 = width * 10 / 100, x1 = width * 22 / 100;
        for (std::uint32_t y = y0; y < y1; ++y)
            for (std::uint32_t x = x0; x + 1 < x1; ++x) {
                const std::size_t i = (std::size_t(y) * width + x) * 4;
                total += std::fabs(double(image[i]) - double(image[i + 4]));
                ++count;
            }
        return count ? total / double(count) : 0.0;
    };
    options3.samplesPerPixel = 8;
    resources.ResetPreview();
    std::vector<std::uint8_t> previewImage;
    if (!renderScheme3(resources, exposure3, previewImage, true))
        return Fail("preview advance failed", reason);
    const double roughness1 = wallRoughness(previewImage);
    for (int i = 1; i < 4; ++i)
        if (!renderScheme3(resources, exposure3, previewImage, true))
            return Fail("preview advance failed", reason);
    if (resources.AccumulatedSamples() != 32)
        return Fail("preview sample counter mismatch");
    const double roughness4 = wallRoughness(previewImage);
    std::printf("preview: samples=%u roughness 8spp=%.2f 32spp=%.2f\n",
                resources.AccumulatedSamples(), roughness1, roughness4);
    if (!(roughness4 < roughness1 * 0.9))
        return Fail("progressive preview did not reduce noise");

    // Production bridge: RenderRtSceneScheme3 tessellates area lights into
    // emissive geometry like the CPU integrator, so at the same exposure it
    // must agree directly with the CPU reference.
    std::vector<std::uint8_t> bridgeImage;
    std::vector<rt::Float3> bridgeLinear;
    std::string bridgeEngine;
    rt::RtRenderOptions bridgeOptions = options2;
    if (!rt::RenderRtSceneScheme3(scene2, bridgeOptions, backend, bridgeImage, bridgeEngine, reason,
                                  nullptr, &bridgeLinear))
        return Fail("scheme 3 RtScene bridge failed", reason);
    if (bridgeImage.size() != rgba2.size() || bridgeLinear.size() != linear2.size())
        return Fail("scheme 3 bridge output size mismatch");
    double bridgeMad = 0.0;
    for (std::size_t i = 0; i + 3 < bridgeImage.size(); i += 4)
        for (int c = 0; c < 3; ++c)
            bridgeMad += std::fabs(double(rgba2[i + c]) - double(bridgeImage[i + c]));
    bridgeMad /= double(bridgeImage.size() / 4) * 3.0;
    std::printf("bridge: engine=%s MAD-vs-cpu=%.1f/255\n", bridgeEngine.c_str(), bridgeMad);
    if (bridgeMad > 25.0)
        return Fail("scheme 3 bridge output diverges from the CPU reference");

    // Baked texture path: textured RtScenes render through the bridge by
    // sampling the albedo texture per triangle (no texture-array binding).
    rt::RtScene textured = scene2;
    rt::RtTexture swatch;
    swatch.width = 2;
    swatch.height = 2;
    swatch.rgba = {255, 0, 0, 255, 0, 0, 255, 255, 0, 255, 0, 255, 255, 255, 0, 255};
    textured.textures.push_back(swatch);
    for (auto& material : textured.materials)
        material.texture = 0;
    std::vector<std::uint8_t> texturedImage;
    std::string texturedEngine;
    rt::RtRenderOptions texturedOptions = options2;
    texturedOptions.exposure = exposure3;
    if (!rt::RenderRtSceneScheme3(textured, texturedOptions, backend, texturedImage, texturedEngine,
                                  reason, nullptr))
        return Fail("scheme 3 textured bridge failed", reason);
    if (texturedImage.size() != bridgeImage.size())
        return Fail("textured bridge output size mismatch");
    double texturedMad = 0.0;
    double texturedMean = 0.0;
    for (std::size_t i = 0; i + 3 < texturedImage.size(); i += 4) {
        for (int c = 0; c < 3; ++c) {
            texturedMad += std::fabs(double(texturedImage[i + c]) - double(bridgeImage[i + c]));
            texturedMean += texturedImage[i + c];
        }
    }
    texturedMad /= double(texturedImage.size() / 4) * 3.0;
    texturedMean /= double(texturedImage.size() / 4) * 3.0;
    std::printf("textured bridge: engine=%s mean=%.1f MAD-vs-flat=%.1f/255\n",
                texturedEngine.c_str(), texturedMean, texturedMad);
    if (texturedMean < 1.0 || texturedMad < 5.0)
        return Fail("baked texture path did not affect the image");

    // Environment map: escaped rays must pick up the equirect radiance.
    rt::RtScene envScene = scene2;
    envScene.useSky = true;
    envScene.sky.intensity = 1.0f;
    rt::RtEnvMap environment;
    environment.width = 4;
    environment.height = 2;
    environment.rgb.assign(4 * 2 * 3, 0.0f);
    for (std::size_t i = 0; i < environment.rgb.size(); ++i)
        environment.rgb[i] = 6.0f;
    envScene.environments.push_back(environment);
    envScene.sky.environmentTexture = 0;
    std::vector<std::uint8_t> envImage;
    std::string envEngine;
    rt::RtRenderOptions envOptions = options2;
    envOptions.exposure = exposure3;
    if (!rt::RenderRtSceneScheme3(envScene, envOptions, backend, envImage, envEngine, reason,
                                  nullptr))
        return Fail("scheme 3 environment bridge failed", reason);
    double envMad = 0.0;
    for (std::size_t i = 0; i + 3 < envImage.size(); i += 4)
        for (int c = 0; c < 3; ++c)
            envMad += std::fabs(double(envImage[i + c]) - double(bridgeImage[i + c]));
    envMad /= double(envImage.size() / 4) * 3.0;
    std::printf("environment bridge: engine=%s MAD-vs-no-env=%.1f/255\n", envEngine.c_str(),
                envMad);
    if (envMad < 1.0)
        return Fail("environment map had no effect on escaped rays");

    // Stateful preview: accumulate four advances, then rebuild on a camera move.
    if (!rt::CanRenderWithScheme3(scene2, nullptr))
        return Fail("scheme 3 rejected the plain Cornell scene");
    rt::Scheme3Preview preview;
    std::vector<std::uint8_t> previewFrame;
    std::string previewEngine;
    rt::RtRenderOptions previewOptions = options2;
    previewOptions.samples = 8;
    previewOptions.exposure = exposure3;
    // The viewport continuation carries dimensions, not the scene's options.
    rt::RtRenderOptions continuation;
    continuation.width = previewOptions.width;
    continuation.height = previewOptions.height;
    rt::RtRenderOptions sharcRequested = previewOptions;
    sharcRequested.previewSharc = true;
    rt::Scheme3Preview sharcFallback;
    std::vector<std::uint8_t> fallbackFrame;
    std::string fallbackEngine;
    for (int advance = 0; advance < 4; ++advance) {
        const bool first = advance == 0;
        if (!rt::AdvanceScheme3Preview(preview, first ? &scene2 : nullptr,
                                       first ? previewOptions : continuation, backend, previewFrame,
                                       previewEngine, reason, nullptr, first))
            return Fail("scheme 3 preview advance failed", reason);
        if (preview.samples != unsigned(advance + 1) * previewOptions.samples)
            return Fail("scheme 3 preview changed its sample batch during refinement");
        if (previewEngine.find("SHaRC") != std::string::npos)
            return Fail("scheme 3 preview must default to SHaRC off", previewEngine);
        if (advance < 2) {
            if (!rt::AdvanceScheme3Preview(sharcFallback, first ? &scene2 : nullptr,
                                           first ? sharcRequested : continuation, backend,
                                           fallbackFrame, fallbackEngine, reason))
                return Fail("SHaRC request broke preview on D3D12", reason);
            if (!reason.empty() || sharcFallback.samples != preview.samples ||
                fallbackFrame != previewFrame ||
                fallbackEngine.find(", SHaRC unavailable") == std::string::npos)
                return Fail("SHaRC fallback did not retain baseline preview", fallbackEngine);
        }
    }
    const double previewMean = Measure(previewFrame, width, height).overall;
    std::printf("preview bridge: engine=%s mean=%.1f\n", previewEngine.c_str(), previewMean);
    if (previewMean < 1.0)
        return Fail("scheme 3 preview produced a black frame");

    rt::RtScene moved = scene2;
    moved.camera.eye[0] += 0.1f;
    if (!rt::AdvanceScheme3Preview(preview, &moved, previewOptions, backend, previewFrame,
                                   previewEngine, reason, nullptr, false))
        return Fail("scheme 3 preview camera rebuild failed", reason);
    if (Measure(previewFrame, width, height).overall < 1.0)
        return Fail("scheme 3 preview camera rebuild produced a black frame");

    // Spot lights: one overhead cone must brighten the floor.
    rt::RtScene spotScene = scene2;
    rt::RtScene::SpotLight spot;
    spot.position = {278.0f * kScale, 545.0f * kScale, 278.0f * kScale};
    spot.direction = {0.0f, -1.0f, 0.0f};
    spot.intensity = {20.0f, 20.0f, 20.0f};
    spot.innerConeCos = 0.92f;
    spot.outerConeCos = 0.70f;
    spotScene.spotLights.push_back(spot);
    std::vector<std::uint8_t> spotImage;
    std::string spotEngine;
    rt::RtRenderOptions spotOptions = options2;
    spotOptions.exposure = exposure3;
    if (!rt::RenderRtSceneScheme3(spotScene, spotOptions, backend, spotImage, spotEngine, reason,
                                  nullptr))
        return Fail("scheme 3 spot light bridge failed", reason);
    double spotMad = 0.0;
    for (std::size_t i = 0; i + 3 < spotImage.size(); i += 4)
        for (int c = 0; c < 3; ++c)
            spotMad += std::fabs(double(spotImage[i + c]) - double(bridgeImage[i + c]));
    spotMad /= double(spotImage.size() / 4) * 3.0;
    std::printf("spot bridge: engine=%s MAD-vs-no-spot=%.1f/255\n", spotEngine.c_str(), spotMad);
    if (spotMad < 2.0)
        return Fail("spot light had no effect");

    // Fractional opacity: a half-covered wall must let light through.
    rt::RtScene ghostScene = scene2;
    ghostScene.materials[0].opacity = 0.5f;
    std::vector<std::uint8_t> ghostImage;
    std::string ghostEngine;
    rt::RtRenderOptions ghostOptions = options2;
    ghostOptions.exposure = exposure3;
    if (!rt::RenderRtSceneScheme3(ghostScene, ghostOptions, backend, ghostImage, ghostEngine,
                                  reason, nullptr))
        return Fail("scheme 3 opacity bridge failed", reason);
    double ghostMad = 0.0;
    for (std::size_t i = 0; i + 3 < ghostImage.size(); i += 4)
        for (int c = 0; c < 3; ++c)
            ghostMad += std::fabs(double(ghostImage[i + c]) - double(bridgeImage[i + c]));
    ghostMad /= double(ghostImage.size() / 4) * 3.0;
    std::printf("opacity bridge: engine=%s MAD-vs-opaque=%.1f/255\n", ghostEngine.c_str(),
                ghostMad);
    if (ghostMad < 1.0)
        return Fail("fractional opacity had no effect");

    // Emitter-catalogue parity: use the emissive quad only (no analytic light).
    rt::RtScene tessellated = scene2;
    tessellated.areaLights.clear();
    std::vector<std::uint8_t> tessLegacy;
    std::string tessEngine;
    rt::RtRenderOptions tessOptions = options2;
    tessOptions.exposure = exposure3;
    if (!rt::RenderRtScene(tessellated, tessOptions, tessLegacy, reason))
        return Fail("cpu tessellated render failed", reason);
    std::vector<std::uint8_t> tessBridged;
    std::string tessEngine3;
    std::vector<rt::Float3> tessLinear;
    if (!rt::RenderRtSceneScheme3(tessellated, tessOptions, backend, tessBridged, tessEngine3,
                                  reason, nullptr, &tessLinear))
        return Fail("scheme 3 tessellated render failed", reason);
    const RegionMeans tessA = Measure(tessLegacy, width, height);
    const RegionMeans tessB = Measure(tessBridged, width, height);
    std::vector<std::uint8_t> tessCpu;
    rt::RtRenderOptions cpuOptions = options2;
    cpuOptions.width = 128;
    cpuOptions.height = 96;
    cpuOptions.samples = 16;
    cpuOptions.exposure = exposure3;
    if (!rt::RenderRtScene(tessellated, cpuOptions, tessCpu, reason))
        return Fail("CPU reference render failed", reason);
    const RegionMeans tessCpuMeans = Measure(tessCpu, cpuOptions.width, cpuOptions.height);
    std::printf("tessellated CPU: mean=%.1f center=%.1f\n", tessCpuMeans.overall,
                tessCpuMeans.center);
    const double tessRatio = tessB.overall > 1e-6 ? tessA.overall / tessB.overall : 0.0;
    std::printf("tessellated: scheme2 mean=%.1f center=%.1f scheme3 mean=%.1f center=%.1f "
                "ratio=%.2f\n",
                tessA.overall, tessA.center, tessB.overall, tessB.center, tessRatio);
    if (!(tessB.overall > 2.0))
        return Fail("catalogue NEE produced a black frame");
    if (tessRatio < 0.75 || tessRatio > 1.35)
        return Fail("catalogue NEE diverges from the legacy emitter sampler");

    // CPU oracle: scheme 3 must stay comparable to the shared transport shader
    // even after the legacy GPU worker is retired.
    {
        rt::RtScene oracleScene = scene2;
        rt::RtRenderOptions oracleOptions;
        oracleOptions.width = 160;
        oracleOptions.height = 120;
        oracleOptions.samples = 16;
        oracleOptions.exposure = exposure3;
        std::vector<std::uint8_t> oracleFrame;
        if (!rt::RenderRtScene(oracleScene, oracleOptions, oracleFrame, reason))
            return Fail("CPU oracle render failed", reason);
        std::vector<std::uint8_t> bridgeFrame;
        std::string bridgeEngine;
        if (!rt::RenderRtSceneScheme3(oracleScene, oracleOptions, backend, bridgeFrame,
                                      bridgeEngine, reason))
            return Fail("scheme 3 oracle comparison render failed", reason);
        const RegionMeans oracle = Measure(oracleFrame, oracleOptions.width, oracleOptions.height);
        const RegionMeans gpuMeans =
            Measure(bridgeFrame, oracleOptions.width, oracleOptions.height);
        const double ratio = gpuMeans.overall > 1e-6 ? oracle.overall / gpuMeans.overall : 0.0;
        // The legacy transport adds secondary emitter hits on top of its light
        // sampling without MIS, so its absolute level runs 1.3-1.6x higher than
        // the scheme-3 next-event estimator. Compare exposure-invariant region
        // shares instead of demanding absolute parity.
        const double cpuCenterShare = oracle.overall > 1e-6 ? oracle.center / oracle.overall : 0.0;
        const double gpuCenterShare =
            gpuMeans.overall > 1e-6 ? gpuMeans.center / gpuMeans.overall : 0.0;
        const double cpuLeftShare = oracle.overall > 1e-6 ? oracle.left / oracle.overall : 0.0;
        const double gpuLeftShare =
            gpuMeans.overall > 1e-6 ? gpuMeans.left / gpuMeans.overall : 0.0;
        const auto relative = [](double a, double b) {
            const double base = (std::max)(1e-6, (std::max)(a, b));
            return std::abs(a - b) / base;
        };
        const double centerDelta = relative(cpuCenterShare, gpuCenterShare);
        const double leftDelta = relative(cpuLeftShare, gpuLeftShare);
        std::printf("cpu oracle: cpu mean=%.1f center=%.1f scheme3 mean=%.1f center=%.1f "
                    "ratio=%.2f centerShare=%.2f/%.2f leftShare=%.2f/%.2f\n",
                    oracle.overall, oracle.center, gpuMeans.overall, gpuMeans.center, ratio,
                    cpuCenterShare, gpuCenterShare, cpuLeftShare, gpuLeftShare);
        if (centerDelta > 0.35 || leftDelta > 0.45)
            return Fail("scheme 3 structure diverges from the CPU oracle");
    }

    // Glass regression: a dielectric slab between the emitter and the wall.
    // The legacy worker weights glass interfaces by the Fresnel factor without
    // renormalising, which scheme 3 now matches; the check pins near-parity and
    // catches any drift in the dielectric transport.
    {
        rt::RtScene glassScene;
        const auto quad = [&glassScene](const rt::Float3* corners, std::uint32_t material) {
            for (int tri = 0; tri < 2; ++tri) {
                rt::RtTriangle triangle;
                const int order[3] = {0, 1 + tri, 2 + tri};
                for (int k = 0; k < 3; ++k) {
                    triangle.position[k] = corners[order[k]];
                    triangle.uv[k] = {float(k & 1), float((k >> 1) & 1)};
                }
                triangle.material = material;
                glassScene.triangles.push_back(triangle);
            }
        };
        rt::RtMaterial wall;
        wall.albedo = {0.73f, 0.73f, 0.73f};
        wall.roughness = 1.0f;
        rt::RtMaterial panel;
        panel.emission = {3.95f, 2.75f, 1.01f};
        panel.emissionScale = 1.0f;
        rt::RtMaterial glass;
        glass.albedo = {1.0f, 1.0f, 1.0f};
        glass.transmission = 1.0f;
        glass.ior = 1.5f;
        glass.smoothness = 1.0f;
        glass.roughness = 0.0f;
        glassScene.materials = {wall, panel, glass};
        const rt::Float3 wallQuad[4] = {
            {-4.0f, 0.0f, 4.0f}, {4.0f, 0.0f, 4.0f}, {4.0f, 4.0f, 4.0f}, {-4.0f, 4.0f, 4.0f}};
        const rt::Float3 panelQuad[4] = {
            {-0.9f, 7.85f, -0.9f}, {0.9f, 7.85f, -0.9f}, {0.9f, 7.85f, 0.9f}, {-0.9f, 7.85f, 0.9f}};
        quad(wallQuad, 0);
        quad(panelQuad, 1);
        const float lo = -2.5f, hi = 2.5f, y0 = 3.95f, y1 = 4.05f;
        const rt::Float3 top[4] = {{lo, y1, lo}, {lo, y1, hi}, {hi, y1, hi}, {hi, y1, lo}};
        const rt::Float3 bottom[4] = {{lo, y0, lo}, {hi, y0, lo}, {hi, y0, hi}, {lo, y0, hi}};
        const rt::Float3 sideA[4] = {{lo, y0, lo}, {lo, y1, lo}, {hi, y1, lo}, {hi, y0, lo}};
        const rt::Float3 sideB[4] = {{hi, y0, lo}, {hi, y1, lo}, {hi, y1, hi}, {hi, y0, hi}};
        const rt::Float3 sideC[4] = {{hi, y0, hi}, {hi, y1, hi}, {lo, y1, hi}, {lo, y0, hi}};
        const rt::Float3 sideD[4] = {{lo, y0, hi}, {lo, y1, hi}, {lo, y1, lo}, {lo, y0, lo}};
        quad(top, 2);
        quad(bottom, 2);
        quad(sideA, 2);
        quad(sideB, 2);
        quad(sideC, 2);
        quad(sideD, 2);
        glassScene.camera.eye = {0.0f, 2.0f, -4.0f};
        glassScene.camera.target = {0.0f, 2.0f, 4.0f};
        glassScene.camera.up = {0.0f, 1.0f, 0.0f};
        glassScene.camera.fovYRadians = 1.0f;
        glassScene.useSky = false;
        glassScene.sky.intensity = 0.0f;

        rt::RtRenderOptions glassOptions;
        glassOptions.width = 96;
        glassOptions.height = 64;
        glassOptions.samples = 16;
        glassOptions.exposure = 1.0f;
        glassOptions.maxOpaqueBounces = 1;
        std::vector<std::uint8_t> glassLegacy, glassBridge;
        std::string glassEngineA, glassEngineB;
        if (!rt::RenderRtScene(glassScene, glassOptions, glassLegacy, reason))
            return Fail("cpu glass render failed", reason);
        if (!rt::RenderRtSceneScheme3(glassScene, glassOptions, backend, glassBridge, glassEngineB,
                                      reason))
            return Fail("scheme 3 glass render failed", reason);
        const RegionMeans glassA = Measure(glassLegacy, glassOptions.width, glassOptions.height);
        const RegionMeans glassB = Measure(glassBridge, glassOptions.width, glassOptions.height);
        const double glassRatio = glassB.overall > 1e-6 ? glassA.overall / glassB.overall : 0.0;
        std::printf("glass slab: cpu mean=%.1f center=%.1f scheme3 mean=%.1f center=%.1f "
                    "ratio=%.2f\n",
                    glassA.overall, glassA.center, glassB.overall, glassB.center, glassRatio);
        if (!(glassB.overall > 2.0))
            return Fail("scheme 3 glass produced a black frame");
        // The display transform now matches the legacy film (ACES fit in linear
        // sRGB plus the exact sRGB encode), which moved both sides; the window
        // covers the documented glass-energy difference.
        if (glassRatio < 0.70 || glassRatio > 1.40)
            return Fail("glass transport drifted outside the pinned range");
    }

    // Background colour: when the sky is disabled both renderers must return the
    // flat background instead of black.
    {
        rt::RtScene backgroundScene = scene2;
        backgroundScene.useSky = false;
        backgroundScene.sky.intensity = 0.0f;
        backgroundScene.backgroundColor = {0.20f, 0.35f, 0.60f};
        rt::RtRenderOptions backgroundOptions = options2;
        backgroundOptions.samples = 4;
        backgroundOptions.exposure = 1.0f;
        std::vector<std::uint8_t> backgroundLegacy, backgroundBridge;
        std::string backgroundEngineA, backgroundEngineB;
        if (!rt::RenderRtScene(backgroundScene, backgroundOptions, backgroundLegacy, reason))
            return Fail("cpu background render failed", reason);
        if (!rt::RenderRtSceneScheme3(backgroundScene, backgroundOptions, backend, backgroundBridge,
                                      backgroundEngineB, reason))
            return Fail("scheme 3 background render failed", reason);
        const RegionMeans backgroundA =
            Measure(backgroundLegacy, backgroundOptions.width, backgroundOptions.height);
        const RegionMeans backgroundB =
            Measure(backgroundBridge, backgroundOptions.width, backgroundOptions.height);
        const auto corner = [](const std::vector<std::uint8_t>& frame, std::uint32_t width) {
            std::array<double, 3> rgb{0.0, 0.0, 0.0};
            for (int c = 0; c < 3; ++c)
                rgb[c] = frame[c];
            (void)width;
            return rgb;
        };
        const auto cornerA = corner(backgroundLegacy, backgroundOptions.width);
        const auto cornerB = corner(backgroundBridge, backgroundOptions.width);
        std::printf("background: scheme2 mean=%.1f corner=(%.0f,%.0f,%.0f) scheme3 mean=%.1f "
                    "corner=(%.0f,%.0f,%.0f)\n",
                    backgroundA.overall, cornerA[0], cornerA[1], cornerA[2], backgroundB.overall,
                    cornerB[0], cornerB[1], cornerB[2]);
        if (!(backgroundB.overall > 5.0))
            return Fail("scheme 3 rendered a black background colour");
        // Compare the sky pixels (top-left corner) rather than the frame mean:
        // the lit geometry behind them still differs as documented elsewhere.
        for (int c = 0; c < 3; ++c)
            if (std::abs(cornerA[c] - cornerB[c]) > 12.0)
                return Fail("background colour diverges from the legacy worker");
    }

    // Transparent background: escaped primary rays must carry alpha 0.
    {
        rt::RtScene transparentScene = scene2;
        transparentScene.useSky = false;
        transparentScene.sky.intensity = 0.0f;
        rt::RtRenderOptions transparentOptions = options2;
        transparentOptions.samples = 4;
        transparentOptions.transparentBackground = true;
        std::vector<std::uint8_t> transparentLegacy, transparentBridge;
        std::string transparentEngineA, transparentEngineB;
        if (!rt::RenderRtScene(transparentScene, transparentOptions, transparentLegacy, reason))
            return Fail("cpu transparent render failed", reason);
        if (!rt::RenderRtSceneScheme3(transparentScene, transparentOptions, backend,
                                      transparentBridge, transparentEngineB, reason))
            return Fail("scheme 3 transparent render failed", reason);
        const std::uint32_t cornerAlpha = transparentBridge[3];
        std::uint32_t opaqueAlpha = 0;
        for (std::size_t i = 0; i + 3 < transparentBridge.size(); i += 4)
            opaqueAlpha = (std::max)(opaqueAlpha, std::uint32_t(transparentBridge[i + 3]));
        std::printf("transparent: scheme2 cornerAlpha=%u scheme3 cornerAlpha=%u maxAlpha=%u\n",
                    unsigned(transparentLegacy[3]), unsigned(cornerAlpha), unsigned(opaqueAlpha));
        if (cornerAlpha != 0)
            return Fail("scheme 3 transparent background kept alpha on escaped rays");
        if (opaqueAlpha != 255)
            return Fail("scheme 3 transparent background lost the geometry alpha");
    }

    // HDR linear film parity: unexposed linear sRGB values > 1.0 must survive
    // without clamping on both CPU reference and Scheme 3 GPU readback.
    {
        rt::RtScene hdrScene;
        hdrScene.useSky = false;
        hdrScene.camera.eye = {0.f, 0.f, -3.f};
        hdrScene.camera.target = {0.f, 0.f, 0.f};
        hdrScene.camera.orthographicHalfHeight = 0.01f;
        hdrScene.backgroundColor = {4.f, 0.25f, 1.5f};
        hdrScene.materials.resize(1);
        hdrScene.materials[0].albedo = {0.f, 0.f, 0.f};
        hdrScene.materials[0].emission = {0.125f, 2.f, 0.5f};
        rt::RtTriangle emitter;
        emitter.position = {rt::Float3{-6.f, -2.f, 0.f}, rt::Float3{0.f, 2.f, 0.f},
                            rt::Float3{0.f, -2.f, 0.f}};
        emitter.normal = {rt::Float3{0.f, 0.f, -1.f}, rt::Float3{0.f, 0.f, -1.f},
                          rt::Float3{0.f, 0.f, -1.f}};
        hdrScene.triangles.push_back(emitter);

        rt::RtRenderOptions hdrOptions;
        hdrOptions.width = 32;
        hdrOptions.height = 8;
        hdrOptions.samples = 16;
        hdrOptions.exposure = 1.f;
        hdrOptions.maxOpaqueBounces = 1;
        hdrOptions.maxTransparentBounces = 0;

        std::vector<std::uint8_t> cpuRgba, gpuRgba;
        std::vector<rt::Float3> cpuFilm, gpuFilm;
        std::string hdrEngine;
        if (!rt::RenderRtScene(hdrScene, hdrOptions, cpuRgba, reason, {}, nullptr, &cpuFilm))
            return Fail("cpu HDR linear parity render failed", reason);
        if (!rt::RenderRtSceneScheme3(hdrScene, hdrOptions, backend, gpuRgba, hdrEngine, reason,
                                      nullptr, &gpuFilm))
            return Fail("scheme 3 HDR linear parity render failed", reason);
        const std::size_t pixels = std::size_t(hdrOptions.width) * hdrOptions.height;
        if (cpuFilm.size() != pixels || gpuFilm.size() != pixels || cpuRgba.size() != 4 * pixels ||
            gpuRgba.size() != cpuRgba.size())
            return Fail("HDR linear parity film or display size mismatch");
        const auto displayByte = [](float linear) {
            const float v = (std::max)(0.0f, linear);
            const float mapped = std::clamp(
                (v * (2.51f * v + 0.03f)) / (v * (2.43f * v + 0.59f) + 0.14f), 0.0f, 1.0f);
            const float s = mapped <= 0.0031308f ? mapped * 12.92f
                                                 : 1.055f * std::pow(mapped, 1.0f / 2.4f) - 0.055f;
            return int(std::lround(std::clamp(s, 0.0f, 1.0f) * 255.0f));
        };
        double cpuHalf[2][3]{}, gpuHalf[2][3]{};
        std::size_t halfCount[2]{};
        for (std::size_t i = 0; i < pixels; ++i) {
            const int half = (i % hdrOptions.width) < (hdrOptions.width / 2) ? 0 : 1;
            ++halfCount[half];
            for (int c = 0; c < 3; ++c) {
                if (!std::isfinite(cpuFilm[i][c]) || !std::isfinite(gpuFilm[i][c]))
                    return Fail("HDR linear parity produced non-finite pixel");
                cpuHalf[half][c] += cpuFilm[i][c];
                gpuHalf[half][c] += gpuFilm[i][c];
                if (std::abs(int(gpuRgba[4 * i + c]) - displayByte(gpuFilm[i][c])) > 2) {
                    std::printf("HDR display pixel %zu ch %d: rgba=%u expected=%d linear=%g\n", i,
                                c, unsigned(gpuRgba[4 * i + c]), displayByte(gpuFilm[i][c]),
                                gpuFilm[i][c]);
                    return Fail("HDR display RGBA8 does not match linear film tonemap");
                }
            }
            if (gpuRgba[4 * i + 3] != 255)
                return Fail("HDR opaque display alpha mismatch");
        }
        const rt::Float3 expectedHalf[2] = {hdrScene.materials[0].emission,
                                            hdrScene.backgroundColor};
        for (int half = 0; half < 2; ++half) {
            for (int c = 0; c < 3; ++c) {
                const double a = cpuHalf[half][c] / double(halfCount[half]);
                const double b = gpuHalf[half][c] / double(halfCount[half]);
                const double exp = expectedHalf[half][c];
                if (std::fabs(a - exp) > 1e-3 || std::fabs(b - exp) > 0.05 ||
                    std::fabs(a - b) > 0.05) {
                    std::printf("HDR half %d channel %d: expected=%g cpu=%g gpu=%g\n", half, c, exp,
                                a, b);
                    return Fail("HDR linear sRGB readback mismatch");
                }
            }
        }
        std::printf("HDR linear parity passed (%s)\n", hdrEngine.c_str());
    }

    std::printf("rt_scheme_ab_test passed\n");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc >= 2 && std::string_view(argv[1]) == "--resident")
            return RunResident(argc >= 3 ? argv[2] : "hardware");
        if (const char* sharc = std::getenv("MDS_TEST_SCHEME3_SHARC")) {
            const std::string mode(sharc);
            if (mode == "1" || mode == "fallback")
                return RunSharc(mode == "fallback");
        }
        return Run();
    } catch (const std::exception& error) {
        std::printf("rt_scheme_ab_test FAILED: %s\n", error.what());
        return 1;
    }
}
