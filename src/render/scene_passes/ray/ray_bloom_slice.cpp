#include "ray_bloom_slice.hpp"

#include <string>

namespace mikudancestudio::graphics {
namespace {

constexpr const char* kSourceTarget = "ShadingMap";
constexpr const char* kPassNames[3] = {"GlareDetection", "BloomBlurX1", "BloomBlurY1"};
constexpr const char* kWriteTargets[3] = {"DownsampleMap1st", "BloomMap1stTemp", "BloomMap1st"};
constexpr const char* kSampleTargets[3] = {"ShadingMap", "DownsampleMap1st", "BloomMap1stTemp"};

const RayTargetDecl* FindDeclaration(const RayScriptIr& ir, std::string_view name) {
    // Later declarations win, matching MergeRayTargetDeclarations.
    const RayTargetDecl* found = nullptr;
    for (const auto& target : ir.targets)
        if (target.name == name)
            found = &target;
    return found;
}

int FindPassIndex(const RayScriptIr& ir, std::string_view name) {
    int index = -1;
    for (std::size_t i = 0; i < ir.passes.size(); ++i)
        if (ir.passes[i].name == name)
            index = static_cast<int>(i);
    return index;
}

std::string TargetName(const RayScriptIr& ir, int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= ir.targets.size())
        return {};
    return ir.targets[static_cast<std::size_t>(index)].name;
}

bool ResolveExtent(const RayScriptIr& ir, std::string_view name, std::uint32_t viewWidth,
                   std::uint32_t viewHeight, std::uint32_t& width, std::uint32_t& height,
                   std::string& reason) {
    const RayTargetDecl* decl = FindDeclaration(ir, name);
    if (!decl) {
        reason = "ray_bloom_missing_target_declaration:" + std::string(name);
        return false;
    }
    GraphicsFormat format = GraphicsFormat::Rgba8Unorm;
    if (!ParseRayGraphicsFormat(decl->format, format)) {
        reason = "ray_bloom_unsupported_target_format:" + std::string(name);
        return false;
    }
    if (format != GraphicsFormat::Rgba16Float) {
        reason = "ray_bloom_unexpected_target_format:" + std::string(name);
        return false;
    }
    width = decl->width ? decl->width : RayScaledExtent(viewWidth, decl->scaleX);
    height = decl->height ? decl->height : RayScaledExtent(viewHeight, decl->scaleY);
    if (!width || !height || width > 16384 || height > 16384) {
        reason = "ray_bloom_invalid_target_extent:" + std::string(name);
        return false;
    }
    return true;
}

} // namespace

std::uint32_t RayScaledExtent(std::uint32_t extent, float scale) {
    if (!extent || !(scale > 0.0f))
        return 0;
    const auto scaled = static_cast<std::uint32_t>(extent * scale);
    return scaled ? scaled : 1;
}

std::size_t RayBloomPassCount() {
    return 3;
}

const char* RayBloomPassName(std::size_t index) {
    return index < 3 ? kPassNames[index] : "";
}

const char* RayBloomWriteTarget(std::size_t index) {
    return index < 3 ? kWriteTargets[index] : "";
}

const char* RayBloomSampleTarget(std::size_t index) {
    return index < 3 ? kSampleTargets[index] : "";
}

bool ValidateRayBloomSlice(const RayScriptIr& ir, std::string& reason) {
    int first = -1;
    int depthIndex = -1;
    for (std::size_t i = 0; i < 3; ++i) {
        const int index = FindPassIndex(ir, kPassNames[i]);
        if (index < 0) {
            reason = "ray_bloom_missing_pass:" + std::string(kPassNames[i]);
            return false;
        }
        if (i == 0)
            first = index;
        else if (index != first + static_cast<int>(i)) {
            reason = "ray_bloom_pass_order";
            return false;
        }
        const RayPassIr& pass = ir.passes[static_cast<std::size_t>(index)];
        if (pass.depth >= 0) {
            if (depthIndex < 0)
                depthIndex = pass.depth;
            else if (depthIndex != pass.depth) {
                reason = "ray_bloom_inconsistent_depth_target";
                return false;
            }
            const RayTargetDecl* depth = FindDeclaration(ir, TargetName(ir, pass.depth));
            GraphicsFormat format = GraphicsFormat::Rgba8Unorm;
            if (!depth || !ParseRayGraphicsFormat(depth->format, format) ||
                (format != GraphicsFormat::Depth24Stencil8 &&
                 format != GraphicsFormat::Depth32FloatStencil8)) {
                reason = "ray_bloom_unsupported_depth_target";
                return false;
            }
        }
        if (TargetName(ir, pass.colors[0]) != kWriteTargets[i]) {
            reason = "ray_bloom_unexpected_write_target:" + std::string(kPassNames[i]);
            return false;
        }
        for (std::uint32_t slot = 1; slot < 4; ++slot) {
            if (pass.colors[slot] >= 0) {
                reason = "ray_bloom_multiple_color_targets";
                return false;
            }
        }
    }
    if (ir.FindTarget(kSourceTarget) < 0) {
        reason = "ray_bloom_missing_source_target";
        return false;
    }
    return true;
}

bool AddRayBloomSlicePasses(RenderGraph& graph, const RayScriptIr& ir,
                            const RayBloomSliceDesc& desc, RayBloomSliceResult& out,
                            std::string& reason) {
    out = {};
    reason.clear();

    // Whole-slice pre-flight: validation and every allocation description are
    // resolved before the first graph mutation, so a rejected slice leaves the
    // graph untouched and the caller can fall back for the whole frame.
    if (!ValidateRayBloomSlice(ir, reason))
        return false;
    if (!desc.source) {
        reason = "ray_bloom_missing_source_texture";
        return false;
    }
    if (!desc.width || !desc.height) {
        reason = "ray_bloom_missing_viewport_extent";
        return false;
    }
    RenderTextureDesc descriptions[3];
    for (std::size_t i = 0; i < 3; ++i) {
        std::uint32_t width = 0, height = 0;
        if (!ResolveExtent(ir, kWriteTargets[i], desc.width, desc.height, width, height, reason))
            return false;
        RenderTextureDesc& description = descriptions[i];
        description.width = width;
        description.height = height;
        description.format = GraphicsFormat::Rgba16Float;
        description.access =
            TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
        description.mips = 1;
        description.layers = 1;
        description.samples = 1;
    }

    const int firstPass = FindPassIndex(ir, kPassNames[0]);
    out.depthBound = firstPass >= 0 && ir.passes[static_cast<std::size_t>(firstPass)].depth >= 0;

    out.source = graph.ImportTexture(desc.source);
    if (!out.source) {
        reason = "ray_bloom_source_import_failed";
        return false;
    }
    RenderGraphTextureHandle handles[3];
    for (std::size_t i = 0; i < 3; ++i) {
        if (desc.importedTargets[i]) {
            // Caller-owned target so a pixel harness can read it back.
            handles[i] = graph.ImportTexture(desc.importedTargets[i]);
            if (!handles[i]) {
                reason = "ray_bloom_target_import_failed";
                return false;
            }
            continue;
        }
        handles[i] = graph.CreateTexture(descriptions[i]);
        if (!handles[i]) {
            reason = "ray_bloom_target_allocation_failed";
            return false;
        }
    }

    for (std::size_t i = 0; i < 3; ++i) {
        // The sampler input of each pass is the previous pass output; declaring
        // it is what keeps the producer alive under graph culling.
        const RenderGraphTextureHandle sampled = i == 0 ? out.source : handles[i - 1];
        auto pass = graph.AddPass(kPassNames[i]);
        pass.ReadTexture(sampled);
        for (const auto extra : desc.extraSampled[i])
            pass.ReadTexture(extra);
        // Ray writes these targets with a full-screen quad and never reads the
        // previous contents, so a clear is equivalent to MME's first-use state.
        pass.UseColorBuffer(handles[i], 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
        if (desc.draws[i])
            pass.SetRenderFunc(desc.draws[i]);
    }

    out.downsample = handles[0];
    out.blurTemp = handles[1];
    out.bloom = handles[2];
    out.passCount = 3;
    reason.clear();
    return true;
}

} // namespace mikudancestudio::graphics
