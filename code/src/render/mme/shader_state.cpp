#include "shader_state.hpp"
#include <charconv>
#include <map>
namespace mikudancestudio::mme::detail {
using namespace rhi;
bool Raster(const MmeLegacyPass& pass, ShaderPipeline& pipeline, std::string& reason) {
    auto& raster = pipeline.raster;
    auto states = pass.states;
    const auto fail = [&] {
        reason = "MME_legacy_render_state";
        return false;
    };
    // These host-dependent features have no implicit native approximation.
    static const std::map<std::string, std::string> fixed = {{"ALPHATESTENABLE", "FALSE"},
                                                             {"FILLMODE", "SOLID"},
                                                             {"DEPTHBIAS", "0"},
                                                             {"SLOPESCALEDEPTHBIAS", "0"},
                                                             {"SRGBWRITEENABLE", "FALSE"},
                                                             {"SEPARATEALPHABLENDENABLE", "FALSE"},
                                                             {"BLENDOP", "ADD"}};
    for (const auto& [key, value] : fixed) {
        if (!states.count(key))
            continue; // Buffer draws establish these defaults. Material draws validate inheritance.
        if (states[key] != value)
            return fail();
        states.erase(key);
    }
    const auto readByte = [&](const char* name, std::uint8_t& output, unsigned max) {
        const auto it = states.find(name);
        if (it == states.end())
            return true;
        const auto& text = it->second;
        const bool hex = text.rfind("0X", 0) == 0;
        unsigned value = 0;
        if (text == "TRUE" || text == "FALSE") {
            value = text == "TRUE" ? 1 : 0;
        } else {
            const auto end = text.data() + text.size();
            const auto result =
                std::from_chars(text.data() + (hex ? 2 : 0), end, value, hex ? 16 : 10);
            if (result.ec != std::errc{} || result.ptr != end)
                return false;
        }
        if (value > max)
            return false;
        output = std::uint8_t(value);
        states.erase(it);
        return true;
    };
    if (!readByte("COLORWRITEENABLE", pipeline.colorWriteMask, 15))
        return fail();
    if (pass.states.count("FILLMODE"))
        raster.wireframe = false;
    for (const auto* key : {"ZENABLE", "ZWRITEENABLE", "ALPHABLENDENABLE"}) {
        const auto found = states.find(key);
        if (found == states.end())
            continue; // Inherit this draw's explicit CPU state.
        if (found->second != "TRUE" && found->second != "FALSE")
            return fail();
        (std::string(key) == "ZENABLE"        ? raster.depthTest
         : std::string(key) == "ZWRITEENABLE" ? raster.depthWrite
                                              : raster.alphaBlend) = found->second == "TRUE";
        states.erase(found);
    }
    if (states.count("CULLMODE")) {
        const auto& value = states.at("CULLMODE");
        if (value != "NONE" && value != "CW" && value != "CCW")
            return fail();
        raster.cull = value == "NONE" ? BatchCull::None
                      : value == "CW" ? BatchCull::Clockwise
                                      : BatchCull::CounterClockwise;
        states.erase("CULLMODE");
    }
    static const std::map<std::string, DepthComparison> comparisons = {
        {"NEVER", DepthComparison::Never},
        {"LESS", DepthComparison::Less},
        {"EQUAL", DepthComparison::Equal},
        {"LESSEQUAL", DepthComparison::LessEqual},
        {"GREATER", DepthComparison::Greater},
        {"NOTEQUAL", DepthComparison::NotEqual},
        {"GREATEREQUAL", DepthComparison::GreaterEqual},
        {"ALWAYS", DepthComparison::Always}};
    if (states.count("ZFUNC")) {
        if (!comparisons.count(states.at("ZFUNC")))
            return fail();
        raster.depthCompare = comparisons.at(states.at("ZFUNC"));
        states.erase("ZFUNC");
    }
    if (auto it = states.find("STENCILENABLE"); it != states.end()) {
        if (it->second == "TRUE")
            pipeline.stencil.emplace();
        else if (it->second != "FALSE")
            return fail();
        states.erase(it);
    }
    if (pipeline.stencil) {
        auto& stencil = *pipeline.stencil;
        if (!readByte("STENCILREF", stencil.reference, 255) ||
            !readByte("STENCILMASK", stencil.readMask, 255) ||
            !readByte("STENCILWRITEMASK", stencil.writeMask, 255))
            return fail();
        if (auto it = states.find("STENCILFUNC"); it != states.end()) {
            const auto compare = comparisons.find(it->second);
            if (compare == comparisons.end())
                return fail();
            stencil.compare = compare->second;
            states.erase(it);
        }
        static const std::map<std::string, ModelStencilOp> operations = {
            {"KEEP", ModelStencilOp::Keep},
            {"ZERO", ModelStencilOp::Zero},
            {"REPLACE", ModelStencilOp::Replace}};
        for (const auto& [key, op] : {std::pair{"STENCILFAIL", &stencil.fail},
                                      std::pair{"STENCILZFAIL", &stencil.depthFail},
                                      std::pair{"STENCILPASS", &stencil.pass}}) {
            const auto it = states.find(key);
            if (it == states.end())
                continue;
            const auto value = operations.find(it->second);
            if (value == operations.end())
                return fail();
            *op = value->second;
            states.erase(it);
        }
    }
    static const std::map<std::string, BlendFactor> factors = {
        {"ZERO", BlendFactor::Zero},
        {"ONE", BlendFactor::One},
        {"SRCALPHA", BlendFactor::SourceAlpha},
        {"INVSRCALPHA", BlendFactor::InvSourceAlpha},
        {"DESTALPHA", BlendFactor::DestinationAlpha},
        {"INVDESTALPHA", BlendFactor::InvDestinationAlpha},
        {"SRCCOLOR", BlendFactor::SourceColor},
        {"INVSRCCOLOR", BlendFactor::InvSourceColor},
        {"DESTCOLOR", BlendFactor::DestinationColor},
        {"INVDESTCOLOR", BlendFactor::InvDestinationColor}};
    for (const auto* key : {"SRCBLEND", "DESTBLEND"}) {
        if (!states.count(key))
            continue;
        if (!factors.count(states.at(key)))
            return fail();
        (std::string(key) == "SRCBLEND" ? raster.sourceBlend : raster.destinationBlend) =
            factors.at(states.at(key));
        states.erase(key);
    }
    return states.empty() || fail();
}
bool Inherited(const MmeLegacyPass& pass, const ModelPipeline& host, ShaderPipeline& pipeline,
               std::string& reason) {
    // The CPU geometry contract already rejects wireframe, bias and sRGB.
    // Native fixed-function alpha test and color blend operations still
    // require explicit lowering when inherited by the effect.
    const auto missing = [&](const char* key) { return !pass.states.count(key); };
    if ((missing("ALPHATESTENABLE") && host.shader.alphaTest) ||
        (pipeline.raster.alphaBlend && missing("BLENDOP") &&
         host.colorOperation != ModelBlendOp::Add)) {
        reason = "MME_legacy_inherited_material_state";
        return false;
    }
    if (missing("COLORWRITEENABLE"))
        pipeline.colorWriteMask = host.colorWriteMask;
    if (pipeline.raster.alphaBlend && missing("SEPARATEALPHABLENDENABLE") && host.separateAlpha)
        pipeline.alphaBlend =
            ShaderAlphaBlend{host.sourceAlpha, host.destinationAlpha, host.alphaOperation};
    if (missing("STENCILENABLE") && host.stencil) {
        if (host.stencilReference > 255) {
            reason = "MME_legacy_stencil_reference";
            return false;
        }
        pipeline.stencil = ShaderStencilState{std::uint8_t(host.stencilReference),
                                              host.stencilReadMask,
                                              host.stencilWriteMask,
                                              host.stencilCompare,
                                              host.stencilFail,
                                              host.stencilDepthFail,
                                              host.stencilPass};
    }
    return true;
}
SamplerDesc ShaderSampler(const MmeLegacySampler& s) {
    // Alpha-tested passes can sample the same texture with different filters.
    // Keep each FX sampler's settings independent of the host material default.
    const auto filter = [](bool linear, bool anisotropic) {
        if (anisotropic)
            return SamplerFilter::Anisotropic;
        return linear ? SamplerFilter::Linear : SamplerFilter::Point;
    };
    const auto address = [](bool clamp, bool border) {
        return border  ? SamplerAddress::TransparentBorder
               : clamp ? SamplerAddress::Clamp
                       : SamplerAddress::Wrap;
    };
    return {filter(s.linearMin, s.anisotropicMin),
            filter(s.linearMag, s.anisotropicMag),
            filter(s.linearMip, s.anisotropicMip),
            address(s.clampU, s.borderU),
            address(s.clampV, s.borderV),
            s.anisotropicMin || s.anisotropicMag || s.anisotropicMip ? s.maxAnisotropy : 1u,
            !s.mipNone};
}
bool ShaderState(const MmeLegacyPass& pass, bool material, const ModelPipeline& host,
                 ShaderPipeline& pipeline, std::string& reason) {
    auto& raster = pipeline.raster;
    if (!Raster(pass, pipeline, reason))
        return false;
    if (material)
        return Inherited(pass, host, pipeline, reason);
    if (!pass.states.count("CULLMODE"))
        raster.cull = BatchCull::None;
    if (!pass.states.count("ALPHABLENDENABLE") ||
        (raster.alphaBlend &&
         (!pass.states.count("SRCBLEND") || !pass.states.count("DESTBLEND"))) ||
        (raster.depthTest && (!pass.states.count("ZWRITEENABLE") || !pass.states.count("ZFUNC")))) {
        reason = "MME_shader_scene_inherited_state";
        return false;
    }
    return true;
}
}
