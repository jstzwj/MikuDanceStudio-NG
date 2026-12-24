// Isolate each production hybrid pass on a front-facing plane. No full-scene
// composite, driver-specific image baseline or external model is required.
#include "ray_visual_fixture.hpp"
#include "mikudancestudio/ray_hybrid_passes.hpp"

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;
using namespace mikudancestudio::ray::test_util;
using namespace mikudancestudio::ray::visual;

namespace {
constexpr int Size = 32;
constexpr int Pixels = Size * Size;
constexpr float CellSize = 0.5f;
constexpr float Smoothness = 0.75f;
constexpr float Phi = 4.f;
constexpr Pixel Sky{0.125f, 0.5f, 0.75f, 1.f};
constexpr Pixel Emitter{0.875f, 0.25f, 0.125f, 1.f};

void Require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

Image ReadTexture(ComputeTextureHandle handle, unsigned width = Size, unsigned height = Size) {
    std::string reason;
    RenderTargetReadback rb{width, height, GraphicsFormat::Rgba16Float, {}};
    rb.bytes.resize(width * height * 8);
    Require(
        Graphics::ReadComputeTexture(handle, rb.bytes.data(), width * 8, rb.bytes.size(), reason),
        reason);
    return Decode(rb);
}

template <class T> std::vector<T> ReadBuffer(GraphicsBufferHandle handle, std::size_t count) {
    std::string reason;
    std::vector<T> values(count);
    Require(Graphics::ReadBuffer(handle, values.data(), count * sizeof(T), reason), reason);
    return values;
}

void Execute(RenderGraph& graph) {
    std::string reason;
    Require(graph.End(reason), reason);
    GraphicsFence fence;
    Require(bool(graph.Execute(&fence, &reason)), reason);
    Require(!fence.IsValid() || fence.Wait(15000), "GPU fence timeout");
}

// Pixel centers cover [-1,1] at z=2. The left half sees a rectangular
// emitter at z=1. The right half sees a spatially uniform sky.
RaySceneInputs Plane() {
    RaySceneInputs scene;
    scene.width = scene.height = Size;
    scene.camera.view = scene.camera.viewInverse = RayIdentityMatrix();
    scene.camera.proj = RayPerspectiveFovLH(2.f * std::atan(0.5f), 1.f, 0.1f, 10.f);
    scene.camera.tanHalfFovX = scene.camera.tanHalfFovY = 0.5f;
    auto& cfg = scene.config;
    cfg.sunDirection = {0, 0, -1};
    cfg.sunIntensity = 0;
    cfg.iblIntensity = 1;
    cfg.skyZenithColor = cfg.skyHorizonColor = cfg.skyGroundColor = {Sky[0], Sky[1], Sky[2]};
    cfg.hybridSunAngularRadius = 0;
    cfg.hybridRtaoRadius = 0.1f;
    cfg.hybridSurfelCellSize = CellSize;
    cfg.hybridSurfelRaysPerSurfel = 16;
    cfg.hybridSvgf = true;
    cfg.hybridSvgfPhiColor = Phi;
    cfg.hybridSvgfAtrousIterations = RayHybridRtResources::kMaxAtrousIterations;
    return scene;
}

void Prepare(RayHybridRtResources& rt, const RaySceneInputs& scene) {
    std::string reason;
    Require(rt.UpdateParams(scene, true, true, reason, true, true), reason);
    Require(rt.UpdateSurfelGiParams(scene, reason, true, true), reason);
    Require(rt.UpdateSsrPtParams(scene, false, reason, true, true), reason);
}

void Build(RayHybridRtResources& rt, const RaySceneInputs& scene, float opacity = 1.0f) {
    RayPTMesh mesh;
    mesh.positions = {-8, -8, 1, 0, -8, 1, 0, 8, 1, -8, 8, 1};
    mesh.normals = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    mesh.indices = {0, 1, 2, 0, 2, 3};
    mesh.triangleMaterial = {0, 0};
    std::vector<RayPTMaterial> materials(1);
    materials[0].albedo = {0, 0, 0};
    materials[0].emission = {Emitter[0], Emitter[1], Emitter[2]};
    materials[0].opacity = opacity;
    std::string reason;
    Require(rt.Build(mesh, Size, Size, reason, RayPTTraversal::ComputeBvh, &materials), reason);
    Require(rt.EnsureSurfelGiResources(Size, Size, reason), reason);
    Require(rt.EnsureSsrPtResources(Size, Size, reason), reason);
    Prepare(rt, scene);
}

// The native frame requires an RGBA8 final target even for a float readback.
void AddSink(RenderGraph& graph, RenderGraphTextureHandle input) {
    auto sink = graph.AddPass("RGBA8 output");
    sink.ReadTexture(input);
    auto output = sink.CreateTransientTexture(TargetDesc(Size, Size, GraphicsFormat::Rgba8Unorm));
    sink.UseColorBuffer(output, 0, LoadOp::Clear, StoreOp::Store, {0, 0, 0, 1});
    graph.SetFinalOutput(output);
}

// Each dispatch has fresh G-Buffer inputs. Only explicitly imported
// compute resources survive between dispatches.
struct FlatGraph {
    RenderGraph graph;
    RenderGraphTextureHandle normal, depth;
    unsigned width, height;
    FlatGraph(unsigned w = Size, unsigned h = Size) : width(w), height(h) {
        std::string reason;
        Require(graph.Begin(reason), reason);
        normal = Clear("normal", {0.5f, 0.5f, 0, 0});
        depth = Clear("depth", {2, 0, 0.75f, 1});
        AddSink(graph, depth);
    }

    RenderGraphTextureHandle Clear(const char* label, Color color) {
        auto pass = graph.AddPass(label);
        auto handle =
            pass.CreateTransientTexture(TargetDesc(width, height, GraphicsFormat::Rgba16Float));
        pass.UseColorBuffer(handle, 0, LoadOp::Clear, StoreOp::Store, color);
        return handle;
    }
    RenderGraphBufferHandle Buffer(GraphicsBufferHandle handle) {
        return graph.ImportBuffer(handle);
    }
    ComputeTextureHandle Texture(ComputeTextureHandle handle) {
        return graph.ImportComputeTexture(handle);
    }
    void Run(unsigned expectedDispatches = 1) {
        Execute(graph);
        Require(graph.Stats().computePasses == expectedDispatches, "unexpected dispatch count");
    }
};

void CheckMotion(GraphicsHost& host, const std::string& prefix) {
    RayProgramLibrary library;
    std::string reason;
    Require(library.Initialize(reason), reason);
    auto scene = Plane();
    scene.prevView = scene.camera.view;
    scene.prevViewProj = scene.camera.proj;
    CpuMesh quad = MakeQuad(0.5f, 0.5f, false);
    RayMeshDraw draw;
    draw.mesh = UploadMesh(quad, reason);
    Require(bool(draw.mesh), reason);
    draw.material.doubleSided = true;
    draw.material.albedo[3] = 1;
    draw.world = Translation(0, 0, 2);
    draw.prevWorld = Translation(0.25f, 0.125f, 2);
    draw.hasPrevWorld = true;
    scene.draws.push_back(draw);
    for (auto& v : quad.vertices) {
        v.nx = v.px - 0.125f;
        v.ny = v.py - 0.25f;
        v.nz = v.pz;
    }
    const auto deformed = UploadMesh(quad, reason);
    Require(bool(deformed), reason);
    auto render = [&](const char* name, Pixel motion) {
        RayGraphHandles handles;
        RenderGraph graph(host);
        Require(graph.Begin(reason), reason);
        graph.AddPass<RayMotionVectorPass>("motion", library, scene, handles);
        const auto output = Snapshot(graph, library, handles.motionVectorMap, Size, Size);
        AddSink(graph, handles.motionVectorMap);
        Execute(graph);
        RenderTargetReadback rb;
        Require(host.ReadTarget(output, rb, reason), reason);
        Image expected(Pixels);
        for (int y = 8; y < 24; ++y)
            for (int x = 8; x < 24; ++x)
                expected[y * Size + x] = motion;
        Require(Compare(prefix + name, Size, expected, Decode(rb), 0.001f, 0.0002), name);
    };
    scene.hasPrevCamera = false;
    render("motion_first", {0, 0, 2, 1});
    scene.hasPrevCamera = true;
    render("motion_rigid", {0.125f, -0.0625f, 2, 1});
    scene.draws[0].motionMesh = deformed;
    render("motion_deformed", {0.0625f, 0.0625f, 2, 1});
    scene.draws[0].prevWorld = Translation(0, 0, -1);
    render("motion_behind_camera", {});
    Graphics::Destroy(deformed);
    Graphics::Destroy(draw.mesh);
    library.Shutdown();
}

Image TraceShadow(RayHybridRtResources& rt) {
    FlatGraph g(rt.Width(), rt.Height());
    g.graph.AddPass<RayHybridShadowAoPass>(
        "shadow", rt, g.normal, g.depth, g.Buffer(rt.ShadowAoParamsBuffer()),
        RenderGraphAccelerationStructureHandle{}, g.Buffer(rt.BvhBuffer()),
        g.Buffer(rt.PositionsBuffer()), g.Buffer(rt.NormalsBuffer()), g.Buffer(rt.IndicesBuffer()),
        g.Buffer(rt.TriMaterialBuffer()), g.Buffer(rt.MaterialsBuffer()),
        g.graph.ImportTexture(rt.AlbedoAtlasTexture()), g.Texture(rt.RawShadowAoTexture()));
    g.Run();
    return ReadTexture(rt.RawShadowAoTexture(), rt.TraceWidth(), rt.TraceHeight());
}

Image CheckShadow(RayHybridRtResources& rt, const std::string& prefix) {
    const auto actual = TraceShadow(rt);
    Image expected(Pixels);
    for (int i = 0; i < Pixels; ++i) {
        expected[i] = {float(i % Size >= Size / 2), 0.75f, 0, 0};
        Require(std::abs(actual[i][2]) <= 1 && std::abs(actual[i][3]) <= 1, "invalid bent normal");
    }
    Require(Compare(prefix + "shadow_ao", Size, expected, actual, 0.001f, 0.0002, 2), "shadow/ao");
    return actual;
}

// The legacy stage uses light sheets with opacity exactly at the cutout
// threshold. Only opaque emitters should occlude the ambient hemisphere.
void CheckEmitterCoverage() {
    auto scene = Plane();
    scene.config.hybridRtaoRadius = 2.0f;
    scene.config.hybridRtaoSamples = 8;
    for (float opacity : {0.5f, 1.0f}) {
        RayHybridRtResources rt;
        Build(rt, scene, opacity);
        const auto raw = TraceShadow(rt);
        float mean = 0.f;
        for (const auto& sample : raw)
            mean += sample[1] / Pixels;
        if (opacity < 1.0f)
            Require(std::abs(mean - 0.75f) < 0.001f, "blended emitter blocked ambient rays");
        else
            Require(mean < 0.65f, "opaque emitter lost ambient occlusion");
    }
}

Image TraceReflection(RayHybridRtResources& rt, bool hit) {
    FlatGraph g;
    auto material = g.Clear("mirror", {0, 0, 0, 1});
    auto ssr = g.Clear("SSR", {0.25f, 0.75f, 0.5f, hit ? 1.f : 0.f});
    g.graph.AddPass<RayHybridSsrPtFallbackPass>(
        "reflection", rt, material, g.normal, g.depth, ssr, g.Buffer(rt.SsrPtParamsBuffer()),
        RenderGraphAccelerationStructureHandle{}, g.Buffer(rt.BvhBuffer()),
        g.Buffer(rt.PositionsBuffer()), g.Buffer(rt.NormalsBuffer()), g.Buffer(rt.IndicesBuffer()),
        g.Buffer(rt.TriMaterialBuffer()), g.Buffer(rt.MaterialsBuffer()),
        g.Buffer(rt.DummySurfelPoolBuffer()), g.Buffer(rt.DummySurfelStampBuffer()),
        g.graph.ImportTexture(rt.AlbedoAtlasTexture()),
        g.graph.ImportTexture(rt.DummyWhiteTexture()), g.Texture(rt.RawReflectionTexture()));
    g.Run();
    return ReadTexture(rt.RawReflectionTexture());
}

Image CheckReflection(RayHybridRtResources& rt, const std::string& prefix) {
    Image actual;
    for (bool hit : {true, false}) {
        actual = TraceReflection(rt, hit);
        Image expected(Pixels);
        for (int i = 0; i < Pixels; ++i) {
            const bool left = i % Size < Size / 2;
            expected[i] = hit ? Pixel{0.25f, 0.75f, 0.5f, 1} : (left ? Emitter : Sky);
            const float distance = actual[i][3];
            if (!hit)
                Require(left ? (distance > 0.9f && distance < 1.3f) : distance == 1000.f,
                        "PT hit distance");
        }
        Require(Compare(prefix + (hit ? "ssr_hit" : "ssr_miss"), Size, expected, actual, 0.002f,
                        0.001, hit ? 4 : 3),
                "SSR/PT fallback");
    }
    return actual;
}

// Match the three float4 fields of SurfelData in ray_hybrid_surfel_gi.hlsl.
struct Surfel {
    Pixel positionRadius, normalWeight, radianceAge;
};
static_assert(sizeof(Surfel) == 48);
constexpr unsigned Slots = RayHybridRtResources::kSurfelTotalSlots;

unsigned PlaneCell(const Pixel& p) {
    const auto coord = [](float x) { return unsigned(int(std::floor(x / CellSize))); };
    const unsigned hash =
        coord(p[0]) * 73856093u ^ coord(p[1]) * 19349663u ^ coord(p[2]) * 83492791u;
    const unsigned state = hash * 747796405u + 2891336453u;
    const unsigned word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return ((word >> 22u) ^ word) & (RayHybridRtResources::kSurfelHashCells - 1u);
}

void TraceSurfels(RayHybridRtResources& rt) {
    FlatGraph g;
    g.graph.AddPass<RayHybridSurfelTracePass>(
        "trace", rt, g.Buffer(rt.SurfelTraceParamsBuffer()), g.Buffer(rt.SurfelPoolOutBuffer()),
        g.Buffer(rt.SurfelPoolInBuffer()), g.Buffer(rt.SurfelStampBuffer()),
        RenderGraphAccelerationStructureHandle{}, g.Buffer(rt.BvhBuffer()),
        g.Buffer(rt.PositionsBuffer()), g.Buffer(rt.NormalsBuffer()), g.Buffer(rt.IndicesBuffer()),
        g.Buffer(rt.TriMaterialBuffer()), g.Buffer(rt.MaterialsBuffer()),
        g.graph.ImportTexture(rt.AlbedoAtlasTexture()),
        g.graph.ImportTexture(rt.DummyWhiteTexture()));
    g.Run();
}

// Each live surfel contributes once, even when multiple cells share a bucket.
Image Gather(const std::vector<Surfel>& active) {
    Image expected(Pixels);
    for (int i = 0; i < Pixels; ++i) {
        const float x = 2.f * (i % Size + 0.5f) / Size - 1;
        const float y = 1 - 2.f * (i / Size + 0.5f) / Size;
        float total = 0;
        for (const auto& s : active) {
            const auto& p = s.positionRadius;
            const float distance = std::hypot(x - p[0], y - p[1]) / p[3];
            const float u = (std::max)(0.f, 1.f - distance * distance);
            const float weight = u * u * (3 - 2 * u);
            total += weight;
            for (int c = 0; c < 3; ++c)
                expected[i][c] += weight * s.radianceAge[c];
        }
        if (total <= 1.e-4f) {
            expected[i] = {};
            continue;
        }
        for (int c = 0; c < 3; ++c)
            expected[i][c] /= total;
        expected[i][3] = (std::min)(2 * total, 1.f);
    }
    return expected;
}

void AllocateSurfels(RayHybridRtResources& rt) {
    FlatGraph g;
    const auto pool = g.Buffer(rt.SurfelPoolInBuffer());
    const auto stamp = g.Buffer(rt.SurfelStampBuffer());
    g.graph.AddPass<RayHybridSurfelAllocatePass>("allocate", rt, g.normal, g.depth,
                                                 g.Buffer(rt.SurfelAllocateParamsBuffer()), pool,
                                                 stamp, false);
    g.graph.AddPass<RayHybridSurfelAllocatePass>("resolve", rt, g.normal, g.depth,
                                                 g.Buffer(rt.SurfelResolveParamsBuffer()), pool,
                                                 stamp, true);
    g.Run(2);
}

Image SampleGi(RayHybridRtResources& rt) {
    {
        FlatGraph g;
        g.graph.AddPass<RayHybridSurfelSamplePass>(
            "sample", rt, g.normal, g.depth, g.Buffer(rt.SurfelSampleParamsBuffer()),
            g.Buffer(rt.SurfelPoolOutBuffer()), g.Buffer(rt.SurfelStampBuffer()),
            g.Texture(rt.RawSurfelGiTexture()));
        g.Run();
    }
    return ReadTexture(rt.RawSurfelGiTexture());
}

Image CheckSurfels(RayHybridRtResources& rt, const std::string& prefix) {
    AllocateSurfels(rt);
    auto allocated = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
    const auto stamps = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), 2 * Slots);
    Require(std::all_of(stamps.begin() + Slots, stamps.end(), [](unsigned v) { return v == 0; }),
            "surfel candidates survived resolve");
    // Replay the same contended tiles against an independent, empty cache.
    RayHybridRtResources replay;
    Build(replay, Plane());
    AllocateSurfels(replay);
    const auto repeated = ReadBuffer<Surfel>(replay.SurfelPoolInBuffer(), Slots);
    Require(stamps == ReadBuffer<unsigned>(replay.SurfelStampBuffer(), 2 * Slots),
            "surfel allocation stamps changed on replay");
    std::vector<unsigned> slots;
    Image allocation(Pixels);
    for (unsigned slot = 0; slot < Slots; ++slot) {
        const auto& surfel = allocated[slot];
        const auto& p = surfel.positionRadius;
        Require(p == repeated[slot].positionRadius, "surfel slot winner changed on replay");
        if (!stamps[slot]) {
            Require(p[3] == 0, "orphan surfel");
            continue;
        }
        Require(std::abs(p[0]) < 1 && std::abs(p[1]) < 1 && p[2] == 2 &&
                    std::abs(p[3] - 0.95f * CellSize) < 1.e-5f,
                "surfel position/radius");
        Require(surfel.normalWeight == Pixel{0, 0, -1, 0} &&
                    surfel.radianceAge == Pixel{0, 0, 0, float(stamps[slot])},
                "surfel normal/initial radiance");
        Require(slot / RayHybridRtResources::kSurfelSlotsPerCell == PlaneCell(p),
                "incorrect surfel hash bucket");
        slots.push_back(slot);
        const int x = int((1 + p[0]) * Size / 2);
        const int y = int((1 - p[1]) * Size / 2);
        Require(x < Size && y < Size, "surfel outside image");
        Require(allocation[y * Size + x][3] == 0, "duplicate surfel at pixel");
        allocation[y * Size + x] = {1, 1, 1, 1};
    }
    Require(slots.size() >= 12 && slots.size() <= 64, "invalid active surfel count");
    if (!CaptureDirectory().empty())
        WriteImage(CaptureDirectory() / prefix / "surfel_allocate", Size, allocation);
    std::printf("[PASS] %ssurfel_allocate: %zu active slots\n", prefix.c_str(), slots.size());

    TraceSurfels(rt);
    const auto traced = ReadBuffer<Surfel>(rt.SurfelPoolOutBuffer(), Slots);
    std::vector<Surfel> active;
    Image predicted(Pixels), measured(Pixels);
    for (unsigned slot : slots) {
        const auto& s = traced[slot];
        const auto& p = s.positionRadius;
        Require(p == allocated[slot].positionRadius && s.normalWeight == Pixel{0, 0, -1, 1} &&
                    s.radianceAge[3] == float(stamps[slot]),
                "incorrect first trace weight/stamp");
        const int x = int((1 + p[0]) * Size / 2);
        const int y = int((1 - p[1]) * Size / 2);
        // Diffuse view factor of a parallel half-plane. Allow finite panel
        // extent, ray bias and finite sampling of the hemisphere.
        const float f = 0.5f * (1 - p[0] / std::hypot(p[0], 1.f));
        for (int c = 0; c < 3; ++c) {
            predicted[y * Size + x][c] = Sky[c] + f * (Emitter[c] - Sky[c]);
            measured[y * Size + x][c] = s.radianceAge[c];
        }
        active.push_back(s);
    }
    Require(Compare(prefix + "surfel_trace", Size, predicted, measured, 0.22f, 0.025, 3),
            "surfel trace");
    const auto raw = SampleGi(rt);
    Require(Compare(prefix + "surfel_sample", Size, Gather(active), raw, 0.002f, 0.0006),
            "surfel gather");
    return raw;
}

void CheckExpiry(RayHybridRtResources& rt, const RaySceneInputs& scene) {
    const auto before = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
    rt.ResetHistory();
    std::string reason;
    Require(rt.UpdateSurfelGiParams(scene, reason), reason);
    TraceSurfels(rt);
    for (const auto& s : ReadBuffer<Surfel>(rt.SurfelPoolOutBuffer(), Slots))
        Require(s.positionRadius[3] == 0 && s.normalWeight[3] == 0,
                "stale surfel survived history reset");
    // Allocation prefers unused slots to eviction. Exhaust one bucket's
    // capacity with independent generations before checking reuse.
    for (unsigned generation = 0; generation < RayHybridRtResources::kSurfelSlotsPerCell;
         ++generation) {
        rt.ResetHistory();
        Require(rt.UpdateSurfelGiParams(scene, reason), reason);
        AllocateSurfels(rt);
    }
    const auto after = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
    const auto fresh = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
    unsigned recycled = 0;
    for (unsigned slot = 0; slot < Slots; ++slot) {
        if (before[slot] && after[slot] > before[slot]) {
            Require(fresh[slot].normalWeight[3] == 0 &&
                        fresh[slot].radianceAge == Pixel{0, 0, 0, float(after[slot])},
                    "recycled surfel retained stale history");
            ++recycled;
        }
    }
    Require(recycled > 0, "no expired surfel slot reused");
    std::printf("[PASS] expired surfels invalidated and %u slots recycled\n", recycled);
}

// (-1,-1,4) and (1,1,4) share a bucket. Seed both and a distinct center
// sample so a duplicate visit changes the normalized color deterministically.
void CheckHashCollision(RayHybridRtResources& rt, const std::string& prefix) {
    const std::vector<Surfel> active = {
        {{-0.0625f, -0.0625f, 2, 0.475f}, {0, 0, -1, 1}, {1, 0, 0, 1}},
        {{0.5625f, 0.5625f, 2, 0.475f}, {0, 0, -1, 1}, {0, 1, 0, 1}},
        {{0.1875f, 0.1875f, 2, 0.475f}, {0, 0, -1, 1}, {0, 0, 1, 1}}};
    Require(PlaneCell(active[0].positionRadius) == PlaneCell(active[1].positionRadius),
            "collision fixture no longer shares a bucket");
    auto stamps = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
    const auto stamp = *std::max_element(stamps.begin(), stamps.end());
    std::fill(stamps.begin(), stamps.end(), 0u);
    std::vector<Surfel> pool(Slots);
    for (unsigned i = 0; i < active.size(); ++i) {
        const auto slot =
            PlaneCell(active[i].positionRadius) * RayHybridRtResources::kSurfelSlotsPerCell + i;
        pool[slot] = active[i];
        stamps[slot] = stamp;
    }
    std::string reason;
    Require(Graphics::WriteBuffer(rt.SurfelPoolOutBuffer(),
                                  {pool.data(), pool.size() * sizeof(Surfel)}, reason),
            reason);
    Require(Graphics::WriteBuffer(rt.SurfelStampBuffer(),
                                  {stamps.data(), stamps.size() * sizeof(unsigned)}, reason),
            reason);
    Require(
        Compare(prefix + "surfel_collision", Size, Gather(active), SampleGi(rt), 0.002f, 0.0006),
        "surfel collision changed weights");
}

enum class Signal {
    ShadowAo,
    Gi,
    Reflection
};

// The three shader records share the length/depth pair at byte offset 16.
struct History {
    std::uint32_t payload[4];
    float length, depth;
    std::uint32_t packed[2];
};
static_assert(sizeof(History) == 32);

struct Chain {
    Signal signal;
    std::string name;
    const Image& raw;
    ComputeTextureHandle ping[2];
    GraphicsBufferHandle history;
};

std::vector<History> RunTemporal(RayHybridRtResources& rt, const Chain& chain, Color motion) {
    FlatGraph g(rt.Width(), rt.Height());
    const auto mv = g.Clear("prev UV delta", motion);
    const auto history = g.Buffer(chain.history);
    const auto dest = g.Texture(chain.ping[0]);
    switch (chain.signal) {
    case Signal::ShadowAo:
        g.graph.AddPass<RayHybridSvgfTemporalPass>(
            "shadow temporal", rt, g.normal, g.depth, mv, g.Buffer(rt.SvgfTemporalParamsBuffer()),
            g.Buffer(rt.PrevHistoryBuffer()), history, g.Texture(rt.RawShadowAoTexture()), dest,
            g.Texture(rt.BentNormalTexture()));
        break;
    case Signal::Gi:
        g.graph.AddPass<RayHybridGiSvgfTemporalPass>(
            "gi temporal", rt, g.normal, g.depth, mv, g.Buffer(rt.GiSvgfTemporalParamsBuffer()),
            g.Buffer(rt.PrevGiHistoryBuffer()), history, g.Texture(rt.RawSurfelGiTexture()), dest);
        break;
    case Signal::Reflection:
        g.graph.AddPass<RayHybridReflSvgfTemporalPass>(
            "reflection temporal", rt, g.Clear("surface", {0, 0, 0, Smoothness}), g.normal, g.depth,
            mv, g.Buffer(rt.ReflSvgfTemporalParamsBuffer()), g.Buffer(rt.PrevReflHistoryBuffer()),
            history, g.Texture(rt.RawReflectionTexture()), dest);
        break;
    }
    g.Run();
    return ReadBuffer<History>(chain.history, chain.raw.size());
}

void CheckHalfResolution(unsigned width, unsigned height) {
    RayHybridRtResources rt;
    auto scene = Plane();
    scene.width = width;
    scene.height = height;
    scene.config.hybridHalfRes = true;
    scene.config.hybridRtaoSamples = 1;
    scene.config.hybridSvgfAtrousIterations = 1;
    std::string reason;
    Build(rt, Plane());
    Require(rt.EnsureRenderTargets(width, height, reason, true), reason);
    Require(rt.UpdateParams(scene, true, true, reason, true, true), reason);
    const auto raw = TraceShadow(rt);
    Chain chain{
        Signal::ShadowAo, "half resolution", raw, {rt.AtrousTexture(0)}, rt.CurrHistoryBuffer()};
    auto seed = RunTemporal(rt, chain, {0, 0, 2, 1});
    // Uniform ages would hide a fractional shift. Alternate both axes.
    for (unsigned i = 0; i < seed.size(); ++i)
        seed[i].length = 1.f + float((i % rt.TraceWidth() + i / rt.TraceWidth()) % 2);
    Require(
        Graphics::WriteBuffer(chain.history, {seed.data(), seed.size() * sizeof(History)}, reason),
        reason);
    rt.CommitFrame();
    Require(rt.UpdateParams(scene, true, true, reason, true, true), reason);
    chain.history = rt.CurrHistoryBuffer();
    const auto stationary = RunTemporal(rt, chain, {0, 0, 2, 1});
    for (unsigned i = 0; i < seed.size(); ++i)
        Require(std::abs(stationary[i].length - seed[i].length - 1.f) < 0.001f,
                "stationary half-resolution history shifted");

    FlatGraph g(width, height);
    g.graph.AddPass<RayHybridSvgfAtrousPass>(
        "half resolution resolve", rt, g.normal, g.depth, g.Buffer(rt.SvgfAtrousParamsBuffer(0)),
        g.Texture(rt.AtrousTexture(0)), g.Texture(rt.BentNormalTexture()),
        g.Texture(rt.AtrousTexture(1)), g.Texture(rt.OutputShadowTexture()),
        g.Texture(rt.OutputSsdoTexture()), true);
    g.Run();
    const auto shadow = ReadTexture(rt.OutputShadowTexture(), width, height);
    const auto ao = ReadTexture(rt.OutputSsdoTexture(), width, height);
    // Both widths put the occluder edge between traced columns 14 and 16.
    for (unsigned y = 0; y < height; ++y)
        Require(std::abs(shadow[y * width + 15][0] - 0.5f) < 0.001f, "asymmetric upsample");
    float maxError = 0.f;
    for (const auto& pixel : ao) {
        Require(std::isfinite(pixel[3]), "non-finite AO");
        maxError = (std::max)(maxError, std::abs(pixel[3] - 0.75f));
    }
    std::printf("half-res %ux%u max AO error %.6f\n", width, height, maxError);
    Require(maxError < 0.001f, "flat AO changed during upsampling");

    const auto moving = RunTemporal(rt, chain, {1.f / width, 0, 2, 1});
    for (unsigned i = 0; i < seed.size(); ++i) {
        if (i % rt.TraceWidth() + 1 < rt.TraceWidth())
            Require(std::abs(moving[i].length - 2.5f) < 0.001f,
                    "one full-resolution pixel should move half a history texel");
    }

    // A uniform frame of one-ray misses must retain evidence of partial
    // coverage. Mean 0.5 over two frames plus one sample at 0.75 gives 7/12.
    const float oldAo = 0.5f;
    for (auto& record : seed) {
        record.length = 2.f;
        std::memcpy(&record.payload[1], &oldAo, sizeof(oldAo));
    }
    Require(Graphics::WriteBuffer(rt.PrevHistoryBuffer(),
                                  {seed.data(), seed.size() * sizeof(History)}, reason),
            reason);
    RunTemporal(rt, chain, {0, 0, 2, 1});
    for (auto pixel : ReadTexture(chain.ping[0], rt.TraceWidth(), rt.TraceHeight()))
        Require(std::abs(pixel[1] - 7.f / 12.f) < 0.001f, "one-ray AO history over-clamped");

    // A foreground strand and the uncovered surface can have the same normal
    // and differ by just 2% in Z. Neither it nor invalid motion may reuse AO.
    for (const Color motion : {Color{0, 0, 2.04f, 1}, Color{0, 0, 0, 0}}) {
        const auto revealed = RunTemporal(rt, chain, motion);
        for (const auto& record : revealed)
            Require(record.length == 1.f, "disocclusion reused foreground history");
        for (auto pixel : ReadTexture(chain.ping[0], rt.TraceWidth(), rt.TraceHeight()))
            Require(std::abs(pixel[1] - 0.75f) < 0.001f, "stale AO on revealed surface");
    }
}

void Temporal(RayHybridRtResources& rt, const Chain& chain, int frame) {
    const auto records = RunTemporal(rt, chain, {1.f / Size, 0, frame == 2 ? 4.f : 2.f, 1});
    Image expected(Pixels), actual(Pixels);
    const auto covered = [&](int i) {
        return chain.signal != Signal::Gi || chain.raw[i][3] > 0.01f;
    };
    for (int i = 0; i < Pixels; ++i) {
        // Second frame points one pixel right; the last column has no match.
        // The third frame deliberately has an incompatible previous depth.
        const bool reuse = frame == 1 && i % Size != Size - 1 && covered(i + 1);
        expected[i] = {float(covered(i)) + float(reuse), 2, 0, 0};
        actual[i] = {records[i].length, records[i].depth, 0, 0};
    }
    Require(Compare(chain.name + "_history_" + std::to_string(frame), Size, expected, actual,
                    0.001f, 0.0001),
            "history reprojection/depth rejection");
}

// Deform a six-triangle occluder across the receiver. The moving edge
// leaves its original BVH bounds while the receiver and camera stay fixed.
void CheckAnimation(const std::string& prefix) {
    RayHybridRtResources rt;
    auto scene = Plane();
    scene.config.hybridSurfelTimeSlice = 2;
    RayPTMesh mesh;
    for (unsigned row = 0; row <= 3; ++row) {
        const float y = float(row) - 1.5f;
        mesh.positions.insert(mesh.positions.end(), {-2, y, 1, 0, y, 1});
        mesh.normals.insert(mesh.normals.end(), {0, 0, 1, 0, 0, 1});
        if (row < 3) {
            const unsigned v = 2 * row;
            mesh.indices.insert(mesh.indices.end(), {v, v + 1, v + 3, v, v + 3, v + 2});
        }
    }
    std::vector<RayPTMaterial> materials(1);
    std::string reason;
    const auto update = [&](bool atlasChanged) {
        Require(rt.BuildGeometrySplit({}, {}, 17, mesh, materials, atlasChanged, reason,
                                      RayPTTraversal::ComputeBvh),
                reason);
    };
    for (unsigned frame = 0; frame < 6; ++frame) {
        const int edge = Size / 2 - 4 + 2 * int(frame);
        for (unsigned row = 0; row <= 3; ++row)
            mesh.positions[6 * row + 3] = 2.f * edge / Size - 1.f;
        update(frame == 0);
        Require(rt.EnsureRenderTargets(Size, Size, reason), reason);
        Require(rt.EnsureSurfelGiResources(Size, Size, reason), reason);
        Require(rt.EnsureSsrPtResources(Size, Size, reason), reason);
        Require(rt.FrameIndex() == frame, "deformation restarted the sampling sequence");
        Prepare(rt, scene);
        const auto shadow = TraceShadow(rt);
        Image expected(Pixels);
        for (int i = 0; i < Pixels; ++i)
            expected[i][0] = float(i % Size >= edge);
        Require(Compare(prefix + "moving_shadow_" + std::to_string(frame), Size, expected, shadow,
                        0.001f, 0.0005, 1),
                "deformed BVH bounds");
        const auto reflection = TraceReflection(rt, false);
        AllocateSurfels(rt);
        TraceSurfels(rt);
        const auto gi = SampleGi(rt);
        const Chain chains[] = {
            {Signal::ShadowAo, "shadow", shadow, {rt.AtrousTexture(0)}, rt.CurrHistoryBuffer()},
            {Signal::Gi, "gi", gi, {rt.GiAtrousTexture(0)}, rt.CurrGiHistoryBuffer()},
            {Signal::Reflection,
             "reflection",
             reflection,
             {rt.ReflAtrousTexture(0)},
             rt.CurrReflHistoryBuffer()}};
        for (const auto& chain : chains) {
            const auto history = RunTemporal(rt, chain, {0, 0, 2, 1});
            const auto accumulated =
                std::count_if(history.begin(), history.end(),
                              [&](const History& h) { return h.length == float(frame + 1); });
            Require(accumulated > Pixels / 2, chain.name + " lost stable receiver history");
            if (chain.signal == Signal::ShadowAo) {
                const auto filtered = ReadTexture(chain.ping[0]);
                for (int i = 0; i < Pixels; ++i) {
                    const int x = i % Size;
                    // The 3x3 clamp permits a penumbra at the current edge only.
                    if (x == edge - 1 || x == edge)
                        continue;
                    const bool stable = x < Size / 2 - 5 || x > Size / 2 + 6;
                    const float error = std::abs(filtered[i][0] - expected[i][0]);
                    Require(error <= (stable ? 0.001f : 0.081f),
                            "temporal shadow flicker or trail outside moving edge");
                }
            }
        }
        rt.CommitFrame();
    }
    const auto pool = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
    Require(std::any_of(pool.begin(), pool.end(),
                        [](const Surfel& s) { return s.normalWeight[3] >= 3; }),
            "animation discarded surfel history");
    // An index change with identical counts must invalidate the old hit mapping.
    std::swap(mesh.indices[0], mesh.indices[1]);
    update(false);
    Require(!rt.HasHistory() && !rt.HasGiHistory() && !rt.HasReflHistory() && rt.FrameIndex() == 0,
            "incompatible topology kept history");
    Prepare(rt, scene);
    rt.CommitFrame();
    materials[0].opacity = 0.5f;
    update(false);
    Require(rt.FrameIndex() == 0, "opacity change kept history");
    Prepare(rt, scene);
    rt.CommitFrame();
    update(true);
    Require(rt.FrameIndex() == 0, "atlas change kept history");
    std::printf("[PASS] %sanimated geometry, temporal stability and invalidation\n",
                prefix.c_str());
}

Image Atrous(RayHybridRtResources& rt, const Chain& chain, unsigned iteration) {
    FlatGraph g;
    const bool final = iteration + 1 == RayHybridRtResources::kMaxAtrousIterations;
    const auto input = g.Texture(chain.ping[iteration % 2]);
    const auto output = g.Texture(chain.ping[(iteration + 1) % 2]);
    switch (chain.signal) {
    case Signal::ShadowAo:
        g.graph.AddPass<RayHybridSvgfAtrousPass>(
            "shadow wavelet", rt, g.normal, g.depth, g.Buffer(rt.SvgfAtrousParamsBuffer(iteration)),
            input, g.Texture(rt.BentNormalTexture()), output, g.Texture(rt.OutputShadowTexture()),
            g.Texture(rt.OutputSsdoTexture()), final);
        break;
    case Signal::Gi:
        g.graph.AddPass<RayHybridGiSvgfAtrousPass>(
            "gi wavelet", rt, g.normal, g.depth, g.Buffer(rt.GiSvgfAtrousParamsBuffer(iteration)),
            input, output, g.Texture(rt.OutputGiTexture()), final);
        break;
    case Signal::Reflection:
        g.graph.AddPass<RayHybridReflSvgfAtrousPass>(
            "reflection wavelet", rt, g.Clear("surface", {0, 0, 0, Smoothness}), g.normal, g.depth,
            g.Buffer(rt.ReflSvgfAtrousParamsBuffer(iteration)), input, output,
            g.Texture(rt.OutputReflectionTexture()), final);
        break;
    }
    g.Run();
    return ReadTexture(output);
}

float Luma(const Pixel& p) {
    return 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
}

template <class Visitor> void Neighbors(int i, int step, Visitor visit) {
    const int x = i % Size, y = i / Size;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            const int u = x + dx * step, v = y + dy * step;
            if (u >= 0 && u < Size && v >= 0 && v < Size)
                visit(v * Size + u, (dx == 0 ? 1.f : 0.5f) * (dy == 0 ? 1.f : 0.5f));
        }
    }
}

// First-frame temporal output carries the original signal and the unweighted
// population variance of the covered 3x3 neighborhood.
Image InitialMoments(const Chain& chain) {
    Image result = chain.raw;
    const bool shadow = chain.signal == Signal::ShadowAo;
    const auto valid = [&](int i) { return chain.signal != Signal::Gi || chain.raw[i][3] > 0.01f; };
    for (int i = 0; i < Pixels; ++i) {
        if (!valid(i)) {
            result[i][3] = -1;
            continue;
        }
        for (int c = 0; c < (shadow ? 2 : 1); ++c) {
            double sum = 0, sum2 = 0, count = 0;
            Neighbors(i, 1, [&](int j, float) {
                if (!valid(j))
                    return;
                double value = shadow ? chain.raw[j][c] : Luma(chain.raw[j]);
                sum += value;
                sum2 += value * value;
                ++count;
            });
            result[i][shadow ? c + 2 : 3] = float(sum2 / count - (sum / count) * (sum / count));
        }
    }
    return result;
}

// Independent CPU wavelet reference for a flat surface. No geometry weights
// are needed; shadow and AO have separate variances, RGB uses luminance.
Image Wavelet(const Image& source, Signal signal, int step) {
    const bool shadow = signal == Signal::ShadowAo;
    const float phi = signal == Signal::Reflection ? Phi * (0.5f + 0.85f * (1 - Smoothness)) : Phi;
    Image result = source;
    for (int i = 0; i < Pixels; ++i) {
        if (source[i][3] < 0)
            continue;
        for (int c = 0; c < (shadow ? 2 : 1); ++c) {
            const int varianceChannel = shadow ? c + 2 : 3;
            float weight = 0, variance = 0;
            Neighbors(i, 1, [&](int j, float kernel) {
                if (source[j][3] < 0)
                    return;
                weight += kernel;
                variance += kernel * source[j][varianceChannel];
            });
            const float sigma = phi * std::sqrt((std::max)(variance / weight, 0.0001f)) + 0.001f;
            const auto value = [&](int k) { return shadow ? source[k][c] : Luma(source[k]); };
            Pixel sum{};
            weight = 0;
            Neighbors(i, step, [&](int j, float kernel) {
                if (source[j][3] < 0)
                    return;
                const float w = kernel * std::exp(-std::abs(value(i) - value(j)) / sigma);
                weight += w;
                for (int k = c; k < (shadow ? c + 1 : 3); ++k)
                    sum[k] += w * source[j][k];
                sum[varianceChannel] += w * w * source[j][varianceChannel];
            });
            for (int k = c; k < (shadow ? c + 1 : 3); ++k)
                result[i][k] = sum[k] / weight;
            result[i][varianceChannel] = sum[varianceChannel] / (weight * weight);
        }
    }
    return result;
}

void CheckFilters(RayHybridRtResources& rt, const Chain& chain) {
    auto input = ReadTexture(chain.ping[0]);
    Require(Compare(chain.name + "_temporal", Size, InitialMoments(chain), input, 0.0015f, 0.0005),
            "temporal moments");
    for (unsigned iteration = 0; iteration < RayHybridRtResources::kMaxAtrousIterations;
         ++iteration) {
        const auto expected = Wavelet(input, chain.signal, 1 << iteration);
        input = Atrous(rt, chain, iteration);
        Require(Compare(chain.name + "_atrous_" + std::to_string(iteration), Size, expected, input,
                        0.002f, 0.0006),
                "wavelet iteration");
    }
    if (chain.signal == Signal::ShadowAo) {
        Image shadow(Pixels), ssdo = ReadTexture(rt.BentNormalTexture());
        for (int i = 0; i < Pixels; ++i) {
            shadow[i] = {input[i][0], input[i][0], input[i][0], 1};
            ssdo[i][3] = input[i][1];
        }
        Require(Compare(chain.name + "_shadow", Size, shadow, ReadTexture(rt.OutputShadowTexture()),
                        0.001f, 0.0005),
                "shadow resolve");
        Require(Compare(chain.name + "_ssdo", Size, ssdo, ReadTexture(rt.OutputSsdoTexture()),
                        0.001f, 0.0005),
                "SSDO resolve");
    } else {
        for (auto& p : input)
            p[3] = p[3] >= 0 ? 1.f : 0.f;
        const auto resolved =
            chain.signal == Signal::Gi ? rt.OutputGiTexture() : rt.OutputReflectionTexture();
        Require(
            Compare(chain.name + "_resolve", Size, input, ReadTexture(resolved), 0.001f, 0.0005),
            "RGB resolve");
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    const std::string backend = argv[1];
    GraphicsDeviceType device;
    if (backend == "d3d11")
        device = GraphicsDeviceType::Direct3D11;
    else if (backend == "d3d12")
        device = GraphicsDeviceType::Direct3D12;
    else if (backend == "vulkan")
        device = GraphicsDeviceType::Vulkan;
    else
        return 2;
    try {
        std::string reason;
        auto host = GraphicsHost::CreateOffscreen(Size, Size, device, reason);
        if (!host) {
            std::printf("[SKIP] %s unavailable: %s\n", backend.c_str(), reason.c_str());
            return 77;
        }
        GraphicsHost::BindScope bind(*host);
        const auto info = Graphics::Info();
        if (!info.features.compute ||
            !info.QueryFormat(GraphicsFormat::Rgba16Float, FormatUsage::Render).render) {
            std::printf("[SKIP] %s missing compute/FP16\n", backend.c_str());
            return 77;
        }
        const auto prefix = backend + "/";
        CheckMotion(*host, prefix);
        CheckEmitterCoverage();
        CheckHalfResolution(Size, Size);
        CheckHalfResolution(Size - 1, Size - 3);
        CheckAnimation(prefix);
        RayHybridRtResources rt;
        const auto scene = Plane();
        Build(rt, scene);
        const auto shadow = CheckShadow(rt, prefix);
        const auto reflection = CheckReflection(rt, prefix);
        const auto gi = CheckSurfels(rt, prefix);
        for (int frame = 0; frame < 3; ++frame) {
            if (frame)
                Prepare(rt, scene);
            const Chain chains[] = {{Signal::ShadowAo,
                                     prefix + "shadow_ao",
                                     shadow,
                                     {rt.AtrousTexture(0), rt.AtrousTexture(1)},
                                     rt.CurrHistoryBuffer()},
                                    {Signal::Gi,
                                     prefix + "gi",
                                     gi,
                                     {rt.GiAtrousTexture(0), rt.GiAtrousTexture(1)},
                                     rt.CurrGiHistoryBuffer()},
                                    {Signal::Reflection,
                                     prefix + "reflection",
                                     reflection,
                                     {rt.ReflAtrousTexture(0), rt.ReflAtrousTexture(1)},
                                     rt.CurrReflHistoryBuffer()}};
            for (const auto& chain : chains) {
                Temporal(rt, chain, frame);
                if (!frame)
                    CheckFilters(rt, chain);
            }
            rt.CommitFrame();
        }
        CheckExpiry(rt, scene);
        CheckHashCollision(rt, prefix);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[FAIL] %s: %s\n", backend.c_str(), e.what());
        return 1;
    }
    return 0;
}
