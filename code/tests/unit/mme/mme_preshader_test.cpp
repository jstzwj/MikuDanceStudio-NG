#include "mme_runtime_test_support.hpp"
#include "../../../src/render/mme/preshader.hpp"

using namespace mme_test;
int main() try {
    // One binary32 addition would lose the camera offset at this magnitude.
    const auto fx = Definition(R"(
        float4x4 camera;
        float3 sun;
        float4x4 receiver(float4x4 m, float3 light) {
            float d = (16777216.0 + m[3].x) - 16777216.0;
            float3 axis;
            if (any(light)) { axis = normalize(light); }
            else { axis = float3(1,0,0); }
            m[3] = float4(d, axis);
            return m;
        }
        static float4x4 transform = receiver(camera, sun);
        static float4x4 chained = mul(camera, transform);
        static float4x4 ordinary = camera * sin(sun.x);
        static const float4x4 constantValue = float4x4(1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1);
        float4 pixel() : COLOR0 { return transform[0] + chained[1] + ordinary[2] + constantValue[3]; }
    )");
    const auto& program = fx->metadata;
    MmeLegacyPacking packing;
    std::string reason;
    Check(MmeLegacyPack(program, packing, reason), reason);
    auto plan = detail::CompileMatrixPreshader(program, packing);
    Check(plan && plan->outputs.size() == 2, "two live uniform matrices");
    std::vector<unsigned> promoted;
    for (const auto& out : plan->outputs)
        promoted.push_back(out.variable);
    MmeLegacyPacking augmented;
    Check(MmeLegacyPack(program, augmented, reason, promoted), reason);
    Check(augmented.bytes == packing.bytes + 128 &&
              augmented.declarations.find("ordinary=camera * sin") != std::string::npos &&
              augmented.constants.find("mdsLegacyMatrix_constantValue") == std::string::npos,
          "unsupported expressions and compile-time constants keep their shader initializers");
    std::vector<std::uint8_t> block(packing.bytes);
    const float identity[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::memcpy(block.data(), identity, sizeof(identity));
    const auto check = [&](float translation, float lightY, float expectedX, float expectedY) {
        std::memcpy(block.data() + 48, &translation, 4);
        std::memcpy(block.data() + 68, &lightY, 4);
        std::vector<float> result;
        plan->Evaluate(block, result);
        Check(result.size() == 32 && result[12] == translation && result[13] == expectedX &&
                  result[14] == expectedY && result[15] == 0,
              "evaluate from current input words");
        Check(result[28] == 2 * translation && result[29] == expectedX && result[30] == expectedY,
              "chained row-major matrix product keeps intermediate precision");
    };
    check(1, 0, 1, 0);
    check(3, -2, 0, -1);
    check(1, 0, 1, 0);
    bool rejected = false;
    try {
        std::vector<float> unused;
        plan->Evaluate({}, unused);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    Check(rejected, "reject an incomplete input snapshot");
    Check(!MmeLegacyPack(program, augmented, reason, {promoted[0], promoted[0]}),
          "reject duplicate matrix slots");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
