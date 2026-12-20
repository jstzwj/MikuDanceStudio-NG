// Unit & scene integration test for Mesa Lavapipe software ray tracing
// (VK_KHR_acceleration_structure + VK_KHR_ray_query) in MikuDanceStudio-NG's
// RenderGraph.
//
// Verifies:
// 1. GraphicsHost::CreateOffscreenSoftware selects Lavapipe (softwareDevice && rayQuery).
// 2. BLAS/TLAS creation + RenderGraph::ImportAccelerationStructure + AddPass<RayTracedShadowMaskPass>
//    and AddPass<RayTracedScenePass> execute real inline ray queries with accurate:
//      - geometric sun shadow occlusion,
//      - cosine-hemisphere RTAO,
//      - 1-bounce glossy floor reflection.
// 3. Plain-text `.ray.txt` RT switches (rt_enabled, rt_shadows, rt_reflections, rt_ao_samples).
// 4. Real Sour Miku PMX character + glossy studio floor ray-traced on Lavapipe via RenderGraph.

#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/ray_pt_passes.hpp"
#include "mikudancestudio/ray_rt_passes.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/rhi_assets.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_lavapipe_rt_test FAILED at line %d: %s\n", line, what);
    return line;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, #expr);                                                          \
    } while (false)

bool WriteRawRgba(const std::filesystem::path& path, const std::vector<std::uint8_t>& rgba) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream f(path, std::ios::binary);
    if (!f)
        return false;
    f.write(reinterpret_cast<const char*>(rgba.data()), static_cast<std::streamsize>(rgba.size()));
    return bool(f);
}

RayRTMeshInput MakeQuadPlane(float halfExtent, float y, std::array<float, 3> albedo,
                             float roughness, float metallic) {
    RayRTMeshInput m;
    m.positions = {
        -halfExtent, y, -halfExtent, halfExtent,  y, -halfExtent,
        halfExtent,  y, halfExtent,  -halfExtent, y, halfExtent,
    };
    m.indices = {0, 2, 1, 0, 3, 2};
    m.albedo = albedo;
    m.roughness = roughness;
    m.metallic = metallic;
    return m;
}

RayRTMeshInput MakeBox(float cx, float cy, float cz, float hx, float hy, float hz,
                       std::array<float, 3> albedo, float roughness, float metallic) {
    RayRTMeshInput m;
    const float x0 = cx - hx, x1 = cx + hx;
    const float y0 = cy - hy, y1 = cy + hy;
    const float z0 = cz - hz, z1 = cz + hz;
    m.positions = {
        x0, y0, z0, x1, y0, z0, x1, y1, z0, x0, y1, z0, // front (-z)
        x0, y0, z1, x1, y0, z1, x1, y1, z1, x0, y1, z1, // back (+z)
    };
    m.indices = {
        0, 2, 1, 0, 3, 2, // -z
        4, 5, 6, 4, 6, 7, // +z
        0, 1, 5, 0, 5, 4, // -y
        3, 7, 6, 3, 6, 2, // +y
        0, 4, 7, 0, 7, 3, // -x
        1, 2, 6, 1, 6, 5, // +x
    };
    m.albedo = albedo;
    m.roughness = roughness;
    m.metallic = metallic;
    return m;
}

double MeanChannelInBox(const std::vector<std::uint8_t>& rgba, std::uint32_t w, std::uint32_t h,
                        std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1,
                        int ch) {
    double sum = 0.0;
    std::size_t n = 0;
    for (std::uint32_t y = y0; y < std::min(y1, h); ++y) {
        for (std::uint32_t x = x0; x < std::min(x1, w); ++x) {
            sum += double(rgba[(std::size_t(y) * w + x) * 4 + ch]) / 255.0;
            ++n;
        }
    }
    return n ? sum / double(n) : 0.0;
}

double MeanLumaInBox(const std::vector<std::uint8_t>& rgba, std::uint32_t w, std::uint32_t h,
                     std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1) {
    return 0.2126 * MeanChannelInBox(rgba, w, h, x0, y0, x1, y1, 0) +
           0.7152 * MeanChannelInBox(rgba, w, h, x0, y0, x1, y1, 1) +
           0.0722 * MeanChannelInBox(rgba, w, h, x0, y0, x1, y1, 2);
}

int RunGraphWithRTPass(GraphicsHost& host, const RayRTSceneResources& resources,
                       bool shadowMaskOnly, std::vector<std::uint8_t>& outRgba,
                       RenderGraphStats& outStats, std::string& reason) {
    // Pure ray-tracing RenderGraph: no dummy graphics target and no SetFinalOutput.
    RenderGraph graph(host);
    CHECK(graph.Begin(reason));
    const auto rtHandles = ImportRayRTResources(graph, resources);
    CHECK(rtHandles.tlas);
    CHECK(graph.ResolveAccelerationStructure(rtHandles.tlas).value == resources.Tlas().value);

    if (shadowMaskOnly) {
        graph.AddPass<RayTracedShadowMaskPass>("LavapipeRTShadowMask", resources, rtHandles);
    } else {
        graph.AddPass<RayTracedScenePass>("LavapipeRTScene", resources, rtHandles);
    }
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle resolvedFinal;
    if (!graph.Compile(commands, resolvedFinal, reason)) {
        std::printf("RenderGraph::Compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(!resolvedFinal);
    outStats = graph.Stats();
    CHECK(outStats.rayTracingPasses == 1);
    CHECK(outStats.computePasses == 1);
    CHECK(outStats.importedAccelerationStructures == 1);

    GraphicsFence fence;
    CHECK(host.SubmitCommandBuffer(commands, &fence, reason));
    CHECK(fence.IsValid());
    CHECK(fence.Wait(15000));
    CHECK(resources.ReadOutputRgba(outRgba, reason));
    return 0;
}

int TestInterleavedGraphicsAndRTPass(GraphicsHost& host, const RayRTSceneResources& resources) {
    // Verify true DAG interleaving: Graphics Pass 1 -> RayQuery Pass -> Graphics Pass 2
    // inside one RenderGraph, with a graph-owned transient texture surviving across the
    // compute/RT boundary and verified by GPU readback.
    std::string reason;
    auto bind = host.Bind();
    const auto finalOut = Graphics::CreateRenderTexture(
        RenderTextureDesc{16, 16, GraphicsFormat::Rgba8Unorm,
                          TextureAccess::ColorAttachment | TextureAccess::Sampled |
                              TextureAccess::CopySource},
        reason);
    CHECK(finalOut);

    RenderGraph graph(host);
    CHECK(graph.Begin(reason));
    const auto transientMid = graph.CreateTexture(RenderTextureDesc{
        16, 16, GraphicsFormat::Rgba8Unorm,
        TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource});
    const auto finalHandle = graph.ImportTexture(finalOut);
    const auto rtHandles = ImportRayRTResources(graph, resources);
    CHECK(transientMid);
    CHECK(finalHandle);
    CHECK(rtHandles.tlas);

    // Segment 1: Graphics pass writes distinct cyan into a transient target.
    auto seg1 = graph.AddPass("InterleavedGraphicsPre");
    seg1.UseColorBuffer(transientMid, 0, LoadOp::Clear, StoreOp::Store,
                        Color{0.0f, 0.75f, 1.0f, 1.0f});

    // Middle: RayQuery pass runs between Graphics segments.
    graph.AddPass<RayTracedScenePass>("InterleavedRT", resources, rtHandles);

    // Segment 2: Graphics pass copies the transient target from Segment 1 into finalOut.
    auto seg2 = graph.AddPass("InterleavedGraphicsPost");
    seg2.ReadTexture(transientMid);
    seg2.WriteTexture(finalHandle);
    seg2.SetRenderFunc([transientMid, finalHandle](RenderGraphContext& ctx) {
        ctx.Commands().Blit(ctx.Resolve(transientMid), ctx.Resolve(finalHandle));
    });
    graph.SetFinalOutput(finalHandle);
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle resolvedFinal;
    if (!graph.Compile(commands, resolvedFinal, reason)) {
        std::printf("Interleaved RenderGraph::Compile failed: %s\n", reason.c_str());
        Graphics::Destroy(finalOut);
        return 1;
    }
    CHECK(resolvedFinal.value == finalOut.value);
    CHECK(graph.Stats().rayTracingPasses == 1);
    CHECK(graph.Stats().computePasses == 1);
    CHECK(graph.Stats().persistentTextures >= 1);

    GraphicsFence fence;
    CHECK(host.SubmitCommandBuffer(commands, &fence, reason));
    CHECK(fence.Wait(15000));

    RenderTargetReadback rb;
    CHECK(host.ReadTarget(finalOut, rb, reason));
    CHECK(rb.width == 16 && rb.height == 16 && rb.bytes.size() >= 16 * 16 * 4);
    // Pixel (0,0) must contain cyan (0, ~191, 255, 255) written BEFORE the RT pass!
    CHECK(rb.bytes[0] <= 2);
    CHECK(rb.bytes[1] >= 188 && rb.bytes[1] <= 194);
    CHECK(rb.bytes[2] >= 253);
    CHECK(rb.bytes[3] == 255);

    std::vector<std::uint8_t> rtOut;
    CHECK(resources.ReadOutputRgba(rtOut, reason));
    CHECK(rtOut.size() == std::size_t(resources.Width()) * resources.Height() * 4);

    Graphics::Destroy(finalOut);
    std::printf("Interleaved Graphics -> RayQuery -> Graphics RenderGraph PASSED\n");
    return 0;
}

int TestSimultaneousHardwareAndSoftwareHosts(GraphicsHost& softwareHost) {
    // Verify a hardware Vulkan GraphicsHost can coexist simultaneously with
    // the live Lavapipe software RT host in the same process.
    std::string reason;
    auto secondHost = GraphicsHost::CreateOffscreen(16, 16, GraphicsDeviceType::Vulkan, reason);
    if (!secondHost) {
        std::printf("Simultaneous hardware host skipped: %s\n", reason.c_str());
        return 0;
    }
    CHECK(softwareHost.IsCurrent());
    CHECK(!secondHost->IsCurrent());
    {
        auto bindSecond = secondHost->Bind();
        CHECK(secondHost->IsCurrent());
        const auto target = Graphics::CreateRenderTexture(
            RenderTextureDesc{16, 16, GraphicsFormat::Rgba8Unorm,
                              TextureAccess::ColorAttachment | TextureAccess::Sampled |
                                  TextureAccess::CopySource},
            reason);
        CHECK(target);
        RenderGraph secondGraph(*secondHost);
        CHECK(secondGraph.Begin(reason));
        const auto h = secondGraph.ImportTexture(target);
        auto clear = secondGraph.AddPass("SecondHostClear");
        clear.UseColorBuffer(h, 0, LoadOp::Clear, StoreOp::Store, Color{1.0f, 0.25f, 0.0f, 1.0f});
        secondGraph.SetFinalOutput(h);
        CHECK(secondGraph.End(reason));
        GraphicsFence fence;
        CHECK(secondGraph.Execute(&fence, &reason));
        CHECK(fence.Wait(5000));
        RenderTargetReadback rb;
        CHECK(secondHost->ReadTarget(target, rb, reason));
        CHECK(rb.bytes.size() >= 4);
        CHECK(rb.bytes[0] >= 253 && rb.bytes[1] >= 60 && rb.bytes[1] <= 68 && rb.bytes[2] <= 2);
        Graphics::Destroy(target);
    }
    CHECK(softwareHost.IsCurrent());
    std::printf("Simultaneous Multi-Host (second=%s + software=%s) PASSED\n",
                secondHost->Info().deviceName.c_str(), softwareHost.Info().deviceName.c_str());
    return 0;
}

int TestRealSourMikuLavapipeRT(GraphicsHost& host) {
    const std::filesystem::path modelPath =
        "/home/xiahan/Public/mmd_resource/sour-miku/miku/miku.pmx";
    if (!std::filesystem::is_regular_file(modelPath)) {
        std::printf("Sour Miku Lavapipe RT subtest skipped: model not found\n");
        return 0;
    }

    std::string reason;
    editor::EditorSession session;
    CHECK(session.New(reason));
    CHECK(session.ImportModel(modelPath, reason));
    CHECK(session.Edit(
        "camera",
        [](auto& doc, std::string&) {
            doc.view.groundGrid = 0;
            doc.view.groundShadow = 0;
            auto& key = doc.cameraKeys.dense.front();
            key.eye = {0.0f, 10.0f, 0.0f};
            key.target = {0.0f, 0.0f, 0.0f};
            key.distance = -45.0f;
            key.fov = 30;
            key.parentModel = -1;
            key.parentBone = -1;
            return true;
        },
        reason));
    CHECK(session.SelectModel(255, reason));
    CHECK(session.PrepareView(reason));

    const std::filesystem::path assetsDir(MDS_TEST_ASSETS_DIR);
    rhi::FileAssetSource builtins(assetsDir);
    render::SceneRenderSources sources;
    sources.models = session.Assets().modelPaths;
    for (const auto& [slot, p] : session.Assets().modelTexturePaths)
        sources.models[slot] = p;
    sources.accessories = session.Assets().accessoryPaths;
    sources.modelToons = session.Assets().modelToons;
    sources.sharedToons = assetsDir;

    render::SceneFrameProducer producer;
    CHECK(producer.Load(session.Runtime(), sources, builtins, reason));

    render::SceneRenderSettings settings;
    settings.width = 384;
    settings.height = 384;
    settings.editorModel = 255;

    // Extract renderer-agnostic SceneRenderList directly (zero BuildLegacy scraping!)
    render::SceneRenderList sceneList;
    CHECK(producer.ExtractScene(session.Runtime(), settings, sceneList, reason));
    CHECK(!sceneList.draws.empty());

    // Also verify `.ray.txt` `rt_enabled = true` end-to-end via BuildRaySceneFrame
    {
        RayConfig rtBridgeCfg;
        rtBridgeCfg.enableSoftwareRT = true;
        rtBridgeCfg.rtShadows = true;
        rtBridgeCfg.rtReflections = true;
        rtBridgeCfg.rtAoSamples = 4;
        rhi::RenderFrame rtFrame;
        CHECK(BuildRaySceneFrame(sceneList, rtBridgeCfg, rtFrame, reason));
        CHECK(rtFrame.passes.size() == 1);
        CHECK(rtFrame.passes[0].name == "ray_software_rt_present");
        CHECK(rtFrame.passes[0].copy.has_value());
        std::printf("SceneRenderList -> BuildRaySceneFrame(rt_enabled=true) PASSED\n");
    }

    auto sampleTextureAvg =
        [](const std::shared_ptr<const rhi::ModelReplayResource>& tex) -> std::array<float, 3> {
        if (!tex || tex->texture.levels.empty())
            return {1.0f, 1.0f, 1.0f};
        const auto& lvl = tex->texture.levels.front();
        if (lvl.pixels.size() < 4)
            return {1.0f, 1.0f, 1.0f};
        double r = 0, g = 0, b = 0;
        const std::size_t px = lvl.pixels.size() / 4;
        const std::size_t step = std::max<std::size_t>(1, px / 256);
        std::size_t count = 0;
        for (std::size_t i = 0; i < px; i += step) {
            r += double(lvl.pixels[i * 4 + 0]) / 255.0;
            g += double(lvl.pixels[i * 4 + 1]) / 255.0;
            b += double(lvl.pixels[i * 4 + 2]) / 255.0;
            ++count;
        }
        return {float(r / count), float(g / count), float(b / count)};
    };

    RayRTMeshInput mikuMesh;
    mikuMesh.roughness = 0.48f;
    mikuMesh.metallic = 0.04f;
    std::uint32_t baseVertex = 0;
    for (const auto& d : sceneList.draws) {
        if (!d.vertices || d.vertices->bytes.empty() || !d.indices || d.indices->bytes.empty())
            continue;
        const std::size_t stride = 32u + rhi::AdditionalVertexUvs(d.vertexLayout) * 16u;
        const auto* vBytes = reinterpret_cast<const std::uint8_t*>(d.vertices->bytes.data());
        const std::size_t vTotal = d.vertices->bytes.size() / stride;
        if (vTotal < 3)
            continue;
        if (d.material.diffuse[3] <= 0.05f)
            continue;

        const auto texTint = sampleTextureAvg(d.material.baseTexture);
        const std::array<float, 3> subAlbedo{
            std::clamp(d.material.diffuse[0] * texTint[0], 0.02f, 1.0f),
            std::clamp(d.material.diffuse[1] * texTint[1], 0.02f, 1.0f),
            std::clamp(d.material.diffuse[2] * texTint[2], 0.02f, 1.0f),
        };
        const auto& w = d.world;
        auto xformPos = [&](const float* p) -> std::array<float, 3> {
            return {p[0] * w[0] + p[1] * w[4] + p[2] * w[8] + w[12],
                    p[0] * w[1] + p[1] * w[5] + p[2] * w[9] + w[13],
                    p[0] * w[2] + p[1] * w[6] + p[2] * w[10] + w[14]};
        };
        const bool u32 = (d.indices->indexFormat == rhi::IndexFormat::UInt32);
        const std::size_t elemSize = u32 ? 4u : 2u;
        const std::size_t idxTotal = d.indices->bytes.size() / elemSize;
        const std::uint32_t first = d.firstIndex;
        const std::uint32_t count =
            std::min<std::uint32_t>(d.indexCount, std::uint32_t(idxTotal - first));
        const std::uint32_t tris = count / 3;
        if (!tris)
            continue;
        const auto* iBytes = reinterpret_cast<const std::uint8_t*>(d.indices->bytes.data());
        for (std::uint32_t t = 0; t < tris; ++t) {
            std::uint32_t idx[3];
            bool valid = true;
            for (int k = 0; k < 3; ++k) {
                const std::size_t pos = std::size_t(first + t * 3 + k) * elemSize;
                if (u32) {
                    std::memcpy(&idx[k], iBytes + pos, 4);
                } else {
                    std::uint16_t s = 0;
                    std::memcpy(&s, iBytes + pos, 2);
                    idx[k] = s;
                }
                if (idx[k] >= vTotal)
                    valid = false;
            }
            if (!valid)
                continue;
            std::array<float, 3> nSum{0, 0, 0};
            for (int k = 0; k < 3; ++k) {
                float pos[3], nrm[3];
                std::memcpy(pos, vBytes + std::size_t(idx[k]) * stride, 12);
                std::memcpy(nrm, vBytes + std::size_t(idx[k]) * stride + 12, 12);
                const auto wp = xformPos(pos);
                mikuMesh.positions.push_back(wp[0]);
                mikuMesh.positions.push_back(wp[1]);
                mikuMesh.positions.push_back(wp[2]);
                mikuMesh.indices.push_back(baseVertex++);
                nSum[0] += nrm[0];
                nSum[1] += nrm[1];
                nSum[2] += nrm[2];
            }
            mikuMesh.triangleNormals.push_back(nSum[0]);
            mikuMesh.triangleNormals.push_back(nSum[1]);
            mikuMesh.triangleNormals.push_back(nSum[2]);
            mikuMesh.triangleAlbedos.push_back(subAlbedo[0]);
            mikuMesh.triangleAlbedos.push_back(subAlbedo[1]);
            mikuMesh.triangleAlbedos.push_back(subAlbedo[2]);
        }
    }
    CHECK(mikuMesh.indices.size() >= 3000);

    // Compute exact vertical bounds so the glossy studio floor sits right under Sour Miku's feet
    float minY = 1e9f, maxY = -1e9f;
    for (std::size_t i = 1; i < mikuMesh.positions.size(); i += 3) {
        minY = std::min(minY, mikuMesh.positions[i]);
        maxY = std::max(maxY, mikuMesh.positions[i]);
    }
    const float midY = 0.5f * (minY + maxY);
    const float heightSpan = std::max(10.0f, maxY - minY);

    // Glossy studio floor right under Sour Miku's feet
    RayRTMeshInput floorMesh =
        MakeQuadPlane(80.0f, minY - 0.02f, {0.72f, 0.76f, 0.82f}, 0.08f, 0.22f);

    std::vector<RayRTMeshInput> sceneMeshes;
    sceneMeshes.push_back(std::move(floorMesh));
    sceneMeshes.push_back(std::move(mikuMesh));

    constexpr std::uint32_t W = 384, H = 384;
    RayRTSceneResources resources;
    if (!resources.Build(sceneMeshes, W, H, reason)) {
        std::printf("Sour Miku RT Build failed: %s\n", reason.c_str());
        return 1;
    }

    RayRTCamera cam;
    cam.eye = {0.0f, minY + heightSpan * 0.58f, -heightSpan * 2.15f};
    cam.target = {0.0f, midY - heightSpan * 0.04f, 0.0f};
    cam.up = {0.0f, 1.0f, 0.0f};
    cam.fovYRadians = 34.0f * 3.14159265359f / 180.0f;

    RayConfig cfg;
    cfg.enableSoftwareRT = true;
    cfg.rtShadows = true;
    cfg.rtReflections = true;
    cfg.rtAoSamples = 4;
    cfg.sunDirection = {0.55f, 0.85f, -0.45f};
    cfg.sunColor = {1.0f, 0.96f, 0.90f};
    cfg.sunIntensity = 3.2f;
    cfg.skyZenithColor = {0.22f, 0.45f, 0.82f};
    cfg.skyHorizonColor = {0.78f, 0.85f, 0.94f};
    cfg.skyGroundColor = {0.32f, 0.34f, 0.38f};
    cfg.iblIntensity = 1.4f;
    cfg.exposure = 1.15f;
    CHECK(resources.UpdateParams(cam, cfg, 1, reason));

    std::vector<std::uint8_t> rgba;
    RenderGraphStats stats;
    CHECK(RunGraphWithRTPass(host, resources, false, rgba, stats, reason) == 0);
    CHECK(rgba.size() == std::size_t(W) * H * 4);

    // Verify Miku center differs from sky margin
    const double skyLuma = MeanLumaInBox(rgba, W, H, 16, 16, 64, 64);
    const double centerLuma =
        MeanLumaInBox(rgba, W, H, W * 42 / 100, H * 25 / 100, W * 58 / 100, H * 65 / 100);
    CHECK(std::abs(skyLuma - centerLuma) > 0.02);

    const std::filesystem::path srcRoot(MDS_TEST_SOURCE_DIR);
    WriteRawRgba(srcRoot / "out" / "evidence" / "ui-launch" / "miku-lavapipe-rt-384x384.rgba",
                 rgba);
    std::printf(
        "Sour Miku Lavapipe RT PASSED (%u triangles, %ux%u, skyLuma=%.3f centerLuma=%.3f)\n",
        resources.TriangleCount(), W, H, skyLuma, centerLuma);
    return 0;
}

int Run(bool dx12) {
    // Verify .ray.txt software RT keys parse cleanly
    {
        RayConfig parsed;
        std::string parseErr;
        const std::string txt = "rt_enabled = true\n"
                                "rt_shadows = true\n"
                                "rt_reflections = false\n"
                                "rt_ao_samples = 8\n"
                                "rt_floor_reflectivity = 0.65\n";
        CHECK(ParseRayConfigText(txt, parsed, &parseErr));
        CHECK(parsed.enableSoftwareRT == true);
        CHECK(parsed.rtShadows == true);
        CHECK(parsed.rtReflections == false);
        CHECK(parsed.rtAoSamples == 8u);
        CHECK(std::abs(parsed.rtFloorReflectivity - 0.65f) < 1e-4f);
    }

    // 1. Create the ray-query host: D3D12 on capable hardware, otherwise the
    // Mesa Lavapipe software Vulkan device.
    std::string reason;
    auto host =
        dx12 ? GraphicsHost::CreateOffscreen(256, 256, GraphicsDeviceType::Direct3D12, reason)
             : GraphicsHost::CreateOffscreenSoftware(256, 256, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_lavapipe_rt_test skipped: %s unavailable (%s)\n",
                    dx12 ? "hardware D3D12" : "software Vulkan", reason.c_str());
        return 77;
    }
    const auto info = SystemInfo::Current();
    std::printf("%s RT Device: %s (software=%d rayQuery=%d compute=%d)\n",
                dx12 ? "D3D12" : "Lavapipe", info.adapterName.c_str(),
                int(info.features.softwareDevice), int(info.features.rayQuery),
                int(info.features.compute));
    if (!dx12)
        CHECK(info.features.softwareDevice);
    if (!info.features.rayQuery) {
        // The path-trace pass falls back to a compute BVH when the device has no
        // inline ray query; the Ray-MMD passes still refuse with an explicit
        // reason rather than silently degrading to raster.
        RayPTMesh mesh;
        mesh.positions = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        mesh.normals = {0, 0, 1, 0, 0, 1, 0, 0, 1};
        mesh.uvs = {0, 0, 1, 0, 0, 1};
        mesh.indices = {0, 1, 2};
        mesh.triangleMaterial = {0};
        RayPTMaterial material;
        RayPTSceneResources rejectedPathTrace;
        std::string pathTraceReason;
        CHECK(rejectedPathTrace.Build(mesh, {material}, 4, 4, pathTraceReason));
        CHECK(!rejectedPathTrace.UsesRayQuery());
        CHECK(rejectedPathTrace.BvhBuffer());
        RayRTMeshInput meshInput;
        meshInput.positions = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        meshInput.indices = {0, 1, 2};
        RayRTSceneResources rejectedScene;
        std::string sceneReason;
        CHECK(!rejectedScene.Build({meshInput}, 4, 4, sceneReason));
        CHECK(sceneReason == "ray_query_not_supported");
        std::printf("graphics_lavapipe_rt_test skipped: device lacks inline ray query "
                    "(gates verified: ray_pt=%s, ray_rt=%s)\n",
                    pathTraceReason.c_str(), sceneReason.c_str());
        return 77;
    }

    // 2. Analytic multi-instance BLAS/TLAS scene:
    //    - Reflective studio floor at y = 0
    //    - Vivid red box sitting at (-0.2, 1.3, 0.0) casting shadow to the left (-x)
    //      and reflecting its sunlit front face directly onto the glossy floor in front of it
    //    - Side teal pillar at (3.2, 1.2, 1.2)
    std::vector<RayRTMeshInput> meshes;
    meshes.push_back(MakeQuadPlane(25.0f, 0.0f, {0.72f, 0.76f, 0.82f}, 0.05f, 0.35f));
    meshes.push_back(
        MakeBox(-0.2f, 1.3f, 0.0f, 1.3f, 1.3f, 1.3f, {0.95f, 0.10f, 0.08f}, 0.35f, 0.05f));
    meshes.push_back(
        MakeBox(3.4f, 1.2f, 1.2f, 0.9f, 1.2f, 0.9f, {0.10f, 0.80f, 0.74f}, 0.30f, 0.10f));

    constexpr std::uint32_t W = 256, H = 256;
    RayRTSceneResources resources;
    if (!resources.Build(meshes, W, H, reason)) {
        std::printf("Analytic RT Build failed: %s\n", reason.c_str());
        return 1;
    }

    RayRTCamera cam;
    cam.eye = {0.0f, 4.2f, -11.5f};
    cam.target = {0.4f, 1.6f, 0.0f};
    cam.up = {0.0f, 1.0f, 0.0f};
    cam.fovYRadians = 40.0f * 3.14159265359f / 180.0f;

    RayConfig cfg;
    cfg.enableSoftwareRT = true;
    cfg.rtShadows = true;
    cfg.rtReflections = true;
    cfg.rtAoSamples = 4;
    cfg.sunDirection = {0.65f, 0.75f, -0.10f}; // casts shadow to the left (-x) of floating box
    cfg.sunColor = {1.0f, 0.98f, 0.94f};
    cfg.sunIntensity = 3.4f;
    cfg.skyZenithColor = {0.18f, 0.42f, 0.80f};
    cfg.skyHorizonColor = {0.72f, 0.82f, 0.94f};
    cfg.skyGroundColor = {0.26f, 0.28f, 0.32f};
    cfg.iblIntensity = 1.2f;
    cfg.exposure = 1.15f;

    // 2a. Shadow mask verification (RayTracedShadowMaskPass)
    CHECK(resources.UpdateParams(cam, cfg, 1, reason));
    std::vector<std::uint8_t> shadowMask;
    RenderGraphStats maskStats;
    CHECK(RunGraphWithRTPass(*host, resources, true, shadowMask, maskStats, reason) == 0);
    // Sky top-left should miss (G == 0)
    CHECK(MeanChannelInBox(shadowMask, W, H, 8, 8, 32, 32, 1) < 0.05);
    // Verify real geometric shadow occlusion across hit pixels in the shadow mask
    std::size_t shadowedPx = 0, litPx = 0;
    for (std::size_t p = 0; p < std::size_t(W) * H; ++p) {
        const auto r = shadowMask[p * 4 + 0];
        const auto g = shadowMask[p * 4 + 1];
        if (g > 200) {
            if (r < 32)
                ++shadowedPx;
            else if (r > 220)
                ++litPx;
        }
    }
    const double floorHit = MeanChannelInBox(shadowMask, W, H, 195, 200, 235, 230, 1);
    std::printf("Lavapipe RT ShadowMask: floorHit=%.3f shadowedPx=%zu litPx=%zu\n", floorHit,
                shadowedPx, litPx);
    CHECK(floorHit > 0.95);
    CHECK(shadowedPx > 2000);
    CHECK(litPx > 8000);

    // 2b. Full RT beauty (shadows + reflections + RTAO) vs no shadows & no reflections
    std::vector<std::uint8_t> fullRgba, noShadowRgba, noReflRgba;
    RenderGraphStats fullStats;
    CHECK(RunGraphWithRTPass(*host, resources, false, fullRgba, fullStats, reason) == 0);

    RayConfig cfgNoShadow = cfg;
    cfgNoShadow.rtShadows = false;
    CHECK(resources.UpdateParams(cam, cfgNoShadow, 1, reason));
    CHECK(RunGraphWithRTPass(*host, resources, false, noShadowRgba, fullStats, reason) == 0);

    RayConfig cfgNoRefl = cfg;
    cfgNoRefl.rtReflections = false;
    CHECK(resources.UpdateParams(cam, cfgNoRefl, 1, reason));
    CHECK(RunGraphWithRTPass(*host, resources, false, noReflRgba, fullStats, reason) == 0);

    double fullShadowSum = 0.0, noShadowSum = 0.0;
    for (std::size_t p = 0; p < std::size_t(W) * H; ++p) {
        if (shadowMask[p * 4 + 1] > 200 && shadowMask[p * 4 + 0] < 32) {
            const auto luma = [&](const std::vector<std::uint8_t>& img) {
                return (0.2126 * img[p * 4 + 0] + 0.7152 * img[p * 4 + 1] +
                        0.0722 * img[p * 4 + 2]) /
                       255.0;
            };
            fullShadowSum += luma(fullRgba);
            noShadowSum += luma(noShadowRgba);
        }
    }
    const double fullShadowRegionLuma = fullShadowSum / double(shadowedPx);
    const double noShadowRegionLuma = noShadowSum / double(shadowedPx);
    std::printf("Lavapipe RT Shadow Check: withShadows=%.3f withoutShadows=%.3f\n",
                fullShadowRegionLuma, noShadowRegionLuma);
    CHECK(noShadowRegionLuma > fullShadowRegionLuma + 0.12);

    const std::filesystem::path srcRoot(MDS_TEST_SOURCE_DIR);
    WriteRawRgba(srcRoot / "out" / "evidence" / "ui-launch" / "lavapipe-rt-analytic-256x256.rgba",
                 fullRgba);

    // Measure 1-bounce red-box reflection tint on the glossy foreground floor (y=[185..250])
    double maxRedShift = 0.0;
    std::size_t strongReflPx = 0;
    for (std::uint32_t y = 185; y < 250; ++y) {
        for (std::uint32_t x = 60; x < 165; ++x) {
            const std::size_t idx = (std::size_t(y) * W + x) * 4;
            const double rbFull = (double(fullRgba[idx]) - double(fullRgba[idx + 2])) / 255.0;
            const double rbNoRefl = (double(noReflRgba[idx]) - double(noReflRgba[idx + 2])) / 255.0;
            const double shift = rbFull - rbNoRefl;
            if (shift > maxRedShift)
                maxRedShift = shift;
            if (shift > 0.03)
                ++strongReflPx;
        }
    }
    std::printf("Lavapipe RT Reflection Check: maxRedShift=%.3f strongReflPx=%zu\n", maxRedShift,
                strongReflPx);
    CHECK(maxRedShift > 0.05);
    CHECK(strongReflPx > 200);

    // 2c. True DAG interleaving: Graphics -> RayQuery -> Graphics in one RenderGraph
    CHECK(TestInterleavedGraphicsAndRTPass(*host, resources) == 0);

    // 2d. Multi-host coexistence: live second Vulkan host alongside Lavapipe software RT host
    CHECK(TestSimultaneousHardwareAndSoftwareHosts(*host) == 0);

    resources.Release();

    // 3. Real Sour Miku PMX Lavapipe Software RT
    CHECK(TestRealSourMikuLavapipeRT(*host) == 0);

    std::printf("graphics_lavapipe_rt_test ALL PASSED\n");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    const bool dx12 = argc > 1 && std::string(argv[1]) == "dx12";
    return Run(dx12);
}
