// Self-test for tests/support/ray_pass_fixture.hpp.
//
// It proves the fixture itself works without any Ray pass: the ratio rules,
// the Null harness (targets, passes, compile, submit, named readback) and the
// three comparators. Pixel tests build on the same helpers, so a regression
// here would silently weaken every Ray pass test.
#include "ray_pass_fixture.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;
using namespace ray_acceptance;

namespace {

int Fail(int line, const char* what) {
    std::printf("ray_pass_fixture_self_test: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

// Graph failures carry a reason string; print it instead of only the line.
int FailReason(int line, const char* what, const std::string& reason) {
    std::printf("ray_pass_fixture_self_test: line %d: %s (%s)\n", line, what, reason.c_str());
    return line;
}

class ClearPass final : public RenderGraphPass {
public:
    ClearPass(RenderGraphTextureHandle target, Color color) : target_(target), color_(color) {}

    void Setup(RenderGraphPassBuilder& builder) override {
        builder.SetName("clear");
        builder.UseColorBuffer(target_, 0, LoadOp::Clear, StoreOp::Store, color_);
    }

    void Execute(RenderGraphContext&) override {}

private:
    RenderGraphTextureHandle target_;
    Color color_;
};

// Reads one graph texture and clears a second target, so the frame has a real
// dependency edge instead of two independent passes.
class DependentClearPass final : public RenderGraphPass {
public:
    DependentClearPass(RenderGraphTextureHandle read, RenderGraphTextureHandle write, Color color)
        : read_(read), write_(write), color_(color) {}

    void Setup(RenderGraphPassBuilder& builder) override {
        builder.SetName("dependent-clear");
        builder.ReadTexture(read_);
        builder.UseColorBuffer(write_, 0, LoadOp::Clear, StoreOp::Store, color_);
    }

    void Execute(RenderGraphContext&) override {}

private:
    RenderGraphTextureHandle read_;
    RenderGraphTextureHandle write_;
    Color color_;
};

// Device under test: Null by default so the fixture gate runs without a GPU.
// MDS_RAY_TEST_DEVICE=vulkan runs the same assertions on a real device and
// returns 77 when that device is unavailable.
GraphicsDeviceType DeviceUnderTest() {
    const char* requested = std::getenv("MDS_RAY_TEST_DEVICE");
    return requested && std::string(requested) == "vulkan" ? GraphicsDeviceType::Vulkan
                                                           : GraphicsDeviceType::Null;
}

RenderTargetReadback Image(std::uint32_t width, std::uint32_t height, GraphicsFormat format,
                           std::vector<std::uint8_t> bytes) {
    RenderTargetReadback image;
    image.width = width;
    image.height = height;
    image.format = format;
    image.bytes = std::move(bytes);
    return image;
}

// UNORM8 clear of (0.25, 0.5, 1.0, 1.0). Only the 0.5 channel is an exact
// half-way tie (127.5) and may round to 127 or 128. 0.25 must be exactly 64
// (63.75 rounds to 64), 1.0 and alpha must be exactly 255. W292/T-008: no
// tolerance on the 0.25 channel and any difference of two or more fails.
bool ClearReadbackAccepted(std::uint8_t red, std::uint8_t green, std::uint8_t blue,
                           std::uint8_t alpha) {
    return red == 64 && (green == 127 || green == 128) && blue == 255 && alpha == 255;
}

int CheckExtentRules() {
    // Truncation, then a one-texel clamp: the Ray downscaler rule.
    CHECK(RayScaledExtent(1600, 0.5f) == 800);
    CHECK(RayScaledExtent(980, 0.5f) == 490);
    CHECK(RayScaledExtent(801, 0.5f) == 400);
    CHECK(RayScaledExtent(491, 0.5f) == 245);
    CHECK(RayScaledExtent(3, 0.03125f) == 1);
    CHECK(RayScaledExtent(0, 0.5f) == 0);
    CHECK(RayScaledExtent(100, 0.0f) == 0);
    CHECK(RayScaledExtent(100, -1.0f) == 0);

    RayTargetSpec spec;
    spec.name = "bloom-1st";
    spec.format = GraphicsFormat::Rgba16Float;
    spec.widthRatio = 0.5f;
    spec.heightRatio = 0.5f;
    std::string reason;
    const auto description = RayTargetDesc(spec, 1600, 980, reason);
    CHECK(description.width == 800 && description.height == 490);
    CHECK(description.format == GraphicsFormat::Rgba16Float);
    CHECK(description.mips == 1 && description.layers == 1 && description.samples == 1);
    const auto access = description.access;
    CHECK((access & std::uint32_t(TextureAccess::ColorAttachment)) != 0);
    CHECK((access & std::uint32_t(TextureAccess::Sampled)) != 0);
    CHECK((access & std::uint32_t(TextureAccess::CopySource)) != 0);

    RayTargetSpec bad = spec;
    bad.widthRatio = 0.0f;
    const auto rejected = RayTargetDesc(bad, 1600, 980, reason);
    CHECK(!rejected.width && reason == "ray_target_invalid_extent:bloom-1st");
    return 0;
}

int CheckHalfMath() {
    CHECK(RayHalfToFloat(RayFloatToHalf(2.0f)) == 2.0f);
    CHECK(RayHalfToFloat(RayFloatToHalf(0.5f)) == 0.5f);
    CHECK(RayHalfToFloat(RayFloatToHalf(-0.125f)) == -0.125f);
    CHECK(RayFloatToHalf(2.0f) == 0x4000);
    CHECK(RayFloatToHalf(0.5f) == 0x3800);
    CHECK(RayFloatToHalf(1.0f) == 0x3c00);
    CHECK(RayFloatToHalf(0.0f) == 0x0000);
    CHECK(RayHalfUlpDistance(0x3800, 0x3801) == 1);
    CHECK(RayHalfUlpDistance(0x3800, 0x3802) == 2);
    CHECK(RayHalfUlpDistance(0x3800, 0x3800) == 0);
    CHECK(RayHalfUlpDistance(0x0000, 0x8000) == 0); // +0 and -0 are the same value
    CHECK(RayHalfIsNan(0x7e00) && !RayHalfIsNan(0x7c00));
    CHECK(RayHalfIsInf(0x7c00) && RayHalfIsInf(0xfc00) && !RayHalfIsInf(0x7e00));
    return 0;
}

int CheckComparators() {
    // RGBA8: two pixels, known bytes.
    auto reference = Image(2, 1, GraphicsFormat::Rgba8Unorm, {10, 20, 30, 255, 40, 50, 60, 255});
    auto same = reference;
    CHECK(RayCompareExact(reference, same).Exact());

    auto oneStep = reference;
    oneStep.bytes[0] = 11;
    CHECK(!RayCompareExact(reference, oneStep).Exact());
    CHECK(RayCompareSteps(reference, oneStep, 1).Accepted());
    CHECK(RayCompareSteps(reference, oneStep, 1).mismatchingElements == 1);
    CHECK(!RayCompareSteps(reference, oneStep, 0).Accepted());

    auto threeSteps = reference;
    threeSteps.bytes[0] = 13;
    const auto outside = RayCompareSteps(reference, threeSteps, 2);
    CHECK(!outside.Accepted());
    CHECK(outside.outsideTolerance == 1 && outside.maximum == 3);
    CHECK(outside.firstMismatch == 0);

    // Alpha keeps its exact byte contract, as in self_shadow_compare.hpp.
    auto alpha = reference;
    alpha.bytes[3] = 254;
    const auto alphaDiff = RayCompareSteps(reference, alpha, 4);
    CHECK(!alphaDiff.Accepted() && alphaDiff.alphaMismatch);

    // RGBA16F: one half ULP is inside the contract, two is not.
    auto halfReference =
        Image(1, 1, GraphicsFormat::Rgba16Float, {0x00, 0x38, 0x00, 0x38, 0x00, 0x38, 0x00, 0x3c});
    auto halfOne = halfReference;
    halfOne.bytes[0] = 0x01; // 0x3801: one step above 0x3800
    CHECK(RayCompareHalfUlp(halfReference, halfOne).Accepted());
    CHECK(RayCompareHalfUlp(halfReference, halfOne).maximum == 1);
    CHECK(!RayCompareExact(halfReference, halfOne).Exact());
    auto halfTwo = halfReference;
    halfTwo.bytes[0] = 0x02;
    CHECK(!RayCompareHalfUlp(halfReference, halfTwo).Accepted());
    CHECK(RayCompareHalfUlp(halfReference, halfTwo).maximum == 2);

    // NaN and infinity never compare numerically.
    auto nanImage = halfReference;
    nanImage.bytes[0] = 0x00;
    nanImage.bytes[1] = 0x7e; // 0x7e00 quiet NaN
    const auto nanDiff = RayCompareHalfUlp(halfReference, nanImage);
    CHECK(!nanDiff.Accepted() && nanDiff.nonFiniteMismatches == 1);
    auto positiveInf = halfReference;
    positiveInf.bytes[0] = 0x00;
    positiveInf.bytes[1] = 0x7c;
    auto negativeInf = positiveInf;
    negativeInf.bytes[1] = 0xfc;
    CHECK(RayCompareHalfUlp(positiveInf, positiveInf).Accepted());
    CHECK(!RayCompareHalfUlp(positiveInf, negativeInf).Accepted());
    CHECK(RayNonFiniteElements(nanImage).size() == 1 && RayNonFiniteElements(nanImage)[0] == 0);
    CHECK(RayNonFiniteElements(halfReference).empty());

    // Shape and format mismatches are programming errors, not tolerances.
    bool threw = false;
    try {
        RayCompareExact(reference, Image(1, 1, GraphicsFormat::Rgba8Unorm, {0, 0, 0, 0}));
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    threw = false;
    try {
        RayCompareExact(reference, halfReference);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    return 0;
}

RenderTargetReadback Float32Image(std::vector<std::uint32_t> bits) {
    std::vector<std::uint8_t> bytes(bits.size() * 4);
    std::memcpy(bytes.data(), bits.data(), bytes.size());
    return Image(static_cast<std::uint32_t>(bits.size()), 1, GraphicsFormat::R32Float,
                 std::move(bytes));
}

// R32F is the trusted Wine/A-B channel (wined3d and DXVK read it bit
// identically), so it compares in binary32 ULP, never in half steps or bytes.
int CheckBinary32Comparators() {
    const auto one = Float32Image({0x3f800000u});
    const auto same = Float32Image({0x3f800000u});
    CHECK(RayCompareExact(one, same).Exact());
    CHECK(RayCompareUlp(one, same).Exact());

    const auto oneUlp = Float32Image({0x3f800001u});
    CHECK(!RayCompareExact(one, oneUlp).Exact());
    const auto oneUlpResult = RayCompareUlp(one, oneUlp);
    CHECK(oneUlpResult.Accepted() && oneUlpResult.maximum == 1);
    CHECK(!RayCompareUlp(one, oneUlp, 0).Accepted());

    const auto threeUlp = Float32Image({0x3f800003u});
    const auto threeUlpResult = RayCompareUlp(one, threeUlp);
    CHECK(!threeUlpResult.Accepted() && threeUlpResult.maximum == 3);
    CHECK(threeUlpResult.outsideTolerance == 1 && threeUlpResult.firstMismatch == 0);

    // Signed zero is the same value: exact differs, ULP does not.
    const auto positiveZero = Float32Image({0x00000000u});
    const auto negativeZero = Float32Image({0x80000000u});
    const auto zeroResult = RayCompareUlp(positiveZero, negativeZero);
    CHECK(zeroResult.Accepted() && zeroResult.maximum == 0);
    CHECK(!RayCompareExact(positiveZero, negativeZero).Exact());

    // NaN and infinity never compare numerically, even against themselves.
    const auto nan = Float32Image({0x7fc00000u});
    const auto nanResult = RayCompareUlp(one, nan);
    CHECK(!nanResult.Accepted() && nanResult.nonFiniteMismatches == 1);
    // Identical NaN is acceptable (the mask matches); a different class or
    // payload is not, because a NaN never takes part in a numeric comparison.
    CHECK(RayCompareUlp(nan, nan).Accepted());
    CHECK(!RayCompareUlp(nan, Float32Image({0x7fc00001u})).Accepted());
    const auto positiveInf = Float32Image({0x7f800000u});
    const auto negativeInf = Float32Image({0xff800000u});
    CHECK(RayCompareUlp(positiveInf, positiveInf).Accepted());
    CHECK(!RayCompareUlp(positiveInf, negativeInf).Accepted());
    CHECK(RayNonFiniteElements(nan).size() == 1);
    CHECK(RayNonFiniteElements(one).empty());

    // Mode/format mismatches are programming errors.
    for (int mode = 0; mode < 3; ++mode) {
        bool threw = false;
        try {
            if (mode == 0)
                RayCompareSteps(one, one, 1);
            else if (mode == 1)
                RayCompareHalfUlp(one, one, 1);
            else
                RayCompareUlp(Image(1, 1, GraphicsFormat::Rgba8Unorm, {0, 0, 0, 0}),
                              Image(1, 1, GraphicsFormat::Rgba8Unorm, {0, 0, 0, 0}));
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
    }

    // Rg8Unorm is two one-byte channels (Ray's A8L8): four bytes for two
    // texels, not eight. One code step still passes.
    auto rgReference = Image(2, 1, GraphicsFormat::Rg8Unorm, {10, 20, 30, 40});
    auto rgStep = rgReference;
    rgStep.bytes[0] = 11;
    CHECK(RayCompareSteps(rgReference, rgStep, 1).Accepted());
    CHECK(RayCompareSteps(rgReference, rgStep, 0).outsideTolerance == 1);
    return 0;
}

int CheckStructureHarness(GraphicsDeviceType deviceType) {
    // Culling off: the half and scratch targets are still written so their
    // readback is meaningful even though the RGBA8 target is the final output.
    RenderGraphOptions options;
    options.allowPassCulling = false;
    RayPassHarness harness(deviceType, 8, 4, options);
    if (!harness.Ready()) {
        std::printf("ray_pass_fixture_self_test skipped: %s\n", harness.Reason().c_str());
        return 77;
    }
    CHECK(harness.DeviceType() == deviceType);

    std::string reason;
    CHECK(harness.Begin(reason));

    RayTargetSpec color;
    color.name = "color";
    color.format = GraphicsFormat::Rgba8Unorm;
    const auto colorHandle = harness.AddTarget(color, reason);
    CHECK(colorHandle);
    CHECK(harness.Description("color"));

    RayTargetSpec half;
    half.name = "half";
    half.format = GraphicsFormat::Rgba16Float;
    half.widthRatio = 0.5f;
    half.heightRatio = 0.5f;
    const auto halfHandle = harness.AddTarget(half, reason);
    CHECK(halfHandle);
    CHECK(harness.Description("half")->width == 4 && harness.Description("half")->height == 2);

    RayTargetSpec transient;
    transient.name = "scratch";
    transient.persistent = false;
    const auto scratch = harness.AddTarget(transient, reason);
    CHECK(scratch);
    CHECK(!harness.ExportedHandle("scratch"));

    const auto clear = Color{0.25f, 0.5f, 1.0f, 1.0f};
    harness.Graph().AddPass<ClearPass>("clear-color", colorHandle, clear);
    harness.Graph().AddPass<ClearPass>("clear-half", halfHandle, Color{2.0f, 0.5f, 0.0f, 1.0f});
    harness.Graph().AddPass<DependentClearPass>("dependent", colorHandle, scratch,
                                                Color{0.0f, 0.0f, 0.0f, 1.0f});
    if (!harness.CompileAndSubmit(colorHandle, reason))
        return FailReason(__LINE__, "CompileAndSubmit", reason);
    CHECK(harness.Stats().declaredPasses == 3);
    CHECK(harness.Stats().compiledPasses == 3);
    CHECK(harness.Stats().culledPasses == 0);

    RenderTargetReadback readback;
    CHECK(harness.Read("color", readback, reason));
    CHECK(readback.width == 8 && readback.height == 4);
    CHECK(readback.format == GraphicsFormat::Rgba8Unorm);
    CHECK(readback.bytes.size() == 8 * 4 * 4);
    // Null fills a clear-only image with the clear value (packed little-endian
    // RGBA). The clear is (0.25, 0.5, 1.0, 1.0): in UNORM8 only the 0.5 channel
    // is an exact half-way tie (127.5) and may resolve to 127 or 128. The 0.25
    // channel stays exact at 64, and 1.0/alpha stay exact at 255.
    CHECK(ClearReadbackAccepted(64, 127, 255, 255));
    CHECK(ClearReadbackAccepted(64, 128, 255, 255));
    CHECK(!ClearReadbackAccepted(63, 127, 255, 255)); // 0.25 exact: 63 fails
    CHECK(!ClearReadbackAccepted(65, 127, 255, 255));
    CHECK(!ClearReadbackAccepted(62, 127, 255, 255)); // difference of 2 fails
    CHECK(!ClearReadbackAccepted(64, 126, 255, 255)); // 0.5 tie: only 127/128
    CHECK(!ClearReadbackAccepted(64, 129, 255, 255));
    CHECK(!ClearReadbackAccepted(64, 125, 255, 255)); // difference of 2 fails
    CHECK(!ClearReadbackAccepted(64, 130, 255, 255));
    CHECK(!ClearReadbackAccepted(64, 127, 254, 255)); // 1.0 / alpha exact
    CHECK(!ClearReadbackAccepted(64, 127, 255, 254));
    const auto& clearBytes = readback.bytes;
    const bool clearOk =
        ClearReadbackAccepted(clearBytes[0], clearBytes[1], clearBytes[2], clearBytes[3]);
    if (!clearOk) {
        std::printf("clear readback: %u %u %u %u\n", clearBytes[0], clearBytes[1], clearBytes[2],
                    clearBytes[3]);
    }
    CHECK(clearOk);
    CHECK(clearBytes[4] == 64);

    RenderTargetReadback halfReadback;
    CHECK(harness.Read("half", halfReadback, reason));
    CHECK(halfReadback.width == 4 && halfReadback.height == 2);
    CHECK(halfReadback.format == GraphicsFormat::Rgba16Float);
    CHECK(halfReadback.bytes.size() == 4 * 2 * 8);
    std::uint16_t red = 0, green = 0, blue = 0, alpha = 0;
    std::memcpy(&red, halfReadback.bytes.data(), 2);
    std::memcpy(&green, halfReadback.bytes.data() + 2, 2);
    std::memcpy(&blue, halfReadback.bytes.data() + 4, 2);
    std::memcpy(&alpha, halfReadback.bytes.data() + 6, 2);
    CHECK(RayHalfToFloat(red) == 2.0f);
    CHECK(RayHalfToFloat(green) == 0.5f);
    CHECK(RayHalfToFloat(blue) == 0.0f);
    CHECK(RayHalfToFloat(alpha) == 1.0f);

    // A transient target cannot be read: the public API only exports
    // persistent/imported textures.
    RenderTargetReadback scratchReadback;
    CHECK(!harness.Read("scratch", scratchReadback, reason));
    CHECK(reason.find("ray_target_not_exportable") == 0);
    CHECK(!harness.Read("missing", scratchReadback, reason));
    CHECK(reason == "ray_unknown_target:missing");
    return 0;
}

// The graph contract: a frame's final output must be RGBA8. A 16F chain is
// not a legal final output and must be rejected at compile time, which is why
// Ray chains end with a tone-map/backbuffer pass.
int CheckFinalOutputMustBeRgba8(GraphicsDeviceType deviceType) {
    RayPassHarness harness(deviceType, 8, 4);
    if (!harness.Ready()) {
        std::printf("ray_pass_fixture_self_test skipped: %s\n", harness.Reason().c_str());
        return 77;
    }
    std::string reason;
    CHECK(harness.Begin(reason));
    RayTargetSpec half;
    half.name = "half-final";
    half.format = GraphicsFormat::Rgba16Float;
    const auto halfHandle = harness.AddTarget(half, reason);
    CHECK(halfHandle);
    harness.Graph().AddPass<ClearPass>("clear-half", halfHandle, Color{1.0f, 0.0f, 0.0f, 1.0f});
    CHECK(!harness.CompileAndSubmit(halfHandle, reason));
    CHECK(reason.find("invalid_final_color") != std::string::npos);
    return 0;
}

int CheckMultipleHostsCoexist(GraphicsDeviceType deviceType) {
    {
        RayPassHarness first(deviceType, 4, 4);
        CHECK(first.Ready());
        // Multiple hosts coexist in the same process; each harness binds its
        // own host cleanly without colliding on a global singleton.
        RayPassHarness second(deviceType, 4, 4);
        CHECK(second.Ready());
    }
    RayPassHarness third(deviceType, 4, 4);
    CHECK(third.Ready());
    return 0;
}

} // namespace

int main() {
    if (const auto result = CheckExtentRules())
        return result;
    if (const auto result = CheckHalfMath())
        return result;
    if (const auto result = CheckComparators())
        return result;
    if (const auto result = CheckBinary32Comparators())
        return result;
    const auto deviceType = DeviceUnderTest();
    if (const auto result = CheckStructureHarness(deviceType))
        return result;
    if (const auto result = CheckFinalOutputMustBeRgba8(deviceType))
        return result;
    if (const auto result = CheckMultipleHostsCoexist(deviceType))
        return result;
    std::puts("ray_pass_fixture_self_test passed");
    return 0;
}
