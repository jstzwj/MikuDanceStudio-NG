#include "mikudancestudio/rhi_render_graph.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <unordered_map>

namespace mikudancestudio::rhi {
namespace {

struct Access {
    std::vector<std::uint64_t> reads, writes;
};

void AppendUnique(std::vector<std::uint64_t>& list, std::uint64_t id) {
    if (std::find(list.begin(), list.end(), id) == list.end())
        list.push_back(id);
}

bool EmptyPass(const FramePass& pass) {
    return pass.draws.empty() && pass.sampled.empty() && pass.generateMips == 0 && !pass.copy &&
           !pass.color && pass.colors.empty() && !pass.depthStencil;
}

Access ReadAccess(const FramePass& pass) {
    Access access;
    if (pass.copy)
        AppendUnique(access.writes, pass.copy->destination);
    const auto append = [&](const FrameAttachment& attachment, bool read) {
        if (!attachment.target)
            return; // sparse color slot
        AppendUnique(access.writes, attachment.target);
        if (read)
            AppendUnique(access.reads, attachment.target);
        if (attachment.resolve) {
            AppendUnique(access.writes, attachment.resolve);
        }
    };
    if (pass.generateMips) {
        AppendUnique(access.writes, pass.generateMips);
        AppendUnique(access.reads, pass.generateMips);
    }
    if (pass.color)
        append(*pass.color, pass.color->load == AttachmentLoad::Load);
    for (const auto& attachment : pass.colors)
        append(attachment, attachment.load == AttachmentLoad::Load);
    if (pass.depthStencil)
        append(*pass.depthStencil, pass.depthStencil->load == AttachmentLoad::Load);
    for (const auto id : pass.sampled)
        AppendUnique(access.reads, id);
    return access;
}

std::vector<std::uint64_t> WriteSignature(const Access& access) {
    auto signature = access.writes;
    std::sort(signature.begin(), signature.end());
    return signature;
}

bool SameWriteSignature(const Access& a, const Access& b) {
    return WriteSignature(a) == WriteSignature(b);
}

void AddEdge(std::vector<FrameGraphEdge>& edges,
             std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint64_t>>& seen,
             std::uint32_t producer, std::uint32_t consumer, std::uint64_t target) {
    if (producer == consumer)
        return;
    if (!seen.emplace(producer, consumer, target).second)
        return;
    edges.push_back({producer, consumer, target});
}

std::vector<FrameGraphEdge> BuildEdges(const std::vector<Access>& access) {
    std::vector<FrameGraphEdge> edges;
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint64_t>> seen;
    std::map<std::uint64_t, std::uint32_t> lastWriter;
    std::map<std::uint64_t, std::set<std::uint32_t>> readers;
    for (std::uint32_t i = 0; i < access.size(); ++i) {
        // A pass that reads and writes the same target is rejected by the
        // attachment feedback validator. Skip self edges so it reaches that
        // validator instead of failing as a graph cycle.
        for (const auto target : access[i].writes) {
            const auto writer = lastWriter.find(target);
            if (writer != lastWriter.end())
                AddEdge(edges, seen, writer->second, i, target);
            for (const auto reader : readers[target])
                AddEdge(edges, seen, reader, i, target);
            readers[target].clear();
            lastWriter[target] = i;
        }
        for (const auto target : access[i].reads) {
            const auto writer = lastWriter.find(target);
            if (writer != lastWriter.end())
                AddEdge(edges, seen, writer->second, i, target);
            readers[target].insert(i);
        }
    }
    return edges;
}

struct CullResult {
    std::vector<std::uint32_t> keep;
};

CullResult CullUnreachable(const RenderFrame& frame, const std::vector<Access>& access) {
    const auto count = static_cast<std::uint32_t>(access.size());
    std::vector<bool> needed(count, false);
    std::set<std::uint64_t> roots;
    if (frame.finalColor)
        roots.insert(frame.finalColor);
    for (const auto& target : frame.targets)
        if (target.history)
            roots.insert(target.id);

    bool changed = true;
    while (changed) {
        changed = false;
        for (std::uint32_t i = count; i-- > 0;) {
            if (needed[i])
                continue;
            bool writesRoot = false;
            for (const auto target : access[i].writes)
                if (roots.count(target))
                    writesRoot = true;
            if (!writesRoot)
                continue;
            needed[i] = true;
            for (const auto target : access[i].reads)
                roots.insert(target);
            changed = true;
        }
    }
    CullResult result;
    for (std::uint32_t i = 0; i < count; ++i)
        if (needed[i])
            result.keep.push_back(i);
    return result;
}

std::vector<std::uint32_t> Schedule(const std::vector<Access>& access,
                                    const std::vector<FrameGraphEdge>& edges,
                                    const std::vector<std::uint32_t>& mapping, bool reorder) {
    const auto count = static_cast<std::uint32_t>(mapping.size());
    std::vector<std::vector<std::uint32_t>> outgoing(count);
    std::vector<std::uint32_t> indegree(count, 0);
    for (const auto& edge : edges) {
        if (edge.producer >= mapping.size() || edge.consumer >= mapping.size())
            continue;
        const auto producer = mapping[edge.producer];
        const auto consumer = mapping[edge.consumer];
        if (producer == UINT32_MAX || consumer == UINT32_MAX)
            continue;
        outgoing[producer].push_back(consumer);
        ++indegree[consumer];
    }
    std::set<std::uint32_t> ready;
    for (std::uint32_t i = 0; i < count; ++i)
        if (!indegree[i])
            ready.insert(i);
    std::vector<std::uint32_t> order;
    order.reserve(count);
    std::uint32_t last = UINT32_MAX;
    while (!ready.empty()) {
        std::uint32_t picked = *ready.begin();
        if (reorder && last != UINT32_MAX) {
            for (const auto candidate : ready)
                if (SameWriteSignature(access[candidate], access[last])) {
                    picked = candidate;
                    break;
                }
        }
        ready.erase(picked);
        order.push_back(picked);
        last = picked;
        for (const auto consumer : outgoing[picked])
            if (--indegree[consumer] == 0)
                ready.insert(consumer);
    }
    if (order.size() != count)
        return {};
    return order;
}

bool SameAttachments(const FramePass& a, const FramePass& b) {
    const auto colorsA = ColorAttachments(a);
    const auto colorsB = ColorAttachments(b);
    if (colorsA.size() != colorsB.size())
        return false;
    for (std::size_t i = 0; i < colorsA.size(); ++i)
        if (colorsA[i].target != colorsB[i].target)
            return false;
    if (bool(a.depthStencil) != bool(b.depthStencil))
        return false;
    if (a.depthStencil && a.depthStencil->target != b.depthStencil->target)
        return false;
    return true;
}

bool Mergeable(const FramePass& before, const FramePass& after) {
    if (before.copy || after.copy || before.sampled.size() || after.sampled.size() ||
        before.generateMips || after.generateMips || !SameAttachments(before, after))
        return false;
    if (before.colors.empty() != after.colors.empty() || bool(before.color) != bool(after.color))
        return false;
    // A resolve is a pass-boundary operation. Merging either side would move
    // draws across that boundary.
    for (const auto& attachment : ColorAttachments(before))
        if (attachment.store != AttachmentStore::Store || attachment.resolve)
            return false;
    for (const auto& attachment : ColorAttachments(after))
        if (attachment.load != AttachmentLoad::Load || attachment.resolve)
            return false;
    if (before.depthStencil &&
        (before.depthStencil->store != AttachmentStore::Store || before.depthStencil->resolve ||
         after.depthStencil->load != AttachmentLoad::Load || after.depthStencil->resolve))
        return false;
    return true;
}

void MergePasses(RenderFrame& frame, FrameGraphStats& stats, std::vector<std::uint32_t>* schedule) {
    for (std::size_t i = 1; i < frame.passes.size();) {
        if (Mergeable(frame.passes[i - 1], frame.passes[i])) {
            auto& before = frame.passes[i - 1];
            auto& after = frame.passes[i];
            before.draws.insert(before.draws.end(), after.draws.begin(), after.draws.end());
            if (before.name.empty())
                before.name = after.name;
            frame.passes.erase(frame.passes.begin() + static_cast<std::ptrdiff_t>(i));
            if (schedule && i < schedule->size())
                schedule->erase(schedule->begin() + static_cast<std::ptrdiff_t>(i));
            ++stats.mergedPasses;
        } else {
            ++i;
        }
    }
}

void TrimStores(RenderFrame& frame, FrameGraphStats& stats) {
    const auto passes = static_cast<std::uint32_t>(frame.passes.size());
    std::map<std::uint64_t, std::vector<std::uint32_t>> writes;
    std::map<std::uint64_t, std::vector<std::uint32_t>> reads;
    for (std::uint32_t i = 0; i < passes; ++i) {
        const auto access = ReadAccess(frame.passes[i]);
        for (const auto target : access.writes)
            writes[target].push_back(i);
        for (const auto target : access.reads)
            reads[target].push_back(i);
    }
    for (auto& entry : writes) {
        const auto target = entry.first;
        // A resolve destination has no attachment store operation of its own;
        // leave those targets untouched rather than guessing.
        bool hasResolve = false;
        for (const auto& pass : frame.passes) {
            if (pass.color && pass.color->resolve == target)
                hasResolve = true;
            for (const auto& attachment : pass.colors)
                if (attachment.resolve == target)
                    hasResolve = true;
        }
        if (hasResolve)
            continue;
        const auto& positions = entry.second;
        for (std::size_t n = 0; n + 1 < positions.size(); ++n) {
            const auto current = positions[n];
            const auto next = positions[n + 1];
            bool interveningRead = false;
            const auto read = reads.find(target);
            if (read != reads.end())
                for (const auto position : read->second)
                    if (position > current && position < next)
                        interveningRead = true;
            if (interveningRead)
                continue;
            bool nextReads = false;
            const auto nextPass = frame.passes[next];
            if (nextPass.color && nextPass.color->target == target &&
                nextPass.color->load == AttachmentLoad::Load)
                nextReads = true;
            for (const auto& attachment : nextPass.colors)
                if (attachment.target == target && attachment.load == AttachmentLoad::Load)
                    nextReads = true;
            if (nextPass.depthStencil && nextPass.depthStencil->target == target &&
                nextPass.depthStencil->load == AttachmentLoad::Load)
                nextReads = true;
            for (const auto sampled : nextPass.sampled)
                if (sampled == target)
                    nextReads = true;
            // A mip chain consumes the base level before replacing the mip
            // storage, so it needs the previous store as well.
            if (nextPass.generateMips == target)
                nextReads = true;
            if (nextReads)
                continue;
            const auto discard = [&](FramePass& pass) {
                bool trimmed = false;
                if (pass.color && pass.color->target == target &&
                    pass.color->store == AttachmentStore::Store) {
                    pass.color->store = AttachmentStore::Discard;
                    trimmed = true;
                }
                for (auto& attachment : pass.colors)
                    if (attachment.target == target && attachment.store == AttachmentStore::Store) {
                        attachment.store = AttachmentStore::Discard;
                        trimmed = true;
                    }
                if (pass.depthStencil && pass.depthStencil->target == target &&
                    pass.depthStencil->store == AttachmentStore::Store) {
                    pass.depthStencil->store = AttachmentStore::Discard;
                    trimmed = true;
                }
                return trimmed;
            };
            if (discard(frame.passes[current]))
                ++stats.trimmedStores;
        }
    }
}

void PruneResources(RenderFrame& frame) {
    std::set<std::uint64_t> used;
    for (const auto& pass : frame.passes) {
        if (pass.copy)
            used.insert(pass.copy->source.id);
        for (const auto& draw : pass.draws) {
            used.insert(draw.vertices.id);
            if (draw.indexed)
                used.insert(draw.indices.id);
            for (const auto& texture : draw.textures)
                if (texture.id)
                    used.insert(texture.id);
            if (draw.shader)
                for (const auto& texture : draw.shader->textures)
                    if (texture.texture.id)
                        used.insert(texture.texture.id);
        }
    }
    frame.resources.erase(std::remove_if(frame.resources.begin(), frame.resources.end(),
                                         [&](const ModelReplayResource& resource) {
                                             return !used.count(resource.key.id);
                                         }),
                          frame.resources.end());
}

void ComputeLifetimes(const RenderFrame& frame, FrameGraphPlan& plan) {
    std::map<std::uint64_t, FrameGraphLifetime> lifetimes;
    for (const auto& target : frame.targets)
        lifetimes[target.id].target = target.id;
    const auto passes = static_cast<std::uint32_t>(frame.passes.size());
    for (std::uint32_t i = 0; i < passes; ++i) {
        const auto access = ReadAccess(frame.passes[i]);
        for (const auto target : access.writes) {
            auto& lifetime = lifetimes[target];
            lifetime.target = target;
            if (!lifetime.used)
                lifetime.firstPass = i;
            lifetime.lastPass = i;
            lifetime.used = true;
        }
        for (const auto target : access.reads) {
            auto& lifetime = lifetimes[target];
            lifetime.target = target;
            if (!lifetime.used)
                lifetime.firstPass = i;
            lifetime.lastPass = i;
            lifetime.used = true;
            lifetime.read = true;
        }
    }
    std::uint32_t maxLive = 0;
    for (const auto& entry : lifetimes) {
        if (!entry.second.used)
            continue;
        plan.lifetimes.push_back(entry.second);
        std::uint32_t live = 0;
        for (const auto& other : lifetimes)
            if (other.second.used && other.second.firstPass <= entry.second.firstPass &&
                other.second.lastPass >= entry.second.firstPass)
                ++live;
        maxLive = std::max(maxLive, live);
        if (entry.first != frame.finalColor && !entry.second.read &&
            (entry.second.firstPass > 0 || entry.second.lastPass + 1 < passes))
            ++plan.stats.transientTargets;
    }
    plan.stats.maxLiveTargets = maxLive;

    // Interval compatibility is diagnostic only: the current SceneRenderer
    // keeps one allocation per target ID, so no physical aliasing is claimed.
    std::vector<const FrameGraphLifetime*> transients;
    for (const auto& lifetime : plan.lifetimes)
        if (lifetime.target != frame.finalColor && !lifetime.read &&
            (lifetime.firstPass > 0 || lifetime.lastPass + 1 < passes))
            transients.push_back(&lifetime);
    std::sort(transients.begin(), transients.end(),
              [](const FrameGraphLifetime* a, const FrameGraphLifetime* b) {
                  return a->firstPass < b->firstPass;
              });
    std::vector<std::uint32_t> freeAt;
    for (const auto* lifetime : transients) {
        auto slot = std::find_if(freeAt.begin(), freeAt.end(),
                                 [&](std::uint32_t last) { return last < lifetime->firstPass; });
        if (slot == freeAt.end()) {
            freeAt.push_back(lifetime->lastPass);
        } else {
            *slot = lifetime->lastPass;
            ++plan.stats.aliasCandidates;
        }
    }
}

// Target handles can change on every import. Encode references by declaration
// index so equivalent frames compare exactly, without retaining any handles.
void BuildScheduleKey(const RenderFrame& frame, std::vector<std::uint64_t>& key) {
    key.clear();
    key.push_back(frame.targets.size());
    std::unordered_map<std::uint64_t, std::uint64_t> indices;
    for (const auto& target : frame.targets) {
        indices.emplace(target.id, indices.size() + 1);
        const auto& d = target.description;
        key.insert(key.end(),
                   {d.width, d.height, std::uint64_t(d.format), d.access, d.mips, d.layers,
                    d.samples, target.initialized, target.history.has_value()});
    }
    const auto index = [&](std::uint64_t id) -> std::uint64_t {
        if (!id)
            return 0;
        const auto it = indices.find(id);
        return it == indices.end() ? UINT64_MAX : it->second;
    };
    const auto attachment = [&](const FrameAttachment& a) {
        key.insert(key.end(), {index(a.target), index(a.resolve), std::uint64_t(a.load),
                               std::uint64_t(a.store)});
    };
    key.insert(key.end(), {index(frame.finalColor), frame.shadowOnly, frame.passes.size()});
    for (const auto& p : frame.passes) {
        key.insert(key.end(), {EmptyPass(p), index(p.generateMips), p.copy.has_value(),
                               p.color.has_value(), p.depthStencil.has_value(), p.colors.size()});
        if (p.copy)
            key.push_back(index(p.copy->destination));
        if (p.color)
            attachment(*p.color);
        if (p.depthStencil)
            attachment(*p.depthStencil);
        for (const auto& a : p.colors)
            attachment(a);
        key.push_back(p.sampled.size());
        for (const auto target : p.sampled)
            key.push_back(index(target));
    }
}

} // namespace

ModelReplayResult CompileRenderGraph(const RenderFrame& frame, const FrameGraphOptions& options,
                                     FrameGraphPlan& plan) {
    plan = {};
    const auto fail = [](const std::string& why) { return ModelReplayResult{false, 0, 0, why}; };
    FrameGraphStats stats;
    stats.inputPasses = static_cast<std::uint32_t>(frame.passes.size());

    RenderFrame work;
    work.source = frame.source;
    work.targets = frame.targets;
    work.resources = frame.resources;
    work.finalColor = frame.finalColor;
    work.shadowOnly = frame.shadowOnly;
    std::vector<std::uint32_t> sourceIndices;
    for (std::uint32_t i = 0; i < frame.passes.size(); ++i) {
        if (options.cullEmptyPasses && EmptyPass(frame.passes[i])) {
            ++stats.culledPasses;
            continue;
        }
        work.passes.push_back(frame.passes[i]);
        sourceIndices.push_back(i);
    }
    // Empty passes can leave uploads that no remaining draw references. Prune
    // only when culling actually ran, so an unrelated unused upload is still
    // reported by the normal validator.
    if (stats.culledPasses)
        PruneResources(work);
    const auto valid = ValidateRenderFrame(work);
    if (!valid)
        return valid;

    std::vector<Access> access;
    access.reserve(work.passes.size());
    for (const auto& pass : work.passes)
        access.push_back(ReadAccess(pass));

    if (!options.preserveExternalTargets) {
        const auto cull = CullUnreachable(work, access);
        std::vector<FramePass> passes;
        passes.reserve(cull.keep.size());
        std::vector<Access> kept;
        std::vector<std::uint32_t> keptSource;
        kept.reserve(cull.keep.size());
        keptSource.reserve(cull.keep.size());
        for (const auto index : cull.keep) {
            passes.push_back(std::move(work.passes[index]));
            kept.push_back(access[index]);
            keptSource.push_back(sourceIndices[index]);
        }
        stats.culledPasses += static_cast<std::uint32_t>(access.size() - kept.size());
        work.passes = std::move(passes);
        access = std::move(kept);
        sourceIndices = std::move(keptSource);
    }

    const auto edges = BuildEdges(access);
    std::vector<std::uint32_t> mapping(access.size());
    for (std::uint32_t i = 0; i < mapping.size(); ++i)
        mapping[i] = i;
    auto order = Schedule(access, edges, mapping, options.reorder);
    if (order.size() != access.size())
        return fail("render_graph_cycle");
    for (std::uint32_t i = 0; i < order.size(); ++i)
        if (order[i] != i)
            ++stats.reorderedPasses;

    RenderFrame scheduled;
    scheduled.source = work.source;
    scheduled.targets = work.targets;
    scheduled.resources = work.resources;
    scheduled.finalColor = work.finalColor;
    scheduled.shadowOnly = work.shadowOnly;
    scheduled.passes.reserve(work.passes.size());
    plan.schedule.reserve(work.passes.size());
    for (const auto index : order) {
        plan.schedule.push_back(sourceIndices[index]);
        scheduled.passes.push_back(std::move(work.passes[index]));
    }

    if (options.mergePasses)
        MergePasses(scheduled, stats, &plan.schedule);
    if (options.trimIntermediateStores)
        TrimStores(scheduled, stats);
    PruneResources(scheduled);

    const auto compiled = ValidateRenderFrame(scheduled);
    if (!compiled) {
        plan = {};
        return compiled;
    }
    plan.frame = std::move(scheduled);
    plan.edges = edges;
    for (auto& edge : plan.edges) {
        edge.producer = sourceIndices[edge.producer];
        edge.consumer = sourceIndices[edge.consumer];
    }
    plan.stats = stats;
    plan.stats.outputPasses = static_cast<std::uint32_t>(plan.frame.passes.size());
    plan.stats.edges = static_cast<std::uint32_t>(plan.edges.size());
    ComputeLifetimes(plan.frame, plan);
    return {true, 0, compiled.draws, "frame_graph_compiled"};
}

ModelReplayResult FrameGraphScheduleCache::Compile(RenderFrame& frame,
                                                   const FrameGraphOptions& options,
                                                   FrameGraphStats& stats) {
    if (options.mergePasses || options.trimIntermediateStores || !options.preserveExternalTargets)
        return CompileRenderGraph(frame, options, &stats);

    BuildScheduleKey(frame, scratch_);
    scratch_.insert(scratch_.end(), {options.reorder, options.cullEmptyPasses});
    if (key_ != scratch_) {
        FrameGraphPlan plan;
        auto result = CompileRenderGraph(frame, options, plan);
        if (result) {
            key_.swap(scratch_);
            schedule_ = std::move(plan.schedule);
            stats = stats_ = plan.stats;
            frame = std::move(plan.frame);
        }
        return result;
    }

    // The ordered steady state needs no pass or resource-table copies.
    // Validate live uploads and draw bindings even on an exact topology hit.
    ModelReplayResult valid;
    if (!stats_.culledPasses && !stats_.reorderedPasses) {
        valid = ValidateRenderFrame(frame);
        if (!valid)
            return valid;
        PruneResources(frame);
    } else {
        RenderFrame work = frame;
        if (stats_.culledPasses) {
            work.passes.erase(std::remove_if(work.passes.begin(), work.passes.end(), EmptyPass),
                              work.passes.end());
            PruneResources(work);
        }
        valid = ValidateRenderFrame(work);
        if (!valid)
            return valid;
        if (stats_.reorderedPasses) {
            work.passes.clear();
            for (const auto index : schedule_)
                work.passes.push_back(frame.passes[index]);
            valid = ValidateRenderFrame(work);
            if (!valid)
                return valid;
        }
        PruneResources(work);
        frame = std::move(work);
    }
    stats = stats_;
    ++hits_;
    return {true, 0, valid.draws, "frame_graph_compiled"};
}

ModelReplayResult CompileRenderGraph(RenderFrame& frame, const FrameGraphOptions& options,
                                     FrameGraphStats* stats) {
    FrameGraphPlan plan;
    const auto result = CompileRenderGraph(frame, options, plan);
    if (!result)
        return result;
    frame = std::move(plan.frame);
    if (stats)
        *stats = plan.stats;
    return result;
}

} // namespace mikudancestudio::rhi
