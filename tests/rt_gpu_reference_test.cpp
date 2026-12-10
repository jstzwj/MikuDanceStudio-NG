#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include <cmath>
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
    const int sheet[] = {113, 170, 60};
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
    return 1;
}
