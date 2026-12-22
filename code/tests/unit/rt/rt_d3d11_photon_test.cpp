// D3D11 RayTracedPhotonPass binding and execution regression.
//
// The photon kernel's writable splat buffer uses native register u7 while the
// portable RHI slot is 13; gTriMaterial is the read-only t7 in the same shader.
// This test builds a tiny emitter + diffuse receiver scene, dispatches the real
// RayTracedPhotonPass through RenderGraph, and checks that the photon buffer
// actually receives a non-zero splat. It also checks the preceding clear pass.
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_pt_passes.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {

int Fail(const std::string& reason) {
    std::printf("rt_d3d11_photon FAILED: %s\n", reason.c_str());
    return 1;
}

bool SubmitPhotonPass(GraphicsHost& host, const ray::RayPTSceneResources& resources,
                      std::string& reason) {
    const auto target = Graphics::CreateRenderTexture(
        RenderTextureDesc{8, 8, GraphicsFormat::Rgba8Unorm,
                          TextureAccess::ColorAttachment | TextureAccess::Sampled |
                              TextureAccess::CopySource},
        reason);
    if (!target)
        return false;
    bool submitted = false;
    {
        RenderGraph graph;
        if (graph.Begin(reason)) {
            const auto handles = ray::ImportRayPTResources(graph, resources);
            graph.AddPass<ray::RayTracedPhotonPass>("D3D11PhotonProbe", resources, handles);
            const auto finalTarget = graph.ImportTexture(target);
            auto present = graph.AddPass("D3D11PhotonProbePresent");
            present.UseColorBuffer(finalTarget, 0, LoadOp::Clear, StoreOp::Store,
                                   Color{0, 0, 0, 1});
            graph.SetFinalOutput(finalTarget);
            if (graph.End(reason)) {
                CommandBuffer commands;
                RenderTextureHandle resolved;
                if (graph.Compile(commands, resolved, reason)) {
                    GraphicsFence fence;
                    submitted =
                        host.SubmitCommandBuffer(commands, &fence, reason) && fence.Wait(600000);
                }
            }
        }
    }
    Graphics::Destroy(target);
    return submitted;
}

} // namespace

int main(int argc, char** argv) {
    // Default is the product regression; "vulkan" is a development diagnostic
    // used to separate fixture/geometry issues from the D3D11 bindings.
    const std::string requestedBackend = argc > 1 ? argv[1] : "d3d11";
    const auto deviceType =
        requestedBackend == "vulkan" ? GraphicsDeviceType::Vulkan : GraphicsDeviceType::Direct3D11;
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(32, 32, deviceType, reason);
    const char* driver = "hardware";
    if (!host) {
        std::string softwareReason;
        host = GraphicsHost::CreateOffscreenSoftware(32, 32, deviceType, softwareReason);
        if (!host) {
            std::printf("rt_d3d11_photon skipped: %s / %s\n", reason.c_str(),
                        softwareReason.c_str());
            return 77;
        }
        driver = "software";
    }
    std::printf("rt_d3d11_photon: backend=%s (%s)\n", requestedBackend.c_str(), driver);

    constexpr std::uint32_t Width = 32, Height = 32;
    ray::RayPTMesh mesh;
    const auto vertex = [&](float x, float y, float z, float nx, float ny, float nz, float u,
                            float v) {
        for (float value : {x, y, z})
            mesh.positions.push_back(value);
        for (float value : {nx, ny, nz})
            mesh.normals.push_back(value);
        mesh.uvs.push_back(u);
        mesh.uvs.push_back(v);
    };
    // Calibration-like sun-free fixture: a diffuse floor and a small overhead
    // quad emitter. This is the same emitter-above-receiver geometry as the
    // existing parity probes, but with photon samples enabled.
    vertex(-5.0f, 0.0f, -5.0f, 0, 1, 0, 0, 0);
    vertex(5.0f, 0.0f, -5.0f, 0, 1, 0, 1, 0);
    vertex(5.0f, 0.0f, 5.0f, 0, 1, 0, 1, 1);
    vertex(-5.0f, 0.0f, 5.0f, 0, 1, 0, 0, 1);
    vertex(-0.05f, 1.0f, -0.05f, 0, -1, 0, 0, 0);
    vertex(0.05f, 1.0f, -0.05f, 0, -1, 0, 1, 0);
    vertex(0.05f, 1.0f, 0.05f, 0, -1, 0, 1, 1);
    vertex(-0.05f, 1.0f, 0.05f, 0, -1, 0, 0, 1);
    mesh.indices = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    mesh.triangleMaterial = {0, 0, 1, 1};

    ray::RayPTMaterial diffuse;
    diffuse.albedo = {0.8f, 0.8f, 0.8f};
    diffuse.roughness = 1.0f;
    ray::RayPTMaterial emitter;
    emitter.albedo = {0.0f, 0.0f, 0.0f};
    emitter.emission = {5.0f, 5.0f, 5.0f};
    emitter.roughness = 1.0f;

    ray::RayPTLightTriangle light;
    light.p0 = {-0.05f, 1.0f, -0.05f};
    light.p1 = {0.05f, 1.0f, -0.05f};
    light.p2 = {0.05f, 1.0f, 0.05f};
    light.emission = {5.0f, 5.0f, 5.0f};
    light.doubleSided = true;

    ray::RayPTSceneResources resources;
    resources.SetLightTriangles({light});
    if (!resources.Build(mesh, {diffuse, emitter}, Width, Height, reason,
                         ray::RayPTTraversal::ComputeBvh))
        return Fail("scene build failed: " + reason);
    if (!resources.PhotonProgram())
        return Fail("D3D11 photon program is empty after Build");
    if (resources.UsesRayQuery())
        return Fail("D3D11 unexpectedly selected inline ray query");

    ray::RayPTCamera camera;
    camera.eye = {0.0f, 0.3f, -2.5f};
    camera.target = {0.0f, 0.0f, 0.0f};
    camera.fovYRadians = 0.6981317f; // 40 degrees.
    camera.orthographicHalfHeight = 0.0f;
    ray::RayPTSky sky;
    sky.intensity = 0.0f;
    sky.sunIntensity = 0.0f;
    ray::RayPTOptions options;
    options.samplesPerPixel = 1;
    options.maxOpaqueBounces = 1;
    options.maxTransparentBounces = 1;
    options.seed = 7;
    options.exposure = 1.0f;
    options.photonSamplesPerPixel = 1;

    std::vector<std::uint32_t> photon(Width * Height * 4, 0xCDCDCDCDu);
    const auto readPhoton = [&] {
        return Graphics::ReadBuffer(resources.PhotonBuffer(), photon.data(),
                                    photon.size() * sizeof(std::uint32_t), reason);
    };

    // Clear-only dispatch: RayPhotonCS must zero every screen pixel.
    resources.SetPhotonBatch(0, options.seed, true);
    if (!resources.UpdateParams(camera, sky, {}, options, reason))
        return Fail("clear UpdateParams failed: " + reason);
    if (!SubmitPhotonPass(*host, resources, reason))
        return Fail("clear photon pass failed: " + reason);
    if (!readPhoton())
        return Fail("clear photon buffer readback failed: " + reason);
    for (auto value : photon)
        if (value != 0)
            return Fail("clear photon pass did not zero the photon buffer");

    // One photon per pixel: the receiver must collect non-zero splats.
    resources.SetPhotonBatch(1, options.seed, false);
    if (!resources.UpdateParams(camera, sky, {}, options, reason))
        return Fail("photon UpdateParams failed: " + reason);
    if (!SubmitPhotonPass(*host, resources, reason))
        return Fail("photon dispatch failed: " + reason);
    if (!readPhoton())
        return Fail("photon buffer readback failed: " + reason);
    std::size_t nonZero = 0;
    for (std::size_t i = 0; i < photon.size(); i += 4)
        if (photon[i] != 0 || photon[i + 1] != 0 || photon[i + 2] != 0)
            ++nonZero;
    if (!nonZero)
        return Fail("photon pass ran but wrote no splats");
    std::printf("rt_d3d11_photon passed: photon bytes non-zero, pixels=%zu\n", nonZero);
    return 0;
}
