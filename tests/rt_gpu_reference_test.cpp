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
    if (preview.samples != 1 || !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason) || refined != gpu)
        throw std::runtime_error("first preview differs from native-resolution one-sample render: " + reason);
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
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
