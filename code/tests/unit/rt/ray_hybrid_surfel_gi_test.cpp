// M2 SurfelGI + GI SVGF Cornell-Box GPU Tests (D3D11 + D3D12 + Vulkan)
//
// Validates:
//   1. RayConfig SurfelGI keys parse / clamp / serialize round-trip.
//   2. Full BuildRayPipelineGraph execution with user-layer SurfelGI RenderGraphPasses
//      (Allocate -> Resolve -> Trace -> Sample -> GI SVGF Temporal -> GI SVGF À-trous)
//      feeding RayDeferredOpaquePass (Tex9) alongside RT Shadow & RTAO.
//   3. Genuine Cornell-Box color bleeding: white back wall near red wall receives
//      red-dominant GI irradiance & final RGBA8 tint; near green wall receives
//      green-dominant GI irradiance & final RGBA8 tint.
//   4. Recursive multi-bounce energy growth across frames (frame 5 > frame 0,
//      strictly finite and energy-stable).
//   5. GI SVGF spatial variance reduction vs raw surfel gathering.

#include "mikudancestudio/ray_hybrid_passes.hpp"
#include "ray_ab_test_common.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;
using namespace mikudancestudio::ray::test_util;

namespace {

int Fail(const char* label, int line, const char* what, const std::string& reason = {}) {
    std::printf("ray_hybrid_surfel_gi[%s] FAILED at line %d: %s%s%s\n", label, line, what,
                reason.empty() ? "" : " : ", reason.c_str());
    return line;
}

#define CHECK(label, expr)                                                                         \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(label, __LINE__, #expr, reason);                                           \
    } while (false)

int TestSurfelConfigRoundTrip() {
    std::string reason;
    const char* text = R"(
hybrid_rt_enabled = true
hybrid_surfel_gi = true
hybrid_surfel_cell_size = 0.42
hybrid_surfel_rays_per_surfel = 10
hybrid_surfel_ray_budget = 311
hybrid_surfel_ray_guiding = true
hybrid_surfel_gi_intensity = 1.35
hybrid_surfel_max_radiance = 18.0
)";
    RayConfig parsed;
    std::string warn;
    CHECK("config", ParseRayConfigText(text, parsed, &warn));
    CHECK("config", warn.empty());
    CHECK("config", parsed.hybridSurfelGi);
    CHECK("config", std::fabs(parsed.hybridSurfelCellSize - 0.42f) < 1e-4f);
    CHECK("config", parsed.hybridSurfelRaysPerSurfel == 10u);
    CHECK("config", parsed.hybridSurfelRayBudget == 311u && parsed.hybridSurfelRayGuiding);
    CHECK("config", std::fabs(parsed.hybridSurfelGiIntensity - 1.35f) < 1e-4f);
    CHECK("config", std::fabs(parsed.hybridSurfelMaxRadiance - 18.0f) < 1e-4f);

    const std::string serialized = SerializeRayConfigText(parsed);
    RayConfig reparsed;
    CHECK("config", ParseRayConfigText(serialized, reparsed, &warn));
    CHECK("config", warn.empty());
    CHECK("config", reparsed.hybridSurfelGi == parsed.hybridSurfelGi);
    CHECK("config", reparsed.hybridSurfelRaysPerSurfel == parsed.hybridSurfelRaysPerSurfel);
    CHECK("config", reparsed.hybridSurfelRayBudget == 311u && reparsed.hybridSurfelRayGuiding);
    CHECK("config", std::fabs(reparsed.hybridSurfelCellSize - parsed.hybridSurfelCellSize) < 1e-3f);
    std::printf("ray_hybrid_surfel_gi[config]: PASS\n");
    return 0;
}

// Create an arbitrary oriented world-space quad (origin + uAxis + vAxis, normal n).
CpuMesh MakeOrientedQuad(std::array<float, 3> p00, std::array<float, 3> p10,
                         std::array<float, 3> p11, std::array<float, 3> p01,
                         std::array<float, 3> normal) {
    CpuMesh m;
    m.vertices = {
        {p00[0], p00[1], p00[2], normal[0], normal[1], normal[2], 0.0f, 1.0f},
        {p10[0], p10[1], p10[2], normal[0], normal[1], normal[2], 1.0f, 1.0f},
        {p11[0], p11[1], p11[2], normal[0], normal[1], normal[2], 1.0f, 0.0f},
        {p01[0], p01[1], p01[2], normal[0], normal[1], normal[2], 0.0f, 0.0f},
    };
    m.indices = {0, 2, 1, 0, 3, 2};
    return m;
}

void AppendMeshWithMaterial(const CpuMesh& cpu, std::uint32_t matIdx, RayPTMesh& dst) {
    const std::uint32_t base = static_cast<std::uint32_t>(dst.positions.size() / 3u);
    for (const auto& v : cpu.vertices) {
        dst.positions.push_back(v.px);
        dst.positions.push_back(v.py);
        dst.positions.push_back(v.pz);
        dst.normals.push_back(v.nx);
        dst.normals.push_back(v.ny);
        dst.normals.push_back(v.nz);
        dst.uvs.push_back(v.u);
        dst.uvs.push_back(v.v);
    }
    for (std::size_t i = 0; i + 2u < cpu.indices.size(); i += 3u) {
        dst.indices.push_back(base + cpu.indices[i + 0u]);
        dst.indices.push_back(base + cpu.indices[i + 1u]);
        dst.indices.push_back(base + cpu.indices[i + 2u]);
        dst.triangleMaterial.push_back(matIdx);
    }
}

bool ProjectWorldToPixel(const std::array<float, 3>& worldPos, const RayCameraParams& cam,
                         std::uint32_t width, std::uint32_t height, int& outX, int& outY) {
    const auto vp = RayMultiplyMatrix(cam.view, cam.proj);
    const float cx =
        worldPos[0] * vp.m[0] + worldPos[1] * vp.m[4] + worldPos[2] * vp.m[8] + vp.m[12];
    const float cy =
        worldPos[0] * vp.m[1] + worldPos[1] * vp.m[5] + worldPos[2] * vp.m[9] + vp.m[13];
    const float cw =
        worldPos[0] * vp.m[3] + worldPos[1] * vp.m[7] + worldPos[2] * vp.m[11] + vp.m[15];
    if (cw <= 1e-4f)
        return false;
    const float u = (cx / cw) * 0.5f + 0.5f;
    const float v = 0.5f - (cy / cw) * 0.5f;
    outX = static_cast<int>(std::floor(u * float(width)));
    outY = static_cast<int>(std::floor(v * float(height)));
    return outX >= 2 && outY >= 2 && outX < int(width) - 2 && outY < int(height) - 2;
}

std::array<float, 3> PatchMeanRgb(const std::vector<float>& rgba, std::uint32_t width, int cx,
                                  int cy, int radius) {
    std::array<float, 3> sum{0.0f, 0.0f, 0.0f};
    int count = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const std::size_t idx = (std::size_t(cy + dy) * width + std::size_t(cx + dx)) * 4u;
            sum[0] += rgba[idx + 0u];
            sum[1] += rgba[idx + 1u];
            sum[2] += rgba[idx + 2u];
            ++count;
        }
    }
    if (count > 0) {
        sum[0] /= float(count);
        sum[1] /= float(count);
        sum[2] /= float(count);
    }
    return sum;
}

std::array<float, 3> PatchMeanRgba8(const std::vector<std::uint8_t>& rgba, std::uint32_t width,
                                    int cx, int cy, int radius) {
    std::array<float, 3> sum{0.0f, 0.0f, 0.0f};
    int count = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const std::size_t idx = (std::size_t(cy + dy) * width + std::size_t(cx + dx)) * 4u;
            sum[0] += float(rgba[idx + 0u]);
            sum[1] += float(rgba[idx + 1u]);
            sum[2] += float(rgba[idx + 2u]);
            ++count;
        }
    }
    if (count > 0) {
        sum[0] /= float(count);
        sum[1] /= float(count);
        sum[2] /= float(count);
    }
    return sum;
}

float PatchLumaStdDev(const std::vector<float>& rgba, std::uint32_t width, int cx, int cy,
                      int radius) {
    float mean = 0.0f;
    int count = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const std::size_t idx = (std::size_t(cy + dy) * width + std::size_t(cx + dx)) * 4u;
            mean += 0.2126f * rgba[idx + 0u] + 0.7152f * rgba[idx + 1u] + 0.0722f * rgba[idx + 2u];
            ++count;
        }
    }
    mean /= float(count ? count : 1);
    float sq = 0.0f;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const std::size_t idx = (std::size_t(cy + dy) * width + std::size_t(cx + dx)) * 4u;
            const float l =
                0.2126f * rgba[idx + 0u] + 0.7152f * rgba[idx + 1u] + 0.0722f * rgba[idx + 2u];
            sq += (l - mean) * (l - mean);
        }
    }
    return std::sqrt(sq / float(count ? count : 1));
}

// Independent double-precision diffuse path tracer for the six axis-aligned
// quads of this fixture. Sample E/pi at the receiver (no receiver albedo).
// Both integrators use the same mesh, two-sided lamp and black environment.
using Rgb = std::array<double, 3>;

Rgb TraceCornellPatch(const RayPTMesh& mesh, const std::vector<RayPTMaterial>& materials, float x,
                      float y, std::uint32_t seed) {
    struct Quad {
        Rgb lo, hi;
        int axis;
        unsigned material;
    };
    std::array<Quad, 6> quads{};
    for (unsigned q = 0; q < quads.size(); ++q) {
        auto& plane = quads[q];
        plane.material = mesh.triangleMaterial[2 * q];
        for (int k = 0; k < 3; ++k) {
            plane.lo[k] = plane.hi[k] = mesh.positions[q * 12 + k];
            for (int v = 1; v < 4; ++v) {
                double p = mesh.positions[q * 12 + 3 * v + k];
                plane.lo[k] = (std::min)(plane.lo[k], p);
                plane.hi[k] = (std::max)(plane.hi[k], p);
            }
            if (plane.lo[k] == plane.hi[k])
                plane.axis = k;
        }
    }

    std::mt19937 random(seed);
    auto uniform = [&] { return (random() + 0.5) / 4294967296.0; };
    constexpr unsigned samples = 32768;
    Rgb sum{};
    for (unsigned sample = 0; sample < samples; ++sample) {
        Rgb pos{x, y, 3.0}, throughput{1., 1., 1.};
        int axis = 2;
        double sign = -1.0;
        for (int depth = 0; depth < 16; ++depth) {
            const double u = uniform(), phi = 6.283185307179586 * uniform();
            Rgb dir{};
            dir[axis] = sign * std::sqrt(1.0 - u);
            dir[(axis + 1) % 3] = std::sqrt(u) * std::cos(phi);
            dir[(axis + 2) % 3] = std::sqrt(u) * std::sin(phi);
            double nearest = 100.0;
            const Quad* hit = nullptr;
            for (const auto& q : quads) {
                int k = q.axis;
                if (std::abs(dir[k]) < 1.e-10)
                    continue;
                double t = (q.lo[k] - pos[k]) / dir[k];
                if (t <= 1.e-6 || t >= nearest)
                    continue;
                const auto inside = [&](int j) {
                    double p = pos[j] + t * dir[j];
                    return q.lo[j] <= p && p <= q.hi[j];
                };
                if (inside((k + 1) % 3) && inside((k + 2) % 3)) {
                    nearest = t;
                    hit = &q;
                }
            }
            if (!hit)
                break;
            const auto& material = materials[hit->material];
            for (int k = 0; k < 3; ++k) {
                pos[k] += nearest * dir[k];
                sum[k] += throughput[k] * material.emission[k];
                throughput[k] *= material.albedo[k];
            }
            axis = hit->axis;
            sign = dir[axis] > 0.0 ? -1.0 : 1.0;
        }
    }
    for (auto& v : sum)
        v /= samples;
    return sum;
}

bool CompareCornellGi(const char* label, const RayPTMesh& mesh,
                      const std::vector<RayPTMaterial>& materials, const RaySceneInputs& scene,
                      const std::vector<float>& gi) {
    double energy = 0., reference = 0., error = 0., norm = 0.;
    double left = 0., right = 0., refLeft = 0., refRight = 0.;
    unsigned probe = 0;
    for (float y : {1.2f, 2.8f, 4.4f}) {
        for (float x : {-2.35f, 0.f, 2.35f}) {
            int px, py;
            if (!ProjectWorldToPixel({x, y, 3.f}, scene.camera, scene.width, scene.height, px, py))
                return false;
            const auto value = PatchMeanRgb(gi, scene.width, px, py, 2);
            const auto pt = TraceCornellPatch(mesh, materials, x, y, 8891u + probe++);
            std::printf("GI probe[%s] xy=%.2f,%.2f hybrid=%.4f,%.4f,%.4f pt=%.4f,%.4f,%.4f\n",
                        label, x, y, value[0], value[1], value[2], pt[0], pt[1], pt[2]);
            for (int c = 0; c < 3; ++c) {
                energy += value[c];
                reference += pt[c];
                error += (value[c] - pt[c]) * (value[c] - pt[c]);
                norm += pt[c] * pt[c];
            }
            if (x < 0.f) {
                left += value[0] - value[1];
                refLeft += pt[0] - pt[1];
            } else if (x > 0.f) {
                right += value[1] - value[0];
                refRight += pt[1] - pt[0];
            }
        }
    }
    const double ratio = energy / reference;
    const double nrmse = std::sqrt(error / norm);
    std::printf("GI reference[%s] energy=%.4f nrmse=%.4f red=%.4f green=%.4f\n", label, ratio,
                nrmse, left / refLeft, right / refRight);
    return ratio > .75 && ratio < 1.25 && nrmse < .30 && refLeft > 0. && refRight > 0. &&
           left > .35 * refLeft && right > .35 * refRight;
}

int RunCornellBoxBackend(GraphicsDeviceType deviceType, const char* label) {
    constexpr std::uint32_t W = 128;
    constexpr std::uint32_t H = 96;

    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(W, H, deviceType, reason);
    if (!host) {
        std::printf("ray_hybrid_surfel_gi[%s]: skipped (%s)\n", label, reason.c_str());
        return 77;
    }
    GraphicsHost::BindScope bind(*host);
    const auto info = Graphics::Info();
    if (!info.features.compute ||
        !info.QueryFormat(GraphicsFormat::Rgba16Float, FormatUsage::Render).render) {
        std::printf("ray_hybrid_surfel_gi[%s]: skipped (compute/fp16 unavailable)\n", label);
        return 77;
    }

    RayProgramLibrary lib;
    CHECK(label, lib.Initialize(reason));

    // Cornell Box: x in [-3, 3], y in [0, 6], z in [-3, 3], open front at z = -3.
    const CpuMesh floorCpu =
        MakeOrientedQuad({-3, 0, -3}, {3, 0, -3}, {3, 0, 3}, {-3, 0, 3}, {0, 1, 0});
    const CpuMesh ceilCpu =
        MakeOrientedQuad({-3, 6, 3}, {3, 6, 3}, {3, 6, -3}, {-3, 6, -3}, {0, -1, 0});
    const CpuMesh backCpu =
        MakeOrientedQuad({-3, 0, 3}, {3, 0, 3}, {3, 6, 3}, {-3, 6, 3}, {0, 0, -1});
    const CpuMesh leftRedCpu =
        MakeOrientedQuad({-3, 0, -3}, {-3, 0, 3}, {-3, 6, 3}, {-3, 6, -3}, {1, 0, 0});
    const CpuMesh rightGreenCpu =
        MakeOrientedQuad({3, 0, 3}, {3, 0, -3}, {3, 6, -3}, {3, 6, 3}, {-1, 0, 0});
    // Overhead emissive area light panel
    const CpuMesh lampCpu =
        MakeOrientedQuad({-1.4f, 5.92f, 1.4f}, {1.4f, 5.92f, 1.4f}, {1.4f, 5.92f, -1.4f},
                         {-1.4f, 5.92f, -1.4f}, {0, -1, 0});

    const auto floorMesh = UploadMesh(floorCpu, reason);
    const auto ceilMesh = UploadMesh(ceilCpu, reason);
    const auto backMesh = UploadMesh(backCpu, reason);
    const auto leftMesh = UploadMesh(leftRedCpu, reason);
    const auto rightMesh = UploadMesh(rightGreenCpu, reason);
    const auto lampMesh = UploadMesh(lampCpu, reason);
    CHECK(label, floorMesh && ceilMesh && backMesh && leftMesh && rightMesh && lampMesh);

    // Materials: 0 = white, 1 = red wall (also softly emissive bounce target via lamp),
    //            2 = green wall, 3 = bright overhead lamp.
    std::vector<RayPTMaterial> rtMaterials(4);
    rtMaterials[0].albedo = {0.85f, 0.85f, 0.85f};
    rtMaterials[1].albedo = {0.92f, 0.04f, 0.04f};
    rtMaterials[2].albedo = {0.04f, 0.92f, 0.04f};
    rtMaterials[3].albedo = {1.0f, 1.0f, 1.0f};
    rtMaterials[3].emission = {12.0f, 12.0f, 12.0f};

    RayPTMesh rtMesh;
    AppendMeshWithMaterial(floorCpu, 0u, rtMesh);
    AppendMeshWithMaterial(ceilCpu, 0u, rtMesh);
    AppendMeshWithMaterial(backCpu, 0u, rtMesh);
    AppendMeshWithMaterial(leftRedCpu, 1u, rtMesh);
    AppendMeshWithMaterial(rightGreenCpu, 2u, rtMesh);
    AppendMeshWithMaterial(lampCpu, 3u, rtMesh);

    RayHybridRtResources hybrid;
    CHECK(label, hybrid.Build(rtMesh, W, H, reason, RayPTTraversal::Auto, &rtMaterials));
    CHECK(label, hybrid.EnsureSurfelGiResources(W, H, reason));
    CHECK(label, hybrid.SurfelGiValid());

    RaySceneInputs scene;
    scene.width = W;
    scene.height = H;
    const float fovY = 48.0f * kPi / 180.0f;
    const float aspect = float(W) / float(H);
    scene.camera.view = RayLookAtLH({0.0f, 3.0f, -7.8f}, {0.0f, 3.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    scene.camera.viewInverse = RayInverseRigid(scene.camera.view);
    scene.camera.proj = RayPerspectiveFovLH(fovY, aspect, 0.2f, 100.0f);
    scene.camera.tanHalfFovY = std::tan(fovY * 0.5f);
    scene.camera.tanHalfFovX = scene.camera.tanHalfFovY * aspect;
    scene.camera.nearZ = 0.2f;
    scene.camera.farZ = 100.0f;

    // Zero external sun & sky IBL so 100% of indirect lighting is SurfelGI from the room!
    scene.config.sunDirection = {0.0f, 1.0f, 0.0f};
    scene.config.sunIntensity = 0.0f;
    scene.config.iblIntensity = 0.0f;
    scene.config.enableShadows = true;
    scene.config.enableSSDO = true;
    scene.config.enableSSSS = false;
    scene.config.enableSSR = false;
    scene.config.enableBloom = false;
    scene.config.enableFog = false;
    scene.config.enableOutline = false;
    scene.config.aaMode = RayAntiAliasingMode::Off;
    scene.config.hybridRtEnabled = true;
    scene.config.hybridRtShadows = true;
    scene.config.hybridRtao = true;
    scene.config.hybridSurfelGi = true;
    scene.config.hybridSvgf = true;
    scene.config.hybridSurfelCellSize = 0.55f;
    scene.config.hybridSurfelRaysPerSurfel = 12u;
    scene.config.hybridSurfelGiIntensity = 1.25f;
    scene.config.hybridSurfelMaxRadiance = 20.0f;
    scene.config.hybridSvgfAtrousIterations = 3u;

    auto addDraw = [&](MeshHandle mesh, std::array<float, 3> albedo, bool emissive = false) {
        RayMeshDraw d;
        d.mesh = mesh;
        d.world = RayIdentityMatrix();
        d.material.albedo = {albedo[0], albedo[1], albedo[2], 1.0f};
        d.material.smoothness = 0.1f;
        d.material.doubleSided = true;
        if (emissive) {
            d.material.shadingModel = RayShadingModel::Emissive;
            d.material.customDataB = {1.0f, 1.0f, 1.0f};
            d.material.emissiveIntensity = 4.0f;
        }
        scene.draws.push_back(d);
    };
    addDraw(floorMesh, {0.88f, 0.88f, 0.88f});
    addDraw(ceilMesh, {0.88f, 0.88f, 0.88f});
    const auto backWall = scene.draws.size();
    addDraw(backMesh, {0.88f, 0.88f, 0.88f});
    addDraw(leftMesh, {0.92f, 0.15f, 0.15f});
    addDraw(rightMesh, {0.15f, 0.92f, 0.15f});
    addDraw(lampMesh, {1.0f, 1.0f, 1.0f}, true);

    const auto rtFinal =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(label, rtFinal);

    // Sample points on the neutral WHITE back wall: left (near red wall), center, right (near green wall).
    int leftX = 0, leftY = 0;
    int centerX = 0, centerY = 0;
    int rightX = 0, rightY = 0;
    CHECK(label, ProjectWorldToPixel({-2.35f, 2.8f, 3.0f}, scene.camera, W, H, leftX, leftY));
    CHECK(label, ProjectWorldToPixel({0.0f, 2.8f, 3.0f}, scene.camera, W, H, centerX, centerY));
    CHECK(label, ProjectWorldToPixel({2.35f, 2.8f, 3.0f}, scene.camera, W, H, rightX, rightY));

    auto runFrame = [&](RenderGraphStats& outStats, std::vector<std::uint8_t>& outRgba) -> bool {
        RenderGraphOptions opts;
        opts.allowPassCulling = true;
        opts.nativePassBatching = false;
        RenderGraph graph(*host, opts);
        if (!graph.Begin(reason))
            return false;
        RayGraphHandles h;
        RayPipelineImports imports;
        imports.finalOutput = rtFinal;
        imports.hybrid = &hybrid;
        if (!BuildRayPipelineGraph(graph, lib, scene, h, imports))
            return false;
        if (!graph.End(reason))
            return false;
        GraphicsFence fence;
        const auto exec = graph.Execute(&fence, &reason);
        if (!exec)
            return false;
        if (fence.IsValid() && !fence.Wait(15000)) {
            reason = "fence_timeout";
            return false;
        }
        outStats = graph.Stats();
        RenderTargetReadback rb;
        if (!host->ReadTarget(rtFinal, rb, reason))
            return false;
        outRgba = std::move(rb.bytes);
        return true;
    };

    // Frame 0: single-bounce only (surfels start with radiance = 0 before TracePass).
    RenderGraphStats stats{};
    std::vector<std::uint8_t> finalRgba;
    CHECK(label, runFrame(stats, finalRgba));
    // 5 shadow/AO passes plus allocate, resolve, schedule, trace, sample, temporal and 3 wavelets.
    CHECK(label, stats.computePasses == 14u);

    std::vector<float> frame0Gi;
    CHECK(label, hybrid.ReadOutputSurfelGi(frame0Gi, reason));
    for (float v : frame0Gi)
        CHECK(label, std::isfinite(v));
    const auto frame0Center = PatchMeanRgb(frame0Gi, W, centerX, centerY, 3);
    const float frame0Energy = frame0Center[0] + frame0Center[1] + frame0Center[2];
    hybrid.CommitFrame();

    // Frames 1..5: recursive multi-bounce GI accumulates via spatial hash surfel grid!
    for (int f = 1; f < 6; ++f) {
        CHECK(label, runFrame(stats, finalRgba));
        hybrid.CommitFrame();
    }
    CHECK(label, hybrid.HasGiHistory());
    CHECK(label, hybrid.FrameIndex() == 6u);

    std::vector<float> rawGi, denoisedGi;
    CHECK(label, hybrid.ReadRawSurfelGi(rawGi, reason));
    CHECK(label, hybrid.ReadOutputSurfelGi(denoisedGi, reason));
    for (float v : denoisedGi)
        CHECK(label, std::isfinite(v));

    const auto leftGi = PatchMeanRgb(denoisedGi, W, leftX, leftY, 2);
    const auto centerGi = PatchMeanRgb(denoisedGi, W, centerX, centerY, 3);
    const auto rightGi = PatchMeanRgb(denoisedGi, W, rightX, rightY, 2);
    const float frame5Energy = centerGi[0] + centerGi[1] + centerGi[2];

    const auto leftFinal = PatchMeanRgba8(finalRgba, W, leftX, leftY, 2);
    const auto rightFinal = PatchMeanRgba8(finalRgba, W, rightX, rightY, 2);

    const float rawStd = PatchLumaStdDev(rawGi, W, centerX, centerY, 4);
    const float denoisedStd = PatchLumaStdDev(denoisedGi, W, centerX, centerY, 4);

    std::printf("ray_hybrid_surfel_gi[%s]: leftGI=(%.3f,%.3f,%.3f) rightGI=(%.3f,%.3f,%.3f) "
                "bounceE(f0=%.3f -> f5=%.3f) std(raw=%.4f -> svgf=%.4f) finalL=(%.1f,%.1f,%.1f) "
                "finalR=(%.1f,%.1f,%.1f) mode=%s\n",
                label, leftGi[0], leftGi[1], leftGi[2], rightGi[0], rightGi[1], rightGi[2],
                frame0Energy, frame5Energy, rawStd, denoisedStd, leftFinal[0], leftFinal[1],
                leftFinal[2], rightFinal[0], rightFinal[1], rightFinal[2],
                hybrid.UsesRayQuery() ? "RayQuery" : "ComputeBVH");

    // 1. Recursive multi-bounce energy must grow strictly from frame 0 (direct-only) to frame 5.
    CHECK(label, frame5Energy > frame0Energy * 1.05f);
    CHECK(label, frame5Energy < 100.0f);

    // 2. Red color bleeding on white back wall near left red wall (R > G and R > B).
    CHECK(label, leftGi[0] > leftGi[1] * 1.15f);
    CHECK(label, leftGi[0] > leftGi[2] * 1.15f);
    CHECK(label, leftFinal[0] > leftFinal[1] + 5.0f);

    // 3. Green color bleeding on white back wall near right green wall (G > R and G > B).
    CHECK(label, rightGi[1] > rightGi[0] * 1.15f);
    CHECK(label, rightGi[1] > rightGi[2] * 1.15f);
    CHECK(label, rightFinal[1] > rightFinal[0] + 5.0f);

    // 4. SVGF keeps low spatial variance during the 6-frame multi-bounce energy ramp-up.
    CHECK(label, denoisedStd <= rawStd + 0.03f);

    // Compare a settled full-resolution buffer against independent CPU paths.
    for (int f = 6; f < 36; ++f) {
        CHECK(label, runFrame(stats, finalRgba));
        hybrid.CommitFrame();
    }
    CHECK(label, hybrid.ReadOutputSurfelGi(denoisedGi, reason));
    CHECK(label, CompareCornellGi(label, rtMesh, rtMaterials, scene, denoisedGi));

    // The editor's balanced preset gathers at half resolution. Raw readback
    // must use the actual trace extent, while the resolved GI stays full size.
    ApplyHybridQuality(scene.config, mikudancestudio::HybridRtQuality::Balanced);
    CHECK(label, runFrame(stats, finalRgba));
    CHECK(label, hybrid.ReadRawSurfelGi(rawGi, reason));
    CHECK(label, rawGi.size() == ((W + 1) / 2) * ((H + 1) / 2) * 4);
    // Two or more spatial scales must run before the final bilateral resolve.
    CHECK(label, hybrid.ActiveGiAtrousIterations() >= 3u);
    CHECK(label, hybrid.ReadOutputSurfelGi(denoisedGi, reason));
    CHECK(label, denoisedGi.size() == W * H * 4);
    CHECK(label, PatchMeanRgb(denoisedGi, W, centerX, centerY, 3)[0] > 0.0f);
    hybrid.CommitFrame();

    // With sun, IBL and reflections disabled the only illumination here
    // is diffuse GI. A fully metallic receiver must reject that term.
    scene.draws[backWall].material.metalness = 1.0f;
    CHECK(label, runFrame(stats, finalRgba));
    CHECK(label, hybrid.ReadOutputSurfelGi(denoisedGi, reason));
    CHECK(label, PatchMeanRgb(denoisedGi, W, centerX, centerY, 3)[0] > 0.0f);
    const auto metal = PatchMeanRgba8(finalRgba, W, centerX, centerY, 3);
    CHECK(label, metal[0] < 2.0f && metal[1] < 2.0f && metal[2] < 2.0f);
    hybrid.CommitFrame();

    // Force oversubscription even on a cold cache, then let the guide train.
    scene.config.hybridSurfelRayGuiding = true;
    scene.config.hybridSurfelTimeSlice = 1u;
    scene.config.hybridSurfelRayBudget = 37u;
    scene.draws[backWall].material.metalness = 0.f;
    constexpr auto slots = RayHybridRtResources::kSurfelTotalSlots;
    constexpr auto guideBase = RayHybridRtResources::kSurfelGuideOffset;
    constexpr auto guideWords = RayHybridRtResources::kSurfelGuideWords;
    std::vector<std::uint32_t> words(guideBase + guideWords * slots);
    using View = mikudancestudio::SurfelDebugView;
    const View views[] = {
        View::Variance,         View::Rays,    View::Contributors, View::Freshness, View::RawDisks,
        View::AccumulatedDisks, View::IdDisks, View::Lifecycle,    View::GiOnly,    View::Coverage};
    constexpr auto rawBase = RayHybridRtResources::kSurfelRawOffset;
    std::vector<std::uint32_t> lastBatch;
    for (std::size_t f = 0; f < 6 + std::size(views); ++f) {
        scene.config.surfelDebug = f < 6 ? View::Off : views[f - 6];
        if (IsFullResolutionSurfelView(scene.config.surfelDebug)) {
            // Force most slots to skip this update when switching to the disk view.
            lastBatch.assign(words.begin() + rawBase, words.begin() + rawBase + 2 * slots);
            scene.config.hybridSurfelRayBudget = 37u;
        }
        CHECK(label, runFrame(stats, finalRgba));
        CHECK(label, Graphics::ReadBuffer(hybrid.SurfelStampBuffer(), words.data(),
                                          words.size() * sizeof(words[0]), reason));
        unsigned rays = 0, variable = 0, learned = 0;
        unsigned retained = 0;
        for (unsigned i = 0; i < slots; ++i) {
            auto index = RayHybridRtResources::kSurfelStatsOffset + 4 * i;
            float variance;
            std::memcpy(&variance, &words[index + 2], sizeof(float));
            CHECK(label, std::isfinite(variance) && variance >= 0.f);
            variable += variance > 0.f;
            auto actual = words[index + 3] & 63u;
            CHECK(label,
                  actual <= 32 &&
                      actual <= (words[RayHybridRtResources::kSurfelRequestsOffset + i] & 63u));
            rays += actual;
            if (!lastBatch.empty() && !actual && words[rawBase + 2 * i]) {
                CHECK(label, words[rawBase + 2 * i] == lastBatch[2 * i]);
                CHECK(label, words[rawBase + 2 * i + 1] == lastBatch[2 * i + 1]);
                ++retained;
            }
            for (unsigned j = 0; j < guideWords; ++j)
                learned += words[guideBase + i * guideWords + j] != 0;
        }
        const auto requested = words[guideBase - 1];
        CHECK(label, rays == (std::min)(scene.config.hybridSurfelRayBudget, requested));
        CHECK(label, learned > 0);
        if (f == 0) {
            CHECK(label, rays == 37 && variable == 0 && learned <= rays);
            scene.config.hybridSurfelRayBudget = 100000u;
        }
        if (f >= 6) {
            CHECK(label, variable > 0);
            const bool full = IsFullResolutionSurfelView(scene.config.surfelDebug);
            if (full)
                CHECK(label, retained > 0);
            const auto w = full ? W : hybrid.GiTraceWidth();
            const auto h = full ? H : hybrid.GiTraceHeight();
            const auto target = hybrid.SurfelDebugTexture(scene.config.surfelDebug);
            std::vector<std::uint16_t> pixels(w * h * 4);
            CHECK(label, Graphics::ReadComputeTexture(target, pixels.data(), w * 8,
                                                      pixels.size() * 2, reason));
            unsigned covered = 0;
            for (std::size_t i = 0; i < pixels.size(); i += 4) {
                CHECK(label, pixels[i + 3] == 0x3c00u);
                covered += full ? pixels[i] != pixels[i + 2] : pixels[i + 2] > 0;
            }
            CHECK(label, covered > 0);
            if (scene.config.surfelDebug == View::GiOnly) {
                CHECK(label, hybrid.ReadOutputSurfelGi(denoisedGi, reason));
                const auto index = (centerY * W + centerX) * 4;
                for (unsigned j = 0; j < 3; ++j) {
                    const float v = denoisedGi[index + j];
                    const float srgb =
                        v <= .0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.f / 2.4f) - .055f;
                    const auto half = pixels[index + j];
                    const float actual =
                        std::ldexp(float((half & 1023u) + 1024u), int(half >> 10u) - 25);
                    CHECK(label, std::abs(actual - (std::min)(1.f, srgb)) < .002f);
                }
            }
        }
        hybrid.CommitFrame();
    }
    // Freeze the committed world pool, including the ray budget, moments and guide.
    // Screen rendering and diagnostic view switches must keep working.
    const auto activePasses = stats.computePasses;
    const auto snapshot = words;
    const auto committed = hybrid.SurfelPoolInBuffer();
    std::vector<std::uint32_t> saved(slots * 12), current(saved.size());
    CHECK(label,
          Graphics::ReadBuffer(committed, saved.data(), saved.size() * sizeof(saved[0]), reason));
    scene.config.freezeSurfels = true;
    for (auto view : {View::IdDisks, View::AccumulatedDisks, View::RawDisks}) {
        scene.config.surfelDebug = view;
        CHECK(label, runFrame(stats, finalRgba));
        CHECK(label, hybrid.SurfelsFrozen() && stats.computePasses + 4u == activePasses);
        hybrid.CommitFrame();
        CHECK(label, hybrid.SurfelPoolInBuffer().value == committed.value);
        CHECK(label, Graphics::ReadBuffer(committed, current.data(),
                                          current.size() * sizeof(current[0]), reason));
        CHECK(label, Graphics::ReadBuffer(hybrid.SurfelStampBuffer(), words.data(),
                                          words.size() * sizeof(words[0]), reason));
        CHECK(label, current == saved && words == snapshot);
    }
    scene.config.freezeSurfels = false;
    CHECK(label, runFrame(stats, finalRgba));
    CHECK(label, !hybrid.SurfelsFrozen() && stats.computePasses == activePasses);
    hybrid.CommitFrame();
    CHECK(label, Graphics::ReadBuffer(hybrid.SurfelStampBuffer(), words.data(),
                                      words.size() * sizeof(words[0]), reason));
    CHECK(label, *std::max_element(words.begin(), words.begin() + slots) ==
                     *std::max_element(snapshot.begin(), snapshot.begin() + slots) + 1u);

    CHECK(label, hybrid.ReadOutputSurfelGi(denoisedGi, reason));
    for (float v : denoisedGi)
        CHECK(label, std::isfinite(v));

    // Cut to a colored sun without relocating surfels. Even slots outside the
    // budget must not leak old batches into the new lighting.
    const auto beforeCut = words;
    scene.config.sunIntensity = 4.f;
    scene.config.sunColor = {1.f, .15f, .1f};
    scene.config.hybridSurfelRayBudget = 37u;
    CHECK(label, runFrame(stats, finalRgba));
    hybrid.CommitFrame();
    CHECK(label, Graphics::ReadBuffer(hybrid.SurfelStampBuffer(), words.data(),
                                      words.size() * sizeof(words[0]), reason));
    unsigned cleared = 0;
    const auto stamp = *std::max_element(words.begin(), words.begin() + slots);
    for (unsigned i = 0; i < slots; ++i) {
        if (words[i] != stamp || beforeCut[i] != stamp - 1u)
            continue;
        CHECK(label, beforeCut[RayHybridRtResources::kSurfelBirthOffset + i] ==
                         words[RayHybridRtResources::kSurfelBirthOffset + i]);
        const auto statsBase = RayHybridRtResources::kSurfelStatsOffset + 4u * i;
        if ((words[statsBase + 3] & 63u) == 0u) {
            CHECK(label, words[statsBase] == 0u && words[statsBase + 2] == 0u &&
                             words[rawBase + 2u * i] == 0u && words[rawBase + 2u * i + 1] == 0u);
            ++cleared;
        }
    }
    CHECK(label, cleared > 0u);

    std::printf("ray_hybrid_surfel_gi[%s]: PASS\n", label);
    return 0;
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (const int r = TestSurfelConfigRoundTrip())
        return r;

    bool ranAny = false;
#if defined(_WIN32)
    for (const auto [dev, name] : {std::pair{GraphicsDeviceType::Direct3D11, "d3d11"},
                                   std::pair{GraphicsDeviceType::Direct3D12, "d3d12"}}) {
        const int r = RunCornellBoxBackend(dev, name);
        if (r == 77)
            continue;
        if (r != 0)
            return r;
        ranAny = true;
    }
#endif
    {
        const int r = RunCornellBoxBackend(GraphicsDeviceType::Vulkan, "vulkan");
        if (r != 77) {
            if (r != 0)
                return r;
            ranAny = true;
        }
    }
    if (!ranAny) {
        std::printf("ray_hybrid_surfel_gi: no GPU backend available\n");
        return 77;
    }
    return 0;
}
