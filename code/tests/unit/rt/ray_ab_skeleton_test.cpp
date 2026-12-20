// Minimal A/B skeleton: proves the `KIND ab` registration path works without
// depending on any Ray program.
//
// It renders the same frame through two independent devices/frames (the A and B
// sides of a pass-level A/B), compares them byte exactly, and then runs a
// negative control that must be rejected. The real pass-level A/B tests will
// replace the clear passes with the production chain but keep this shape:
// two runs, one comparator, a report, and 77 when the device is unavailable.
#include "ray_pass_fixture.hpp"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace mikudancestudio::graphics;
using namespace ray_acceptance;

namespace {

int Fail(int line, const char* what) {
    std::printf("ray_ab_skeleton: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

GraphicsDeviceType DeviceUnderTest() {
    const char* requested = std::getenv("MDS_RAY_TEST_DEVICE");
    return requested && std::string(requested) == "vulkan" ? GraphicsDeviceType::Vulkan
                                                           : GraphicsDeviceType::Null;
}

class ClearPass final : public RenderGraphPass {
public:
    ClearPass(RenderGraphTextureHandle target, Color color) : target_(target), color_(color) {}

    void Setup(RenderGraphPassBuilder& builder) override {
        builder.SetName("ab-clear");
        builder.UseColorBuffer(target_, 0, LoadOp::Clear, StoreOp::Store, color_);
    }

    void Execute(RenderGraphContext&) override {}

private:
    RenderGraphTextureHandle target_;
    Color color_;
};

// One side of the A/B: a fresh device and frame, because one device submits one
// frame in this runtime.
enum class RunResult {
    Ok,
    NoDevice,
    Failed
};

RunResult RenderSide(GraphicsDeviceType deviceType, Color color, RenderTargetReadback& readback,
                     std::string& reason) {
    RayPassHarness harness(deviceType, 8, 8);
    if (!harness.Ready()) {
        reason = harness.Reason();
        return RunResult::NoDevice;
    }
    RayTargetSpec target;
    target.name = "ab-color";
    if (!harness.Begin(reason))
        return RunResult::Failed;
    const auto handle = harness.AddTarget(target, reason);
    if (!handle)
        return RunResult::Failed;
    harness.Graph().AddPass<ClearPass>("ab-clear", handle, color);
    if (!harness.CompileAndSubmit(handle, reason))
        return RunResult::Failed;
    if (!harness.Read("ab-color", readback, reason))
        return RunResult::Failed;
    return RunResult::Ok;
}

void PrintReport(const char* label, const RayDifference& difference, bool accepted) {
    std::printf("ray_ab_skeleton %s: accepted=%d %s\n", label, accepted ? 1 : 0,
                difference.Summary().c_str());
}

} // namespace

int main() {
    const auto deviceType = DeviceUnderTest();
    const auto color = Color{0.25f, 0.5f, 1.0f, 1.0f};
    std::string reason;

    RenderTargetReadback reference;
    const auto first = RenderSide(deviceType, color, reference, reason);
    if (first == RunResult::NoDevice) {
        std::printf("ray_ab_skeleton skipped: %s\n", reason.c_str());
        return 77;
    }
    if (first != RunResult::Ok)
        return Fail(__LINE__, reason.c_str());
    CHECK(reference.width == 8 && reference.height == 8);
    CHECK(reference.format == GraphicsFormat::Rgba8Unorm);

    RenderTargetReadback candidate;
    const auto second = RenderSide(deviceType, color, candidate, reason);
    if (second == RunResult::NoDevice) {
        std::printf("ray_ab_skeleton skipped: %s\n", reason.c_str());
        return 77;
    }
    if (second != RunResult::Ok)
        return Fail(__LINE__, reason.c_str());

    // The A/B contract: the same input through two independent runs must be
    // byte identical, not merely within tolerance.
    const auto agreed = RayCompareExact(reference, candidate);
    PrintReport("same-input", agreed, agreed.Accepted());
    CHECK(agreed.Accepted());
    CHECK(agreed.Exact());
    CHECK(reference.bytes == candidate.bytes);

    // Negative control: a one-step change in a single channel must be caught,
    // so the skeleton cannot pass by comparing something that never differs.
    RenderTargetReadback differing;
    const auto third = RenderSide(deviceType, Color{0.25f, 0.5f, 1.0f, 0.75f}, differing, reason);
    if (third == RunResult::NoDevice)
        return 77;
    if (third != RunResult::Ok)
        return Fail(__LINE__, reason.c_str());
    const auto rejected = RayCompareExact(reference, differing);
    PrintReport("alpha-step", rejected, rejected.Accepted());
    CHECK(!rejected.Accepted());
    CHECK(rejected.alphaMismatch);
    CHECK(rejected.outsideTolerance == reference.width * reference.height);
    CHECK(rejected.firstMismatch == 3); // first texel, alpha channel
    CHECK(!RayCompareSteps(reference, differing, 4).Accepted());

    std::puts("ray_ab_skeleton passed");
    return 0;
}
