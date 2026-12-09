#include "mikudancestudio/rt_scene.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <thread>

namespace mikudancestudio::rt {
namespace {

#include "../shaders/reference_spectrum.hlsli"

constexpr float kPi = 3.14159265358979323846f;
constexpr float kRayBias = 0.0015f;
constexpr float kMaxDistance = 1.0e30f;

inline Float3 Add(const Float3& a, const Float3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
inline Float3 Sub(const Float3& a, const Float3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
inline Float3 Mul(const Float3& a, float s) {
    return {a[0] * s, a[1] * s, a[2] * s};
}
inline Float3 Mul(const Float3& a, const Float3& b) {
    return {a[0] * b[0], a[1] * b[1], a[2] * b[2]};
}
inline Float3 Div(const Float3& a, float s) {
    const float inv = 1.0f / s;
    return {a[0] * inv, a[1] * inv, a[2] * inv};
}
inline float Dot(const Float3& a, const Float3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
inline Float3 Cross(const Float3& a, const Float3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
inline float Length(const Float3& a) {
    return std::sqrt(Dot(a, a));
}
inline Float3 Normalize(const Float3& a) {
    const float len = Length(a);
    return len > 1e-20f ? Div(a, len) : Float3{0.0f, 0.0f, 0.0f};
}
inline Float3 Lerp(const Float3& a, const Float3& b, float t) {
    return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
}
inline float MaxComponent(const Float3& a) {
    return (std::max)(a[0], (std::max)(a[1], a[2]));
}
inline float Clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}
inline float Saturate(float v) {
    return Clamp01(v);
}

// Wang hash / random unit vector, identical to the reference _Utils.hlsl.
inline std::uint32_t WangHash(std::uint32_t& seed) {
    seed = (seed ^ 61u) ^ (seed >> 16);
    seed *= 9u;
    seed ^= seed >> 4;
    seed *= 0x27d4eb2du;
    seed ^= seed >> 15;
    return seed;
}
inline float Random01(std::uint32_t& seed) {
    return float(WangHash(seed)) / float(0xFFFFFFFFu);
}
inline Float3 RandomUnitVector(std::uint32_t& seed) {
    const float z = Random01(seed) * 2.0f - 1.0f;
    const float a = Random01(seed) * 2.0f * kPi;
    const float r = std::sqrt((std::max)(0.0f, 1.0f - z * z));
    return {r * std::cos(a), r * std::sin(a), z};
}

inline float FresnelSchlick(float n1, float n2, const Float3& incident, const Float3& normal) {
    float r0 = (n1 - n2) / (n1 + n2);
    r0 *= r0;
    const float cosX = -Dot(normal, incident);
    const float x = 1.0f - Saturate(cosX);
    const float xx = x * x;
    return r0 + (1.0f - r0) * xx * xx * x;
}

// Schlick with total internal reflection (Unity FresnelReflectAmountTransparent).
inline float FresnelDielectric(float n1, float n2, const Float3& incident, const Float3& normal) {
    float r0 = (n1 - n2) / (n1 + n2);
    r0 *= r0;
    float cosX = -Dot(normal, incident);
    if (n1 > n2) {
        const float n = n1 / n2;
        const float sinT2 = n * n * (1.0f - cosX * cosX);
        if (sinT2 >= 1.0f)
            return 1.0f;
        cosX = std::sqrt(1.0f - sinT2);
    }
    const float x = 1.0f - Saturate(cosX);
    const float xx = x * x;
    return r0 + (1.0f - r0) * xx * xx * x;
}

inline Float3 Reflect(const Float3& incident, const Float3& normal) {
    return Sub(incident, Mul(normal, 2.0f * Dot(incident, normal)));
}
inline Float3 Refract(const Float3& incident, const Float3& normal, float eta) {
    const float cosI = -Dot(normal, incident);
    const float sinT2 = eta * eta * (1.0f - cosI * cosI);
    if (sinT2 >= 1.0f)
        return {0.0f, 0.0f, 0.0f};
    return Add(Mul(incident, eta), Mul(normal, eta * cosI - std::sqrt(1.0f - sinT2)));
}

struct Ray {
    Float3 origin;
    Float3 direction;
};

struct Hit {
    float t = kMaxDistance;
    std::uint32_t triangle = 0;
    float u = 0.0f, v = 0.0f;
};

struct BvhNode {
    Float3 boundsMin{};
    Float3 boundsMax{};
    std::uint32_t left = 0;
    std::uint32_t right = 0;
    std::uint32_t start = 0;
    std::uint32_t count = 0;
};

class Bvh {
public:
    void Build(const RtScene& scene) {
        scene_ = &scene;
        const auto& triangles = scene.triangles;
        triangles_ = &triangles;
        order_.resize(triangles.size());
        for (std::uint32_t i = 0; i < order_.size(); ++i)
            order_[i] = i;
        centroids_.resize(triangles.size());
        boundsMin_.resize(triangles.size());
        boundsMax_.resize(triangles.size());
        for (std::size_t i = 0; i < triangles.size(); ++i) {
            const auto& t = triangles[i];
            Float3 lo = t.position[0], hi = t.position[0];
            for (int k = 1; k < 3; ++k)
                for (int c = 0; c < 3; ++c) {
                    lo[c] = (std::min)(lo[c], t.position[k][c]);
                    hi[c] = (std::max)(hi[c], t.position[k][c]);
                }
            boundsMin_[i] = lo;
            boundsMax_[i] = hi;
            centroids_[i] = Mul(Add(lo, hi), 0.5f);
        }
        nodes_.clear();
        nodes_.reserve(triangles.size() * 2 + 1);
        if (!triangles.empty())
            BuildNode(0, std::uint32_t(triangles.size()));
    }

    bool Empty() const { return triangles_ == nullptr || triangles_->empty(); }

    bool Intersect(const Ray& ray, Hit& hit, std::uint32_t seed = 0) const {
        if (nodes_.empty())
            return false;
        float best = hit.t;
        std::uint32_t stack[96];
        int top = 0;
        stack[top++] = 0;
        const Float3 inv{
            ray.direction[0] != 0.0f ? 1.0f / ray.direction[0] : 1e30f,
            ray.direction[1] != 0.0f ? 1.0f / ray.direction[1] : 1e30f,
            ray.direction[2] != 0.0f ? 1.0f / ray.direction[2] : 1e30f,
        };
        bool any = false;
        while (top > 0) {
            const BvhNode& node = nodes_[stack[--top]];
            if (!SlabTest(node, ray, inv, best))
                continue;
            if (node.count == 0) {
                if (top + 2 <= 96) {
                    stack[top++] = node.left;
                    stack[top++] = node.right;
                }
                continue;
            }
            for (std::uint32_t i = 0; i < node.count; ++i) {
                const std::uint32_t index = order_[node.start + i];
                float t = 0.0f, u = 0.0f, v = 0.0f;
                if (TriangleIntersect(ray, (*triangles_)[index], t, u, v) && t > 1e-5f &&
                    t < best && Covered(index, u, v, seed)) {
                    best = t;
                    hit.t = t;
                    hit.triangle = index;
                    hit.u = u;
                    hit.v = v;
                    any = true;
                }
            }
        }
        return any;
    }

    bool Occluded(const Ray& ray, float maxT) const {
        if (nodes_.empty())
            return false;
        Hit hit;
        hit.t = maxT;
        return Intersect(ray, hit);
    }

    float Coverage(std::uint32_t index, float u, float v) const {
        const auto& tri = (*triangles_)[index];
        const auto& mat = scene_->materials[tri.material];
        float coverage = mat.opacity;
        if (mat.texture >= 0 && std::size_t(mat.texture) < scene_->textures.size()) {
            const auto& tex = scene_->textures[mat.texture];
            if (tex.width && tex.height &&
                tex.rgba.size() / 4 >= std::size_t(tex.width) * tex.height) {
                auto coord = [&](int c, unsigned size) {
                    const float uv =
                        tri.uv[0][c] * (1.f - u - v) + tri.uv[1][c] * u + tri.uv[2][c] * v;
                    return std::isfinite(uv)
                               ? std::min(size - 1, unsigned((uv - std::floor(uv)) * size))
                               : 0u;
                };
                const auto pixel =
                    std::size_t(coord(1, tex.height)) * tex.width + coord(0, tex.width);
                coverage *= tex.rgba[pixel * 4 + 3] / 255.f;
            }
        }
        return Saturate(coverage);
    }

private:
    bool Covered(std::uint32_t index, float u, float v, std::uint32_t seed) const {
        const float coverage = Coverage(index, u, v);
        if (coverage >= 1.f)
            return true;
        seed ^= index * 0x9e3779b9u;
        return Random01(seed) < coverage;
    }

    static bool SlabTest(const BvhNode& node, const Ray& ray, const Float3& inv, float maxT) {
        float tmin = 0.0f, tmax = maxT;
        for (int c = 0; c < 3; ++c) {
            float t0 = (node.boundsMin[c] - ray.origin[c]) * inv[c];
            float t1 = (node.boundsMax[c] - ray.origin[c]) * inv[c];
            if (t0 > t1)
                std::swap(t0, t1);
            tmin = (std::max)(tmin, t0);
            tmax = (std::min)(tmax, t1);
            if (tmax < tmin)
                return false;
        }
        return true;
    }

    static bool TriangleIntersect(const Ray& ray, const RtTriangle& tri, float& t, float& u,
                                  float& v) {
        const Float3& p0 = tri.position[0];
        const Float3 e1 = Sub(tri.position[1], p0);
        const Float3 e2 = Sub(tri.position[2], p0);
        const Float3 pvec = Cross(ray.direction, e2);
        const float det = Dot(e1, pvec);
        if (std::abs(det) < 1e-12f)
            return false;
        const float invDet = 1.0f / det;
        const Float3 tvec = Sub(ray.origin, p0);
        u = Dot(tvec, pvec) * invDet;
        if (u < -1e-6f || u > 1.0f + 1e-6f)
            return false;
        const Float3 qvec = Cross(tvec, e1);
        v = Dot(ray.direction, qvec) * invDet;
        if (v < -1e-6f || u + v > 1.0f + 1e-6f)
            return false;
        t = Dot(e2, qvec) * invDet;
        return true;
    }

    std::uint32_t BuildNode(std::uint32_t start, std::uint32_t count) {
        const std::uint32_t index = std::uint32_t(nodes_.size());
        nodes_.emplace_back();
        Float3 lo{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                  std::numeric_limits<float>::max()};
        Float3 hi{-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                  -std::numeric_limits<float>::max()};
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t tri = order_[start + i];
            for (int c = 0; c < 3; ++c) {
                lo[c] = (std::min)(lo[c], boundsMin_[tri][c]);
                hi[c] = (std::max)(hi[c], boundsMax_[tri][c]);
            }
        }
        nodes_[index].boundsMin = lo;
        nodes_[index].boundsMax = hi;
        if (count <= 4) {
            nodes_[index].start = start;
            nodes_[index].count = count;
            return index;
        }
        Float3 cmin{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                    std::numeric_limits<float>::max()};
        Float3 cmax{-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                    -std::numeric_limits<float>::max()};
        for (std::uint32_t i = 0; i < count; ++i) {
            const Float3& c = centroids_[order_[start + i]];
            for (int k = 0; k < 3; ++k) {
                cmin[k] = (std::min)(cmin[k], c[k]);
                cmax[k] = (std::max)(cmax[k], c[k]);
            }
        }
        int axis = 0;
        if (cmax[1] - cmin[1] > cmax[axis] - cmin[axis])
            axis = 1;
        if (cmax[2] - cmin[2] > cmax[axis] - cmin[axis])
            axis = 2;
        const std::uint32_t mid = count / 2;
        std::nth_element(order_.begin() + start, order_.begin() + start + mid,
                         order_.begin() + start + count, [&](std::uint32_t a, std::uint32_t b) {
                             return centroids_[a][axis] < centroids_[b][axis];
                         });
        const std::uint32_t left = BuildNode(start, mid);
        const std::uint32_t right = BuildNode(start + mid, count - mid);
        nodes_[index].left = left;
        nodes_[index].right = right;
        nodes_[index].count = 0;
        return index;
    }

    const RtScene* scene_ = nullptr;
    const std::vector<RtTriangle>* triangles_ = nullptr;
    std::vector<std::uint32_t> order_;
    std::vector<Float3> centroids_, boundsMin_, boundsMax_;
    std::vector<BvhNode> nodes_;
};

inline float SrgbByteToLinear(std::uint8_t v) {
    const float c = static_cast<float>(v) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline std::uint8_t LinearToSrgbByte(float v) {
    const float c = Saturate(v);
    const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::uint8_t>(Saturate(s) * 255.0f + 0.5f);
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
        return {SrgbByteToLinear(tex.rgba[i + 0]), SrgbByteToLinear(tex.rgba[i + 1]),
                SrgbByteToLinear(tex.rgba[i + 2])};
    };
    const Float3 c00 = texel(x0, y0), c10 = texel(x0 + 1, y0), c01 = texel(x0, y0 + 1),
                 c11 = texel(x0 + 1, y0 + 1);
    return Lerp(Lerp(c00, c10, tx), Lerp(c01, c11, tx), ty);
}

Float3 SampleEnvMap(const RtEnvMap& env, const Float3& d) {
    if (env.width == 0 || env.height == 0 || env.rgb.empty())
        return {0.0f, 0.0f, 0.0f};
    // Equirectangular mapping: +Z is the seam, +Y is the zenith.
    float u = 0.5f + std::atan2(d[0], -d[2]) / (2.0f * kPi);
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

Float3 SampleSky(const RtScene& scene, const Float3& direction) {
    const RtSky& sky = scene.sky;
    const Float3 d = Normalize(direction);
    if (sky.environmentTexture >= 0 &&
        std::size_t(sky.environmentTexture) < scene.environments.size()) {
        Float3 env = SampleEnvMap(scene.environments[std::size_t(sky.environmentTexture)], d);
        // The reference HDRIs contain a very bright sun; clamping the sampled
        // radiance keeps BSDF-sampled environment light from producing
        // fireflies when the environment is lit without NEE.
        for (int c = 0; c < 3; ++c)
            env[c] = (std::min)(env[c], 8.0f);
        return Mul(env, sky.intensity);
    }
    const float up = d[1];
    Float3 color = up >= 0.0f ? Lerp(sky.horizon, sky.zenith, std::pow(Saturate(up), 0.55f))
                              : Lerp(sky.horizon, sky.ground, std::pow(Saturate(-up), 0.45f));
    // Directional sun light is handled by next-event estimation in the path
    // tracer, so the sky itself stays a pure gradient (no double counting).
    return Mul(color, sky.intensity);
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

Ray CameraRay(const CameraBasis& basis, const RtCamera& camera, float px, float py,
              std::uint32_t width, std::uint32_t height, std::uint32_t rng) {
    const float ndcX = (px / float(width)) * 2.0f - 1.0f;
    const float ndcY = 1.0f - (py / float(height)) * 2.0f;
    const Float3 dir =
        Normalize(Add(basis.forward, Add(Mul(basis.right, ndcX * basis.aspect * basis.tanHalfFovY),
                                         Mul(basis.up, ndcY * basis.tanHalfFovY))));
    (void)rng;
    Ray ray;
    ray.origin = camera.eye;
    ray.direction = dir;
    if (camera.orthographicHalfHeight > 0) {
        ray.origin = Add(camera.eye,
                         Add(Mul(basis.right, ndcX * basis.aspect * camera.orthographicHalfHeight),
                             Mul(basis.up, ndcY * camera.orthographicHalfHeight)));
        ray.direction = basis.forward;
    }
    return ray;
}

// Interpolated shading normal plus geometric normal; both are returned in world
// space, with `normal` flipped to face the incoming ray.
struct Surface {
    Float3 position{};
    Float3 normal{};
    Float3 geometricNormal{};
    float t = 0.0f;
    std::uint32_t material = 0;
    bool frontFacing = true;
};

Surface MakeSurface(const RtScene& scene, const Ray& ray, const Hit& hit) {
    const RtTriangle& tri = scene.triangles[hit.triangle];
    const float w = 1.0f - hit.u - hit.v;
    Surface s;
    s.position = Add(ray.origin, Mul(ray.direction, hit.t));
    s.t = hit.t;
    s.material = tri.material;
    s.geometricNormal = Normalize(
        Cross(Sub(tri.position[1], tri.position[0]), Sub(tri.position[2], tri.position[0])));
    Float3 n =
        Add(Add(Mul(tri.normal[0], w), Mul(tri.normal[1], hit.u)), Mul(tri.normal[2], hit.v));
    if (Length(n) < 1e-12f)
        n = s.geometricNormal;
    n = Normalize(n);
    s.frontFacing = Dot(n, ray.direction) < 0.0f;
    // Stored unflipped: glass needs to distinguish entering from exiting.
    s.normal = n;
    return s;
}

Float3 MaterialAlbedo(const RtScene& scene, const RtMaterial& material, const Surface& surface,
                      const RtTriangle& tri, float u, float v) {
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
    (void)surface;
    return albedo;
}

struct PathCounters {
    std::uint32_t opaque = 0, transparent = 0;
};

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
        if (MaxComponent(Mul(material.emission, material.emissionScale)) <= 1.0e-6f)
            continue;
        const Float3 e1 = Sub(tri.position[1], tri.position[0]);
        const Float3 e2 = Sub(tri.position[2], tri.position[0]);
        const Float3 cross = Cross(e1, e2);
        const float area = 0.5f * Length(cross);
        if (area <= 1.0e-8f)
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

// Original colored-shadow model, retained for A/B comparison. It follows the
// straight shadow segment through glass, ignores Fresnel transmission and uses
// (1 - tint) as the absorption density, so a fully saturated tint never
// attenuates the channel it transmits.
Float3 LegacyShadowTransmittance(const RtScene& scene, const Bvh& bvh, const Float3& origin,
                                 const Float3& direction, float maxDistance, std::uint32_t seed,
                                 uint first, bool* crossedGlass = nullptr) {
    Float3 transmittance{1.0f, 1.0f, 1.0f};
    Ray ray{origin, direction};
    float remaining = maxDistance;
    for (int step = 0; step < 8 && remaining > 1.0e-4f; ++step) {
        Hit hit;
        hit.t = kMaxDistance;
        if (!bvh.Intersect(ray, hit, seed) || hit.t >= remaining)
            return transmittance;
        const RtTriangle& tri = scene.triangles[hit.triangle];
        const RtMaterial& material = scene.materials[tri.material];
        if (material.transmission <= 0.5f)
            return {0.0f, 0.0f, 0.0f};
        if (crossedGlass)
            *crossedGlass = true;
        const Float3 entry = Add(ray.origin, Mul(direction, hit.t));
        Ray inside{Add(entry, Mul(direction, 1.0e-3f)), direction};
        Hit exitHit;
        exitHit.t = kMaxDistance;
        float thickness = 0.05f;
        if (bvh.Intersect(inside, exitHit, seed) && exitHit.t < 4.0f)
            thickness = exitHit.t;
        const auto tintSpectrum = ToSpectrum(material.albedo, first);
        const auto extinction = ToSpectrum(material.extinction, first);
        for (int c = 0; c < 3; ++c) {
            const float tint = Saturate(tintSpectrum[c]);
            transmittance[c] *=
                std::exp(-(1.0f - tint) * thickness * (std::max)(0.0f, extinction[c]));
        }
        if (MaxComponent(transmittance) <= 1.0e-4f)
            return {0.0f, 0.0f, 0.0f};
        const float advance = hit.t + thickness + 2.0e-3f;
        remaining -= advance;
        ray.origin = Add(ray.origin, Mul(direction, advance));
    }
    return transmittance;
}

// The authored tint is the transmitted colour, not an absorption spectrum.
// Convert it to a density and keep a small baseline in the saturated channels
// so a coloured tint still attenuates with thickness instead of acting like a
// coloured light. Clear glass keeps its zero baseline. This changes the shadow
// approximation only; the surface BSDF keeps the historical (1 - tint) model.
Float3 GlassShadowDensity(const RtMaterial& material, uint first) {
    const Float3 tint = ToSpectrum(material.albedo, first);
    const Float3 extinction = ToSpectrum(material.extinction, first);
    const float colorfulness = 1.0f - (std::min)(tint[0], (std::min)(tint[1], tint[2]));
    const float baseline = 0.10f * Saturate(colorfulness);
    Float3 density;
    for (int c = 0; c < 3; ++c) {
        const float t = Saturate(tint[c]);
        density[c] = (1.0f - t) + baseline * t;
        density[c] = (std::max)(0.0f, extinction[c]) * density[c];
    }
    return density;
}

// Approximate refracted shadows: the shadow ray still follows the straight
// segment for visibility, but its optical thickness is measured along the
// Snell-refracted segment and each interface contributes Fresnel transmission.
// This is not a caustic integrator; it keeps the transmitted colour and
// thickness response physically grounded without filling the whole umbra with
// an unattenuated tint.
Float3 ShadowTransmittance(const RtScene& scene, const Bvh& bvh, const Float3& origin,
                           const Float3& direction, float maxDistance, std::uint32_t seed,
                           uint first, bool legacy, bool* crossedGlass = nullptr) {
    if (legacy)
        return LegacyShadowTransmittance(scene, bvh, origin, direction, maxDistance, seed, first,
                                         crossedGlass);
    Float3 transmittance{1.0f, 1.0f, 1.0f};
    Ray ray{origin, direction};
    float remaining = maxDistance;
    for (int step = 0; step < 8 && remaining > 1.0e-4f; ++step) {
        Hit hit;
        hit.t = kMaxDistance;
        if (!bvh.Intersect(ray, hit, seed) || hit.t >= remaining)
            return transmittance;
        const RtTriangle& tri = scene.triangles[hit.triangle];
        const RtMaterial& material = scene.materials[tri.material];
        if (material.transmission <= 0.5f)
            return {0.0f, 0.0f, 0.0f};
        if (crossedGlass)
            *crossedGlass = true;

        const Surface entrySurface = MakeSurface(scene, ray, hit);
        const bool entering = Dot(entrySurface.normal, ray.direction) < 0.0f;
        const Float3 entryNormal = entering ? entrySurface.normal : Mul(entrySurface.normal, -1.0f);
        const float ior = GlassIor(material.ior, material.abbeNumber, first);
        const float n1 = entering ? 1.0f : ior;
        const float n2 = entering ? ior : 1.0f;
        const float entryFresnel = FresnelDielectric(n1, n2, ray.direction, entryNormal);
        if (entryFresnel >= 1.0f - 1.0e-4f)
            return {0.0f, 0.0f, 0.0f};
        const float entryTransmission = 1.0f - entryFresnel;
        transmittance =
            Mul(transmittance, {entryTransmission, entryTransmission, entryTransmission});

        // Straight exit: visibility continues along the shadow segment.
        Ray straightInside{Add(entrySurface.position, Mul(ray.direction, 1.0e-3f)), ray.direction};
        Hit straightExit;
        straightExit.t = kMaxDistance;
        float straightThickness = 0.05f;
        if (bvh.Intersect(straightInside, straightExit, seed) && straightExit.t < 4.0f) {
            straightThickness = straightExit.t;
            const Surface exitSurface = MakeSurface(scene, straightInside, straightExit);
            const Float3 exitNormal = Dot(exitSurface.normal, ray.direction) > 0.0f
                                          ? Mul(exitSurface.normal, -1.0f)
                                          : exitSurface.normal;
            const float exitFresnel = FresnelDielectric(ior, 1.0f, ray.direction, exitNormal);
            if (exitFresnel >= 1.0f - 1.0e-4f)
                return {0.0f, 0.0f, 0.0f};
            const float exitTransmission = 1.0f - exitFresnel;
            transmittance =
                Mul(transmittance, {exitTransmission, exitTransmission, exitTransmission});
        }

        // Optical thickness through the dielectric along the refracted segment.
        float opticalThickness = straightThickness;
        const Float3 refracted = Refract(ray.direction, entryNormal, n1 / n2);
        if (Length(refracted) < 1.0e-8f)
            return {0.0f, 0.0f, 0.0f};
        Ray refractedInside{Add(entrySurface.position, Mul(refracted, 1.0e-3f)), refracted};
        Hit refractedExit;
        refractedExit.t = kMaxDistance;
        if (bvh.Intersect(refractedInside, refractedExit, seed) && refractedExit.t < 4.0f)
            opticalThickness = refractedExit.t;

        const Float3 density = GlassShadowDensity(material, first);
        for (int c = 0; c < 3; ++c)
            transmittance[c] *= std::exp(-density[c] * opticalThickness);

        if (MaxComponent(transmittance) <= 1.0e-4f)
            return {0.0f, 0.0f, 0.0f};
        const float advance = hit.t + straightThickness + 2.0e-3f;
        remaining -= advance;
        ray.origin = Add(ray.origin, Mul(direction, advance));
    }
    return transmittance;
}

Float3 SampleEmissiveLight(const RtScene& scene, const std::vector<EmissiveTriangle>& lights,
                           float totalArea, const Float3& position, const Float3& facing,
                           float diffuseChance, const Bvh& bvh, std::uint32_t& rng, uint first,
                           bool legacyGlassShadows) {
    const float xi = Random01(rng);
    auto it = std::lower_bound(
        lights.begin(), lights.end(), xi,
        [](const EmissiveTriangle& light, float value) { return light.cdf < value; });
    if (it == lights.end())
        it = lights.end() - 1;
    const RtTriangle& tri = scene.triangles[it->index];
    const RtMaterial& material = scene.materials[tri.material];
    const float r1 = Random01(rng), r2 = Random01(rng);
    const float su = std::sqrt(r1);
    const float b0 = 1.0f - su;
    const float b1 = su * (1.0f - r2);
    const float b2 = su * r2;
    const Float3 point =
        Add(Mul(tri.position[0], b0), Add(Mul(tri.position[1], b1), Mul(tri.position[2], b2)));
    Float3 delta = Sub(point, position);
    const float dist2 = Dot(delta, delta);
    if (dist2 < 1.0e-8f)
        return {0.0f, 0.0f, 0.0f};
    const float dist = std::sqrt(dist2);
    const Float3 toLight = Div(delta, dist);
    const float lightCos = std::abs(Dot(toLight, it->normal));
    const float surfaceCos = Dot(facing, toLight);
    if (lightCos <= 0.0f || surfaceCos <= 0.0f)
        return {0.0f, 0.0f, 0.0f};
    const float coverage = bvh.Coverage(it->index, b1, b2);
    if (coverage <= 0.f)
        return {};
    const Float3 origin = Add(position, Mul(facing, kRayBias));
    const Float3 shadow = Sub(point, origin);
    bool crossedGlass = false;
    const Float3 visibility =
        ShadowTransmittance(scene, bvh, origin, Normalize(shadow), Length(shadow) - 1.0e-3f, rng,
                            first, legacyGlassShadows, &crossedGlass);
    if (MaxComponent(visibility) <= 1.0e-4f)
        return {0.0f, 0.0f, 0.0f};
    const Float3 emission = ToSpectrum(Mul(material.emission, material.emissionScale), first);
    // Balance the uniform area sample against a cosine-sampled diffuse bounce.
    // Express both PDFs in area measure at the emitter.
    const float projectedArea = surfaceCos * lightCos * totalArea;
    // Only the shadow estimator follows a straight segment through a dielectric.
    const float competingPdf = crossedGlass ? 0.f : diffuseChance * projectedArea;
    const float contribution = coverage * projectedArea / (dist2 * kPi + competingPdf);
    return Mul(emission, Mul(visibility, contribution));
}

Float3 TraceRadiance(const RtScene& scene, const Bvh& bvh,
                     const std::vector<EmissiveTriangle>& emissiveLights, float emissiveArea,
                     Ray ray, std::uint32_t& rng, const RtRenderOptions& options, bool& covered,
                     uint first) {
    Float3 radiance{0.0f, 0.0f, 0.0f};
    Float3 throughput{1.0f, 1.0f, 1.0f};
    Float3 directRgb{};
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    Float3 beforeDispersion{};
    bool heroOnly = false;
#endif
    PathCounters bounces;
    bool primary = true;
    bool lastSpecular = true;
    float diffusePdf = 0.f;
    const float sunAngleCos = std::cos(scene.sky.sunAngularRadius);
    (void)sunAngleCos;

    for (int step = 0; step < 1000; ++step) {
        Hit hit;
        if (!bvh.Intersect(ray, hit, rng)) {
            if (primary && options.transparentBackground)
                break;
            const Float3 sky =
                scene.useSky ? SampleSky(scene, ray.direction) : scene.backgroundColor;
            if (primary)
                directRgb = sky;
            else
                radiance = Add(radiance, Mul(throughput, ToSpectrum(sky, first)));
            break;
        }
        covered = true;
        const Surface surface = MakeSurface(scene, ray, hit);
        const RtTriangle& tri = scene.triangles[hit.triangle];
        const RtMaterial& material = scene.materials[surface.material];

        const Float3 emission = ToSpectrum(Mul(material.emission, material.emissionScale), first);
        const bool specularEmission = lastSpecular && MaxComponent(throughput) <= 2.0f;
        if (primary)
            directRgb = Mul(material.emission, material.emissionScale);
        else if (specularEmission || (emissiveLights.empty() && scene.areaLights.empty()))
            radiance = Add(radiance, Mul(throughput, emission));
        else if (!lastSpecular && diffusePdf > 0.f && MaxComponent(emission) > 1.0e-6f) {
            const float scaledPdf =
                diffusePdf * emissiveArea * std::abs(Dot(ray.direction, surface.geometricNormal));
            const float misWeight = scaledPdf / (hit.t * hit.t + scaledPdf);
            radiance = Add(radiance, Mul(throughput, Mul(emission, misWeight)));
        }

        const Float3 albedo =
            ToSpectrum(MaterialAlbedo(scene, material, surface, tri, hit.u, hit.v), first);

        // Outward shading normal and the normal facing the incoming ray.
        const Float3 outward = surface.normal;
        const Float3 facing = surface.frontFacing ? outward : Mul(outward, -1.0f);

        // Frosted glass: rough dielectrics also scatter diffusely so a
        // roughened sphere reads as milky instead of a clear lens. The chance
        // grows with the authored roughness and is zero for polished glass.
        bool scatterAsDiffuse = false;
        if (material.transmission > 0.5f && material.roughness > 0.02f) {
            const float frostChance = std::clamp(material.roughness * 1.2f, 0.0f, 0.5f);
            scatterAsDiffuse = Random01(rng) < frostChance;
        }
        if (material.transmission > 0.5f && !scatterAsDiffuse) {
            if (bounces.transparent >= options.maxTransparentBounces)
                break;
            // `entering` is true on the outside face of a closed dielectric.
            const bool entering = Dot(outward, ray.direction) < 0.0f;
            Float3 n = entering ? outward : Mul(outward, -1.0f);
            if (material.roughness > 0.0f) {
                const Float3 perturb = Mul(RandomUnitVector(rng), material.roughness);
                n = Normalize(Add(n, perturb));
            }
            const Float3 reflection = Reflect(ray.direction, n);
            const float ior = GlassIor(material.ior, material.abbeNumber, first);
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
            if (!heroOnly && material.abbeNumber > 0.f && material.ior > 1.f) {
                beforeDispersion = radiance;
                throughput[1] = throughput[2] = 0.f;
                heroOnly = true;
            }
#endif
            const float n1 = entering ? 1.0f : ior;
            const float n2 = entering ? ior : 1.0f;
            Float3 refraction = Refract(ray.direction, n, n1 / n2);
            const bool totalInternalReflection = Length(refraction) < 1e-8f;
            if (totalInternalReflection)
                refraction = reflection;
            const float fresnel = FresnelDielectric(n1, n2, ray.direction, n);
            const bool doRefraction = !totalInternalReflection && Random01(rng) > fresnel;
            const Float3 next = doRefraction ? refraction : reflection;
            Float3 transmittance{1.0f, 1.0f, 1.0f};
            if (!entering) {
                // Beer-Lambert absorption through the interior.
                const auto extinction = ToSpectrum(material.extinction, first);
                for (int c = 0; c < 3; ++c) {
                    const float tint = Saturate(albedo[c]);
                    transmittance[c] =
                        std::exp(-(1.0f - tint) * hit.t * (std::max)(0.0f, extinction[c]));
                }
            }
            // Fresnel is both the lobe weight and its sampling probability.
            throughput = Mul(throughput, transmittance);
            ray.origin = Add(surface.position, Mul(n, doRefraction ? -kRayBias : kRayBias));
            ray.direction = Normalize(next);
            ++bounces.transparent;
            lastSpecular = true;
            primary = false;
        } else {
            if (bounces.opaque >= options.maxOpaqueBounces)
                break;
            // Direct sun (directional) with a shadow ray. The reference relies on
            // an environment map for this term; an explicit sun keeps the example
            // scenes predictable and low noise.
            if (scene.sky.sunIntensity > 0.0f) {
                const Float3 L = Normalize(scene.sky.sunDirection);
                const float nDotL = Dot(facing, L);
                if (nDotL > 0.0f) {
                    const Float3 visibility = ShadowTransmittance(
                        scene, bvh, Add(surface.position, Mul(facing, kRayBias)), L, kMaxDistance,
                        rng, first, options.legacyGlassShadows);
                    if (MaxComponent(visibility) > 0.0f)
                        radiance = Add(radiance, Mul(throughput,
                                                     Mul(Mul(Mul(albedo, visibility),
                                                             ToSpectrum(scene.sky.sunColor, first)),
                                                         scene.sky.sunIntensity * nDotL / kPi)));
                }
            }
            const float fresnel = FresnelSchlick(1.0f, material.ior, ray.direction, facing);
            const float specularChance =
                material.metallic + (1.0f - material.metallic) * fresnel * material.smoothness;
            if (!emissiveLights.empty()) {
                const Float3 contribution = SampleEmissiveLight(
                    scene, emissiveLights, emissiveArea, surface.position, facing,
                    1.f - specularChance, bvh, rng, first, options.legacyGlassShadows);
                if (MaxComponent(contribution) > 0.0f)
                    radiance = Add(radiance, Mul(throughput, Mul(albedo, contribution)));
            }
            // Next-event estimation over the explicit area lights.
            for (const auto& light : scene.areaLights) {
                const float su = Random01(rng), sv = Random01(rng);
                const Float3 lightPoint =
                    Add(light.corner, Add(Mul(light.edgeU, su), Mul(light.edgeV, sv)));
                Float3 toLight = Sub(lightPoint, surface.position);
                const float dist2 = Dot(toLight, toLight);
                if (dist2 < 1e-8f)
                    continue;
                const float dist = std::sqrt(dist2);
                toLight = Div(toLight, dist);
                float lightCos = -Dot(toLight, light.normal);
                if (light.doubleSided)
                    lightCos = std::abs(lightCos);
                const float surfaceCos = Dot(facing, toLight);
                if (lightCos <= 0.0f || surfaceCos <= 0.0f)
                    continue;
                const Float3 visibility = ShadowTransmittance(
                    scene, bvh, Add(surface.position, Mul(facing, kRayBias)), toLight, dist - 1e-3f,
                    rng, first, options.legacyGlassShadows);
                if (MaxComponent(visibility) <= 1.0e-4f)
                    continue;
                const float area = Length(Cross(light.edgeU, light.edgeV));
                const float contribution = area * lightCos * surfaceCos / (dist2 * kPi);
                radiance =
                    Add(radiance,
                        Mul(throughput,
                            Mul(Mul(Mul(albedo, ToSpectrum(light.emission, first)), visibility),
                                contribution)));
            }

            const bool doSpecular = Random01(rng) < specularChance;
            const Float3 diffuseDirection = Normalize(Add(facing, RandomUnitVector(rng)));
            Float3 specularDirection = Reflect(ray.direction, facing);
            specularDirection =
                Normalize(Lerp(diffuseDirection, specularDirection, material.smoothness));
            const Float3 nextDirection = doSpecular ? specularDirection : diffuseDirection;
            const float dielectricF0 = ((1.0f - material.ior) / (1.0f + material.ior)) *
                                       ((1.0f - material.ior) / (1.0f + material.ior));
            const Float3 specularColor =
                Lerp(Float3{dielectricF0, dielectricF0, dielectricF0}, albedo, material.metallic);
            const Float3 weight = doSpecular ? specularColor : albedo;
            const float k = doSpecular ? (std::max)(specularChance, 1.0e-3f)
                                       : (std::max)(1.0f - specularChance, 1.0e-3f);
            throughput = Div(Mul(throughput, weight), k);
            ray.origin = Add(surface.position, Mul(facing, kRayBias));
            ray.direction = nextDirection;
            lastSpecular = doSpecular;
            diffusePdf = (1.f - specularChance) * Saturate(Dot(facing, nextDirection)) / kPi;
            for (int c = 0; c < 3; ++c)
                throughput[c] = (std::min)(throughput[c], 32.0f);
            ++bounces.opaque;
            primary = false;
        }

        // Russian roulette (matches the reference implementation).
        const float keep = MaxComponent(throughput);
        if (keep < 1.0f) {
            if (keep <= 0.f || Random01(rng) > keep)
                break;
            throughput = Div(throughput, keep);
        }
        if (MaxComponent(throughput) > 1.0e6f)
            break;
    }
#if MDS_RT_SPECTRAL_MODE == MDS_RT_HERO
    // Only the randomly chosen hero continues past a dispersive interface.
    // Compensate its selection probability only for energy collected afterwards.
    if (heroOnly)
        radiance[0] = beforeDispersion[0] + 3.f * (radiance[0] - beforeDispersion[0]);
#endif
    return Add(directRgb, ToFilm(radiance, first));
}

} // namespace

namespace {
struct PreparedScene {
    Bvh bvh;
    std::vector<EmissiveTriangle> emissiveLights;
    float emissiveArea = 0;
};
struct FilmPixel {
    Float3 sum{};
    unsigned hits = 0;
};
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
    BuildEmissiveTriangleLights(scene, prepared.emissiveLights, prepared.emissiveArea);
    return true;
}

bool RenderBatch(const RtScene& scene, const PreparedScene& prepared,
                 const RtRenderOptions& options, unsigned firstSample, FilmPixel* film,
                 std::vector<std::uint8_t>& outRgba, std::string& reason,
                 const std::function<void(double)>& progress, const std::atomic_bool* cancelled) {
    const unsigned totalSamples = firstSample + options.samples;
    const std::uint32_t width = options.width, height = options.height;
    outRgba.assign(std::size_t(width) * height * 4u, 0);

    const CameraBasis basis = MakeCamera(scene.camera, width, height);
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
                        auto& sum = sample.sum;
                        auto& hits = sample.hits;
                        for (std::uint32_t s = 0; s < options.samples; ++s) {
                            std::uint32_t rng = HashPixel(x, y, firstSample + s, options.seed);
                            const float jx = Random01(rng);
                            const float jy = Random01(rng);
                            Ray ray = CameraRay(basis, scene.camera, float(x) + jx, float(y) + jy,
                                                width, height, rng);
                            bool covered = false;
                            const uint start =
                                FirstBand(HashPixel(x, y, 0, options.seed), firstSample + s);
                            Float3 integral{};
                            for (uint band = 0; band < SpectralPaths; ++band) {
                                auto pathRng = rng;
                                const uint first = SpectralPaths == 1 ? start : band;
                                integral =
                                    Add(integral,
                                        TraceRadiance(scene, prepared.bvh, prepared.emissiveLights,
                                                      prepared.emissiveArea, ray, pathRng, options,
                                                      covered, first));
                            }
                            sum = Add(sum, Div(integral, float(SpectralPaths)));
                            hits += covered;
                        }
                        if (film)
                            film[pixel] = sample;
                        Float3 color =
                            Div(sum, float(options.transparentBackground ? std::max(1u, hits)
                                                                         : totalSamples));
                        color = Mul(color, options.exposure);
                        if (options.tonemap)
                            color = ACESFilmic(color);
                        const std::size_t index = (std::size_t(y) * width + x) * 4;
                        outRgba[index + 0] = LinearToSrgbByte(color[0]);
                        outRgba[index + 1] = LinearToSrgbByte(color[1]);
                        outRgba[index + 2] = LinearToSrgbByte(color[2]);
                        outRgba[index + 3] =
                            options.transparentBackground
                                ? std::uint8_t(std::lround(255.0 * hits / totalSamples))
                                : 255;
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
    if (progress)
        progress(1.0);
    reason.clear();
    return true;
}

} // namespace

bool RenderRtScene(const RtScene& scene, const RtRenderOptions& options,
                   std::vector<std::uint8_t>& outRgba, std::string& reason,
                   const std::function<void(double)>& progress, const std::atomic_bool* cancelled) {
    PreparedScene prepared;
    return PrepareTrace(scene, options, prepared, reason) &&
           RenderBatch(scene, prepared, options, 0, nullptr, outRgba, reason, progress, cancelled);
}

struct ReferencePreview::CpuState {
    RtScene scene;
    RtRenderOptions options;
    PreparedScene prepared;
    std::vector<FilmPixel> film;
};

bool AdvanceCpuPreview(ReferencePreview& preview, RtScene* newScene, const RtRenderOptions& options,
                       std::vector<std::uint8_t>& rgba, std::string& reason,
                       const std::atomic_bool* cancelled) {
    if (newScene) {
        preview.samples = 0;
        preview.cpu = std::make_shared<ReferencePreview::CpuState>();
        auto& state = *preview.cpu;
        state.scene = std::move(*newScene);
        state.options = options;
        if (!PrepareTrace(state.scene, options, state.prepared, reason)) {
            preview.cpu.reset();
            return false;
        }
        state.film.resize(std::size_t(options.width) * options.height);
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
                     reason, {}, cancelled)) {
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
