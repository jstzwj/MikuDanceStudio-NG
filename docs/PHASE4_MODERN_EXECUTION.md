# Phase 4：现代执行能力设计

> 状态：Vulkan compute 已实现（storage/constant buffer + sampled texture/sampler +
> storage texture/UAV + dispatch + 同步回读 + 显式 host barrier + 异步 compute 队列/fence）；
> Null 提供 compute 契约验证；native subpass 尚未实现。
> 公共 RenderGraph 的 Phase 1–3 见 [公共 RenderGraph](RENDER_GRAPH.md)。
>
> 已落地：
> - `rhi::ComputeProgramDesc` / `ComputeBinding` / `ComputeTextureBinding` / `ComputeSamplerBinding`、`BufferUsage::Storage`、`Device::PrepareComputeProgram/DispatchCompute/ReadBuffer`。
> - Vulkan：storage/uniform buffer、sampled texture/sampler、storage texture/UAV、compute pipeline、dispatch、host barrier、buffer/texture 回读、异步 compute 队列与 fence、可选等待图形 fence 的跨队列依赖；`Features().compute = true`，有第二队列时 `asyncCompute = true`。
> - Null：公共 `GraphicsHost(Null)`、RenderGraph clear、同步/异步 compute 命令/资源契约与回读（不执行 GPU 计算）。
> - 公共：`Graphics::CreateBuffer`（含 Structured/Constant）、`CreateComputeProgram`、`CreateComputeTexture`、`DispatchCompute`、`WriteBuffer`、`ReadBuffer`、`ReadComputeTexture`；compute 支持多个 storage buffer、constant buffer、immutable RGBA8 纹理采样与 sampler、storage texture/UAV 输出。
> - 测试：`graphics_compute_test`（Vulkan 计算 64 个元素回读 + RenderGraph compute pass +
> 非阻塞 CommandBuffer 提交）、
>   `graphics_null_smoke_test`（公共 Null RenderGraph/compute）、`rhi_compute_contract_test`
>   （Null RHI 契约）。
> - `RenderGraphStats` 的 dependency/merge/store 诊断与 `mergeAdjacentPasses` 图级边界削减测试。

## 1. 目标

在公共 RenderGraph 之上补齐四类现代执行能力：

1. **Compute**：compute program、storage/uniform buffer、sampled texture/sampler、dispatch。
2. **异步执行**：compute 队列与图形队列的 fence/依赖。
3. **Barrier 规划**：显式资源状态与跨队列同步，避免后端隐式推导。
4. **Native pass**：平台可合并的 render pass/subpass，而不只是 IR 层 Pass 合并。

## 2. 当前阻塞点

当前 RHI `Device` 已具备：

- `ShaderStage::Compute` / `ComputeProgramDesc` / `PrepareComputeProgram`；
- storage/uniform buffer、sampled texture、storage texture 与 sampler 绑定；
- `DispatchCompute`、storage buffer `ReadBuffer` 与 storage texture `ReadTexture`；
- Vulkan 与 D3D11 后端实现（D3D11 为立即上下文同步执行，无第二队列）。

- Vulkan、D3D11 与 D3D12 后端实现（D3D11 为立即上下文同步执行，无第二队列；
  D3D12 同步 dispatch 走独立直接队列 allocator，异步走真实 compute 队列 + fence）。

仍缺少：

- 显式 barrier / native pass 描述（当前 Vulkan compute 内部插入必要的 host barrier）；
- native subpass；
- storage texture 作为 RenderGraph 最终附件/跨 Pass 资源的完整图集成；
- Metal compute（DX11/DX12 已在 [RHI 计算后端补齐计划](RHI_COMPUTE_BACKFILL_PLAN.md) 的 S1/S2 完成）。

公共 `Graphics::CreateBuffer` 支持 Vertex/Index/Constant/Structured；`Structured` 通过
`BufferDesc::stride` 声明元素步长。`ExecuteCommandBufferAsync`
在默认图形队列上做非阻塞提交，`Background/Urgent` 队列仍明确返回
`async_compute_queue_not_supported`。不会静默同步执行或返回伪造句柄。能力查询仍由
`SystemInfoSnapshot.features` 如实报告（Vulkan 的 `compute=true`；D3D11 的 `compute=true` 且
`asyncCompute=false`）。

当前 compute API 是同步 dispatch：`DispatchCompute` 在图形队列上提交并等待，随后
`ReadBuffer` 从 host-visible storage buffer 回读。Vulkan 已有第二 compute queue + fence：
`Graphics::DispatchComputeAsync` 返回 `ComputeFence`，可与图形队列提交并行；native subpass
仍在后续步骤。

## 3. 建议的 RHI 契约

### 3.1 Compute program

```cpp
enum class ShaderStage { Vertex = 1, Pixel = 2, Compute = 4 };

struct ComputeProgramDesc {
    std::string name;
    ShaderModule module;                   // SPIR-V / HLSL，stage = Compute
    std::vector<ShaderBinding> bindings;   // constants / storage / texture / storage texture / sampler
};

struct ComputeBindings {
    std::vector<ComputeBinding> buffers;                 // constants + storage
    std::vector<ComputeTextureBinding> textures;         // sampled
    std::vector<ComputeStorageTextureBinding> storageTextures; // UAV
    std::vector<ComputeSamplerBinding> samplers;
};
```

`Device` 增加：

```cpp
virtual bool PrepareComputeProgram(const ComputeProgramDesc&);
virtual bool DispatchCompute(const ComputeProgramDesc&,
                             const ComputeResourceBindings&,
                             uint32_t x, uint32_t y, uint32_t z);
```

### 3.2 Storage buffer

```cpp
enum class BufferUsage { Vertex, Index, Uniform, Storage };

virtual Handle CreateStorageBuffer(std::size_t bytes, const void* initial);
virtual bool ReadBuffer(Handle, void* output, std::size_t bytes);
```

Vulkan 需要 `VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | TRANSFER_SRC`，并用 staging buffer 回读；DX11/12 使用 UAV/SRV；Metal 使用 `MTLBuffer`。

### 3.3 Barrier 与异步

- 单队列阶段：由后端根据 pass 资源状态生成 `vkCmdPipelineBarrier2` / DX12 barriers。
- 异步阶段：增加 `ComputeQueue` 句柄与 `Signal/Wait`，公共层只表达依赖，不暴露原生队列。
- 公共 `CommandBuffer` 增加 `DispatchCompute` 与 `WaitOnComputeFence`；`RenderFrame` 增加 compute pass 表示。

### 3.4 Native pass

- 公共层只声明“可合并的附件组”；是否形成 native subpass 由后端决定。
- Vulkan：`VkRenderingInfo` / `VkSubpass`；DX12：`BeginRenderPass`；Metal：`MTLRenderPassDescriptor`。
- IR 层 `mergeAdjacentPasses` 保留，作为平台无关的边界削减，不替代 native pass。

## 4. 分阶段实施

| 步骤 | 内容 | 验收 |
| --- | --- | --- |
| C1 | Vulkan storage buffer + compute program + dispatch + buffer/texture readback | 已完成：`graphics_compute_test` 覆盖多 buffer + constants + texture sampling + storage texture/UAV |
| C2 | Null 后端 compute 契约 + 命令/资源校验 | 已完成：`rhi_compute_contract_test` |
| C3 | 公共 `ComputeProgramHandle` / `GraphicsBufferHandle` / `DispatchCompute` | 已完成同步 + 图内 dispatch；异步 dispatch 见 C6 |
| C4 | RenderGraph `AddComputePass` + graph 资源依赖 | 部分完成：同步/异步 compute pass；同图异步→同步顺序等待；graph buffer、可回收 owned buffer、graph sampled/storage texture；异步 fence 由 host 自动 GPU 等待；无同帧别名 |
| C5 | DX11/DX12/Metal compute 适配 | 未开始（默认返回 unsupported） |
| C6 | 异步 compute 队列 + fence | 已完成：Vulkan 第二队列 + `ComputeFence`/`PollCompute`/`WaitCompute`；graphics→compute 与 compute→graphics 的 GPU timeline 依赖均可表达；`graphics_compute_test` 覆盖 |
| C7 | native pass 元数据/后端合并 | 部分完成：`nativePassBatching` 减少 `VkRendering` 原生 Pass 边界；`AddBarrier`/`MarkBarrier` 提供显式图执行边界；真正的 Vulkan subpass 未开始 |

## 5. 验收原则

- 每个后端先跑 Null 契约，再跑真实 GPU 回读。
- 新增公共类型必须只依赖标准库；原生句柄不出现在公共头。
- 失败必须在录制/提交前返回明确原因，不产生半帧。
- compute/async 未实现时保持显式 unsupported，不假装成功。
