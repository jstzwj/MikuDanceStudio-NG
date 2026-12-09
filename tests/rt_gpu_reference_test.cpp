#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

using namespace mikudancestudio;
int main(int argc, char** argv) try {
    if (argc != 2)
        return 2;
    rhi::BackendOptions backend;
    const std::string selected = argv[1];
    if (selected == "dx9")
        backend.backend = rhi::Backend::D3D9;
    else if (selected == "dx11")
        backend.backend = rhi::Backend::D3D11;
    else if (selected == "dx12")
        backend.backend = rhi::Backend::D3D12;
    else if (selected == "vulkan")
        backend.backend = rhi::Backend::Vulkan;
    else if (selected == "lavapipe") {
        backend.backend = rhi::Backend::Vulkan;
        backend.driver = rhi::BackendDriver::Software;
        if (auto dll = std::getenv("MDS_TEST_VULKAN_LIBRARY"))
            backend.vulkanLibrary = dll;
    } else
        return 2;
    rt::RtScene scene;
    scene.camera.eye = {0, 0, -3};
    scene.camera.target = {0, 0, 0};
    scene.camera.orthographicHalfHeight = 1.5f;
    scene.useSky = false;
    rt::RtMaterial material;
    material.emission = {0.4f, 0, 0};
    material.texture = 0;
    scene.materials.push_back(material);
    scene.textures.push_back({1, 1, {255, 255, 255, 255}});
    rt::RtTriangle tri;
    tri.position = {rt::Float3{-1, -1, 0}, rt::Float3{1, -1, 0}, rt::Float3{0, 1, 0}};
    scene.triangles.push_back(tri);
    rt::RtRenderOptions o;
    o.width = 267;
    o.height = 85;
    o.samples = 5; // cover tile edges and a second sample batch
    o.transparentBackground = true;
    std::vector<uint8_t> cpu, gpu;
    std::string name, reason;
    if (!rt::RenderRtScene(scene, o, cpu, reason) ||
        !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason))
        throw std::runtime_error(reason);
    if (selected == "lavapipe" && name != "RayTracing (software Vulkan Ray Query)")
        throw std::runtime_error("expected software ray query, got " + name);
    const size_t center = 4 * (o.width * (o.height / 2) + o.width / 2);
    if (gpu.size() != cpu.size() || gpu[3] || gpu[center + 3] != 255 ||
        std::abs(int(gpu[center]) - int(cpu[center])) > 1 || gpu[center] < 100 || gpu[center + 1])
        throw std::runtime_error("unexpected background or emissive hit");
    std::printf("%s -> %s; center RGBA %u %u %u %u\n", argv[1], name.c_str(), gpu[center],
                gpu[center + 1], gpu[center + 2], gpu[center + 3]);
    rt::GpuPreview preview;
    o.samples = 1;
    std::vector<uint8_t> refined;
    if (!rt::AdvanceGpuPreview(preview, &scene, o, backend, refined, name, reason, nullptr))
        throw std::runtime_error(reason);
    if (preview.samples != 1 || !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason) ||
        refined != gpu)
        throw std::runtime_error(
            "first preview differs from native-resolution one-sample render: " + reason);
    o.samples = 129; // Continue past the former 64-sample viewport cap.
    while (preview.samples < o.samples) {
        if (!rt::AdvanceGpuPreview(preview, nullptr, o, backend, refined, name, reason, nullptr))
            throw std::runtime_error(reason);
    }
    if (!rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason) || refined != gpu)
        throw std::runtime_error("progressive preview differs from the single render: " + reason);
    o.samples = 5;
    scene.textures.front().rgba[3] = 0;
    if (!rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason) || gpu[center + 3] != 0)
        throw std::runtime_error("transparent texture: " + reason);

    // A broad emitter behind the orthographic camera fills almost the whole
    // hemisphere of a white diffuse receiver. Its reflected radiance is 0.25.
    scene.materials = {rt::RtMaterial{}, rt::RtMaterial{}};
    scene.materials[1].emission = {0.25f, 0.25f, 0.25f};
    scene.materials[1].albedo = {0, 0, 0};
    scene.materials[1].texture = 0;
    tri.position = {rt::Float3{-1000, -1000, -4}, rt::Float3{1000, -1000, -4},
                    rt::Float3{0, 1000, -4}};
    tri.material = 1;
    scene.triangles.push_back(tri);
    o.width = o.height = 16;
    o.samples = 32;
    o.maxOpaqueBounces = 1;
    o.tonemap = false;
    o.transparentBackground = false;
    const size_t receiver = 4 * (8 * o.width + 8);
    for (const auto alpha : {0, 255}) {
        scene.textures[0].rgba[3] = static_cast<uint8_t>(alpha);
        if (!rt::RenderRtScene(scene, o, cpu, reason) ||
            !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason))
            throw std::runtime_error(reason);
        const int expected = alpha ? 137 : 0; // linear 0.25 encoded as sRGB
        if (std::abs(int(cpu[receiver]) - expected) > 3 ||
            std::abs(int(gpu[receiver]) - expected) > 3)
            throw std::runtime_error("diffuse emitter MIS or alpha coverage");
    }

    // A lossless glass interface in a constant environment preserves radiance
    // on both reflection and transmission, including rare Fresnel reflections.
    scene.triangles.resize(1);
    scene.materials[0].transmission = 1.f;
    scene.materials[0].ior = 2.f;
    scene.backgroundColor = {0.25f, 0.25f, 0.25f};
    if (!rt::RenderRtScene(scene, o, cpu, reason) ||
        !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason) ||
        std::abs(int(cpu[receiver]) - 137) > 1 || std::abs(int(gpu[receiver]) - 137) > 1)
        throw std::runtime_error("glass interface changed constant radiance: " + reason);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
