#include "mikudancestudio/rt_scene.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <mutex>
#include <thread>

#include "area_light_geometry.inl"
#include "reference_bvh.inl"
#include "caustic_catalogue.inl"

namespace mikudancestudio::rt {
namespace {

#include "../shaders/reference_spectrum.hlsli"
#include "../shaders/reference_sampler.hlsli"

using namespace detail;

inline float SrgbByteToLinear(std::uint8_t v) {
    const float c = static_cast<float>(v) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline std::uint8_t LinearToSrgbByte(float v) {
    const float c = Saturate(v);
    const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::uint8_t>(Saturate(s) * 255.0f + 0.5f);
}

// Reference RGB working space. See acescg.hlsli for the primaries and the
// Bradford-adapted white point.
inline Float3 WorkingFromSrgb(const Float3& c) {
    return SrgbLinearToAcescg(c);
}

inline Float3 SrgbFromWorking(const Float3& c) {
    return AcescgToSrgbLinear(c);
}

inline Float3 ACESFilmic(const Float3& x) {
    const float a = 2.51f, b = 0.03f, c = 2.43f, d = 0.59f, e = 0.14f;
    Float3 out;
    for (int i = 0; i < 3; ++i) {
        const float v = (std::max)(0.0f, x[i]);
        out[i] = Saturate((v * (a * v + b)) / (v * (c * v + d) + e));
    }
    return out;
}

Float3 SampleTexture(const RtScene& scene, int texture, float u, float v) {
    if (texture < 0 || std::size_t(texture) >= scene.textures.size())
        return {1.0f, 1.0f, 1.0f};
    const RtTexture& tex = scene.textures[std::size_t(texture)];
    if (!tex.width || !tex.height || tex.rgba.size() < std::size_t(tex.width) * tex.height * 4)
        return {1.0f, 1.0f, 1.0f};
    // Repeat wrap, bilinear filter. MMD stores V top-down like a normal image.
    const float fx = u * float(tex.width) - 0.5f;
    const float fy = v * float(tex.height) - 0.5f;
    const int x0 = int(std::floor(fx));
    const int y0 = int(std::floor(fy));
    const float tx = fx - float(x0);
    const float ty = fy - float(y0);
    auto texel = [&](int x, int y) -> Float3 {
        const int w = int(tex.width), h = int(tex.height);
        x = ((x % w) + w) % w;
        y = ((y % h) + h) % h;
        const std::size_t i = (std::size_t(y) * tex.width + std::size_t(x)) * 4;
        return WorkingFromSrgb({SrgbByteToLinear(tex.rgba[i + 0]),
                                SrgbByteToLinear(tex.rgba[i + 1]),
                                SrgbByteToLinear(tex.rgba[i + 2])});
    };
    const Float3 c00 = texel(x0, y0), c10 = texel(x0 + 1, y0), c01 = texel(x0, y0 + 1),
                 c11 = texel(x0 + 1, y0 + 1);
    return Lerp(Lerp(c00, c10, tx), Lerp(c01, c11, tx), ty);
}

Float3 SampleEnvMap(const RtEnvMap& env, const Float3& d, float rotation) {
    if (env.width == 0 || env.height == 0 || env.rgb.empty())
        return {0.0f, 0.0f, 0.0f};
    // Equirectangular mapping: +Z is the seam, +Y is the zenith.
    float u = 0.5f + (std::atan2(d[0], -d[2]) - rotation) / (2.0f * kPi);
    u -= std::floor(u);
    const float v = std::clamp(0.5f - std::asin(std::clamp(d[1], -1.0f, 1.0f)) / kPi, 0.0f, 1.0f);
    const float x = u * float(env.width) - 0.5f;
    const float y = v * float(env.height) - 0.5f;
    const int x0 = int(std::floor(x));
    const int y0 = int(std::floor(y));
    const float tx = x - std::floor(x);
    const float ty = y - std::floor(y);
    auto texel = [&](int ix, int iy) {
        ix = ((ix % int(env.width)) + int(env.width)) % int(env.width);
        iy = std::clamp(iy, 0, int(env.height) - 1);
        const std::size_t o = (std::size_t(iy) * env.width + std::size_t(ix)) * 3;
        return Float3{env.rgb[o], env.rgb[o + 1], env.rgb[o + 2]};
    };
    const Float3 c00 = texel(x0, y0), c10 = texel(x0 + 1, y0), c01 = texel(x0, y0 + 1),
                 c11 = texel(x0 + 1, y0 + 1);
    return Lerp(Lerp(c00, c10, tx), Lerp(c01, c11, tx), ty);
}

Float3 ProceduralSky(const RtSky& sky, float up) {
    const Float3 color = up >= 0.f ? Lerp(sky.horizon, sky.zenith, std::pow(Saturate(up), .55f))
                                   : Lerp(sky.horizon, sky.ground, std::pow(Saturate(-up), .45f));
    return Mul(color, sky.intensity);
}

Float3 SampleSky(const RtScene& scene, const Float3& direction) {
    const RtSky& sky = scene.sky;
    const Float3 d = Normalize(direction);
    if (sky.environmentTexture >= 0 &&
        std::size_t(sky.environmentTexture) < scene.environments.size()) {
        Float3 env = SampleEnvMap(scene.environments[std::size_t(sky.environmentTexture)], d,
                                  sky.environmentRotation);
        return Mul(env, sky.intensity);
    }
    // Directional sun light is handled by next-event estimation in the path
    // tracer, so the sky itself stays a pure gradient (no double counting).
    return ProceduralSky(sky, d[1]);
}

std::uint32_t HashPixel(std::uint32_t x, std::uint32_t y, std::uint32_t sample,
                        std::uint32_t seed) {
    return (x * 1973u + y * 9277u + (sample + seed) * 26699u) | 1u;
}

struct CameraBasis {
    Float3 right, up, forward;
    float tanHalfFovY = 0.0f, aspect = 1.0f;
};

CameraBasis MakeCamera(const RtCamera& camera, std::uint32_t width, std::uint32_t height) {
    CameraBasis basis;
    basis.forward = Normalize(Sub(camera.target, camera.eye));
    Float3 up = camera.up;
    if (std::abs(Dot(up, basis.forward)) > 0.999f)
        up = {0.0f, 0.0f, 1.0f};
    // Left-handed basis: right = up x forward.
    basis.right = Normalize(Cross(up, basis.forward));
    basis.up = Normalize(Cross(basis.forward, basis.right));
    basis.tanHalfFovY = std::tan(camera.fovYRadians * 0.5f);
    basis.aspect = height ? float(width) / float(height) : 1.0f;
    return basis;
}

Float3 MaterialAlbedo(const RtScene& scene, const RtMaterial& material, const RtTriangle& tri,
                      float u, float v) {
    const float w = 1.0f - u - v;
    const float tu = tri.uv[0][0] * w + tri.uv[1][0] * u + tri.uv[2][0] * v;
    const float tv = tri.uv[0][1] * w + tri.uv[1][1] * u + tri.uv[2][1] * v;
    Float3 albedo = material.albedo;
    if (material.texture >= 0)
        albedo = Mul(albedo, SampleTexture(scene, material.texture, tu, tv));
    if (material.checker) {
        const float scale = (std::max)(0.0001f, material.checkerScale);
        const int cx = int(std::floor(tu * scale));
        const int cy = int(std::floor(tv * scale));
        if (((cx + cy) & 1) != 0)
            albedo = Mul(albedo, material.checkerColor);
    }
    return albedo;
}

// Emissive triangles are sampled as area lights so small panels converge
// without requiring thousands of samples per pixel.
struct EmissiveTriangle {
    std::uint32_t index = 0;
    Float3 normal{0.0f, 1.0f, 0.0f};
    float area = 0.0f;
    float cdf = 0.0f;
};

void BuildEmissiveTriangleLights(const RtScene& scene, std::vector<EmissiveTriangle>& lights,
                                 float& totalArea) {
    lights.clear();
    totalArea = 0.0f;
    for (std::size_t i = 0; i < scene.triangles.size(); ++i) {
        const RtTriangle& tri = scene.triangles[i];
        const RtMaterial& material = scene.materials[tri.material];
        if (MaxComponent(Mul(material.emission, material.emissionScale)) <= 0.f)
            continue;
        const Float3 e1 = Sub(tri.position[1], tri.position[0]);
        const Float3 e2 = Sub(tri.position[2], tri.position[0]);
        const Float3 cross = Cross(e1, e2);
        const float area = 0.5f * Length(cross);
        if (area <= 0.f)
            continue;
        EmissiveTriangle light;
        light.index = std::uint32_t(i);
        light.normal = Div(cross, 2.0f * area);
        light.area = area;
        totalArea += area;
        lights.push_back(light);
    }
    if (totalArea <= 0.0f) {
        lights.clear();
        return;
    }
    float running = 0.0f;
    for (auto& light : lights) {
        running += light.area / totalArea;
        light.cdf = running;
    }
}

// Small C++ adapters for the same vector math compiled by FXC/DXC.
using float3 = Float3;
using uint4 = std::array<unsigned, 4>;
#define float3(...)                                                                                \
    Float3 {                                                                                       \
        __VA_ARGS__                                                                                \
    }
using std::abs;
using std::cos;
using std::max;
using std::min;
using std::pow;
using std::sin;
using std::sqrt;
constexpr float PT_PI = kPi;
Float3 operator+(Float3 a, Float3 b) {
    return Add(a, b);
}
Float3 operator-(Float3 a, Float3 b) {
    return Sub(a, b);
}
Float3 operator-(Float3 a) {
    return Mul(a, -1.f);
}
Float3 operator*(Float3 a, Float3 b) {
    return Mul(a, b);
}
Float3 operator*(Float3 a, float b) {
    return Mul(a, b);
}
Float3 operator/(Float3 a, float b) {
    return Div(a, b);
}
Float3& operator+=(Float3& a, Float3 b) {
    a = Add(a, b);
    return a;
}
float dot(Float3 a, Float3 b) {
    return Dot(a, b);
}
Float3 cross(Float3 a, Float3 b) {
    return Cross(a, b);
}
Float3 normalize(Float3 a) {
    return Normalize(a);
}
float length(Float3 a) {
    return Length(a);
}
Float3 reflect(Float3 v, Float3 n) {
    return Reflect(v, n);
}
Float3 refract(Float3 v, Float3 n, float eta) {
    return Refract(v, n, eta);
}
float saturate(float v) {
    return Saturate(v);
}
Float3 saturate(Float3 a) {
    return {Saturate(a[0]), Saturate(a[1]), Saturate(a[2])};
}
Float3 exp(Float3 a) {
    return {std::exp(a[0]), std::exp(a[1]), std::exp(a[2])};
}
#include "../shaders/reference_bsdf.hlsli"

struct ParticleFilm {
    unsigned width, height;
    std::vector<Float3> sum;
    std::array<std::mutex, 256> locks;
};
struct TraceContext {
    const RtScene& scene;
    const Bvh& bvh;
    const std::vector<EmissiveTriangle>& emitters;
    float area;
    const CausticCatalogue& catalogue;
    ParticleFilm* particles = nullptr;
    CameraBasis camera;
    bool cameraLayers = false;
};
bool InsideGlassBounds(const TraceContext& ctx, Float3 p) {
    for (unsigned k = 0; k < 3; ++k)
        if (p[k] <= ctx.catalogue.glassLow[k] || p[k] >= ctx.catalogue.glassHigh[k])
            return false;
    return true;
}
void DepositParticle(const TraceContext& ctx, float x, float y, Float3 flux) {
    auto& film = *ctx.particles;
    auto index = size_t(std::min(film.height - 1, unsigned(y * film.height))) * film.width +
                 std::min(film.width - 1, unsigned(x * film.width));
    std::lock_guard<std::mutex> guard(film.locks[index % film.locks.size()]);
    film.sum[index] += flux;
}
PtRange CatalogueCell(const TraceContext& ctx, Float3 position) {
    if (ctx.catalogue.cells.empty())
        return {};
    const auto& r = ctx.catalogue.cells[ctx.catalogue.Cell(position)];
    return {r.begin, r.count, r.total};
}
Float3 IndirectDirection(const TraceContext& ctx, uint id) {
    const auto& guide = ctx.catalogue.indirect;
    return guide.empty() ? Float3{} : guide[id];
}
uint OpticalPatch(const TraceContext& ctx, uint id) {
    return ctx.catalogue.patches[id];
}
PtEntry CatalogueEntry(const TraceContext& ctx, uint i) {
    const auto& e = ctx.catalogue.entries[i];
    static_assert(std::tuple_size_v<CausticCatalogue::Key> == ChainCapacity);
    PtChain chain{};
    std::copy_n(e.chain.begin(), 4, chain.head.begin());
    std::copy_n(e.chain.begin() + 4, 4, chain.middle.begin());
    std::copy_n(e.chain.begin() + 8, 4, chain.tail.begin());
    return {chain,    e.hits,      e.cumulative, e.familyBegin, e.familyEnd, e.incoming, e.curved,
            e.anchor, e.gradientX, e.gradientY,  e.axes[0],     e.axes[1],   e.axes[2],  e.axes[3]};
}
PtRange DirectionGuide(const TraceContext& ctx, Float3 p) {
    const auto& t = ctx.catalogue;
    if (t.guides.empty())
        return {};
    const auto& local = t.guides[t.GuideCell(t.Cell(p))];
    const auto& r = local.count ? local : t.guides.front();
    return {r.begin, r.count, 0};
}
PtLobe GuideLobe(const TraceContext& ctx, uint i) {
    const auto& l = ctx.catalogue.lobes[i];
    return {l.center, l.direction, l.radius, l.width, l.probability};
}
PtFace CatalogueFace(const TraceContext& ctx, uint id) {
    const auto& t = ctx.scene.triangles[id];
    const auto& p = t.position;
    const auto& m = ctx.scene.materials[t.material];
    auto n = BoundaryNormal(t, Normalize(Cross(p[1] - p[0], p[2] - p[0])));
    return {n, p[0], p[1] - p[0], p[2] - p[0], m.ior, m.abbeNumber, m.transmission > .5f};
}
Float3 CatalogueShading(const TraceContext& ctx, uint id, float u, float v, Float3 boundary) {
    return ShadingNormal(ctx.scene.triangles[id], u, v, boundary);
}
bool IntersectVertex(const TraceContext& ctx, Float3 origin, Float3 dir, uint& rng, PtVertex& v) {
    Hit hit;
    Ray ray{origin, dir};
    if (!ctx.bvh.Intersect(ray, hit, WangHash(rng)))
        return false;
    const auto& tri = ctx.scene.triangles[hit.triangle];
    const auto& m = ctx.scene.materials[tri.material];
    v.primitiveId = hit.triangle;
    v.materialId = tri.material;
    v.position = origin + dir * hit.t;
    const auto& p = tri.position;
    const auto windingNormal = Normalize(Cross(p[1] - p[0], p[2] - p[0]));
    v.geometricNormal = BoundaryNormal(tri, windingNormal);
    v.shadingNormal = ShadingNormal(tri, hit.u, hit.v, v.geometricNormal);
    v.distance = hit.t;
    v.color = MaterialAlbedo(ctx.scene, m, tri, hit.u, hit.v);
    if (m.sphereMode && m.sphereTexture >= 0) {
        const float u = .5f + .5f * Dot(v.shadingNormal, ctx.camera.right);
        const float vCoord = .5f - .5f * Dot(v.shadingNormal, ctx.camera.up);
        const auto sphere = SampleTexture(ctx.scene, m.sphereTexture, u, vCoord);
        const auto weight = m.sphereMultiply[3] + m.sphereAdd[3];
        for (int c = 0; c < 3; ++c) {
            const float effect = (sphere[c] * m.sphereMultiply[c] + m.sphereAdd[c]) * weight;
            v.color[c] = Saturate(m.sphereMode == 2 ? v.color[c] + effect
                                                    : v.color[c] * (effect + 1.f - weight));
        }
    }
    v.emission = m.oneSidedEmission && Dot(dir, windingNormal) >= 0
                     ? Float3{}
                     : Mul(m.emission, m.emissionScale);
    v.extinction = m.extinction;
    v.metallic = m.metallic;
    v.smoothness = m.smoothness;
    v.roughness = m.roughness;
    v.ior = m.ior;
    v.abbe = m.abbeNumber;
    v.glass = m.transmission > 0.5f;
    return true;
}
bool Blocked(const TraceContext& ctx, Float3 origin, Float3 dir, float distance, uint& rng) {
    Hit h;
    h.t = distance;
    return ctx.bvh.Intersect({origin, dir}, h, WangHash(rng));
}
Float3 Environment(const TraceContext& ctx, Float3 dir) {
    return ctx.scene.useSky ? SampleSky(ctx.scene, dir) : ctx.scene.backgroundColor;
}
PtLightSample SampleLight(const TraceContext& ctx, Float3 pos, float xi, float u, float v) {
    auto it = std::lower_bound(ctx.emitters.begin(), ctx.emitters.end(), xi,
                               [](const auto& light, float x) { return light.cdf < x; });
    if (it == ctx.emitters.end())
        --it;
    const auto& t = ctx.scene.triangles[it->index];
    const auto& m = ctx.scene.materials[t.material];
    float r = std::sqrt(u);
    float b1 = r * (1.f - v), b2 = r * v;
    PtLightSample ls;
    ls.position = t.position[0] * (1.f - r) + t.position[1] * b1 + t.position[2] * b2;
    float c = Dot(it->normal, Normalize(pos - ls.position));
    ls.projectedArea = ctx.area * (m.oneSidedEmission ? max(0.f, c) : abs(c));
    ls.radiance = m.emission * (m.emissionScale * ctx.bvh.Coverage(it->index, b1, b2));
    return ls;
}
PtSpot LoadSpot(const TraceContext& ctx, uint index) {
    const auto& s = ctx.scene.spotLights[index];
    return {s.position,     s.direction, s.intensity, s.innerConeCos,
            s.outerConeCos, s.range,     s.castShadow};
}
// Resolve primary camera effects before transport. Shadow and scattering rays
// always pass through additive cards. The monitor recursively samples the same
// pose, independent of the order in which film tiles are rendered.
void ResolveCameraLayers(const TraceContext& ctx, Float3& origin, Float3& dir, uint seed,
                         Float3& filter, Float3& light) {
    unsigned screens = 0;
    for (unsigned layer = 0; layer < 64; ++layer) {
        Hit hit;
        if (!ctx.bvh.Intersect({origin, dir}, hit, seed, true))
            return;
        const auto& tri = ctx.scene.triangles[hit.triangle];
        const auto& m = ctx.scene.materials[tri.material];
        if (m.additive) {
            const auto color = MaterialAlbedo(ctx.scene, m, tri, hit.u, hit.v);
            light += filter * color * ctx.bvh.Coverage(hit.triangle, hit.u, hit.v);
            origin = origin + dir * (hit.t + .002f);
            continue;
        }
        if (m.screenUv[0] == 0)
            return;
        if (++screens > 3) {
            filter = {};
            return;
        }
        const auto coord = [&](int c) {
            const float uv =
                tri.uv[0][c] * (1 - hit.u - hit.v) + tri.uv[1][c] * hit.u + tri.uv[2][c] * hit.v;
            return (uv - std::floor(uv)) * m.screenUv[c] + m.screenUv[c + 2];
        };
        const auto& camera = ctx.camera;
        const auto offset =
            camera.right * ((2 * coord(0) - 1) * camera.aspect) + camera.up * (1 - 2 * coord(1));
        const float ortho = ctx.scene.camera.orthographicHalfHeight;
        origin = ctx.scene.camera.eye + offset * ortho;
        dir = ortho > 0 ? camera.forward : Normalize(camera.forward + offset * camera.tanHalfFovY);
        filter = filter * m.albedo;
    }
}

#define PT_SCENE const TraceContext &ctx,
#define PT_ARGS ctx,
#define PT_LOOP
#include "../shaders/reference_transport.hlsli"
#undef PT_SCENE
#undef PT_ARGS
#undef PT_LOOP
#undef float3

} // namespace

namespace {
struct PreparedScene {
    Bvh bvh;
    std::vector<EmissiveTriangle> emissiveLights;
    float emissiveArea = 0;
    CausticCatalogue catalogue;
};
struct FilmPixel {
    Float3 sum{};
    unsigned hits = 0;
};

// The public scene uses linear sRGB. Move every RGB-valued input into the
// ACEScg working space once, before the BVH and emitter tables are built.
// Texture bytes stay sRGB and are converted per texel after decoding.
void ConvertSceneToWorking(RtScene& scene) {
    for (auto& material : scene.materials) {
        material.albedo = WorkingFromSrgb(material.albedo);
        material.emission = WorkingFromSrgb(material.emission);
        material.extinction = WorkingFromSrgb(material.extinction);
        material.checkerColor = WorkingFromSrgb(material.checkerColor);
    }
    for (auto& environment : scene.environments) {
        const std::size_t count = environment.rgb.size() / 3;
        for (std::size_t i = 0; i < count; ++i) {
            const Float3 color = WorkingFromSrgb(
                {environment.rgb[3 * i], environment.rgb[3 * i + 1], environment.rgb[3 * i + 2]});
            environment.rgb[3 * i] = color[0];
            environment.rgb[3 * i + 1] = color[1];
            environment.rgb[3 * i + 2] = color[2];
        }
    }
    scene.sky.zenith = WorkingFromSrgb(scene.sky.zenith);
    scene.sky.horizon = WorkingFromSrgb(scene.sky.horizon);
    scene.sky.ground = WorkingFromSrgb(scene.sky.ground);
    scene.sky.sunColor = WorkingFromSrgb(scene.sky.sunColor);
    scene.backgroundColor = WorkingFromSrgb(scene.backgroundColor);
    for (auto& light : scene.areaLights)
        light.emission = WorkingFromSrgb(light.emission);
    for (auto& spot : scene.spotLights) {
        spot.direction = Normalize(spot.direction);
        spot.intensity = WorkingFromSrgb(spot.intensity);
    }
}
bool PrepareTrace(const RtScene& scene, const RtRenderOptions& options, PreparedScene& prepared,
                  std::string& reason) {
    if (!options.width || !options.height || !options.samples) {
        reason = "invalid_render_options";
        return false;
    }
    for (const auto& tri : scene.triangles) {
        if (tri.material >= scene.materials.size()) {
            reason = "triangle_material_out_of_range";
            return false;
        }
        for (int k = 0; k < 3; ++k) {
            for (int c = 0; c < 3; ++c) {
                if (!std::isfinite(tri.position[k][c])) {
                    reason = "nonfinite_triangle_position";
                    return false;
                }
            }
        }
    }

    prepared.bvh.Build(scene);
    prepared.catalogue = BuildCatalogue(scene, &prepared.bvh);
    BuildEmissiveTriangleLights(scene, prepared.emissiveLights, prepared.emissiveArea);
    return true;
}

bool RenderBatch(const RtScene& scene, const PreparedScene& prepared,
                 const RtRenderOptions& options, unsigned firstSample, FilmPixel* film,
                 std::vector<std::uint8_t>& outRgba, std::string& reason,
                 const std::function<void(double)>& progress, const std::atomic_bool* cancelled,
                 std::vector<Float3>* linear = nullptr, PreviewPeaks* previewPeaks = nullptr) {
    const unsigned totalSamples = firstSample + options.samples;
    const std::uint32_t width = options.width, height = options.height;
    outRgba.assign(std::size_t(width) * height * 4u, 0);

    ParticleFilm particles{width, height};
    const CameraBasis basis = MakeCamera(scene.camera, width, height);
    const bool cameraLayers =
        std::any_of(scene.materials.begin(), scene.materials.end(),
                    [](const auto& m) { return m.additive || m.screenUv[0] > 0.f; });
    TraceContext ctx{scene,
                     prepared.bvh,
                     prepared.emissiveLights,
                     prepared.emissiveArea,
                     prepared.catalogue,
                     &particles,
                     basis,
                     cameraLayers};
    const float sunHalfSine = std::sin(std::clamp(scene.sky.sunAngularRadius, 0.f, kPi) * 0.5f);
    PtLighting lights{Normalize(scene.sky.sunDirection),
                      Mul(scene.sky.sunColor, scene.sky.sunIntensity),
                      2.f * sunHalfSine * sunHalfSine,
                      ctx.area,
                      options.maxOpaqueBounces,
                      options.maxTransparentBounces,
                      options.transparentBackground,
                      options.legacyGlassShadows      ? 1u
                      : options.refractedGlassShadows ? 2u
                                                      : 0u,
                      previewPeaks != nullptr,
                      ctx.catalogue.connectionSamples,
                      ctx.catalogue.opticalRadius > 0.f && AllowLightParticles(options),
                      ctx.catalogue.opticalCenter,
                      ctx.catalogue.opticalRadius,
                      ctx.catalogue.launchDistance,
                      unsigned(scene.spotLights.size())};
    if (linear)
        linear->resize(std::size_t(width) * height);
    constexpr std::uint32_t kTile = 16;
    const std::uint32_t tilesX = (width + kTile - 1) / kTile;
    const std::uint32_t tilesY = (height + kTile - 1) / kTile;
    const std::uint32_t tileCount = tilesX * tilesY;
    std::atomic<std::uint32_t> nextTile{0};
    std::atomic<std::uint32_t> doneTiles{0};

    std::uint32_t threadCount = options.threads;
    if (!threadCount) {
        const auto hardware = std::thread::hardware_concurrency();
        threadCount = hardware ? hardware : 4u;
    }
    threadCount = (std::min)(threadCount, tileCount);

    std::vector<std::thread> workers;
    workers.reserve(threadCount);
    const auto& camera = scene.camera;
    const bool ortho = camera.orthographicHalfHeight > 0.f;
    PtCamera sensor{camera.eye,
                    basis.forward,
                    basis.right,
                    basis.up,
                    ortho ? camera.orthographicHalfHeight : basis.tanHalfFovY,
                    basis.aspect,
                    ortho};
    const bool traceParticles = lights.traceSolarParticles || UseSpotParticles(scene, options);
    if (traceParticles) {
        particles.sum.resize(size_t(width) * height);
        for (unsigned t = 0; t < threadCount; ++t)
            workers.emplace_back([&] {
                for (;;) {
                    unsigned tile = nextTile.fetch_add(1, std::memory_order_relaxed);
                    if (tile >= tileCount || (cancelled && cancelled->load()))
                        break;
                    unsigned left = tile % tilesX * kTile, top = tile / tilesX * kTile;
                    for (unsigned y = top; y < std::min(height, top + kTile); ++y)
                        for (unsigned x = left; x < std::min(width, left + kTile); ++x) {
                            uint stream = (y * width + x) ^ 0x969a349bu;
                            WangHash(stream);
                            for (unsigned k = 0; k < options.samples; ++k) {
                                uint index = firstSample + k;
                                uint rng = stream ^ (options.seed + index) * 0x9e3779b9u;
                                WangHash(rng);
                                TraceLightParticle(ctx, lights, sensor, rng,
                                                   FirstBand(stream ^ options.seed, index));
                            }
                        }
                }
            });
        for (auto& worker : workers)
            worker.join();
        workers.clear();
        nextTile.store(0);
    }
    std::vector<FilmPixel> localFilm;
    if (traceParticles && !film) {
        localFilm.resize(size_t(width) * height);
        film = localFilm.data();
    }
    const auto resolve = [&](size_t pixel, FilmPixel sample) {
        auto sum = sample.sum;
        const auto hits = sample.hits;
        PreviewPeaks peaks = previewPeaks ? previewPeaks[pixel] : PreviewPeaks{};
        if (linear)
            (*linear)[pixel] = SrgbFromWorking(Div(sum, float(totalSamples)));
        if (previewPeaks) {
            sum = PreviewDisplaySum(peaks, sum, totalSamples);
        }
        Float3 color = SrgbFromWorking(
            Div(sum, float(options.transparentBackground ? std::max(1u, hits) : totalSamples)));
        color = Mul(color, options.exposure);
        if (options.tonemap)
            color = ACESFilmic(color);
        const std::size_t index = pixel * 4;
        outRgba[index + 0] = LinearToSrgbByte(color[0]);
        outRgba[index + 1] = LinearToSrgbByte(color[1]);
        outRgba[index + 2] = LinearToSrgbByte(color[2]);
        outRgba[index + 3] = options.transparentBackground
                                 ? std::uint8_t(std::lround(255.0 * hits / totalSamples))
                                 : 255;
    };
    for (std::uint32_t t = 0; t < threadCount; ++t) {
        workers.emplace_back([&]() {
            for (;;) {
                const std::uint32_t tile = nextTile.fetch_add(1, std::memory_order_relaxed);
                if (tile >= tileCount || (cancelled && cancelled->load(std::memory_order_relaxed)))
                    break;
                const std::uint32_t tx = (tile % tilesX) * kTile;
                const std::uint32_t ty = (tile / tilesX) * kTile;
                const std::uint32_t xEnd = (std::min)(tx + kTile, width);
                const std::uint32_t yEnd = (std::min)(ty + kTile, height);
                for (std::uint32_t y = ty; y < yEnd; ++y) {
                    for (std::uint32_t x = tx; x < xEnd; ++x) {
                        const std::size_t pixel = std::size_t(y) * width + x;
                        FilmPixel sample = film ? film[pixel] : FilmPixel{};
                        PreviewPeaks peaks = previewPeaks ? previewPeaks[pixel] : PreviewPeaks{};
                        auto& sum = sample.sum;

                        auto& hits = sample.hits;
                        const uint pixelSeed = HashPixel(x, y, 0, options.seed);
                        const bool redistribute = lights.traceSolarParticles && !previewPeaks &&
                                                  !options.transparentBackground;
                        for (std::uint32_t s = 0; s < options.samples; ++s) {
                            std::uint32_t rng =
                                redistribute ? pixelSeed ^ ((firstSample + s) * 0x9e3779b9u)
                                             : HashPixel(x, y, firstSample + s, options.seed);
                            // Preserve both path streams when replacing their camera draws.
                            Random01(rng);
                            Random01(rng);
                            const ReferenceSample2D jitter =
                                ReferenceCameraJitter(x, y, firstSample + s, options.seed);
                            bool covered = false;
                            const uint start = FirstBand(pixelSeed, firstSample + s);
                            Float3 integral{};
                            Float3 solarCaustic{};
                            for (uint band = 0; band < SpectralPaths; ++band) {
                                auto pathRng = rng;
                                const uint first = SpectralPaths == 1 ? start : band;
                                auto result = TraceSensor(ctx, lights, sensor, width, height, x, y,
                                                          jitter.x, jitter.y, pathRng, first,
                                                          redistribute, pixelSeed, firstSample + s);
                                integral = Add(integral, result.rgb);
                                if (previewPeaks)
                                    solarCaustic = Add(solarCaustic, result.solarCaustic);
                                covered |= result.covered;
                            }
                            const auto rgb = Div(integral, float(SpectralPaths));
                            sum = Add(sum, rgb);
                            if (previewPeaks)
                                peaks = TrackPreviewSample(peaks,
                                                           Div(solarCaustic, float(SpectralPaths)));
                            hits += covered;
                        }
                        if (film)
                            film[pixel] = sample;
                        if (previewPeaks)
                            previewPeaks[pixel] = peaks;
                        if (!traceParticles)
                            resolve(pixel, sample);
                    }
                }
                doneTiles.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    if (progress) {
        auto last = std::chrono::steady_clock::now();
        for (;;) {
            const bool alive = doneTiles.load() < tileCount;
            const auto now = std::chrono::steady_clock::now();
            if (now - last > std::chrono::milliseconds(150)) {
                progress(double(doneTiles.load()) / double(tileCount));
                last = now;
            }
            if (!alive || (cancelled && cancelled->load()))
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    for (auto& worker : workers)
        worker.join();
    if (cancelled && cancelled->load()) {
        reason = "reference-render-cancelled";
        return false;
    }
    if (traceParticles) {
        for (size_t pixel = 0; pixel < particles.sum.size(); ++pixel) {
            film[pixel].sum += particles.sum[pixel];
            resolve(pixel, film[pixel]);
        }
    }
    if (progress)
        progress(1.0);
    reason.clear();
    return true;
}

} // namespace

void RenderProceduralSky(const RtCamera& camera, const RtSky& sky, unsigned width, unsigned height,
                         float aspect, float exposure, std::vector<std::uint8_t>& rgba) {
    const auto basis = MakeCamera(camera, width, height);
    const auto sun = Normalize(sky.sunDirection);
    const float halfSine = std::sin(.5f * std::clamp(sky.sunAngularRadius, 0.f, kPi));
    const float sunWidth = 2.f * halfSine * halfSine;
    const bool showSun = sunWidth > 1.e-9f && sky.sunIntensity > 0.f;
    const auto disc =
        showSun ? Mul(sky.sunColor, sky.sunIntensity / (2.f * kPi * sunWidth)) : Float3{};
    rgba.resize(std::size_t(width) * height * 4);
    for (unsigned y = 0; y < height; ++y) {
        const float dy = (1.f - 2.f * (float(y) + .5f) / float(height)) * basis.tanHalfFovY;
        const auto row = Add(basis.forward, Mul(basis.up, dy));
        for (unsigned x = 0; x < width; ++x) {
            const float dx =
                (2.f * (float(x) + .5f) / float(width) - 1.f) * aspect * basis.tanHalfFovY;
            const auto dir = camera.orthographicHalfHeight > 0.f
                                 ? basis.forward
                                 : Normalize(Add(row, Mul(basis.right, dx)));
            auto light = ProceduralSky(sky, dir[1]);
            if (showSun && Dot(dir, sun) >= 1.f - sunWidth)
                light = Add(light, disc);
            const auto color = ACESFilmic(Mul(light, exposure));
            auto* pixel = rgba.data() + (std::size_t(y) * width + x) * 4;
            for (unsigned c = 0; c < 3; ++c)
                pixel[c] = LinearToSrgbByte(color[c]);
            pixel[3] = 255;
        }
    }
}

bool RenderRtScene(const RtScene& scene, const RtRenderOptions& options,
                   std::vector<std::uint8_t>& outRgba, std::string& reason,
                   const std::function<void(double)>& progress, const std::atomic_bool* cancelled,
                   std::vector<Float3>* linear) {
    RtScene working = scene;
    if (!working.areaLights.empty())
        TessellateAreaLights(working);
    ConvertSceneToWorking(working);
    PreparedScene prepared;
    return PrepareTrace(working, options, prepared, reason) &&
           RenderBatch(working, prepared, options, 0, nullptr, outRgba, reason, progress, cancelled,
                       linear);
}

struct ReferencePreview::CpuState {
    RtScene scene;
    RtRenderOptions options;
    PreparedScene prepared;
    std::vector<FilmPixel> film;
    std::vector<PreviewPeaks> peaks;
};

bool AdvanceCpuPreview(ReferencePreview& preview, RtScene* newScene, const RtRenderOptions& options,
                       std::vector<std::uint8_t>& rgba, std::string& reason,
                       const std::atomic_bool* cancelled) {
    if (newScene) {
        preview.samples = 0;
        preview.cpu = std::make_shared<ReferencePreview::CpuState>();
        auto& state = *preview.cpu;
        state.scene = std::move(*newScene);
        TessellateAreaLights(state.scene);
        ConvertSceneToWorking(state.scene);
        state.options = options;
        if (!PrepareTrace(state.scene, options, state.prepared, reason)) {
            preview.cpu.reset();
            return false;
        }
        state.film.resize(std::size_t(options.width) * options.height);
        if (options.suppressPreviewFireflies)
            state.peaks.resize(state.film.size());
    }
    if (!preview.cpu || preview.cpu->options.width != options.width ||
        preview.cpu->options.height != options.height ||
        preview.samples >= ReferencePreview::MaxSamples) {
        reason = "invalid CPU reference preview state";
        return false;
    }
    auto& state = *preview.cpu;
    auto batch = state.options;
    batch.samples = std::min(4u, ReferencePreview::MaxSamples - preview.samples);
    if (!RenderBatch(state.scene, state.prepared, batch, preview.samples, state.film.data(), rgba,
                     reason, {}, cancelled, nullptr,
                     state.peaks.empty() ? nullptr : state.peaks.data())) {
        preview.cpu.reset();
        preview.samples = 0;
        return false;
    }
    preview.samples += batch.samples;
    return true;
}

bool WriteRtPpm(const std::string& path, std::uint32_t width, std::uint32_t height,
                const std::vector<std::uint8_t>& rgba, std::string& reason) {
    if (!width || !height || rgba.size() < std::size_t(width) * height * 3u) {
        reason = "invalid_ppm_input";
        return false;
    }
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        reason = "ppm_open_failed";
        return false;
    }
    std::fprintf(file, "P6\n%u %u\n255\n", width, height);
    std::vector<std::uint8_t> row(std::size_t(width) * 3u);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t src = (std::size_t(y) * width + x) * 4;
            const std::size_t dst = std::size_t(x) * 3;
            row[dst + 0] = rgba[src + 0];
            row[dst + 1] = rgba[src + 1];
            row[dst + 2] = rgba[src + 2];
        }
        if (std::fwrite(row.data(), 1, row.size(), file) != row.size()) {
            std::fclose(file);
            reason = "ppm_write_failed";
            return false;
        }
    }
    std::fclose(file);
    reason.clear();
    return true;
}

bool WriteRtPng(const std::string& path, std::uint32_t width, std::uint32_t height,
                const std::vector<std::uint8_t>& rgba, std::string& reason) {
    if (!width || !height || rgba.size() < std::size_t(width) * height * 4u) {
        reason = "invalid_png_input";
        return false;
    }
    std::uint32_t crcTable[256];
    for (std::uint32_t n = 0; n < 256; ++n) {
        std::uint32_t c = n;
        for (int k = 0; k < 8; ++k)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crcTable[n] = c;
    }
    auto crc32 = [&](const std::uint8_t* data, std::size_t bytes, std::uint32_t crc) {
        for (std::size_t i = 0; i < bytes; ++i)
            crc = crcTable[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
        return crc;
    };

    std::vector<std::uint8_t> raw;
    raw.reserve((std::size_t(width) * 4u + 1u) * height);
    for (std::uint32_t y = 0; y < height; ++y) {
        raw.push_back(0); // filter: none
        const std::size_t row = std::size_t(y) * width * 4u;
        raw.insert(raw.end(), rgba.begin() + std::ptrdiff_t(row),
                   rgba.begin() + std::ptrdiff_t(row + std::size_t(width) * 4u));
    }
    // zlib stream with stored (uncompressed) deflate blocks.
    std::vector<std::uint8_t> z;
    z.push_back(0x78);
    z.push_back(0x01);
    std::size_t offset = 0;
    while (offset < raw.size() || raw.empty()) {
        const std::size_t chunk = (std::min)(std::size_t(65535), raw.size() - offset);
        const bool final = offset + chunk >= raw.size();
        z.push_back(final ? 1 : 0);
        z.push_back(std::uint8_t(chunk & 0xFF));
        z.push_back(std::uint8_t((chunk >> 8) & 0xFF));
        z.push_back(std::uint8_t(~chunk & 0xFF));
        z.push_back(std::uint8_t((~chunk >> 8) & 0xFF));
        z.insert(z.end(), raw.begin() + std::ptrdiff_t(offset),
                 raw.begin() + std::ptrdiff_t(offset + chunk));
        offset += chunk;
        if (chunk == 0)
            break;
    }
    std::uint32_t a = 1, b = 0;
    for (std::uint8_t v : raw) {
        a = (a + v) % 65521u;
        b = (b + a) % 65521u;
    }
    const std::uint32_t adler = (b << 16) | a;
    z.push_back(std::uint8_t(adler >> 24));
    z.push_back(std::uint8_t(adler >> 16));
    z.push_back(std::uint8_t(adler >> 8));
    z.push_back(std::uint8_t(adler));

    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        reason = "png_open_failed";
        return false;
    }
    const std::uint8_t signature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::fwrite(signature, 1, 8, file);
    auto writeChunk = [&](const char type[4], const std::uint8_t* data, std::size_t bytes) {
        std::uint8_t length[4] = {std::uint8_t(bytes >> 24), std::uint8_t(bytes >> 16),
                                  std::uint8_t(bytes >> 8), std::uint8_t(bytes)};
        std::fwrite(length, 1, 4, file);
        std::fwrite(type, 1, 4, file);
        if (bytes)
            std::fwrite(data, 1, bytes, file);
        std::uint32_t crc = 0xFFFFFFFFu;
        crc = crc32(reinterpret_cast<const std::uint8_t*>(type), 4, crc);
        if (bytes)
            crc = crc32(data, bytes, crc);
        crc ^= 0xFFFFFFFFu;
        std::uint8_t crcBytes[4] = {std::uint8_t(crc >> 24), std::uint8_t(crc >> 16),
                                    std::uint8_t(crc >> 8), std::uint8_t(crc)};
        std::fwrite(crcBytes, 1, 4, file);
    };
    std::uint8_t ihdr[13] = {std::uint8_t(width >> 24),
                             std::uint8_t(width >> 16),
                             std::uint8_t(width >> 8),
                             std::uint8_t(width),
                             std::uint8_t(height >> 24),
                             std::uint8_t(height >> 16),
                             std::uint8_t(height >> 8),
                             std::uint8_t(height),
                             8,
                             6,
                             0,
                             0,
                             0};
    writeChunk("IHDR", ihdr, sizeof(ihdr));
    writeChunk("IDAT", z.data(), z.size());
    writeChunk("IEND", nullptr, 0);
    std::fclose(file);
    reason.clear();
    return true;
}

} // namespace mikudancestudio::rt
