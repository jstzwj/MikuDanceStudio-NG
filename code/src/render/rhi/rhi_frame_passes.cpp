#include "mikudancestudio/rhi_frame_passes.hpp"
#include <algorithm>
#include <map>
#include <set>
namespace mikudancestudio::rhi {
namespace {
const FrameTarget* Target(const RenderFrame& f, std::uint64_t id) {
    for (const auto& t : f.targets)
        if (t.id == id)
            return &t;
    return nullptr;
}
}
ModelReplayStream FlattenRenderFrame(const RenderFrame& f) {
    ModelReplayStream s;
    s.complete = true;
    s.source = f.source;
    s.resources = f.resources;
    for (const auto& t : f.targets) {
        s.target.width = std::max(s.target.width, t.description.width);
        s.target.height = std::max(s.target.height, t.description.height);
    }
    std::size_t eventCount = 1 + f.resources.size();
    for (const auto& p : f.passes)
        eventCount += p.draws.size();
    s.events.reserve(eventCount);
    s.events.push_back({1, ModelReplayOp::Clear});
    for (const auto& r : f.resources) {
        ModelReplayEvent e;
        e.sequence = s.events.size() + 1;
        e.op = ModelReplayOp::PublishResource;
        e.resource = r.key;
        s.events.push_back(std::move(e));
    }
    for (const auto& p : f.passes) {
        if (p.generateMips || p.copy)
            continue;
        if (!PrimaryAttachment(p))
            return {};
        const auto* target = Target(f, PrimaryAttachment(p)->target);
        if (!target)
            return {};
        for (const auto& d : p.draws) {
            ModelReplayEvent e;
            e.sequence = s.events.size() + 1;
            e.op = ModelReplayOp::Draw;
            e.draw = d;
            if (!e.draw.pipeline.viewport)
                e.draw.pipeline.viewport = ModelViewport{
                    0, 0, target->description.width, target->description.height, 0, 1};
            if (e.draw.shader && !e.draw.shader->pipeline.viewport)
                e.draw.shader->pipeline.viewport = ModelViewport{
                    0, 0, target->description.width, target->description.height, 0, 1};
            s.events.push_back(std::move(e));
        }
    }
    return s;
}
ModelReplayResult ApplyFrameMultisampling(RenderFrame& frame, unsigned samples) {
    const auto fail = [](const char* why) { return ModelReplayResult{false, 0, 0, why}; };
    const auto valid = ValidateRenderFrame(frame);
    if (!valid)
        return valid;
    if (samples == 1)
        return valid;
    if (samples != 2 && samples != 4 && samples != 8)
        return fail("invalid_frame_sample_count");
    for (const auto& pass : frame.passes)
        if (pass.copy)
            return fail("frame_copy_multisampling_unsupported");
    auto next = frame;
    std::map<std::uint64_t, std::uint64_t> colors, depths;
    std::set<std::uint64_t> ids;
    for (const auto& target : frame.targets) {
        if (target.description.samples != 1)
            return fail("frame_already_multisampled");
        ids.insert(target.id);
    }
    std::uint64_t id = UINT64_MAX;
    const auto mirror = [&](std::uint64_t original, auto& mapping, bool depth) {
        const auto found = mapping.find(original);
        if (found != mapping.end())
            return found->second;
        while (ids.count(id))
            --id;
        auto target = *Target(frame, original);
        target.id = id--;
        target.description.samples = samples;
        target.description.mips = 1;
        target.description.access = unsigned(depth ? TextureAccess::DepthStencilAttachment
                                                   : TextureAccess::ColorAttachment);
        target.history.reset();
        mapping.emplace(original, target.id);
        next.targets.push_back(target);
        return target.id;
    };
    for (auto& pass : next.passes) {
        bool multisampled = false, single = false;
        const auto color = [&](FrameAttachment& attachment) {
            const auto* target = Target(frame, attachment.target);
            if (attachment.resolve)
                return false;
            const auto format = target->description.format;
            if (!target->history &&
                (format == TextureFormat::Rgba8 || format == TextureFormat::Rgba16Float)) {
                attachment.resolve = attachment.target;
                attachment.target = mirror(attachment.target, colors, false);
                multisampled = true;
            } else
                single = true;
            return true;
        };
        if (pass.color && !color(*pass.color))
            return fail("frame_already_resolves");
        for (auto& attachment : pass.colors)
            if (!color(attachment))
                return fail("frame_already_resolves");
        if (single && multisampled)
            return fail("mixed_frame_sample_count");
        if (multisampled && pass.depthStencil)
            pass.depthStencil->target = mirror(pass.depthStencil->target, depths, true);
    }
    const auto result = ValidateRenderFrame(next);
    if (!result)
        return result;
    frame = std::move(next);
    return result;
}
ModelReplayResult ValidateRenderFrame(const RenderFrame& f) {
    const auto fail = [](const char* why) { return ModelReplayResult{false, 0, 0, why}; };
    if (f.targets.empty() || f.targets.size() > 64 || f.passes.empty() ||
        f.passes.size() > FramePassLimit)
        return fail("invalid_frame_target_or_pass_count");
    std::map<std::uint64_t, Handle> handles;
    RenderPassState state;
    for (const auto& t : f.targets) {
        Handle h{std::uint32_t(handles.size()), 1, 1};
        if (!t.id || !handles.emplace(t.id, h).second || !state.Register(h, t.description))
            return fail("invalid_or_duplicate_frame_target");
        if (t.initialized && !state.MarkInitialized(h))
            return fail("invalid_initialized_frame_target");
        if (t.history) {
            const auto format = t.description.format;
            if (t.description.mips != 1 ||
                (format != TextureFormat::Rgba8 && format != TextureFormat::Rgba16Float) ||
                !(t.description.access & unsigned(TextureAccess::Sampled)))
                return fail("invalid_history_target");
            RenderPassDesc initialize;
            initialize.color = PassAttachment{h};
            initialize.color->clear = *t.history;
            if (!state.Begin(initialize) || !state.End())
                return fail("invalid_history_clear");
        }
    }
    std::set<std::uint64_t> resourceIds;
    detail::ReplayResourceMap resources;
    for (const auto& r : f.resources) {
        if (!resourceIds.insert(r.key.id).second)
            return fail("multiple_frame_resource_versions");
        if (!resources.emplace(r.key, &r).second)
            return fail("duplicate_frame_resource_key");
    }
    std::size_t draws = 0;
    bool copies = false;
    bool resourcesValidated = false;
    for (const auto& p : f.passes) {
        if (p.copy) {
            if (p.generateMips || p.color || p.depthStencil || !p.colors.empty() ||
                !p.sampled.empty() || !p.draws.empty())
                return fail("invalid_frame_copy");
            const auto& sourceKey = p.copy->source;
            const auto& shared = p.copy->shared;
            const auto& resident = p.copy->resident;
            if (unsigned(sourceKey.id || sourceKey.version) + unsigned(bool(shared)) +
                    unsigned(bool(resident)) !=
                1)
                return fail("invalid_frame_copy_source");
            unsigned width, height;
            if (shared) {
                if (!shared->native || shared->backend == Backend::Null || !shared->width ||
                    !shared->height)
                    return fail("invalid_frame_copy_source");
                width = shared->width;
                height = shared->height;
            } else if (resident) {
                if (!resident->texture || !resident->width || !resident->height)
                    return fail("invalid_frame_copy_source");
                width = resident->width;
                height = resident->height;
            } else {
                const auto source = resources.find(sourceKey);
                if (!sourceKey.id || !sourceKey.version || source == resources.end() ||
                    source->second->kind != ReplayResourceKind::Texture ||
                    source->second->texture.generateMips || source->second->texture.srgb ||
                    source->second->texture.levels.empty())
                    return fail("invalid_frame_copy_source");
                unsigned sourceWidth = source->second->texture.levels.front().width;
                unsigned sourceHeight = source->second->texture.levels.front().height;
                for (const auto& level : source->second->texture.levels) {
                    if (!level.width || !level.height || level.width != sourceWidth ||
                        level.height != sourceHeight ||
                        level.pixels.size() != std::uint64_t(level.width) * level.height * 4 ||
                        (sourceWidth == 1 && sourceHeight == 1 &&
                         &level != &source->second->texture.levels.back()))
                        return fail("invalid_frame_copy_source");
                    sourceWidth = sourceWidth > 1 ? sourceWidth / 2 : 1;
                    sourceHeight = sourceHeight > 1 ? sourceHeight / 2 : 1;
                }
                width = source->second->texture.levels.front().width;
                height = source->second->texture.levels.front().height;
            }
            const auto destination = handles.find(p.copy->destination);
            if (destination == handles.end())
                return fail("unknown_frame_copy_destination");
            const auto* target = Target(f, p.copy->destination);
            if (!target || target->description.format != TextureFormat::Rgba8 ||
                target->description.mips != 1 || target->description.samples != 1 ||
                !(target->description.access & unsigned(TextureAccess::ColorAttachment)) ||
                target->description.width != width || target->description.height != height)
                return fail("invalid_frame_copy_destination");
            if (!state.MarkInitialized(destination->second))
                return fail("invalid_frame_copy_destination");
            copies = true;
            continue;
        }
        if (p.generateMips) {
            const auto target = handles.find(p.generateMips);
            if (p.color || p.depthStencil || !p.colors.empty() || !p.draws.empty() ||
                !p.sampled.empty() || target == handles.end() ||
                !state.GenerateMips(target->second))
                return fail("invalid_frame_mip_generation");
            continue;
        }
        RenderPassDesc native;
        const auto attachment = [&](const std::optional<FrameAttachment>& a,
                                    std::optional<PassAttachment>& out) {
            if (!a)
                return true;
            if (!a->target) {
                // Sparse color slot: keep the index, bind no texture.
                out = PassAttachment{};
                return true;
            }
            const auto i = handles.find(a->target);
            if (i == handles.end())
                return false;
            if (Target(f, a->target)->history && a->store != AttachmentStore::Store)
                return false;
            out = PassAttachment{i->second, a->load,       a->store,
                                 a->clear,  a->clearDepth, a->clearStencil};
            if (a->resolve) {
                const auto resolve = handles.find(a->resolve);
                if (resolve == handles.end())
                    return false;
                out->resolve = resolve->second;
            }
            return true;
        };
        if (!attachment(p.color, native.color) || !attachment(p.depthStencil, native.depthStencil))
            return fail("unknown_frame_attachment");
        for (const auto& a : p.colors) {
            std::optional<PassAttachment> out;
            if (!attachment(a, out))
                return fail("unknown_frame_attachment");
            native.colors.push_back(*out);
        }
        for (auto id : p.sampled) {
            const auto i = handles.find(id);
            if (i == handles.end())
                return fail("unknown_frame_sample");
            native.sampled.push_back(i->second);
        }
        if (!state.Begin(native))
            return {false, 0, draws, state.Reason()};
        const auto* primary = PrimaryAttachment(p);
        const auto* target = primary ? Target(f, primary->target) : nullptr;
        if (!target)
            return fail("incomplete_stream");
        for (const auto& d : p.draws) {
            if (d.shader) {
                const auto layout =
                    ValidateShaderAttachments(d.shader->pipeline, state.ColorFormats());
                if (!layout)
                    return fail(layout.reason.c_str());
                const auto& raster = d.shader->pipeline.raster;
                if ((raster.depthTest || raster.depthWrite || d.shader->pipeline.stencil) &&
                    !p.depthStencil)
                    return fail("draw_requires_depth_attachment");
                for (const auto& binding : d.shader->textures) {
                    const auto& ref = binding.target;
                    if (!ref.target)
                        continue;
                    const auto* t = Target(f, ref.target);
                    if (!t || IsDepthStencil(t->description.format) ||
                        t->description.width != ref.width || t->description.height != ref.height ||
                        !state.CanSample(handles.at(t->id)))
                        return fail("invalid_or_undeclared_target_texture");
                }
                continue;
            }
            if (ColorAttachments(p).size() != 1 &&
                !(d.pipeline.shadow.mode == BuiltinShadowMode::Depth &&
                  ColorAttachments(p).empty() && p.depthStencil))
                return fail("legacy_draw_requires_single_color");
            for (const auto& ref : d.targetTextures)
                if (ref.target) {
                    const auto* t = Target(f, ref.target);
                    if (!t || t->description.format != TextureFormat::Rgba8 ||
                        t->description.width != ref.width || t->description.height != ref.height ||
                        !state.CanSample(handles.at(t->id)))
                        return fail("invalid_or_undeclared_target_texture");
                }
            if (d.pipeline.postProcess.mode != PostProcessMode::None &&
                target->description.format != TextureFormat::Rgba8)
                return fail("postprocess_requires_rgba8");
            if ((d.pipeline.raster.depthTest || d.pipeline.stencil) && !p.depthStencil)
                return fail("draw_requires_depth_attachment");
            if (d.pipeline.shadow.mode == BuiltinShadowMode::Depth) {
                const auto colors = ColorAttachments(p);
                const auto* colorTarget =
                    colors.empty() ? nullptr : Target(f, colors.front().target);
                const auto* depthTarget =
                    p.depthStencil ? Target(f, p.depthStencil->target) : nullptr;
                if (colorTarget) {
                    if (colorTarget->description.format != TextureFormat::R32Float)
                        return fail("shadow_depth_requires_r32_target");
                } else if (!depthTarget || !IsDepthStencil(depthTarget->description.format) ||
                           !(depthTarget->description.access & unsigned(TextureAccess::Sampled))) {
                    return fail("shadow_depth_requires_depth_target");
                }
            }
            if (d.pipeline.shadow.mode == BuiltinShadowMode::Material) {
                const auto* t = Target(f, d.shadowTarget);
                if (!t ||
                    (!IsDepthStencil(t->description.format) &&
                     t->description.format != TextureFormat::R32Float) ||
                    !state.CanSample(handles.at(t->id)))
                    return fail("undeclared_shadow_target");
            } else if (d.shadowTarget)
                return fail("unexpected_shadow_target");
        }
        // All draw passes see the same immutable publications. Copy-only frames
        // validate their copy sources above and have no replay draw resources.
        if (!resourcesValidated && !p.draws.empty()) {
            for (const auto& resource : f.resources)
                if (const auto* error = detail::ReplayResourceError(resource))
                    return fail(error);
            resourcesValidated = true;
        }
        const auto& extent = target->description;
        const auto result =
            detail::ValidatePassDraws(p.draws, resources, {extent.width, extent.height});
        if (!result)
            return result;
        draws += result.draws;
        state.End();
    }
    if (f.finalColor) {
        const auto* t = Target(f, f.finalColor);
        if (!t || t->description.mips != 1 || t->description.format != TextureFormat::Rgba8 ||
            !state.CanRead(handles.at(t->id)))
            return fail("invalid_final_color");
    }
    if (!draws && !copies && !f.resources.empty())
        return fail("unused_frame_resources");
    return {true, 0, draws, "valid_frame"};
}
}
