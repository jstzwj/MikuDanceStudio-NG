// Cornell Box rendered with the RenderGraph ray-query path tracer (scheme 3).
//
// This is the user-layer pass path, not the GPU reference worker: it builds a
// RayPTSceneResources (merged BLAS/TLAS + material table), imports it into a
// RenderGraph, runs RayTracedPathTracePass and reads the storage texture back.
//
// Usage: scheme3_cornell <out.png> [width] [height] [spp]
// Requires an inline-ray-query device: hardware Vulkan with VK_KHR_ray_query,
// or Mesa Lavapipe (software Vulkan).

#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_pt_passes.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {

constexpr float Pi = 3.14159265358979f;
// The pass offsets shadow rays by 0.0015 and does not bias for float precision,
// so a 555-unit box self-shadows into black. Render the same box at unit scale;
// the area-light term is scale invariant, so the image is unchanged.
constexpr float SceneScale = 0.01f;

struct MeshBuilder {
    ray::RayPTMesh mesh;

    std::uint32_t Vertex(const std::array<float, 3>& p, const std::array<float, 3>& n) {
        mesh.positions.insert(mesh.positions.end(), {p[0] * SceneScale, p[1] * SceneScale,
                                                   p[2] * SceneScale});
        mesh.normals.insert(mesh.normals.end(), n.begin(), n.end());
        // Flat colours: UVs are only used by checker materials.
        mesh.uvs.insert(mesh.uvs.end(), {p[0] * 0.05f, p[2] * 0.05f});
        return std::uint32_t(mesh.positions.size() / 3) - 1;
    }

    void Quad(const std::array<float, 3>& a, const std::array<float, 3>& b,
              const std::array<float, 3>& c, const std::array<float, 3>& d,
              const std::array<float, 3>& normal, std::uint32_t material) {
        const std::uint32_t i0 = Vertex(a, normal);
        const std::uint32_t i1 = Vertex(b, normal);
        const std::uint32_t i2 = Vertex(c, normal);
        const std::uint32_t i3 = Vertex(d, normal);
        mesh.indices.insert(mesh.indices.end(), {i0, i1, i2, i0, i2, i3});
        mesh.triangleMaterial.insert(mesh.triangleMaterial.end(), {material, material});
    }

    void Sphere(const std::array<float, 3>& center, float radius, std::uint32_t material,
                int rings = 16, int segments = 32) {
        const int base = int(mesh.positions.size() / 3);
        for (int r = 0; r <= rings; ++r) {
            const float phi = Pi * float(r) / rings;
            for (int s = 0; s <= segments; ++s) {
                const float theta = 2.0f * Pi * float(s) / segments;
                const std::array<float, 3> n{std::sin(phi) * std::cos(theta), std::cos(phi),
                                             std::sin(phi) * std::sin(theta)};
                Vertex({center[0] + radius * n[0], center[1] + radius * n[1],
                        center[2] + radius * n[2]},
                       n);
            }
        }
        const int stride = segments + 1;
        for (int r = 0; r < rings; ++r)
            for (int s = 0; s < segments; ++s) {
                const std::uint32_t a = std::uint32_t(base + r * stride + s);
                const std::uint32_t b = a + 1;
                const std::uint32_t c = a + stride + 1;
                const std::uint32_t d = a + stride;
                mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
                mesh.triangleMaterial.insert(mesh.triangleMaterial.end(), {material, material});
            }
    }

    // Axis-aligned box rotated around +Y, standing on the floor.
    void Box(const std::array<float, 3>& center, const std::array<float, 3>& half, float degrees,
             std::uint32_t material) {
        const float angle = degrees * Pi / 180.0f;
        const float c = std::cos(angle), s = std::sin(angle);
        const auto P = [&](float x, float y, float z) {
            const std::array<float, 3> local{x * half[0], y * half[1], z * half[2]};
            return std::array<float, 3>{
                center[0] + local[0] * c + local[2] * s, center[1] + local[1],
                center[2] - local[0] * s + local[2] * c};
        };
        const auto N = [&](float x, float y, float z) {
            const std::array<float, 3> local{x, y, z};
            return std::array<float, 3>{local[0] * c + local[2] * s, local[1],
                                        -local[0] * s + local[2] * c};
        };
        // Floor-facing, top, front (-z), back (+z), left (-x), right (+x).
        Quad(P(-1, -1, -1), P(-1, -1, 1), P(1, -1, 1), P(1, -1, -1), N(0, -1, 0), material);
        Quad(P(-1, 1, -1), P(1, 1, -1), P(1, 1, 1), P(-1, 1, 1), N(0, 1, 0), material);
        Quad(P(-1, -1, -1), P(1, -1, -1), P(1, 1, -1), P(-1, 1, -1), N(0, 0, -1), material);
        Quad(P(-1, -1, 1), P(-1, 1, 1), P(1, 1, 1), P(1, -1, 1), N(0, 0, 1), material);
        Quad(P(-1, -1, -1), P(-1, 1, -1), P(-1, 1, 1), P(-1, -1, 1), N(-1, 0, 0), material);
        Quad(P(1, -1, -1), P(1, -1, 1), P(1, 1, 1), P(1, 1, -1), N(1, 0, 0), material);
    }
};

// Minimal PNG writer (uncompressed deflate blocks) so the tool has no image
// dependency; the output opens in any viewer.
std::uint32_t Crc32(const std::uint8_t* data, std::size_t size, std::uint32_t crc = 0xffffffffu) {
    static std::uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t value = i;
            for (int k = 0; k < 8; ++k)
                value = (value & 1) ? 0xedb88320u ^ (value >> 1) : value >> 1;
            table[i] = value;
        }
        ready = true;
    }
    for (std::size_t i = 0; i < size; ++i)
        crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
    return crc;
}

void AppendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(std::uint8_t(value >> 24));
    out.push_back(std::uint8_t(value >> 16));
    out.push_back(std::uint8_t(value >> 8));
    out.push_back(std::uint8_t(value));
}

void AppendChunk(std::vector<std::uint8_t>& out, const char type[4],
                 const std::vector<std::uint8_t>& payload) {
    AppendU32(out, std::uint32_t(payload.size()));
    const std::size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), payload.begin(), payload.end());
    AppendU32(out, Crc32(out.data() + start, out.size() - start) ^ 0xffffffffu);
}

bool WritePng(const std::string& path, std::uint32_t width, std::uint32_t height,
              const std::vector<std::uint8_t>& rgba) {
    std::vector<std::uint8_t> raw;
    raw.reserve(std::size_t(height) * (std::size_t(width) * 3 + 1));
    for (std::uint32_t y = 0; y < height; ++y) {
        raw.push_back(0);
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t i = (std::size_t(y) * width + x) * 4;
            raw.push_back(rgba[i]);
            raw.push_back(rgba[i + 1]);
            raw.push_back(rgba[i + 2]);
        }
    }
    std::vector<std::uint8_t> zlib{0x78, 0x01};
    std::size_t offset = 0;
    while (offset < raw.size()) {
        const std::size_t block = std::min<std::size_t>(65535, raw.size() - offset);
        const bool final = offset + block >= raw.size();
        zlib.push_back(final ? 0x01 : 0x00);
        zlib.push_back(std::uint8_t(block & 0xff));
        zlib.push_back(std::uint8_t(block >> 8));
        zlib.push_back(std::uint8_t((~block) & 0xff));
        zlib.push_back(std::uint8_t(((~block) >> 8) & 0xff));
        zlib.insert(zlib.end(), raw.begin() + offset, raw.begin() + offset + block);
        offset += block;
    }
    std::uint32_t a = 1, b = 0;
    for (std::uint8_t byte : raw) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    AppendU32(zlib, (b << 16) | a);

    std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    std::vector<std::uint8_t> ihdr;
    AppendU32(ihdr, width);
    AppendU32(ihdr, height);
    ihdr.push_back(8);
    ihdr.push_back(2);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    AppendChunk(png, "IHDR", ihdr);
    AppendChunk(png, "IDAT", zlib);
    AppendChunk(png, "IEND", {});
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file)
        return false;
    const bool ok = std::fwrite(png.data(), 1, png.size(), file) == png.size();
    std::fclose(file);
    return ok;
}

int Fail(const char* what, const std::string& reason) {
    std::printf("scheme3_cornell: %s: %s\n", what, reason.c_str());
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string output = argc > 1 ? argv[1] : "cornell_scheme3.png";
    const std::uint32_t width = argc > 2 ? std::uint32_t(std::atoi(argv[2])) : 640;
    const std::uint32_t height = argc > 3 ? std::uint32_t(std::atoi(argv[3])) : 480;
    const std::uint32_t samples = argc > 4 ? std::uint32_t(std::atoi(argv[4])) : 256;


    std::string reason;
    const char* deviceEnv = std::getenv("MDS_S3_DEVICE");
    const std::string deviceName = deviceEnv ? deviceEnv : "vulkan";
    GraphicsDeviceType device = GraphicsDeviceType::Vulkan;
    if (deviceName == "d3d12")
        device = GraphicsDeviceType::Direct3D12;
    else if (deviceName == "d3d11")
        device = GraphicsDeviceType::Direct3D11;
    auto host = GraphicsHost::CreateOffscreenSoftware(width, height, device, reason);
    if (!host)
        return Fail("offscreen device unavailable", reason);
    const auto info = SystemInfo::Current();
    ray::RayPTTraversal traversal = ray::RayPTTraversal::Auto;
    if (const char* value = std::getenv("MDS_S3_TRAVERSAL")) {
        const std::string mode = value;
        if (mode == "query")
            traversal = ray::RayPTTraversal::RayQuery;
        else if (mode == "bvh")
            traversal = ray::RayPTTraversal::ComputeBvh;
    }
    std::printf("device: %s type=%d (rayQuery=%d, traversal=%s)\n", info.adapterName.c_str(), int(info.deviceType),
                int(info.features.rayQuery),
                traversal == ray::RayPTTraversal::RayQuery ? "query"
                : traversal == ray::RayPTTraversal::ComputeBvh ? "bvh" : "auto");

    // Classic 555-unit Cornell Box: red left wall, green right wall, white
    // floor/ceiling/back, ceiling area light, two rotated boxes.
    const float room = 555.0f;
    MeshBuilder builder;

    builder.Quad({0, 0, 0}, {room, 0, 0}, {room, 0, room}, {0, 0, room}, {0, 1, 0}, 0);
    builder.Quad({0, room, 0}, {0, room, room}, {room, room, room}, {room, room, 0}, {0, -1, 0},
                 0);
    builder.Quad({0, 0, room}, {0, room, room}, {room, room, room}, {room, 0, room}, {0, 0, -1},
                 0);
    builder.Quad({0, 0, 0}, {0, 0, room}, {0, room, room}, {0, room, 0}, {1, 0, 0}, 1);
    builder.Quad({room, 0, 0}, {room, room, 0}, {room, room, room}, {room, 0, room}, {-1, 0, 0}, 2);
    // Ceiling light quad (also registered as an area light for NEE).
    const std::array<float, 3> lightCorner{213.0f, room - 1.0f, 227.0f};
    const std::array<float, 3> lightU{130.0f, 0.0f, 0.0f};
    const std::array<float, 3> lightV{0.0f, 0.0f, 105.0f};
    builder.Quad(lightCorner, {lightCorner[0] + lightU[0], lightCorner[1], lightCorner[2]},
                 {lightCorner[0] + lightU[0], lightCorner[1], lightCorner[2] + lightV[2]},
                 {lightCorner[0], lightCorner[1], lightCorner[2] + lightV[2]}, {0, -1, 0}, 3);
    builder.Box({185.0f, 110.0f, 215.0f}, {82.5f, 110.0f, 82.5f}, -18.0f, 0);
    builder.Box({368.0f, 60.0f, 360.0f}, {82.5f, 60.0f, 82.5f}, 18.0f, 0);

    std::vector<ray::RayPTMaterial> materials(4);
    materials[0].albedo = {0.73f, 0.73f, 0.73f};
    materials[1].albedo = {0.65f, 0.05f, 0.05f};
    materials[2].albedo = {0.12f, 0.45f, 0.15f};
    materials[3].emission = {1.0f, 1.0f, 1.0f};
    materials[3].emissionScale = 15.0f;


    ray::RayPTSceneResources resources;
    if (!resources.Build(builder.mesh, materials, width, height, reason, traversal))
        return Fail("RayPTSceneResources::Build failed", reason);

    ray::RayPTCamera camera;
    camera.eye = {278.0f * SceneScale, 278.0f * SceneScale, -800.0f * SceneScale};
    camera.target = {278.0f * SceneScale, 278.0f * SceneScale, 278.0f * SceneScale};
    camera.up = {0.0f, 1.0f, 0.0f};
    camera.fovYRadians = 40.0f * Pi / 180.0f;

    // No environment light: the box interior is lit only by the ceiling panel.
    ray::RayPTSky sky;
    sky.intensity = 0.0f;
    sky.sunIntensity = 0.0f;

    ray::RayPTAreaLight light;
    light.corner = {lightCorner[0] * SceneScale, lightCorner[1] * SceneScale,
                    lightCorner[2] * SceneScale};
    light.edgeU = {lightU[0] * SceneScale, lightU[1] * SceneScale, lightU[2] * SceneScale};
    light.edgeV = {lightV[0] * SceneScale, lightV[1] * SceneScale, lightV[2] * SceneScale};
    light.emission = {15.0f, 15.0f, 15.0f};
    light.normal = {0.0f, -1.0f, 0.0f};

    ray::RayPTOptions options;
    options.samplesPerPixel = samples;
    options.maxOpaqueBounces = 8;
    options.maxTransparentBounces = 8;
    options.seed = 7;
    options.exposure = 1.0f;
    if (!resources.UpdateParams(camera, sky, {light}, options, reason))
        return Fail("RayPTSceneResources::UpdateParams failed", reason);

    // Lavapipe intermittently returns empty ray-query traversals for a freshly
    // built TLAS (the same scene hits or misses across processes). Render a cheap
    // probe first and rebuild the acceleration structure until one hits, then
    // render the final image with that TLAS.
    const auto dispatchGraph = [&](std::vector<std::uint8_t>& rgba,
                                  std::string& error) -> bool {
        auto dummyTarget = Graphics::CreateRenderTexture(
            RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                              TextureAccess::ColorAttachment | TextureAccess::Sampled |
                                  TextureAccess::CopySource},
            error);
        if (!dummyTarget)
            return false;
        RenderGraph graph;
        bool ok = graph.Begin(error);
        if (ok) {
            const auto handles = ray::ImportRayPTResources(graph, resources);
            graph.AddPass<ray::RayTracedPathTracePass>("CornellRTPathTrace", resources, handles);
            const auto finalHandle = graph.ImportTexture(dummyTarget);
            auto present = graph.AddPass("PresentStub");
            present.UseColorBuffer(finalHandle, 0, LoadOp::Clear, StoreOp::Store,
                                    Color{0, 0, 0, 1});
            graph.SetFinalOutput(finalHandle);
            ok = graph.End(error);
            if (ok) {
                CommandBuffer commands;
                RenderTextureHandle resolved;
                ok = graph.Compile(commands, resolved, error);
                if (ok) {
                    GraphicsFence fence;
                    ok = host->SubmitCommandBuffer(commands, &fence, error) &&
                         fence.Wait(600000) && resources.ReadOutputRgba(rgba, error);
                }
            }
        }
        Graphics::Destroy(dummyTarget);
        return ok;
    };
    const auto renderFrame = [&](std::uint32_t frameSamples, std::vector<std::uint8_t>& rgba,
                                 std::string& error) -> bool {
        ray::RayPTOptions frameOptions = options;
        frameOptions.samplesPerPixel = frameSamples;
        if (!resources.UpdateParams(camera, sky, {light}, frameOptions, error))
            return false;
        return dispatchGraph(rgba, error);
    };
    const auto meanOf = [](const std::vector<std::uint8_t>& rgba) {
        double sum = 0.0;
        for (std::size_t i = 0; i + 3 < rgba.size(); i += 4)
            sum += rgba[i] + rgba[i + 1] + rgba[i + 2];
        return rgba.empty() ? 0.0 : sum / (double(rgba.size() / 4) * 3.0);
    };

    bool good = false;
    std::vector<std::uint8_t> rgba;
    for (int attempt = 1; attempt <= 12 && !good; ++attempt) {
        if (attempt > 1) {
            resources.Release();
            if (!resources.Build(builder.mesh, materials, width, height, reason, traversal))
                return Fail("RayPTSceneResources::Build failed", reason);
        }
        if (!renderFrame(8, rgba, reason))
            return Fail("probe render failed", reason);
        std::printf("probe %d: mean=%.2f\n", attempt, meanOf(rgba));
        good = meanOf(rgba) > 0.2;
    }
    // Devices can advertise inline ray query while returning empty traversals
    // (WARP and some driver versions do). The compute-BVH path is the documented
    // fallback, so retry with it before giving up.
    if (!good && resources.UsesRayQuery()) {
        std::printf("ray query produced empty traversals: falling back to the compute BVH\n");
        resources.Release();
        if (!resources.Build(builder.mesh, materials, width, height, reason,
                             ray::RayPTTraversal::ComputeBvh))
            return Fail("compute-BVH fallback build failed", reason);
        for (int attempt = 1; attempt <= 4 && !good; ++attempt) {
            if (!renderFrame(8, rgba, reason))
                return Fail("compute-BVH probe render failed", reason);
            std::printf("bvh probe %d: mean=%.2f\n", attempt, meanOf(rgba));
            good = meanOf(rgba) > 0.2;
        }
    }
    if (!good)
        return Fail("no traversal mode produced a non-empty frame", "");

    // Accumulate in short dispatches: a single 1024-spp dispatch exceeds the
    // software device timeout, while AdvancePreview blends batches into the same
    // HDR film and bumps the seed so samples stay independent.
    const unsigned chunk = 16;
    const auto start = std::chrono::steady_clock::now();
    bool accumulated = true;
    for (unsigned done = 0; accumulated && done < samples; done += chunk) {
        ray::RayPTOptions frameOptions = options;
        frameOptions.samplesPerPixel = (std::min)(chunk, samples - done);
        frameOptions.seed = options.seed + done;
        if (!resources.AdvancePreview(camera, sky, {light}, frameOptions, reason)) {
            accumulated = false;
            break;
        }
        if (!dispatchGraph(rgba, reason)) {
            accumulated = false;
            break;
        }
    }
    if (!accumulated)
        return Fail("render failed", reason);
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    std::printf("scene: %u triangles, %u materials, %ux%u, %u spp, traversal=%s\n",
                resources.TriangleCount(), resources.MaterialCount(), width, height, samples,
                resources.UsesRayQuery() ? "ray-query" : "compute-bvh");
    if (!WritePng(output, width, height, rgba))
        return Fail("PNG write failed", output);
    std::printf("wrote %s (%ux%u, %u spp, %.1fs)\n", output.c_str(), width, height, samples,
                elapsed.count());
    return 0;
}
