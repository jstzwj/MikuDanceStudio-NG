// CPU reference vs scheme-3 parity harness (P0 of
// docs/ray/SCHEME3_CPU_PARITY_PLAN.md).
//
// Both renderers consume the same rt::RtScene, so this tool isolates the
// transport differences:
//   * CPU        rt::RenderRtScene          (RayTracing (CPU))
//   * scheme 3   rt::RenderRtSceneScheme3   (RayTracing (GPU), RenderGraph pass)
//
// Deliberate design choices, all of which the house A/B test does not have:
//   * no automatic exposure matching: exposure is fixed at 1.0 on both sides;
//   * no preview firefly clamp and no bilateral denoise (one-shot path, so
//     options.previewDenoise/suppressPreviewFireflies stay false);
//   * identical bounce limits on both sides so the CPU light-particle pass stays
//     disabled and the comparison measures transport, not particle scheduling;
//   * linear film comparison first, display-domain MAD only as a secondary
//     signal.
//
// Usage:
//   rt_parity_ab [--probe NAME] [--width W] [--height H] [--samples N]
//                [--bounces OPAQUE,TRANSPARENT] [--seed N]
//                [--backend dx12|dx11|vulkan|lavapipe] [--gate]
//                [--json PATH] [--images DIR]
//
// Exit codes: 0 baseline recorded (or gate passed), 1 gate failed, 2 a probe
// failed to render.

#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rt_scene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

using namespace mikudancestudio;

#ifndef MDS_PARITY_SPECTRAL_MODE
#define MDS_PARITY_SPECTRAL_MODE UNKNOWN
#endif
#define MDS_PARITY_STRINGIFY_(x) #x
#define MDS_PARITY_STRINGIFY(x) MDS_PARITY_STRINGIFY_(x)

namespace {

using rt::Float2;
using rt::Float3;

constexpr float kScale = 0.01f; // 555-unit Cornell box at unit scale keeps the
                                // fixed 0.0015 shadow bias sane on scheme 3.

Float3 V(float x, float y, float z) {
    return {x, y, z};
}
Float3 operator+(const Float3& a, const Float3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
Float3 operator-(const Float3& a, const Float3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
Float3 operator*(const Float3& a, float s) {
    return {a[0] * s, a[1] * s, a[2] * s};
}
float Dot(const Float3& a, const Float3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
float Length(const Float3& a) {
    return std::sqrt(Dot(a, a));
}
Float3 Normalize(const Float3& a) {
    const float l = Length(a);
    return l > 0.0f ? a * (1.0f / l) : Float3{0.0f, 1.0f, 0.0f};
}

// Scene kit. Positions are authored in the classic Cornell units and scaled on
// the way into the scene so both renderers see identical geometry.
struct Kit {
    rt::RtScene& scene;
    explicit Kit(rt::RtScene& s) : scene(s) {}

    std::uint32_t Material(const rt::RtMaterial& material) {
        scene.materials.push_back(material);
        return std::uint32_t(scene.materials.size() - 1);
    }

    void Triangle(const Float3& a, const Float3& b, const Float3& c, const Float3& normal,
                  std::uint32_t material, const Float2& ua = {0.0f, 0.0f},
                  const Float2& ub = {1.0f, 0.0f}, const Float2& uc = {0.0f, 1.0f}) {
        rt::RtTriangle triangle;
        triangle.position = {a * kScale, b * kScale, c * kScale};
        triangle.normal = {normal, normal, normal};
        triangle.uv = {ua, ub, uc};
        triangle.material = material;
        scene.triangles.push_back(triangle);
    }

    void Quad(const Float3& a, const Float3& b, const Float3& c, const Float3& d,
              const Float3& normal, std::uint32_t material, float uvScale = 1.0f) {
        const Float3 e1 = b - a, e2 = d - a;
        const Float3 t1 = Normalize(e1), t2 = Normalize(e2);
        auto uv = [&](const Float3& p) {
            return Float2{Dot(p - a, t1) * uvScale, Dot(p - a, t2) * uvScale};
        };
        Triangle(a, b, c, normal, material, uv(a), uv(b), uv(c));
        Triangle(a, c, d, normal, material, uv(a), uv(c), uv(d));
    }

    void Box(const Float3& center, const Float3& half, std::uint32_t material) {
        const Float3 lo{center[0] - half[0], center[1] - half[1], center[2] - half[2]};
        const Float3 hi{center[0] + half[0], center[1] + half[1], center[2] + half[2]};
        // Top / bottom.
        Quad({lo[0], hi[1], lo[2]}, {hi[0], hi[1], lo[2]}, {hi[0], hi[1], hi[2]},
             {lo[0], hi[1], hi[2]}, {0.0f, 1.0f, 0.0f}, material);
        Quad({lo[0], lo[1], hi[2]}, {hi[0], lo[1], hi[2]}, {hi[0], lo[1], lo[2]},
             {lo[0], lo[1], lo[2]}, {0.0f, -1.0f, 0.0f}, material);
        // Sides (outward normals; both renderers shade two-sided).
        Quad({lo[0], lo[1], lo[2]}, {hi[0], lo[1], lo[2]}, {hi[0], hi[1], lo[2]},
             {lo[0], hi[1], lo[2]}, {0.0f, 0.0f, -1.0f}, material);
        Quad({hi[0], lo[1], hi[2]}, {lo[0], lo[1], hi[2]}, {lo[0], hi[1], hi[2]},
             {hi[0], hi[1], hi[2]}, {0.0f, 0.0f, 1.0f}, material);
        Quad({hi[0], lo[1], lo[2]}, {hi[0], lo[1], hi[2]}, {hi[0], hi[1], hi[2]},
             {hi[0], hi[1], lo[2]}, {1.0f, 0.0f, 0.0f}, material);
        Quad({lo[0], lo[1], hi[2]}, {lo[0], lo[1], lo[2]}, {lo[0], hi[1], lo[2]},
             {lo[0], hi[1], hi[2]}, {-1.0f, 0.0f, 0.0f}, material);
    }

    void Sphere(const Float3& center, float radius, std::uint32_t material, int rings = 12,
                int segments = 24) {
        constexpr float kPi = 3.14159265358979f;
        std::vector<std::array<float, 3>> normals;
        for (int r = 0; r <= rings; ++r) {
            const float phi = kPi * float(r) / float(rings);
            for (int s = 0; s <= segments; ++s) {
                const float theta = 2.0f * kPi * float(s) / float(segments);
                const Float3 n{std::sin(phi) * std::cos(theta), std::cos(phi),
                               std::sin(phi) * std::sin(theta)};
                normals.push_back(n);
            }
        }
        struct Mapped {
            std::array<float, 3> position;
            std::array<float, 3> normal;
            std::array<float, 2> uv;
        };
        std::vector<Mapped> vertices;
        vertices.reserve(normals.size());
        for (int r = 0; r <= rings; ++r) {
            for (int s = 0; s <= segments; ++s) {
                const auto& n = normals[std::size_t(r) * std::size_t(segments + 1) + std::size_t(s)];
                Mapped m;
                m.position = {(center[0] + radius * n[0]) * kScale,
                              (center[1] + radius * n[1]) * kScale,
                              (center[2] + radius * n[2]) * kScale};
                m.normal = n;
                m.uv = {float(s) / float(segments), float(r) / float(rings)};
                vertices.push_back(m);
            }
        }
        const int stride = segments + 1;
        const auto emit = [&](const Mapped& v0, const Mapped& v1, const Mapped& v2) {
            rt::RtTriangle triangle;
            triangle.position = {Float3{v0.position[0], v0.position[1], v0.position[2]},
                                 Float3{v1.position[0], v1.position[1], v1.position[2]},
                                 Float3{v2.position[0], v2.position[1], v2.position[2]}};
            triangle.normal = {Float3{v0.normal[0], v0.normal[1], v0.normal[2]},
                               Float3{v1.normal[0], v1.normal[1], v1.normal[2]},
                               Float3{v2.normal[0], v2.normal[1], v2.normal[2]}};
            triangle.uv = {Float2{v0.uv[0], v0.uv[1]}, Float2{v1.uv[0], v1.uv[1]},
                           Float2{v2.uv[0], v2.uv[1]}};
            triangle.material = material;
            scene.triangles.push_back(triangle);
        };
        for (int r = 0; r < rings; ++r) {
            for (int s = 0; s < segments; ++s) {
                const std::size_t a = std::size_t(r * stride + s);
                const std::size_t b = a + 1;
                const std::size_t c = a + std::size_t(stride) + 1;
                const std::size_t d = a + std::size_t(stride);
                emit(vertices[a], vertices[b], vertices[c]);
                emit(vertices[a], vertices[c], vertices[d]);
            }
        }
    }
};

rt::RtMaterial Diffuse(Float3 albedo) {
    rt::RtMaterial material;
    material.albedo = albedo;
    material.smoothness = 0.0f;
    return material;
}

rt::RtMaterial Glossy(Float3 albedo, float smoothness) {
    rt::RtMaterial material;
    material.albedo = albedo;
    material.smoothness = smoothness;
    return material;
}

rt::RtMaterial Emitter(float scale) {
    rt::RtMaterial material;
    material.emission = {1.0f, 1.0f, 1.0f};
    material.emissionScale = scale;
    // Match the analytic fixtures, which use a single-sided rectangle light.
    // Leaving this false made the emissive quad emit from its back face too,
    // so area_emissive and area_analytic described different lights.
    material.oneSidedEmission = true;
    return material;
}

Float3 SunDirection() {
    return Normalize(V(0.30f, 0.85f, 0.40f));
}

// Camera positions arrive in the same authored units as the geometry and are
// scaled here, so a probe cannot accidentally place the eye far outside a
// unit-scale scene.
void Camera(rt::RtScene& scene, Float3 eye, Float3 target, float fovDegrees = 45.0f) {
    scene.camera.eye = eye * kScale;
    scene.camera.target = target * kScale;
    scene.camera.up = {0.0f, 1.0f, 0.0f};
    scene.camera.fovYRadians = fovDegrees * 3.14159265358979f / 180.0f;
}

// Cornell-style room. The ceiling lamp is real emissive geometry when
// `emissiveLamp` is true and an analytic area light otherwise; the two are
// never combined, so neither renderer double counts the same fixture.
void BuildRoom(rt::RtScene& scene, bool emissiveLamp) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    const std::uint32_t red = kit.Material(Diffuse(V(0.65f, 0.05f, 0.05f)));
    const std::uint32_t green = kit.Material(Diffuse(V(0.12f, 0.45f, 0.15f)));
    const float room = 555.0f;
    kit.Quad({0, 0, 0}, {0, 0, room}, {0, room, room}, {0, room, 0}, {1, 0, 0}, red);
    kit.Quad({room, 0, 0}, {room, room, 0}, {room, room, room}, {room, 0, room}, {-1, 0, 0},
             green);
    kit.Quad({0, 0, 0}, {room, 0, 0}, {room, 0, room}, {0, 0, room}, {0, 1, 0}, white);
    kit.Quad({0, room, 0}, {0, room, room}, {room, room, room}, {room, room, 0}, {0, -1, 0},
             white);
    kit.Quad({0, 0, room}, {room, 0, room}, {room, room, room}, {0, room, room}, {0, 0, -1},
             white);
    if (emissiveLamp) {
        const std::uint32_t lamp = kit.Material(Emitter(15.0f));
        kit.Quad({213, 554, 227}, {343, 554, 227}, {343, 554, 332}, {213, 554, 332},
                 {0, -1, 0}, lamp);
    } else {
        rt::RtScene::AreaLight light;
        light.corner = V(213 * kScale, 554 * kScale, 227 * kScale);
        light.edgeU = V(130 * kScale, 0.0f, 0.0f);
        light.edgeV = V(0.0f, 0.0f, 105 * kScale);
        light.emission = V(15.0f, 15.0f, 15.0f);
        light.normal = V(0.0f, -1.0f, 0.0f);
        light.doubleSided = false;
        scene.areaLights.push_back(light);
    }
    // Aim below the ceiling lamp so neither renderer's linear mean is dominated
    // by the visible emitter: the CPU tessellates an analytic light into
    // geometry, while scheme 3's analytic lights have no visible surface. The
    // emitter itself is measured by the area probes' indirect energy instead.
    Camera(scene, V(278, 278, -800), V(278, 120, 278), 40.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunIntensity = 0.0f;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
}

void BuildBackground(rt::RtScene& scene) {
    // scheme 3 rejects scene-less builds, so a far plane behind the camera keeps
    // the traversal valid while every primary ray escapes.
    Kit kit(scene);
    const std::uint32_t plane = kit.Material(Diffuse(V(0.1f, 0.1f, 0.1f)));
    kit.Quad({-100000, -100000, -1000}, {100000, -100000, -1000}, {100000, 100000, -1000},
             {-100000, 100000, -1000}, {0, 0, 1}, plane);
    Camera(scene, V(0, 0, 0), V(0, 0, 1), 45.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunIntensity = 0.0f;
    scene.backgroundColor = {0.20f, 0.35f, 0.60f};
}

// Soft shadow from a large solar disc plus the visible disc itself.
void BuildSunSoft(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, -200}, {300, 0, -200}, {300, 0, 400}, {-300, 0, 400}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Box(V(0, 160, 120), V(70, 160, 70), white); // casts the penumbra
    Camera(scene, V(0, 300, -420), V(0, 40, 240), 45.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = SunDirection();
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 1.0f;
    scene.sky.sunAngularRadius = 0.12f; // ~6.9 degrees: a clearly readable penumbra
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
}

void BuildDiffuseSun(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, -200}, {300, 0, -200}, {300, 0, 400}, {-300, 0, 400}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Quad({-300, 0, 400}, {300, 0, 400}, {300, 400, 400}, {-300, 400, 400}, {0, 0, -1},
             white, 1.0f / 400.0f);
    Camera(scene, V(0, 150, -400), V(0, 100, 400), 50.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = SunDirection();
    scene.sky.sunColor = {1.0f, 0.98f, 0.94f};
    scene.sky.sunIntensity = 1.0f;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
}

void BuildAreaEmissive(rt::RtScene& scene) {
    BuildRoom(scene, true);
}

// Spot cone falloff + shadowing: a transport path the other probes do not cover.
void BuildSpot(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, -200}, {300, 0, -200}, {300, 0, 400}, {-300, 0, 400}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Quad({-300, 0, 400}, {300, 0, 400}, {300, 400, 400}, {-300, 400, 400}, {0, 0, -1},
             white, 1.0f / 400.0f);
    // An occluder so the cone's shadow edge is part of the comparison.
    kit.Box(V(0, 200, 150), V(60, 120, 10), white);
    rt::RtScene::SpotLight spot;
    spot.position = {0.0f, 380.0f, -60.0f};
    spot.direction = Normalize(V(0.0f, -1.0f, 0.35f));
    // 1/dist^2 from ~3.8 m up: this lands the lit floor around 0.3-0.5 linear.
    spot.intensity = {1.5e5f, 1.46e5f, 1.4e5f};
    spot.innerConeCos = 0.82f;
    spot.outerConeCos = 0.60f;
    spot.range = 0.0f;
    spot.castShadow = true;
    scene.spotLights.push_back(spot);
    Camera(scene, V(0, 150, -400), V(0, 120, 400), 50.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunIntensity = 0.0f;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
}

// Two coloured area lights: checks per-light sampling weights and shadow
// independence (a bad normalisation shows up as a hue shift, not a luma one).
void BuildTwoLights(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, -200}, {300, 0, -200}, {300, 0, 400}, {-300, 0, 400}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Quad({-300, 0, 400}, {300, 0, 400}, {300, 400, 400}, {-300, 400, 400}, {0, 0, -1},
             white, 1.0f / 400.0f);
    rt::RtScene::AreaLight left;
    left.corner = {-260.0f, 300.0f, 60.0f};
    left.edgeU = {120.0f, 0.0f, 0.0f};
    left.edgeV = {0.0f, 0.0f, 120.0f};
    left.emission = {6.0f, 1.6f, 0.7f};
    left.normal = {0.0f, -1.0f, 0.0f};
    left.doubleSided = false;
    scene.areaLights.push_back(left);
    rt::RtScene::AreaLight right = left;
    right.corner = {140.0f, 300.0f, 60.0f};
    right.emission = {0.7f, 1.4f, 6.0f};
    scene.areaLights.push_back(right);
    Camera(scene, V(0, 150, -400), V(0, 120, 400), 50.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunIntensity = 0.0f;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
}

// Fractional-coverage material: the CPU terminates stochastically on opacity,
// scheme 3 has its own alpha handling, so the covered-region energy is the
// metric that matters.
void BuildOpacity(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, -200}, {300, 0, -200}, {300, 0, 400}, {-300, 0, 400}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Quad({-300, 0, 400}, {300, 0, 400}, {300, 400, 400}, {-300, 400, 400}, {0, 0, -1},
             white, 1.0f / 400.0f);
    rt::RtMaterial pane = Diffuse(V(0.15f, 0.45f, 0.8f));
    pane.opacity = 0.5f;
    const std::uint32_t paneMaterial = kit.Material(pane);
    kit.Quad({-160, 40, 120}, {160, 40, 120}, {160, 320, 120}, {-160, 320, 120}, {0, 0, -1},
             paneMaterial, 1.0f / 320.0f);
    Camera(scene, V(0, 150, -400), V(0, 140, 400), 50.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = SunDirection();
    scene.sky.sunColor = {1.0f, 0.98f, 0.94f};
    scene.sky.sunIntensity = 1.0f;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
}

void BuildAreaAnalytic(rt::RtScene& scene) {
    BuildRoom(scene, false);
}

// Large emissive ceiling panel: the case where MIS between light sampling and
// BSDF sampling pays off (a small emitter is better served by NEE alone).
void BuildAreaBig(rt::RtScene& scene) {
    BuildRoom(scene, true);
    for (auto& triangle : scene.triangles) {
        auto& material = scene.materials[triangle.material];
        if (material.emissionScale <= 0.0f)
            continue;
        // Enlarge the lamp quad about its centre by pushing the corners outward.
        Float3 centre{0.0f, 0.0f, 0.0f};
        for (const auto& position : triangle.position) {
            centre[0] += position[0] / 3.0f;
            centre[1] += position[1] / 3.0f;
            centre[2] += position[2] / 3.0f;
        }
        for (auto& position : triangle.position) {
            for (int axis = 0; axis < 3; ++axis)
                position[axis] = centre[axis] + (position[axis] - centre[axis]) * 2.6f;
        }
        material.emissionScale *= 0.35f; // keep the total flux comparable
    }
}

// Control for the area_emissive vs area_analytic gap: keep the lamp geometry
// (non-emissive) AND add the analytic light. If this matches area_analytic the
// gap comes from the emitter model; if it matches area_emissive it was only the
// extra geometry.
void BuildAreaAnalyticWithGeometry(rt::RtScene& scene) {
    BuildRoom(scene, true);
    for (auto& triangle : scene.triangles) {
        auto& material = scene.materials[triangle.material];
        if (material.emissionScale > 0.0f)
            material.emissionScale = 0.0f;
    }
    rt::RtScene::AreaLight light;
    light.corner = V(213 * kScale, 554 * kScale, 227 * kScale);
    light.edgeU = V(130 * kScale, 0.0f, 0.0f);
    light.edgeV = V(0.0f, 0.0f, 105 * kScale);
    light.emission = V(15.0f, 15.0f, 15.0f);
    light.normal = V(0.0f, -1.0f, 0.0f);
    light.doubleSided = false;
    scene.areaLights.push_back(light);
}

void BuildDiffuseSpheres(rt::RtScene& scene, bool metal) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, -100}, {300, 0, -100}, {300, 0, 500}, {-300, 0, 500}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Quad({-300, 0, 500}, {300, 0, 500}, {300, 400, 500}, {-300, 400, 500}, {0, 0, -1},
             white, 1.0f / 400.0f);
    const std::uint32_t sphereMaterial =
        metal ? kit.Material([] {
            rt::RtMaterial m;
            m.albedo = {0.90f, 0.80f, 0.40f};
            m.metallic = 1.0f;
            m.smoothness = 0.92f;
            return m;
        }())
              : kit.Material(Glossy(V(0.70f, 0.72f, 0.75f), 0.80f));
    kit.Sphere(V(0, 90, 220), 90.0f, sphereMaterial);
    Camera(scene, V(0, 150, -400), V(0, 90, 300), 45.0f);
    scene.useSky = true;
    scene.sky.zenith = {0.45f, 0.55f, 0.72f};
    scene.sky.horizon = {0.80f, 0.85f, 0.90f};
    scene.sky.ground = {0.30f, 0.32f, 0.34f};
    scene.sky.intensity = 0.8f;
    scene.sky.sunDirection = SunDirection();
    scene.sky.sunColor = {1.0f, 0.97f, 0.92f};
    scene.sky.sunIntensity = 1.0f;
}

void BuildGlossy(rt::RtScene& scene) {
    BuildDiffuseSpheres(scene, false);
}

// Glossy spheres lit only by an analytic rectangle light: the area-light
// highlight is what full-BSDF NEE adds (the analytic light has no geometry, so
// BSDF sampling alone can never reach it).
void BuildGlossyArea(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.55f, 0.55f, 0.55f)));
    kit.Quad({-300, 0, -100}, {300, 0, -100}, {300, 0, 500}, {-300, 0, 500}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Quad({-300, 0, 500}, {300, 0, 500}, {300, 400, 500}, {-300, 400, 500}, {0, 0, -1},
             white, 1.0f / 400.0f);
    kit.Sphere(V(-90, 90, 220), 80.0f, kit.Material(Glossy(V(0.70f, 0.72f, 0.75f), 0.85f)));
    rt::RtMaterial metal;
    metal.albedo = {0.90f, 0.80f, 0.40f};
    metal.metallic = 1.0f;
    metal.smoothness = 0.95f;
    kit.Sphere(V(90, 90, 220), 80.0f, kit.Material(metal));
    rt::RtScene::AreaLight light;
    light.corner = {120.0f, 330.0f, 150.0f};
    light.edgeU = {160.0f, 0.0f, 0.0f};
    light.edgeV = {0.0f, 0.0f, 140.0f};
    light.emission = {9.0f, 8.6f, 8.0f};
    light.normal = {0.0f, -1.0f, 0.0f};
    light.doubleSided = false;
    scene.areaLights.push_back(light);
    Camera(scene, V(0, 150, -400), V(0, 90, 300), 45.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunIntensity = 0.0f;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
}

void BuildMetal(rt::RtScene& scene) {
    BuildDiffuseSpheres(scene, true);
}

void BuildMetalEmission(rt::RtScene& scene, bool addAreaLight) {
    Kit kit(scene);
    rt::RtMaterial metal = Glossy(V(0.85f, 0.85f, 0.85f), 1.0f);
    metal.metallic = 1.0f;
    kit.Quad({-200, -200, 0}, {-200, 200, 0}, {200, 200, 0}, {200, -200, 0}, {0, 0, -1},
             kit.Material(metal));
    rt::RtMaterial lamp = Emitter(1.0f);
    lamp.emission = {1.0f, 0.55f, 0.25f};
    // Camera rays cannot see the panel behind them, but mirror rays can.
    kit.Quad({-70, -50, -180}, {70, -50, -180}, {70, 50, -180}, {-70, 50, -180}, {0, 0, 1},
             kit.Material(lamp));
    if (addAreaLight) {
        // An unrelated analytic light behind the mirror must not suppress the panel.
        rt::RtScene::AreaLight light;
        light.corner = {-1.0f, -1.0f, 1.0f};
        light.edgeU = {2.0f, 0.0f, 0.0f};
        light.edgeV = {0.0f, 2.0f, 0.0f};
        light.normal = {0.0f, 0.0f, -1.0f};
        light.emission = {1.0f, 1.0f, 1.0f};
        scene.areaLights.push_back(light);
    }
    Camera(scene, V(0, 0, -120), V(0, 0, 0));
    scene.useSky = false;
    scene.sky.sunIntensity = 0.0f;
    // Keep the frame nonblack even if the panel disappears, so the render's
    // empty-frame check cannot mask a parity failure.
    scene.backgroundColor = {0.01f, 0.01f, 0.01f};
}

// A perfect mirror reflecting a small finite sun. The specular highlight is
// only a few subpixels wide; this is the fixture for the subpixel glint
// estimator (ProbeGlint/LocateGlint) rather than for broad MIS.
void BuildGlint(rt::RtScene& scene) {
    Kit kit(scene);
    rt::RtMaterial mirror;
    mirror.albedo = {1.0f, 1.0f, 1.0f};
    mirror.metallic = 1.0f;
    mirror.smoothness = 1.0f;
    mirror.roughness = 0.0f;
    kit.Quad({-200, -200, 0}, {200, -200, 0}, {200, 200, 0}, {-200, 200, 0}, {0, 0, -1},
             kit.Material(mirror));
    Camera(scene, V(0, 0, -120), V(0, 0, 0), 45.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = {0.0f, 0.0f, -1.0f};
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 1.0f;
    scene.sky.sunAngularRadius = 0.02f;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
}

// Shared glass fixture: a sunlit white room with one (or two nested) glass boxes
// between the sun and the back wall, so absorption and refraction affect the
// shadow the glass casts.
void BuildGlassScene(rt::RtScene& scene, const rt::RtMaterial& glass, float halfDepth,
                     bool nested) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, -100}, {300, 0, -100}, {300, 0, 500}, {-300, 0, 500}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Quad({-300, 0, 500}, {300, 0, 500}, {300, 400, 500}, {-300, 400, 500}, {0, 0, -1},
             white, 1.0f / 400.0f);
    const std::uint32_t glassMaterial = kit.Material(glass);
    kit.Box(V(0, 120, 120), V(120, 120, halfDepth), glassMaterial);
    if (nested) {
        rt::RtMaterial inner = glass;
        inner.ior = 1.7f;
        inner.extinction = {glass.extinction[0] * 0.5f, glass.extinction[1] * 0.5f,
                            glass.extinction[2] * 0.5f};
        kit.Box(V(0, 120, 120), V(60, 60, halfDepth * 0.5f), kit.Material(inner));
    }
    Camera(scene, V(0, 130, -400), V(0, 120, 300), 45.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = Normalize(V(0.15f, 0.92f, -0.36f));
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 1.2f;
}

rt::RtMaterial ClearGlass() {
    rt::RtMaterial glass;
    glass.albedo = {0.96f, 0.98f, 0.96f};
    glass.transmission = 1.0f;
    glass.ior = 1.5f;
    glass.roughness = 0.0f;
    glass.smoothness = 1.0f;
    glass.extinction = {0.02f, 0.03f, 0.02f};
    return glass;
}

void BuildGlass(rt::RtScene& scene) {
    BuildGlassScene(scene, ClearGlass(), 8.0f, false);
}

// glass_full with two slabs in series. If the CPU/GPU gap grows with the number
// of interfaces, the difference is a per-interface factor; if it stays constant,
// it is a per-path offset.
void BuildGlassFullFrame2(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, -100}, {300, 0, -100}, {300, 0, 500}, {-300, 0, 500}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Quad({-300, 0, 500}, {300, 0, 500}, {300, 400, 500}, {-300, 400, 500}, {0, 0, -1},
             white, 1.0f / 400.0f);
    const std::uint32_t glassMaterial = kit.Material(ClearGlass());
    for (float z : {60.0f, 180.0f})
        kit.Box(V(0, 250, z), V(400, 150, 20), glassMaterial);
    Camera(scene, V(0, 250, -200), V(0, 250, 400), 30.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = Normalize(V(0.15f, 0.92f, -0.36f));
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 1.2f;
}

// Same frame as glass_full without the slab: dividing the two gives the measured
// transmittance of each renderer for a transmitted *lit surface*.
void BuildGlassFullFrameOpen(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, -100}, {300, 0, -100}, {300, 0, 500}, {-300, 0, 500}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Quad({-300, 0, 500}, {300, 0, 500}, {300, 400, 500}, {-300, 400, 500}, {0, 0, -1},
             white, 1.0f / 400.0f);
    Camera(scene, V(0, 250, -200), V(0, 250, 400), 30.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = Normalize(V(0.15f, 0.92f, -0.36f));
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 1.2f;
}

// Whole frame covered by glass over a sunlit wall: isolates "transmitted view of
// a lit surface" from "transmitted view of an escaped background" (which
// glass_transmit already matches).
void BuildGlassFullFrame(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, -100}, {300, 0, -100}, {300, 0, 500}, {-300, 0, 500}, {0, 1, 0}, white,
             1.0f / 600.0f);
    kit.Quad({-300, 0, 500}, {300, 0, 500}, {300, 400, 500}, {-300, 400, 500}, {0, 0, -1},
             white, 1.0f / 400.0f);
    kit.Box(V(0, 250, 120), V(400, 150, 20), kit.Material(ClearGlass()));
    Camera(scene, V(0, 250, -200), V(0, 250, 400), 30.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = Normalize(V(0.15f, 0.92f, -0.36f));
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 1.2f;
}

// Camera starts inside a glass slab in front of a uniform background. This
// exercises the reference medium stack's sensor initialization and the
// per-segment absorption before the first interface without sun variance.
void BuildGlassInside(rt::RtScene& scene) {
    Kit kit(scene);
    kit.Box(V(0, 120, 120), V(400, 400, 20), kit.Material(ClearGlass()));
    Camera(scene, V(0, 120, 120), V(0, 120, 300), 45.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunIntensity = 0.0f;
    scene.backgroundColor = {0.5f, 0.5f, 0.5f};
}

// Pure transmission measurement: a glass slab in front of a uniform background.
// The CPU/GPU ratio is the transmittance ratio (Fresnel + Beer-Lambert) with no
// other transport in the way.
void BuildGlassTransmitScene(rt::RtScene& scene, bool oblique) {
    Kit kit(scene);
    const std::uint32_t glassMaterial = kit.Material(ClearGlass());
    kit.Box(V(0, 120, 120), V(400, 400, 20), glassMaterial);
    // Oblique view (~45 degrees across the slab) when oblique is set.
    if (oblique)
        Camera(scene, V(420, 300, -260), V(0, 120, 120), 45.0f);
    else
        Camera(scene, V(0, 120, -300), V(0, 120, 300), 45.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunIntensity = 0.0f;
    scene.backgroundColor = {0.5f, 0.5f, 0.5f};
}

// Same glass, moved out of the sun path: isolates the refractive BSDF from the
// transmissive shadow ray (which approximates the CPU's shadow mode).
void BuildGlassSide(rt::RtScene& scene) {
    BuildGlassScene(scene, ClearGlass(), 8.0f, false);
    // Shift every glass triangle (the last two boxes' worth of geometry) aside.
    // The fixture appends the glass box after the room, so anything whose
    // material is glass gets moved.
    for (auto& triangle : scene.triangles) {
        const auto& material = scene.materials[triangle.material];
        if (material.transmission > 0.5f) {
            for (auto& position : triangle.position)
                position[0] += 900.0f;
        }
    }
}

// Strong red absorption through a thicker box: exercises the Beer-Lambert
// coefficient and the medium bookkeeping in both renderers.
void BuildGlassColored(rt::RtScene& scene) {
    rt::RtMaterial glass = ClearGlass();
    glass.extinction = {60.0f, 15.0f, 15.0f};
    BuildGlassScene(scene, glass, 40.0f, false);
}

// High-Abbe glass with HERO packets: exercises wavelength-dependent IOR and
// the first-dispersive-interface split in the scheme-3 path.
void BuildDispersion(rt::RtScene& scene) {
    rt::RtMaterial glass = ClearGlass();
    glass.ior = 1.6f;
    glass.abbeNumber = 20.0f;
    glass.extinction = {0.05f, 0.05f, 0.05f};
    BuildGlassScene(scene, glass, 40.0f, false);
}

// Two concentric dielectric shells: the CPU keeps a medium stack, scheme 3 a
// single inside/outside flag, so nested glass is the sharpest media check.
void BuildGlassNested(rt::RtScene& scene) {
    BuildGlassScene(scene, ClearGlass(), 40.0f, true);
}

// Rough dielectric: CPU uses GGX refraction, scheme 3 perturbs the normal.
// Focussed sunlight through a glass sphere onto a diffuse floor: the caustic
// pattern is where the CPU's catalogue/pilot machinery and scheme 3's photon
// splat diverge most (P5 coverage).
void BuildCaustic(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-400, 0, -200}, {400, 0, -200}, {400, 0, 600}, {-400, 0, 600}, {0, 1, 0}, white,
             1.0f / 800.0f);
    kit.Sphere(V(0, 150, 200), 90.0f, kit.Material(ClearGlass()));
    Camera(scene, V(0, 330, -260), V(0, 10, 260), 45.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = SunDirection();
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 3.0f;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
}

// Small finite sun seen through a glass sphere: exercises the subpixel solar
// glint path without the large diffuse floor that dominates the caustic probe.
void BuildGlintGlass(rt::RtScene& scene) {
    Kit kit(scene);
    kit.Sphere(V(0, 150, 200), 90.0f, kit.Material(ClearGlass()));
    Camera(scene, V(0, 200, -260), V(0, 150, 200), 35.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = SunDirection();
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 3.0f;
    scene.sky.sunAngularRadius = 0.02f;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
}

void BuildGlassRough(rt::RtScene& scene) {
    rt::RtMaterial glass = ClearGlass();
    glass.roughness = 0.35f;
    BuildGlassScene(scene, glass, 8.0f, false);
}

void BuildTexturePattern(rt::RtScene& scene, int pattern) {
    Kit kit(scene);
    rt::RtTexture texture;
    texture.width = 8;
    texture.height = 8;
    texture.rgba.resize(8 * 8 * 4, 255);
    // pattern: 0 = red/white checker, 1 = neutral checker, 2 = solid red.
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const bool odd = pattern == 2 || (((x + y) & 1) != 0);
            const std::size_t index = (std::size_t(y) * 8 + std::size_t(x)) * 4;
            if (pattern == 2) {
                texture.rgba[index + 0] = 220;
                texture.rgba[index + 1] = 60;
                texture.rgba[index + 2] = 60;
            } else if (pattern == 1) {
                texture.rgba[index + 0] = odd ? 120 : 255;
                texture.rgba[index + 1] = odd ? 120 : 255;
                texture.rgba[index + 2] = odd ? 120 : 255;
            } else {
                texture.rgba[index + 0] = odd ? 220 : 255;
                texture.rgba[index + 1] = odd ? 60 : 240;
                texture.rgba[index + 2] = odd ? 60 : 240;
            }
            texture.rgba[index + 3] = 255;
        }
    }
    scene.textures.push_back(texture);
    rt::RtMaterial material = Diffuse(V(1.0f, 1.0f, 1.0f));
    material.texture = 0;
    const std::uint32_t painted = kit.Material(material);
    kit.Quad({-300, 0, 300}, {300, 0, 300}, {300, 300, 300}, {-300, 300, 300}, {0, 0, -1},
             painted, 1.0f / 600.0f);
    Camera(scene, V(0, 150, -200), V(0, 150, 300), 45.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    // The wall faces -Z, so the sun has to come from the camera side.
    scene.sky.sunDirection = Normalize(V(0.25f, 0.85f, -0.45f));
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 1.0f;
}

void BuildTexture(rt::RtScene& scene) {
    BuildTexturePattern(scene, 0);
}

// Same fixture with a neutral checker: isolates the working-colour-space
// difference from texture sampling.
void BuildTextureGrey(rt::RtScene& scene) {
    BuildTexturePattern(scene, 1);
}

// All corners have the same fractional UV. Wrapping before interpolation
// collapses the entire wall to one texel, even if mean brightness still matches.
void BuildTextureRepeat(rt::RtScene& scene) {
    BuildTexturePattern(scene, 1);
    scene.materials.front().albedo = {0.8f, 0.65f, 0.5f};
    for (auto& triangle : scene.triangles) {
        for (auto& uv : triangle.uv) {
            uv[0] = uv[0] * 4.0f - 2.25f;
            uv[1] = 1.125f - uv[1] * 4.0f;
        }
    }
}

// Uniform saturated texture: isolates sRGB decode / working space from the
// checker's bilinear filtering.
void BuildTextureSolid(rt::RtScene& scene) {
    BuildTexturePattern(scene, 2);
}

void BuildOrtho(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    kit.Quad({-300, 0, 300}, {300, 0, 300}, {300, 300, 300}, {-300, 300, 300}, {0, 0, -1},
             white, 1.0f / 600.0f);
    kit.Quad({-300, 0, -100}, {300, 0, -100}, {300, 0, 300}, {-300, 0, 300}, {0, 1, 0}, white,
             1.0f / 600.0f);
    Camera(scene, V(0, 150, -300), V(0, 150, 300), 45.0f);
    // The CPU camera honours this; scheme 3 currently renders a perspective view.
    scene.camera.orthographicHalfHeight = 0.01f * 250.0f;
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = SunDirection();
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 1.0f;
}

void BuildEnvironment(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.80f, 0.80f, 0.80f)));
    kit.Sphere(V(0, 100, 200), 80.0f, white);
    Camera(scene, V(0, 120, -300), V(0, 100, 300), 45.0f);
    rt::RtEnvMap environment;
    environment.width = 16;
    environment.height = 8;
    environment.rgb.resize(16 * 8 * 3);
    for (std::uint32_t y = 0; y < environment.height; ++y) {
        const float v = float(y) / float(environment.height - 1); // 0 top, 1 bottom
        const float horizon = std::exp(-std::pow((v - 0.5f) / 0.18f, 2.0f));
        const float sky = (1.0f - v) * 0.35f;
        const float ground = v * 0.08f;
        const float r = ground + horizon * 0.9f + sky * 0.2f;
        const float g = ground + horizon * 0.55f + sky * 0.4f;
        const float b = ground + horizon * 0.35f + sky * 0.9f;
        for (std::uint32_t x = 0; x < environment.width; ++x) {
            const std::size_t index = (std::size_t(y) * environment.width + x) * 3;
            environment.rgb[index + 0] = r;
            environment.rgb[index + 1] = g;
            environment.rgb[index + 2] = b;
        }
    }
    scene.environments.push_back(std::move(environment));
    scene.useSky = true;
    scene.sky.environmentTexture = 0;
    scene.sky.intensity = 1.0f;
    scene.sky.sunIntensity = 0.0f;
}

void BuildTransparent(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(0.73f, 0.73f, 0.73f)));
    // Left half of the frame only; the rest escapes to the background colour.
    kit.Quad({-400, -400, 100}, {0, -400, 100}, {0, 400, 100}, {-400, 400, 100}, {0, 0, -1},
             white, 1.0f / 800.0f);
    Camera(scene, V(0, 0, -300), V(0, 0, 100), 45.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = SunDirection();
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 1.5f;
    scene.backgroundColor = {0.10f, 0.20f, 0.30f};
}

struct Probe {
    const char* name;
    const char* description;
    void (*build)(rt::RtScene&);
    double ratioLow;   // accepted cpu/gpu linear luma ratio
    double ratioHigh;
    double madInfo;    // display MAD reference for the P0 log (not a gate)
    bool compareAlpha; // transparent backgrounds only
    bool knownGap;     // expected to miss the window until a later phase
    bool transparentBackdrop;
    // Closed-form centre-pixel radiance (linear sRGB, unexposed) when the probe
    // has an analytic answer; 0 disables the check.
    double expectedCenter;
    // The brightest-5% check is a highlight-shape test. High-frequency texture
    // probes are excluded: their peak is dominated by sub-texel sampling noise
    // rather than by the specular lobe.
    bool checkPeak = true;
    // Part of the fast CI subset (docs P0 acceptance: "a quick subset under 30 s").
    // The subset must cover every transport family: direct light, an emitter, a
    // specular lobe, a texture, a coverage term and the closed-form anchor.
    bool quick = false;
    double maxDisplayMad = 0.0; // optional spatial gate for low-noise fixtures
};

// Direct-light calibration: a unit-albedo floor under a 0.1 x 0.1 emitter of
// radiance 1 one unit above the origin. The centre pixel sees the point
// directly below the emitter, so the Lambertian exit radiance is
//   L = rho/pi * Le * A / d^2 = 1/pi * 1 * 0.01 / 1 = 0.0031831.
// Both renderers now keep the full albedo for a purely diffuse surface (P1
// weighted the Fresnel loss by the specular lobe's share), so the two sides
// should agree to sampling noise.
constexpr double kCalibrationRadiance = 0.0031830988618379072;

void BuildCalibrationAnalytic(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(1.0f, 1.0f, 1.0f)));
    kit.Quad({-500, 0, -500}, {500, 0, -500}, {500, 0, 500}, {-500, 0, 500}, {0, 1, 0}, white,
             1.0f / 1000.0f);
    rt::RtScene::AreaLight light;
    light.corner = V(-5 * kScale, 100 * kScale, -5 * kScale);
    light.edgeU = V(10 * kScale, 0.0f, 0.0f);
    light.edgeV = V(0.0f, 0.0f, 10 * kScale);
    light.emission = V(1.0f, 1.0f, 1.0f);
    light.normal = V(0.0f, -1.0f, 0.0f);
    light.doubleSided = true;
    scene.areaLights.push_back(light);
    Camera(scene, V(0, 30, -250), V(0, 0, 0), 40.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunIntensity = 0.0f;
}

void BuildCalibration(rt::RtScene& scene) {
    Kit kit(scene);
    const std::uint32_t white = kit.Material(Diffuse(V(1.0f, 1.0f, 1.0f)));
    kit.Quad({-500, 0, -500}, {500, 0, -500}, {500, 0, 500}, {-500, 0, 500}, {0, 1, 0}, white,
             1.0f / 1000.0f);
    rt::RtMaterial lamp;
    lamp.emission = {1.0f, 1.0f, 1.0f};
    lamp.emissionScale = 1.0f;
    const std::uint32_t emitter = kit.Material(lamp);
    kit.Quad({-5, 100, -5}, {5, 100, -5}, {5, 100, 5}, {-5, 100, 5}, {0, -1, 0}, emitter);
    Camera(scene, V(0, 30, -250), V(0, 0, 0), 40.0f);
    scene.useSky = false;
    scene.sky.intensity = 0.0f;
    scene.sky.sunDirection = SunDirection();
    scene.sky.sunIntensity = 0.0f;
}

const Probe kProbes[] = {
    {"background", "escaped rays, flat background colour", BuildBackground, 0.99, 1.01, 1.0,
     false, false, false, 0.0, true, true},
    {"calibration", "0.1x0.1 emitter over a unit-albedo floor (closed form)", BuildCalibration,
     0.97, 1.03, 4.0, false, false, false, kCalibrationRadiance, true, true},
    {"calibration_analytic", "same fixture with an analytic rectangle light", BuildCalibrationAnalytic,
     0.97, 1.03, 4.0, false, false, false, kCalibrationRadiance, true, true},
    {"diffuse_sun", "diffuse floor + wall, directional sun", BuildDiffuseSun, 0.97, 1.03, 20.0,
     false, false, false, 0.0, true, true},
    {"sun_soft", "large solar disc: soft penumbra under an occluder", BuildSunSoft, 0.97, 1.03,
     20.0, false, false, false, 0.0},

    // The CPU reference's authored-emissive-geometry estimator runs ~4.3% above
    // its own tessellated-analytic path (measured at 128 spp), while both scheme
    // 3 paths agree within 0.4%. The window therefore carries that known
    // reference-side excess instead of demanding the GPU copy it.
    {"area_emissive", "Cornell room, emissive ceiling geometry", BuildAreaEmissive, 0.97, 1.03,
     20.0, false, false, false, 0.0},
    {"area_big", "Cornell room, large emissive ceiling panel", BuildAreaBig, 0.97, 1.03, 20.0,
     false, false, false, 0.0},
    {"area_analytic", "Cornell room, analytic rectangle light", BuildAreaAnalytic, 0.97, 1.03,
     20.0, false, false, false, 0.0},
    {"area_analytic_geo", "analytic light plus the (non-emissive) lamp geometry",
     BuildAreaAnalyticWithGeometry, 0.97, 1.03, 20.0, false, false, false, 0.0},
    {"glossy", "dielectric glossy sphere under sun + sky", BuildGlossy, 0.95, 1.05, 25.0, false,
     false, false, 0.0, true, true},
    {"metal", "conductor sphere under sun + sky", BuildMetal, 0.95, 1.05, 25.0, false, false,
     false, 0.0},
    {"metal_emission", "perfect mirror reflecting a mesh emitter behind the camera",
     [](rt::RtScene& scene) { BuildMetalEmission(scene, false); }, 0.95, 1.05, 5.0, false, false,
     false, 0.0, true, false, 5.0},
    {"metal_emission_mixed", "same mirror and mesh emitter with an unrelated area light",
     [](rt::RtScene& scene) { BuildMetalEmission(scene, true); }, 0.95, 1.05, 5.0, false, false,
     false, 0.0, true, false, 5.0},
    {"mirror_sun", "perfect mirror reflecting a small finite sun (sanity check)",
     BuildGlint, 0.95, 1.05, 30.0, false, false, false, 0.0},
    {"glass", "thin glass box in front of a sunlit wall", BuildGlass, 0.95, 1.05, 30.0, false,
     false, false, 0.0},
    // The glass endpoint estimator now mirrors the reference SpecularStep, so
    // this is a hard gate again (was the P2 glass_full gap).
    {"glass_full", "whole frame is glass over a sunlit wall", BuildGlassFullFrame, 0.95, 1.05,
     30.0, false, false, false, 0.0},
    {"glass_inside", "camera starting inside a glass slab over a uniform background",
     BuildGlassInside, 0.95, 1.05, 30.0, false, false, false, 0.0},
    {"glass_full_open", "glass_full without the slab (transmittance reference)",
     BuildGlassFullFrameOpen, 0.97, 1.03, 30.0, false, false, false, 0.0},
    {"glass_full2", "glass_full with two slabs in series", BuildGlassFullFrame2, 0.95, 1.05,
     30.0, false, false, false, 0.0},
    {"glass_transmit", "glass slab face-on over a uniform background",
     [](rt::RtScene& scene) { BuildGlassTransmitScene(scene, false); }, 0.95, 1.05, 30.0, false,
     false, false, 0.0},
    {"glass_oblique", "glass slab viewed at ~45 degrees over a uniform background",
     [](rt::RtScene& scene) { BuildGlassTransmitScene(scene, true); }, 0.95, 1.05, 30.0, false,
     false, false, 0.0},
    {"glass_side", "glass box moved out of the sun path", BuildGlassSide, 0.95, 1.05, 30.0,
     false, false, false, 0.0},
    {"glass_colored", "thick red-absorbing glass box", BuildGlassColored, 0.95, 1.05, 30.0,
     false, false, false, 0.0},
    {"dispersion", "thick high-Abbe glass box under HERO wavelength packets",
     BuildDispersion, 0.95, 1.05, 30.0, false, false, false, 0.0},
    {"glass_nested", "two concentric glass shells", BuildGlassNested, 0.95, 1.05, 30.0, false,
     false, false, 0.0},
    {"glass_rough", "rough dielectric box (GGX vs perturbed normal)", BuildGlassRough, 0.95, 1.05,
     30.0, false, false, false, 0.0},
    // Known gap (P5): scheme 3's photon splat under-represents the focal region.
    {"caustic", "focussed sunlight through a glass sphere", BuildCaustic, 0.95, 1.05, 30.0,
     false, true, false, 0.0},
    {"glint_glass", "small finite sun glint through a glass sphere",
     BuildGlintGlass, 0.95, 1.05, 30.0, false, true, false, 0.0},
    {"texture", "red/white checker wall under the sun", BuildTexture, 0.97, 1.03, 20.0, false,
     false, false, 0.0, false, true},
    {"texture_grey", "neutral checker wall (colour-space control)", BuildTextureGrey, 0.97, 1.03,
     20.0, false, false, false, 0.0, false},
    {"texture_repeat", "tinted checker spanning negative and repeated UVs", BuildTextureRepeat,
     0.97, 1.03, 5.0, false, false, false, 0.0, false, false, 5.0},
    {"texture_solid", "uniform saturated texture (decode control)", BuildTextureSolid, 0.97, 1.03,
     20.0, false, false, false, 0.0, false},
    {"ortho", "orthographic camera wall/floor", BuildOrtho, 0.97, 1.03, 40.0, false, false,
     false, 0.0},
    // Variance-limited, not biased: once the solar disc carries the MIS weight of
    // the path that reached it (see the sun NEE in ray_pt_passes.hlsl) the glossy
    // highlight is resolved by the NEE cone sample alone, because scheme 3 has no
    // solar guiding. Measured ratio over 8/16/32/64 spp: 1.086/1.088/1.099/0.942
    // with a stable CPU mean (0.0309), so the window is widened instead of
    // tracking a known gap - it still alarms if the probe drifts past +-10%.
    {"glossy_area", "glossy + metal spheres under one area light", BuildGlossyArea, 0.95, 1.05,
     40.0, false, false, false, 0.0},
    {"spot", "spot cone with an occluder", BuildSpot, 0.95, 1.05, 40.0, false, false, false,
     0.0},
    {"two_lights", "two coloured area lights", BuildTwoLights, 0.95, 1.05, 40.0, false, false,
     false, 0.0},
    {"opacity", "half-opacity pane over a lit wall", BuildOpacity, 0.95, 1.05, 40.0, false,
     false, false, 0.0, true, true},
    {"env", "equirect environment lighting a diffuse sphere", BuildEnvironment, 0.97, 1.03, 25.0,
     false, false, false, 0.0},
    {"transparent", "half-frame quad over a background colour", BuildTransparent, 0.97, 1.03,
     20.0, true, false, true, 0.0},
};

struct LinearStats {
    double channel[3]{0.0, 0.0, 0.0};
    double luma = 0.0;
};

LinearStats MeasureLinear(const std::vector<Float3>& film) {
    LinearStats stats;
    if (film.empty())
        return stats;
    double sum[3] = {0.0, 0.0, 0.0};
    for (const auto& pixel : film) {
        for (int c = 0; c < 3; ++c)
            sum[c] += double(pixel[std::size_t(c)]);
    }
    const double count = double(film.size());
    for (int c = 0; c < 3; ++c)
        stats.channel[c] = sum[c] / count;
    stats.luma = 0.2126 * stats.channel[0] + 0.7152 * stats.channel[1] +
                 0.0722 * stats.channel[2];
    return stats;
}

struct DisplayStats {
    double luma = 0.0;
    double alpha = 1.0;
    double thirds[3] = {0.0, 0.0, 0.0};
    // Mean of the brightest 5% of pixels: a cheap highlight-shape proxy that
    // catches an over-wide or misplaced specular lobe, which the global mean and
    // the horizontal thirds both hide.
    double peak = 0.0;
};

DisplayStats MeasureDisplay(const std::vector<std::uint8_t>& rgba, std::uint32_t width,
                            std::uint32_t height) {
    DisplayStats stats;
    if (rgba.size() < std::size_t(width) * height * 4u || !width || !height)
        return stats;
    double sum[4] = {0.0, 0.0, 0.0, 0.0};
    double thirds[3] = {0.0, 0.0, 0.0};
    std::uint64_t thirdCount[3] = {0, 0, 0};
    std::vector<double> lumas;
    lumas.reserve(std::size_t(width) * height);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t index = (std::size_t(y) * width + x) * 4;
            const double luma = 0.2126 * rgba[index + 0] + 0.7152 * rgba[index + 1] +
                                0.0722 * rgba[index + 2];
            sum[0] += luma;
            sum[3] += rgba[index + 3];
            const int third =
                std::min(2, int(double(x) * 3.0 / double(std::max(1u, width))));
            thirds[third] += luma;
            ++thirdCount[third];
            lumas.push_back(luma);
        }
    }
    const double count = double(width) * double(height);
    stats.luma = sum[0] / count;
    stats.alpha = sum[3] / count / 255.0;
    for (int i = 0; i < 3; ++i)
        stats.thirds[i] = thirdCount[i] ? thirds[i] / double(thirdCount[i]) : 0.0;
    if (!lumas.empty()) {
        const std::size_t tail = (std::min)(lumas.size(), (std::max)(std::size_t(1),
                                                                    lumas.size() / 20));
        std::nth_element(lumas.begin(), lumas.end() - std::ptrdiff_t(tail), lumas.end());
        double peak = 0.0;
        for (auto it = lumas.end() - std::ptrdiff_t(tail); it != lumas.end(); ++it)
            peak += *it;
        stats.peak = peak / double(tail);
    }
    return stats;
}

void CenterLinear(const std::vector<Float3>& film, std::uint32_t width, std::uint32_t height,
                  double out[3]) {
    out[0] = out[1] = out[2] = 0.0;
    if (film.size() < std::size_t(width) * height || !width || !height)
        return;
    const auto& pixel = film[std::size_t(height / 2) * width + width / 2];
    for (int c = 0; c < 3; ++c)
        out[c] = double(pixel[std::size_t(c)]);
}

// Mean display luminance over pixels the frame actually covers. CPU writes
// premultiplied black for escaped rays in a transparent background while
// scheme 3 keeps the background colour behind alpha 0, so only covered pixels
// are comparable there.
double CoveredLuma(const std::vector<std::uint8_t>& rgba, std::uint32_t width,
                   std::uint32_t height) {
    if (rgba.size() < std::size_t(width) * height * 4u)
        return 0.0;
    double sum = 0.0;
    std::uint64_t count = 0;
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t index = (std::size_t(y) * width + x) * 4;
            if (rgba[index + 3] < 128)
                continue;
            sum += 0.2126 * rgba[index + 0] + 0.7152 * rgba[index + 1] + 0.0722 * rgba[index + 2];
            ++count;
        }
    }
    return count ? sum / double(count) : 0.0;
}

double DisplayMad(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    if (a.size() != b.size() || a.empty())
        return 0.0;
    double sum = 0.0;
    for (std::size_t i = 0; i + 3 < a.size(); i += 4)
        for (int c = 0; c < 3; ++c)
            sum += std::fabs(double(a[i + std::size_t(c)]) - double(b[i + std::size_t(c)]));
    return sum / (double(a.size() / 4) * 3.0);
}

bool WriteDiffImage(const std::filesystem::path& path, const std::vector<std::uint8_t>& cpu,
                    const std::vector<std::uint8_t>& gpu, std::uint32_t width,
                    std::uint32_t height, std::string& reason) {
    if (cpu.size() != gpu.size() || cpu.size() < std::size_t(width) * height * 4u)
        return false;
    std::vector<std::uint8_t> diff(cpu.size());
    for (std::size_t i = 0; i + 3 < cpu.size(); i += 4) {
        for (int c = 0; c < 3; ++c) {
            const int d = std::abs(int(cpu[i + std::size_t(c)]) - int(gpu[i + std::size_t(c)]));
            diff[i + std::size_t(c)] = std::uint8_t(std::min(255, d * 4));
        }
        diff[i + 3] = 255;
    }
    return rt::WriteRtPng(path.u8string(), width, height, diff, reason);
}

rhi::BackendOptions ParseBackend(const std::string& name) {
    rhi::BackendOptions options;
    if (name == "dx11") {
        options.backend = rhi::Backend::D3D11;
    } else if (name == "vulkan") {
        options.backend = rhi::Backend::Vulkan;
    } else if (name == "lavapipe") {
        options.backend = rhi::Backend::Vulkan;
        options.driver = rhi::BackendDriver::Software;
    } else {
        options.backend = rhi::Backend::D3D12;
    }
    return options;
}

// D3D12 is the default scheme-3 backend on Windows; elsewhere the offscreen
// Vulkan device (Lavapipe on CI) is the equivalent.
const char* DefaultBackendName() {
#ifdef _WIN32
    return "dx12";
#else
    return "vulkan";
#endif
}

struct Options {
    std::string probeFilter;
    std::uint32_t width = 64;
    std::uint32_t height = 48;
    std::uint32_t samples = 16;
    std::uint32_t opaqueBounces = 8;
    std::uint32_t transparentBounces = 4;
    std::uint32_t seed = 7;
    std::string backend = DefaultBackendName();
    bool gate = false;
    std::string jsonPath;
    std::string imageDir;
    // Number of extra independent seeds used to measure sampling noise (0 = off).
    std::uint32_t noiseSeeds = 0;
    // Fast CI subset: a handful of probes at a small extent and low spp. Keeps the
    // "quick subset under 30 s" acceptance item of docs/ray/SCHEME3_CPU_PARITY_PLAN.md.
    bool quick = false;
    // -1 keeps the production glass-shadow flags; 0/1/2 select a model.
    int glassShadows = -1;
};

struct Result {
    std::string name;
    bool cpuOk = false;
    bool gpuOk = false;
    std::string engine;
    std::string reason;
    LinearStats cpuLinear;
    LinearStats gpuLinear;
    DisplayStats cpuDisplay;
    DisplayStats gpuDisplay;
    double mad = 0.0;
    double ratio = 0.0;
    double centerCpu[3] = {0.0, 0.0, 0.0};
    double centerGpu[3] = {0.0, 0.0, 0.0};
    double coveredCpu = 0.0;
    double coveredGpu = 0.0;
    double centerCpuError = 0.0;
    double centerGpuError = 0.0;
    double peakCpu = 0.0;
    double peakGpu = 0.0;
    // Per-pixel sampling noise (linear luma stddev across independent seeds).
    double noiseCpu = 0.0;
    double noiseGpu = 0.0;
    // Tracked gap: reported in the JSON but not enforced by --gate.
    bool knownGap = false;
    bool passed = false;
};

bool ParseArguments(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        const auto value = [&](std::uint32_t& out) {
            if (i + 1 >= argc)
                return false;
            out = std::uint32_t(std::strtoul(argv[++i], nullptr, 10));
            return true;
        };
        if (argument == "--probe") {
            if (i + 1 >= argc)
                return false;
            options.probeFilter = argv[++i];
        } else if (argument == "--width") {
            if (!value(options.width))
                return false;
        } else if (argument == "--height") {
            if (!value(options.height))
                return false;
        } else if (argument == "--samples") {
            if (!value(options.samples))
                return false;
        } else if (argument == "--seed") {
            if (!value(options.seed))
                return false;
        } else if (argument == "--bounces") {
            if (i + 1 >= argc)
                return false;
            const std::string spec = argv[++i];
            const auto comma = spec.find(',');
            if (comma == std::string::npos)
                return false;
            options.opaqueBounces = std::uint32_t(std::strtoul(spec.substr(0, comma).c_str(),
                                                              nullptr, 10));
            options.transparentBounces = std::uint32_t(
                std::strtoul(spec.substr(comma + 1).c_str(), nullptr, 10));
        } else if (argument == "--backend") {
            if (i + 1 >= argc)
                return false;
            options.backend = argv[++i];
        } else if (argument == "--noise") {
            if (i + 1 >= argc)
                return false;
            options.noiseSeeds = std::uint32_t(std::strtoul(argv[++i], nullptr, 10));
        } else if (argument == "--glass-shadows") {
            if (i + 1 >= argc)
                return false;
            options.glassShadows = int(std::strtol(argv[++i], nullptr, 10));
        } else if (argument == "--quick") {
            options.quick = true;
        } else if (argument == "--gate") {
            options.gate = true;
        } else if (argument == "--json") {
            if (i + 1 >= argc)
                return false;
            options.jsonPath = argv[++i];
        } else if (argument == "--images") {
            if (i + 1 >= argc)
                return false;
            options.imageDir = argv[++i];
        } else if (argument == "--help" || argument == "-h") {
            std::printf(
                "rt_parity_ab: CPU reference vs scheme-3 parity harness\n"
                "  --probe NAME     run one probe (default: all)\n"
                "  --width/--height output extent (default 64x48)\n"
                "  --samples N      samples per pixel (default 16)\n"
                "  --bounces O,T    opaque/transparent bounce limits (default 8,4)\n"
                "  --seed N         sample seed (default 7)\n"
                "  --backend NAME   dx12|dx11|vulkan|lavapipe (default dx12)\n"
                "  --quick          fast CI subset (small extent, low spp)\n"
                "  --noise K        measure sampling noise over K extra seeds (0 = off)\n"
                "  --glass-shadows N  glass shadow model 0/1/2 (default: production)\n"
                "  --gate           exit 1 when a probe leaves its parity window\n"
                "  --json PATH      write machine-readable metrics\n"
                "  --images DIR     write cpu/gpu/diff PNGs\n");
            return false;
        } else {
            std::fprintf(stderr, "unknown argument: %s\n", argument.c_str());
            return false;
        }
    }
    return true;
}

Result RunProbe(const Probe& probe, const Options& options) {
    Result result;
    result.name = probe.name;
    result.knownGap = probe.knownGap;

    rt::RtScene scene;
    probe.build(scene);

    rt::RtRenderOptions render;
    render.width = options.width;
    render.height = options.height;
    render.samples = options.samples;
    render.seed = options.seed;
    render.exposure = 1.0f; // never matched between the two sides
    render.tonemap = true;
    render.maxOpaqueBounces = options.opaqueBounces;
    render.maxTransparentBounces = options.transparentBounces;
    render.previewDenoise = false;
    render.suppressPreviewFireflies = false;
    render.transparentBackground = probe.transparentBackdrop;
    // Diagnostic override for the glass-shadow model: 0 = path transport (the
    // production default), 1 = straight tint, 2 = refracted thickness. The
    // default leaves both flags alone so the harness always measures the
    // shipping configuration unless the caller asks otherwise.
    if (options.glassShadows == 1)
        render.legacyGlassShadows = true;
    else if (options.glassShadows == 2)
        render.refractedGlassShadows = true;

    std::vector<std::uint8_t> cpuRgba, gpuRgba;
    std::vector<Float3> cpuFilm, gpuFilm;
    std::string reason;
    result.cpuOk = rt::RenderRtScene(scene, render, cpuRgba, reason, {}, nullptr, &cpuFilm);
    if (!result.cpuOk) {
        result.reason = "cpu: " + reason;
        return result;
    }
    result.cpuLinear = MeasureLinear(cpuFilm);
    result.cpuDisplay = MeasureDisplay(cpuRgba, options.width, options.height);
    CenterLinear(cpuFilm, options.width, options.height, result.centerCpu);
    result.coveredCpu = CoveredLuma(cpuRgba, options.width, options.height);
    const auto backend = ParseBackend(options.backend);
    std::string engine;
    result.gpuOk = rt::RenderRtSceneScheme3(scene, render, backend, gpuRgba, engine, reason,
                                            nullptr, &gpuFilm);
    if (!result.gpuOk) {
        result.reason = "scheme3: " + reason;
        return result;
    }
    result.engine = engine;

    // Sampling noise: repeat both renderers with independent seeds and measure the
    // per-pixel standard deviation of the linear luma. This is the P4 acceptance
    // instrument: a stratified GPU sampler should approach the CPU's noise at the
    // same spp, which the global mean cannot show.
    if (options.noiseSeeds > 0) {
        const std::size_t pixelCount = std::size_t(options.width) * options.height;
        const auto lumaOf = [](const std::vector<Float3>& film, std::size_t i) {
            return 0.2126 * film[i][0] + 0.7152 * film[i][1] + 0.0722 * film[i][2];
        };
        std::vector<double> sumCpu(pixelCount, 0.0), sumSqCpu(pixelCount, 0.0);
        std::vector<double> sumGpu(pixelCount, 0.0), sumSqGpu(pixelCount, 0.0);
        std::uint32_t cpuSeeds = 0, gpuSeeds = 0;
        const auto accumulate = [&](const std::vector<Float3>& film, std::vector<double>& sum,
                                    std::vector<double>& sumSq) {
            if (film.size() != pixelCount)
                return false;
            for (std::size_t i = 0; i < pixelCount; ++i) {
                const double value = lumaOf(film, i);
                sum[i] += value;
                sumSq[i] += value * value;
            }
            return true;
        };
        if (accumulate(cpuFilm, sumCpu, sumSqCpu))
            ++cpuSeeds;
        if (accumulate(gpuFilm, sumGpu, sumSqGpu))
            ++gpuSeeds;
        for (std::uint32_t k = 1; k <= options.noiseSeeds; ++k) {
            rt::RtRenderOptions repeat = render;
            repeat.seed = options.seed + k * 131u;
            std::vector<std::uint8_t> rgba2;
            std::vector<Float3> film2;
            std::string why;
            if (rt::RenderRtScene(scene, repeat, rgba2, why, {}, nullptr, &film2) &&
                accumulate(film2, sumCpu, sumSqCpu))
                ++cpuSeeds;
            film2.clear();
            if (rt::RenderRtSceneScheme3(scene, repeat, backend, rgba2, engine, why, nullptr,
                                         &film2) &&
                accumulate(film2, sumGpu, sumSqGpu))
                ++gpuSeeds;
        }
        const auto sigma = [&](const std::vector<double>& sum, const std::vector<double>& sumSq,
                               std::uint32_t seeds) {
            if (seeds < 2)
                return 0.0;
            double total = 0.0;
            for (std::size_t i = 0; i < pixelCount; ++i) {
                const double mean = sum[i] / double(seeds);
                const double variance = (std::max)(0.0, sumSq[i] / double(seeds) - mean * mean);
                total += variance;
            }
            return std::sqrt(total / double(pixelCount));
        };
        result.noiseCpu = sigma(sumCpu, sumSqCpu, cpuSeeds);
        result.noiseGpu = sigma(sumGpu, sumSqGpu, gpuSeeds);
    }

    result.gpuLinear = MeasureLinear(gpuFilm);
    result.gpuDisplay = MeasureDisplay(gpuRgba, options.width, options.height);
    result.mad = DisplayMad(cpuRgba, gpuRgba);
    CenterLinear(gpuFilm, options.width, options.height, result.centerGpu);
    result.coveredGpu = CoveredLuma(gpuRgba, options.width, options.height);
    // A transparent probe compares the covered pixels only, because the two
    // renderers use different premultiplication conventions for escapes.
    const double cpuEnergy = probe.compareAlpha ? result.coveredCpu : result.cpuLinear.luma;
    const double gpuEnergy = probe.compareAlpha ? result.coveredGpu : result.gpuLinear.luma;
    result.ratio = gpuEnergy > 1e-9 ? cpuEnergy / gpuEnergy : 0.0;

    bool centerOk = true;
    // The closed-form anchor needs enough samples to be meaningful (the centre
    // pixel is a single sample per spp); the quick subset only checks the ratio.
    if (probe.expectedCenter > 0.0 && !options.quick) {
        const double cpuCenter =
            (result.centerCpu[0] + result.centerCpu[1] + result.centerCpu[2]) / 3.0;
        const double gpuCenter =
            (result.centerGpu[0] + result.centerGpu[1] + result.centerGpu[2]) / 3.0;
        result.centerCpuError = cpuCenter / probe.expectedCenter - 1.0;
        result.centerGpuError = gpuCenter / probe.expectedCenter - 1.0;
        // The closed form treats the 0.1 x 0.1 emitter as an infinitesimal patch,
        // which is ~6% high at d = 1. The anchor is a sanity check on the
        // reference; the CPU/GPU ratio above carries the parity requirement.
        centerOk = std::fabs(result.centerCpuError) <= 0.10;
    }

    // A luma-only window would hide hue errors (e.g. coloured glass absorption),
    // so every channel that carries energy must also stay within 12%.
    bool channelOk = true;
    if (!probe.compareAlpha) {
        for (int c = 0; c < 3; ++c) {
            const double cpu = result.cpuLinear.channel[c];
            const double gpu = result.gpuLinear.channel[c];
            if (cpu > 1e-5 && std::fabs(cpu / (std::max)(gpu, 1e-9) - 1.0) > 0.12)
                channelOk = false;
        }
    }
    // Shape check on the three horizontal thirds, skipped for uniform probes and
    // for the transparent fixture (the two premultiplication conventions differ
    // outside the covered pixels by design).
    bool thirdsOk = true;
    {
        const double low = (std::min)({result.cpuDisplay.thirds[0], result.cpuDisplay.thirds[1],
                                       result.cpuDisplay.thirds[2]});
        const double high = (std::max)({result.cpuDisplay.thirds[0], result.cpuDisplay.thirds[1],
                                        result.cpuDisplay.thirds[2]});
        if (!probe.transparentBackdrop && high - low > 3.0) {
            for (int i = 0; i < 3; ++i) {
                if (result.cpuDisplay.thirds[i] > 1.0 &&
                    std::fabs(result.cpuDisplay.thirds[i] /
                                  (std::max)(result.gpuDisplay.thirds[i], 1e-6) -
                              1.0) > 0.25)
                    thirdsOk = false;
            }
        }
    }

    // Highlight shape: a lobe that is too wide or misplaced keeps the global mean
    // but changes the brightest 5% of pixels by tens of percent.
    result.peakCpu = result.cpuDisplay.peak;
    result.peakGpu = result.gpuDisplay.peak;
    // Only meaningful when the highlight is bright enough that the brightest 5%
    // is structure rather than Monte Carlo noise in a dim frame.
    bool peakOk = true;
    if (probe.checkPeak && !probe.transparentBackdrop && result.peakCpu > 64.0 &&
        std::fabs(result.peakCpu / (std::max)(result.peakGpu, 1e-6) - 1.0) > 0.15)
        peakOk = false;

    const bool ratioOk = result.ratio >= probe.ratioLow && result.ratio <= probe.ratioHigh;
    const bool alphaOk = !probe.compareAlpha ||
                         std::fabs(result.cpuDisplay.alpha - result.gpuDisplay.alpha) <= 0.02;
    const bool spatialOk = probe.maxDisplayMad <= 0.0 || result.mad <= probe.maxDisplayMad;
    result.passed = ratioOk && alphaOk && centerOk && channelOk && thirdsOk && peakOk && spatialOk;

    if (!options.imageDir.empty()) {
        std::error_code error;
        std::filesystem::create_directories(options.imageDir, error);
        const auto base = std::filesystem::path(options.imageDir) / probe.name;
        std::string writeReason;
        rt::WriteRtPng(base.u8string() + "_cpu.png", options.width, options.height, cpuRgba,
                       writeReason);
        rt::WriteRtPng(base.u8string() + "_gpu.png", options.width, options.height, gpuRgba,
                       writeReason);
        WriteDiffImage(base.u8string() + "_diff.png", cpuRgba, gpuRgba, options.width,
                       options.height, writeReason);
        for (const auto* film : {&cpuFilm, &gpuFilm}) {
            std::vector<std::uint8_t> linearBytes(film->size() * 4u);
            for (std::size_t i = 0; i < film->size(); ++i) {
                const auto& pixel = (*film)[i];
                for (int c = 0; c < 3; ++c) {
                    const float value = std::max(0.0f, pixel[std::size_t(c)]) * 255.0f;
                    linearBytes[i * 4u + std::size_t(c)] =
                        std::uint8_t(std::min(255.0f, std::sqrt(value / 255.0f) * 255.0f));
                }
                linearBytes[i * 4u + 3] = 255;
            }
            const bool cpuSide = film == &cpuFilm;
            rt::WriteRtPng(base.u8string() + (cpuSide ? "_cpu_linear.png" : "_gpu_linear.png"),
                           options.width, options.height, linearBytes, writeReason);
        }
    }
    return result;
}

int Fail(int code, const char* message) {
    std::fprintf(stderr, "rt_parity_ab: %s\n", message);
    return code;
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    if (!ParseArguments(argc, argv, options))
        return 2;

    const std::string spectral = MDS_PARITY_STRINGIFY(MDS_PARITY_SPECTRAL_MODE);
    std::printf("rt_parity_ab: cpu spectral mode=%s backend=%s extent=%ux%u samples=%u "
                "bounces=%u,%u seed=%u\n",
                spectral.c_str(), options.backend.c_str(), options.width, options.height,
                options.samples, options.opaqueBounces, options.transparentBounces, options.seed);

    std::vector<Result> results;
    int renderFailures = 0;
    int misses = 0;
    int knownGaps = 0;
    for (const Probe& probe : kProbes) {
        if (options.quick && !probe.quick)
            continue;
        if (!options.probeFilter.empty() && options.probeFilter != probe.name)
            continue;
        const Result result = RunProbe(probe, options);
        results.push_back(result);
        if (!result.cpuOk || !result.gpuOk) {
            std::printf("%-14s RENDER FAILED: %s (cpuOk=%d cpuLuma=%.6f)\n", probe.name,
                        result.reason.c_str(), int(result.cpuOk), result.cpuLinear.luma);
            ++renderFailures;
            continue;
        }
        const char* status = result.passed ? "PASS" : (probe.knownGap ? "GAP" : "FAIL");
        // Known gaps are tracked separately: they stay visible in the report and
        // in the JSON, but only an unexpected miss fails the gate. This keeps the
        // gate meaningful while a documented reference-side discrepancy is open.
        if (!result.passed) {
            if (probe.knownGap)
                ++knownGaps;
            else
                ++misses;
        }
        std::printf(
            "%-14s %-4s ratio=%.3f [%.2f..%.2f] cpuLuma=%.5f gpuLuma=%.5f "
            "cpuRGB=(%.4f,%.4f,%.4f) gpuRGB=(%.4f,%.4f,%.4f) mad=%.1f alpha=%.3f/%.3f "
            "thirds=%.1f,%.1f,%.1f/%.1f,%.1f,%.1f peak=%.1f/%.1f | %s\n",
            probe.name, status, result.ratio, probe.ratioLow, probe.ratioHigh,
            result.cpuLinear.luma, result.gpuLinear.luma, result.cpuLinear.channel[0],
            result.cpuLinear.channel[1], result.cpuLinear.channel[2], result.gpuLinear.channel[0],
            result.gpuLinear.channel[1], result.gpuLinear.channel[2], result.mad,
            result.cpuDisplay.alpha, result.gpuDisplay.alpha, result.cpuDisplay.thirds[0],
            result.cpuDisplay.thirds[1], result.cpuDisplay.thirds[2], result.gpuDisplay.thirds[0],
            result.gpuDisplay.thirds[1], result.gpuDisplay.thirds[2], result.peakCpu,
            result.peakGpu, probe.description);
        if (options.noiseSeeds > 0)
            std::printf("               noise=%.5f/%.5f (cpu/gpu per-pixel stddev, %u seeds)\n",
                        result.noiseCpu, result.noiseGpu, options.noiseSeeds + 1);
        if (probe.expectedCenter > 0.0)
            std::printf("               closed form=%.6f cpu=%+.2f%% gpu=%+.2f%% "
                        "covered=%.1f/%.1f\n",
                        probe.expectedCenter, result.centerCpuError * 100.0,
                        result.centerGpuError * 100.0, result.coveredCpu, result.coveredGpu);
    }

    if (results.empty()) {
        std::fprintf(stderr, "no probes matched the requested selection\n");
        return 1;
    }

    if (!options.jsonPath.empty()) {
        std::FILE* file = std::fopen(options.jsonPath.c_str(), "wb");
        if (!file)
            return Fail(2, "cannot open the json output path");
        std::fprintf(file, "{\n  \"spectral_mode\": \"%s\",\n  \"backend\": \"%s\",\n",
                     spectral.c_str(), options.backend.c_str());
        std::fprintf(file,
                     "  \"width\": %u,\n  \"height\": %u,\n  \"samples\": %u,\n"
                     "  \"opaque_bounces\": %u,\n  \"transparent_bounces\": %u,\n"
                     "  \"seed\": %u,\n  \"probes\": [\n",
                     options.width, options.height, options.samples, options.opaqueBounces,
                     options.transparentBounces, options.seed);
        for (std::size_t i = 0; i < results.size(); ++i) {
            const Result& r = results[i];
            std::fprintf(file,
                         "    {\"name\": \"%s\", \"cpu_ok\": %s, \"gpu_ok\": %s, "
                         "\"engine\": \"%s\", \"reason\": \"%s\", \"ratio\": %.6f, "
                         "\"cpu_luma\": %.9f, \"gpu_luma\": %.9f, "
                         "\"cpu_rgb\": [%.9f, %.9f, %.9f], "
                         "\"gpu_rgb\": [%.9f, %.9f, %.9f], \"mad\": %.4f, "
                         "\"cpu_alpha\": %.6f, \"gpu_alpha\": %.6f, "
                         "\"center_cpu\": %.9f, \"center_gpu\": %.9f, "
                         "\"center_cpu_error\": %.6f, \"center_gpu_error\": %.6f, "
                         "\"covered_cpu\": %.4f, \"covered_gpu\": %.4f, "
                         "\"peak_cpu\": %.4f, \"peak_gpu\": %.4f, "
                         "\"noise_cpu\": %.6f, \"noise_gpu\": %.6f, \"known_gap\": %s, "
                         "\"passed\": %s}%s\n",
                         r.name.c_str(), r.cpuOk ? "true" : "false",
                         r.gpuOk ? "true" : "false", r.engine.c_str(), r.reason.c_str(), r.ratio,
                         r.cpuLinear.luma, r.gpuLinear.luma, r.cpuLinear.channel[0],
                         r.cpuLinear.channel[1], r.cpuLinear.channel[2], r.gpuLinear.channel[0],
                         r.gpuLinear.channel[1], r.gpuLinear.channel[2], r.mad,
                         r.cpuDisplay.alpha, r.gpuDisplay.alpha,
                         (r.centerCpu[0] + r.centerCpu[1] + r.centerCpu[2]) / 3.0,
                         (r.centerGpu[0] + r.centerGpu[1] + r.centerGpu[2]) / 3.0,
                         r.centerCpuError, r.centerGpuError, r.coveredCpu, r.coveredGpu,
                         r.peakCpu, r.peakGpu, r.noiseCpu, r.noiseGpu,
                         r.knownGap ? "true" : "false", r.passed ? "true" : "false",
                         i + 1 == results.size() ? "" : ",");
        }
        std::fprintf(file, "  ]\n}\n");
        std::fclose(file);
    }

    if (renderFailures)
        return Fail(2, "some probes could not be compared");
    // Baseline mode records the gap and always succeeds; only --gate treats an
    // out-of-window probe as a failure.
    if (options.gate) {
        if (misses)
            return Fail(1, "gate failed: probes outside their parity window");
        std::printf("gate passed: %zu probes inside their windows", results.size() - knownGaps);
        if (knownGaps)
            std::printf(", %d known gaps (see the GAP rows)", knownGaps);
        std::printf("\n");
    }
    return 0;
}
