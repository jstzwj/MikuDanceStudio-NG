// Regression test for the deferred opaque + forward transparent hybrid.
//
// Two overlapping semi-transparent quads at different depths:
//   * forward mode sorts transparent draws back-to-front, so feeding the draws
//     in either order must produce byte-identical output;
//   * the legacy single-layer alpha G-Buffer keeps whichever draw was written
//     last, so reversing the order changes the image (the bug this mode fixes);
//   * the two-layer forward image must differ from each single-layer image,
//     proving both layers contribute instead of one being discarded.

#include "ray_ab_test_common.hpp"

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;
using namespace mikudancestudio::ray::test_util;

namespace {

int Fail(int line, const char* what) {
    std::printf("ray_transparent_order_test FAILED at line %d: %s\n", line, what);
    return line;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, #expr);                                                          \
    } while (false)

RayMeshDraw MakeTransparentQuad(MeshHandle mesh, float z, std::array<float, 3> color, float alpha) {
    RayMeshDraw d;
    d.mesh = mesh;
    d.world = RayIdentityMatrix();
    d.world.m[13] = 1.5f;
    d.world.m[14] = z;
    d.material.albedo = {color[0], color[1], color[2], alpha};
    d.material.smoothness = 0.2f;
    d.material.metalness = 0.0f;
    d.material.specularF0 = {0.04f, 0.04f, 0.04f};
    d.transparent = true;
    return d;
}

RayMeshDraw MakeOpaqueQuad(MeshHandle mesh, float z, std::array<float, 3> color,
                           float scale = 1.0f) {
    RayMeshDraw d = MakeTransparentQuad(mesh, z, color, 1.0f);
    d.transparent = false;
    d.world.m[0] = d.world.m[5] = d.world.m[10] = scale;
    return d;
}

// Emissive glow layer. `additive` selects MMD's "Add" blend; without it the
// same layer is an ordinary alpha blend that replaces the background.
RayMeshDraw MakeGlowQuad(MeshHandle mesh, float z, std::array<float, 3> glow, bool additive,
                         float scale = 1.0f) {
    RayMeshDraw d = MakeTransparentQuad(mesh, z, {0.02f, 0.02f, 0.02f}, 0.5f);
    d.material.shadingModel = RayShadingModel::Emissive;
    d.material.emissiveIntensity = 1.0f;
    d.material.customDataB = glow;
    d.additive = additive;
    d.world.m[0] = d.world.m[5] = d.world.m[10] = scale;
    return d;
}

RaySceneInputs MakeScene(std::uint32_t w, std::uint32_t h, std::vector<RayMeshDraw> draws) {
    RaySceneInputs s;
    s.width = w;
    s.height = h;
    const std::array<float, 3> eye{0.0f, 3.5f, -13.0f};
    const std::array<float, 3> at{0.0f, 1.5f, 0.0f};
    const std::array<float, 3> up{0.0f, 1.0f, 0.0f};
    const float fovY = 30.0f * kPi / 180.0f;
    s.camera.view = RayLookAtLH(eye, at, up);
    s.camera.viewInverse = RayInverseRigid(s.camera.view);
    s.camera.proj = RayPerspectiveFovLH(fovY, float(w) / float(h), 0.5f, 200.0f);
    s.camera.tanHalfFovY = std::tan(fovY * 0.5f);
    s.camera.tanHalfFovX = s.camera.tanHalfFovY * float(w) / float(h);
    s.camera.nearZ = 0.5f;
    s.camera.farZ = 200.0f;
    s.shadowNearZ = 1.0f;
    s.shadowFarZ = 60.0f;

    s.config.enableShadows = false;
    s.config.enableSSDO = false;
    s.config.enableSSSS = false;
    s.config.enableSSR = false;
    s.config.enableBloom = false;
    s.config.enableFog = false;
    s.config.enableOutline = false;
    s.config.enableBokehDOF = false;
    s.config.enableEyeAdaptation = false;
    s.config.aaMode = RayAntiAliasingMode::Off;
    s.config.sunIntensity = 2.0f;
    s.config.iblIntensity = 1.0f;
    s.draws = std::move(draws);
    return s;
}

int Run() {
    std::string reason;
    auto hostPtr = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!hostPtr) {
        std::printf("ray_transparent_order_test skipped: Vulkan unavailable (%s)\n",
                    reason.c_str());
        return 77;
    }
    GraphicsHost& host = *hostPtr;

    RayProgramLibrary lib;
    CHECK(lib.Initialize(reason));
    const auto quad = UploadMesh(MakeQuad(1.4f, 1.4f, false), reason);
    CHECK(quad);

    constexpr std::uint32_t W = 96, H = 96;
    const auto rtComposite =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    CHECK(rtComposite);

    auto render = [&](const RaySceneInputs& scene, std::vector<std::uint8_t>& out) -> bool {
        RenderGraph graph;
        if (!graph.Begin(reason))
            return false;
        RayGraphHandles handles;
        RayPipelineImports imports;
        imports.deferredTransparentOut = rtComposite;
        if (!BuildRayPipelineGraph(graph, lib, scene, handles, imports))
            return false;
        if (!graph.End(reason))
            return false;
        if (!graph.Execute(nullptr, &reason))
            return false;
        RenderTargetReadback rb;
        if (!host.ReadTarget(rtComposite, rb, reason))
            return false;
        out = std::move(rb.bytes);
        return true;
    };

    // Near quad (red) in front of far quad (blue); both half transparent.
    const auto nearQuad = MakeTransparentQuad(quad, -7.0f, {0.9f, 0.15f, 0.1f}, 0.5f);
    const auto farQuad = MakeTransparentQuad(quad, -10.0f, {0.1f, 0.25f, 0.95f}, 0.5f);

    auto forwardA = MakeScene(W, H, {nearQuad, farQuad});
    auto forwardB = MakeScene(W, H, {farQuad, nearQuad});
    auto gbufferA = MakeScene(W, H, {nearQuad, farQuad});
    auto gbufferB = MakeScene(W, H, {farQuad, nearQuad});
    gbufferA.config.transparentForward = false;
    gbufferB.config.transparentForward = false;

    std::vector<std::uint8_t> fwdAB, fwdBA, gbAB, gbBA;
    std::vector<std::uint8_t> fwdNear, fwdFar;
    CHECK(render(forwardA, fwdAB));
    CHECK(render(forwardB, fwdBA));
    CHECK(render(gbufferA, gbAB));
    CHECK(render(gbufferB, gbBA));
    CHECK(render(MakeScene(W, H, {nearQuad}), fwdNear));
    CHECK(render(MakeScene(W, H, {farQuad}), fwdFar));

    // Forward: draw order must not matter (back-to-front sorting).
    CHECK(fwdAB == fwdBA);
    // Legacy single-layer alpha G-Buffer: draw order still changes the result.
    CHECK(gbAB != gbBA);
    // Both layers contribute in forward mode; neither single layer matches.
    CHECK(fwdAB != fwdNear);
    CHECK(fwdAB != fwdFar);
    // The legacy path keeps one overwritten layer per pixel, so its image is
    // neither the forward two-layer composite nor stable under draw order.
    CHECK(fwdAB != gbAB);

    // Additive ("Add") layers must add light over the scene instead of
    // replacing it, and must not touch the background where they do not cover.
    const auto glow = MakeGlowQuad(quad, -10.0f, {0.35f, 0.05f, 0.02f}, true, 6.0f);
    const auto blend = MakeGlowQuad(quad, -10.0f, {0.35f, 0.05f, 0.02f}, false, 6.0f);
    std::vector<std::uint8_t> emptyImg, additiveImg, blendImg;
    CHECK(render(MakeScene(W, H, {}), emptyImg));
    CHECK(render(MakeScene(W, H, {glow}), additiveImg));
    CHECK(render(MakeScene(W, H, {blend}), blendImg));
    // Read the actual RGBA16F channels. Comparing individual bytes can
    // report a decrease whenever the mantissa wraps into the exponent.
    CHECK(emptyImg.size() == std::size_t(W) * H * 8);
    CHECK(additiveImg.size() == emptyImg.size() && blendImg.size() == emptyImg.size());
    const auto pixel = [](const std::vector<std::uint8_t>& img, std::size_t p) {
        std::uint16_t rgba[4];
        std::memcpy(rgba, &img[p * sizeof(rgba)], sizeof(rgba));
        return std::array<float, 3>{HalfToFloat(rgba[0]), HalfToFloat(rgba[1]),
                                    HalfToFloat(rgba[2])};
    };
    std::size_t probe = 0;
    float bestDelta = -1.0f;
    for (std::size_t p = 0; p < std::size_t(W) * H; ++p) {
        const auto delta = pixel(additiveImg, p)[0] - pixel(emptyImg, p)[0];
        if (delta > bestDelta) {
            bestDelta = delta;
            probe = p;
        }
    }
    const auto base = pixel(emptyImg, probe), added = pixel(additiveImg, probe),
               blended = pixel(blendImg, probe);
    std::printf("  additive probe: base %.4f %.4f %.4f / added %.4f %.4f %.4f / "
                "blend %.4f %.4f %.4f\n",
                base[0], base[1], base[2], added[0], added[1], added[2], blended[0], blended[1],
                blended[2]);
    // The glow adds red without dimming the green/blue background.
    CHECK(added[0] > base[0]);
    CHECK(added[1] >= base[1] && added[2] >= base[2]);
    // The same layer without "Add" covers the background instead.
    CHECK(blendImg != additiveImg);
    CHECK(blended[1] < base[1] && blended[2] < base[2]);

    std::printf("  [PASS] forward transparent order-independent and two-layer composite\n");
    std::printf("  [PASS] additive layers add light and never occlude the scene\n");

    Graphics::Destroy(rtComposite);
    Graphics::Destroy(quad);
    lib.Shutdown();
    hostPtr.reset();
    std::printf("ray_transparent_order_test ALL PASSED\n");
    return 0;
}

} // namespace

int main() {
    return Run();
}
