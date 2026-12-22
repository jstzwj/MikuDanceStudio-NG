#include "mikudancestudio/rhi_render_pass.hpp"
#include <algorithm>
#include <cmath>
#include <set>

namespace mikudancestudio::rhi {
namespace {
bool Has(const RenderTextureDesc& d, TextureAccess a) {
    return (d.access & std::uint32_t(a)) != 0;
}
bool ValidColor(ClearColor c, TextureFormat format) {
    for (float v : {c.red, c.green, c.blue, c.alpha})
        if (!std::isfinite(v) ||
            ((format == TextureFormat::Rgba8 || format == TextureFormat::R8Unorm ||
              format == TextureFormat::Rg8Unorm) &&
             (v < 0 || v > 1)) ||
            ((format == TextureFormat::Rgba16Float || format == TextureFormat::R16Float) &&
             std::abs(v) > 65504))
            return false;
    return true;
}
}
unsigned TexturePixelBytes(TextureFormat f) {
    switch (f) {
    case TextureFormat::R8Unorm:
        return 1;
    case TextureFormat::Rg8Unorm:
    case TextureFormat::R16Float:
        return 2;
    case TextureFormat::Rgba16Float:
        return 8;
    case TextureFormat::Rgba8:
    case TextureFormat::R32Float:
    case TextureFormat::Depth24Stencil8:
        return 4;
    case TextureFormat::DepthStencil:
        return 4; // Depth aspect readback: D32 float
    }
    return 0;
}
bool ValidRenderTextureDesc(const RenderTextureDesc& d) {
    unsigned levels = 1;
    for (auto extent = std::max(d.width, d.height); extent > 1; extent >>= 1)
        ++levels;
    if (!d.width || !d.height || d.width > 4096 || d.height > 4096 || !d.mips || d.mips > levels ||
        d.layers != 1 || (d.samples != 1 && d.samples != 2 && d.samples != 4 && d.samples != 8) ||
        !d.access || (d.access & ~15u))
        return false;
    if (d.samples > 1 &&
        (d.mips != 1 || Has(d, TextureAccess::Sampled) || Has(d, TextureAccess::CopySource)))
        return false;
    if (d.mips > 1 &&
        (d.mips != levels || d.format != TextureFormat::Rgba8 || !Has(d, TextureAccess::Sampled)))
        return false;
    const bool depth = IsDepthStencil(d.format);
    if (!depth && !TexturePixelBytes(d.format))
        return false;
    if (depth)
        return Has(d, TextureAccess::DepthStencilAttachment) &&
               !Has(d, TextureAccess::ColorAttachment);
    return Has(d, TextureAccess::ColorAttachment) && !Has(d, TextureAccess::DepthStencilAttachment);
}
bool EqualRenderTextureDesc(const RenderTextureDesc& a, const RenderTextureDesc& b) {
    return a.width == b.width && a.height == b.height && a.format == b.format &&
           a.access == b.access && a.mips == b.mips && a.layers == b.layers &&
           a.samples == b.samples;
}
bool RenderPassState::Register(Handle h, const RenderTextureDesc& d) {
    return !active_ && h && ValidRenderTextureDesc(d) && entries_.emplace(key(h), Entry{d}).second;
}
bool RenderPassState::Erase(Handle h) {
    return !active_ && entries_.erase(key(h)) != 0;
}
const RenderTextureDesc* RenderPassState::Description(Handle h) const {
    const auto i = entries_.find(key(h));
    return i == entries_.end() ? nullptr : &i->second.desc;
}
bool RenderPassState::Begin(const RenderPassDesc& p) {
    const auto fail = [&](const char* why) {
        reason_ = why;
        return false;
    };
    if (active_)
        return fail("nested_render_pass");
    if (p.color && !p.colors.empty())
        return fail("ambiguous_color_attachments");
    auto attachments = ColorAttachments(p);
    const auto colorCount = attachments.size();
    if (colorCount > 4)
        return fail("too_many_color_attachments");
    if (!colorCount && !p.depthStencil)
        return fail("missing_attachment");
    std::set<Key> writes, reads;
    std::uint32_t width = 0, height = 0, samples = 0;
    if (p.depthStencil)
        attachments.push_back(*p.depthStencil);
    for (std::size_t n = 0; n < attachments.size(); ++n) {
        const auto* a = &attachments[n];
        const bool depthSlot = n == colorCount;
        if (!depthSlot && !a->texture)
            continue; // sparse color slot: index preserved, nothing bound
        const auto i = entries_.find(key(a->texture));
        if (i == entries_.end())
            return fail("invalid_attachment_handle");
        const auto& d = i->second.desc;
        const bool depth = depthSlot;
        if (!Has(d, depth ? TextureAccess::DepthStencilAttachment : TextureAccess::ColorAttachment))
            return fail("attachment_usage_mismatch");
        if (!writes.insert(i->first).second)
            return fail("duplicate_attachment");
        if (width && (d.width != width || d.height != height))
            return fail("attachment_size_mismatch");
        if (samples && d.samples != samples)
            return fail("attachment_sample_mismatch");
        width = d.width;
        height = d.height;
        samples = d.samples;
        if (a->resolve) {
            const auto destination = entries_.find(key(a->resolve));
            if (depth || d.samples == 1 || destination == entries_.end())
                return fail("invalid_color_resolve");
            const auto& resolved = destination->second.desc;
            if (resolved.samples != 1 || resolved.format != d.format || resolved.width != d.width ||
                resolved.height != d.height || !Has(resolved, TextureAccess::ColorAttachment) ||
                a->load == AttachmentLoad::Discard || !writes.insert(destination->first).second)
                return fail("invalid_color_resolve");
        }
        if (unsigned(a->load) > unsigned(AttachmentLoad::Discard) ||
            unsigned(a->store) > unsigned(AttachmentStore::Discard))
            return fail("invalid_attachment_operation");
        // A discarded load does not initialize all texels; without an explicit
        // full-coverage promise it must remain discarded at the pass boundary.
        if (a->load == AttachmentLoad::Discard && a->store == AttachmentStore::Store)
            return fail("undefined_attachment_store");
        if (a->load == AttachmentLoad::Load && !i->second.initialized)
            return fail("load_before_write");
        if (a->load == AttachmentLoad::Clear &&
            (depth ? !std::isfinite(a->clearDepth) || a->clearDepth < 0 || a->clearDepth > 1
                   : !ValidColor(a->clear, d.format)))
            return fail("invalid_attachment_clear");
    }
    for (const auto h : p.sampled) {
        const auto i = entries_.find(key(h));
        if (i == entries_.end())
            return fail("invalid_sampled_handle");
        if (!reads.insert(i->first).second)
            return fail("duplicate_sampled_resource");
        if (writes.count(i->first))
            return fail("attachment_feedback");
        if (!Has(i->second.desc, TextureAccess::Sampled))
            return fail("sample_usage_mismatch");
        if (!i->second.initialized)
            return fail("sample_before_write");
        if (i->second.desc.mips > 1 && !i->second.mipsReady)
            return fail("sample_before_mip_generation");
    }
    current_ = p;
    active_ = true;
    reason_.clear();
    return true;
}
bool RenderPassState::End() {
    if (!active_) {
        reason_ = "no_render_pass";
        return false;
    }
    auto attachments = ColorAttachments(current_);
    if (current_.depthStencil)
        attachments.push_back(*current_.depthStencil);
    for (const auto& a : attachments) {
        if (!a.texture)
            continue; // sparse color slot
        entries_.at(key(a.texture)).initialized = a.store == AttachmentStore::Store;
        entries_.at(key(a.texture)).mipsReady = false;
        if (a.resolve) {
            entries_.at(key(a.resolve)).initialized = true;
            entries_.at(key(a.resolve)).mipsReady = false;
        }
    }
    active_ = false;
    current_ = {};
    return true;
}
bool RenderPassState::MarkInitialized(Handle h) {
    if (active_)
        return false;
    const auto i = entries_.find(key(h));
    if (i == entries_.end())
        return false;
    i->second.initialized = true;
    i->second.mipsReady = false;
    reason_.clear();
    return true;
}

std::vector<TextureFormat> RenderPassState::ColorFormats() const {
    std::vector<TextureFormat> result;
    for (const auto& a : ColorAttachments(current_)) {
        const auto* description = a.texture ? Description(a.texture) : nullptr;
        // A sparse slot still occupies a pipeline color-attachment index; RGBA8
        // is the portable placeholder because no writes land there.
        result.push_back(description ? description->format : TextureFormat::Rgba8);
    }
    return result;
}
bool RenderPassState::CanSample(Handle h) const {
    if (!active_)
        return false;
    for (auto r : current_.sampled)
        if (key(r) == key(h))
            return true;
    return false;
}
bool RenderPassState::CanSampleOutsidePass(Handle h) const {
    const auto i = entries_.find(key(h));
    return !active_ && i != entries_.end() && i->second.initialized &&
           i->second.desc.samples == 1 && !IsDepthStencil(i->second.desc.format) &&
           Has(i->second.desc, TextureAccess::Sampled) &&
           (i->second.desc.mips == 1 || i->second.mipsReady);
}
bool RenderPassState::CanRead(Handle h) const {
    const auto i = entries_.find(key(h));
    return !active_ && i != entries_.end() && i->second.initialized &&
           i->second.desc.samples == 1 && Has(i->second.desc, TextureAccess::CopySource);
}
bool RenderPassState::CanGenerateMips(Handle h) const {
    const auto i = entries_.find(key(h));
    return !active_ && i != entries_.end() && i->second.initialized && i->second.desc.mips > 1 &&
           Has(i->second.desc, TextureAccess::Sampled);
}
bool RenderPassState::GenerateMips(Handle h) {
    if (!CanGenerateMips(h)) {
        reason_ = "invalid_mip_generation";
        return false;
    }
    entries_.at(key(h)).mipsReady = true;
    reason_.clear();
    return true;
}
void RenderPassState::InvalidateContents() {
    for (auto& i : entries_) {
        i.second.initialized = false;
        i.second.mipsReady = false;
    }
    active_ = false;
    current_ = {};
}
}
