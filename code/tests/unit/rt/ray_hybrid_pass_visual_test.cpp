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

void Build(RayHybridRtResources& rt, const RaySceneInputs& scene, float opacity = 1.0f,
           float blockerDepth = 1.0f) {
    RayPTMesh mesh;
    mesh.positions = {-8, -8, blockerDepth, 0,  -8, blockerDepth,
                      0,  8,  blockerDepth, -8, 8,  blockerDepth};
    mesh.normals = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    mesh.indices = {0, 1, 2, 0, 2, 3};
    mesh.triangleMaterial = {0, 0};
    std::vector<RayPTMaterial> materials(1);
    materials[0].albedo = {0, 0, 0};
    materials[0].emission = {Emitter[0], Emitter[1], Emitter[2]};
    materials[0].opacity = opacity;
    std::string reason;
    Require(
        rt.Build(mesh, scene.width, scene.height, reason, RayPTTraversal::ComputeBvh, &materials),
        reason);
    Require(rt.EnsureSurfelGiResources(scene.width, scene.height, reason), reason);
    Require(rt.EnsureSsrPtResources(scene.width, scene.height, reason), reason);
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

Image TraceShadow(RayHybridRtResources& rt, float depth = 2.f) {
    FlatGraph g(rt.Width(), rt.Height());
    if (depth != 2.f)
        g.depth = g.Clear("distant receiver", {depth, 0, 1, 1});
    g.graph.AddPass<RayHybridShadowAoPass>(
        "shadow", rt, g.normal, g.depth, g.Buffer(rt.ShadowAoParamsBuffer()),
        RenderGraphAccelerationStructureHandle{}, g.Buffer(rt.BvhBuffer()),
        g.Buffer(rt.PositionsBuffer()), g.Buffer(rt.NormalsBuffer()), g.Buffer(rt.IndicesBuffer()),
        g.Buffer(rt.TriMaterialBuffer()), g.Buffer(rt.MaterialsBuffer()),
        g.graph.ImportTexture(rt.AlbedoAtlasTexture()), g.Texture(rt.RawShadowAoTexture()),
        g.Texture(rt.AtrousTexture(1)), g.Buffer(rt.GlassLightBuffer()));
    g.Run();
    return ReadTexture(rt.RawShadowAoTexture(), rt.TraceWidth(), rt.TraceHeight());
}

// A 4 cm gap at z=32 used to fit entirely inside the AO origin
// offset. Check the raw rays, independently of temporal reconstruction.
void CheckDistantContact() {
    auto scene = Plane();
    scene.config.hybridRtaoSamples = 32;
    scene.config.hybridRtaoRadius = .5f;
    RayHybridRtResources rt;
    Build(rt, scene, 1.f, 31.96f);
    const auto raw = TraceShadow(rt, 32.f);
    const auto center = Size / 2 * Size + Size / 2;
    Require(raw[center - 2][1] < .1f, "RTAO skipped a nearby blocker at distance");
    Require(raw[center + 1][1] > .9f, "RTAO darkened the open receiver");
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
// The projected edge of the half-plane bisects each disk in the center
// column. Verify the actual rays before SVGF can mask sampling bias.
void CheckSoftShadow() {
    auto scene = Plane();
    scene.camera.view = Translation(1.f / Size, 0, 0);
    scene.camera.viewInverse = Translation(-1.f / Size, 0, 0);
    scene.config.hybridSunAngularRadius = .12f;
    scene.config.hybridShadowSamples = 1;
    scene.config.hybridRtaoSamples = 4;
    scene.config.hybridRtaoRadius = 2.f;
    RayHybridRtResources rt;
    Build(rt, scene);
    std::array<float, Size> visible{};
    constexpr int frames = 16;
    for (int frame = 0; frame < frames; ++frame) {
        Prepare(rt, scene);
        const auto raw = TraceShadow(rt);
        for (unsigned y = 0; y < Size; ++y) {
            const auto center = y * Size + Size / 2;
            Require(raw[center - 3][0] == 0.f && raw[center + 3][0] == 1.f,
                    "soft shadow exceeded disk");
            const auto sample = raw[center][0];
            Require(sample == 0.f || sample == 1.f, "single shadow ray was filtered");
            visible[y] += sample;
        }
        if (!frame) {
            scene.config.hybridShadowSamples = 16;
            Prepare(rt, scene);
            const auto multi = TraceShadow(rt);
            for (unsigned i = 0; i < Pixels; ++i) {
                if (i % Size == Size / 2)
                    Require(std::abs(multi[i][0] - .5f) <= 1.f / 16.f, "multi-ray penumbra bias");
                for (unsigned c = 1; c < 4; ++c)
                    Require(multi[i][c] == raw[i][c], "changing shadow rays perturbed RTAO");
            }
            scene.config.hybridShadowSamples = 1;
        }
        rt.CommitFrame();
    }
    for (float count : visible)
        Require(std::abs(count - .5f * frames) <= 2.f, "single-ray penumbra did not converge");
}

// Move the occluder independently of the G-buffer. A valid receiver motion
// vector alone cannot detect this shadow crossing a stationary surface.
void CheckMovingPenumbra(bool halfRes, bool contact, bool pan) {
    auto scene = Plane();
    scene.config.hybridHalfRes = halfRes;
    scene.config.hybridShadowSamples = 1;
    scene.config.hybridSunAngularRadius = .20f;
    scene.config.hybridSvgfAtrousIterations = 2;
    const float z = contact ? 1.988f : 1.f;
    RayPTMesh mesh;
    mesh.positions = {-3, -3, z, 0, -3, z, 0, 3, z, -3, 3, z};
    mesh.normals = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    mesh.indices = {0, 1, 2, 0, 2, 3};
    mesh.triangleMaterial = {0, 0};
    std::vector<RayPTMaterial> materials(1);
    RayHybridRtResources rt;
    std::string reason;
    float previous = 0, squareError = 0;
    constexpr int warmup = 10, steps = 6;
    for (int f = 0; f < warmup + steps * 2; ++f) {
        const int tick = f - warmup + 1;
        const float offset = tick <= 0 ? 0.f : 1.25f * (tick <= steps ? tick : 2 * steps - tick);
        const float edge = Size / 2.f - 4.f + offset;
        const float camera = pan ? offset : 0.f;
        mesh.positions[3] = mesh.positions[6] = 2.f * (edge - camera) / Size - 1.f;
        scene.camera.view = Translation(2.f * camera / Size, 0, 0);
        scene.camera.viewInverse = Translation(-2.f * camera / Size, 0, 0);
        Require(rt.BuildGeometrySplit({}, {}, 17, mesh, materials, f == 0, reason,
                                      RayPTTraversal::ComputeBvh),
                reason);
        FlatGraph g;
        RayGraphHandles handles;
        handles.gbufferOpaque[1] = g.normal;
        handles.gbufferOpaque[3] = g.depth;
        handles.motionVectorMap = g.Clear("receiver motion", {(previous - camera) / Size, 0, 2, 1});
        Require(AddRayHybridShadowAoPasses(g.graph, rt, scene, handles, true, false, &reason),
                reason);
        Execute(g.graph);
        const auto result = ReadTexture(rt.OutputShadowTexture());
        // A symmetric solar disk conserves the integrated blocked width.
        float width = 0;
        for (int i = 0; i < Pixels; ++i) {
            const float v = result[i][0];
            Require(v >= 0.f && v <= 1.f, "invalid sun visibility");
            width += (1.f - v) / Size;
            if (contact && tick == 0) {
                const int x = i % Size;
                if (x <= edge - 2 || x >= edge)
                    Require(std::abs(v - float(x >= edge)) < 0.18f, "lost contact edge");
            }
        }
        if (tick > 0)
            squareError += (width - edge) * (width - edge);
        previous = camera;
        rt.CommitFrame();
    }
    const float rms = std::sqrt(squareError / (steps * 2));
    Require(rms < (pan       ? 0.4f
                   : contact ? 0.8f
                             : 1.55f),
            "moving shadow RMS in pixels: " + std::to_string(rms));
}

void CheckEmitterCoverage() {
    auto scene = Plane();
    for (float opacity : {.49f, .5f, .51f}) {
        RayHybridRtResources rt;
        Build(rt, scene, opacity);
        const auto sheet = TraceShadow(rt);
        Require(std::abs(sheet[Size * Size / 2 + 4][0] - (1.f - opacity)) < .001f,
                "blended sheet crossed an alpha threshold");
    }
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

Image TraceReflection(RayHybridRtResources& rt, bool hit, bool glass = false,
                      float opaqueBlue = 0.f) {
    const auto output = glass ? rt.GlassTexture() : rt.RawReflectionTexture();
    FlatGraph g(glass ? rt.ReflWidth() : Size, glass ? rt.ReflHeight() : Size);
    auto material = g.Clear("mirror", {0, 0, opaqueBlue, 1});
    auto ssr = g.Clear("SSR", {0.25f, 0.75f, 0.5f, hit ? 1.f : 0.f});
    g.graph.AddPass<RayHybridSsrPtFallbackPass>(
        "reflection", rt, material, g.normal, g.depth, ssr, g.Buffer(rt.SsrPtParamsBuffer()),
        RenderGraphAccelerationStructureHandle{}, g.Buffer(rt.BvhBuffer()),
        g.Buffer(rt.PositionsBuffer()), g.Buffer(rt.NormalsBuffer()), g.Buffer(rt.IndicesBuffer()),
        g.Buffer(rt.TriMaterialBuffer()), g.Buffer(rt.MaterialsBuffer()),
        g.Buffer(rt.DummySurfelPoolBuffer()), g.Buffer(rt.DummySurfelStampBuffer()),
        g.graph.ImportTexture(rt.AlbedoAtlasTexture()),
        g.graph.ImportTexture(rt.DummyWhiteTexture()), g.Texture(output), glass,
        glass ? g.Texture(rt.PreviousGlassTexture()) : ComputeTextureHandle{});
    g.Run();
    return ReadTexture(output, g.width, g.height);
}

// A unit-thick parallel slab under uniform radiance has a known optical path.
// Blue has no absorption and must conserve energy across both interfaces.
// Integrate the analytic slab response on the reference sensor. The input
// has extinction (2, 1, 0) in linear sRGB, so one band's optical density
// is the same linear combination of the red and green basis functions.
namespace spectrum {
using Float3 = std::array<float, 3>;
#include "../../../src/render/shaders/reference_spectrum.hlsli"
} // namespace spectrum

Pixel SlabResponse(float distance, Pixel source, bool includeReturns) {
    Pixel result{};
    constexpr double f = .04;
    for (unsigned band = 0; band < spectrum::SpectralBands; ++band) {
        const auto& basis = spectrum::SpectralBasis[band];
        const double a = std::exp(-distance * (2. * basis[0] + basis[1]));
        double light = source[0] * basis[0] + source[1] * basis[1] + source[2] * basis[2];
        double energy = (1 - f) * (1 - f) * a;
        if (includeReturns)
            energy = f + energy / (1 - f * a);
        for (int c = 0; c < 3; ++c)
            result[c] +=
                float(light * energy * spectrum::SpectralSensor[band][c] / spectrum::SpectralBands);
    }
    return result;
}

void CheckGlass() {
    RayPTMesh mesh;
    mesh.positions = {-5, -5, .5f,  5, -5, .5f,  5, 5, .5f,  -5, 5, .5f,
                      -5, -5, 1.5f, 5, -5, 1.5f, 5, 5, 1.5f, -5, 5, 1.5f};
    mesh.normals = {0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    mesh.indices = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7};
    mesh.triangleMaterial = {0, 0, 0, 0};
    // At x/z = 7.5/32 the ray reaches x = 0.492 without refraction. Snell's
    // law displaces the exit point so the ray hits this narrow strip at 0.412.
    mesh.positions.insert(mesh.positions.end(),
                          {.39f, -1, 2.1f, .435f, -1, 2.1f, .435f, 1, 2.1f, .39f, 1, 2.1f});
    mesh.normals.insert(mesh.normals.end(), {0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1});
    mesh.indices.insert(mesh.indices.end(), {8, 10, 9, 8, 11, 10});
    mesh.triangleMaterial.insert(mesh.triangleMaterial.end(), {1, 1});
    std::vector<RayPTMaterial> materials(2);
    materials[1].albedo.fill(0.f);
    materials[1].emission = {0.f, 0.f, 2.f};
    auto& slab = materials.front();
    slab.albedo = {0.f, .5f, 1.f};
    slab.transmission = 1.f;
    slab.opacity = .35f;
    slab.roughness = 0.f;
    slab.ior = 1.5f;
    slab.extinction.fill(2.f);
    RayHybridRtResources rt;
    auto scene = Plane();
    std::string reason;
    Require(rt.Build(mesh, Size, Size, reason, RayPTTraversal::ComputeBvh, &materials), reason);
    Require(rt.EnsureGlassResources(Size, Size, reason), reason);
    Require(!rt.SsrPtValid(), "glass allocated reflection history");
    Require(rt.UpdateSsrPtParams(scene, false, reason, true, false, true), reason);
    const auto standalone = TraceReflection(rt, true, true);
    Require(rt.EnsureSsrPtResources(Size, Size, reason, true), reason);
    Require(rt.EnsureGlassResources(Size, Size, reason), reason);
    Require(rt.UpdateSsrPtParams(scene, false, reason, true, false, false, true), reason);
    for (const auto& pixel : TraceReflection(rt, false, true))
        Require(pixel == Pixel{}, "glass outside mask");
    const auto glass = TraceReflection(rt, true, true);
    Require(glass == standalone, "half-resolution SSR changed glass");
    const auto center = (Size / 2) * Size + Size / 2;
    Require(glass[center][3] == 1.f, "glass coverage");
    constexpr float f = .04f;
    const auto strip = SlabResponse(1.f, {0, 0, 2, 1}, false);
    const float stripBlue = strip[2] + f * Sky[2];
    Require(std::abs(glass[center + 7][2] - stripBlue) < .03f && glass[center + 6][2] < .8f,
            "slab refraction");
    const auto transmitted = SlabResponse(1.f, Sky, true);
    for (int c = 0; c < 3; ++c)
        Require(std::abs(glass[center][c] - transmitted[c]) < .002f, "spectral transmission");
    // A stationary frame copies three lanes of every quad. Losing coverage
    // must clear all four, and restoring it must fit 256 rays in one group.
    // No SSR history or shadow/AO pass participates in these frames.
    {
        RayHybridRtResources history;
        auto still = Plane();
        Require(history.BuildGeometrySplit({}, {}, 17, mesh, materials, true, reason,
                                           RayPTTraversal::ComputeBvh),
                reason);
        Require(history.EnsureGlassResources(Size, Size, reason), reason);
        float opaqueBlue = 0.f;
        auto render = [&](bool mask, bool expectedReuse, bool allow = true) {
            Require(history.UpdateSsrPtParams(still, false, reason, allow, false, true), reason);
            Require(history.ReusingGlass() == expectedReuse, "glass history validity");
            const auto current = history.GlassTexture();
            Require(current.value != history.PreviousGlassTexture().value, "aliased glass history");
            auto image = TraceReflection(history, mask, true, opaqueBlue);
            history.CommitFrame();
            Require(history.GlassTexture().value == current.value,
                    "wrong glass output after commit");
            return image;
        };
        Require(render(true, false) == glass, "cold glass frame");
        for (int i = 0; i < 4; ++i)
            Require(render(true, true) == glass, "glass refresh phase");
        Require(render(false, true) == Image(Pixels), "glass mask retained stale history");
        Require(render(true, true) == glass, "glass queue lost disoccluded pixels");
        Require(render(true, false, false) == glass, "glass history bypass");
        still.camera.viewInverse = Translation(.1f, 0, 0);
        const auto pan = render(true, false);
        Require(pan != glass && render(true, true) == pan, "glass camera motion");
        still.camera.viewInverse = RayIdentityMatrix();
        Require(render(true, false) == glass, "glass stop after pan");
        still.config.skyZenithColor = still.config.skyHorizonColor =
            still.config.skyGroundColor = {.25f, .25f, .25f};
        const auto changed = render(true, false);
        Require(changed != glass && render(true, true) == changed, "glass lighting invalidation");
        auto moved = mesh;
        for (int i = 8; i < 12; ++i)
            moved.positions[3 * i] += .2f;
        Require(history.BuildGeometrySplit({}, {}, 17, moved, materials, false, reason,
                                           RayPTTraversal::ComputeBvh),
                reason);
        const auto refit = render(true, false);
        Require(refit != changed && render(true, true) == refit, "glass BVH refit");
        history.ResetHistory();
        Require(render(true, false) == refit, "glass reset");
        still.config.hybridSvgf = false;
        Require(render(true, false) == refit, "glass temporal disabled");
        still.config.hybridSvgf = true;
        still.width = Size - 1;
        still.height = Size - 3;
        Require(history.EnsureGlassResources(still.width, still.height, reason), reason);
        const auto resized = render(true, false);
        for (const auto& pixel : resized)
            Require(pixel[3] == 1.f, "partial glass tile");
        Require(render(true, true) == resized, "partial glass refresh");

        // Broaden the emitter into an opaque receiver at the fixture's
        // G-buffer depth. Varying its radiance distinguishes a true 1/4
        // refresh from both a frozen frame and a full retrace.
        auto receiver = mesh;
        for (int i = 8; i < 12; ++i) {
            receiver.positions[i * 3] = (i == 8 || i == 11) ? -2.f : 2.f;
            receiver.positions[i * 3 + 2] = 2.f;
        }
        // Include off-axis geometry in both BVH trees to force splits.
        // Interleave triangle materials to catch lost primitive IDs.
        for (unsigned i = 0; i < 8; ++i) {
            const auto base = std::uint32_t(receiver.positions.size() / 3);
            const float x = 10.f + i;
            receiver.positions.insert(receiver.positions.end(), {x, 0, 0, x, 1, 0, x, 0, 1});
            receiver.normals.insert(receiver.normals.end(), {1, 0, 0, 1, 0, 0, 1, 0, 0});
            receiver.indices.insert(receiver.indices.end(), {base, base + 1, base + 2});
            receiver.triangleMaterial.push_back(i & 1);
        }
        Require(history.BuildGeometrySplit({}, {}, 17, receiver, materials, false, reason,
                                           RayPTTraversal::ComputeBvh),
                reason);
        history.ResetHistory();
        auto previous = render(true, false);
        for (unsigned phase = 1; phase <= 4; ++phase) {
            opaqueBlue = .25f * phase;
            auto current = render(true, true);
            for (unsigned y = 10; y < 18; ++y) {
                for (unsigned x = 10; x < 18; ++x) {
                    const auto pixel = y * still.width + x;
                    const bool refresh = ((x & 1u) + 2u * (y & 1u)) == (phase & 3u);
                    Require(refresh ? current[pixel][2] > previous[pixel][2] + .15f
                                    : current[pixel] == previous[pixel],
                            "incorrect quad refresh");
                }
            }
            previous = current;
        }

        // A warm stationary history staggers neighboring quads. With a
        // changed receiver, every covered lane must refresh exactly once
        // over the next eight frames, even on the partial tile.
        for (unsigned phase = 5; phase <= 32; ++phase)
            previous = render(true, true);
        std::vector<unsigned> changes(previous.size());
        for (unsigned phase = 33; phase <= 40; ++phase) {
            opaqueBlue = float(phase - 32) * .1f;
            const auto current = render(true, true);
            for (unsigned y = 10; y < 18; ++y) {
                for (unsigned x = 10; x < 18; ++x) {
                    const auto pixel = y * still.width + x;
                    changes[pixel] += current[pixel] != previous[pixel];
                }
            }
            previous = current;
        }
        for (unsigned y = 10; y < 18; ++y) {
            for (unsigned x = 10; x < 18; ++x)
                Require(changes[y * still.width + x] == 1, "warm glass refresh cadence");
        }
    }

    // A rough interface must integrate different visible facets on
    // refresh. Discarding history must restart the exact cold sequence.
    {
        auto rough = materials;
        rough[0].roughness = .4f;
        RayHybridRtResources history;
        Require(history.Build(mesh, Size, Size, reason, RayPTTraversal::ComputeBvh, &rough),
                reason);
        Require(history.EnsureGlassResources(Size, Size, reason), reason);
        auto render = [&](bool reuse) {
            Require(history.UpdateSsrPtParams(scene, false, reason, true, false, true), reason);
            Require(history.ReusingGlass() == reuse, "rough glass history validity");
            auto result = TraceReflection(history, true, true);
            history.CommitFrame();
            return result;
        };
        const auto cold = render(false);
        Require(cold != glass, "rough glass used a smooth interface");
        auto updated = cold;
        for (unsigned i = 0; i < 4; ++i)
            updated = render(true);
        Require(updated != cold, "rough glass repeated the cold sequence");
        for (const auto& pixel : updated)
            Require(pixel[3] == 1.f && std::isfinite(pixel[2]), "rough glass coverage");
        history.ResetHistory();
        Require(render(false) == cold, "rough glass history reset");
    }

    Require(rt.UpdateParams(scene, true, false, reason), reason);
    const auto shadow = TraceShadow(rt);
    const auto tint = SlabResponse(1.f, {1, 1, 1, 1}, false);
    const float visibility = .2126f * tint[0] + .7152f * tint[1] + .0722f * tint[2];
    Require(std::abs(shadow[center][0] - visibility) < .002f, "glass shadow");

    {
        auto contact = Plane();
        contact.config.hybridRtaoSamples = 32;
        contact.config.hybridRtaoRadius = 2.f;
        Require(rt.UpdateParams(contact, false, true, reason), reason);
        const auto occlusion = TraceShadow(rt)[center][1];
        Require(occlusion > .15f && occlusion < .68f, "glass ambient contact");
    }

    // Include the entire SVGF and half-resolution resolve. Hue should
    // survive separately from the scalar variance and the AO normal.
    for (bool half : {false, true}) {
        scene.config.hybridHalfRes = half;
        FlatGraph g;
        RayGraphHandles handles;
        handles.gbufferOpaque[1] = g.normal;
        handles.gbufferOpaque[3] = g.depth;
        Require(AddRayHybridShadowAoPasses(g.graph, rt, scene, handles, true, false, &reason),
                reason);
        Execute(g.graph);
        const auto rgb = ReadTexture(rt.OutputShadowTexture())[center + 4];
        for (int c = 0; c < 3; ++c) {
            Require(std::abs(rgb[c] - tint[c]) < .015f, "colored glass shadow");
        }
    }

    // Opposing curved faces should move power toward the optical axis
    // without creating light, or accumulating last frame's splats.
    {
        auto lens = mesh;
        for (int i = 0; i < 8; ++i) {
            lens.normals[3 * i] = .5f * lens.positions[3 * i];
            lens.normals[3 * i + 1] = .5f * lens.positions[3 * i + 1];
        }
        auto lit = Plane();
        lit.config.sunIntensity = 1;
        lit.config.hybridHalfRes = false;
        lit.config.hybridSvgf = false;
        RayHybridRtResources focus;
        Require(focus.Build(lens, Size, Size, reason, RayPTTraversal::ComputeBvh, &materials),
                reason);
        float previous = 0.f;
        for (int frame = 0; frame < 3; ++frame) {
            FlatGraph g;
            RayGraphHandles handles;
            if (frame == 2)
                handles.glassMask = g.Clear("covered", {1, 1, 1, 1});
            handles.gbufferOpaque[1] = g.normal;
            handles.gbufferOpaque[3] = g.depth;
            Require(AddRayHybridShadowAoPasses(g.graph, focus, lit, handles, true, false, &reason),
                    reason);
            Execute(g.graph);
            const auto image = ReadTexture(focus.OutputShadowTexture());
            const float peak = image[center][2];
            if (frame == 2) {
                Require(peak < .1f, "projected focus reused through camera-side glass");
                continue;
            }
            float flux = 0.f;
            for (const auto& pixel : image)
                flux += pixel[2];
            Require(peak > 1.2f && image[center][0] < .25f * peak,
                    "caustic concentration and tint");
            Require(flux > .6f * image.size() && flux < 1.01f * image.size(), "caustic flux");
            Require(!frame || previous == peak, "caustic frame reset");
            previous = peak;
        }

        // A finite solar disk varies the splats each frame. Compare the
        // same sequence with and without feedback on a stationary receiver.
        lit.config.hybridSunAngularRadius = .08f;
        lit.config.hybridSvgfAtrousIterations = 1;
        auto run = [&](bool temporal) {
            lit.config.hybridSvgf = temporal;
            focus.ResetHistory();
            lit.config.sunDirection = {0, 0, -1};
            std::array<float, Pixels> previousFlux{};
            double delta = 0, sum = 0;
            for (unsigned frame = 0; frame <= 20; ++frame) {
                FlatGraph g;
                RayGraphHandles handles;
                if (frame == 17)
                    handles.motionVectorMap = g.Clear("pan", {1.f / Size, 0, 2, 1});
                if (frame == 18)
                    handles.motionVectorMap = g.Clear("invalid", {0, 0, 0, 0});
                if (frame == 19)
                    lit.config.sunDirection = {.01f, 0, -1};
                if (frame == 20)
                    handles.glassMask = g.Clear("covered", {1, 1, 1, 1});
                handles.gbufferOpaque[1] = g.normal;
                handles.gbufferOpaque[3] = g.depth;
                Require(
                    AddRayHybridShadowAoPasses(g.graph, focus, lit, handles, true, false, &reason),
                    reason);
                Execute(g.graph);
                focus.CommitFrame();
                // Isolate flux from direct visibility, which also varies over
                // the solar disk. History alternates after each committed frame.
                const auto light = ReadBuffer<std::uint16_t>(focus.GlassLightBuffer(), 16 * Pixels);
                const auto* plane = light.data() + (3 - (frame & 1)) * 4 * Pixels;
                float maxLen = 0;
                for (int i = 0; i < Pixels; ++i) {
                    const float blue = HalfToFloat(plane[4 * i + 2]);
                    const float len = HalfToFloat(plane[4 * i + 3]);
                    maxLen = std::max(maxLen, len);
                    Require(std::isfinite(blue) && blue >= 0 && blue <= 4.f, "invalid flux");
                    if (frame >= 6 && frame < 17) {
                        sum += blue;
                        delta += std::abs(blue - previousFlux[i]);
                    }
                    if (frame == 20)
                        Require(blue == 0.f, "caustic history behind a new glass surface");
                    previousFlux[i] = blue;
                }
                if (temporal && frame == 17)
                    Require(maxLen > 1.f && maxLen <= 3.f, "moving focus confidence");
                if (!temporal || frame == 18 || frame == 19)
                    Require(maxLen <= 1.f, "caustic history survived invalid reprojection");
                if (frame == 16 && temporal)
                    Require(maxLen > 6.f && maxLen <= 12.f, "invalid caustic history length");
            }
            return std::array<double, 2>{delta, sum};
        };
        const auto raw = run(false);
        const auto stable = run(true);
        std::printf("caustic delta %.3f -> %.3f, flux %.3f -> %.3f\n", raw[0], stable[0], raw[1],
                    stable[1]);
        Require(raw[0] > .1 && stable[0] < .6 * raw[0], "caustic history did not reduce noise");
        Require(std::abs(stable[1] - raw[1]) < .1 * raw[1], "caustic history changed flux");
    }

    auto traceSlab = [&]() {
        Require(rt.Build(mesh, Size, Size, reason, RayPTTraversal::ComputeBvh, &materials), reason);
        Require(rt.EnsureGlassResources(Size, Size, reason), reason);
        Require(rt.UpdateSsrPtParams(scene, false, reason, true, false, true), reason);
        return TraceReflection(rt, true, true);
    };
    auto traceCenter = [&]() { return traceSlab()[center]; };
    // With no surfel cache, a white Lambertian endpoint under uniform
    // radiance must return the same radiance as a miss.
    materials[1].emission.fill(0.f);
    materials[1].albedo.fill(1.f);
    for (int i = 8; i < 12; ++i)
        mesh.positions[3 * i] -= .37f;
    const auto white = traceCenter();
    for (int c = 0; c < 3; ++c)
        Require(std::abs(white[c] - glass[center][c]) < .002f, "uncached sky radiance");
    materials[1].albedo.fill(0.f);
    materials[1].emission = {0.f, 0.f, 2.f};
    for (int i = 8; i < 12; ++i)
        mesh.positions[3 * i] += .37f;

    // Isolate reflection order and eta scaling from wavelength-dependent loss.
    slab.extinction.fill(0.f);
    // A narrow emitter invisible to both the primary reflection and the
    // transmitted ray. Two internal reflections shift the ray laterally by
    // two more slab traversals. Only the second-order return can hit it.
    {
        const auto saved = mesh;
        slab.ior = 2.f;
        materials[1].emission = {0, 0, 16};
        constexpr float slope = 7.5f / Size;
        const float sinT = slope / (slab.ior * std::sqrt(1.f + slope * slope));
        const float x = 1.1f * slope + 3.f * sinT / std::sqrt(1.f - sinT * sinT);
        for (int i = 8; i < 12; ++i)
            mesh.positions[3 * i] = x + (i == 8 || i == 11 ? -.012f : .012f);
        const auto second = traceSlab();
        const float contrast = second[center + 7][2] - second[center + 6][2];
        const float f0 = 1.f / 9.f;
        const float expected = (16.f - Sky[2]) * (1.f - f0) * (1.f - f0) * f0 * f0;
        Require(std::abs(contrast - expected) < .004f, "second internal reflection missed emitter");
        mesh = saved;
        slab.ior = 1.5f;
        materials[1].emission = {0, 0, 2};
    }

    // A 60-degree exit tilt exceeds the critical angle for IOR 1.5.
    // The reflected ray must hit the strip on the opposite side.
    const auto parallel = mesh;
    for (int i = 4; i < 8; ++i) {
        mesh.normals[3 * i] = .8660254f;
        mesh.normals[3 * i + 2] = .5f;
    }
    for (int i = 8; i < 12; ++i)
        mesh.positions[3 * i] = i == 8 || i == 11 ? -1.5f : -.7f;
    // The reflected ray reaches the emitter before a second transmission.
    // Only the entry contributes the radiance change of 1 / IOR squared.
    const float tir = f * Sky[2] + (1.f - f) * materials[1].emission[2] / (slab.ior * slab.ior);
    Require(std::abs(traceCenter()[2] - tir) < .003f, "total internal reflection");

    // An index-matched, clear insert replaces the middle half of the
    // absorbing medium. Both outer quarters must still attenuate.
    mesh = parallel;
    slab.extinction.fill(2.f);
    auto insert = slab;
    insert.extinction.fill(0.f);
    materials.push_back(insert);
    for (int i = 0; i < 8; ++i) {
        mesh.positions.insert(
            mesh.positions.end(),
            {parallel.positions[3 * i], parallel.positions[3 * i + 1], i < 4 ? .75f : 1.25f});
        mesh.normals.insert(mesh.normals.end(), {0.f, 0.f, i < 4 ? -1.f : 1.f});
    }
    for (int i = 0; i < 12; ++i)
        mesh.indices.push_back(parallel.indices[i] + 12);
    mesh.triangleMaterial.insert(mesh.triangleMaterial.end(), 4, 2);
    const auto layered = traceCenter();
    const auto nested = SlabResponse(.5f, Sky, true);
    for (int c = 0; c < 3; ++c)
        Require(std::abs(layered[c] - nested[c]) < .002f, "nested absorption");
}

// The secondary mirror on the left returns the emitter behind the primary
// surface. Right-hand rays escape to the sky. The edge falls between trace
// columns, so a bilateral upscale alone would mix two unrelated paths.
void CheckMirrorReturn() {
    RayPTMesh mesh;
    mesh.positions = {-8, -8, 1, 0, -8, 1, 0, 8, 1, -8, 8, 1,
                      -8, -8, 3, 8, -8, 3, 8, 8, 3, -8, 8, 3};
    mesh.normals = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1};
    mesh.indices = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6};
    mesh.triangleMaterial = {0, 0, 1, 1};
    std::vector<RayPTMaterial> materials(2);
    materials[0].metallic = materials[0].smoothness = 1.f;
    materials[0].albedo = {.5f, .25f, .75f};
    materials[1].albedo.fill(0.f);
    materials[1].emission = {Emitter[0], Emitter[1], Emitter[2]};

    RayHybridRtResources rt;
    std::string reason;
    Require(rt.Build(mesh, Size, Size, reason, RayPTTraversal::ComputeBvh, &materials), reason);
    for (unsigned width : {unsigned(Size), unsigned(Size - 1)}) {
        auto scene = Plane();
        scene.width = scene.height = width;
        scene.config.hybridHalfRes = true;
        FlatGraph g(width, width);
        RayGraphHandles handles;
        handles.gbufferOpaque[0] = g.Clear("primary mirror", {0, 0, 0, 1});
        handles.gbufferOpaque[1] = g.normal;
        handles.gbufferOpaque[3] = g.depth;
        Require(AddRayHybridSsrPtPasses(g.graph, rt, scene, handles, g.Clear("miss", {0, 0, 0, 0}),
                                        false, &reason),
                reason);
        Execute(g.graph);
        const auto image = ReadTexture(rt.OutputReflectionTexture(), width, width);
        std::vector<float> grid;
        Require(rt.ReadRawReflection(grid, reason), reason);
        Require(grid.size() == 4u * rt.ReflTraceWidth() * rt.ReflTraceHeight(),
                "reflection grid readback size");
        for (unsigned y = 0; y < width; ++y) {
            for (unsigned x = 0; x < width; ++x) {
                if (2 * x + 1 == width)
                    continue; // Exactly on the triangle edge.
                const auto& pixel = image[y * width + x];
                for (int c = 0; c < 3; ++c) {
                    const float expected =
                        x < width / 2 ? materials[0].albedo[c] * Emitter[c] : Sky[c];
                    Require(std::abs(pixel[c] - expected) < .002f, "native mirror path energy");
                    if (x % 2 == 0 && y % 2 == 0) {
                        const auto index = (y / 2 * rt.ReflTraceWidth() + x / 2) * 4 + c;
                        Require(std::abs(grid[index] - pixel[c]) < .002f, "mirror trace origin");
                    }
                }
            }
        }
    }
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

unsigned PlaneCell(const Pixel& p, float size = CellSize, unsigned level = 0) {
    const auto coord = [size](float x) { return unsigned(int(std::floor(x / size))); };
    const unsigned hash = coord(p[0]) * 73856093u ^ coord(p[1]) * 19349663u ^
                          coord(p[2]) * 83492791u ^ level * 2654435761u;
    const unsigned state = hash * 747796405u + 2891336453u;
    const unsigned word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return ((word >> 22u) ^ word) & (RayHybridRtResources::kSurfelHashCells - 1u);
}

void TraceSurfels(RayHybridRtResources& rt) {
    FlatGraph g;
    // Recompute requests after the test has injected receivers into the pool.
    using Phase = RayHybridSurfelAllocatePass::Phase;
    const auto pool = g.Buffer(rt.SurfelPoolInBuffer());
    const auto stamp = g.Buffer(rt.SurfelStampBuffer());
    g.graph.AddPass<RayHybridSurfelAllocatePass>("resolve", rt, g.normal, g.depth,
                                                 g.Buffer(rt.SurfelResolveParamsBuffer()), pool,
                                                 stamp, Phase::Resolve);
    g.graph.AddPass<RayHybridSurfelAllocatePass>("schedule", rt, g.normal, g.depth,
                                                 g.Buffer(rt.SurfelScheduleParamsBuffer()), pool,
                                                 stamp, Phase::Schedule);
    g.graph.AddPass<RayHybridSurfelTracePass>(
        "trace", rt, g.Buffer(rt.SurfelTraceParamsBuffer()), g.Buffer(rt.SurfelPoolOutBuffer()),
        g.Buffer(rt.SurfelPoolInBuffer()), g.Buffer(rt.SurfelStampBuffer()),
        RenderGraphAccelerationStructureHandle{}, g.Buffer(rt.BvhBuffer()),
        g.Buffer(rt.PositionsBuffer()), g.Buffer(rt.NormalsBuffer()), g.Buffer(rt.IndicesBuffer()),
        g.Buffer(rt.TriMaterialBuffer()), g.Buffer(rt.MaterialsBuffer()),
        g.graph.ImportTexture(rt.AlbedoAtlasTexture()),
        g.graph.ImportTexture(rt.DummyWhiteTexture()));
    g.Run(3);
}

// Each live surfel contributes once, even when multiple cells share a bucket.
Image Gather(const std::vector<Surfel>& active) {
    Image expected(Pixels);
    for (int i = 0; i < Pixels; ++i) {
        const float x = 2.f * (i % Size + 0.5f) / Size - 1;
        const float y = 1 - 2.f * (i / Size + 0.5f) / Size;
        float total = 0, weightSq = 0, supportSq = 0;
        Pixel nearby{};
        float support = 0;
        for (const auto& s : active) {
            const auto& p = s.positionRadius;
            const float distance = std::hypot(x - p[0], y - p[1]) / p[3];
            const float u = (std::max)(0.f, 1.f - distance * distance);
            const float weight = u * u * (3 - 2 * u);
            total += weight;
            weightSq += weight * weight;
            for (int c = 0; c < 3; ++c)
                expected[i][c] += weight * s.radianceAge[c];

            // All donors in this fixture lie on the same plane. The wider
            // kernel is limited to the 3x3 adjacent cells even at a collision.
            if (std::abs(std::floor(x / CellSize) - std::floor(p[0] / CellSize)) > 1 ||
                std::abs(std::floor(y / CellSize) - std::floor(p[1] / CellSize)) > 1)
                continue;
            const float radius = std::hypot(x - p[0], y - p[1]) / (2 * CellSize);
            const float taper = (std::max)(0.f, 1.f - radius * radius);
            support += taper * taper;
            supportSq += taper * taper * taper * taper;
            for (int c = 0; c < 3; ++c)
                nearby[c] += taper * taper * s.radianceAge[c];
        }
        const float effective = total * total / (std::max)(1.e-8f, weightSq);
        const float target = .75f - .25f * std::clamp(effective - 1.f, 0.f, 1.f);
        float confidence = (std::min)(total / target, 1.f);
        if (total < target) {
            const float donors = support * support / (std::max)(1.e-8f, supportSq);
            const float repair = (std::min)(1.f, support / target) * (std::min)(1.f, .5f * donors);
            confidence = (std::max)(confidence, repair);
            const float deficit = (target - total) / (std::max)(target, support);
            total += support * deficit;
            for (int c = 0; c < 3; ++c)
                expected[i][c] += nearby[c] * deficit;
        }
        if (total <= 1.e-4f) {
            expected[i] = {};
            continue;
        }
        for (int c = 0; c < 3; ++c)
            expected[i][c] /= total;
        expected[i][3] = confidence;
    }
    return expected;
}

void AllocateSurfels(RayHybridRtResources& rt, float glassDepth = 0.f, float depth = 2.f) {
    FlatGraph g(rt.GiWidth(), rt.GiHeight());
    if (depth != 2.f)
        g.depth = g.Clear("receiver depth", {depth, 0, .75f, 1});
    RenderGraphTextureHandle mask{};
    if (glassDepth > 0.f)
        mask = g.Clear("glass depth", {glassDepth, 0, 0, 1});
    const auto pool = g.Buffer(rt.SurfelPoolInBuffer());
    const auto stamp = g.Buffer(rt.SurfelStampBuffer());
    g.graph.AddPass<RayHybridSurfelAllocatePass>(
        "allocate", rt, g.normal, g.depth, g.Buffer(rt.SurfelAllocateParamsBuffer()), pool, stamp,
        RayHybridSurfelAllocatePass::Phase::Allocate, mask);
    g.graph.AddPass<RayHybridSurfelAllocatePass>(
        "resolve", rt, g.normal, g.depth, g.Buffer(rt.SurfelResolveParamsBuffer()), pool, stamp,
        RayHybridSurfelAllocatePass::Phase::Resolve, mask);
    g.Run(2);
}

Image SampleGi(RayHybridRtResources& rt, bool disks = false) {
    const auto target = disks ? rt.SurfelDebugTexture(mikudancestudio::SurfelDebugView::RawDisks)
                              : rt.RawSurfelGiTexture();
    const auto params = disks ? rt.SurfelDebugParamsBuffer() : rt.SurfelSampleParamsBuffer();
    {
        FlatGraph g;
        g.graph.AddPass<RayHybridSurfelSamplePass>(
            "sample", rt, g.normal, g.depth, g.Buffer(params), g.Buffer(rt.SurfelPoolOutBuffer()),
            g.Buffer(rt.SurfelStampBuffer()), g.Texture(target),
            g.Buffer(rt.CurrGiHistoryBuffer()));
        g.Run();
    }
    return ReadTexture(target);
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
    const auto batches =
        ReadBuffer<unsigned>(rt.SurfelStampBuffer(), RayHybridRtResources::kSurfelRequestsOffset);
    Image predicted(Pixels), measured(Pixels);
    for (unsigned slot : slots) {
        const auto& s = traced[slot];
        const auto& p = s.positionRadius;
        Require(p == allocated[slot].positionRadius && s.normalWeight == Pixel{0, 0, -1, 1} &&
                    s.radianceAge[3] == float(stamps[slot]),
                "incorrect first trace weight/stamp");
        // On the first update the pool has no history. Its RGB must equal the raw batch.
        const auto base = RayHybridRtResources::kSurfelRawOffset + 2 * slot;
        for (int c = 0; c < 3; ++c) {
            const auto half = std::uint16_t(batches[base + c / 2] >> (16 * (c % 2)));
            Require(std::abs(HalfToFloat(half) - s.radianceAge[c]) < .001f,
                    "wrong RGB recorded for first ray batch");
        }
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
    const auto stats =
        ReadBuffer<unsigned>(rt.SurfelStampBuffer(), RayHybridRtResources::kSurfelRequestsOffset);
    unsigned recycled = 0;
    for (unsigned slot = 0; slot < Slots; ++slot) {
        if (before[slot] && after[slot] > before[slot]) {
            Require(fresh[slot].normalWeight[3] == 0 &&
                        fresh[slot].radianceAge == Pixel{0, 0, 0, float(after[slot])},
                    "recycled surfel retained stale history");
            for (unsigned j = 0; j < 4; ++j)
                Require(stats[RayHybridRtResources::kSurfelStatsOffset + slot * 4 + j] == 0,
                        "recycled surfel retained temporal statistics");
            const auto base = RayHybridRtResources::kSurfelRawOffset + 2 * slot;
            Require(stats[base] == 0 && stats[base + 1] == 0, "recycled surfel retained raw RGB");
            Require(stats[RayHybridRtResources::kSurfelBirthOffset + slot] == after[slot],
                    "recycled slot retained the old identity");
            ++recycled;
        }
    }
    Require(recycled > 0, "no expired surfel slot reused");
    std::printf("[PASS] expired surfels invalidated and %u slots recycled\n", recycled);
}

void SeedSurfels(RayHybridRtResources& rt, const std::vector<Surfel>& active) {
    Require(active.size() <= RayHybridRtResources::kSurfelSlotsPerCell, "too many seeded surfels");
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
    SeedSurfels(rt, active);
    Require(
        Compare(prefix + "surfel_collision", Size, Gather(active), SampleGi(rt), 0.002f, 0.0006),
        "surfel collision changed weights");
}

// A fully refreshed bucket has three side-wall donors, two nearly
// identical, and an unrelated collision. The visible plane must obtain
// a slot even though equal timestamps prevent ordinary LRU replacement.
void CheckSurfelAllocationPressure() {
    RayHybridRtResources rt;
    Build(rt, Plane());
    AllocateSurfels(rt);
    auto stamps = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
    const auto stamp = *std::max_element(stamps.begin(), stamps.end());
    std::fill(stamps.begin(), stamps.end(), 0u);
    std::vector<Surfel> pool(Slots);
    const Pixel collision{-.125f, -.125f, 2, .475f};
    const auto base = PlaneCell(collision) * RayHybridRtResources::kSurfelSlotsPerCell;
    Require(PlaneCell({.55f, .55f, 2, 0}) == PlaneCell(collision), "missing test collision");
    pool[base] = {collision, {0, 1, 0, 1}, {0, 1, 0, 1}};
    for (int i = 1; i <= 3; i++)
        pool[base + i] = {
            {.625f, i == 1 ? .95f : .55f + .01f * i, 2, .475f}, {1, 0, 0, 1}, {1, 0, 0, 1}};
    std::fill_n(stamps.begin() + base, 4, stamp);
    std::string reason;
    Require(Graphics::WriteBuffer(rt.SurfelPoolInBuffer(),
                                  {pool.data(), pool.size() * sizeof(Surfel)}, reason),
            reason);
    Require(Graphics::WriteBuffer(rt.SurfelStampBuffer(),
                                  {stamps.data(), stamps.size() * sizeof(unsigned)}, reason),
            reason);
    AllocateSurfels(rt);
    const auto resolved = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
    Require(resolved[base].positionRadius == collision, "lost unrelated surfel");
    Require(resolved[base + 1].positionRadius == pool[base + 1].positionRadius,
            "lost separated surfel");
    Require(resolved[base + 2].normalWeight[2] + resolved[base + 3].normalWeight[2] == -1.f,
            "coplanar duplicates starved a missing surface");
}

void CheckSurfelCrease(RayHybridRtResources& rt) {
    // Center lies just outside the compact discs. The red side wall and
    // green parallel surface share the blue ceiling's bucket.
    const Surfel wall{{0.5625f, 0, 2, 0.475f}, {0, 1, 0, 1}, {1, 0, 0, 1}};
    const Surfel offset{{0.5625f, 0, 2.0625f, 0.475f}, {0, 0, -1, 1}, {0, 1, 0, 1}};
    const Surfel ceiling{{0.5625f, 0, 2, 0.475f}, {0, 0, -1, 1}, {0, 0, 1, 1}};
    constexpr int center = (Size / 2) * Size + Size / 2;
    SeedSurfels(rt, {wall, offset});
    Require(SampleGi(rt)[center] == Pixel{}, "GI leaked from a different plane");
    SeedSurfels(rt, {wall, offset, ceiling});
    const auto repaired = SampleGi(rt)[center];
    Require(repaired[3] > 0.01f && repaired[0] == 0 && repaired[1] == 0 && repaired[2] > 0.99f,
            "GI gap at a crease must use only coplanar light");
}

void CheckRawSurfelDisks(RayHybridRtResources& rt, const std::string& prefix) {
    auto scene = Plane();
    scene.config.surfelDebug = mikudancestudio::SurfelDebugView::RawDisks;
    std::string reason;
    Require(rt.UpdateSurfelGiParams(scene, reason), reason);

    // The first disk crosses two cell boundaries. Both have green history, but
    // the latest ray batches are red and blue. A third disk is behind the plane.
    const std::vector<Surfel> active = {
        {{-.03125f, .03125f, 2, .475f}, {0, 0, -1, 1}, {0, 1, 0, 1}},
        {{.21875f, .03125f, 2, .475f}, {0, 0, -1, 1}, {0, 1, 0, 1}},
        {{.53125f, .03125f, 2.125f, .475f}, {0, 0, -1, 1}, {0, 1, 0, 1}}};
    SeedSurfels(rt, active);
    auto words =
        ReadBuffer<unsigned>(rt.SurfelStampBuffer(), RayHybridRtResources::kSurfelRequestsOffset);
    const unsigned now = *std::max_element(words.begin(), words.begin() + Slots);
    for (unsigned i = 0; i < active.size(); ++i) {
        const auto slot =
            PlaneCell(active[i].positionRadius) * RayHybridRtResources::kSurfelSlotsPerCell + i;
        // Seed mature disks at full size, independent of the previous allocator test.
        words[RayHybridRtResources::kSurfelBirthOffset + slot] = now - 5u;
        const auto base = RayHybridRtResources::kSurfelRawOffset + 2 * slot;
        words[base] = i == 1 ? 0 : 0x3c00u;     // red 1.0
        words[base + 1] = i == 1 ? 0x3400u : 0; // blue 0.25
    }
    // A coarser level stays resident beyond its eight-frame visual handoff.
    auto pool = ReadBuffer<Surfel>(rt.SurfelPoolOutBuffer(), Slots);
    const Pixel coarse{-.53125f, .03125f, 2, .95f};
    const auto old = PlaneCell(coarse, 1.f, 1) * RayHybridRtResources::kSurfelSlotsPerCell;
    Require(words[old] == 0, "unexpected coarse fixture collision");
    pool[old] = {coarse, {0, 0, -1, 5}, {1, 1, 0, 1}};
    words[RayHybridRtResources::kSurfelBirthOffset + old] = now - 12u;
    words[old] = now - 9u;
    words[RayHybridRtResources::kSurfelRawOffset + old * 2] = 0x3c003c00u;
    Require(Graphics::WriteBuffer(rt.SurfelPoolOutBuffer(),
                                  {pool.data(), pool.size() * sizeof(Surfel)}, reason),
            reason);
    Require(Graphics::WriteBuffer(rt.SurfelStampBuffer(),
                                  {words.data(), words.size() * sizeof(unsigned)}, reason),
            reason);
    Image expected(Pixels, Pixel{.035f, .035f, .035f, 1.f});
    for (int y = 14; y <= 16; ++y) {
        for (int x = 14; x <= 16; ++x) {
            // A radius of 1.064 pixels excludes the four diagonal neighbors.
            if (x != 15 && y != 15)
                continue;
            expected[y * Size + x] = {1, 0, 0, 1};
            expected[y * Size + x + 4] = {0, 0, .537099f, 1}; // sRGB(0.25)
        }
    }
    Require(Compare(prefix + "surfel_raw_disks", Size, expected, SampleGi(rt, true), .001f, .0001),
            "raw surfel disks blended, filtered, or visible through geometry");

    using View = mikudancestudio::SurfelDebugView;
    const auto draw = [&](View view) {
        scene.config.surfelDebug = view;
        Require(rt.UpdateSurfelGiParams(scene, reason), reason);
        return SampleGi(rt, true);
    };
    for (auto& pixel : expected)
        if (pixel[0] != pixel[2])
            pixel = {0, 1, 0, 1};
    Require(Compare(prefix + "surfel_accumulated_disks", Size, expected,
                    draw(View::AccumulatedDisks), .001f, .0001),
            "accumulated disks did not preserve the individual green histories");
    constexpr unsigned center = 15 * Size + 15;
    const auto ids = draw(View::IdDisks);
    const auto coverage = draw(View::Coverage);
    Require(coverage.front()[0] > .9f && coverage.front()[1] < .1f && coverage[center][1] > .7f &&
                coverage[center][0] < .3f,
            "coverage must distinguish holes from a well supported receiver");

    const auto slot = PlaneCell(active.front().positionRadius) * 4;
    const auto birth = RayHybridRtResources::kSurfelBirthOffset + slot;
    const auto upload = [&] {
        Require(Graphics::WriteBuffer(rt.SurfelStampBuffer(),
                                      {words.data(), words.size() * sizeof(unsigned)}, reason),
                reason);
    };
    words[RayHybridRtResources::kSurfelRawOffset + slot * 2] = 0;
    upload();
    Require(ids == draw(View::IdDisks) && ids[center] != ids[center + 4],
            "ID changed with lighting or two independent IDs matched");
    words[birth] = now;
    words[old] = now - 1;
    upload();
    // The coarse disk is still nearby. Move it onto the fine receiver to
    // distinguish actual simultaneous support from merely being near a split.
    const auto oldPosition = pool[old].positionRadius;
    pool[old].positionRadius[0] = -.03125f;
    Require(PlaneCell(pool[old].positionRadius, 1.f, 1) * 4 == old, "overlap changed owning cell");
    const auto uploadPool = [&] {
        Require(Graphics::WriteBuffer(rt.SurfelPoolOutBuffer(),
                                      {pool.data(), pool.size() * sizeof(Surfel)}, reason),
                reason);
    };
    uploadPool();
    const auto overlap = draw(View::Coverage)[center];
    Require(overlap[0] > .9f && overlap[2] > .9f, "coverage missed overlapping grids");
    pool[old].positionRadius = oldPosition;
    uploadPool();
    const auto newDisk = draw(View::Lifecycle);
    Require(newDisk[center][0] > .9f && newDisk[center][1] > .7f && newDisk[center - 8][0] > .9f &&
                newDisk[center - 8][1] < .3f,
            "new and retiring surfels should be yellow and red");
    const auto newborn = draw(View::IdDisks);
    Require(newborn[center - Size] == newborn.front() && ids[center - Size] == ids[center],
            "newly allocated disk did not grow into its full footprint");
    const auto firstId = newborn[center];
    words[birth] = now - 5;
    words[RayHybridRtResources::kSurfelStatsOffset + slot * 4 + 3] = 0u;
    upload();
    Require(firstId != draw(View::IdDisks)[center] && draw(View::Lifecycle)[center][2] > .9f,
            "reallocated slot needs a new ID and skipped mature points should be blue");
    words[RayHybridRtResources::kSurfelStatsOffset + slot * 4 + 3] = 1u;
    upload();
    Require(draw(View::Lifecycle)[center][1] > .85f, "updated mature point should be green");
}

// Trace one fresh receiver at z=2 after the two bootstrap frames. The
// facing panel starts outside the camera's surfel grid.
Pixel TraceIndirectPlane(float halfExtent, bool emissive, const RayPTMaterial* blocker = nullptr,
                         float dielectricIor = 0.f, bool lens = false) {
    auto scene = Plane();
    scene.config.hybridSurfelRaysPerSurfel = lens ? 32 : 1;
    scene.config.iblIntensity = emissive ? 0.f : 1.f;

    RayPTMesh mesh;
    auto quad = [&](float z, float r, unsigned material) {
        const auto base = static_cast<unsigned>(mesh.positions.size() / 3);
        mesh.positions.insert(mesh.positions.end(), {-r, -r, z, r, -r, z, r, r, z, -r, r, z});
        mesh.normals.insert(mesh.normals.end(), {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1});
        mesh.indices.insert(mesh.indices.end(),
                            {base, base + 1, base + 2, base, base + 2, base + 3});
        mesh.triangleMaterial.insert(mesh.triangleMaterial.end(), 2, material);
    };
    std::vector<RayPTMaterial> materials(2);
    materials[0].albedo = {0, 0, 0};
    materials[1].albedo = {.5f, .25f, .125f};
    if (dielectricIor > 0.f) {
        materials[1].smoothness = 1.f;
        materials[1].ior = dielectricIor;
    }
    if (emissive) {
        materials[1].emission = {1, 1, 1};
        materials[1].albedo = {0, 0, 0};
    }
    if (blocker) {
        materials[0] = *blocker;
        quad(1.75f, 100.f, 0);
        quad(1.25f, 100.f, 0);
        for (int i = 4; i < 8; ++i)
            mesh.normals[3 * i + 2] = -1.f;
        if (lens) {
            // Vary both faces' normals symmetrically about the optical axis.
            for (int i = 0; i < 8; ++i) {
                const float x = 2.f * mesh.positions[3 * i];
                const float y = 2.f * mesh.positions[3 * i + 1];
                const float invLength = 1.f / std::sqrt(1.f + x * x + y * y);
                mesh.normals[3 * i] = x * invLength;
                mesh.normals[3 * i + 1] = y * invLength;
                mesh.normals[3 * i + 2] *= invLength;
            }
        }
    }
    quad(emissive ? 1.f : 1.9f, halfExtent, 1);

    RayHybridRtResources rt;
    std::string reason;
    Require(rt.Build(mesh, Size, Size, reason, RayPTTraversal::ComputeBvh, &materials), reason);
    Require(rt.EnsureSurfelGiResources(Size, Size, reason), reason);
    const Surfel receiver{{0, 0, 2, 0.475f}, {0, 0, -1, 0}, {}};
    for (int frame = 0; frame < 2; ++frame) {
        const bool checkLens = lens && frame == 0;
        Require(rt.UpdateSurfelGiParams(scene, reason, true, false, checkLens), reason);
        AllocateSurfels(rt, checkLens ? 1.75f : 0.f);
        if (checkLens) {
            const auto seeded = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
            Require(std::any_of(seeded.begin(), seeded.end(),
                                [](const Surfel& s) {
                                    return s.positionRadius[3] > 0.f &&
                                           s.positionRadius[3] < .75f * CellSize;
                                }),
                    "flat receiver under a glass lens missed detail allocation");
        }
        SeedSurfels(rt, {receiver});
        rt.CommitFrame();
    }
    Require(rt.UpdateSurfelGiParams(scene, reason), reason);
    TraceSurfels(rt);
    const auto slot =
        PlaneCell(receiver.positionRadius) * RayHybridRtResources::kSurfelSlotsPerCell;
    const auto result = ReadBuffer<Surfel>(rt.SurfelPoolOutBuffer(), Slots)[slot].radianceAge;
    if (!emissive) {
        // Repeat with a valid black cache entry on the opposing surface.
        // Its zero irradiance must suppress the extra sky path.
        const Surfel black{{0, 0, 1.9f, 0.475f}, {0, 0, 1, 1}, {}};
        SeedSurfels(rt, {receiver, black});
        rt.CommitFrame();
        Require(rt.UpdateSurfelGiParams(scene, reason), reason);
        TraceSurfels(rt);
        const auto covered = ReadBuffer<Surfel>(rt.SurfelPoolOutBuffer(), Slots)[slot].radianceAge;
        Require(covered[0] == 0.f && covered[1] == 0.f && covered[2] == 0.f,
                "black cache entry treated as missing coverage");
    }
    return result;
}

void CheckIndirectLighting() {
    // A small square subtends approximately A / d^2 steradians. Even a
    // single cosine sample should recover its energy via the light sample.
    const auto lit = TraceIndirectPlane(.05f, true);
    const float expected = .01f / (3.14159265f * .98f * .98f);
    Require(std::abs(lit[0] - expected) < .02f * expected, "small area light energy");
    RayPTMaterial blocker;
    blocker.albedo.fill(0.f);
    const auto blocked = TraceIndirectPlane(.05f, true, &blocker);
    Require(blocked[0] == 0.f, "area light leaked through an occluder");

    blocker.albedo = {0.f, .5f, 1.f};
    blocker.transmission = 1.f;
    blocker.opacity = .35f;
    blocker.ior = 1.5f;
    blocker.extinction.fill(2.f);
    const auto tinted = TraceIndirectPlane(.05f, true, &blocker);
    const auto expectedTint = SlabResponse(.5f, {1, 1, 1, 1}, false);
    for (int c = 0; c < 3; ++c)
        Require(std::abs(tinted[c] / lit[c] - expectedTint[c]) < .01f,
                "area light glass attenuation");

    // Through a converging lens, off-axis rays reach the small emitter.
    // Straight shadow transmission alone cannot increase its solid angle.
    const auto flat = TraceIndirectPlane(.2f, true, &blocker);
    const auto focused = TraceIndirectPlane(.2f, true, &blocker, 0.f, true);
    Require(focused[2] > 1.5f * flat[2] && focused[2] > focused[0], "emitter lens focus");

    // The second segment sees a uniform sky. There is no direct sky path.
    const auto matched = TraceIndirectPlane(100.f, false, nullptr, 1.f);
    const auto glossy = TraceIndirectPlane(100.f, false, nullptr, 1.5f);
    for (int c = 0; c < 3; ++c) {
        Require(matched[c] == 0.f, "index-matched surface reflected energy");
        Require(glossy[c] >= .0399f * Sky[c] && glossy[c] <= Sky[c],
                "dielectric bounce outside Fresnel bounds");
    }
    const auto bounced = TraceIndirectPlane(100.f, false);
    // The glass is behind this diffuse panel. Traversal order must not
    // let its attenuation reach the receiver, even in a shared BVH leaf.
    const auto hidden = TraceIndirectPlane(100.f, false, &blocker);
    for (int c = 0; c < 3; ++c)
        Require(std::abs(hidden[c] - bounced[c]) < 1.e-4f, "glass behind diffuse hit leaked");
    const Pixel albedo{.5f, .25f, .125f, 1.f};
    for (int c = 0; c < 3; ++c)
        Require(std::abs(bounced[c] - albedo[c] * Sky[c]) < 1.e-4f,
                "uncovered diffuse bounce lost or duplicated sky energy");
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

void CheckInterleavedReflection(float smoothness) {
    auto scene = Plane();
    scene.config.hybridHalfRes = true;
    scene.config.hybridSsrPtSamples = 1;
    scene.config.hybridSvgfMaxHistory = 32;
    RayHybridRtResources rt;
    Build(rt, scene);

    constexpr int half = Size / 2;
    const bool mirror = smoothness == 1.f;
    std::vector<History> previous;
    std::vector<int> updates(half * half);
    std::string reason;
    for (int frame = 0; frame <= 20; ++frame) {
        if (frame == 20)
            scene.config.iblIntensity = .25f;
        FlatGraph g;
        RayGraphHandles handles;
        handles.gbufferOpaque[0] = g.Clear("surface", {0, 0, 0, smoothness});
        handles.gbufferOpaque[1] = g.normal;
        handles.gbufferOpaque[3] = g.depth;
        Require(AddRayHybridSsrPtPasses(g.graph, rt, scene, handles, g.Clear("miss", {0, 0, 0, 0}),
                                        false, &reason),
                reason);
        Execute(g.graph);
        if (frame >= 15) {
            const auto raw = ReadTexture(rt.RawReflectionTexture());
            const auto image = ReadTexture(rt.OutputReflectionTexture());
            const auto history = ReadBuffer<History>(rt.CurrReflHistoryBuffer(), half * half);
            for (int j = 0; j < half * half; ++j) {
                const int pixel = (j / half) * 2 * Size + 2 * (j % half);
                Require(image[pixel][3] > 0.f, "interleaved reflection hole");
                if (frame == 15 || frame == 20) {
                    Require(raw[pixel][3] >= 0.f, "reuse before warmup or after light change");
                } else if (raw[pixel][3] >= 0.f) {
                    ++updates[j];
                } else {
                    Require(history[j].length == previous[j].length, "skipped sample aged history");
                    Require(history[j].payload[0] == previous[j].payload[0],
                            "skipped sample changed color");
                }
            }
            if (mirror) {
                const float scale = frame == 20 ? .25f : 1.f;
                for (int c = 0; c < 3; ++c)
                    Require(std::abs(image[Size - 2][c] - Sky[c] * scale) < .002f,
                            "stale mirror after light change");
            }
            previous = history;
        }
        rt.CommitFrame();
    }
    for (int count : updates)
        Require(count == (mirror ? 1 : 2), "unbalanced reflection tile refresh");
}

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
            g.Buffer(rt.PrevHistoryBuffer()), history, g.Texture(rt.RawShadowAoTexture()),
            g.Texture(rt.AtrousTexture(1)), dest, g.Texture(rt.BentNormalTexture()),
            g.Buffer(rt.GlassLightBuffer()));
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

// A centered donor covers every pixel in its cell at the flat-wall
// threshold. Adding an orthogonal face to the cell contributes no light
// to the plane, but should trigger extra sampling near its edges.
void CheckSurfelDensity() {
    RayHybridRtResources rt;
    Build(rt, Plane());
    AllocateSurfels(rt);
    auto stamps = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
    const auto stamp = *std::max_element(stamps.begin(), stamps.end());
    const auto extra = [&](bool crease) {
        std::fill(stamps.begin(), stamps.end(), 0u);
        std::vector<Surfel> pool(Slots);
        for (int y = -2; y < 2; ++y) {
            for (int x = -2; x < 2; ++x) {
                const Pixel pos{(x + .5f) * CellSize, (y + .5f) * CellSize, 2.f, .475f};
                const auto base = PlaneCell(pos) * RayHybridRtResources::kSurfelSlotsPerCell;
                const auto end = base + RayHybridRtResources::kSurfelSlotsPerCell;
                auto slot = base;
                while (slot < end && stamps[slot] != 0)
                    ++slot;
                Require(slot + unsigned(crease) < end, "density fixture hash overflow");
                stamps[slot] = stamp;
                pool[slot] = {pos, {0, 0, -1, 1}, {}};
                if (crease) {
                    stamps[slot + 1] = stamp;
                    pool[slot + 1] = {pos, {0, 1, 0, 1}, {}};
                }
            }
        }
        std::string reason;
        Require(Graphics::WriteBuffer(rt.SurfelPoolInBuffer(),
                                      {pool.data(), pool.size() * sizeof(Surfel)}, reason),
                reason);
        Require(Graphics::WriteBuffer(rt.SurfelStampBuffer(),
                                      {stamps.data(), stamps.size() * sizeof(unsigned)}, reason),
                reason);
        AllocateSurfels(rt);
        const auto result = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
        return std::count(result.begin(), result.end(), stamp) -
               std::count(stamps.begin(), stamps.end(), stamp);
    };
    Require(extra(false) == 0, "flat GI surface overallocated");
    Require(extra(true) > 0, "GI density did not respond to a crease");
}

// Give each pixel its own cell. Leave one hole in each 4x4 tile, cycling
// through all 16 lane positions, including partial tiles on both edges.
void CheckPixelCoverage() {
    constexpr unsigned extent = 17;
    constexpr float cell = .125f;
    auto scene = Plane();
    scene.width = scene.height = extent;
    scene.camera.tanHalfFovX = scene.camera.tanHalfFovY = extent * cell / 4;
    scene.camera.viewInverse.m[12] = scene.camera.viewInverse.m[13] = cell * .5f;
    scene.camera.view.m[12] = scene.camera.view.m[13] = -cell * .5f;
    scene.config.hybridSurfelCellSize = cell;
    RayHybridRtResources rt;
    Build(rt, scene);
    AllocateSurfels(rt);
    auto stamps = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
    const auto stamp = *std::max_element(stamps.begin(), stamps.end());
    std::fill(stamps.begin(), stamps.end(), 0u);
    std::vector<Surfel> pool(Slots);
    std::vector<Pixel> holes;
    for (unsigned y = 0; y < extent; ++y) {
        for (unsigned x = 0; x < extent; ++x) {
            const Pixel pos{(int(x) - 7.5f) * cell, (8.5f - int(y)) * cell, 2.f, .95f * cell};
            if ((x == 16 || x % 4 == (y / 4) % 4) && (y == 16 || y % 4 == (x / 4) % 4)) {
                holes.push_back(pos);
                continue;
            }
            const auto base = PlaneCell(pos, cell) * 4;
            auto slot = base;
            while (slot < base + 4 && stamps[slot])
                ++slot;
            Require(slot < base + 4, "pixel coverage fixture overflow");
            stamps[slot] = stamp;
            pool[slot] = {pos, {0, 0, -1, 5}, {.1f, .2f, .3f, 1}};
        }
    }
    std::string reason;
    Require(Graphics::WriteBuffer(rt.SurfelPoolInBuffer(),
                                  {pool.data(), pool.size() * sizeof(Surfel)}, reason),
            reason);
    Require(Graphics::WriteBuffer(rt.SurfelStampBuffer(),
                                  {stamps.data(), stamps.size() * sizeof(unsigned)}, reason),
            reason);
    AllocateSurfels(rt);
    const auto filled = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
    for (const auto& pos : holes) {
        auto start = filled.begin() + PlaneCell(pos, cell) * 4;
        Require(std::any_of(start, start + 4,
                            [&](const Surfel& s) {
                                return std::abs(s.positionRadius[0] - pos[0]) < .0001f &&
                                       std::abs(s.positionRadius[1] - pos[1]) < .0001f &&
                                       s.positionRadius[3] > 0.f;
                            }),
                "missed a one-pixel G-buffer hole");
    }
    Require(holes.size() == 25, "invalid tile fixture");

    // A quantized receiver almost coincident with a grid boundary may
    // reconstruct in the neighboring cell. Preserve its anchor and birth.
    TraceSurfels(rt);
    rt.CommitFrame();
    Prepare(rt, scene);
    AllocateSurfels(rt, 0.f, 2.f - 1.f / 1024.f);
    const auto refreshed = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
    const auto after = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
    unsigned retained = 0;
    for (unsigned i = 0; i < Slots; ++i) {
        if (filled[i].positionRadius[3] <= 0.f || refreshed[i] != stamp + 1u)
            continue;
        Require(after[i].positionRadius[2] == 2.f, "boundary refresh moved the world anchor");
        ++retained;
    }
    Require(retained >= extent * extent * 9u / 10u,
            "G-buffer quantization on a cell boundary orphaned visible surfels");
}

// A wall with many contenders per cell must spread along both axes.
// Resize the same live anchors by changing FOV and then view depth.
void CheckProjectedSurfels() {
    constexpr unsigned extent = 256;
    constexpr float cell = .3125f;
    auto scene = Plane();
    scene.width = scene.height = extent;
    scene.config.hybridSurfelCellSize = cell;
    RayHybridRtResources rt;
    Build(rt, scene);
    AllocateSurfels(rt);
    auto pool = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
    constexpr float radius = 26.f * 2.f / extent;
    unsigned count = 0;
    float spanX = 0, spanY = 0;
    for (unsigned base = 0; base < Slots; base += 4) {
        const auto& first = pool[base].positionRadius;
        if (!first[3])
            continue;
        const float x = std::floor(first[0] / cell);
        const float y = std::floor(first[1] / cell);
        if (x < -3 || x >= 3 || y < -3 || y >= 3)
            continue;
        unsigned mask = 0;
        float loX = 1, hiX = 0, loY = 1, hiY = 0;
        for (unsigned j = 0; j < 4; ++j) {
            const auto& p = pool[base + j].positionRadius;
            if (p[3] <= 0 || std::floor(p[0] / cell) != x || std::floor(p[1] / cell) != y)
                continue;
            Require(std::abs(p[3] - radius) < .0001f, "incorrect projected support");
            const float u = p[0] / cell - x, v = p[1] / cell - y;
            mask |= 1u << (unsigned(u >= .5f) + 2 * unsigned(v >= .5f));
            loX = (std::min)(loX, u);
            hiX = (std::max)(hiX, u);
            loY = (std::min)(loY, v);
            hiY = (std::max)(hiY, v);
        }
        if (mask == 15) {
            ++count;
            spanX += hiX - loX;
            spanY += hiY - loY;
        }
    }
    Require(count >= 24 && spanX > .5f * count && spanY > .5f * count &&
                std::abs(spanX - spanY) < .15f * count,
            "directional bias in flat-wall allocation");

    // Keep a real traced pool in world space. Dolly back by half a unit
    // while leaving the G-buffer plane fixed at world z=2.
    TraceSurfels(rt);
    rt.CommitFrame();
    const auto anchors = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
    const auto check = [&](float fov, float depth) {
        scene.camera.tanHalfFovX = scene.camera.tanHalfFovY = fov;
        scene.camera.viewInverse.m[14] = 2.f - depth;
        scene.camera.view.m[14] = depth - 2.f;
        Prepare(rt, scene);
        AllocateSurfels(rt, 0.f, depth);
        const auto updated = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
        const float expected = 26.f * 2.f * fov * depth / extent;
        unsigned preserved = 0;
        for (unsigned i = 0; i < Slots; ++i) {
            const auto& s = updated[i];
            if (anchors[i].normalWeight[3] < .5f ||
                std::abs(s.positionRadius[3] - expected) > .0001f)
                continue;
            for (int k = 0; k < 3; ++k)
                Require(s.positionRadius[k] == anchors[i].positionRadius[k], "moved world anchor");
            Require(s.radianceAge == anchors[i].radianceAge &&
                        s.normalWeight == anchors[i].normalWeight,
                    "camera motion erased GI history");
            ++preserved;
        }
        Require(preserved >= 80, "too few live anchors followed the projected radius");
    };
    check(.60f, 2.f);
    check(.50f, 2.5f);
}

// Zoom a front-facing plane through the 56 px base/detail boundary. Both
// grids should own visible patches in the band. A quick reversal must reuse
// the same generation, not re-seed the entire plane.
void CheckSurfelHandoff() {
    auto scene = Plane();
    scene.width = scene.height = 256;
    constexpr float cell = .4375f;
    scene.config.hybridSurfelCellSize = cell;
    RayHybridRtResources rt;
    Build(rt, scene);
    const auto step = [&](float fov) {
        scene.camera.tanHalfFovX = scene.camera.tanHalfFovY = fov;
        Prepare(rt, scene);
        AllocateSurfels(rt);
        TraceSurfels(rt);
        rt.CommitFrame();
        return ReadBuffer<unsigned>(rt.SurfelStampBuffer(),
                                    RayHybridRtResources::kSurfelRequestsOffset);
    };
    const auto original = step(.6f);
    const auto seeds = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
    std::vector<Pixel> anchors;
    for (const auto& s : seeds) {
        const auto& p = s.positionRadius;
        if (p[3] <= 0.f || std::abs(p[0]) > 1.f || std::abs(p[1]) > 1.f)
            continue;
        for (const auto& q : anchors)
            Require(std::hypot(p[0] - q[0], p[1] - q[1]) * 256.f / 2.4f >= 6.99f,
                    "cold planar proposals violated the Poisson exclusion radius");
        anchors.push_back(p);
    }
    Require(anchors.size() > 40, "cold candidate thinning starved the plane");
    const auto middle = step(.5f);
    auto pool = ReadBuffer<Surfel>(rt.SurfelPoolInBuffer(), Slots);
    const auto now = *std::max_element(middle.begin(), middle.begin() + Slots);
    unsigned coarse = 0, fine = 0;
    for (unsigned slot = 0; slot < Slots; ++slot) {
        if (middle[slot] != now)
            continue;
        if (pool[slot].positionRadius[3] < .5f * cell)
            ++fine;
        else
            ++coarse;
    }
    Require(fine >= 16 && coarse >= 16, "a whole plane switched grids in one frame");
    step(.43f);
    const auto back = step(.6f);
    unsigned initial = 0, restored = 0;
    for (unsigned slot = 0; slot < Slots; ++slot) {
        if (!original[slot])
            continue;
        ++initial;
        auto birth = RayHybridRtResources::kSurfelBirthOffset + slot;
        if (back[slot] == now + 2u && original[birth] == back[birth])
            ++restored;
    }
    Require(initial > 0 && restored > initial * 3 / 4, "short zoom erased world-space anchors");
}

// At z=6 the distance grid has 0.4-unit cells. A sphere of radius
// 0.32 needs a finer grid for its changing normals. The adjacent flat
// receiver should stay on the original level at the same distance.
void CheckCurvedGiCoverage() {
    constexpr int extent = 96;
    auto scene = Plane();
    scene.width = scene.height = extent;
    scene.config.hybridSurfelCellSize = .2f;
    scene.config.hybridHalfRes = true;
    scene.config.hybridSurfelRaysPerSurfel = 1;
    RayHybridRtResources rt;
    Build(rt, scene);
    RayProgramLibrary library;
    std::string reason;
    Require(library.Initialize(reason), reason);
    RayMeshDraw draw;
    draw.material.doubleSided = true;
    draw.material.albedo[3] = 1;
    draw.mesh = UploadMesh(MakeSphere(.32f, 24, 32), reason);
    Require(bool(draw.mesh), reason);
    draw.world = Translation(0, 0, 6);
    scene.draws.push_back(draw);
    draw.mesh = UploadMesh(MakeQuad(.5f, .5f, false), reason);
    Require(bool(draw.mesh), reason);
    draw.world = Translation(1.5f, 0, 6);
    scene.draws.push_back(draw);
    for (int frame = 0; frame < 8; ++frame) {
        RenderGraph graph;
        RayGraphHandles handles;
        Require(graph.Begin(reason), reason);
        graph.AddPass<RayGBufferOpaquePass>("curved receiver", library, scene, handles);
        Require(AddRayHybridSurfelGiPasses(graph, rt, scene, handles, &reason), reason);
        AddSink(graph, handles.gbufferOpaque[3]);
        Execute(graph);
        if (frame < 7)
            rt.CommitFrame();
    }
    const auto pool = ReadBuffer<Surfel>(rt.SurfelPoolOutBuffer(), Slots);
    const auto gi = ReadTexture(rt.OutputGiTexture(), extent, extent);
    for (const auto& item : scene.draws)
        Graphics::Destroy(item.mesh);
    library.Shutdown();
    unsigned fine = 0, flat = 0;
    for (const auto& s : pool) {
        const auto& p = s.positionRadius;
        if (p[3] <= 0.f)
            continue;
        if (p[0] > .8f) {
            Require(std::abs(p[3] - .38f) < .001f, "flat receiver was subdivided");
            ++flat;
        } else if (std::abs(p[3] - .19f) < .001f) {
            ++fine;
        }
    }
    Require(flat && fine, "missing coarse plane or refined sphere");
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
            Require(gi[(extent / 2 + y) * extent + extent / 2 + x][3] > 0.f,
                    "uncovered curved receiver");
}

// Move the first cascade split across a fixed receiver. Two red fine
// donors and one blue coarse donor must give equal energy at the split,
// independent of the number of donors. Check both sides and a missing grid.
void CheckCascadeBlend() {
    constexpr float size = 5.f / 64.f;
    auto scene = Plane();
    scene.config.hybridSurfelCellSize = size;
    RayHybridRtResources rt;
    Build(rt, scene);
    AllocateSurfels(rt);
    auto stamps = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
    const auto stamp = *std::max_element(stamps.begin(), stamps.end());
    std::fill(stamps.begin(), stamps.end(), 0u);
    std::vector<Surfel> pool(Slots);
    const auto seed = [&](unsigned level, unsigned offset, float dx, Pixel value) {
        const float cell = size * float(1u << level);
        const Pixel pos{.53125f + dx, -.024f, 2.f, .95f * cell};
        const auto slot =
            PlaneCell(pos, cell, level) * RayHybridRtResources::kSurfelSlotsPerCell + offset;
        pool[slot] = {pos, {0, 0, -1, 4}, value};
        stamps[slot] = stamp;
        return slot;
    };
    seed(0, 0, 0, {1, 0, 0, 1});
    seed(0, 1, -.005f, {1, 0, 0, 1});
    const auto coarse = seed(1, 2, 0, {0, 0, 1, 1});
    std::string reason;
    Require(Graphics::WriteBuffer(rt.SurfelPoolOutBuffer(),
                                  {pool.data(), pool.size() * sizeof(Surfel)}, reason),
            reason);
    const auto upload = [&] {
        Require(Graphics::WriteBuffer(rt.SurfelStampBuffer(),
                                      {stamps.data(), stamps.size() * sizeof(unsigned)}, reason),
                reason);
    };
    upload();
    constexpr unsigned pixel = Size / 2 * Size + 24;
    for (float fov : {.36f, .37f, .3775f, .385f, .395f}) {
        scene.camera.tanHalfFovY = fov;
        Prepare(rt, scene);
        const auto rgb = SampleGi(rt)[pixel];
        const float dist = std::hypot(2.f, .53125f, .0625f * fov);
        const float split = (std::max)(2.f, 10.f * size / fov);
        const float u = std::clamp(.5f + (dist - split) / (2.f * size), 0.f, 1.f);
        const float expected = u * u * (3.f - 2.f * u);
        std::printf("GI cascade split=%.4f expected blue=%.5f actual=%.5f energy=%.5f\n", split,
                    expected, rgb[2], rgb[0] + rgb[2]);
        Require(std::abs(rgb[2] - expected) < .002f && std::abs(rgb[0] + rgb[2] - 1.f) < .002f &&
                    rgb[1] == 0.f && rgb[3] > .99f,
                "GI cascade discontinuity or energy mismatch");
    }
    stamps[coarse] = 0;
    upload();
    Require(SampleGi(rt)[pixel][0] > .99f, "GI dropped the only available cascade");

    // A newly revealed coarse cell must share coplanar irradiance beyond
    // the compact disc. Once both estimates settle, recover local detail.
    stamps[coarse] = stamp;
    const auto neighbor = seed(1, 1, 2.f * size, {0, 1, 0, 1});
    upload();
    const auto gather = [&](float observations) {
        pool[coarse].normalWeight[3] = pool[neighbor].normalWeight[3] = observations;
        Require(Graphics::WriteBuffer(rt.SurfelPoolOutBuffer(),
                                      {pool.data(), pool.size() * sizeof(Surfel)}, reason),
                reason);
        return SampleGi(rt)[pixel];
    };
    const auto fresh = gather(1.f);
    Require(fresh[1] > .15f && fresh[1] < .45f && std::abs(fresh[1] + fresh[2] - 1.f) < .01f,
            "new coarse receiver missing coplanar support");
    Require(gather(16.f)[2] > .99f, "settled receiver lost local irradiance");
}

// Two identical compact footprints must have the same influence until
// their measured uncertainty differs. Normalization must preserve flat light.
void CheckSurfelConfidence() {
    RayHybridRtResources rt;
    auto scene = Plane();
    Build(rt, scene);
    AllocateSurfels(rt);
    const Pixel pos{.03125f, -.03125f, 2, .475f};
    const Pixel n{0, 0, -1, 12};
    constexpr auto center = Size / 2 * Size + Size / 2;
    SeedSurfels(rt, {{pos, n, {1, 0, 0, 1}}, {pos, n, {0, 1, 0, 1}}});
    const auto balanced = SampleGi(rt)[center];
    Require(std::abs(balanced[0] - .5f) < .002f, "equal donors lost symmetry");
    auto words =
        ReadBuffer<unsigned>(rt.SurfelStampBuffer(), RayHybridRtResources::kSurfelRawOffset);
    const auto slot = PlaneCell(pos) * RayHybridRtResources::kSurfelSlotsPerCell;
    const auto stats = RayHybridRtResources::kSurfelStatsOffset + slot * 4u;
    const float variance = 3.f;
    std::memcpy(&words[stats + 2u], &variance, sizeof(variance));
    std::string reason;
    Require(Graphics::WriteBuffer(rt.SurfelStampBuffer(),
                                  {words.data(), words.size() * sizeof(unsigned)}, reason),
            reason);
    const auto filtered = SampleGi(rt)[center];
    Require(filtered[0] < .35f && std::abs(filtered[0] + filtered[1] - 1.f) < .002f,
            "uncertain donor was not downweighted or the filter lost energy");
}

void CheckGiRefresh() {
    auto scene = Plane();
    scene.config.hybridSurfelTimeSlice = 4;
    RayHybridRtResources rt;
    Build(rt, scene);
    AllocateSurfels(rt);
    const auto stamps = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
    const auto first = *std::max_element(stamps.begin(), stamps.end());
    const auto center = Size / 2 * Size + Size / 2;
    const auto draw = [&](unsigned age, float light, float dx = 0.f) {
        Prepare(rt, scene);
        const Surfel receiver{{.03125f, -.03125f, 2, .475f},
                              {0, 0, -1, 4},
                              {light, light, light, float(first + age)}};
        SeedSurfels(rt, {receiver});
        const auto raw = SampleGi(rt);
        const Chain chain{
            Signal::Gi, "refresh", raw, {rt.GiAtrousTexture(0)}, rt.CurrGiHistoryBuffer()};
        const auto history = RunTemporal(rt, chain, {dx / Size, 0, 2, 1});
        const auto value = ReadTexture(rt.GiAtrousTexture(0))[center];
        rt.CommitFrame();
        return std::make_pair(history[center].length, value[0]);
    };
    Require(draw(0, .25f).first == 1.f, "cold GI observation");
    const auto updated = draw(1, .375f);
    Require(updated.first == 2.f && updated.second > .25f && updated.second < .375f,
            "new GI observation did not contribute");
    for (int i = 0; i < 3; ++i)
        Require(draw(1, .375f) == updated, "repeated GI observation changed history");
    Require(draw(5, .375f).first == 3.f, "equal radiance with fresh timestamp was ignored");
    const auto moved = draw(6, 2.f, 6.f);
    Require(moved.first <= 1.01f && moved.second > 1.95f,
            "large lighting step on a moving receiver retained stale screen history");
}

// A white RGBM sky and a receiver facing away from all geometry have
// constant incident radiance. MIS must neither lose nor duplicate energy.
void CheckGiEnvironment() {
    RayHybridRtResources rt;
    auto scene = Plane();
    Build(rt, scene);
    scene.skyboxTexture = rt.DummyWhiteTexture();
    scene.skyboxMaxRange = .625f;
    scene.config.hybridSurfelRaysPerSurfel = 4;
    scene.config.iblIntensity = 1.f;
    scene.config.skyboxExposure = 1.f;
    Prepare(rt, scene);
    AllocateSurfels(rt);
    const auto stamps = ReadBuffer<unsigned>(rt.SurfelStampBuffer(), Slots);
    const auto stamp = *std::max_element(stamps.begin(), stamps.end());
    const Surfel receiver{{0, 0, 2, .475f}, {0, 0, 1, 0}, {}};
    std::vector<Surfel> pool(Slots);
    const auto slot =
        PlaneCell(receiver.positionRadius) * RayHybridRtResources::kSurfelSlotsPerCell;
    pool[slot] = receiver;
    std::vector<unsigned> live(Slots);
    live[slot] = stamp;
    std::string reason;
    Require(Graphics::WriteBuffer(rt.SurfelPoolInBuffer(),
                                  {pool.data(), pool.size() * sizeof(Surfel)}, reason),
            reason);
    Require(Graphics::WriteBuffer(rt.SurfelStampBuffer(),
                                  {live.data(), live.size() * sizeof(unsigned)}, reason),
            reason);
    TraceSurfels(rt);
    const auto result = ReadBuffer<Surfel>(rt.SurfelPoolOutBuffer(), Slots)[slot].radianceAge;
    for (int c = 0; c < 3; ++c)
        Require(std::abs(result[c] - .625f) < .001f, "constant HDR environment energy");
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
        g.Texture(rt.OutputSsdoTexture()), g.Buffer(rt.GlassLightBuffer()), true);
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
            g.Texture(rt.OutputSsdoTexture()), g.Buffer(rt.GlassLightBuffer()), final);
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
            g.Texture(rt.OutputReflectionTexture()), g.Texture(rt.RawReflectionTexture()),
            g.Texture(rt.PreviousReflectionTexture()), final);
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
                float distance = std::abs(value(i) - value(j)) / sigma;
                if (signal == Signal::Gi) {
                    // Saturated transmission can share the floor's luminance.
                    for (int k = 0; k < 3; ++k) {
                        const float delta =
                            source[i][k] / (.05f + value(i)) - source[j][k] / (.05f + value(j));
                        distance += 3.f * delta * delta;
                    }
                }
                const float w = kernel * std::exp(-distance);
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
        CheckDistantContact();
        CheckSoftShadow();
        for (bool half : {false, true}) {
            CheckMovingPenumbra(half, true, false);
            CheckMovingPenumbra(half, false, false);
            CheckMovingPenumbra(half, false, true);
        }
        CheckEmitterCoverage();
        CheckGlass();
        CheckMirrorReturn();
        CheckInterleavedReflection(1.f);
        CheckInterleavedReflection(Smoothness);
        CheckIndirectLighting();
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
        CheckSurfelCrease(rt);
        CheckRawSurfelDisks(rt, prefix);
        CheckSurfelAllocationPressure();
        CheckSurfelDensity();
        CheckPixelCoverage();
        CheckProjectedSurfels();
        CheckSurfelHandoff();
        CheckCascadeBlend();
        CheckCurvedGiCoverage();
        CheckSurfelConfidence();
        CheckGiRefresh();
        CheckGiEnvironment();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[FAIL] %s: %s\n", backend.c_str(), e.what());
        return 1;
    }
    return 0;
}
