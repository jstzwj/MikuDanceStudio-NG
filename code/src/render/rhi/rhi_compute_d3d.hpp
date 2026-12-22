#pragma once
// Shared D3D11/D3D12 compute-program preparation.
//
// Both backends accept the same portable contract: a binding's slot is the
// register index of its namespace, and ShaderBindingKind selects the namespace
// (b/t/u/s). This header compiles the shader (or accepts a precompiled DXBC
// container), reflects it, and rejects declarations the shader does not match,
// so a backend never silently reads an unbound register.
#include "mikudancestudio/rhi_shader.hpp"
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include <cstring>
#include <string>
#include <vector>

namespace mikudancestudio::rhi::detail {
struct D3DComputeRegister {
    char space = 't'; // 'b' constant, 't' SRV, 'u' UAV, 's' sampler
    unsigned index = 0;
};

struct D3DComputeLayout {
    std::vector<ShaderBinding> bindings;
    // Native register for each entry of `bindings`, parallel by index.
    std::vector<D3DComputeRegister> registers;
};

inline char D3DComputeRegisterSpace(D3D_SHADER_INPUT_TYPE site) {
    switch (site) {
    case D3D_SIT_CBUFFER:
    case D3D_SIT_TBUFFER:
        return 'b';
    case D3D_SIT_SAMPLER:
        return 's';
    case D3D_SIT_UAV_RWTYPED:
    case D3D_SIT_UAV_RWSTRUCTURED:
    case D3D_SIT_UAV_RWBYTEADDRESS:
    case D3D_SIT_UAV_APPEND_STRUCTURED:
    case D3D_SIT_UAV_CONSUME_STRUCTURED:
    case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
        return 'u';
    default:
        return 't';
    }
}

inline unsigned D3DComputeSpaceIndex(char space) {
    return space == 'b' ? 0u : space == 't' ? 1u : space == 'u' ? 2u : 3u;
}

// Slot ceilings shared by both backends: the D3D11 UAV limit (8) is the
// narrowest, and compute programs must describe the same layout on either API.
constexpr unsigned D3DComputeSlotLimit(char space) {
    return space == 'b' ? 14u : space == 'u' ? 8u : 16u;
}

// Compiles `description.module` into DXBC. A nonempty `dxbc` blob is used
// verbatim and must be a DXBC container; `hlsl` is compiled as cs_5_0.
inline bool CompileD3DCompute(const ComputeProgramDesc& description, bool allowDxil,
                              Microsoft::WRL::ComPtr<ID3DBlob>& bytecode, std::string& error) {
    if (description.module.stage != ShaderStage::Compute || description.module.entry.empty()) {
        error = "invalid_compute_program";
        return false;
    }
    const auto container = [&](const SnapshotBytes& bytes, const char* message) {
        if (bytes.size() < 4 || std::memcmp(bytes.data(), "DXBC", 4)) {
            error = message;
            return false;
        }
        Microsoft::WRL::ComPtr<ID3DBlob> blob;
        if (FAILED(D3DCreateBlob(bytes.size(), &blob))) {
            error = message;
            return false;
        }
        std::memcpy(blob->GetBufferPointer(), bytes.data(), bytes.size());
        bytecode = blob;
        return true;
    };
    if (!description.module.dxil.empty()) {
        // D3D11 has no DXIL pipeline stage; it must not silently fall back.
        if (!allowDxil) {
            error = "compute_dxil_not_supported";
            return false;
        }
        return container(description.module.dxil, "compute_shader_binary_invalid");
    }
    if (!description.module.dxbc.empty())
        return container(description.module.dxbc, "compute_shader_binary_invalid");
    if (description.module.hlsl.empty()) {
        error = "compute_shader_source_required";
        return false;
    }
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    if (FAILED(D3DCompile(description.module.hlsl.data(), description.module.hlsl.size(),
                          description.name.c_str(), nullptr, nullptr,
                          description.module.entry.c_str(), "cs_5_0", 0, 0, &bytecode, &errors))) {
        error = "compute_shader_compile_failed";
        if (errors && errors->GetBufferSize())
            error.append(": ").append(static_cast<const char*>(errors->GetBufferPointer()));
        return false;
    }
    return true;
}

// DXIL has no D3DReflect path, so a precompiled shader relies on the declared
// binding kinds plus the read-only hint to pick a native namespace.
inline bool ResolveDxilComputeBindings(const ComputeProgramDesc& description,
                                       D3DComputeLayout& layout, std::string& error) {
    layout.bindings.clear();
    layout.registers.clear();
    for (const auto& binding : description.bindings) {
        if (!binding.name.empty()) {
            // DXIL has no D3DReflect pass. Do not ignore a requested reflection
            // name and silently map the logical slot to a different register.
            error = "compute_binding_name_not_supported";
            return false;
        }
        char space = 0;
        switch (binding.kind) {
        case ShaderBindingKind::Constants:
            space = 'b';
            break;
        case ShaderBindingKind::Sampler:
            space = 's';
            break;
        case ShaderBindingKind::Texture:
        case ShaderBindingKind::AccelerationStructure:
            space = 't';
            break;
        case ShaderBindingKind::StorageTexture:
            space = 'u';
            break;
        case ShaderBindingKind::StorageBuffer:
            space = binding.readOnly ? 't' : 'u';
            break;
        }
        if (!space || binding.slot >= 16) {
            error = "invalid_compute_binding";
            return false;
        }
        if (binding.slot >= D3DComputeSlotLimit(space)) {
            error = "compute_binding_slot_overflow";
            return false;
        }
        for (const auto& existing : layout.registers)
            if (existing.space == space && existing.index == binding.slot) {
                error = "duplicate_compute_binding";
                return false;
            }
        layout.bindings.push_back(binding);
        layout.registers.push_back({space, binding.slot});
    }
    error.clear();
    return true;
}

// Maps every declared binding onto the native register the shader uses.
inline bool ResolveD3DComputeBindings(const ComputeProgramDesc& description, ID3DBlob* bytecode,
                                      D3DComputeLayout& layout, std::string& error) {
    if (!description.module.dxil.empty())
        return ResolveDxilComputeBindings(description, layout, error);
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    if (FAILED(D3DReflect(bytecode->GetBufferPointer(), bytecode->GetBufferSize(),
                          IID_PPV_ARGS(&reflection)))) {
        error = "compute_reflection_failed";
        return false;
    }
    D3D11_SHADER_DESC shaderDesc{};
    reflection->GetDesc(&shaderDesc);
    std::vector<D3D11_SHADER_INPUT_BIND_DESC> resources(shaderDesc.BoundResources);
    for (UINT i = 0; i < shaderDesc.BoundResources; ++i)
        reflection->GetResourceBindingDesc(i, &resources[i]);

    layout.bindings.clear();
    layout.registers.clear();
    for (const auto& binding : description.bindings) {
        if ((binding.kind != ShaderBindingKind::StorageBuffer &&
             binding.kind != ShaderBindingKind::Constants &&
             binding.kind != ShaderBindingKind::Texture &&
             binding.kind != ShaderBindingKind::StorageTexture &&
             binding.kind != ShaderBindingKind::Sampler &&
             binding.kind != ShaderBindingKind::AccelerationStructure) ||
            binding.slot >= 16) {
            error = "invalid_compute_binding";
            return false;
        }
        if (binding.kind == ShaderBindingKind::AccelerationStructure) {
            error = "ray_query_not_supported";
            return false;
        }
        const auto compatible = [&](const D3D11_SHADER_INPUT_BIND_DESC& resource, char space) {
            switch (binding.kind) {
            case ShaderBindingKind::Constants:
                return space == 'b';
            case ShaderBindingKind::Sampler:
                return space == 's';
            case ShaderBindingKind::Texture:
                return space == 't' && resource.Dimension != D3D_SRV_DIMENSION_BUFFER;
            case ShaderBindingKind::StorageBuffer:
                return space == 'u' ||
                       (space == 't' && resource.Dimension == D3D_SRV_DIMENSION_BUFFER);
            case ShaderBindingKind::StorageTexture:
                return space == 'u' && resource.Dimension == D3D_SRV_DIMENSION_TEXTURE2D;
            default:
                return false;
            }
        };
        unsigned matches = 0;
        D3DComputeRegister resolved;
        for (const auto& resource : resources) {
            if (binding.name.empty()) {
                const unsigned count = resource.BindCount ? resource.BindCount : 1;
                if (binding.slot < resource.BindPoint || binding.slot >= resource.BindPoint + count)
                    continue;
            } else if (std::strcmp(resource.Name, binding.name.c_str()) != 0) {
                continue;
            }
            const char space = D3DComputeRegisterSpace(resource.Type);
            if (!compatible(resource, space))
                continue;
            // A reflected name identifies one object, not an array element.
            // Keep the slot path's existing array handling; named arrays are
            // ambiguous because the portable slot no longer selects the index.
            if (!binding.name.empty() && resource.BindCount > 1) {
                error = "compute_binding_ambiguous";
                return false;
            }
            ++matches;
            resolved = {space, binding.name.empty() ? binding.slot : resource.BindPoint};
        }
        if (!matches) {
            error = "compute_binding_mismatch";
            return false;
        }
        if (matches > 1) {
            error = "compute_binding_ambiguous";
            return false;
        }
        if (resolved.index >= D3DComputeSlotLimit(resolved.space)) {
            error = "compute_binding_slot_overflow";
            return false;
        }
        for (const auto& existing : layout.registers)
            if (existing.space == resolved.space && existing.index == resolved.index) {
                error = "duplicate_compute_binding";
                return false;
            }
        layout.bindings.push_back(binding);
        layout.registers.push_back(resolved);
    }
    error.clear();
    return true;
}
} // namespace mikudancestudio::rhi::detail
