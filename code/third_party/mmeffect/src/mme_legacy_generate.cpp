#include "mme_legacy_api.h"
#include <algorithm>
#include <stdexcept>

// Implemented beside the parser to reuse its intrinsic lowering and reachability.
bool MmeLegacyLower(MmeLegacyProgram&, const MmeLegacyPacking&, std::string& reason);

bool MmeLegacyPack(const MmeLegacyProgram& definition, MmeLegacyPacking& output,
                   std::string& reason, const std::vector<unsigned>& computedMatrices) try {
    MmeLegacyPacking packing;
    auto& constants = packing.constants;
    auto& declarations = packing.declarations;
    auto& structures = packing.structures;
    unsigned cursor = 0;
    unsigned previous = 0;
    for (unsigned index = 0; index < computedMatrices.size(); ++index) {
        const unsigned id = computedMatrices[index];
        if ((index && id <= previous) || id >= definition.variables.size())
            throw std::runtime_error("MME_shader_computed_matrix_layout");
        const auto& v = definition.variables[id];
        if (!v.immutable || v.constant || v.array || v.type != "float4x4")
            throw std::runtime_error("MME_shader_computed_matrix_layout");
        previous = id;
    }
    for (const auto& [name, fields] : definition.structures) {
        structures += "struct " + name + "{";
        for (const auto& f : fields)
            structures += f.type + " " + f.name +
                          (f.semantic.empty() ? "" : ":" + f.semantic) + ";";
        structures += "};\n";
    }
    for (unsigned i = 0; i < definition.variables.size(); ++i) {
        const auto& v = definition.variables[i];
        if (v.semantic == "STANDARDSGLOBAL" || v.type == "string")
            continue;
        std::string declaration = (v.rows == 4 ? "row_major " : "") +
                                  (v.type == "bool" ? std::string("uint") : v.type) + " " + v.name;
        if (v.array)
            declaration += "[" + std::to_string(v.elements) + "]";
        if (v.immutable) {
            if (v.initializer.empty())
                throw std::runtime_error("MME_shader_static_initializer");
            const bool computed =
                std::binary_search(computedMatrices.begin(), computedMatrices.end(), i);
            declarations += (v.constant ? "static const " : "static ") + declaration + "=" +
                            (computed ? MmeLegacyMatrixName(v.name) : v.initializer) + ";\n";
            continue;
        }
        if (!v.elements || (v.rows != 1 && v.rows != 4) || !v.columns || v.columns > 4 ||
            (v.rows == 4 && (v.type != "float4x4" || v.columns != 4)) ||
            (v.rows == 1 && v.type != "float" && v.type != "float2" && v.type != "float3" &&
             v.type != "float4" && v.type != "int" && v.type != "bool"))
            throw std::runtime_error("MME_shader_parameter_shape");
        const unsigned size = v.rows * v.columns * 4;
        if (v.array || v.rows == 4 || cursor % 16 + size > 16)
            cursor = (cursor + 15) & ~15u;
        const unsigned stride = v.rows == 4 ? 64 : v.array ? 16 : size;
        if (v.elements > 256 || cursor + stride * v.elements > 65536)
            throw std::runtime_error("MME_shader_constant_budget");
        packing.layout.push_back({i, cursor, stride});
        declaration += ":packoffset(c" + std::to_string(cursor / 16);
        if (cursor % 16)
            declaration += std::string(".") + "xyzw"[cursor % 16 / 4];
        constants += declaration + ");\n";
        cursor += stride * v.elements;
    }
    packing.bytes = (cursor + 15) & ~15u;
    for (const unsigned i : computedMatrices) {
        if (packing.bytes > 65536 - 64)
            throw std::runtime_error("MME_shader_constant_budget");
        constants += "row_major float4x4 " + MmeLegacyMatrixName(definition.variables.at(i).name) +
                     ":packoffset(c" + std::to_string(packing.bytes / 16) + ");\n";
        packing.bytes += 64;
    }
    output = std::move(packing);
    reason.clear();
    return true;
} catch (const std::exception& e) {
    reason = e.what();
    return false;
}

bool MmeLegacyGeneratePass(const MmeLegacyProgram& definition, const MmeLegacyPass& pass,
                           const MmeLegacyPacking& packing, MmeLegacyProgram& modern,
                           std::vector<unsigned>& samplerIndices, std::string& reason) try {
    if (!MmeLegacySamplers(definition, pass, true).empty())
        throw std::runtime_error("MME_shader_vertex_texture_not_supported");
    auto live = MmeLegacySamplers(definition, pass);
    if (live.size() > 16)
        throw std::runtime_error("MME_shader_sampler_budget");
    auto next = definition;
    next.passes = {pass};
    next.samplers.clear();
    for (const auto index : live) {
        const auto& sampler = definition.samplers.at(index);
        if (!sampler.unsupportedState.empty())
            throw std::runtime_error(sampler.unsupportedState);
        next.samplers.push_back(sampler);
    }
    if (!MmeLegacyLower(next, packing, reason))
        return false;
    modern = std::move(next);
    samplerIndices = std::move(live);
    reason.clear();
    return true;
} catch (const std::exception& e) {
    reason = e.what();
    return false;
}
