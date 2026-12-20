// Unit tests for shading-normal interpolation in the reference path tracer.
//
// `IntersectVertex` must shade with the barycentrically interpolated vertex
// normals. The geometric normal still determines the physical side of the surface.
// Shading with the face normal flattens every smooth imported mesh, and an
// unweighted sum of the three vertex normals is equally wrong. Both mistakes
// collapse the gradient this test measures.
//
// The sun is the only light source and the material is pure Lambertian white,
// so a texel's linear radiance is
//     albedo / pi * cos(N . L) * gain,
// where `gain` is the spectral round-trip factor shared by every texel of the
// same material. Calibrating `gain` on a fully flat triangle lets the test
// predict, instead of merely compare, each sample point.
#include "mikudancestudio/rt_scene.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace mikudancestudio::rt;

namespace {

constexpr std::uint32_t kSize = 64;
constexpr double kPi = 3.14159265358979323846;

int Fail(int line, const char* what) {
    std::printf("rt_shading_normal_test FAILED at line %d: %s\n", line, what);
    return 1;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, #expr);                                                          \
    } while (false)

using Vec3 = std::array<double, 3>;

Vec3 Sub(const Vec3& a, const Vec3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
Vec3 Add(const Vec3& a, const Vec3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
Vec3 Mul(const Vec3& a, double s) {
    return {a[0] * s, a[1] * s, a[2] * s};
}
double Dot(const Vec3& a, const Vec3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
Vec3 Normalize(const Vec3& a) {
    const double length = std::sqrt(Dot(a, a));
    return length > 0.0 ? Mul(a, 1.0 / length) : Vec3{0.0, 0.0, 0.0};
}

struct Triangle {
    std::array<Vec3, 3> position;
    std::array<Vec3, 3> normal;
};

// World position seen by a pixel centre. The scene camera is orthographic at
// (0, 0, -5) looking at the origin with +Y up and a half height of 1, so the
// projected x/y map straight onto the image axes.
void PixelWorld(std::uint32_t x, std::uint32_t y, Vec3& point) {
    point[0] = (double(x) + 0.5) / double(kSize) * 2.0 - 1.0;
    point[1] = 1.0 - (double(y) + 0.5) / double(kSize) * 2.0;
    point[2] = 0.0;
}

// Barycentric weights of a point on the z = 0 plane.
bool Weights(const Triangle& triangle, const Vec3& point, double w[3]) {
    const Vec3& a = triangle.position[0];
    const Vec3 e1 = Sub(triangle.position[1], a);
    const Vec3 e2 = Sub(triangle.position[2], a);
    const double px = point[0] - a[0];
    const double py = point[1] - a[1];
    const double det = e1[0] * e2[1] - e1[1] * e2[0];
    if (std::abs(det) < 1e-12)
        return false;
    const double u = (px * e2[1] - py * e2[0]) / det;
    const double v = (e1[0] * py - e1[1] * px) / det;
    w[0] = 1.0 - u - v;
    w[1] = u;
    w[2] = v;
    return w[0] > 0.0 && w[1] > 0.0 && w[2] > 0.0;
}

Vec3 WindingNormal(const Triangle& triangle) {
    return Normalize(Cross(Sub(triangle.position[1], triangle.position[0]),
                           Sub(triangle.position[2], triangle.position[0])));
}

// Mirrors `IntersectVertex`: interpolate, falling back to the geometric normal
// only when the mesh carries no usable vertex normals. Stored unflipped.
Vec3 ShadingNormal(const Triangle& triangle, const double w[3]) {
    Vec3 n{0.0, 0.0, 0.0};
    for (int i = 0; i < 3; ++i)
        n = Add(n, Mul(triangle.normal[i], w[i]));
    return Dot(n, n) < 1e-12 ? WindingNormal(triangle) : Normalize(n);
}

double BoxMean(const std::vector<Float3>& film, std::uint32_t x, std::uint32_t y,
               std::uint32_t radius) {
    double sum = 0.0;
    std::uint32_t count = 0;
    for (std::uint32_t row = y - radius; row <= y + radius; ++row) {
        for (std::uint32_t column = x - radius; column <= x + radius; ++column) {
            const auto& pixel = film[std::size_t(row) * kSize + column];
            sum += (pixel[0] + pixel[1] + pixel[2]) / 3.0;
            ++count;
        }
    }
    return sum / double(count);
}

RtTriangle ToSceneTriangle(const Triangle& triangle) {
    RtTriangle result;
    for (int k = 0; k < 3; ++k) {
        result.position[k] = Float3{float(triangle.position[k][0]), float(triangle.position[k][1]),
                                    float(triangle.position[k][2])};
        result.normal[k] = Float3{float(triangle.normal[k][0]), float(triangle.normal[k][1]),
                                  float(triangle.normal[k][2])};
    }
    result.material = 0;
    return result;
}

int Run() {
    // Two coplanar triangles seen head on, one with strongly varying vertex
    // normals and one with a constant normal used to calibrate the gain.
    Triangle varying;
    varying.position = {{{-1.0, -1.0, 0.0}, {-0.5, 1.0, 0.0}, {0.0, -1.0, 0.0}}};
    varying.normal = {{{-1.0, 0.0, -1.0}, {0.8, 0.0, -1.0}, {0.0, 0.0, -1.0}}};
    Triangle flat;
    flat.position = {{{0.0, -1.0, 0.0}, {0.5, 1.0, 0.0}, {1.0, -1.0, 0.0}}};
    flat.normal = {{{0.0, 0.0, -1.0}, {0.0, 0.0, -1.0}, {0.0, 0.0, -1.0}}};

    RtScene scene;
    scene.materials.push_back(RtMaterial{});
    scene.triangles.push_back(ToSceneTriangle(varying));
    scene.triangles.push_back(ToSceneTriangle(flat));
    scene.useSky = false;
    scene.backgroundColor = {0.0f, 0.0f, 0.0f};
    scene.sky.sunDirection = {-1.0f, 0.0f, -1.0f};
    scene.sky.sunColor = {1.0f, 1.0f, 1.0f};
    scene.sky.sunIntensity = 1.0f;
    scene.sky.sunAngularRadius = 0.0085f;
    scene.camera.eye = {0.0f, 0.0f, -5.0f};
    scene.camera.target = {0.0f, 0.0f, 0.0f};
    scene.camera.up = {0.0f, 1.0f, 0.0f};
    scene.camera.orthographicHalfHeight = 1.0f;

    RtRenderOptions options;
    options.width = kSize;
    options.height = kSize;
    options.samples = 256;
    options.seed = 7;
    options.tonemap = false;
    options.exposure = 1.0f;
    options.maxOpaqueBounces = 1; // direct light only; bounces escape to black

    std::vector<Float3> film;
    std::vector<std::uint8_t> rgba;
    std::string reason;
    CHECK(RenderRtScene(scene, options, rgba, reason, {}, nullptr, &film));
    CHECK(film.size() == std::size_t(kSize) * kSize);

    const Vec3 light = Normalize(Vec3{-1.0, 0.0, -1.0});
    const Vec3 directional = Normalize(Vec3{0.0, 0.0, -1.0});
    const double flatCosine = Dot(directional, light);

    // Calibrate the shared spectral / exposure gain on the flat triangle, which
    // shades identically under every normal rule this test guards against.
    const std::uint32_t calibX = 48, calibY = 50;
    Vec3 calibPoint;
    PixelWorld(calibX, calibY, calibPoint);
    double calibWeights[3];
    CHECK(Weights(flat, calibPoint, calibWeights));
    const double calibCosine = Dot(ShadingNormal(flat, calibWeights), light);
    CHECK(std::abs(calibCosine - flatCosine) < 1e-9);
    const double gain = BoxMean(film, calibX, calibY, 2) / flatCosine;
    CHECK(gain > 0.0);

    // Sample three interior points of the varying triangle.
    struct Sample {
        std::uint32_t x, y;
        const char* label;
    } samples[] = {{6, 56, "near authored A"}, {16, 20, "near authored B"}, {16, 50, "middle"}};
    double measured[3];
    double predicted[3];
    for (int i = 0; i < 3; ++i) {
        Vec3 point;
        PixelWorld(samples[i].x, samples[i].y, point);
        double w[3];
        CHECK(Weights(varying, point, w));
        predicted[i] = Dot(ShadingNormal(varying, w), light);
        CHECK(predicted[i] > 0.0);
        measured[i] = BoxMean(film, samples[i].x, samples[i].y, 2);
        std::printf("%-16s predicted %.4f measured %.4f (face normal would be %.4f)\n",
                    samples[i].label, gain * predicted[i], measured[i], gain * flatCosine);
    }

    // A face normal (or an unweighted normal sum) makes every texel of this
    // triangle equally bright. The interpolation instead follows cos(N . L).
    CHECK(measured[0] > measured[1] * 1.5);
    CHECK(measured[2] > measured[1] * 1.5);
    CHECK(measured[0] > measured[2]);
    for (int i = 0; i < 3; ++i) {
        const double expected = gain * predicted[i];
        CHECK(std::abs(measured[i] - expected) <= 0.10 * expected);
    }
    const double ratio = measured[2] / measured[1];
    const double expectedRatio = predicted[2] / predicted[1];
    CHECK(std::abs(ratio - expectedRatio) <= 0.10 * expectedRatio);
    CHECK(std::abs(ratio - 1.0) > 0.5); // the flat-shading signature is 1.0

    // All-zero vertex normals must fall back to the geometric normal rather
    // than shading with a zero vector. The replacement keeps the varying
    // triangle's winding, so it must read exactly like the flat calibration
    // triangle even though its authored normals are missing.
    RtScene degenerate = scene;
    degenerate.triangles[0] = ToSceneTriangle(varying);
    for (auto& n : degenerate.triangles[0].normal)
        n = {0.0f, 0.0f, 0.0f};
    std::vector<Float3> degenerateFilm;
    CHECK(RenderRtScene(degenerate, options, rgba, reason, {}, nullptr, &degenerateFilm));
    const double degenerateMean = BoxMean(degenerateFilm, samples[2].x, samples[2].y, 2);
    const double referenceMean = BoxMean(degenerateFilm, calibX, calibY, 2);
    CHECK(referenceMean > 0.0);
    std::printf("degenerate normal ratio %.4f (expected 1.0)\n", degenerateMean / referenceMean);
    CHECK(std::abs(degenerateMean / referenceMean - 1.0) <= 0.05);

    std::printf("rt_shading_normal_test passed (ratio %.3f, expected %.3f)\n", ratio,
                expectedRatio);
    return 0;
}

} // namespace

int main() {
    return Run();
}
