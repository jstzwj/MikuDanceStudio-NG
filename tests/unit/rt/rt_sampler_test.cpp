// Unit tests for the reference path tracer's camera sample sequence.
//
// The renderer jitters each camera ray inside its pixel. That 2D sample must
// be a digital net for every power-of-two prefix (so low sample counts already
// cover the pixel evenly), must differ between neighbouring pixels (otherwise
// the aliasing error is a fixed pattern rather than noise), and must depend
// only on (pixel, absolute sample index, seed) so a progressive film that
// appends samples reproduces the earlier ones exactly.

#include "../../../src/render/shaders/reference_sampler.hlsli"

#include <cmath>
#include <cstdio>

namespace {

int failures = 0;

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::fprintf(stderr, "FAILED: %s (%s:%d)\n", #expr, __FILE__, __LINE__);               \
            ++failures;                                                                            \
        }                                                                                          \
    } while (0)

bool SameSample(const ReferenceSample2D& a, const ReferenceSample2D& b) {
    return a.x == b.x && a.y == b.y;
}

// Every 2^m prefix of a (0,2)-sequence is a (0,m,2)-net: each of the 4^m
// sub-pixel cells contains exactly one sample. Owen scrambling is a digital
// scramble and preserves that property.
void CheckNet(int m, std::uint32_t pixelX, std::uint32_t pixelY) {
    const int cells = 1 << m;
    int hits[64] = {};
    for (int index = 0; index < cells * cells; ++index) {
        const ReferenceSample2D s = ReferenceCameraJitter(pixelX, pixelY, std::uint32_t(index), 1u);
        CHECK(s.x >= 0.0f && s.x < 1.0f);
        CHECK(s.y >= 0.0f && s.y < 1.0f);
        const int cx = int(s.x * float(cells));
        const int cy = int(s.y * float(cells));
        CHECK(cx >= 0 && cx < cells && cy >= 0 && cy < cells);
        ++hits[cy * cells + cx];
    }
    for (int i = 0; i < cells * cells; ++i)
        CHECK(hits[i] == 1);
}

int Run() {
    // Same arguments produce the same sample: the film's sample count cannot
    // influence a sample that a progressive update already accumulated.
    CHECK(SameSample(ReferenceCameraJitter(37u, 91u, 5u, 1u),
                     ReferenceCameraJitter(37u, 91u, 5u, 1u)));

    // Neighbouring pixels get independent scrambles.
    for (std::uint32_t py = 0; py < 16u; ++py)
        for (std::uint32_t px = 0; px < 16u; ++px) {
            const ReferenceSample2D a = ReferenceCameraJitter(px, py, 0u, 1u);
            for (std::uint32_t qy = 0; qy < 16u; ++qy)
                for (std::uint32_t qx = 0; qx < 16u; ++qx) {
                    if (px == qx && py == qy)
                        continue;
                    CHECK(!SameSample(a, ReferenceCameraJitter(qx, qy, 0u, 1u)));
                }
        }

    // Seed and pixel both change the point set.
    bool seedDiffers = false, pixelDiffers = false;
    for (std::uint32_t index = 0; index < 16u; ++index) {
        const ReferenceSample2D a = ReferenceCameraJitter(4u, 7u, index, 1u);
        seedDiffers |= !SameSample(a, ReferenceCameraJitter(4u, 7u, index, 2u));
        pixelDiffers |= !SameSample(a, ReferenceCameraJitter(5u, 7u, index, 1u));
    }
    CHECK(seedDiffers);
    CHECK(pixelDiffers);

    // Digital nets at 16 and 64 samples, on several pixels.
    CheckNet(2, 0u, 0u);
    CheckNet(2, 37u, 91u);
    CheckNet(3, 0u, 0u);
    CheckNet(3, 103u, 17u);

    // Range over a larger index window: no sample may sit on the pixel border.
    for (std::uint32_t index = 0; index < 256u; ++index) {
        const ReferenceSample2D s = ReferenceCameraJitter(11u, 23u, index, 9u);
        CHECK(s.x >= 0.0f && s.x < 1.0f);
        CHECK(s.y >= 0.0f && s.y < 1.0f);
    }

    // Unbiased: the 64-sample mean stays near the pixel centre.
    double sumX = 0.0, sumY = 0.0;
    for (std::uint32_t index = 0; index < 64u; ++index) {
        const ReferenceSample2D s = ReferenceCameraJitter(11u, 23u, index, 9u);
        sumX += s.x;
        sumY += s.y;
    }
    CHECK(std::abs(sumX / 64.0 - 0.5) < 0.1);
    CHECK(std::abs(sumY / 64.0 - 0.5) < 0.1);

    // Each bounce dimension stratifies every power-of-two prefix, including
    // the start of a new scramble block. Deep-path fallback stays in [0,1).
    for (unsigned depth = 0; depth < 6; ++depth) {
        for (unsigned slot = 0; slot < 9; ++slot) {
            for (unsigned block = 0; block < 2; ++block) {
                bool seen[256]{};
                for (unsigned i = 0; i < 256; ++i) {
                    ReferencePath path{3017u, block * 65536u + i};
                    float value = ReferencePathSample(path, depth, slot);
                    CHECK(value >= 0.f && value < 1.f);
                    unsigned bin = unsigned(value * 256);
                    CHECK(bin < 256 && !seen[bin]);
                    if (bin < 256)
                        seen[bin] = true;
                }
            }
        }
    }
    const float tail = ReferencePathSample({3017u, 19u}, 12, 8);
    CHECK(tail >= 0.f && tail < 1.f);
    if (failures) {
        std::fprintf(stderr, "rt_sampler_test failed: %d checks\n", failures);
        return 1;
    }
    std::printf("rt_sampler_test passed (16-point and 64-point digital nets)\n");
    return 0;
}

} // namespace

int main() {
    return Run();
}
