#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_shader.hpp"

#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#include "ray_builtin_spirv.hpp"
#endif
#ifdef _WIN32
#include "ray_hiz.hpp"
#endif

#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace mikudancestudio::rt {
namespace {

using Row = std::array<float, 4>;

struct alignas(16) HiZDispatchParams {
    std::uint32_t triangles = 0;
    std::uint32_t boxes = 0;
    std::uint32_t dispatchWidth = 1;
    std::uint32_t unused0 = 0;
    std::uint32_t unused1 = 0;
    std::uint32_t dispatchHeight = 1;
    std::uint32_t unused2 = 0;
    std::uint32_t unused3 = 4;
};

const char* ApiName(rhi::Backend backend) {
    switch (backend) {
    case rhi::Backend::Vulkan:
        return "Vulkan";
    case rhi::Backend::D3D12:
        return "D3D12";
    case rhi::Backend::D3D11:
        return "D3D11";
    case rhi::Backend::D3D9:
        return "D3D9";
    case rhi::Backend::Metal:
        return "Metal";
    default:
        return "null";
    }
}

class HiZWorker {
    rhi::OffscreenBackendDevice backend_;
    rhi::ComputeProgramDesc program_;
    rhi::ComputeBinding buffers_[3]{};
    std::size_t outputCapacity_ = 0;

    void BuildProgram() {
        using K = rhi::ShaderBindingKind;
        const auto type = backend_.device->BackendType();
        const bool vulkan = type == rhi::Backend::Vulkan;
        program_.name = "Ray Hi-Z";
        program_.module.entry = "HiZCS";
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
        if (vulkan) {
            const auto* data = reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hiz_cs);
            program_.module.spirv.assign(data, data + sizeof(rhi::spirv::ray_hiz_cs));
        }
#endif
#if defined(_WIN32)
        if (!vulkan) {
            program_.module.hlsl.assign(reinterpret_cast<const char*>(rhi::hlsl::ray_hiz_cs),
                                        rhi::hlsl::ray_hiz_cs_size);
        }
#endif
        if (program_.module.spirv.empty() && program_.module.hlsl.empty())
            throw std::runtime_error("Ray Hi-Z shader not built");
        program_.bindings = {{K::StorageBuffer, 0, 4},
                             {K::StorageBuffer, 1, 4},
                             {K::Constants, 2, 4, sizeof(HiZDispatchParams)}};
        if (!backend_.device->PrepareComputeProgram(program_))
            throw std::runtime_error(
                std::string(ApiName(type)) +
                " Ray Hi-Z pipeline creation failed: " + backend_.device->ShaderDiagnostic());
    }

public:
    explicit HiZWorker(rhi::BackendOptions options) {
        options.surface.reset();
        if (options.backend == rhi::Backend::D3D9)
            options.backend = rhi::Backend::D3D11;
        backend_ = rhi::CreateOffscreenBackendDevice(1, 1, options);
        if (!backend_)
            throw std::runtime_error(std::string(ApiName(options.backend)) +
                                     " compute device: " + backend_.reason);
        const auto caps = backend_.device->Features();
        if (!caps.compute)
            throw std::runtime_error(std::string(ApiName(options.backend)) +
                                     " device lacks compute");
        if (options.backend == rhi::Backend::Vulkan && caps.softwareDevice &&
            options.driver != rhi::BackendDriver::Software)
            throw std::runtime_error("Vulkan hardware compute adapter unavailable");
        BuildProgram();
    }

    ~HiZWorker() {
        if (!backend_.device)
            return;
        for (auto& binding : buffers_) {
            if (binding.buffer)
                backend_.device->Destroy(binding.buffer);
        }
    }

    HiZWorker(const HiZWorker&) = delete;
    HiZWorker& operator=(const HiZWorker&) = delete;

    void Run(const std::vector<Row>& rows, unsigned triangles, std::vector<std::uint32_t>& hidden) {
        auto& device = *backend_.device;
        if (buffers_[0].buffer)
            device.Destroy(buffers_[0].buffer);
        buffers_[0] = {};

        using U = rhi::BufferUsage;
        rhi::BufferDesc geometry;
        geometry.usage = U::Storage;
        geometry.size = rows.size() * sizeof(Row);
        geometry.stride = sizeof(Row);
        buffers_[0] = {0, device.CreateBuffer(geometry, rows.data())};

        const std::size_t outputBytes = hidden.size() * sizeof(std::uint32_t);
        if (outputBytes > outputCapacity_) {
            if (buffers_[1].buffer)
                device.Destroy(buffers_[1].buffer);
            rhi::BufferDesc out;
            out.usage = U::Storage;
            out.size = outputBytes;
            out.stride = sizeof(std::uint32_t);
            buffers_[1] = {1, device.CreateBuffer(out)};
            outputCapacity_ = outputBytes;
        }
        if (!buffers_[2].buffer) {
            rhi::BufferDesc params;
            params.usage = U::Uniform;
            params.size = sizeof(HiZDispatchParams);
            params.dynamic = true;
            buffers_[2] = {2, device.CreateBuffer(params)};
        }
        if (!buffers_[0].buffer || !buffers_[1].buffer || !buffers_[2].buffer)
            throw std::runtime_error(std::string("Ray Hi-Z buffer allocation failed: ") +
                                     device.ShaderDiagnostic());

        const HiZDispatchParams params{triangles, static_cast<std::uint32_t>(hidden.size())};
        if (!device.Upload(buffers_[2].buffer, 0, &params, sizeof(params)))
            throw std::runtime_error("Ray Hi-Z parameters upload failed: " +
                                     std::string(device.ShaderDiagnostic()));
        // One workgroup builds and queries the complete hierarchy.
        if (!device.DispatchCompute(program_, buffers_, 3, nullptr, 0, nullptr, 0, nullptr, 0, 1, 1,
                                    1))
            throw std::runtime_error("Ray Hi-Z dispatch failed: " +
                                     std::string(device.ShaderDiagnostic()));
        if (!device.ReadBuffer(buffers_[1].buffer, hidden.data(), outputBytes))
            throw std::runtime_error("Ray Hi-Z readback failed: " +
                                     std::string(device.ShaderDiagnostic()));
    }
};

std::unique_ptr<HiZWorker> OpenHiZWorker(const rhi::BackendOptions& backend) {
    if (backend.driver == rhi::BackendDriver::Software) {
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
        if (backend.backend == rhi::Backend::Vulkan)
            return std::make_unique<HiZWorker>(backend);
#endif
        throw std::runtime_error("Ray Hi-Z requires a hardware graphics adapter");
    }
    if (backend.backend == rhi::Backend::D3D12) {
        try {
            return std::make_unique<HiZWorker>(backend);
        } catch (const std::runtime_error&) {
            auto fallback = backend;
            fallback.backend = rhi::Backend::D3D11;
            return std::make_unique<HiZWorker>(fallback);
        }
    }
    if (backend.backend == rhi::Backend::D3D9 || backend.backend == rhi::Backend::D3D11)
        return std::make_unique<HiZWorker>(backend);
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    try {
        return std::make_unique<HiZWorker>(backend);
    } catch (const std::runtime_error&) {
#if defined(_WIN32)
        auto fallback = backend;
        fallback.backend = rhi::Backend::D3D11;
        return std::make_unique<HiZWorker>(fallback);
#else
        throw;
#endif
    }
#elif defined(_WIN32)
    return std::make_unique<HiZWorker>(backend);
#else
    throw std::runtime_error("Ray Hi-Z requires a compute backend in this build");
#endif
}

} // namespace

bool DispatchHiZ(const rhi::BackendOptions& options, const std::vector<Row>& rows,
                 unsigned triangles, std::vector<std::uint32_t>& hidden) {
    if (hidden.empty() ||
        hidden.size() > std::numeric_limits<std::uint32_t>::max() / sizeof(Row) / 2 ||
        rows.size() != 1 + std::size_t(triangles) * 3 + hidden.size() * 2 ||
        rows.size() > std::numeric_limits<std::uint32_t>::max() / sizeof(Row))
        return false;
    // A worker owns its compute device on the calling RHI thread. Never
    // replace the tracing pipeline or share its history buffers with raster.
    static thread_local std::unique_ptr<HiZWorker> worker;
    static thread_local rhi::BackendOptions current;
    try {
        if (!worker || current.backend != options.backend || current.driver != options.driver ||
            current.vulkanLibrary != options.vulkanLibrary) {
            current = options;
            current.surface.reset();
            worker = OpenHiZWorker(current);
        }
        worker->Run(rows, triangles, hidden);
        return true;
    } catch (const std::runtime_error&) {
        worker.reset();
        return false;
    }
}

} // namespace mikudancestudio::rt
