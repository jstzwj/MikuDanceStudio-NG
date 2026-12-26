#include "mikudancestudio/rhi_frame_passes.hpp"
#include "mikudancestudio/rhi_post_process.hpp"
#include "material_sampling_fixture.hpp"
#include <cstdio>
#include <limits>
using namespace mikudancestudio::rhi;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                   \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)
int main() {
    BuiltinShadowState invalidShadow;
    invalidShadow.mode = BuiltinShadowMode::Material;
    invalidShadow.accessory = true;
    invalidShadow.lightingWorld[0] = std::numeric_limits<float>::infinity();
    CHECK(!ValidBuiltinShadowState(invalidShadow));
    invalidShadow.lightingWorld[0] = 1;
    invalidShadow.textureAdd[0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!ValidBuiltinShadowState(invalidShadow));
    RenderFrame f;
    const auto access =
        TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    {
        RenderFrame frame;
        frame.targets = {{1, {4, 2, TextureFormat::Rgba8, access}}};
        frame.finalColor = 1;
        frame.passes.emplace_back().copy = FrameCopy{{}, 1};
        auto& copy = *frame.passes[0].copy;
        CHECK(ValidateRenderFrame(frame).reason == "invalid_frame_copy_source");
        auto resident = std::make_shared<ResidentRgbaTexture>(ResidentRgbaTexture{{0, 1, 3}, 4, 2});
        copy.resident = resident;
        CHECK(ValidateRenderFrame(frame));
        copy.source = {1, 1};
        CHECK(ValidateRenderFrame(frame).reason == "invalid_frame_copy_source");
        copy.source = {0, 1};
        CHECK(ValidateRenderFrame(frame).reason == "invalid_frame_copy_source");
        copy.source = {};
        copy.shared = std::make_shared<SharedRgbaBuffer>(
            SharedRgbaBuffer{Backend::Vulkan, 4, 2, std::make_shared<int>(0)});
        CHECK(ValidateRenderFrame(frame).reason == "invalid_frame_copy_source");
        copy.resident.reset();
        CHECK(ValidateRenderFrame(frame));
        copy.shared.reset();
        copy.resident = resident;
        resident->texture = {};
        CHECK(ValidateRenderFrame(frame).reason == "invalid_frame_copy_source");
        resident->texture = {0, 1, 3};
        resident->height = 0;
        CHECK(ValidateRenderFrame(frame).reason == "invalid_frame_copy_source");
        resident->height = 3;
        CHECK(ValidateRenderFrame(frame).reason == "invalid_frame_copy_destination");
    }
    f.targets = {{1, {32, 32, TextureFormat::R32Float, access}},
                 {2, {64, 64, TextureFormat::Rgba8, access}},
                 {3,
                  {32, 32, TextureFormat::Depth24Stencil8,
                   std::uint32_t(TextureAccess::DepthStencilAttachment)}},
                 {4,
                  {64, 64, TextureFormat::Depth24Stencil8,
                   std::uint32_t(TextureAccess::DepthStencilAttachment)}}};
    FramePass shadow;
    shadow.color = FrameAttachment{1};
    shadow.depthStencil = FrameAttachment{3};
    FramePass main;
    main.color = FrameAttachment{2};
    main.depthStencil = FrameAttachment{4};
    main.sampled = {1};
    f.passes = {shadow, main};
    CHECK(ValidateRenderFrame(f));
    f.finalColor = 2;
    CHECK(ValidateRenderFrame(f));
    auto bad = f;
    bad.finalColor = 77;
    CHECK(ValidateRenderFrame(bad).reason == "invalid_final_color");
    bad = f;
    bad.finalColor = 1;
    CHECK(ValidateRenderFrame(bad).reason == "invalid_final_color");
    bad = f;
    bad.finalColor = 4;
    CHECK(ValidateRenderFrame(bad).reason == "invalid_final_color");
    bad = f;
    bad.passes[1].color->store = AttachmentStore::Discard;
    CHECK(ValidateRenderFrame(bad).reason == "invalid_final_color");
    bad = f;
    bad.targets[1].description.access = unsigned(TextureAccess::ColorAttachment);
    CHECK(ValidateRenderFrame(bad).reason == "invalid_final_color");
    bad = f;
    std::swap(bad.passes[0], bad.passes[1]);
    CHECK(ValidateRenderFrame(bad).reason == "sample_before_write");
    bad = f;
    bad.passes[0].sampled = {1};
    CHECK(ValidateRenderFrame(bad).reason == "attachment_feedback");
    bad = f;
    bad.passes[0].color->store = AttachmentStore::Discard;
    CHECK(ValidateRenderFrame(bad).reason == "sample_before_write");
    bad = f;
    bad.passes[1].depthStencil->target = 3;
    CHECK(ValidateRenderFrame(bad).reason == "attachment_size_mismatch");
    bad = f;
    bad.passes[1].sampled = {77};
    CHECK(ValidateRenderFrame(bad).reason == "unknown_frame_sample");
    bad = f;
    bad.targets.push_back(bad.targets[0]);
    CHECK(ValidateRenderFrame(bad).reason == "invalid_or_duplicate_frame_target");
    bad = f;
    bad.passes[0].color->load = AttachmentLoad::Load;
    CHECK(ValidateRenderFrame(bad).reason == "load_before_write");
    bad = f;
    bad.targets[0].description.layers = 2;
    CHECK(!ValidateRenderFrame(bad));
    CHECK(ValidateModelReplay(FlattenRenderFrame(f)));
    bad = f;
    bad.passes[0].color.reset();
    bad.passes[0].depthStencil.reset();
    CHECK(!ValidateModelReplay(FlattenRenderFrame(bad)));
    bad.passes[0].colors = {FrameAttachment{}};
    CHECK(!ValidateRenderFrame(bad));
    auto sampled = sampling_fixture::Fixture(0, SamplerFilter::Linear, 1, SamplerAddress::Clamp, 1,
                                             false, false);
    sampled.resources.pop_back(); // no immutable material upload
    sampled.targets.push_back({4, {17, 13, TextureFormat::Rgba8, access}});
    sampled.passes[0].color = FrameAttachment{4};
    sampled.passes[1].sampled = {4};
    auto& draw = sampled.passes[1].draws[0];
    draw.textures[0] = {};
    draw.targetTextures[0] = {4, 17, 13};
    CHECK(ValidateRenderFrame(sampled)); // normalized UV sampling permits different extents
    CHECK(ValidateModelReplay(FlattenRenderFrame(sampled)).reason ==
          "render_target_requires_frame");
    auto rejected = sampled;
    // A later pass must still check its draw against the published version.
    rejected.passes.push_back(sampled.passes[1]);
    ++rejected.passes.back().draws.front().vertices.version;
    const auto stale = ValidateRenderFrame(rejected);
    CHECK(stale.reason == "missing_or_stale_geometry" &&
          stale.sequence == rejected.resources.size() + 2);
    rejected = sampled;
    rejected.passes[1].draws[0].targetTextures[0].width = 18;
    CHECK(ValidateRenderFrame(rejected).reason == "invalid_or_undeclared_target_texture");
    rejected = sampled;
    rejected.passes[1].draws[0].textures[0] = {2, 1};
    CHECK(ValidateRenderFrame(rejected).reason == "invalid_target_texture_binding");
    rejected = sampled;
    rejected.passes[1].draws[0].pipeline.shader.srgbSample[0] = true;
    CHECK(!ValidateRenderFrame(rejected));
    rejected = sampled;
    rejected.passes[1].sampled.clear();
    CHECK(ValidateRenderFrame(rejected).reason == "invalid_or_undeclared_target_texture");
    rejected = sampled;
    std::swap(rejected.passes[0], rejected.passes[1]);
    CHECK(ValidateRenderFrame(rejected).reason == "sample_before_write");
    rejected = sampled;
    rejected.passes[0].color->store = AttachmentStore::Discard;
    CHECK(ValidateRenderFrame(rejected).reason == "sample_before_write");
    rejected = sampled;
    rejected.passes[1].sampled = {1};
    CHECK(ValidateRenderFrame(rejected).reason == "attachment_feedback");
    auto post = f;
    CHECK(AppendPostProcess(post, 2, 10, 17, 13));
    CHECK(post.finalColor == 10 && ValidateRenderFrame(post));
    auto ordered = post;
    for (auto& pass : ordered.passes)
        if (pass.color) {
            pass.colors.push_back(*pass.color);
            pass.color.reset();
        }
    CHECK(ValidateRenderFrame(ordered)); // identical single-output spelling, including shadow/copy
    CHECK(!AppendPostProcess(post, 10, 10, 17, 13));
    CHECK(!AppendPostProcess(post, 1, 11, 17, 13)); // R32 is not an RGBA color input
    CHECK(!AppendPostProcess(post, 10, 11, 0, 13));
    PostProcessState invalid{PostProcessMode::ColorTransform};
    invalid.uvRect = {2, 1, 0, 0};
    CHECK(!AppendPostProcess(post, 10, 11, 17, 13, invalid));
    CHECK(post.finalColor == 10 && post.passes.size() == f.passes.size() + 1);
    post.passes.back().draws[0].pipeline.raster.alphaBlend = true;
    CHECK(ValidateRenderFrame(post).reason == "invalid_postprocess_pipeline");
    auto history = sampled;
    history.passes.erase(history.passes.begin());
    CHECK(ValidateRenderFrame(history).reason == "sample_before_write");
    history.targets.back().history = ClearColor{0, 0, 0, 1};
    CHECK(ValidateRenderFrame(history));
    history.targets.back().history->red = -1;
    CHECK(ValidateRenderFrame(history).reason == "invalid_history_clear");
    history.targets.back().history = ClearColor{};
    history.targets.back().description.format = TextureFormat::R32Float;
    CHECK(ValidateRenderFrame(history).reason == "invalid_history_target");
    // Screen-space AO samples the previous half-float history before writing this frame.
    auto hdrHistory = f;
    hdrHistory.targets[0].description.format = TextureFormat::Rgba16Float;
    hdrHistory.targets[0].history = ClearColor{};
    std::swap(hdrHistory.passes[0], hdrHistory.passes[1]);
    CHECK(ValidateRenderFrame(hdrHistory));
    hdrHistory.targets[0].history->red = 65536.f;
    CHECK(ValidateRenderFrame(hdrHistory).reason == "invalid_history_clear");
    hdrHistory.targets[0].history = ClearColor{};
    hdrHistory.targets[0].description.access = unsigned(TextureAccess::ColorAttachment);
    CHECK(ValidateRenderFrame(hdrHistory).reason == "invalid_history_target");
    auto automatic = post;
    automatic.passes.back().draws[0].pipeline.raster.alphaBlend = false;
    CHECK(ApplyFrameMultisampling(automatic, 4) && ValidateRenderFrame(automatic));
    CHECK(automatic.finalColor == post.finalColor);
    CHECK(automatic.passes[0].color->target == 1 && !automatic.passes[0].color->resolve);
    CHECK(automatic.passes[1].color->resolve == 2);
    CHECK(automatic.passes.back().color->resolve == 10);
    const auto count = automatic.targets.size();
    CHECK(ApplyFrameMultisampling(automatic, 2).reason == "frame_already_multisampled");
    CHECK(automatic.targets.size() == count);
    CHECK(ApplyFrameMultisampling(automatic, 3).reason == "invalid_frame_sample_count");
    auto multisample = post;
    multisample.passes.back().draws[0].pipeline.raster.alphaBlend = false;
    auto msaa = multisample.targets[1];
    msaa.id = 90;
    msaa.description.samples = 4;
    msaa.description.access = unsigned(TextureAccess::ColorAttachment);
    multisample.targets.push_back(msaa);
    multisample.targets[3].description.samples = 4;
    multisample.passes[1].color->target = 90;
    multisample.passes[1].color->resolve = 2;
    CHECK(ValidateRenderFrame(multisample));
    auto invalidResolve = multisample;
    invalidResolve.passes[1].color->resolve = 1000;
    CHECK(ValidateRenderFrame(invalidResolve).reason == "unknown_frame_attachment");
    invalidResolve = multisample;
    invalidResolve.targets.back().description.width -= 1;
    CHECK(ValidateRenderFrame(invalidResolve).reason == "invalid_color_resolve");
    invalidResolve = multisample;
    invalidResolve.targets.back().description.format = TextureFormat::Rgba16Float;
    CHECK(ValidateRenderFrame(invalidResolve).reason == "invalid_color_resolve");
    invalidResolve = multisample;
    invalidResolve.passes[1].sampled.push_back(2);
    CHECK(ValidateRenderFrame(invalidResolve).reason == "attachment_feedback");
    std::puts(
        "frame graph: ordered dependencies, attachments, discard and unsupported ranges passed");
}
