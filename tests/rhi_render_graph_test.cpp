#include "mikudancestudio/rhi_render_graph.hpp"
#include <cstdio>
#include <string>

using namespace mikudancestudio::rhi;

namespace {
int Fail(int line, const char* what) {
    std::printf("rhi_render_graph: line %d: %s\n", line, what);
    return line;
}
#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

FrameTarget Color(std::uint64_t id) {
    FrameTarget target;
    target.id = id;
    target.description.width = 8;
    target.description.height = 8;
    target.description.format = TextureFormat::Rgba8;
    target.description.access = std::uint32_t(TextureAccess::ColorAttachment) |
                                 std::uint32_t(TextureAccess::Sampled) |
                                 std::uint32_t(TextureAccess::CopySource);
    return target;
}

FramePass Pass(const char* name, std::uint64_t color, AttachmentLoad load,
               AttachmentStore store = AttachmentStore::Store) {
    FramePass pass;
    pass.name = name;
    pass.color = FrameAttachment{color, load, store};
    pass.color->clear = {0, 0, 0, 1};
    return pass;
}

bool Writes(const FrameGraphPlan& plan, std::size_t pass, std::uint64_t target) {
    if (pass >= plan.frame.passes.size())
        return false;
    const auto& p = plan.frame.passes[pass];
    if (p.color && p.color->target == target)
        return true;
    for (const auto& attachment : p.colors)
        if (attachment.target == target)
            return true;
    return p.depthStencil && p.depthStencil->target == target;
}
} // namespace

int main() {
    // Independent pass 1 is moved after pass 2 so the two writers of target 1
    // become adjacent and merge. Dependencies are never violated.
    RenderFrame frame;
    frame.targets = {Color(1), Color(2)};
    frame.finalColor = 1;
    frame.passes = {Pass("write1", 1, AttachmentLoad::Clear),
                    Pass("independent", 2, AttachmentLoad::Clear),
                    Pass("load1", 1, AttachmentLoad::Load)};
    CHECK(ValidateRenderFrame(frame));
    const auto original = frame;
    FrameGraphPlan plan;
    FrameGraphOptions options;
    CHECK(CompileRenderGraph(frame, options, plan));
    CHECK(plan.schedule.size() == plan.frame.passes.size());
    CHECK(plan.frame.passes.size() == 2);
    CHECK(Writes(plan, 0, 1) && Writes(plan, 1, 2));
    CHECK(plan.stats.inputPasses == 3 && plan.stats.outputPasses == 2);
    CHECK(plan.stats.mergedPasses == 1);
    CHECK(plan.stats.reorderedPasses >= 1);
    CHECK(plan.stats.edges == 1);
    CHECK(plan.edges[0].producer == 0 && plan.edges[0].consumer == 2 &&
          plan.edges[0].target == 1);
    CHECK(ValidateRenderFrame(plan.frame));

    // Empty passes are culled before validation, so an otherwise valid frame
    // can contain a dead recording artifact. Disabling the cull rejects it.
    auto withEmpty = frame;
    withEmpty.passes.push_back(FramePass{});
    FrameGraphPlan emptyPlan;
    options = {};
    CHECK(CompileRenderGraph(withEmpty, options, emptyPlan));
    CHECK(emptyPlan.stats.culledPasses == 1 && emptyPlan.frame.passes.size() == 2);
    options.cullEmptyPasses = false;
    CHECK(!CompileRenderGraph(withEmpty, options, emptyPlan));
    options = {};

    // Reordering can be disabled while dependencies still preserve order.
    FrameGraphPlan ordered;
    options.reorder = false;
    CHECK(CompileRenderGraph(frame, options, ordered));
    CHECK(ordered.stats.reorderedPasses == 0);
    CHECK(ordered.frame.passes.size() == 3);

    // RAW, WAR and WAW edges are all represented once.
    RenderFrame war;
    war.targets = {Color(1), Color(2)};
    war.finalColor = 2;
    war.passes = {Pass("write1", 1, AttachmentLoad::Clear),
                  Pass("sample1", 2, AttachmentLoad::Clear),
                  Pass("rewrite1", 1, AttachmentLoad::Load)};
    war.passes[1].sampled = {1};
    CHECK(ValidateRenderFrame(war));
    FrameGraphPlan warPlan;
    options = {};
    CHECK(CompileRenderGraph(war, options, warPlan));
    CHECK(warPlan.edges.size() == 3);
    CHECK(warPlan.frame.passes.size() == 3);

    // An overwritten store that no pass reads becomes Discard. The final store
    // is retained because it is the declared frame product.
    RenderFrame trim;
    trim.targets = {Color(1)};
    trim.finalColor = 1;
    trim.passes = {Pass("first", 1, AttachmentLoad::Clear),
                   Pass("second", 1, AttachmentLoad::Clear)};
    CHECK(ValidateRenderFrame(trim));
    FrameGraphPlan trimmed;
    options = {};
    CHECK(CompileRenderGraph(trim, options, trimmed));
    CHECK(trimmed.stats.trimmedStores == 1);
    CHECK(trimmed.frame.passes[0].color->store == AttachmentStore::Discard);
    CHECK(trimmed.frame.passes[1].color->store == AttachmentStore::Store);
    CHECK(ValidateRenderFrame(trimmed.frame));

    // A mip generation reads the base level before replacing mip storage, so
    // the preceding store must not be trimmed.
    RenderFrame mips;
    auto mipTarget = Color(1);
    mipTarget.description.mips = 4;
    mipTarget.description.access = std::uint32_t(TextureAccess::ColorAttachment) |
                                   std::uint32_t(TextureAccess::Sampled) |
                                   std::uint32_t(TextureAccess::CopySource);
    mips.targets = {mipTarget, Color(2)};
    mips.finalColor = 2;
    mips.passes = {Pass("base", 1, AttachmentLoad::Clear),
                   Pass("mips", 1, AttachmentLoad::Load)};
    mips.passes[1].color.reset();
    mips.passes[1].generateMips = 1;
    mips.passes.push_back(Pass("rewrite", 2, AttachmentLoad::Clear));
    const auto mipsValid = ValidateRenderFrame(mips);
    if (!mipsValid)
        return Fail(__LINE__, mipsValid.reason.c_str());
    FrameGraphPlan mipPlan;
    options = {};
    CHECK(CompileRenderGraph(mips, options, mipPlan));
    CHECK(mipPlan.stats.trimmedStores == 0);
    CHECK(mipPlan.frame.passes[0].color->store == AttachmentStore::Store);

    // A texture copy is a standalone pass: it writes its destination and has
    // no draws/attachments of its own.
    RenderFrame copyFrame;
    copyFrame.targets = {Color(1)};
    copyFrame.finalColor = 1;
    ModelReplayResource copySource;
    copySource.key = {10, 1};
    copySource.kind = ReplayResourceKind::Texture;
    RgbaImage copyLevel;
    copyLevel.width = 8;
    copyLevel.height = 8;
    const std::vector<std::uint8_t> copyPixels(8 * 8 * 4, 0x7f);
    copyLevel.pixels = SnapshotBytes::CopySealed(copyPixels.data(), copyPixels.size());
    copySource.texture.levels = {std::move(copyLevel)};
    copyFrame.resources = {std::move(copySource)};
    FramePass copyPass;
    copyPass.name = "copy";
    copyPass.copy = FrameCopy{{10, 1}, 1};
    copyFrame.passes = {std::move(copyPass)};
    const auto copyValid = ValidateRenderFrame(copyFrame);
    if (!copyValid)
        return Fail(__LINE__, copyValid.reason.c_str());
    FrameGraphPlan copyPlan;
    options = {};
    CHECK(CompileRenderGraph(copyFrame, options, copyPlan));
    CHECK(copyPlan.frame.passes.size() == 1 && copyPlan.frame.passes[0].copy.has_value());
    CHECK(copyPlan.stats.outputPasses == 1);

    // External targets stay by default; opting out culls the unreferenced
    // writer and any uploads that only it consumed.
    RenderFrame external;
    external.targets = {Color(1), Color(2)};
    external.finalColor = 1;
    external.passes = {Pass("final", 1, AttachmentLoad::Clear),
                       Pass("side", 2, AttachmentLoad::Clear)};
    FrameGraphPlan kept;
    options = {};
    CHECK(CompileRenderGraph(external, options, kept));
    CHECK(kept.frame.passes.size() == 2);
    FrameGraphPlan culled;
    options.preserveExternalTargets = false;
    CHECK(CompileRenderGraph(external, options, culled));
    CHECK(culled.frame.passes.size() == 1 && culled.stats.culledPasses == 1);
    CHECK(Writes(culled, 0, 1));

    // A frame rejected by the existing validator is never partially emitted.
    auto invalid = frame;
    invalid.finalColor = 99;
    FrameGraphPlan rejected;
    CHECK(!CompileRenderGraph(invalid, FrameGraphOptions{}, rejected));
    CHECK(rejected.frame.passes.empty());
    CHECK(frame.passes.size() == original.passes.size());

    // In-place compilation leaves the input unchanged on failure.
    auto inPlace = frame;
    CHECK(CompileRenderGraph(inPlace, FrameGraphOptions{}));
    CHECK(inPlace.passes.size() == 2);
    auto badInPlace = invalid;
    CHECK(!CompileRenderGraph(badInPlace, FrameGraphOptions{}));
    CHECK(badInPlace.passes.size() == invalid.passes.size());

    FrameGraphScheduleCache cache;
    FrameGraphOptions cachedOptions;
    cachedOptions.mergePasses = cachedOptions.trimIntermediateStores = false;
    cachedOptions.reorder = false;
    FrameGraphStats cachedStats;
    RenderFrame live;
    live.targets = {Color(10), Color(20)};
    live.finalColor = 20;
    live.passes = {
        Pass("source", 10, AttachmentLoad::Clear), {}, Pass("sink", 20, AttachmentLoad::Clear)};
    live.passes.back().sampled = {10};
    auto build = live;
    CHECK(cache.Compile(build, cachedOptions, cachedStats) && cache.Hits() == 0);
    CHECK(cachedStats.culledPasses == 1 && cachedStats.edges == 1);
    live.targets[0].id = live.passes.front().color->target = live.passes.back().sampled[0] = 30;
    live.passes.front().color->clear.red = 0.75f;
    build = live;
    CHECK(cache.Compile(build, cachedOptions, cachedStats) && cache.Hits() == 1);
    CHECK(build.passes.size() == 2 && build.passes.front().color->clear.red == 0.75f);
    CHECK(build.passes.back().sampled[0] == 30);
    live.passes.back().sampled.clear();
    build = live;
    CHECK(cache.Compile(build, cachedOptions, cachedStats) && cache.Hits() == 1);
    CHECK(cachedStats.edges == 0);
    live.targets[0].description.width = 16;
    build = live;
    CHECK(cache.Compile(build, cachedOptions, cachedStats) && cache.Hits() == 1);
    live.passes.pop_back();
    live.finalColor = 30;
    build = live;
    CHECK(cache.Compile(build, cachedOptions, cachedStats) && cache.Hits() == 1);
    build = live;
    build.targets[0].id = 0;
    CHECK(!cache.Compile(build, cachedOptions, cachedStats));
    CHECK(cache.Compile(live, cachedOptions, cachedStats) && cache.Hits() == 2);

    std::puts("render graph: dependency edges, reorder, merge, store trim and culling passed");
    return 0;
}
