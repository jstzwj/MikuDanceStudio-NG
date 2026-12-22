#include "mikudancestudio/rhi.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_shader.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <d3dcompiler.h>
#include <wrl/client.h>
#endif
#if defined(MDS_DXIL_CONTRACT)
// dxc emits the blob as `const BYTE[]`.
typedef unsigned char BYTE;
#include "dxil_contract.hpp"
#endif

using namespace mikudancestudio::rhi;

namespace {
int Fail(int line, const char* what) {
    std::printf("rhi_compute_contract: line %d: %s\n", line, what);
    return line;
}
#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

// Every program below uses the documented slot == register rule: a binding's
// slot is the D3D register index of its namespace (t/u/b/s). A backend that
// reflects the shader must accept these declarations, and a backend that
// cannot execute compute must still validate them.
constexpr const char* TransformSource = R"(
RWStructuredBuffer<uint> values : register(u0);
[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) { values[id.x] = values[id.x] * 3 + 1; }
)";

constexpr const char* SampleSource = R"(
RWStructuredBuffer<uint> values : register(u0);
Texture2D<float4> source : register(t1);
SamplerState linearSampler : register(s2);
[numthreads(1, 1, 1)]
void main() {
    const float4 c = source.SampleLevel(linearSampler, float2(0.25, 0.25), 0);
    values[0] = uint(c.x * 255.0 + 0.5);
}
)";

constexpr const char* StorageTextureSource = R"(
RWTexture2D<float4> target : register(u0);
[numthreads(8, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    target[uint2(id.x, 0)] = float4(float(id.x) / 31.0, 0.25, 0.5, 1.0);
}
)";

constexpr const char* ConstantSource = R"(
cbuffer Params : register(b0) {
    uint addend;
    uint count;
};
RWStructuredBuffer<uint> values : register(u1);
[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) { values[id.x] = values[id.x] + addend; }
)";

struct Contract {
    // False for the Null backend: it validates the contract but performs no
    // GPU work, so stored bytes must stay untouched.
    bool executes = false;
    // The Null backend does not model constant buffers.
    bool constants = false;
    // Compile one program to DXBC in the test process and run the same dispatch
    // from the precompiled blob instead of runtime HLSL compilation.
    bool precompiled = false;
};

std::vector<std::uint8_t> CompileComputeDxbc(const char* source, const char* entry) {
    std::vector<std::uint8_t> bytes;
#if defined(_WIN32)
    Microsoft::WRL::ComPtr<ID3DBlob> code, errors;
    const HRESULT hr = D3DCompile(source, std::strlen(source), "rhi_compute_contract.hlsl", nullptr,
                                  nullptr, entry, "cs_5_0", 0, 0, &code, &errors);
    if (FAILED(hr) || !code)
        return bytes;
    bytes.resize(code->GetBufferSize());
    std::memcpy(bytes.data(), code->GetBufferPointer(), bytes.size());
#endif
    return bytes;
}

std::vector<std::uint8_t> CompileTransformDxbc() {
    return CompileComputeDxbc(TransformSource, "main");
}

// The port of the caustic photon kernel declares its writable output at u7 but
// the portable RHI slot is 13. Its geometry buffers include another buffer at
// t7, so only the reflected names distinguish the two namespaces.
constexpr const char* ReflectionNameSource = R"(
StructuredBuffer<uint> gTriMaterial : register(t7);
RWStructuredBuffer<uint> gPhotonOut : register(u7);
[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    gPhotonOut[id.x] = gTriMaterial[id.x] + 100u;
}
)";

ShaderBinding ComputeBindingFor(ShaderBindingKind kind, unsigned slot) {
    ShaderBinding binding;
    binding.kind = kind;
    binding.slot = slot;
    binding.stages = unsigned(ShaderStage::Compute);
    return binding;
}

int RunContract(Device& device, const char* label, const Contract& contract) {
    const auto capabilities = device.Features();
    if (!capabilities.compute) {
        std::printf("%s: backend does not report compute\n", label);
        return 77;
    }

    constexpr std::uint32_t Count = 16;
    std::vector<std::uint32_t> expected(Count);
    for (std::uint32_t i = 0; i < Count; ++i)
        expected[i] = i + 7;
    const auto initial = expected;

    BufferDesc storageDesc;
    storageDesc.usage = BufferUsage::Storage;
    storageDesc.size = Count * sizeof(std::uint32_t);
    storageDesc.stride = sizeof(std::uint32_t);
    const auto buffer = device.CreateBuffer(storageDesc, initial.data());
    CHECK(buffer);

    // 1. HLSL compute program: dispatch executes, readback observes the write.
    ComputeProgramDesc program;
    program.name = "contract_transform";
    program.module.stage = ShaderStage::Compute;
    program.module.hlsl = TransformSource;
    program.bindings.push_back(ComputeBindingFor(ShaderBindingKind::StorageBuffer, 0));
    CHECK(device.PrepareComputeProgram(program));
    const ComputeBinding storage{0, buffer};
    CHECK(device.DispatchCompute(program, &storage, 1, nullptr, 0, nullptr, 0, nullptr, 0, Count, 1,
                                 1));
    if (contract.executes)
        for (auto& value : expected)
            value = value * 3 + 1;
    std::vector<std::uint32_t> output(Count, 0);
    CHECK(device.ReadBuffer(buffer, output.data(), output.size() * sizeof(std::uint32_t)));
    for (std::uint32_t i = 0; i < Count; ++i) {
        if (output[i] != expected[i]) {
            std::printf("%s: transform mismatch at %u: %u (expected %u)\n", label, i, output[i],
                        expected[i]);
            return 1;
        }
    }

    // 2. The same program from a precompiled DXBC blob.
    if (contract.precompiled) {
        const auto dxbc = CompileTransformDxbc();
        if (!dxbc.empty()) {
            ComputeProgramDesc compiled;
            compiled.name = "contract_transform_dxbc";
            compiled.module.stage = ShaderStage::Compute;
            compiled.module.dxbc = SnapshotBytes::CopySealed(dxbc.data(), dxbc.size());
            compiled.bindings.push_back(ComputeBindingFor(ShaderBindingKind::StorageBuffer, 0));
            CHECK(device.PrepareComputeProgram(compiled));
            CHECK(device.DispatchCompute(compiled, &storage, 1, nullptr, 0, nullptr, 0, nullptr, 0,
                                         Count, 1, 1));
            for (auto& value : expected)
                value = value * 3 + 1;
            CHECK(device.ReadBuffer(buffer, output.data(), output.size() * sizeof(std::uint32_t)));
            for (std::uint32_t i = 0; i < Count; ++i) {
                if (output[i] != expected[i]) {
                    std::printf("%s: dxbc transform mismatch at %u: %u (expected %u)\n", label, i,
                                output[i], expected[i]);
                    return 1;
                }
            }
        } else {
            std::printf("%s: dxbc fixture unavailable\n", label);
        }
    }

    // 3. Sampled texture + sampler state in a compute program.
    TextureDesc textureDescription;
    textureDescription.width = 2;
    textureDescription.height = 2;
    textureDescription.format = TextureFormat::Rgba8;
    const auto texture = device.CreateTexture(textureDescription);
    CHECK(texture);
    const std::uint8_t pixels[16] = {255, 0, 0,   255, 0,   255, 0,   255,
                                     0,   0, 255, 255, 255, 255, 255, 255};
    CHECK(device.UploadTexture(texture, TexturePixels{pixels, 8, sizeof pixels}));
    {
        ComputeProgramDesc sampled;
        sampled.name = "contract_sample";
        sampled.module.stage = ShaderStage::Compute;
        sampled.module.hlsl = SampleSource;
        sampled.bindings.push_back(ComputeBindingFor(ShaderBindingKind::StorageBuffer, 0));
        sampled.bindings.push_back(ComputeBindingFor(ShaderBindingKind::Texture, 1));
        sampled.bindings.push_back(ComputeBindingFor(ShaderBindingKind::Sampler, 2));
        CHECK(device.PrepareComputeProgram(sampled));
        const ComputeTextureBinding sampledTexture{1, texture};
        const ComputeSamplerBinding sampledSampler{2, {}};
        CHECK(device.DispatchCompute(sampled, &storage, 1, &sampledTexture, 1, nullptr, 0,
                                     &sampledSampler, 1, 1, 1, 1));
        if (contract.executes)
            expected[0] = 255;
        CHECK(device.ReadBuffer(buffer, output.data(), output.size() * sizeof(std::uint32_t)));
        if (output[0] != expected[0]) {
            std::printf("%s: sampled texel mismatch: %u (expected %u)\n", label, output[0],
                        expected[0]);
            return 1;
        }
    }

    // 4. Storage texture: dispatch writes, ReadTexture observes the pixels.
    {
        TextureDesc storageTexture;
        storageTexture.width = 32;
        storageTexture.height = 1;
        storageTexture.format = TextureFormat::Rgba8;
        storageTexture.storage = true;
        const auto target = device.CreateTexture(storageTexture);
        CHECK(target);
        ComputeProgramDesc storageProgram;
        storageProgram.name = "contract_storage_texture";
        storageProgram.module.stage = ShaderStage::Compute;
        storageProgram.module.hlsl = StorageTextureSource;
        storageProgram.bindings.push_back(ComputeBindingFor(ShaderBindingKind::StorageTexture, 0));
        CHECK(device.PrepareComputeProgram(storageProgram));
        const ComputeStorageTextureBinding targetBinding{0, target};
        CHECK(device.DispatchCompute(storageProgram, nullptr, 0, nullptr, 0, &targetBinding, 1,
                                     nullptr, 0, 4, 1, 1));
        std::vector<std::uint8_t> targetPixels(32 * 4, 0xCD);
        CHECK(device.ReadTexture(target, targetPixels.data(), 32 * 4, targetPixels.size()));
        for (std::uint32_t x = 0; x < 32; ++x) {
            const std::uint8_t* texel = targetPixels.data() + x * 4;
            const int red = contract.executes ? int((float(x) / 31.0f) * 255.0f + 0.5f) : 0;
            if (std::abs(int(texel[0]) - red) > 1) {
                std::printf("%s: storage texture mismatch at %u: %u (expected %d)\n", label, x,
                            texel[0], red);
                return 1;
            }
        }
        CHECK(device.Destroy(target));
    }

    // 5. Constant buffer binding.
    if (contract.constants) {
        struct alignas(16) Params {
            std::uint32_t addend = 0;
            std::uint32_t count = 0;
            std::uint32_t reserved[2]{};
        } params;
        params.addend = 100;
        params.count = Count;
        BufferDesc uniformDesc;
        uniformDesc.usage = BufferUsage::Uniform;
        uniformDesc.size = sizeof(Params);
        const auto constants = device.CreateBuffer(uniformDesc, &params);
        CHECK(constants);
        ComputeProgramDesc addProgram;
        addProgram.name = "contract_add";
        addProgram.module.stage = ShaderStage::Compute;
        addProgram.module.hlsl = ConstantSource;
        addProgram.bindings.push_back(ComputeBindingFor(ShaderBindingKind::Constants, 0));
        addProgram.bindings.push_back(ComputeBindingFor(ShaderBindingKind::StorageBuffer, 1));
        CHECK(device.PrepareComputeProgram(addProgram));
        const ComputeBinding addBindings[2] = {{0, constants}, {1, buffer}};
        CHECK(device.DispatchCompute(addProgram, addBindings, 2, nullptr, 0, nullptr, 0, nullptr, 0,
                                     Count, 1, 1));
        if (contract.executes)
            for (auto& value : expected)
                value += params.addend;
        CHECK(device.ReadBuffer(buffer, output.data(), output.size() * sizeof(std::uint32_t)));
        for (std::uint32_t i = 0; i < Count; ++i) {
            if (output[i] != expected[i]) {
                std::printf("%s: constant mismatch at %u: %u (expected %u)\n", label, i, output[i],
                            expected[i]);
                return 1;
            }
        }
        CHECK(device.Destroy(constants));
    }

    // 5b. Reflection-name alignment: the photon kernel's portable output slot
    // 13 is u7 in DXBC, while the read-only geometry buffer at slot 7 is t7
    // in the same shader. D3D11 must use the declared names, not pick between
    // the two slot-7 namespaces by guessing. Only the DXBC reflection path has
    // the shader names today; DXIL/D3D12 stays unaffected and rejects names.
#if defined(_WIN32)
    if (device.BackendType() == Backend::D3D11) {
        const auto reflectionDxbc = CompileComputeDxbc(ReflectionNameSource, "main");
        CHECK(!reflectionDxbc.empty());
        ComputeProgramDesc named;
        named.name = "contract_reflection_names";
        named.module.stage = ShaderStage::Compute;
        named.module.entry = "main";
        named.module.dxbc = SnapshotBytes::CopySealed(reflectionDxbc.data(), reflectionDxbc.size());
        auto material = ComputeBindingFor(ShaderBindingKind::StorageBuffer, 7);
        material.readOnly = true;
        material.name = "gTriMaterial";
        auto splat = ComputeBindingFor(ShaderBindingKind::StorageBuffer, 13);
        splat.name = "gPhotonOut";
        named.bindings.push_back(material);
        named.bindings.push_back(splat);
        CHECK(device.PrepareComputeProgram(named));

        std::vector<std::uint32_t> inputValues(Count);
        for (std::uint32_t i = 0; i < Count; ++i)
            inputValues[i] = i + 3;
        const auto input = device.CreateBuffer(storageDesc, inputValues.data());
        CHECK(input);
        const auto namedOutputBuffer = device.CreateBuffer(storageDesc);
        CHECK(namedOutputBuffer);
        const ComputeBinding namedBindings[2] = {{7, input}, {13, namedOutputBuffer}};
        CHECK(device.DispatchCompute(named, namedBindings, 2, nullptr, 0, nullptr, 0, nullptr, 0,
                                     Count, 1, 1));
        std::vector<std::uint32_t> namedOutput(Count, 0);
        CHECK(device.ReadBuffer(namedOutputBuffer, namedOutput.data(),
                                namedOutput.size() * sizeof(std::uint32_t)));
        for (std::uint32_t i = 0; i < Count; ++i) {
            if (namedOutput[i] != inputValues[i] + 100u) {
                std::printf("%s: reflection-name mismatch at %u: %u (expected %u)\n", label, i,
                            namedOutput[i], inputValues[i] + 100u);
                return 1;
            }
        }

        ComputeProgramDesc unknownName = named;
        unknownName.name = "contract_reflection_names_missing";
        unknownName.bindings[1].name = "gPhotonMissing";
        CHECK(!device.PrepareComputeProgram(unknownName));
        const char* unknownDiagnostic = device.ShaderDiagnostic();
        CHECK(unknownDiagnostic && std::string(unknownDiagnostic) == "compute_binding_mismatch");

        CHECK(device.Destroy(input));
        CHECK(device.Destroy(namedOutputBuffer));
        std::printf("%s: reflection-name binding ok\n", label);
    }
#endif

    // 6. Asynchrony is a capability, never an assumption.
    const auto token = device.DispatchComputeAsync(program, &storage, 1, nullptr, 0, nullptr, 0,
                                                   nullptr, 0, 1, 1, 1, {});
    if (capabilities.asyncCompute) {
        CHECK(token);
        const auto polled = device.PollCompute(token);
        CHECK(polled == CompletionState::Complete || polled == CompletionState::Pending);
        CHECK(device.WaitCompute(token, 5000));
        CHECK(device.PollCompute(token) == CompletionState::Complete);
    } else {
        // No token and no false completion: callers must fall back to
        // DispatchCompute rather than wait on work that never queued.
        CHECK(!token);
        CHECK(device.PollCompute(token) == CompletionState::Invalid);
        CHECK(!device.WaitCompute(token, 0));
    }

    // 7. Failure semantics: an unbound declared slot must be rejected, not
    // silently bound to a stale register.
    {
        ComputeProgramDesc missing;
        missing.name = "contract_missing_binding";
        missing.module.stage = ShaderStage::Compute;
        missing.module.hlsl = TransformSource;
        missing.bindings.push_back(ComputeBindingFor(ShaderBindingKind::Constants, 5));
        if (!contract.constants) {
            // The Null backend does not model register placement, so it accepts
            // any distinct slot; only reflective backends can reject this.
        } else {
            CHECK(!device.PrepareComputeProgram(missing));
        }
    }

    // 8. Acceleration structures follow the capability flag: when rayQuery is
    // reported the BLAS/TLAS build must succeed, and when it is not, creation
    // must fail instead of handing back a handle.
    {
        const float vertices[9] = {-1, -1, 0, 1, -1, 0, 0, 1, 0};
        AccelerationStructureGeometry geometry;
        geometry.positions = vertices;
        geometry.vertexCount = 3;
        geometry.vertexStride = 12;
        const auto blas = device.CreateBottomLevelAS(&geometry, 1);
        if (capabilities.rayQuery) {
            CHECK(blas);
            AccelerationStructureInstance instance;
            instance.blas = blas;
            const auto tlas = device.CreateTopLevelAS(&instance, 1);
            CHECK(tlas);
            CHECK(device.Destroy(tlas));
            CHECK(device.Destroy(blas));
            std::printf("%s: ray query acceleration structures ok\n", label);
        } else {
            CHECK(!blas);
            const char* diagnostic = device.ShaderDiagnostic();
            std::printf("%s: ray query unavailable (%s)\n", label,
                        diagnostic && *diagnostic ? diagnostic : "capability_not_advertised");
        }
    }

    // 9. DXIL programs: D3D12 executes them, and because DXIL has no
    // D3DReflect the read-only hint must place t0/u1/b2 correctly. D3D11 has no
    // DXIL pipeline and must reject the blob instead of misbinding it.
#if defined(MDS_DXIL_CONTRACT)
    if (contract.executes) {
        ComputeProgramDesc dxil;
        dxil.name = "contract_dxil";
        dxil.module.stage = ShaderStage::Compute;
        dxil.module.entry = "DxilCS";
        dxil.module.dxil = SnapshotBytes::CopySealed(dxil_contract_cs, sizeof dxil_contract_cs);
        auto readOnly = ComputeBindingFor(ShaderBindingKind::StorageBuffer, 0);
        readOnly.readOnly = true;
        dxil.bindings.push_back(readOnly);
        dxil.bindings.push_back(ComputeBindingFor(ShaderBindingKind::StorageBuffer, 1));
        dxil.bindings.push_back(ComputeBindingFor(ShaderBindingKind::Constants, 2));
        dxil.bindings.back().bytes = 16;
        if (device.BackendType() == Backend::D3D12) {
            CHECK(device.PrepareComputeProgram(dxil));
            const std::uint32_t sourceValues[4] = {1, 2, 3, 4};
            struct alignas(16) DxilParams {
                std::uint32_t addend, count, reserved[2];
            } dxilParams{5, 4, {0, 0}};
            BufferDesc sourceDescription;
            sourceDescription.usage = BufferUsage::Storage;
            sourceDescription.size = sizeof sourceValues;
            sourceDescription.stride = sizeof(std::uint32_t);
            const auto sourceBuffer = device.CreateBuffer(sourceDescription, sourceValues);
            CHECK(sourceBuffer);
            const auto targetBuffer = device.CreateBuffer(sourceDescription);
            CHECK(targetBuffer);
            BufferDesc paramsDescription;
            paramsDescription.usage = BufferUsage::Uniform;
            paramsDescription.size = sizeof dxilParams;
            const auto paramsBuffer = device.CreateBuffer(paramsDescription, &dxilParams);
            CHECK(paramsBuffer);
            const ComputeBinding dxilBindings[3] = {
                {0, sourceBuffer}, {1, targetBuffer}, {2, paramsBuffer}};
            CHECK(device.DispatchCompute(dxil, dxilBindings, 3, nullptr, 0, nullptr, 0, nullptr, 0,
                                         1, 1, 1));
            std::uint32_t dxilOutput[4] = {};
            CHECK(device.ReadBuffer(targetBuffer, dxilOutput, sizeof dxilOutput));
            for (std::uint32_t i = 0; i < 4; ++i) {
                if (dxilOutput[i] != sourceValues[i] + dxilParams.addend) {
                    std::printf("%s: dxil mismatch at %u: %u (expected %u)\n", label, i,
                                dxilOutput[i], sourceValues[i] + dxilParams.addend);
                    return 1;
                }
            }
            CHECK(device.Destroy(paramsBuffer));
            CHECK(device.Destroy(targetBuffer));
            CHECK(device.Destroy(sourceBuffer));
            std::printf("%s: dxil compute ok\n", label);
        } else if (device.BackendType() == Backend::D3D11) {
            CHECK(!device.PrepareComputeProgram(dxil));
            const char* diagnostic = device.ShaderDiagnostic();
            CHECK(diagnostic && std::string(diagnostic) == "compute_dxil_not_supported");
        }
    }
#endif

    CHECK(device.Destroy(buffer));
    CHECK(device.Destroy(texture));
    std::printf("%s: compute contract ok\n", label);
    return 0;
}
} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto null = CreateNullDevice();
    CHECK(null);
    if (const auto result = RunContract(*null, "null", {}))
        return result;

#if defined(_WIN32)
    bool ranReal = false;
    for (const auto backend : {Backend::D3D11, Backend::D3D12}) {
        for (const auto driver : {BackendDriver::Hardware, BackendDriver::Software}) {
            const std::string label = std::string(backend == Backend::D3D11 ? "d3d11" : "d3d12") +
                                      (driver == BackendDriver::Hardware ? "" : "-warp");
            BackendOptions options;
            options.backend = backend;
            options.driver = driver;
            auto created = CreateOffscreenBackendDevice(32, 32, options);
            if (!created) {
                std::printf("%s skipped: %s\n", label.c_str(),
                            created.reason.empty() ? "device unavailable" : created.reason.c_str());
                continue;
            }
            Contract contract;
            contract.executes = true;
            contract.constants = true;
            contract.precompiled = true;
            const auto result = RunContract(*created.device, label.c_str(), contract);
            if (result == 77) {
                std::printf("%s: compute unavailable\n", label.c_str());
                continue;
            }
            if (result)
                return result;
            ranReal = true;
        }
    }
    if (!ranReal)
        std::printf("rhi_compute_contract: no hardware/software D3D compute device available\n");
#endif

#if defined(__APPLE__)
    // S5 preparation: the contract runs unchanged on Metal once the backend
    // implements compute; until then Features().compute is false and the test
    // reports a capability skip instead of pretending to pass.
    {
        BackendOptions options;
        options.backend = Backend::Metal;
        auto created = CreateOffscreenBackendDevice(32, 32, options);
        if (!created) {
            std::printf("metal skipped: %s\n",
                        created.reason.empty() ? "device unavailable" : created.reason.c_str());
        } else {
            Contract contract;
            contract.executes = true;
            contract.constants = true;
            const auto result = RunContract(*created.device, "metal", contract);
            if (result && result != 77)
                return result;
        }
    }
#endif

    std::puts("rhi_compute_contract passed");
    return 0;
}
