#include "mikudancestudio/graphics/system_info.hpp"
#include "mikudancestudio/rhi.hpp"
#include "system_info_internal.hpp"
#include "resource_registry.hpp"
#include <cstdio>
#include <string>

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::graphics::detail;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_internal: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

} // namespace

int main() {
    std::string reason;
    auto device = mikudancestudio::rhi::CreateNullDevice();
    if (!device)
        return Fail(__LINE__, "CreateNullDevice");

    auto snapshot = detail::BuildSystemInfoSnapshot(*device, "Null");
    CHECK(snapshot.deviceType == GraphicsDeviceType::Null);
    CHECK(snapshot.adapterName == "Null");
    CHECK(snapshot.limits.maxColorAttachments == device->ShaderFeatures().maxColorAttachments);
    CHECK(snapshot.limits.constantBufferAlignment == device->ShaderFeatures().constantAlignment);
    CHECK(snapshot.maxDrawsPerFrame == device->ModelFeatures().maxDraws);
    CHECK(snapshot.features.compute == device->Features().compute);
    CHECK(snapshot.usesLoadStoreActions);
    CHECK(!snapshot.usesReversedZBuffer);

    const auto color = snapshot.QueryFormat(GraphicsFormat::Rgba8Unorm, FormatUsage::Render);
    CHECK(color.known);
    CHECK(color.render);
    CHECK(!color.sample);
    CHECK(color.sampleCounts == 15);

    const auto sampled = snapshot.QueryFormat(GraphicsFormat::Rgba8Unorm, FormatUsage::Sample);
    CHECK(sampled.known);
    CHECK(sampled.sample);
    CHECK(!sampled.render);

    CHECK(snapshot.QueryMsaaSamples(GraphicsFormat::Rgba8Unorm) == 8);
    CHECK(snapshot.SupportsMsaa(GraphicsFormat::Rgba8Unorm, 4));
    CHECK(!snapshot.SupportsMsaa(GraphicsFormat::Rgba8Unorm, 3));

    const auto depth = snapshot.QueryFormat(GraphicsFormat::Depth24Stencil8, FormatUsage::Render);
    CHECK(depth.known);
    CHECK(depth.render);
    CHECK(!depth.sample);

    detail::InstallSystemInfoSnapshot(snapshot);
    CHECK(SystemInfo::Current().deviceType == GraphicsDeviceType::Null);
    CHECK(SystemInfo::Current().adapterName == "Null");

    ResourceRegistry registry;
    TextureDesc srgb;
    srgb.width = 2;
    srgb.height = 2;
    srgb.format = GraphicsFormat::Rgba8Srgb;
    srgb.mips = TextureMipPolicy::GenerateLinear;
    const std::uint8_t checker[16] = {0, 0, 0, 255, 255, 255, 255, 255,
                                      0, 0, 0, 255, 255, 255, 255, 255};
    CHECK(registry.AddTexture(TextureHandle{900}, srgb, {checker, sizeof(checker)}, reason));
    const auto* texture = registry.FindTexture(TextureHandle{900});
    CHECK(texture && texture->levels.size() == 2 && texture->levels[1].size() == 4);
    CHECK(texture->levels[1][0] >= 185 && texture->levels[1][0] <= 190);
    CHECK(texture->levels[1][3] == 255);

    ResourceRegistry segment;
    segment.CopyAssetsFrom(registry);
    const auto* copied = segment.FindTexture(TextureHandle{900});
    CHECK(copied && copied->levels.size() == texture->levels.size());
    for (std::size_t i = 0; i < copied->levels.size(); ++i) {
        CHECK(copied->levels[i].Sealed());
        CHECK(copied->levels[i].data() == texture->levels[i].data());
    }

    std::printf("graphics_api_internal passed\n");
    return 0;
}
