#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>

using namespace mikudancestudio;

static void CheckHdrParity(const rhi::BackendOptions& backend) {
    rt::RtScene scene;
    scene.useSky = false;
    scene.camera.eye = {0, 0, -3};
    scene.camera.target = {0, 0, 0};
    scene.camera.orthographicHalfHeight = .01f;
    scene.backgroundColor = {4.f, .25f, 1.5f};
    scene.sky.sunDirection = {0, 0, -1};
    scene.sky.sunIntensity = 1.f;
    scene.sky.sunAngularRadius = .01f;
    scene.materials.resize(2);
    scene.materials[0].albedo = {0, 0, 0};
    scene.materials[0].emission = {.125f, 2.f, .5f};
    scene.materials[1].metallic = scene.materials[1].smoothness = 1.f;
    // The left half sees a colored emitter, the right half the background.
    // An off-camera mirror enables solar particles without lighting either half.
    rt::RtTriangle emitter, mirror;
    emitter.position = {rt::Float3{-6, -2, 0}, rt::Float3{0, 2, 0}, rt::Float3{0, -2, 0}};
    mirror.position = {rt::Float3{3, -1, 0}, rt::Float3{4, 1, 0}, rt::Float3{5, -1, 0}};
    mirror.material = 1;
    scene.triangles = {emitter, mirror};

    rt::RtRenderOptions options;
    options.width = 258; // Cross a GPU tile boundary and a sample batch.
    options.height = 2;
    options.samples = 5;
    const size_t pixels = size_t(options.width) * options.height;
    for (bool particles : {false, true}) {
        options.maxTransparentBounces = particles ? UINT32_MAX : 0;
        const char* layout = particles ? "solar particles" : "tiles";
        std::vector<rt::Float3> cpuFilm, gpuFilm;
        std::vector<uint8_t> cpu, gpu;
        std::string engine, reason;
        if (!rt::RenderRtScene(scene, options, cpu, reason, {}, nullptr, &cpuFilm) ||
            !rt::RenderRtSceneGpu(scene, options, backend, gpu, engine, reason, nullptr, &gpuFilm))
            throw std::runtime_error(reason);
        if (cpuFilm.size() != pixels || gpuFilm.size() != pixels || cpu.size() != 4 * pixels ||
            gpu.size() != cpu.size())
            throw std::runtime_error("unexpected HDR film or display size");
        for (size_t i = 0; i < pixels; ++i) {
            const auto& expected = i % options.width < options.width / 2
                                       ? scene.materials[0].emission
                                       : scene.backgroundColor;
            for (unsigned c = 0; c < 3; ++c) {
                float a = cpuFilm[i][c], b = gpuFilm[i][c];
                if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a - expected[c]) > 1e-4f ||
                    std::abs(b - expected[c]) > 1e-4f || std::abs(a - b) > 1e-4f) {
                    std::fprintf(stderr, "%s pixel %zu channel %u: expected %g, CPU %g, GPU %g\n",
                                 layout, i, c, expected[c], a, b);
                    throw std::runtime_error("linear sRGB readback mismatch");
                }
            }
            for (unsigned c = 0; c < 4; ++c)
                if (std::abs(int(cpu[4 * i + c]) - int(gpu[4 * i + c])) > 1)
                    throw std::runtime_error("CPU/GPU display mismatch");
        }
        std::printf("HDR parity passed (%s, %s)\n", layout, engine.c_str());
    }
}

static void CheckSpotLighting(const rhi::BackendOptions& backend) {
    rt::RtScene scene;
    scene.useSky = false;
    scene.camera.eye = {0, 0, -4};
    scene.camera.target = {0, 0, 0};
    scene.camera.orthographicHalfHeight = 1;
    scene.materials.resize(2);
    rt::RtTriangle wall;
    wall.position = {rt::Float3{-6, -5, 0}, rt::Float3{0, 6, 0}, rt::Float3{6, -5, 0}};
    scene.triangles.push_back(wall);
    rt::RtScene::SpotLight spot;
    spot.position = {0, 0, -2};
    spot.direction = {0, 0, 1};
    spot.intensity = {12.56637f, 12.56637f, 12.56637f};
    spot.innerConeCos = .99f;
    spot.outerConeCos = .96f;
    rt::RtRenderOptions options;
    options.width = options.height = 32;
    options.samples = 12;
    auto check = [&](bool caustic) {
        std::vector<rt::Float3> cpuFilm, gpuFilm;
        std::vector<uint8_t> pixels;
        std::string engine, reason;
        if (!rt::RenderRtScene(scene, options, pixels, reason, {}, nullptr, &cpuFilm) ||
            !rt::RenderRtSceneGpu(scene, options, backend, pixels, engine, reason, nullptr,
                                  &gpuFilm))
            throw std::runtime_error(reason);
        float a = 0, b = 0;
        for (size_t i = 0; i < cpuFilm.size(); ++i) {
            a += cpuFilm[i][0];
            b += gpuFilm[i][0];
        }
        if (!(a > 1.f && std::abs(a - b) < .03f * a))
            throw std::runtime_error("spotlight CPU/GPU energy mismatch");
        if (!caustic) {
            for (const auto* film : {&cpuFilm, &gpuFilm}) {
                const auto center = (*film)[16 * options.width + 16];
                if (std::abs(center[0] - 1.f) > .02f || center[1] > 1.02f ||
                    film->front()[0] > .001f)
                    throw std::runtime_error("incorrect spotlight cone, distance or range");
            }
        }
        std::printf("Spot %s passed (%s) CPU=%g GPU=%g\n", caustic ? "caustic" : "direct",
                    engine.c_str(), a, b);
    };
    // The first spot stops before the wall. Only the second reaches it.
    spot.range = 1.f;
    scene.spotLights.push_back(spot);
    spot.range = 4.f;
    scene.spotLights.push_back(spot);
    check(false);
    // Motion uses the same lamp table as the stationary preview, even when
    // only the camera rows are uploaded on the second frame.
    {
        rt::GpuPreview preview;
        auto motion = options;
        motion.previewHistoryMax = 16;
        std::vector<uint8_t> pixels;
        std::string engine, reason;
        auto view = scene;
        for (bool cameraOnly : {false, true}) {
            if (!rt::AdvanceGpuPreview(preview, &view, motion, backend, pixels, engine, reason,
                                       nullptr, cameraOnly))
                throw std::runtime_error(reason);
            const auto center = 4 * (motion.width / 2 + motion.height / 2 * motion.width);
            if (pixels[center] < 150 || pixels.front() > 10)
                throw std::runtime_error("spotlight missing or leaking in motion preview");
            view.camera.eye[0] += .05f;
            view.camera.target[0] += .05f;
        }
    }

    // No sun and no direct path to the image. A mirror outside the view
    // turns a narrow cone through 90 degrees onto the center of the wall.
    scene.spotLights.resize(1);
    auto& reflected = scene.spotLights.front();
    reflected.position = {-1, 0, -3};
    reflected.direction = {-1, 0, 1};
    reflected.range = 8.f;
    reflected.innerConeCos = .999f;
    reflected.outerConeCos = .997f;
    rt::RtTriangle mirror;
    mirror.position = {rt::Float3{-2, -3, -4}, rt::Float3{-2, 3, -2}, rt::Float3{-2, -3, 0}};
    mirror.material = 1;
    scene.materials[1].smoothness = scene.materials[1].metallic = 1.f;
    scene.triangles.push_back(mirror);
    check(true);
}

int main(int argc, char** argv) try {
    const bool hdrOnly = argc == 3 && std::string(argv[2]) == "--hdr-only";
    const bool sharedOnly = argc == 3 && std::string(argv[2]) == "--shared-only";
    if (argc != 2 && !hdrOnly && !sharedOnly)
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
    if (hdrOnly) {
        auto probe = rhi::CreateOffscreenBackendDevice(1, 1, backend);
        // D3D uses native compute directly; only Vulkan dispatches through the RHI.
        if (!probe ||
            (backend.backend == rhi::Backend::Vulkan && !probe.device->Features().compute)) {
            std::printf("HDR parity skipped, compute unavailable: %s\n", probe.reason.c_str());
            return 77;
        }
    }
    CheckHdrParity(backend);
    CheckSpotLighting(backend);
    if (hdrOnly)
        return 0;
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
    // Content hash of the whole RGBA8 result: the A/B evidence for the scheme-2
    // RHI migration compares this value per backend before and after the change.
    const auto hash = [](const std::vector<uint8_t>& pixels) {
        std::uint64_t value = 1469598103934665603ull;
        for (auto byte : pixels)
            value = (value ^ byte) * 1099511628211ull;
        return value;
    };
    std::printf("%s -> %s; center RGBA %u %u %u %u; gpu=%016llx cpu=%016llx\n", argv[1],
                name.c_str(), gpu[center], gpu[center + 1], gpu[center + 2], gpu[center + 3],
                static_cast<unsigned long long>(hash(gpu)),
                static_cast<unsigned long long>(hash(cpu)));
    rt::GpuPreview preview;
    o.samples = 1;
    std::vector<uint8_t> refined;
    if (!rt::AdvanceGpuPreview(preview, &scene, o, backend, refined, name, reason, nullptr))
        throw std::runtime_error(reason);
    if (preview.samples != 1 || !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason) ||
        refined != gpu)
        throw std::runtime_error(
            "first preview differs from native-resolution one-sample render: " + reason);
    if (sharedOnly) {
        preview.requestSharedFrame = true;
        std::atomic_bool cancelled{false};
        if (!rt::AdvanceGpuPreview(preview, &scene, o, backend, refined, name, reason, &cancelled))
            throw std::runtime_error(reason);
        if (!preview.sharedFrame || !refined.empty())
            throw std::runtime_error("missing GPU snapshot");
        auto output = rhi::CreateOffscreenBackendDevice(o.width, o.height, backend);
        if (!output)
            throw std::runtime_error(output.reason);
        rhi::RenderFrame frame;
        frame.finalColor = 1;
        rhi::FrameTarget target;
        target.id = 1;
        target.description = {o.width, o.height, rhi::TextureFormat::Rgba8,
                              rhi::TextureAccess::ColorAttachment | rhi::TextureAccess::CopySource |
                                  rhi::TextureAccess::Sampled};
        frame.targets.push_back(target);
        frame.passes.emplace_back().copy = rhi::FrameCopy{{}, 1, std::move(preview.sharedFrame)};
        preview.gpu.reset(); // The snapshot must outlive its originating device.
        rhi::SceneRenderer renderer(*output.device);
        for (int n = 0; n < 3; ++n) {
            rhi::PreparedModelFrame prepared;
            rhi::CompletionToken token;
            auto result = renderer.Prepare(1, frame, prepared);
            if (result)
                result = renderer.Submit(prepared, token);
            if (!result)
                throw std::runtime_error(result.reason);
            rhi::AttachmentReadback pixels;
            if (!renderer.ReadTarget(1, frame.finalColor, pixels) || pixels.bytes != gpu)
                throw std::runtime_error("GPU snapshot differs from readback");
        }
        std::printf("Shared RGBA8 readback identical (%u x %u)\n", o.width, o.height);
        return 0;
    }
    o.samples = 129; // Continue past the former 64-sample viewport cap.
    while (preview.samples < o.samples) {
        if (!rt::AdvanceGpuPreview(preview, nullptr, o, backend, refined, name, reason, nullptr))
            throw std::runtime_error(reason);
    }
    if (!rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason) || refined != gpu)
        throw std::runtime_error("progressive preview differs from the single render: " + reason);
    // An orbit carries only camera and sun data. Reuse the packed geometry,
    // restart accumulation and compare against a fresh one-sample render.
    {
        rt::RtScene view;
        view.camera = scene.camera;
        view.sky.sunDirection = scene.sky.sunDirection;
        view.camera.eye[0] += .25f;
        view.camera.target[0] += .25f;
        auto moved = scene;
        moved.camera = view.camera;
        o.samples = 1;
        if (!rt::CanAdvanceGpuPreviewCamera(preview))
            throw std::runtime_error("cached camera preview unavailable");
        if (!rt::AdvanceGpuPreview(preview, &view, o, backend, refined, name, reason, nullptr,
                                   true))
            throw std::runtime_error("cached camera advance failed: " + reason);
        if (preview.samples != 1)
            throw std::runtime_error("cached camera preview did not restart at one sample");
        if (!rt::RenderRtSceneGpu(moved, o, backend, gpu, name, reason))
            throw std::runtime_error("cached camera fresh render failed: " + reason);
        if (refined != gpu) {
            std::size_t differing = 0, first = refined.size();
            int largest = 0;
            for (std::size_t i = 0; i < refined.size() && i < gpu.size(); ++i)
                if (refined[i] != gpu[i]) {
                    ++differing;
                    if (first == refined.size())
                        first = i;
                    largest = std::max(largest, std::abs(int(refined[i]) - int(gpu[i])));
                }
            // Diagnostic: a fresh preview of the same scene isolates the
            // camera-only reuse from the worker/packing path.
            rt::GpuPreview freshPreview;
            std::vector<uint8_t> freshBytes;
            std::string freshName;
            const bool freshOk = rt::AdvanceGpuPreview(freshPreview, &moved, o, backend, freshBytes,
                                                       freshName, reason, nullptr);
            const auto hashOf = [](const std::vector<uint8_t>& pixels) {
                std::uint64_t value = 1469598103934665603ull;
                for (auto byte : pixels)
                    value = (value ^ byte) * 1099511628211ull;
                return static_cast<unsigned long long>(value);
            };
            throw std::runtime_error(
                "cached camera preview mismatch: sizes " + std::to_string(refined.size()) + "/" +
                std::to_string(gpu.size()) + ", differing " + std::to_string(differing) +
                ", first " + std::to_string(first) + " (" + std::to_string(refined[first]) + "/" +
                std::to_string(gpu[first]) + "), largest delta " + std::to_string(largest) +
                ", refined " + std::to_string(hashOf(refined)) + " gpu " +
                std::to_string(hashOf(gpu)) + " fresh " +
                std::to_string(freshOk ? hashOf(freshBytes) : 0));
        }
    }
    {
        auto motion = o;
        motion.transparentBackground = false;
        motion.previewHistoryMax = 32;
        auto moving = scene;
        auto draw = [&](const rt::RtScene& pose, bool cameraOnly) {
            if (!rt::AdvanceGpuPreview(preview, &pose, motion, backend, refined, name, reason,
                                       nullptr, cameraOnly))
                throw std::runtime_error(reason);
            if (preview.samples || refined.size() != size_t(motion.width) * motion.height * 4)
                throw std::runtime_error("motion samples leaked into the stationary film");
        };
        draw(moving, false);
        draw(moving, true);
        if (refined[center] < 100)
            throw std::runtime_error("missing temporal preview surface");
        for (auto& p : moving.triangles[0].position)
            p[0] += 2.f;
        draw(moving, false);
        if (refined[center] != 0)
            throw std::runtime_error("disocclusion retained the old surface");
        moving.camera.target[0] += 2.f;
        draw(moving, true);
        const auto cut = refined;
        draw(moving, true);
        motion.width += 2;
        draw(moving, false);
        const auto resized = refined;
        preview = {};
        draw(moving, false);
        if (refined != resized)
            throw std::runtime_error("resize retained temporal history");
        motion.width -= 2;
        draw(moving, false);
        if (refined != cut)
            throw std::runtime_error("camera cut retained temporal history");
        if (!rt::AdvanceGpuPreview(preview, &scene, o, backend, refined, name, reason, nullptr) ||
            preview.samples != 1 || !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason) ||
            refined != gpu)
            throw std::runtime_error("stationary film retained the motion preview");
    }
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
    // Use interior pixels and multiple wavelength cycles. Light and BSDF
    // proposals still vary even across a complete wavelength cycle.
    scene.camera.orthographicHalfHeight = 0.1f;
    o.samples = 192;
    o.maxOpaqueBounces = 1;
    o.tonemap = false;
    o.transparentBackground = false;
    for (const auto alpha : {0, 255}) {
        scene.textures[0].rgba[3] = static_cast<uint8_t>(alpha);
        if (!rt::RenderRtScene(scene, o, cpu, reason) ||
            !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason))
            throw std::runtime_error(reason);
        for (const auto* image : {&cpu, &gpu}) {
            for (unsigned c = 0; c < 3; ++c) {
                double mean = 0;
                for (size_t i = c; i < image->size(); i += 4)
                    mean += (*image)[i];
                mean /= o.width * o.height;
                const int expected = alpha ? 137 : 0;
                if (std::abs(mean - expected) > 2)
                    throw std::runtime_error("diffuse emitter coverage " + std::to_string(alpha) +
                                             " mean " + std::to_string(mean));
            }
        }
    }

    // At normal incidence from air into eta=2, R=1/9 and the radiance
    // transmission factor is (1-R)/4. L=0.25 gives exactly 1/12.
    scene.triangles.resize(1);
    scene.triangles[0].normal.fill({0, 0, -1});
    scene.materials[0].transmission = 1.f;
    scene.materials[0].ior = 2.f;
    scene.backgroundColor = {0.25f, 0.25f, 0.25f};
    scene.camera.orthographicHalfHeight = 0.01f;
    o.samples = 384;
    auto checkMean = [&](float linear, const char* label) {
        std::vector<rt::Float3> cpuFilm, gpuFilm;
        if (!rt::RenderRtScene(scene, o, cpu, reason, {}, nullptr, &cpuFilm) ||
            !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason, nullptr, &gpuFilm))
            throw std::runtime_error(reason);
        for (const auto* film : {&cpuFilm, &gpuFilm}) {
            if (film->size() != o.width * o.height)
                throw std::runtime_error("missing linear film");
            for (unsigned c = 0; c < 3; ++c) {
                double mean = 0;
                for (const auto& pixel : *film)
                    mean += pixel[c];
                mean /= film->size();
                if (c == 1)
                    std::printf("%s mean %.6f expected %.6f\n", label, mean, linear);
                if (!std::isfinite(mean) || std::abs(mean - linear) > 0.02 * linear)
                    throw std::runtime_error(std::string(label) + " mean " + std::to_string(mean) +
                                             " expected " + std::to_string(linear));
            }
        }
    };
    checkMean(1.f / 12.f, "air-to-glass radiance");
    {
        const auto savedScene = scene;
        const auto savedOptions = o;
        scene = {};
        scene.useSky = false;
        scene.camera.eye = {0, 0, -2};
        scene.camera.target = {0, 0, 0};
        scene.camera.orthographicHalfHeight = .0001f;
        scene.sky.sunDirection = {0, 0, 1};
        scene.sky.sunColor = {1, 1, 1};
        scene.sky.sunIntensity = 1;
        scene.sky.sunAngularRadius = .01f;
        rt::RtMaterial white, clear, black;
        clear.transmission = clear.ior = 1;
        black.albedo = {};
        scene.materials = {white, clear, black};
        auto quad = [&](float left, float right, float bottom, float top, float z,
                        unsigned material) {
            rt::RtTriangle t;
            t.material = material;
            const rt::Float3 p0{left, bottom, z}, p1{right, bottom, z}, p2{right, top, z},
                p3{left, top, z};
            t.position = {p0, p1, p2};
            scene.triangles.push_back(t);
            t.position = {p0, p2, p3};
            scene.triangles.push_back(t);
        };
        // The camera sees a small diffuse patch through clear glass. Only
        // indirect solar illumination from the facing rectangle reaches it.
        quad(-.003f, .003f, -.003f, .003f, 0, 0);
        quad(-.015f, .015f, -.015f, .015f, -.25f, 1);
        quad(.6f, 1.4f, -.35f, .35f, -1, 0);
        quad(.57f, 1.43f, -.38f, .38f, .4f, 1);
        o = {};
        o.width = o.height = 16;
        o.samples = 1024;
        double projected = 0;
        constexpr int n = 128;
        for (int ix = 0; ix < n; ++ix)
            for (int iy = 0; iy < n; ++iy) {
                double x = .6 + .8 * (ix + .5) / n, y = -.35 + .7 * (iy + .5) / n;
                double r2 = 1 + x * x + y * y;
                projected += .8 * .7 / (n * n * r2 * r2);
            }
        const double pi = std::acos(-1.);
        checkMean(float(projected * (1 + std::cos(scene.sky.sunAngularRadius)) / (2 * pi * pi)),
                  "solar indirect light between two diffuse vertices through glass");
        quad(.25f, .75f, -.2f, .2f, -.5f, 2);
        checkMean(0, "blocked light-subpath connection");

        // The mirror covers exactly half of every pixel. The finite disk
        // has radiance 32. A direct view of the background is black.
        scene.triangles.clear();
        scene.materials[0].smoothness = scene.materials[0].metallic = 1.f;
        scene.camera.orthographicHalfHeight = 8.f;
        scene.sky.sunDirection = {0, 0, -1};
        const double disk = 2 * pi * (1 - std::cos(double(scene.sky.sunAngularRadius)));
        scene.sky.sunIntensity = float(32 * disk);
        // A perspective pixel sees a disk of radius 0.2 pixels in the mirror.
        // Its exact projected area checks the conditional sensor proposal.
        const auto orthoCamera = scene.camera;
        scene.camera.orthographicHalfHeight = 0.f;
        scene.camera.fovYRadians = 2.f * std::atan(2.5f * std::tan(scene.sky.sunAngularRadius));
        o.width = o.height = 1;
        o.samples = 8192;
        quad(-1, 1, -1, 1, 0, 0);
        checkMean(float(32 * pi * .04), "subpixel manifold solar disk in a perspective mirror");
        scene.triangles.clear();
        scene.camera = orthoCamera;
        o.width = 1;
        o.height = 16;
        o.samples = 256;
        quad(-1, 0, -9, 9, 0, 0);
        checkMean(16.f, "half-pixel mirror retains solar radiance");
        // Moving a finite sun beyond the reflected direction removes the glint.
        scene.sky.sunDirection = {std::sin(.04f), 0, -std::cos(.04f)};
        checkMean(0.f, "mirror direction outside the solar disk");
        scene.sky.sunDirection = {0, 0, -1};
        // Place a black occluder behind the camera, covering half of the
        // mirror. The reflected sun now occupies one quarter of each pixel.
        quad(-1, -.25f, -9, 9, -3, 2);
        checkMean(8.f, "subpixel solar visibility in mirror");
        auto glintOptions = o;
        glintOptions.exposure = 1.f / 32.f;
        rt::ReferencePreview cpuView;
        auto copy = scene;
        if (!rt::AdvanceCpuPreview(cpuView, &copy, glintOptions, refined, reason, nullptr) ||
            !rt::AdvanceCpuPreview(cpuView, nullptr, glintOptions, refined, reason, nullptr))
            throw std::runtime_error(reason);
        glintOptions.samples = cpuView.samples;
        if (!rt::RenderRtScene(scene, glintOptions, cpu, reason) || refined != cpu)
            throw std::runtime_error("progressive CPU glint mismatch: " + reason);
        if (!rt::AdvanceGpuPreview(preview, &scene, glintOptions, backend, refined, name, reason,
                                   nullptr) ||
            !rt::AdvanceGpuPreview(preview, nullptr, glintOptions, backend, refined, name, reason,
                                   nullptr))
            throw std::runtime_error(reason);
        glintOptions.samples = preview.samples;
        if (!rt::RenderRtSceneGpu(scene, glintOptions, backend, gpu, name, reason) ||
            refined != gpu)
            throw std::runtime_error("progressive GPU glint mismatch: " + reason);
        quad(-1, 1, -9, 9, -4, 2);
        checkMean(0.f, "fully occluded mirror glint");

        // Aim an orthographic camera at the shared diagonal of a black
        // occluder. Use opposite origins for the two edge tests. Every
        // subpixel ray must be blocked, including hits on the diagonal.
        scene.triangles.clear();
        scene.camera.orthographicHalfHeight = 1.e-6f;
        o.width = o.height = 16;
        o.samples = 8;
        quad(-1, 1, -1, 1, 0, 0);
        quad(-1.7f, 1.7f, -.65f, .65f, -4, 2);
        auto& diagonal = scene.triangles.back().position;
        diagonal = {diagonal[1], diagonal[2], diagonal[0]};
        checkMean(0.f, "no solar leak along a shared triangle edge");
        scene = savedScene;
        o = savedOptions;
    }
    {
        const auto previousScene = scene;
        const auto previousOptions = o;
        scene = {};
        scene.camera.eye = {0, 0, 0};
        scene.camera.target = {0, 0, 1};
        scene.camera.orthographicHalfHeight = .01f;
        scene.useSky = false;
        scene.backgroundColor = {1, 1, 1};
        rt::RtMaterial outer;
        outer.ior = 1;
        outer.transmission = 1;
        outer.albedo = {0, 0, 0};
        outer.extinction = {1, 1, 1};
        auto inner = outer;
        inner.extinction = {};
        scene.materials = {outer, inner};
        auto boundary = [&](float z, bool entering, unsigned material) {
            rt::RtTriangle t;
            t.position = {rt::Float3{-10, -10, z}, rt::Float3{10, -10, z}, rt::Float3{0, 10, z}};
            if (entering)
                std::swap(t.position[0], t.position[1]);
            t.material = material;
            scene.triangles.push_back(t);
        };
        o = {};
        o.width = o.height = 4;
        o.samples = 256;
        boundary(1, true, 0);
        boundary(4, false, 0);
        checkMean(std::exp(-3.f), "single absorbing slab");
        boundary(2, true, 1);
        boundary(3, false, 1);
        checkMean(std::exp(-2.f), "outer absorption resumes after nested clear slab");
        scene.camera.eye[2] = 2.5f;
        scene.camera.target[2] = 5.f;
        checkMean(std::exp(-1.f), "camera inside nested clear slab");
        scene.camera.eye[2] = 0;
        scene.camera.target[2] = 1;
        boundary(2.25f, true, 0);
        boundary(2.75f, false, 0);
        checkMean(std::exp(-2.5f), "three nested slabs");
        scene.triangles.resize(4);
        scene.camera.eye[2] = 2.5f;
        scene.camera.target[2] = 5.f;
        scene.backgroundColor = {};
        scene.materials[0].extinction = {};
        scene.materials[0].ior = 1.3f;
        scene.materials[1].ior = 1.6f;
        rt::RtMaterial emitter;
        emitter.emission = {1, 1, 1};
        scene.materials.push_back(emitter);
        boundary(3.5f, true, 2);
        o.maxTransparentBounces = 1;
        const float eta = 1.3f / 1.6f;
        const float reflection = (1.f - eta) / (1.f + eta);
        checkMean((1.f - reflection * reflection) / (eta * eta),
                  "radiance from inner dielectric into outer dielectric");
        scene.camera.eye[2] = 0;
        scene.camera.target[2] = 1;
        scene.backgroundColor = {1, 1, 1};
        scene.materials = {inner, outer};
        scene.triangles.clear();
        o.maxTransparentBounces = UINT32_MAX;
        // A enters, B enters, A exits while B is still active. B absorbs
        // throughout [2,4], even after crossing A's back face at 3.
        boundary(1, true, 0);
        boundary(2, true, 1);
        boundary(3, false, 0);
        boundary(4, false, 1);
        checkMean(std::exp(-2.f), "overlapping dielectric volumes");
        scene.triangles.clear();
        // Travel from air through an index-matched sheet, then encounter
        // unpaired back faces in air. No crossing can increase radiance.
        scene.materials[1].ior = 1.729f;
        scene.materials[1].extinction = {};
        boundary(1, true, 0);
        boundary(2, false, 0);
        for (unsigned i = 0; i < 6; ++i)
            boundary(3.f + i, false, 1);
        checkMean(1.f, "unpaired exits after returning to air");
        scene = previousScene;
        o = previousOptions;
    }
#ifdef MDS_EXPECT_HERO
    // The split estimate must approach the same analytic energy as dispersion vanishes.
    scene.materials[0].abbeNumber = 1e7f;
    checkMean(1.f / 12.f, "weak dispersion air-to-glass radiance");
    // Isolate wavelength noise: every path through lossless, constant-IOR
    // glass sees exactly the same neutral radiance, even on reflection.
    scene.camera.orthographicHalfHeight = 0.01f;
    o.samples = 1;
    for (float ior : {1.f, 1.0001f}) {
        // A nearly index-matched dispersive interface has the same neutral target.
        scene.materials[0].ior = ior;
        scene.materials[0].abbeNumber = 58.f;
        if (!rt::RenderRtScene(scene, o, cpu, reason) ||
            !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason))
            throw std::runtime_error(reason);
        for (const auto* image : {&cpu, &gpu}) {
            double squaredChroma = 0;
            for (size_t i = 0; i < image->size(); i += 4) {
                const int rg = (*image)[i] - (*image)[i + 1];
                const int bg = (*image)[i + 2] - (*image)[i + 1];
                squaredChroma += rg * rg + bg * bg;
            }
            const double rms = std::sqrt(squaredChroma / (2 * o.width * o.height));
            if (rms > 1)
                throw std::runtime_error("excess single-packet chroma noise: " +
                                         std::to_string(rms));
        }
    }
#endif
    // View the exit of a unit-thickness absorbing sheet from the inside.
    // All camera samples see the same distance and the same incident light.
    // RGB Beer-Lambert and quadrature of the reconstructed spectra differ.
    scene.triangles[0].normal.fill({0, 0, 1});
    scene.camera.eye = {0, 0, -1};
    scene.camera.orthographicHalfHeight = 0.01f;
    scene.materials[0].ior = 1.f;
    scene.materials[0].extinction = {2, 2, 2};
    scene.materials[0].albedo = {0.1f, 1.f, 0.25f};
    scene.backgroundColor = {1.f, 0.4f, 0.2f};
    o.width = o.height = 8;
    o.samples = 768;
    if (!rt::RenderRtScene(scene, o, cpu, reason) ||
        !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason))
        throw std::runtime_error(reason);
#ifdef MDS_EXPECT_RGB
    // The RGB diagnostic integrates Beer-Lambert attenuation in ACEScg, so its
    // bytes differ from the spectral path and from the former sRGB working
    // space. CPU and GPU use the same conversion.
    const int sheet[] = {111, 170, 36};
#else
    const int sheet[] = {117, 166, 49};
#endif
    for (const auto* image : {&cpu, &gpu}) {
        std::printf("glass sheet");
        for (unsigned c = 0; c < 3; ++c) {
            double mean = 0;
            for (size_t i = c; i < image->size(); i += 4)
                mean += (*image)[i];
            mean /= o.width * o.height;
            std::printf(" %.2f", mean);
            if (std::abs(mean - sheet[c]) > 3)
                throw std::runtime_error("wavelength-integrated glass transmittance");
        }
        std::printf("\n");
    }
    // An oblique interface projects different wavelengths onto opposite sides
    // of a sharp emitter edge. A non-dispersive medium keeps the edge neutral.
    scene.backgroundColor = {};
    scene.camera.orthographicHalfHeight = 0.0001f;
    scene.materials[0].ior = 1.5f;
    scene.materials[0].abbeNumber = 20.f;
    scene.materials[0].extinction = {};
    scene.triangles[0].normal.fill({0.6f, 0.f, -0.8f});
    for (auto& p : scene.triangles[0].position)
        p[2] = 0.75f * p[0];
    rt::RtTriangle edge;
    edge.material = 1;
    edge.position = {rt::Float3{-1.18f, -10, 5}, rt::Float3{-1.18f, 10, 5}, rt::Float3{-10, 0, 5}};
    scene.triangles.push_back(edge);
    scene.materials[1].emission = {0.5f, 0.5f, 0.5f};
    o.maxOpaqueBounces = 0;
    if (!rt::RenderRtScene(scene, o, cpu, reason) ||
        !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason))
        throw std::runtime_error(reason);
    for (const auto* image : {&cpu, &gpu}) {
        const int blueMinusRed = (*image)[2] - (*image)[0];
#ifdef MDS_EXPECT_RGB
        if (blueMinusRed != 0)
#else
        if (blueMinusRed < 30)
#endif
            throw std::runtime_error("dispersive refraction at the emitter edge");
    }

    // Average over independent pixel scrambles as well as wavelength cycles.
    o.width = o.height = 24;
    // Normal incidence on an alpha=1 white GGX conductor under a constant
    // environment integrates to 1-ln(2) with separable Smith masking.
    scene.triangles.resize(1);
    scene.triangles[0].position = {rt::Float3{-1, -1, 0}, rt::Float3{1, -1, 0},
                                   rt::Float3{0, 1, 0}};
    scene.triangles[0].normal.fill({0, 0, -1});
    scene.materials[0] = {};
    scene.materials[0].metallic = 1.f;
    scene.backgroundColor = {0.5f, 0.5f, 0.5f};
    o.maxOpaqueBounces = UINT32_MAX;
    checkMean(0.5f * (1.f - std::log(2.f)), "GGX white furnace");

    // Independent 96x96 Gauss-Legendre integration of the Walter GGX BTDF
    // over a unit-radiance 2x2 square two units behind an air/glass interface.
    scene.materials[0] = {};
    scene.materials[0].transmission = 1;
    scene.materials[0].ior = 1.5f;
    scene.materials[0].roughness = std::sqrt(.5f);
    scene.backgroundColor = {};
    scene.areaLights = {{{-1, -1, 2}, {2, 0, 0}, {0, 2, 0}, {1, 1, 1}, {0, 0, -1}, false}};
    checkMean(.40360913f, "rough dielectric emitter MIS");
    scene.areaLights.clear();

    scene.triangles.clear();
    scene.useSky = true;
    scene.environments = {{1, 1, {40, 40, 40}}};
    scene.sky.environmentTexture = 0;
    o.exposure = .01f;
    checkMean(40.f, "unclipped HDR environment");

    // Every point in a closed, uniformly emitting Lambertian box solves
    // L = Le + rho*L. This includes paths beyond the old fixed depth.
    scene = {};
    scene.camera.eye = {0, 0, 0};
    scene.camera.target = {0, 0, 1};
    scene.useSky = false;
    scene.materials.resize(1);
    scene.materials[0].albedo = {.8f, .8f, .8f};
    scene.materials[0].emission = {.05f, .05f, .05f};
    for (int axis = 0; axis < 3; ++axis) {
        for (float side : {-1.f, 1.f}) {
            std::array<rt::Float3, 4> p{};
            for (unsigned i = 0; i < 4; ++i) {
                p[i][axis] = side;
                p[i][(axis + 1) % 3] = (i == 1 || i == 2) ? 1.f : -1.f;
                p[i][(axis + 2) % 3] = i >= 2 ? 1.f : -1.f;
            }
            rt::RtTriangle face;
            face.position = {p[0], p[1], p[2]};
            scene.triangles.push_back(face);
            face.position = {p[0], p[2], p[3]};
            scene.triangles.push_back(face);
        }
    }
    o.exposure = 1.f;
    checkMean(.25f, "infinite diffuse interreflection");

    // Isolate direct illumination. A fully opaque insert between the two
    // faces of the pane must block both glass-shadow comparison modes.
    scene = {};
    scene.camera.eye = {0, 0, -3};
    scene.camera.target = {0, 0, 0};
    scene.camera.orthographicHalfHeight = .001f;
    scene.useSky = false;
    const float c = std::sqrt(.5f);
    scene.sky.sunDirection = {c, 0, -c};
    scene.sky.sunColor = {1, 1, 1};
    scene.sky.sunIntensity = 1;
    scene.sky.sunAngularRadius = 0;
    scene.materials.resize(3);
    scene.materials[1].transmission = 1;
    scene.materials[2].albedo = {0, 0, 0};
    rt::RtTriangle receiver;
    receiver.position = {rt::Float3{-1, -1, 0}, rt::Float3{0, 1, 0}, rt::Float3{1, -1, 0}};
    scene.triangles.push_back(receiver);
    auto layer = [&](float depth, bool back, unsigned material) {
        rt::RtTriangle face;
        face.material = material;
        // A large triangle centered on the shadow ray, outside the camera view.
        face.position = {rt::Float3{c * (depth - 2), -2, -c * (depth + 2)},
                         rt::Float3{c * (depth + 2), -2, -c * (depth - 2)},
                         rt::Float3{c * depth, 2, -c * depth}};
        face.normal.fill(back ? rt::Float3{c, 0, -c} : rt::Float3{-c, 0, c});
        scene.triangles.push_back(face);
    };
    o.width = o.height = 4;
    o.samples = 384;
    o.maxOpaqueBounces = 1;
    o.maxTransparentBounces = 0;
    const float direct = c / 3.14159265f;
    checkMean(direct, "unobstructed directional light");
    layer(5, false, 2);
    scene.materials[2].opacity = 0.f;
    checkMean(direct, "zero-coverage material on shadow ray");
    scene.materials[2].opacity = 1.f;
    scene.textures.push_back({1, 1, {255, 255, 255, 0}});
    scene.materials[2].texture = 0;
    checkMean(direct, "zero-coverage texel on shadow ray");
    scene.textures.clear();
    scene.materials[2].texture = -1;
    scene.triangles.pop_back();
    layer(5, false, 1);
    layer(7, true, 1);
    checkMean(0, "glass requires a transport event");
    o.legacyGlassShadows = true;
    checkMean(direct, "straight glass shadow diagnostic");
    o.legacyGlassShadows = false;
    o.refractedGlassShadows = true;
    checkMean(direct * .96f * .96f, "Fresnel glass shadow diagnostic");
    layer(6, false, 2);
    checkMean(0, "opaque insert in Fresnel diagnostic");
    o.refractedGlassShadows = false;
    o.legacyGlassShadows = true;
    checkMean(0, "opaque insert in straight diagnostic");
    o.legacyGlassShadows = false;
    checkMean(0, "opaque insert in reference transport");
    // The only illumination now reaches the receiver through two index-matched
    // panes. The cosine averaged over a uniform solar disk is known exactly.
    scene.sky.sunAngularRadius = .01f;
    scene.materials[1].ior = 1.f;
    o.maxTransparentBounces = 2;
    o.width = o.height = 16;
    checkMean(0, "opaque insert in specular solar connection");
    scene.triangles.pop_back();
    checkMean(direct * .5f * (1.f + std::cos(scene.sky.sunAngularRadius)),
              "finite solar disk through two interfaces");
    // Index matching keeps the analytic radiance even when authored normals
    // vary over the triangle and trigger the curved-interface proposal.
    const auto flatNormals = scene.triangles[1].normal;
    scene.triangles[1].normal[0][1] += .12f;
    scene.triangles[1].normal[1][1] -= .12f;
    checkMean(direct * .5f * (1.f + std::cos(scene.sky.sunAngularRadius)),
              "finite solar disk through smooth index-matched glass");
    // Split the illuminated face down the center of the solar disk. Both
    // pilot beams cover the same directions across this smooth edge.
    const auto smoothFace = scene.triangles[1];
    auto rightHalf = smoothFace;
    const rt::Float3 mid{5 * c, -2, -5 * c};
    scene.triangles[1].position[1] = rightHalf.position[0] = mid;
    scene.triangles[1].normal[1] = rightHalf.normal[0] = flatNormals[0];
    scene.triangles.push_back(rightHalf);
    checkMean(direct * .5f * (1.f + std::cos(scene.sky.sunAngularRadius)),
              "overlapping solar beams across a smooth edge");
    layer(6, false, 2);
    checkMean(0, "blocked solar beams across a smooth edge");
    scene.triangles.resize(3);
    scene.triangles[1] = smoothFace;
    // With unrestricted transport these paths are launched from the sun.
    // The analytic irradiance must survive the change of sampling direction.
    const auto bounded = o;
    o.width = o.height = 48;
    o.samples = 1024;
    o.maxOpaqueBounces = o.maxTransparentBounces = UINT32_MAX;
    scene.camera.orthographicHalfHeight = .24f;
    checkMean(direct * .5f * (1.f + std::cos(scene.sky.sunAngularRadius)),
              "solar particle flux through index-matched panes");
    // View the same receiver through a second slab that lies outside the sun
    // beam. Its index matches air, so the reference radiance stays analytic
    // even though both the camera and the light paths now cross glass.
    const auto lightSideFaces = scene.triangles.size();
    for (float z : {-2.1f, -2.f}) {
        rt::RtTriangle face;
        face.material = 1;
        face.position = {rt::Float3{-.9f, -.9f, z}, rt::Float3{0, .9f, z},
                         rt::Float3{.9f, -.9f, z}};
        if (z == -2.f)
            std::swap(face.position[0], face.position[2]);
        scene.triangles.push_back(face);
    }
    checkMean(direct * .5f * (1.f + std::cos(scene.sky.sunAngularRadius)),
              "solar caustic seen through camera-side glass");
    layer(6, false, 2);
    checkMean(0, "blocked solar caustic seen through camera-side glass");
    scene.triangles.pop_back();
    // Exercise the second and third packed rows, then exceed the catalogue capacity.
    for (float depth : {5.25f, 5.5f, 6.f, 6.5f})
        layer(depth, depth == 5.5f || depth == 6.5f, 1);
    checkMean(direct * .5f * (1.f + std::cos(scene.sky.sunAngularRadius)),
              "solar connection through six optical interfaces");
    const auto transmissionScene = scene;
    for (float depth : {5.6f, 5.8f, 6.6f, 6.8f})
        layer(depth, depth == 5.8f || depth == 6.8f, 1);
    checkMean(direct * .5f * (1.f + std::cos(scene.sky.sunAngularRadius)),
              "solar connection through ten optical interfaces");
    for (float depth : {6.1f, 6.2f})
        layer(depth, depth == 6.2f, 1);
    checkMean(direct * .5f * (1.f + std::cos(scene.sky.sunAngularRadius)),
              "solar connection through twelve optical interfaces");
    layer(6.3f, false, 2);
    checkMean(0, "blocked solar connection through twelve optical interfaces");
    scene.triangles.pop_back();
    for (float depth : {6.3f, 6.4f})
        layer(depth, depth == 6.4f, 1);
    checkMean(direct * .5f * (1.f + std::cos(scene.sky.sunAngularRadius)),
              "directional guide through fourteen optical interfaces");
    // Turn the incident beam at a mirror. Its direction at the diffuse
    // receiver differs from its direction at the sun, while the mirror
    // preserves both solid angle and radiance.
    scene.triangles.erase(scene.triangles.begin() + 1, scene.triangles.begin() + lightSideFaces);
    scene.triangles.resize(3); // receiver and the two camera-side interfaces
    scene.sky.sunDirection = {0, c, c};
    rt::RtMaterial mirror;
    mirror.albedo.fill(1.f);
    mirror.smoothness = mirror.metallic = 1.f;
    rt::RtTriangle facet;
    facet.material = unsigned(scene.materials.size());
    scene.materials.push_back(mirror);
    const auto onMirror = [c](float u, float v) -> rt::Float3 {
        float d = v / std::sqrt(3.f);
        return {5.f * c + u * c + d, u * c - d, -5.f * c + d};
    };
    facet.position = {onMirror(-2, -1), onMirror(2, -1), onMirror(0, 2)};
    scene.triangles.push_back(facet);
    checkMean(direct * .5f * (1.f + std::cos(scene.sky.sunAngularRadius)),
              "mirror redirects finite solar disk behind camera-side glass");
    {
        // For a 30-degree authored mirror normal and a sun at 45 degrees,
        // both camera directions reach the same sun. The +15-degree branch
        // uses the authored normal. The -45-degree branch uses the geometric
        // fallback because its authored reflection would enter the triangle.
        scene.triangles.clear();
        scene.sky.sunDirection = {c, 0, c};
        scene.sky.sunAngularRadius = .015f;
        auto patch = [&](float x, float z, float r, unsigned material, rt::Float3 normal) {
            rt::RtTriangle face;
            face.material = material;
            face.normal.fill(normal);
            const rt::Float3 corners[] = {
                {x - r, -r, z}, {x + r, -r, z}, {x + r, r, z}, {x - r, r, z}};
            face.position = {corners[0], corners[1], corners[2]};
            scene.triangles.push_back(face);
            face.position = {corners[0], corners[2], corners[3]};
            scene.triangles.push_back(face);
        };
        patch(0, 0, .2f, facet.material, {.5f, 0, std::sqrt(.75f)});
        scene.camera.orthographicHalfHeight = .065f;
        for (float x : {-1.f, 2.f - std::sqrt(3.f)}) {
            scene.triangles.resize(2);
            patch(x, 1, .08f, 0, {0, 0, 1});
            scene.camera.eye = {x, 0, .5f};
            scene.camera.target = {x, 0, 1};
            const float cosine = 1.f / std::sqrt(1.f + x * x);
            const float irradiance = cosine * .5f * (1.f + std::cos(scene.sky.sunAngularRadius));
            checkMean(irradiance / 3.14159265f,
                      x < 0.f ? "geometric preimage of mirror" : "authored preimage of mirror");
        }
    }
    scene = transmissionScene;
    scene.triangles.resize(lightSideFaces);
    o = bounded;
    scene.camera.orthographicHalfHeight = .001f;
    scene.triangles[1].normal = flatNormals;
    o.maxTransparentBounces = 1;
    checkMean(0, "specular solar connection respects depth limit");

    // At normal incidence a single dielectric expands the apparent solar
    // solid angle by n^2, compensating the radiance-mode 1/n^2. Only the
    // Fresnel transmission remains (up to terms of order diskRadius^2).
    scene.triangles.resize(2);
    scene.materials[1].ior = 1.5f;
    checkMean(.96f * direct, "refractive solar solid-angle Jacobian");
    layer(7, true, 1);
    o.maxTransparentBounces = 2;
    checkMean(.96f * .96f * direct, "lossless solar slab Fresnel factors");

    // Emitter sampling uses winding for the luminous side. Direct hits must
    // agree even when an imported mesh supplies reversed shading normals.
    scene.triangles.resize(1);
    scene.triangles[0].normal.fill({0, 0, 1});
    scene.materials[0].oneSidedEmission = true;
    scene.materials[0].emission = {.4f, .4f, .4f};
    o.maxOpaqueBounces = 0;
    checkMean(.4f, "one-sided emitter front");
    scene.camera.eye = {0, 0, 3};
    checkMean(0, "one-sided emitter back");

    // Check the exact Fresnel terminal sum for a small sun, then two finite
    // area emitters. A depth-zero emitter reached by the continued glass
    // path must contribute exactly once.
    scene.materials[0] = {};
    scene.materials[0].transmission = 1;
    scene.materials[0].ior = 1.5f;
    scene.sky.sunDirection = {0, 0, 1};
    scene.sky.sunAngularRadius = .01f;
    scene.sky.sunIntensity = .02f;
    o.width = o.height = 16;
    o.maxTransparentBounces = 2;
    o.samples = 192;
    float halfSine = std::sin(.5f * scene.sky.sunAngularRadius);
    checkMean(.04f * .02f / (4.f * 3.14159265f * halfSine * halfSine),
              "dielectric reflected solar disk");
    o.samples = 1;
    std::vector<rt::Float3> cpuFilm, gpuFilm;
    if (!rt::RenderRtScene(scene, o, cpu, reason, {}, nullptr, &cpuFilm) ||
        !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason, nullptr, &gpuFilm))
        throw std::runtime_error(reason);
    for (const auto* film : {&cpuFilm, &gpuFilm}) {
        unsigned lit = 0;
        for (const auto& pixel : *film)
            lit += pixel[0] > 0.f || pixel[1] > 0.f || pixel[2] > 0.f;
        if (lit < .9f * film->size())
            throw std::runtime_error("single-sample solar reflection lost Fresnel energy");
    }
    // A high-radiance mirror image extends to the edge of an incomplete film
    // block. The black mask covers exactly the left half of the sensor.
    {
        auto masked = scene;
        masked.sky.sunIntensity = .2f;
        masked.camera.orthographicHalfHeight = .16f;
        rt::RtTriangle mask;
        mask.material = 2;
        mask.position = {rt::Float3{0, -1, 1}, rt::Float3{1, -1, 1}, rt::Float3{1, 1, 1}};
        masked.triangles.push_back(mask);
        mask.position = {rt::Float3{0, -1, 1}, rt::Float3{1, 1, 1}, rt::Float3{0, 1, 1}};
        masked.triangles.push_back(mask);
        auto opts = o;
        opts.width = 14;
        opts.height = 9;
        opts.samples = 192;
        opts.maxOpaqueBounces = opts.maxTransparentBounces = UINT32_MAX;
        if (!rt::RenderRtScene(masked, opts, cpu, reason, {}, nullptr, &cpuFilm) ||
            !rt::RenderRtSceneGpu(masked, opts, backend, gpu, name, reason, nullptr, &gpuFilm))
            throw std::runtime_error(reason);
        const float expected =
            .04f * masked.sky.sunIntensity / (4.f * 3.14159265f * halfSine * halfSine);
        for (const auto* film : {&cpuFilm, &gpuFilm}) {
            double sum = 0;
            for (size_t i = 0; i < film->size(); ++i) {
                const auto& rgb = (*film)[i];
                if (i % opts.width < opts.width / 2 && (rgb[0] != 0 || rgb[1] != 0 || rgb[2] != 0))
                    throw std::runtime_error("solar tail crossed an opaque camera mask");
                sum += rgb[1];
            }
            if (std::abs(2.0 * sum / film->size() - expected) > .02 * expected)
                throw std::runtime_error("solar tail lost flux at the film boundary");
        }
    }
    o.samples = 192;
    scene.sky.sunIntensity = 0;
    for (float z : {4.f, -4.f}) {
        auto face = scene.triangles[0];
        for (auto& p : face.position)
            p[2] = z;
        face.material = unsigned(scene.materials.size());
        rt::RtMaterial emitter;
        emitter.emission.fill(z > 0 ? 2.f : .375f);
        scene.materials.push_back(emitter);
        scene.triangles.push_back(face);
    }
    checkMean(.04f * 2.f + .96f * .375f / 2.25f, "two finite emitters through glass");

    // Index-matched panes in front of the receiver preserve a constant white furnace.
    scene.triangles.resize(1);
    scene.materials.resize(1);
    scene.materials[0] = {};
    scene.materials[0].albedo.fill(.5f);
    scene.backgroundColor.fill(1.f);
    // The sun is below the receiver, enabling the guide without illuminating it.
    scene.sky.sunDirection = {0, 0, -1};
    scene.sky.sunIntensity = .02f;
    o.maxOpaqueBounces = 1;
    o.maxTransparentBounces = UINT32_MAX;
    o.samples = 512;
    for (float x : {.34f, .43f}) {
        auto face = scene.triangles[0];
        for (auto& p : face.position) {
            p[0] = .3f * p[0] + x;
            p[1] *= .3f;
            p[2] = 1.f;
        }
        face.material = unsigned(scene.materials.size());
        rt::RtMaterial guide;
        guide.transmission = 1;
        guide.ior = 1;
        scene.materials.push_back(guide);
        scene.triangles.push_back(face);
    }
    checkMean(.5f, "index-matched panes in a white furnace");
    // A parallel camera sees a tiny patch on the right half of this pane.
    // Its interpolated normal bends the ray left onto an emitter at z=8.
    // The same geometry with flat normals sends it past the emitter's edge.
    scene = {};
    scene.useSky = false;
    scene.camera.eye = {.4f, 0, -3};
    scene.camera.target = {.4f, 0, 0};
    scene.camera.orthographicHalfHeight = .001f;
    scene.materials.resize(2);
    scene.materials[0].transmission = 1;
    scene.materials[0].ior = 1.5f;
    scene.materials[1].emission.fill(.4f);
    rt::RtTriangle pane;
    pane.position = {rt::Float3{-2, -2, 0}, rt::Float3{2, -2, 0}, rt::Float3{0, 2, 0}};
    pane.normal = {rt::Float3{-.5f, 0, -.8660254f}, rt::Float3{.5f, 0, -.8660254f},
                   rt::Float3{0, 0, -1}};
    scene.triangles.push_back(pane);
    rt::RtTriangle target;
    target.material = 1;
    target.position = {rt::Float3{.25f, -3, 8}, rt::Float3{.25f, 3, 8}, rt::Float3{-4, 0, 8}};
    scene.triangles.push_back(target);
    o.maxOpaqueBounces = 0;
    checkMean(.4f * .96f / 2.25f, "smooth dielectric reaches off-axis emitter");
    scene.triangles.front().normal.fill({0, 0, -1});
    checkMean(0.f, "flat dielectric misses off-axis emitter");

    // Index-matched, lossless interfaces in a constant environment should add
    // no per-sample noise. Compare the same wavelengths through one and twelve.
    scene.triangles.resize(1);
    scene.materials[0].ior = 1.f;
    scene.backgroundColor.fill(1.f);
    scene.sky.sunIntensity = 0.f;
    o.samples = 1;
    o.maxTransparentBounces = UINT32_MAX;
    auto renderPanes = [&] {
        if (!rt::RenderRtScene(scene, o, cpu, reason, {}, nullptr, &cpuFilm) ||
            !rt::RenderRtSceneGpu(scene, o, backend, gpu, name, reason, nullptr, &gpuFilm))
            throw std::runtime_error(reason);
    };
    renderPanes();
    auto oneCpu = cpuFilm, oneGpu = gpuFilm;
    for (unsigned i = 1; i < 12; ++i) {
        auto layer = scene.triangles.front();
        for (auto& p : layer.position)
            p[2] += float(i);
        scene.triangles.push_back(layer);
    }
    renderPanes();
    for (size_t i = 0; i < oneCpu.size(); ++i) {
        for (unsigned c = 0; c < 3; ++c) {
            if (!(std::abs(oneCpu[i][c] - cpuFilm[i][c]) < 1.e-4f &&
                  std::abs(oneGpu[i][c] - gpuFilm[i][c]) < 1.e-4f))
                throw std::runtime_error("unnecessary variance through lossless interfaces");
        }
    }

    // Shading normals are the barycentric blend of the authored vertex normals,
    // never the geometric face normal. The view sits on the corner of a large
    // triangle whose normals fan away from its winding, so the predicted mean
    // radiance is ~0.32 where the face normal would give cos45 = 0.225.
    {
        scene = {};
        scene.camera.eye = {-16, -16, -3};
        scene.camera.target = {-16, -16, 0};
        scene.camera.orthographicHalfHeight = 1;
        scene.useSky = false;
        scene.sky.sunDirection = {-1, 0, -1};
        scene.sky.sunColor = {1, 1, 1};
        scene.sky.sunIntensity = 1;
        scene.sky.sunAngularRadius = 0;
        scene.materials.resize(1);
        rt::RtTriangle fan;
        fan.position = {rt::Float3{-20, -20, 0}, rt::Float3{20, -20, 0}, rt::Float3{0, 20, 0}};
        fan.normal = {rt::Float3{-1, 0, -1}, rt::Float3{0.8f, 0, -1}, rt::Float3{0, 0, -1}};
        scene.triangles = {fan};
        o.width = o.height = 16;
        o.samples = 192;
        o.maxOpaqueBounces = 1;
        o.tonemap = false;
        o.exposure = 1;
        o.transparentBackground = false;
        const double cosine = std::sqrt(.5);
        double predicted = 0;
        for (unsigned y = 0; y < o.height; ++y) {
            for (unsigned x = 0; x < o.width; ++x) {
                const double wx = -16 + ((x + .5) / o.width * 2 - 1);
                const double wy = -16 + (1 - (y + .5) / o.height * 2);
                const double v = (wy + 20) / 40;
                const double u = (wx + 20 - 20 * v) / 40;
                const double w = 1 - u - v;
                double n[3]{};
                for (unsigned k = 0; k < 3; ++k) {
                    const double weight = k == 0 ? w : (k == 1 ? u : v);
                    for (unsigned c = 0; c < 3; ++c)
                        n[c] += weight * fan.normal[k][c];
                }
                const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                const double cos =
                    std::max(0.0, (-n[0] - n[2]) / length * cosine); // N . normalize(-1,0,-1)
                predicted += cos / 3.14159265358979 / (o.width * o.height);
            }
        }
        checkMean(float(predicted), "interpolated shading normal");

        // The same tilted normals face this light, but it is behind the plane.
        scene.sky.sunDirection = {-1, 0, .1f};
        checkMean(0.f, "opaque shading normal rejects light behind the triangle");
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    // A missing adapter or a backend this build cannot drive is a skip, not a
    // failure; real pixel mismatches stay red.
    const std::string message = e.what();
    for (const char* unavailable :
         {"requires a hardware", "unavailable", "not supported", "not built"}) {
        if (message.find(unavailable) != std::string::npos)
            return 77;
    }
    return 1;
}
