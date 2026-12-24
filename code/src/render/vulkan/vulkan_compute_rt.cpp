#include "vulkan_internal.hpp"

#include <algorithm>
#include <cstring>

namespace mikudancestudio::rhi::vk_internal {

bool VulkanDevice::PrepareComputeProgram(const ComputeProgramDesc& description) {
    if (!Live() || description.module.stage != ShaderStage::Compute ||
        description.module.entry.empty()) {
        genericError = "invalid_compute_program";
        return false;
    }
    const auto key = ComputeProgramKey(description);
    if (computePrograms.count(key))
        return true;
    SnapshotBytes spirv;
    if (!detail::CompileSpirv(description.module, spirv, genericError))
        return false;
    if (spirv.size() < 20 || spirv.size() % 4) {
        genericError = "invalid_spirv_size";
        return false;
    }
    ComputeProgram program;
    std::vector<unsigned> slots;
    // Vulkan descriptor binding numbers are not limited to the first 16 slots
    // used by the D3D compute paths. Keep room for larger compute layouts.
    constexpr unsigned kComputeBindingSlots = 32;
    for (const auto& binding : description.bindings) {
        if ((binding.kind != ShaderBindingKind::StorageBuffer &&
             binding.kind != ShaderBindingKind::Constants &&
             binding.kind != ShaderBindingKind::Texture &&
             binding.kind != ShaderBindingKind::StorageTexture &&
             binding.kind != ShaderBindingKind::Sampler &&
             binding.kind != ShaderBindingKind::AccelerationStructure) ||
            binding.slot >= kComputeBindingSlots) {
            genericError = "invalid_compute_binding";
            return false;
        }
        if (binding.kind == ShaderBindingKind::AccelerationStructure && !rayQuerySupported) {
            genericError = "ray_query_not_supported";
            return false;
        }
        if (std::find(slots.begin(), slots.end(), binding.slot) != slots.end()) {
            genericError = "duplicate_compute_binding";
            return false;
        }
        slots.push_back(binding.slot);
        program.bindings.push_back({binding.slot, binding.kind});
    }
    std::vector<std::uint32_t> words(spirv.size() / 4);
    std::memcpy(words.data(), spirv.data(), spirv.size());
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = spirv.size();
    module.pCode = words.data();
    if (!Check(vkCreateShaderModule(native, &module, nullptr, &program.module))) {
        genericError = "compute_shader_module_failed";
        return false;
    }
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (const auto& binding : program.bindings) {
        const auto type =
            binding.kind == ShaderBindingKind::Constants        ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
            : binding.kind == ShaderBindingKind::StorageBuffer  ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
            : binding.kind == ShaderBindingKind::Texture        ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
            : binding.kind == ShaderBindingKind::StorageTexture ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
            : binding.kind == ShaderBindingKind::AccelerationStructure
                ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR
                : VK_DESCRIPTOR_TYPE_SAMPLER;
        bindings.push_back({binding.slot, type, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    }
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = unsigned(bindings.size());
    layout.pBindings = bindings.data();
    if (!Check(vkCreateDescriptorSetLayout(native, &layout, nullptr, &program.layout))) {
        vkDestroyShaderModule(native, program.module, nullptr);
        genericError = "compute_descriptor_layout_failed";
        return false;
    }
    VkPipelineLayoutCreateInfo pipelineLayoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &program.layout;
    if (!Check(vkCreatePipelineLayout(native, &pipelineLayoutInfo, nullptr,
                                      &program.pipelineLayout))) {
        vkDestroyDescriptorSetLayout(native, program.layout, nullptr);
        vkDestroyShaderModule(native, program.module, nullptr);
        genericError = "compute_pipeline_layout_failed";
        return false;
    }
    VkComputePipelineCreateInfo computePipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    computePipeline.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    computePipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    computePipeline.stage.module = program.module;
    computePipeline.stage.pName = description.module.entry.c_str();
    computePipeline.layout = program.pipelineLayout;
    if (!Check(vkCreateComputePipelines(native, VK_NULL_HANDLE, 1, &computePipeline, nullptr,
                                        &program.pipeline))) {
        vkDestroyPipelineLayout(native, program.pipelineLayout, nullptr);
        vkDestroyDescriptorSetLayout(native, program.layout, nullptr);
        vkDestroyShaderModule(native, program.module, nullptr);
        genericError = "compute_pipeline_failed";
        return false;
    }
    computePrograms.emplace(key, std::move(program));
    genericError.clear();
    return true;
}

Handle VulkanDevice::CreateBottomLevelAS(const AccelerationStructureGeometry* geometries,
                                         std::size_t count) {
    if (!Live() || inFrame || !rayQuerySupported || !geometries || !count) {
        genericError = !rayQuerySupported ? "ray_query_not_supported" : "invalid_blas_input";
        return {};
    }
    const auto bufferAddress = [&](VkBuffer buf) -> VkDeviceAddress {
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        info.buffer = buf;
        return vkGetBufferDeviceAddress(native, &info);
    };
    std::vector<Buffer> tempBuffers;
    std::vector<VkAccelerationStructureGeometryKHR> vkGeoms(count);
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(count);
    std::vector<std::uint32_t> maxPrimitives(count);
    const auto cleanupTemps = [&]() {
        for (auto& b : tempBuffers)
            Release(b);
        tempBuffers.clear();
    };
    const VkBufferUsageFlags inputUsage =
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& g = geometries[i];
        if (!g.positions || g.vertexCount < 3 || g.vertexStride < 12) {
            cleanupTemps();
            genericError = "invalid_blas_geometry";
            return {};
        }
        const bool hasIndices = g.indices != nullptr && g.indexCount > 0;
        const std::uint32_t primCount = hasIndices ? (g.indexCount / 3) : (g.vertexCount / 3);
        if (primCount == 0) {
            cleanupTemps();
            genericError = "empty_blas_geometry";
            return {};
        }
        Buffer vbuf;
        if (!AllocateBuffer(VkDeviceSize(g.vertexCount) * 12, inputUsage, vbuf)) {
            cleanupTemps();
            genericError = "blas_vertex_buffer_failed";
            return {};
        }
        auto* dstPos = static_cast<float*>(vbuf.mapped);
        const auto* srcBytes = reinterpret_cast<const std::uint8_t*>(g.positions);
        for (std::uint32_t v = 0; v < g.vertexCount; ++v) {
            std::memcpy(dstPos + std::size_t(v) * 3, srcBytes + std::size_t(v) * g.vertexStride,
                        12);
        }
        const VkDeviceAddress vAddr = bufferAddress(vbuf.native);
        tempBuffers.push_back(vbuf);

        VkDeviceAddress iAddr = 0;
        if (hasIndices) {
            Buffer ibuf;
            if (!AllocateBuffer(VkDeviceSize(primCount) * 3 * sizeof(std::uint32_t), inputUsage,
                                ibuf)) {
                cleanupTemps();
                genericError = "blas_index_buffer_failed";
                return {};
            }
            std::memcpy(ibuf.mapped, g.indices, std::size_t(primCount) * 3 * sizeof(std::uint32_t));
            iAddr = bufferAddress(ibuf.native);
            tempBuffers.push_back(ibuf);
        }

        auto& vg = vkGeoms[i];
        vg = VkAccelerationStructureGeometryKHR{
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        vg.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        vg.flags = g.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
        vg.geometry.triangles.sType =
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        vg.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        vg.geometry.triangles.vertexData.deviceAddress = vAddr;
        vg.geometry.triangles.vertexStride = 12;
        vg.geometry.triangles.maxVertex = g.vertexCount - 1;
        vg.geometry.triangles.indexType =
            hasIndices ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_NONE_KHR;
        vg.geometry.triangles.indexData.deviceAddress = iAddr;

        ranges[i] = {};
        ranges[i].primitiveCount = primCount;
        maxPrimitives[i] = primCount;
    }

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.geometryCount = unsigned(vkGeoms.size());
    buildInfo.pGeometries = vkGeoms.data();

    VkAccelerationStructureBuildSizesInfoKHR sizeInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(native, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                            &buildInfo, maxPrimitives.data(), &sizeInfo);

    Resource r;
    if (!AllocateBuffer(sizeInfo.accelerationStructureSize,
                        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                        r.buffer)) {
        cleanupTemps();
        genericError = "blas_storage_buffer_failed";
        return {};
    }
    VkAccelerationStructureCreateInfoKHR createInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    createInfo.buffer = r.buffer.native;
    createInfo.size = sizeInfo.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (!Check(vkCreateAccelerationStructureKHR(native, &createInfo, nullptr,
                                                &r.accelerationStructure))) {
        Release(r);
        cleanupTemps();
        genericError = "blas_create_failed";
        return {};
    }

    Buffer scratch;
    if (!AllocateBuffer(sizeInfo.buildScratchSize + asScratchAlignment,
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                        scratch)) {
        Release(r);
        cleanupTemps();
        genericError = "blas_scratch_buffer_failed";
        return {};
    }
    const VkDeviceAddress scratchBase = bufferAddress(scratch.native);
    const VkDeviceAddress scratchAligned =
        (scratchBase + asScratchAlignment - 1) & ~VkDeviceAddress(asScratchAlignment - 1);
    buildInfo.dstAccelerationStructure = r.accelerationStructure;
    buildInfo.scratchData.deviceAddress = scratchAligned;

    const VkAccelerationStructureBuildRangeInfoKHR* pRange = ranges.data();
    bool ok = BeginTransfer();
    if (ok) {
        vkCmdBuildAccelerationStructuresKHR(transfer, 1, &buildInfo, &pRange);
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(transfer, &dep);
        ok = FinishTransfer();
    }
    Release(scratch);
    cleanupTemps();
    if (!ok) {
        Release(r);
        genericError = "blas_build_submit_failed";
        return {};
    }
    VkAccelerationStructureDeviceAddressInfoKHR addrInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    addrInfo.accelerationStructure = r.accelerationStructure;
    r.accelerationStructureAddress = vkGetAccelerationStructureDeviceAddressKHR(native, &addrInfo);
    r.uploaded = true;
    genericError.clear();
    return Insert(std::move(r));
}

Handle VulkanDevice::CreateTopLevelAS(const AccelerationStructureInstance* instances,
                                      std::size_t count) {
    if (!Live() || inFrame || !rayQuerySupported || !instances || !count) {
        genericError = !rayQuerySupported ? "ray_query_not_supported" : "invalid_tlas_input";
        return {};
    }
    const auto bufferAddress = [&](VkBuffer buf) -> VkDeviceAddress {
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        info.buffer = buf;
        return vkGetBufferDeviceAddress(native, &info);
    };
    std::vector<VkAccelerationStructureInstanceKHR> vkInstances(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& src = instances[i];
        const auto* blasRes = Find(src.blas);
        if (!blasRes || !blasRes->accelerationStructure || !blasRes->accelerationStructureAddress) {
            genericError = "invalid_tlas_blas_handle";
            return {};
        }
        auto& dst = vkInstances[i];
        dst = {};
        std::memcpy(&dst.transform.matrix[0][0], src.transform, sizeof(float) * 12);
        dst.instanceCustomIndex = src.customIndex & 0x00FFFFFFu;
        dst.mask = src.mask;
        dst.instanceShaderBindingTableRecordOffset = 0;
        dst.flags = src.forceOpaque ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR
                                    : VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        dst.accelerationStructureReference = blasRes->accelerationStructureAddress;
    }

    Buffer instBuf;
    if (!AllocateBuffer(VkDeviceSize(count) * sizeof(VkAccelerationStructureInstanceKHR),
                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                        instBuf)) {
        genericError = "tlas_instance_buffer_failed";
        return {};
    }
    std::memcpy(instBuf.mapped, vkInstances.data(),
                count * sizeof(VkAccelerationStructureInstanceKHR));

    VkAccelerationStructureGeometryKHR vkGeom{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    vkGeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    vkGeom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    vkGeom.geometry.instances.sType =
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    vkGeom.geometry.instances.arrayOfPointers = VK_FALSE;
    vkGeom.geometry.instances.data.deviceAddress = bufferAddress(instBuf.native);

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.geometryCount = 1;
    buildInfo.pGeometries = &vkGeom;

    const std::uint32_t instCount = static_cast<std::uint32_t>(count);
    VkAccelerationStructureBuildSizesInfoKHR sizeInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(native, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                            &buildInfo, &instCount, &sizeInfo);

    Resource r;
    if (!AllocateBuffer(sizeInfo.accelerationStructureSize,
                        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                        r.buffer)) {
        Release(instBuf);
        genericError = "tlas_storage_buffer_failed";
        return {};
    }
    VkAccelerationStructureCreateInfoKHR createInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    createInfo.buffer = r.buffer.native;
    createInfo.size = sizeInfo.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    if (!Check(vkCreateAccelerationStructureKHR(native, &createInfo, nullptr,
                                                &r.accelerationStructure))) {
        Release(r);
        Release(instBuf);
        genericError = "tlas_create_failed";
        return {};
    }

    Buffer scratch;
    if (!AllocateBuffer(sizeInfo.buildScratchSize + asScratchAlignment,
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                        scratch)) {
        Release(r);
        Release(instBuf);
        genericError = "tlas_scratch_buffer_failed";
        return {};
    }
    const VkDeviceAddress scratchBase = bufferAddress(scratch.native);
    const VkDeviceAddress scratchAligned =
        (scratchBase + asScratchAlignment - 1) & ~VkDeviceAddress(asScratchAlignment - 1);
    buildInfo.dstAccelerationStructure = r.accelerationStructure;
    buildInfo.scratchData.deviceAddress = scratchAligned;

    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = instCount;
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;
    bool ok = BeginTransfer();
    if (ok) {
        vkCmdBuildAccelerationStructuresKHR(transfer, 1, &buildInfo, &pRange);
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(transfer, &dep);
        ok = FinishTransfer();
    }
    Release(scratch);
    Release(instBuf);
    if (!ok) {
        Release(r);
        genericError = "tlas_build_submit_failed";
        return {};
    }
    VkAccelerationStructureDeviceAddressInfoKHR addrInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    addrInfo.accelerationStructure = r.accelerationStructure;
    r.accelerationStructureAddress = vkGetAccelerationStructureDeviceAddressKHR(native, &addrInfo);
    r.uploaded = true;
    genericError.clear();
    return Insert(std::move(r));
}

namespace {
constexpr unsigned ComputeBatchSize = 32;
constexpr unsigned ComputeDescriptors = 256;
}

bool VulkanDevice::FinishCompute() {
    if (!FinishTransfer()) {
        genericError = "compute_dispatch_failed";
        return false;
    }
    return !computePool || Check(vkResetDescriptorPool(native, computePool, 0));
}

bool VulkanDevice::DispatchComputeBatch(const ComputeDispatch* dispatches, std::size_t count,
                                        std::uint64_t* gpuNanoseconds) {
    if (!dispatches || !count || !Live() || inFrame)
        return false;
    if (gpuNanoseconds) {
        std::fill_n(gpuNanoseconds, count, 0);
        if (timestampBits && properties.limits.timestampPeriod > 0 && !computeTiming) {
            VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            info.queryCount = ComputeBatchSize * 2;
            if (!Check(vkCreateQueryPool(native, &info, nullptr, &computeTiming)))
                return false;
        }
    }
    const bool timed = gpuNanoseconds && computeTiming;
    std::size_t first = 0;
    while (first < count) {
        if (!BeginTransfer())
            return false;
        if (timed)
            vkCmdResetQueryPool(transfer, computeTiming, 0, ComputeBatchSize * 2);
        unsigned recorded = 0;
        bool valid = true;
        std::size_t descriptors = 0;
        while (first + recorded < count && recorded < ComputeBatchSize) {
            const auto& d = dispatches[first + recorded];
            if (!d.program) {
                genericError = "missing_compute_program";
                valid = false;
                break;
            }
            descriptors += d.program->bindings.size();
            if (recorded && descriptors > ComputeDescriptors)
                break;
            if (timed)
                vkCmdWriteTimestamp2(transfer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, computeTiming,
                                     recorded * 2);
            valid = RecordCompute(*d.program, d.buffers.data(), d.buffers.size(), d.textures.data(),
                                  d.textures.size(), d.storageTextures.data(),
                                  d.storageTextures.size(), d.samplers.data(), d.samplers.size(),
                                  d.groups[0], d.groups[1], d.groups[2],
                                  d.accelerationStructures.data(), d.accelerationStructures.size());
            if (!valid)
                break;
            if (timed)
                vkCmdWriteTimestamp2(transfer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, computeTiming,
                                     recorded * 2 + 1);
            ++recorded;
        }
        // Submit the valid prefix even on a later recording failure. Resource
        // layouts have already advanced, and descriptors live until completion.
        if (!recorded || !FinishCompute() || !valid)
            return false;
        if (timed) {
            std::uint64_t ticks[ComputeBatchSize * 2]{};
            const auto result =
                vkGetQueryPoolResults(native, computeTiming, 0, recorded * 2, sizeof(ticks), ticks,
                                      sizeof(ticks[0]), VK_QUERY_RESULT_64_BIT);
            if (result != VK_NOT_READY && !Check(result))
                return false;
            if (result == VK_SUCCESS) {
                const auto mask = ~std::uint64_t(0) >> (64 - timestampBits);
                for (unsigned i = 0; i < recorded; ++i) {
                    const auto elapsed = (ticks[2 * i + 1] - ticks[2 * i]) & mask;
                    gpuNanoseconds[first + i] =
                        std::uint64_t(double(elapsed) * properties.limits.timestampPeriod);
                }
            }
        }
        first += recorded;
    }
    return true;
}

bool VulkanDevice::DispatchCompute(
    const ComputeProgramDesc& description, const ComputeBinding* bindings, std::size_t bindingCount,
    const ComputeTextureBinding* textureBindings, std::size_t textureCount,
    const ComputeStorageTextureBinding* storageTextures, std::size_t storageTextureCount,
    const ComputeSamplerBinding* samplerBindings, std::size_t samplerCount, std::uint32_t groupsX,
    std::uint32_t groupsY, std::uint32_t groupsZ,
    const ComputeAccelerationStructureBinding* accelerationStructures,
    std::size_t accelerationStructureCount) {
    if (!BeginTransfer()) {
        genericError = "compute_command_begin_failed";
        return false;
    }
    const bool ok =
        RecordCompute(description, bindings, bindingCount, textureBindings, textureCount,
                      storageTextures, storageTextureCount, samplerBindings, samplerCount, groupsX,
                      groupsY, groupsZ, accelerationStructures, accelerationStructureCount);
    return ok && FinishCompute();
}

bool VulkanDevice::RecordCompute(
    const ComputeProgramDesc& description, const ComputeBinding* bindings, std::size_t bindingCount,
    const ComputeTextureBinding* textureBindings, std::size_t textureCount,
    const ComputeStorageTextureBinding* storageTextures, std::size_t storageTextureCount,
    const ComputeSamplerBinding* samplerBindings, std::size_t samplerCount, std::uint32_t groupsX,
    std::uint32_t groupsY, std::uint32_t groupsZ,
    const ComputeAccelerationStructureBinding* accelerationStructures,
    std::size_t accelerationStructureCount) {
    const auto key = ComputeProgramKey(description);
    const auto found = computePrograms.find(key);
    if (found == computePrograms.end() || inFrame || !Live() || !groupsX || !groupsY || !groupsZ) {
        genericError = "compute_dispatch_not_supported";
        return false;
    }
    auto& program = found->second;
    std::size_t expectedBuffers = 0, expectedTextures = 0, expectedStorageTextures = 0,
                expectedSamplers = 0, expectedAS = 0;
    for (const auto& binding : program.bindings) {
        if (binding.kind == ShaderBindingKind::Constants ||
            binding.kind == ShaderBindingKind::StorageBuffer)
            ++expectedBuffers;
        else if (binding.kind == ShaderBindingKind::Texture)
            ++expectedTextures;
        else if (binding.kind == ShaderBindingKind::StorageTexture)
            ++expectedStorageTextures;
        else if (binding.kind == ShaderBindingKind::Sampler)
            ++expectedSamplers;
        else if (binding.kind == ShaderBindingKind::AccelerationStructure)
            ++expectedAS;
    }
    if (bindingCount != expectedBuffers || textureCount != expectedTextures ||
        storageTextureCount != expectedStorageTextures || samplerCount != expectedSamplers ||
        accelerationStructureCount != expectedAS || (expectedBuffers && !bindings) ||
        (expectedTextures && !textureBindings) || (expectedStorageTextures && !storageTextures) ||
        (expectedSamplers && !samplerBindings) || (expectedAS && !accelerationStructures)) {
        genericError = "compute_binding_count_mismatch";
        return false;
    }

    const auto findBuffer = [&](unsigned slot) -> const ComputeBinding* {
        for (std::size_t i = 0; i < bindingCount; ++i)
            if (bindings[i].slot == slot)
                return &bindings[i];
        return nullptr;
    };
    const auto findTexture = [&](unsigned slot) -> const ComputeTextureBinding* {
        for (std::size_t i = 0; i < textureCount; ++i)
            if (textureBindings[i].slot == slot)
                return &textureBindings[i];
        return nullptr;
    };
    const auto findStorageTexture = [&](unsigned slot) -> const ComputeStorageTextureBinding* {
        for (std::size_t i = 0; i < storageTextureCount; ++i)
            if (storageTextures[i].slot == slot)
                return &storageTextures[i];
        return nullptr;
    };
    const auto findSampler = [&](unsigned slot) -> const ComputeSamplerBinding* {
        for (std::size_t i = 0; i < samplerCount; ++i)
            if (samplerBindings[i].slot == slot)
                return &samplerBindings[i];
        return nullptr;
    };
    const auto findAS = [&](unsigned slot) -> const ComputeAccelerationStructureBinding* {
        for (std::size_t i = 0; i < accelerationStructureCount; ++i)
            if (accelerationStructures[i].slot == slot)
                return &accelerationStructures[i];
        return nullptr;
    };

    for (const auto& binding : program.bindings) {
        if (binding.kind == ShaderBindingKind::Constants) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = value ? Find(value->buffer) : nullptr;
            if (!resource || !resource->buffer.native ||
                resource->description.usage != BufferUsage::Uniform) {
                genericError = "compute_constant_buffer_required";
                return false;
            }
        } else if (binding.kind == ShaderBindingKind::StorageBuffer) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = value ? Find(value->buffer) : nullptr;
            if (!resource || !resource->buffer.native ||
                resource->description.usage != BufferUsage::Storage) {
                genericError = "compute_storage_buffer_required";
                return false;
            }
        } else if (binding.kind == ShaderBindingKind::Texture) {
            const auto* value = findTexture(binding.slot);
            auto* resource = value ? Find(value->texture) : nullptr;
            const auto* target = value ? passes.Description(value->texture) : nullptr;
            if (!resource || !resource->image ||
                (target ? !passes.CanSampleOutsidePass(value->texture) : !resource->uploaded)) {
                genericError = "compute_sampled_texture_required";
                return false;
            }
        } else if (binding.kind == ShaderBindingKind::StorageTexture) {
            const auto* value = findStorageTexture(binding.slot);
            auto* resource = value ? Find(value->texture) : nullptr;
            if (!resource || !resource->image || !resource->texture.storage) {
                genericError = "compute_storage_texture_required";
                return false;
            }
        } else if (binding.kind == ShaderBindingKind::Sampler) {
            if (!findSampler(binding.slot)) {
                genericError = "compute_sampler_required";
                return false;
            }
        } else if (binding.kind == ShaderBindingKind::AccelerationStructure) {
            const auto* value = findAS(binding.slot);
            auto* resource = value ? Find(value->accelerationStructure) : nullptr;
            if (!rayQuerySupported || !resource || !resource->accelerationStructure) {
                genericError = "compute_acceleration_structure_required";
                return false;
            }
        }
    }

    if (!computePool) {
        std::vector<VkDescriptorPoolSize> sizes = {
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, ComputeDescriptors},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, ComputeDescriptors},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, ComputeDescriptors},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, ComputeDescriptors},
            {VK_DESCRIPTOR_TYPE_SAMPLER, ComputeDescriptors}};
        if (rayQuerySupported)
            sizes.push_back({VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, ComputeDescriptors});
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = ComputeBatchSize;
        info.poolSizeCount = unsigned(sizes.size());
        info.pPoolSizes = sizes.data();
        if (!Check(vkCreateDescriptorPool(native, &info, nullptr, &computePool))) {
            genericError = "compute_descriptor_pool_failed";
            return false;
        }
    }
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = computePool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &program.layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!Check(vkAllocateDescriptorSets(native, &allocate, &set))) {
        genericError = "compute_descriptor_set_failed";
        return false;
    }

    std::vector<VkDescriptorBufferInfo> bufferInfos(program.bindings.size());
    std::vector<VkDescriptorImageInfo> imageInfos(textureCount);
    std::vector<VkDescriptorImageInfo> storageImageInfos(storageTextureCount);
    std::vector<VkDescriptorImageInfo> samplerInfos(samplerCount);
    std::vector<VkAccelerationStructureKHR> asHandles(accelerationStructureCount);
    std::vector<VkWriteDescriptorSetAccelerationStructureKHR> asWrites(accelerationStructureCount);
    std::vector<VkWriteDescriptorSet> writes(program.bindings.size());
    std::size_t imageIndex = 0, storageImageIndex = 0, samplerIndex = 0, asIndex = 0;
    for (std::size_t i = 0; i < program.bindings.size(); ++i) {
        const auto& binding = program.bindings[i];
        auto& write = writes[i];
        write = VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = binding.slot;
        write.descriptorCount = 1;
        if (binding.kind == ShaderBindingKind::Constants ||
            binding.kind == ShaderBindingKind::StorageBuffer) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = Find(value->buffer);
            bufferInfos[i] = {resource->buffer.native, 0, VK_WHOLE_SIZE};
            write.descriptorType = binding.kind == ShaderBindingKind::Constants
                                       ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                       : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo = &bufferInfos[i];
        } else if (binding.kind == ShaderBindingKind::Texture) {
            const auto* value = findTexture(binding.slot);
            auto* resource = Find(value->texture);
            imageInfos[imageIndex] = {VK_NULL_HANDLE, resource->view,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            write.pImageInfo = &imageInfos[imageIndex];
            ++imageIndex;
        } else if (binding.kind == ShaderBindingKind::StorageTexture) {
            const auto* value = findStorageTexture(binding.slot);
            auto* resource = Find(value->texture);
            storageImageInfos[storageImageIndex] = {VK_NULL_HANDLE, resource->view,
                                                    VK_IMAGE_LAYOUT_GENERAL};
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            write.pImageInfo = &storageImageInfos[storageImageIndex];
            ++storageImageIndex;
        } else if (binding.kind == ShaderBindingKind::AccelerationStructure) {
            const auto* value = findAS(binding.slot);
            auto* resource = Find(value->accelerationStructure);
            asHandles[asIndex] = resource->accelerationStructure;
            asWrites[asIndex] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
            asWrites[asIndex].accelerationStructureCount = 1;
            asWrites[asIndex].pAccelerationStructures = &asHandles[asIndex];
            write.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            write.pNext = &asWrites[asIndex];
            ++asIndex;
        } else {
            const auto* value = findSampler(binding.slot);
            samplerInfos[samplerIndex] = {Sampler(value->sampler), VK_NULL_HANDLE,
                                          VK_IMAGE_LAYOUT_UNDEFINED};
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            write.pImageInfo = &samplerInfos[samplerIndex];
            ++samplerIndex;
        }
    }
    if (!writes.empty())
        vkUpdateDescriptorSets(native, unsigned(writes.size()), writes.data(), 0, nullptr);

    for (std::size_t i = 0; i < textureCount; ++i) {
        auto* resource = Find(textureBindings[i].texture);
        Barrier(transfer, *resource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    for (std::size_t i = 0; i < storageTextureCount; ++i) {
        auto* resource = Find(storageTextures[i].texture);
        Barrier(transfer, *resource, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    }
    vkCmdBindPipeline(transfer, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline);
    if (!program.bindings.empty())
        vkCmdBindDescriptorSets(transfer, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipelineLayout, 0,
                                1, &set, 0, nullptr);
    vkCmdDispatch(transfer, groupsX, groupsY, groupsZ);
    std::vector<VkBufferMemoryBarrier2> barriers;
    for (const auto& binding : program.bindings) {
        if (binding.kind != ShaderBindingKind::StorageBuffer)
            continue;
        const auto* value = findBuffer(binding.slot);
        auto* resource = Find(value->buffer);
        VkBufferMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
        // Storage buffers can be consumed by a later compute pass without a
        // host read (or another upload) between the two dispatches.
        barrier.dstStageMask =
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
        barrier.dstAccessMask =
            VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = resource->buffer.native;
        barrier.offset = 0;
        barrier.size = VK_WHOLE_SIZE;
        barriers.push_back(barrier);
    }
    if (!barriers.empty()) {
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.bufferMemoryBarrierCount = unsigned(barriers.size());
        dependency.pBufferMemoryBarriers = barriers.data();
        vkCmdPipelineBarrier2(transfer, &dependency);
    }
    for (std::size_t i = 0; i < storageTextureCount; ++i) {
        auto* resource = Find(storageTextures[i].texture);
        Barrier(transfer, *resource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                    VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
    }
    genericError.clear();
    return true;
}

ComputeToken VulkanDevice::DispatchComputeAsync(
    const ComputeProgramDesc& description, const ComputeBinding* bindings, std::size_t bindingCount,
    const ComputeTextureBinding* textureBindings, std::size_t textureCount,
    const ComputeStorageTextureBinding* storageTextures, std::size_t storageTextureCount,
    const ComputeSamplerBinding* samplerBindings, std::size_t samplerCount, std::uint32_t groupsX,
    std::uint32_t groupsY, std::uint32_t groupsZ, CompletionToken waitFor,
    const ComputeAccelerationStructureBinding* accelerationStructures,
    std::size_t accelerationStructureCount) {
    const auto key = ComputeProgramKey(description);
    const auto found = computePrograms.find(key);
    if (found == computePrograms.end() || inFrame || !Live() || !asyncComputeSupported ||
        !computeQueue || !asyncCommand || !asyncFence || !groupsX || !groupsY || !groupsZ) {
        genericError = "async_compute_not_supported";
        return {};
    }
    if (asyncCompleted < asyncIssued) {
        const auto status = vkGetFenceStatus(native, asyncFence);
        if (status == VK_SUCCESS)
            asyncCompleted = asyncIssued;
        else if (status == VK_NOT_READY) {
            genericError = "compute_async_busy";
            return {};
        } else if (!Check(status)) {
            genericError = "compute_async_fence_failed";
            return {};
        }
    }
    if (asyncCompleted >= asyncIssued && asyncDescriptorPool)
        vkResetDescriptorPool(native, asyncDescriptorPool, 0);
    auto& program = found->second;
    std::size_t expectedBuffers = 0, expectedTextures = 0, expectedStorageTextures = 0,
                expectedSamplers = 0, expectedAS = 0;
    for (const auto& binding : program.bindings) {
        if (binding.kind == ShaderBindingKind::Constants ||
            binding.kind == ShaderBindingKind::StorageBuffer)
            ++expectedBuffers;
        else if (binding.kind == ShaderBindingKind::Texture)
            ++expectedTextures;
        else if (binding.kind == ShaderBindingKind::StorageTexture)
            ++expectedStorageTextures;
        else if (binding.kind == ShaderBindingKind::Sampler)
            ++expectedSamplers;
        else if (binding.kind == ShaderBindingKind::AccelerationStructure)
            ++expectedAS;
    }
    if (bindingCount != expectedBuffers || textureCount != expectedTextures ||
        storageTextureCount != expectedStorageTextures || samplerCount != expectedSamplers ||
        accelerationStructureCount != expectedAS || (expectedBuffers && !bindings) ||
        (expectedTextures && !textureBindings) || (expectedStorageTextures && !storageTextures) ||
        (expectedSamplers && !samplerBindings) || (expectedAS && !accelerationStructures)) {
        genericError = "compute_binding_count_mismatch";
        return {};
    }

    const auto findBuffer = [&](unsigned slot) -> const ComputeBinding* {
        for (std::size_t i = 0; i < bindingCount; ++i)
            if (bindings[i].slot == slot)
                return &bindings[i];
        return nullptr;
    };
    const auto findTexture = [&](unsigned slot) -> const ComputeTextureBinding* {
        for (std::size_t i = 0; i < textureCount; ++i)
            if (textureBindings[i].slot == slot)
                return &textureBindings[i];
        return nullptr;
    };
    const auto findStorageTexture = [&](unsigned slot) -> const ComputeStorageTextureBinding* {
        for (std::size_t i = 0; i < storageTextureCount; ++i)
            if (storageTextures[i].slot == slot)
                return &storageTextures[i];
        return nullptr;
    };
    const auto findSampler = [&](unsigned slot) -> const ComputeSamplerBinding* {
        for (std::size_t i = 0; i < samplerCount; ++i)
            if (samplerBindings[i].slot == slot)
                return &samplerBindings[i];
        return nullptr;
    };
    const auto findAS = [&](unsigned slot) -> const ComputeAccelerationStructureBinding* {
        for (std::size_t i = 0; i < accelerationStructureCount; ++i)
            if (accelerationStructures[i].slot == slot)
                return &accelerationStructures[i];
        return nullptr;
    };

    for (const auto& binding : program.bindings) {
        if (binding.kind == ShaderBindingKind::Constants) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = value ? Find(value->buffer) : nullptr;
            if (!resource || !resource->buffer.native ||
                resource->description.usage != BufferUsage::Uniform) {
                genericError = "compute_constant_buffer_required";
                return {};
            }
        } else if (binding.kind == ShaderBindingKind::StorageBuffer) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = value ? Find(value->buffer) : nullptr;
            if (!resource || !resource->buffer.native ||
                resource->description.usage != BufferUsage::Storage) {
                genericError = "compute_storage_buffer_required";
                return {};
            }
        } else if (binding.kind == ShaderBindingKind::Texture) {
            const auto* value = findTexture(binding.slot);
            auto* resource = value ? Find(value->texture) : nullptr;
            const auto* target = value ? passes.Description(value->texture) : nullptr;
            if (!resource || !resource->image ||
                (target ? !passes.CanSampleOutsidePass(value->texture) : !resource->uploaded)) {
                genericError = "compute_sampled_texture_required";
                return {};
            }
        } else if (binding.kind == ShaderBindingKind::StorageTexture) {
            const auto* value = findStorageTexture(binding.slot);
            auto* resource = value ? Find(value->texture) : nullptr;
            if (!resource || !resource->image || !resource->texture.storage) {
                genericError = "compute_storage_texture_required";
                return {};
            }
        } else if (binding.kind == ShaderBindingKind::Sampler) {
            if (!findSampler(binding.slot)) {
                genericError = "compute_sampler_required";
                return {};
            }
        } else if (binding.kind == ShaderBindingKind::AccelerationStructure) {
            const auto* value = findAS(binding.slot);
            auto* resource = value ? Find(value->accelerationStructure) : nullptr;
            if (!rayQuerySupported || !resource || !resource->accelerationStructure) {
                genericError = "compute_acceleration_structure_required";
                return {};
            }
        }
    }

    if (!asyncDescriptorPool) {
        std::vector<VkDescriptorPoolSize> sizes = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64},
                                                   {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64},
                                                   {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 64},
                                                   {VK_DESCRIPTOR_TYPE_SAMPLER, 64}};
        if (rayQuerySupported)
            sizes.push_back({VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 64});
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = 64;
        info.poolSizeCount = unsigned(sizes.size());
        info.pPoolSizes = sizes.data();
        if (!Check(vkCreateDescriptorPool(native, &info, nullptr, &asyncDescriptorPool))) {
            genericError = "compute_descriptor_pool_failed";
            return {};
        }
    }
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = asyncDescriptorPool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &program.layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!Check(vkAllocateDescriptorSets(native, &allocate, &set))) {
        genericError = "compute_descriptor_set_failed";
        return {};
    }

    std::vector<VkDescriptorBufferInfo> bufferInfos(program.bindings.size());
    std::vector<VkDescriptorImageInfo> imageInfos(textureCount);
    std::vector<VkDescriptorImageInfo> storageImageInfos(storageTextureCount);
    std::vector<VkDescriptorImageInfo> samplerInfos(samplerCount);
    std::vector<VkAccelerationStructureKHR> asHandles(accelerationStructureCount);
    std::vector<VkWriteDescriptorSetAccelerationStructureKHR> asWrites(accelerationStructureCount);
    std::vector<VkWriteDescriptorSet> writes(program.bindings.size());
    std::size_t imageIndex = 0, storageImageIndex = 0, samplerIndex = 0, asIndex = 0;
    for (std::size_t i = 0; i < program.bindings.size(); ++i) {
        const auto& binding = program.bindings[i];
        auto& write = writes[i];
        write = VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = binding.slot;
        write.descriptorCount = 1;
        if (binding.kind == ShaderBindingKind::Constants ||
            binding.kind == ShaderBindingKind::StorageBuffer) {
            const auto* value = findBuffer(binding.slot);
            auto* resource = Find(value->buffer);
            bufferInfos[i] = {resource->buffer.native, 0, VK_WHOLE_SIZE};
            write.descriptorType = binding.kind == ShaderBindingKind::Constants
                                       ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                       : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo = &bufferInfos[i];
        } else if (binding.kind == ShaderBindingKind::Texture) {
            const auto* value = findTexture(binding.slot);
            auto* resource = Find(value->texture);
            imageInfos[imageIndex] = {VK_NULL_HANDLE, resource->view,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            write.pImageInfo = &imageInfos[imageIndex];
            ++imageIndex;
        } else if (binding.kind == ShaderBindingKind::StorageTexture) {
            const auto* value = findStorageTexture(binding.slot);
            auto* resource = Find(value->texture);
            storageImageInfos[storageImageIndex] = {VK_NULL_HANDLE, resource->view,
                                                    VK_IMAGE_LAYOUT_GENERAL};
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            write.pImageInfo = &storageImageInfos[storageImageIndex];
            ++storageImageIndex;
        } else if (binding.kind == ShaderBindingKind::AccelerationStructure) {
            const auto* value = findAS(binding.slot);
            auto* resource = Find(value->accelerationStructure);
            asHandles[asIndex] = resource->accelerationStructure;
            asWrites[asIndex] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
            asWrites[asIndex].accelerationStructureCount = 1;
            asWrites[asIndex].pAccelerationStructures = &asHandles[asIndex];
            write.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            write.pNext = &asWrites[asIndex];
            ++asIndex;
        } else {
            const auto* value = findSampler(binding.slot);
            samplerInfos[samplerIndex] = {Sampler(value->sampler), VK_NULL_HANDLE,
                                          VK_IMAGE_LAYOUT_UNDEFINED};
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            write.pImageInfo = &samplerInfos[samplerIndex];
            ++samplerIndex;
        }
    }
    if (!writes.empty())
        vkUpdateDescriptorSets(native, unsigned(writes.size()), writes.data(), 0, nullptr);

    if (!Check(vkResetCommandPool(native, asyncPool, 0))) {
        genericError = "compute_async_pool_reset_failed";
        return {};
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!Check(vkBeginCommandBuffer(asyncCommand, &begin))) {
        genericError = "compute_async_command_begin_failed";
        return {};
    }
    for (std::size_t i = 0; i < textureCount; ++i) {
        auto* resource = Find(textureBindings[i].texture);
        Barrier(asyncCommand, *resource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    for (std::size_t i = 0; i < storageTextureCount; ++i) {
        auto* resource = Find(storageTextures[i].texture);
        Barrier(asyncCommand, *resource, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    }
    vkCmdBindPipeline(asyncCommand, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline);
    if (!program.bindings.empty())
        vkCmdBindDescriptorSets(asyncCommand, VK_PIPELINE_BIND_POINT_COMPUTE,
                                program.pipelineLayout, 0, 1, &set, 0, nullptr);
    vkCmdDispatch(asyncCommand, groupsX, groupsY, groupsZ);
    std::vector<VkBufferMemoryBarrier2> barriers;
    for (const auto& binding : program.bindings) {
        if (binding.kind != ShaderBindingKind::StorageBuffer)
            continue;
        const auto* value = findBuffer(binding.slot);
        auto* resource = Find(value->buffer);
        VkBufferMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
        barrier.dstStageMask =
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
        barrier.dstAccessMask =
            VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = resource->buffer.native;
        barrier.offset = 0;
        barrier.size = VK_WHOLE_SIZE;
        barriers.push_back(barrier);
    }
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.bufferMemoryBarrierCount = unsigned(barriers.size());
    dependency.pBufferMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(asyncCommand, &dependency);
    if (!Check(vkEndCommandBuffer(asyncCommand))) {
        genericError = "compute_async_command_end_failed";
        return {};
    }
    VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    command.commandBuffer = asyncCommand;
    VkSemaphoreSubmitInfo waits[2]{};
    unsigned waitCount = 0;
    if (waitFor) {
        if (waitFor.device != identity) {
            genericError = "compute_wait_device_mismatch";
            return {};
        }
        waits[waitCount].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        waits[waitCount].semaphore = timeline;
        waits[waitCount].value = waitFor.value;
        waits[waitCount].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        ++waitCount;
    }
    const auto nextValue = asyncIssued + 1;
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = computeTimeline;
    signal.value = nextValue;
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &command;
    submit.signalSemaphoreInfoCount = computeTimeline ? 1 : 0;
    submit.pSignalSemaphoreInfos = computeTimeline ? &signal : nullptr;
    if (waitCount) {
        submit.waitSemaphoreInfoCount = waitCount;
        submit.pWaitSemaphoreInfos = waits;
    }
    if (!Check(vkResetFences(native, 1, &asyncFence)) ||
        !Check(vkQueueSubmit2(computeQueue, 1, &submit, asyncFence))) {
        genericError = "compute_async_submit_failed";
        return {};
    }
    asyncIssued = nextValue;
    for (std::size_t i = 0; i < storageTextureCount; ++i)
        Find(storageTextures[i].texture)->lastAsyncWrite = nextValue;
    genericError.clear();
    return {identity, asyncIssued};
}

void VulkanDevice::SetComputeWait(ComputeToken token) {
    computeWait =
        token && token.device == identity && token.value <= asyncIssued ? token : ComputeToken{};
}

CompletionState VulkanDevice::PollCompute(ComputeToken token) {
    if (token.device != identity || !token.value || token.value > asyncIssued || !asyncFence)
        return CompletionState::Invalid;
    if (lost)
        return CompletionState::DeviceLost;
    if (token.value <= asyncCompleted)
        return CompletionState::Complete;
    const auto status = vkGetFenceStatus(native, asyncFence);
    if (status == VK_SUCCESS) {
        asyncCompleted = asyncIssued;
        return CompletionState::Complete;
    }
    if (status == VK_NOT_READY)
        return CompletionState::Pending;
    return lost ? CompletionState::DeviceLost : CompletionState::Invalid;
}

bool VulkanDevice::WaitCompute(ComputeToken token, std::uint32_t timeout) {
    if (token.device != identity || !token.value || token.value > asyncIssued || !asyncFence ||
        lost)
        return false;
    if (token.value <= asyncCompleted)
        return true;
    VkFence fences[1] = {asyncFence};
    const auto result =
        vkWaitForFences(native, 1, fences, VK_TRUE, std::uint64_t(timeout) * 1000000);
    if (!Check(result))
        return false;
    asyncCompleted = asyncIssued;
    return true;
}

} // namespace mikudancestudio::rhi::vk_internal
