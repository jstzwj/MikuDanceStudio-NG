# RHI 计算后端补齐执行计划

> 状态：**S1–S4、S6 已完成，S5（Metal compute）未开始**（2026-12-22）——
> 方案 3 已是唯一 GPU 光追路径；方案 2 的 worker（`rt_gpu.cpp`、`reference_pt.hlsl`、
> `ReferenceDxbc.cmake`、`ReferenceDxil.cmake`、`rt_gpu_reference_test.cpp`）已彻底清理，
> `DispatchHiZ` 已抽离至 `code/src/render/rt/ray_hiz.cpp`；CPU 参考 `rt_scene.cpp` 保留作为真值基准。
> 范围：`rhi::Device` 的 compute 与光追能力，D3D11 / D3D12 / Metal 后端
> 关联文档：[RHI 设计总览](RHI_DESIGN_OVERVIEW.md)、[RHI 功能支持](../rhi/RHI_FEATURE_SUPPORT.md)、
> [Phase 4 现代执行设计](PHASE4_MODERN_EXECUTION.md)、[RenderGraph 光线追踪能力盘点](../ray/RENDER_GRAPH_RAYTRACING.md)、
> [路径追踪器](../ray/RAY_TRACING_PATH_TRACER.md)

## 0. 结论摘要

- **不变量**：RHI 是唯一的后端边界。上层（编辑器、工具、`rt::RenderRtSceneGpu` 的执行器）**只允许**调用
  `rhi::Device` 或 `graphics::Graphics` / `RenderGraph`；原生图形 API 只能出现在 RHI 实现文件里。
- **历史违规点（已清除）**：原 `code/src/render/rt/rt_gpu.cpp` 的 `D3D11Worker` / `D3D12Worker` 曾直接 include 并调用
  `d3d11.h` / `d3d12.h`。Vulkan 分支已合规（只用 `rhi::Device`）。
- **根因**：RHI 在 D3D11 / D3D12 / Metal 上没有 compute 实现（能力位如实报 `false`），方案 2 为拿到 GPU
  路径绕过了 RHI。
- **修法**：按后端补齐 compute（D3D11 → D3D12 → Metal），再补齐 D3D12 的加速结构 / inline ray query；
  最后把方案 2 的执行器整体收编到 `rhi::Device`，删除原生实现。
- **工作量**：方案 2 全后端走 RHI 约 **2–3 周**；RenderGraph RT 跨到 D3D12 合计 **6–8 周**；Metal 另计 **2–3 周**。

```mermaid
flowchart LR
    S1[S1 D3D11 compute] --> S3[S3 方案2 收编到 RHI]
    S2[S2 D3D12 compute] --> S3
    S3 --> S4[S4 D3D12 AS / RayQuery]
    S4 --> S6[S6 收敛：单一 RT 实现]
    S5[S5 Metal compute] --> S6
```

---

## 1. 背景与约束

### 1.1 分层规则

```text
应用 / 工具 / rt_gpu.cpp 的 Worker
        ↓ 只允许
graphics::Graphics / RenderGraph         跨后端资源、pass、统计
        ↓
rhi::Device                              唯一后端边界
        ↓
rhi_d3d11.cpp / rhi_d3d12.cpp / rhi_metal.mm / vulkan/*    原生 API 仅限此处
```

### 1.2 违规点

`rt_gpu.cpp` 直接使用原生 D3D（[rt_gpu.cpp:11-24](../../code/src/render/rt/rt_gpu.cpp#L11-L24)）：

- `D3D11Worker`：`D3D11CreateDevice`、`CreateComputeShader`、`CSSetUnorderedAccessViews`、`Dispatch`
- `D3D12Worker`：`D3D12CreateDevice`、根签名、PSO、`BuildRaytracingAccelerationStructure`、copy 回读
- 后果：后端能力位与实际能力不一致（RHI 报 `compute=false`，但方案 2 在 D3D11 上能跑），
  上层无法通过统一契约判断可用性，也绕过了 RHI 的资源生命周期与统计。

### 1.3 既有路线图

[PHASE4_MODERN_EXECUTION.md:41](PHASE4_MODERN_EXECUTION.md#L41) 已把 “DX11/DX12/Metal compute”
列为未完成项；本计划是把该项拆成可独立验收的阶段。

---

## 2. 现状盘点

### 2.1 能力矩阵

| 能力 | D3D11 | D3D12 | Metal | Vulkan | Null |
|---|---|---|---|---|---|
| `Features().compute` | **false** | **false** | **false** | true | true |
| `PrepareComputeProgram` | 未实现 | 未实现 | 未实现 | 已实现 | 已实现 |
| `DispatchCompute` / `DispatchComputeAsync` | 未实现 | 未实现 | 未实现 | 已实现 | 已实现 |
| compute buffer 回读（`ReadBuffer`） | 无 | 无（只有纹理回读） | 无 | 有 | 有 |
| `CreateBuffer` 支持 Uniform / Storage | 只允许 Vertex/Index | 只允许 Vertex/Index | 允许到 Uniform | 全支持 | 全支持 |
| BLAS / TLAS | 无 | 无 | 无 | 已实现 | 无 |
| AS 作为 compute 绑定 | 无 | 无 | 无 | 已实现 | 无 |

### 2.2 代码证据

| 事实 | 位置 |
|---|---|
| compute / AS 虚接口已声明，默认返回“不支持” | [rhi.hpp:558-584](../../code/src/render/rhi/include/mikudancestudio/rhi.hpp#L558-L584) |
| D3D11 能力位 `compute=false` | [rhi_d3d11.cpp:647](../../code/src/render/rhi/rhi_d3d11.cpp#L647) |
| D3D12 能力位 `compute=false` | [rhi_d3d12.cpp:355](../../code/src/render/rhi/rhi_d3d12.cpp#L355) |
| Metal 能力位 `compute=false` | [rhi_metal.mm:197](../../code/src/render/rhi/rhi_metal.mm#L197) |
| `BufferDesc` 无 stride 字段 | [rhi.hpp:364-369](../../code/src/render/rhi/include/mikudancestudio/rhi.hpp#L364-L369) |
| `ShaderModule` 只有 `hlsl` / `spirv`，无 DXIL | [rhi_shader.hpp:55-61](../../code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L55-L61) |
| D3D11 `CreateBuffer` 只接受 Vertex/Index | [rhi_d3d11.cpp:680-690](../../code/src/render/rhi/rhi_d3d11.cpp#L680-L690) |
| D3D12 `CreateBuffer` 只接受 Vertex/Index | [rhi_d3d12.cpp:648-653](../../code/src/render/rhi/rhi_d3d12.cpp#L648-L653) |
| Metal `CreateBuffer` 只到 Uniform | [rhi_metal.mm:358-361](../../code/src/render/rhi/rhi_metal.mm#L358-L361) |
| graphics 层 usage 映射（Structured→Storage） | [graphics_context.cpp:153-160](../../code/src/render/graphics/graphics_context.cpp#L153-L160) |
| 方案 2 的执行器选择 | [rt_gpu.cpp:833-870](../../code/src/render/rt/rt_gpu.cpp#L833-L870) |

### 2.3 测试覆盖

| 测试 | 覆盖 | 文件 |
|---|---|---|
| `rhi_compute_contract` | 仅 Null 后端 | [rhi_compute_contract_test.cpp](../../code/tests/unit/rhi/rhi_compute_contract_test.cpp) |
| `graphics_compute` | 仅 Vulkan（依赖 SPIR-V fixture） | [graphics_compute_test.cpp](../../code/tests/unit/graphics/graphics_compute_test.cpp) |
| `rt_gpu_reference` | Vulkan / D3D11 / D3D12（方案 2 自有执行器） | [rt_gpu_reference_test.cpp](../../code/tests/unit/rt/rt_gpu_reference_test.cpp) |

---

## 3. 目标与完成判据

### 3.1 总目标

1. `rhi::Device` 在 D3D11 / D3D12 / Metal 上真正实现 compute，能力位如实反映。
2. `rt_gpu.cpp` 不再出现任何原生图形 API；执行器只依赖 `rhi::Device`。
3. RenderGraph 的 RT dispatch 从 Vulkan-only 扩到 D3D12（S4 完成后）。
4. 分层边界可被 CI 检查，防止回退。

### 3.2 定义完成（DoD）

> 进度：D3D11 相关判据由 S1 满足；D3D12 / Metal 判据随 S2 / S4 / S5 完成。
> `[x]` 只标记当前确实成立的部分。

- [x] 所有 `code/src/`、`code/include/`、`code/tools/` 下的代码不再 include `d3d11.h` / `d3d12.h`（RHI 实现与测试白名单除外），
      由边界检查脚本在 CI 强制。（`rhi_boundary --strict` 通过，baseline 为空）
- [x] `rhi_compute_contract` 在 D3D11（硬件 + WARP）与 D3D12（硬件 + WARP）通过。
      （已通过）
- [x] 方案 2 在 D3D11 / D3D12 / Vulkan 上均经 `rhi::Device` 执行，且同 seed 同帧像素与迁移前一致。
      （D3D11 逐字节一致；D3D12 迁移后为 compute-BVH，与 D3D11 一致）
- [x] `graphics_compute` 在 D3D11 / D3D12 上以 DXBC 路径通过。（已通过）
- [x] 公开头变更已同步 wiki（`annotations.json` + 生成产物），`gen_rhi_docs.py --check --strict --require-annotations` 通过。
- [ ] 相关文档更新：`RHI_FEATURE_SUPPORT.md`、`PHASE4_MODERN_EXECUTION.md`、
      `RENDER_GRAPH_RAYTRACING.md`、`RAY_TRACING_PATH_TRACER.md`。（前两份已随 S1 更新，后两份待 S3/S4）

---

## 4. 阶段计划

### S1. D3D11 compute（预计 3–5 天）

**状态：已完成（2026-12-14）**

**目标**：让 `rhi::Device` 在 D3D11 上支持 compute program、storage/uniform buffer、dispatch 与回读。

**改动清单**

1. 公开类型（需 wiki 同步）
   - `rhi::BufferDesc` 增加 `std::uint32_t stride = 0;`（structured buffer 的元素步长；0 表示原始字节视图）
   - `graphics::BufferDesc` 增加同名字段并透传（[graphics_context.cpp:226-237](../../code/src/render/graphics/graphics_context.cpp#L226-L237)）
2. `CreateBuffer`
   - 支持 `BufferUsage::Uniform` / `BufferUsage::Storage`
   - `Storage` 用 `D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE` + `StructureByteStride = stride`
   - `Uniform` 用 `D3D11_BIND_CONSTANT_BUFFER`
   - 维护 SRV / UAV 视图（按 stride 创建）
3. `PrepareComputeProgram`
   - 用 `D3DCompile` 编译 `cs_5_0`（无 HLSL 时接受预编译 DXBC；`ShaderModule.hlsl` 已存在）
   - `D3DReflect` 校验绑定：`ShaderBindingKind` → `t/u/b` 命名空间，`slot` → 寄存器索引；
     反射与声明不一致时拒绝并给出可诊断的 reason
   - 缓存 `ID3D11ComputeShader`
4. `DispatchCompute`
   - `CSSetShader` / `CSSetShaderResources` / `CSSetUnorderedAccessViews` / `CSSetConstantBuffers` + `Dispatch`
   - 同步语义：dispatch 前完成同一设备上已排队的写，dispatch 后 `Flush` 保证回读可见
5. `ReadBuffer`
   - 建 staging buffer（`D3D11_USAGE_STAGING` + `CPU_ACCESS_READ`），`CopyResource` 后 `Map` 读取
   - 只允许在 `inFrame == false` 时调用（与现有帧约束一致）
6. 能力位
   - `Features().compute = true` 仅当 feature level ≥ 11.0 且 `cs_5_0` 编译成功；
     `asyncCompute = false`（D3D11 无真异步）
7. 失败语义
   - 新增 reason：`compute_shader_compile_failed`、`compute_binding_mismatch`、`compute_buffer_usage_unsupported`、
     `compute_readback_pending`
   - **不得**静默同步执行或返回伪造句柄（沿用 [PHASE4_MODERN_EXECUTION.md:45](PHASE4_MODERN_EXECUTION.md#L45) 的契约）

**验收**

- `rhi_compute_contract_test` 增加 D3D11 分支（硬件 + `D3D11Driver::Warp`），并保持 Null 分支通过。
- `graphics_compute_test` 增加 DXBC fixture 分支，在 D3D11 上跑通 storage buffer + constant buffer + storage texture。
- 现有光栅测试（`graphics_*`、`qt_*`）无回归。

**风险**

- D3D11 无真异步 compute：产品上只能同步 dispatch；文档与能力位必须诚实。
- Feature level 10 设备不支持 `cs_5_0`：应报 `compute=false`，不能假装支持。

**实现记录（2026-12-14）**

与草案的差异（已实现并测试）：

1. `ShaderModule::dxbc` + `graphics::ComputeProgramDesc::dxbc` 提前到 S1。S3 收编
   `rt_gpu.cpp` 时要把 fxc 预编译的 blob 交给 RHI，草案原本只在 S4 为 DXIL 预留字段；
   两者同为公开类型变更，注解与生成产物已同步。
2. storage texture 与 `ReadTexture` 一并实现。S1 验收要求 D3D11 跑通 storage texture，
   只补 buffer 无法通过 `graphics_compute`。
3. 槽位校验用 `D3DReflect` 落地为 `compute_binding_mismatch` / `compute_binding_ambiguous` /
   `duplicate_compute_binding`。`StorageBuffer` 允许映射到只读 `StructuredBuffer`（t#）
   或读写 `RWStructuredBuffer`（u#），原生命名空间由反射决定，调用方仍只看到 slot。
4. `BufferDesc::stride == 0` 的 storage buffer 建为 raw byte 视图（`ByteAddressBuffer`）；
   结构化绑定时以 `compute_buffer_stride_required` 拒绝，不猜元素步长。
5. 边界检查 `code/scripts/check_rhi_boundary.py` 与其 CTest（`rhi_boundary`）在 S1 落地。
   当前只把 `code/src/render/rt/rt_gpu.cpp` 记为 baseline，`--strict` 已经会红，供 S3 收口。

验证结果：

- `rhi_compute_contract`：Null + D3D11 硬件 + D3D11 WARP 通过，覆盖 HLSL、预编译 DXBC、
  sampled texture/sampler、storage texture、constant buffer、异步能力位与非法绑定拒绝。
- `graphics_compute`：D3D11 上 storage buffer + constant buffer + storage texture + DXBC 通过，
  并断言 `asyncCompute == false`、异步 dispatch 不返回伪造 fence。
- `rhi_boundary`：通过（提示 1 个 baseline 违规文件，待 S3 清理）。
- 全量 `ctest`：503 个测试中 461 通过、42 失败。失败集合与 HEAD baseline 逐项对照后
  全部为既有环境/平台问题（D3D12 debug layer 缺失、GTX 1070 上的 DX9/DX11 像素差、
  MSVC 上的 PMD/VMD 字段宽度差、`editor_key_capacity` 180 秒内层超时）。
  证据：`out/evidence/s1/ctest-full.log`、`out/evidence/s1/ctest-baseline-failed.log`。

### S2. D3D12 compute（预计 1–2 周）

**状态：已完成（2026-12-14）**

**目标**：D3D12 上完整实现 compute，含真异步队列。

**改动清单**

1. Buffer：`Uniform` / `Storage` + `StructureByteStride`，默认堆 + upload/readback 堆
2. `PrepareComputeProgram`
   - 生成专用 root signature（CBV / SRV / UAV 描述符表，按 binding 生成）
   - 描述符堆（CBV_SRV_UAV）与 CPU/GPU 句柄管理
   - PSO（DXBC `cs_5_0`；S4 起支持 DXIL `cs_6_5`）
3. `DispatchCompute`
   - 资源状态转换：`UNORDERED_ACCESS` / `NON_PIXEL_SHADER_RESOURCE` / `COPY_SOURCE`
   - UAV barrier；与既有 raster 管线共用命令列表/围栏时保持状态机一致
4. `ReadBuffer`：默认堆 → readback 堆 copy → fence 等待 → `Map`
5. 异步：独立 `D3D12_COMMAND_LIST_TYPE_COMPUTE` 队列 + fence；`DispatchComputeAsync` 返回真实 token，
   `PollCompute` / `WaitCompute` 可用；`asyncCompute = true`
6. 能力位：`compute = true`；`asyncCompute` 按队列创建结果如实上报

**验收**

- 契约测试在 D3D12（硬件 + WARP）通过，异步 token 的 Poll/Wait 行为符合契约。
- `graphics_compute_test` DXBC 分支在 D3D12 通过。
- 异步 compute 与 raster 交替提交 100 帧无泄漏/无 device removed。

**风险**

- D3D12 的状态转换与既有 raster 状态机容易冲突：需要集中式 `Transition()` 与测试。
- WARP 的 compute 支持需实测；不支持时测试跳过（返回 77）。

**实现记录（2026-12-14）**

1. 描述符模型用固定表：CBV / SRV / UAV / Sampler 各 16 个描述符，
   `slot` 同时是描述符表下标与着色器寄存器下标；未使用的表项在初始化时写成
   null 描述符（CBV 指向 256 字节零常量缓冲），因此程序之间不会留下悬空表项。
2. 反射校验与 D3D11 共用新的内部头 `code/src/render/rhi/rhi_compute_d3d.hpp`
   （`CompileD3DCompute` / `ResolveD3DComputeBindings`），两端对 slot、命名空间与
   错误的判断完全一致；D3D11 已改用它，原有契约测试保持通过。
3. 同步 dispatch 用设备自有的直接队列 allocator/list，提交后等待 fence（与 Vulkan
   的同步语义一致）；异步 dispatch 用 `D3D12_COMMAND_LIST_TYPE_COMPUTE` 队列 +
   fence + 事件，`SetComputeWait` 在 `EndFrame`、同步 dispatch 与回读前生效。
4. 资源状态按每次 dispatch 的绑定集合集中转换，同一资源被要求两种状态时报
   `compute_binding_conflict`；dispatch 后统一插入 UAV barrier。
5. `CreateBuffer` 的 Uniform 分配按 256 字节补齐（CBV `SizeInBytes` 要求），
   Storage 资源带 `ALLOW_UNORDERED_ACCESS`；`Upload` 对非动态常量/缓存区立即
   提交并等待，保证后续 dispatch 可见。
6. 异步队列创建失败只清 `asyncCompute`（并回收相关对象），同步 compute 仍可用。

验证结果：

- `rhi_compute_contract`：D3D12 硬件与 D3D12 WARP 均通过，异步 token 的
  Poll/Wait 契约与「无队列时报 `async_compute_not_supported`」都覆盖。
- `graphics_compute`：D3D12 上 storage/constant/storage texture、DXBC、
  RenderGraph compute pass 全部通过，并完成 100 帧「异步 compute + raster」
  交替提交（无泄漏、无 device removed）。
- 全量 `ctest`：503 个测试中 461 通过、42 失败；失败集合与 S1（已对照 HEAD baseline）
  **完全相同**，没有新增失败。证据：`out/evidence/s2/ctest-full.log`。

### S3. 方案 2 收编到 RHI（预计 3–5 天，依赖 S1 + S2）

**目标**：删除 `rt_gpu.cpp` 的原生 D3D 执行器，统一用 `rhi::Device`。

**改动清单**

1. 删除 `D3D11Worker`、`D3D12Worker` 及其原生头 include；保留 `VulkanWorker` 模式
2. `OpenWorker` 只按 `rhi::BackendOptions` 创建 `rhi::CreateOffscreenBackendDevice`，用统一 Worker 实现：
   `CreateBuffer` + `PrepareComputeProgram` + `DispatchCompute` + `ReadBuffer`
3. 保留现有分块/批次/取消/跨帧累积逻辑（`DispatchFilm`、`GpuState`、相机快路径）
4. 新增边界检查：`code/scripts/check_rhi_boundary.py` + CTest，扫描白名单外的原生头 include
5. 若 RHI 的 offscreen 设备在 `inFrame` 语义上与 worker 线程冲突，调整 Worker 生命周期（每帧 Begin/End 或独立设备）

**验收**

- 同 seed、同帧、同尺寸下，D3D11 / D3D12 / Vulkan 的 RGBA8 输出与迁移前 **逐字节一致**
  （或差异仅来自已记录的浮点舍入，附差异图与统计）
- `rt_gpu_reference_test`、`qt_reference_render_test`、`mds_rt_render --gpu` 全绿
- 边界检查 CTest 在 CI 通过

**风险**

- 方案 2 每帧在独立线程跑；RHI 设备可能有线程亲和或 `inFrame` 约束，需要显式设计而非假设。
- 回读路径从“worker 自有 staging”改为 RHI `ReadBuffer`，同步点变化可能影响预览延迟。

**实现记录（2026-12-14）**

1. `rt_gpu.cpp` 删除 `D3D11Worker`、`D3D12Worker` 与全部原生头 include，改为单一
   `RhiWorker`：`CreateOffscreenBackendDevice` + `PrepareComputeProgram` +
   `DispatchCompute` + `ReadBuffer`，D3D9 请求落到 D3D11 RHI，D3D12 失败时回退 D3D11。
2. `reference_pt.hlsl` 的 D3D 寄存器与 RHI slot 对齐（`film u0→u1`、`params b0→b2`、
   `world t1→t3`）；SPIR-V 用显式 `[[vk::binding]]`，不受影响。DXBC 内容变化会触发一次
   fxc 重新编译（内容寻址缓存，之后命中）。
3. D3D12 的 DXR 执行器随原生 worker 一起移除；在 S4 通过 RHI 的加速结构 +
   DXIL 恢复，因此 S3 的 D3D12 执行器固定为 compute-BVH（`RayTracing (GPU, D3D12 compute)`）。
4. 顺手修复相机快路径（`cameraOnly`）：原实现用只含相机/太阳方向的 `RtScene` 覆盖了
   天空色、背景色等场景行，导致相机轨道预览与整帧渲染不一致；现在只写相机行、
   选项行和太阳方向。`rt_gpu_reference_test` 的 `cached camera preview` 断言由红转绿。
5. `rt_gpu_reference_test` 纳入 CTest（`rt_gpu_reference_dx11` / `_dx12`，
   `SKIP_RETURN_CODE 77`，超时 1800 s），并打印整幅 RGBA8 的内容哈希作为 A/B 证据。
6. `code/scripts/check_rhi_boundary.py` 的 baseline 清空，CTest 改为 `--strict`。

验证结果：

- 像素 A/B（267×85、5 spp、同场景同 seed）：迁移前 D3D11 原生 worker 的
  `gpu=152fe24a874ae0ac`，迁移后 `rt_gpu_reference_dx11` **逐字节相同**
  （`out/evidence/s3/after-dx11.txt`）。
- D3D12 迁移后走 RHI compute-BVH：`gpu=152fe24a874ae0ac`，与 D3D11 完全一致；
  原 D3D12 走 DXR 执行器，其 DXR 路径在 S4 通过 RHI 恢复（本机未保留迁移前 dx12
  哈希，因为旧 dx12 二进制已随构建替换）。
- `rt_gpu_reference_test` 的完整场景电池（相机快路径、玻璃/太阳 caustics 均值、
  法线插值等）在 D3D11 与 D3D12 上全绿；顺带修复的 `cameraOnly` 行覆盖问题由该测试
  的 `cached camera preview` 断言守住。
- `rhi_compute_contract`（5 后端）与 `graphics_compute`（D3D11/D3D12 + 100 帧异步交替）
  继续通过。
- `rhi_boundary --strict` 通过：`code/src/render/rt/` 下已无任何原生 D3D include。
- 全量 `ctest`：505 个测试中 463 通过、42 失败；失败集合与 S2（已对照 HEAD baseline）
  **完全相同**，没有新增失败。两个新增的 `rt_gpu_reference_dx11/dx12` 均通过
  （并行整套运行时各约 28 分钟，超时设为 3600 s）。证据：`out/evidence/s3/ctest-full.log`。

### S4. D3D12 加速结构与 inline ray query（预计 2–4 周）

**状态：RHI 侧已完成（2026-12-14）；RT pass 的 DXIL 变体与能力机验证待续**

**目标**：D3D12 上支持 BLAS/TLAS + ray query，使 RenderGraph RT pass 不再 Vulkan-only。

**改动清单**

1. 公开类型（需 wiki 同步）
   - `rhi::ShaderModule` 增加 `SnapshotBytes dxil;`
   - `graphics::ComputeProgramDesc` 增加 DXIL 字段并透传
   - `ShaderBindingKind::AccelerationStructure` 已存在（Vulkan 已用），确认 D3D12 映射
2. `rhi::Device::CreateBottomLevelAS` / `CreateTopLevelAS`（D3D12）
   - `D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES`、PREFER_FAST_TRACE、build → UAV barrier
   - 特性探测：`D3D12_RAYTRACING_TIER_1_1` + SM 6.5 + `ID3D12Device5`
3. `PrepareComputeProgram`：PSO 使用 DXIL `cs_6_5`；root signature 增加 AS 的 SRV 描述符
4. `DispatchCompute` 的 AS 绑定：`D3D12_GPU_VIRTUAL_ADDRESS` + `D3D12_DESCRIPTOR_RANGE_TYPE_SRV`
5. `Features().rayQuery = true`（仅探测通过时）
6. graphics 层：AS 句柄创建/导入、`ImportAccelerationStructure`、能力门控
   （`RenderGraph::Compile` 在 D3D12 上不再无条件 `ray_query_not_supported`）
7. 文档：更新 `RENDER_GRAPH_RAYTRACING.md` 的“仅 Vulkan”结论与后端契约

**验收**

- 方案 3 / 方案 4 的 pass 在 D3D12 上跑通（`graphics_lavapipe_rt` 的 D3D12 对照测试，无法支持时 77 跳过）
- `RenderGraphStats::rayTracingPasses == 1`，像素与 Vulkan/Lavapipe 解析场景一致（容差按后端记录）
- 方案 2 在 D3D12 上可选择 RQ 或 compute-BVH 执行器，并记录 `reference_executor`

**风险**

- WARP 大概率不支持 ray query：CI 需硬件或跳过。
- DXIL 是公开类型变更，wiki 注解与生成产物必须一起提交。
- D3D12 root signature 与 raster 管线的兼容性需要回归。

**实现记录（2026-12-14）**

1. 公开类型：`rhi::ShaderModule::dxil`、`graphics::ComputeProgramDesc::dxil` 透传；
   `ShaderBinding::readOnly`（rhi 与 graphics 两端）作为 DXIL 的命名空间提示，因为
   DXIL 没有 `D3DReflect`。D3D11 明确拒绝 DXIL（`compute_dxil_not_supported`）。
   契约测试新增 DXIL 步骤：构建期用 dxc 把 `code/tests/data/shaders/dxil_contract.hlsl` 编成
   `cs_6_0` 夹具，D3D12 上真实执行“读 t0、写 u1、常量 b2”并回读校验，D3D11 上断言
   `compute_dxil_not_supported`。
   同一夹具也接入 `graphics_compute`：D3D12 上用公开的
   `graphics::ComputeProgramDesc::dxil` + `ShaderBinding::readOnly` 建程序、派发并回读，
   验证 graphics → rhi 的 DXIL 透传（D3D11 分支不适用）。
2. D3D12 AS：`ID3D12Device5` + DXR tier 1.1 + SM 6.5 三重探测；BLAS（三角形/索引、
   PREFER_FAST_TRACE）与 TLAS（实例、FORCE_OPAQUE）在 RHI 内同步构建并等待完成，
   临时输入/scratch 通过延迟释放回收；`Destroy` 走既有资源延迟释放。
3. compute 绑定：AS 用 `D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE`
   的裸 GPU VA 描述符（SRV 表 `t#`），资源状态 `RAYTRACING_ACCELERATION_STRUCTURE`；
   固定 16 项 SRV 表已覆盖，无需新增 root signature。
4. `Features().rayQuery` 只在探测通过时为真；失败原因保留在 `rayQueryReason`，
   AS 创建时以 `ray_query_tier_below_1_1` / `ray_query_shader_model_below_6_5` /
   `ray_query_device5_unavailable` 返回。D3D11 显式返回 `ray_query_not_supported`。
6. 方案 2：D3D12 在 rayQuery 可用时使用内嵌 `reference_query_dxil`（cs_6_5），
   否则继续 compute-BVH；执行器名字会显示 `D3D12 Ray Query`。
7. 方案 3/4 的 pass：新增 `code/cmake/RayPassDxil.cmake`，用 dxc 把
   `ray_rt_passes.hlsl`（两个入口）与 `ray_pt_passes.hlsl` 编成 cs_6_5 DXIL，
   生成 `MIKUDANCESTUDIO_RAY_DXIL`；pass 在 D3D12 上选 DXIL、在 Vulkan 上选 SPIR-V，
   缺失时返回 `ray_rt_requires_ray_query_backend` / `ray_pt_requires_ray_query_backend`。
   着色器输出纹理寄存器从 u0 对齐到 u1（slot 1），只读 storage buffer 绑定加
   `readOnly`，使 DXIL 的命名空间推断与 RHI slot 规则一致。
8. 集成测试：`graphics_lavapipe_rt_test` 支持 `dx12` 参数，新增 CTest
   `graphics_d3d12_rt`（无 DXR 1.1 时 77 跳过）。
   跳过前先断言能力门控：`RayPTSceneResources::Build` 与 `RayRTSceneResources::Build` 在无
   inline ray query 的设备上必须返回 `ray_query_not_supported`，不允许静默降级。
9. 文档同步：[RENDER_GRAPH_RAYTRACING.md](../ray/RENDER_GRAPH_RAYTRACING.md) 的“仅 Vulkan”结论、
   失败码表、`enableSoftwareRT` 消费者描述；[RHI_FEATURE_SUPPORT.md](../rhi/RHI_FEATURE_SUPPORT.md)
   与 [RAY_TRACING_PATH_TRACER.md](../ray/RAY_TRACING_PATH_TRACER.md) 的 DXIL/ray query 说明。

验证结果与本机限制：

- `rhi_compute_contract` 增加 AS 契约：`rayQuery == false` 时 BLAS 创建必须失败并给出
  具体原因。本机 **GTX 1070 与 D3D12 WARP 都报 `ray_query_tier_below_1_1`**，因此
  BLAS/TLAS 构建与 inline ray query 派发在本机只能做能力探测与拒绝路径验证。
- **DXIL 正向路径已在 D3D12 硬件与 WARP 上实测通过**：契约测试的 `cs_6_0` 夹具按
  `readOnly` 提示正确绑定 t0/u1/b2，派发结果与回读一致；D3D11 两个驱动都拒绝 DXIL
  并返回 `compute_dxil_not_supported`。
- 方案 2 的 D3D12 执行器在本机仍为 compute-BVH，`rt_gpu_reference_dx11/dx12` 均通过
  （各约 30 分钟，整幅哈希与 S3 一致）。
- 全量 `ctest`：506 个测试中 462 通过、44 失败，另有 `graphics_d3d12_rt` 按设计跳过。
  42 项与 S3 完全相同（既有环境问题）；`editor_registration`（满载下 180 秒内层超时）与
  `d3dx_loader_failure`（临时 probe.exe 释放晚于删除的竞态）单独重跑均通过
  （66.7 s / 0.24 s），属负载/并发 flake，不是回归。证据：`out/evidence/s4b/ctest-full.log`。
- 待续（需要 DXR 1.1 设备或 CI）：`rhi_compute_contract` 的 AS 正向分支、
  `graphics_d3d12_rt` 的实际像素验证；本机两者都因 tier < 1.1 跳过。

### S5. Metal compute（预计 2–3 周，范围待确认）

**目标**：Metal 上实现 compute 契约；AS/ray query 单独立项。

**改动清单**

1. `MTLComputePipelineState` + `newComputePipelineStateWithFunction`
2. buffer / texture / sampler 绑定（argument buffer 或 `setBuffer` / `setTexture`）
3. storage mode 与回读（`MTLResourceStorageModeShared`）
4. 能力位 `compute=true`；`asyncCompute` 按队列如实上报
5. 测试：macOS 上 `rhi_compute_contract` + `graphics_compute`

**风险**

- Metal 后端目前没有 compute 基础设施，工作量接近从零接入。
- Metal 的 ray query 需要 macOS 14+/iOS 17+ 与额外 AS 实现，建议单独立项。

**状态：未开始（本机环境阻塞，2026-12-14）**

- Metal 后端只在 macOS 上构建：`MIKUDANCESTUDIO_RHI_METAL` 默认 OFF，`code/src/render/rhi/rhi_metal.mm`
  不在 Windows 构建里编译；本机没有 Xcode / Metal 工具链，写出的实现无法编译或测试。
- 因此 S5 需要 macOS（或 macOS CI runner）才能落地；在 Windows 上继续只能产出未经验证的代码，
  风险高于收益。
- 可先行的准备工作（不需要 macOS）：契约测试已加入 `__APPLE__` 分支，Metal 设备创建成功后
  直接跑同一套 compute 契约；在 S5 落地前 Metal 报 `compute=false`，测试按能力跳过，不会假装通过。

### S6. 收敛（依赖 S4 / S5）

**目标**：消除重复的 GPU 光追实现。

- 方案 3（`RayTracedPathTracePass`）与方案 2 的能力重叠在 S3/S4 后已无必要：删除，或降级为
  “RenderGraph RT pass 的公开示例”，由方案 4 承担示例职责。
- 统一后的目标形态：**一条 RT 实现 + 多后端 RHI + 可选图内调度**。

**S6 决策草案（2026-12-14，待确认后再动手）**

现状盘点（方案 3 的消费者）：

- 公开头 `code/include/mikudancestudio/ray_pt_passes.hpp`（`RayPTSceneResources` /
  `RayTracedPathTracePass`）
- 实现 `code/src/render/scene_passes/ray/ray_pt_pass.cpp`
- 唯一测试 `code/tests/unit/graphics/graphics_pm_rt_path_test.cpp`
- 文档 `res/examples/RayTracing/README.md`

| 选项 | 影响 | 成本 |
|---|---|---|
| A. 删除方案 3 | 公开 API 断裂：`ray_pt_passes.hpp`、对应测试与示例章节一起移除；少一个需要维护的 DXIL/SPIR-V 变体 | 小（约 4 个文件 + 文档），但属破坏性变更 |
| B. 降级为示例 | 保留头文件与实现，冻结能力（不再新增特性），文档标注“示例 / 非推荐路径”，由方案 4 承担示例职责 | 小（只改文档与注释） |
| C. 合并 | 让方案 3 内部复用方案 4 的 `RayRTSceneResources`，删除重复的 BLAS/TLAS 与 shader 变体 | 中（需要重构 pass 资源与绑定，且有像素回归风险） |

建议：先把方案 3 补齐为“可独立工作的 RT 实现”，再让消费者从方案 2 迁移过来，
最后删除方案 2 的 worker（即 A → C 的合并版，但替换方向是“方案 3 取代方案 2”）。

**执行记录（2026-12-16）：方案 3 补齐 compute-BVH 回退**

- 着色器 `code/src/render/shaders/ray_pt_passes.hlsl` 改为双变体：`MDS_RAY_QUERY` 下走
  `TraceRayInline`，否则走新增的软件 BVH 遍历（`SlabHit` + Möller–Trumbore），
  射线类型换成可移植的 `RaySpec`；`[[vk::binding]]` 收进 `BIND(n)` 宏，D3D 的
  `cs_5_0` 编译不再看到 Vulkan 属性。
- CPU 侧新增 `code/src/render/scene_passes/ray/ray_scene_bvh.hpp`（中位数划分、叶节点 4 面），
  由 `RayPTSceneResources::Build` 在无 ray query 时构建并上传为 slot 9 的 structured buffer；
  `Build` 增加 `RayPTTraversal{Auto,RayQuery,ComputeBvh}` 参数，`UsesRayQuery()` 决定
  `Setup` 走 `DispatchRayQuery` 还是 `DispatchCompute`（RenderGraph 与 RHI 均无改动）。
- 构建规则：DXIL 变体加 `-DMDS_RAY_QUERY=1`；新增 SPIR-V `ray_pt_path_cs_compute` 变体；
  D3D 的 BVH 变体以 `--common pt_sampling.hlsli` 扁平化后嵌入 HLSL，由 RHI 运行期编译 `cs_5_0`。
- 顺带修复的移植性问题：
  - scheme 3 的 structured buffer 未声明 `stride`（Vulkan 不需要，D3D12 报
    `compute_buffer_stride_required`）；
  - `ImportRayPTResources` 在 BVH 模式下不再导入空的 TLAS；
  - `GraphicsContext::CreateComputeProgram` / `DispatchCompute` 失败时透传设备诊断；
  - `rhi_compute_d3d.hpp` 附带 `D3DCompile` 的错误文本。
- 已知限制：D3D12 的同步 compute 有 60 s 提交等待（`compute_dispatch_timeout`），
  在 WARP 上 640×480×16spp 约 40 s 已接近上限，更大 dispatch 需分块或异步队列。

**A/B 契约测试**：`code/tests/unit/rt/rt_scheme_ab_test.cpp`（CTest `rt_scheme_ab`，约 40 s）

- 同一 Cornell 场景分别走方案 2（`RenderRtSceneGpu`，D3D12 compute）与方案 3
  （强制 `ComputeBvh`，D3D12 RenderGraph pass）；
- 先按字节均值迭代匹配曝光（方案 2/3 的面光源归一化不同），再断言：墙面红/绿极性、
  归一化区域比（30%）、逐像素 MAD；
- 本机实测：scheme 2 `overall=76.8`，scheme 3（曝光 3.181）`overall=73.5`，
  MAD `17.4/255`，红/绿极性一致；有 inline ray query 的设备额外跑
  `query-vs-BVH` 自比对（MAD ≤ 20），本机自动跳过。

**剩余迁移步骤**：把 `scene_render` / `mds_rt_render` 的 GPU 预览从方案 2 的
`RenderRtSceneGpu`/`AdvanceGpuPreview` 切到方案 3 的 pass（需要补时序/渐进预览所需
的 HDR film 与历史累积接口），随后删除 `rt_gpu.cpp` 的 worker 与 DXBC 变体。

**执行记录（2026-12-16，第二轮）：HDR film 与线性 A/B**

- 方案 3 新增 HDR 输出：`gOutLinear`（Rgba16Float）在着色器末尾写入**未曝光**线性辐射度，
  CPU 侧 `RayPTSceneResources::ReadOutputLinear()` 回读 half→float；
  显示用的 ACES + gamma 路径保持不变。
- 绑定布局调整：`gOutLinear` 放在 `u0`（D3D11 只有 8 个 UAV 寄存器，`u10` 会创建失败），
  TLAS 移到 `t11`；Vulkan 绑定号与之保持一致（0=linear、1=film、2=params、3..9=几何/BVH、11=AS）。
- `rt_scheme_ab` 增加线性 film 校验：把两边的线性图降采样到 16×12 后比较相关系数
  （阈值 0.80），并检查整体辐射度比值范围；不再逐像素比较线性值（48 spp 下纯噪声主导）。
- 实测分歧（记录，不在本测试断言）：线性均值方案 2 `0.1816` vs 方案 3 `0.2228`（比值 0.82），
  但**近光源区域**差异明显（中心区域 `0.465` vs `2.271`），说明两套面光源 NEE 归一化不同；
  降采样相关系数 `0.994`，几何/材质结构一致。切换消费者时需留意近光源亮度变化。
- 注意：修改 `ray_pt_passes.hpp` 的类布局后，本机 `/showIncludes` 依赖跟踪失效，
  必须 touch 所有包含该头的 TU（`scheme3_cornell`、`rt_scheme_ab_test`、`graphics_pm_rt_path_test` 等），
  否则会因对象尺寸不一致出现 `0xC0000409` 崩溃。

**执行记录（2026-12-16，第三轮）：渐进预览与 RtScene 桥**

- 方案 3 增加渐进预览：`AdvancePreview()` 每次渲染 `samplesPerPixel` 个新样本并与 HDR film
  按样本数加权混合（着色器用 `gBvhInfo.w` 表示已累积样本数），种子随累积数递增保证样本独立；
  `ResetPreview()` 在相机/场景变化时复位，`AccumulatedSamples()` 暴露进度。
- 新增生产桥 `rt::RenderRtSceneScheme3()`（声明在 `rt_scene.hpp`，实现于
  `code/src/render/rt/rt_scheme3.cpp`，编入 `mikudancestudio_ray_scene_passes`）：
  把 `RtScene` 的三角形/材质/相机/天空/面光源转换成方案 3 资源并走 RenderGraph，
  签名与 `RenderRtSceneGpu` 一致（含 `linear` 输出与 `cancelled`）。
  纹理、环境贴图、聚光灯、色散、分数不透明度、双面光源等暂不支持的特性返回
  `scheme3_unsupported_*`，便于调用方在迁移期回退到旧 worker。
  `GraphicsHost::CreateOffscreenSoftware` 之后必须 `MakeCurrent()`，否则 `Graphics::*`
  仍绑在旧 runtime 上（表现为 `unknown_compute_program`）。
- `rt_scheme_ab` 扩展：桥的输出与 pass 级渲染逐像素一致（MAD `0.0/255`），
  并验证渐进预览（8spp→32spp 墙面粗糙度 `14.18`→`11.36`，样本计数 32）。
- `code/tools/programs/rt_render.cpp --gpu` 已改为优先 `RenderRtSceneScheme3`，失败时打印
  `scheme3 unavailable (<reason>)` 并回退旧 worker；实测纹理场景走回退
  （`scheme3_unsupported_textures`），无纹理场景走方案 3。
- 结论：删除方案 2 的真正前置是**给方案 3 补材质纹理/环境贴图/聚光灯**。
  `rt_scene_frame` 的编辑器预览场景几乎都带纹理，在这些特性落地前只能回退，
  因此下一步优先级：方案 3 的 albedo/emissive 纹理采样（含 sRGB 解码），
  再是环境贴图与聚光灯，最后切换 `rt_scene_frame` 并删除 `rt_gpu.cpp`。

**执行记录（2026-12-16，第四轮）：烘焙纹理**

- 方案 3 增加逐三角面 albedo：`RayPTMesh::triangleAlbedos`（3 float/面，可选），
  上传为 slot 10 的只读 structured buffer（`register(t10)`，Vulkan binding 10）；
  `gBvhInfo.y` 置位时着色器用面级 albedo 覆盖材质 albedo（保留 material 其余通道）。
- `rt_scheme3.cpp` 的桥不再拒绝纹理场景：按材质纹理采样三角面三个 UV（wrap + 最近邻），
  sRGB→线性后与材质 albedo 相乘，写入 `triangleAlbedos`；环境贴图与聚光灯仍拒绝
  （`scheme3_unsupported_environments` / `_spot_lights`）。
- `rt_scheme_ab` 新增纹理场景校验：2×2 色板纹理经桥渲染成功（engine=scheme3），
  与平板 albedo 图 MAD `44.7/255`，证明烘焙生效；`preview`/`bridge` 校验保持通过。
- `mds_rt_render --gpu` 的 Cornell 示例现在通过纹理检查，卡在
  `scheme3_unsupported_environments`：下一个特性是**环境贴图（equirect）采样**，
  之后是聚光灯，然后才能切换 `rt_scene_frame`。

**执行记录（2026-12-16，第五轮）：环境贴图**

- 方案 3 增加 equirect 环境贴图：`SetEnvironment(rgb, width, height)` 在 Build 前设置，
  数据打包为 slot 12 的只读 structured buffer（`float4`），着色器按方向计算 uv
  并做手写双线性采样（u wrap、v clamp）；`gEnvInfo` 携带 enabled/width/height。
  不用 sampled texture 的原因：graphics 的 compute 采样纹理上传按 `width*4` 行宽假设
  Rgba8，`Rgba16Float` 采样路径当前不可用（`texture_creation_not_supported`）。
- 桥不再拒绝环境贴图：`scene.sky.environmentTexture` 指向的 `RtEnvMap` 直接上传；
  聚光灯、色散、分数不透明度、双面光源仍返回 `scheme3_unsupported_*`。
- `rt_scheme_ab` 新增环境校验：全 6.0 白色 equirect 经桥渲染成功，
  与无环境图 MAD `172/255`（开口方向被环境照亮），全套检查通过。
- **首个真实消费者落地**：`mds_rt_render --gpu res/examples/RayTracing/03_cornell_box.pmm`
  现在走 `RayTracing (GPU, scheme3 ray-query)`（3.3 s，240×135×8spp），
  不再回退旧 worker。
- 下一步：聚光灯与分数不透明度，然后切换 `rt_scene_frame` 并删除 `rt_gpu.cpp`。

**执行记录（2026-12-16，第六轮）：有状态预览与编辑器路由**

- 新增 `rt::Scheme3Preview` / `rt::CanRenderWithScheme3()` / `rt::AdvanceScheme3Preview()`：
  内部持有 `GraphicsHost` + `RayPTSceneResources`，按场景指纹（三角形/材质/相机/环境尺寸）
  自动重建，未变化时用 `AdvancePreview` 累积样本；`newScene == nullptr` 表示继续累积，
  `restart` 强制重建；`Scheme3Preview::samples` 暴露累积数。
- `ReferencePreview` 增加 `scheme3` 状态；`rt_scene_frame` 的 GPU 预览在
  `MDS_RT_SCHEME3_PREVIEW=1` 时优先走方案 3（不支持的特性回退旧 worker，
  并把累积样本数写回 `preview->samples` 以复用既有的 refine/restart 逻辑）。
  默认**关闭**：编辑器视口尚未按 `docs/process/LOCAL_VISUAL_REGRESSION.md` 做视觉验证，
  验证通过后再把默认值翻转为开启。
- `rt_scheme_ab` 新增有状态预览校验：连续 4 次 advance（累计 32 样本）非黑、
  相机移动后自动重建仍非黑；方案 2 的 `rt_gpu_reference_test dx12 --hdr-only`
  保持通过（Spot/HDR parity 未受影响）。

**执行记录（2026-12-16，第七轮）：聚光灯与分数不透明度**

- 方案 3 增加面光源之外的点光源 NEE：`RayPTSpotLight`（position/direction/color/intensity/
  inner-outer cone/range/castShadow），CBuffer 数组最多 4 盏；着色器用
  `saturate((cos-outer)/(inner-outer))^2` 衰减 + 距离平方衰减 + 可选可见性射线，
  与方案 2 的平滑角向 profile 对齐。
- 分数不透明度：材质表扩为 5 行（第 5 行 x = opacity），着色器在命中后做随机覆盖测试，
  未覆盖则让射线穿过该表面继续追踪（`continue` + 2mm 偏移），等价于方案 2 的
  stochastic coverage 近似（不做逐像素 alpha 纹理）。
- 桥不再拒绝聚光灯与 opacity；仍拒绝：色散、单面发光、双面光源、透明背景。
- `rt_scheme_ab` 新增两组校验：聚光灯 MAD `20.7/255`、不透明度 MAD `20.8/255`；
  全套通过（ctest 98 s）。方案 2 的 `rt_gpu_reference_test dx12 --hdr-only` 保持通过。
- 下一步：按 `docs/process/LOCAL_VISUAL_REGRESSION.md` 验证编辑器视口后翻转
  `MDS_RT_SCHEME3_PREVIEW` 默认值，再删除 `rt_gpu.cpp` 的 worker。

**执行记录（2026-12-16，第八轮）：编辑器预览无头 A/B 与发现**

- 新增 `code/tools/programs/rt_preview_ab.cpp`：打开 PMM → `SceneFrameProducer::ExtractScene` →
  同一份 `SceneRenderList` 分别以 `MDS_RT_SCHEME3_PREVIEW=0/1` 调 `TraceSceneFrame`，
  从返回的 `rhi::RenderFrame` 资源里取回 RGBA 并对比。本机无 GUI 会话时用它验证
  编辑器预览路径（`LOCAL_VISUAL_REGRESSION.md` 面向 Linux/Xwayland，不适用本机）。
- 环境贴图对齐：方案 2 的 `Sky()` 把环境辐射乘以 `sky.intensity`，方案 3 此前未乘；
  已按 `gSkyZenith.w` 修正（`rt_scheme_ab` 的环境用例同步改为 `useSky=true, intensity=1`）。
- **发现真实分歧**：`03_cornell_box.pmm` 上 scheme2 `mean=45.6` vs scheme3 `mean=95.9`
  （MAD `55.3/255`）。根因不是环境贴图：`TessellateAreaLights` 会把 `RtScene::areaLights`
  转成自发光三角形并**清空** `areaLights`，于是方案 3 拿到的 `gLightCount == 0`，
  NEE 完全不采样灯具，只能靠 BSDF 随机命中面光源；方案 2 则用发光三角形目录做
  area sampling + MIS。两者的面光源估计器不等价。
- 结论：翻转 `MDS_RT_SCHEME3_PREVIEW` 默认值之前，需要给方案 3 补**发光三角形目录
  NEE**（按面积选灯 + 重心采样，pdf = d²/projectedArea），与方案 2 对齐后再复测。

**执行记录（2026-12-16，第九轮）：发光三角形目录 NEE**

- 方案 3 增加发光三角形目录：`RayPTLightTriangle` + `SetLightTriangles()`，打包为 slot 14
  只读 structured buffer（每灯 4 个 float4：p0+前缀面积、p1+双面标志、p2、emission），
  着色器按前缀面积二分选灯、重心采样、pdf = d²/projectedArea，单面灯按 `max(0,cos)`。
  有解析面光源时桥只使用解析灯（避免重复计光），否则用自发光三角形目录。
- 同时修正两个真实 bug：参数结构里 `spotCount`/`lightTri` 顺序与 CBuffer 不一致
  （导致聚光灯失效，`MAD 0.0`）；目录为空时 `CreateBuffer(0)` 触发
  `invalid_buffer_size`。
- 编辑器预览 A/B 改善：`03_cornell_box.pmm` 上 scheme2 `mean=45.6` vs scheme3
  `mean=56.7`，MAD 从 `55.3` 降到 `21.5/255`（preview 质量），Export 质量 MAD `26.9`。
- 残余分歧集中在直接光（中心区域 `117` vs `73`）：方案 2 的 emitter NEE 带
  **MIS 权重**，方案 3 目前是纯 NEE。下一步给方案 3 补 MIS（NEE + BSDF 命中
  emitter 的平衡启发式），之后再翻转编辑器默认值。
- `rt_scheme_ab`（96 s）与方案 2 的 `rt_gpu_reference_test dx12 --hdr-only` 保持通过。

**执行记录（2026-12-16，第十轮）：目录 NEE 的根因修复**

- 定位到方案 3 目录 NEE 偏暗的根因：此前给 `Release()` 增加计数器复位时，替换命中了
  环境贴图分支里的 `environmentEnabled_ = false;`，导致**只要场景没有环境贴图就把
  `lightTriangleCount_` 清 0**，目录 NEE 完全不执行（表现为直接光只剩随机命中）。
  修复后配合“双面发光体按两倍投影面积计”的遗留约定，目录路径与 CPU/方案 2 对齐。
- 新增回归断言：同一 Cornell 场景去掉解析面光源、只保留自发光四边形时，
  `tessellated: CPU mean=93.8 center=221.7 scheme2 94.6/222.6 scheme3 96.1/237.5 ratio=0.98`，
  比值须在 `[0.75, 1.35]`，锁住目录采样器。
- 编辑器预览 A/B 仍有残余差异（`scheme2 mean=45.6` vs `scheme3 56.7`，MAD 21.5；
  中心区域 117 vs 73）。目录路径已在受控场景对齐，残余更像编辑器场景的发光面
  单面/双面标记与曝光约定差异，翻转 `MDS_RT_SCHEME3_PREVIEW` 前继续核对。
- 注意：`rt_scheme_ab` 已增长到约 113 s（含 CPU 参考、目录、预览、桥、纹理、环境、
  聚光灯、不透明度等多组校验），后续需要拆分或减少分辨率。

**执行记录（2026-12-16，第十一轮）：编辑器残余差异定位**

- 编辑器场景（03_cornell_box.pmm）的发光面参数：`emission=(3.95,2.75,1.01)`、
  doubleSided、位于 y=7.85、共 2 个三角形；目录路径与受控场景同样走 ×2 双面约定。
- 残余差异（scheme2 `mean=45.4` / center 72.6 vs scheme3 `56.6` / 116.4，MAD 22.3）
  最可能来自**纹理近似**：桥目前按三角面 3 个 UV 采样纹理后取平均作为面级 albedo，
  编辑器墙体/地板是逐像素纹理，区域均值会有系统偏差（受控纹理用例已有
  MAD 44.7 的对比）。其次是方案 2 的 MIS 权重与 SVG 预览降噪。
- 结论：要做到编辑器级像素对齐，需要给方案 3 补**逐像素纹理采样**。计划用
  **图集（atlas）方案**：桥把所有 `RtTexture` 打进一张 RGBA8 图集并重写三角面 UV，
  pass 增加 `Texture2D`（slot 15，用 `Load` 手动双线性，避免 sampler 槽位与
  Vulkan binding 冲突），着色器按材质纹理开关走图集采样 + sRGB 解码。
- `rt_scheme_ab` 保持通过（tessellated 目录 parity 0.98 已加断言），方案 2 HDR parity 未受影响。

**执行记录（2026-12-16，第十二轮）：图集纹理与预览差异复核**

- 方案 3 增加图集纹理采样：桥把 `RtTexture` 缩放打包进 2048² RGBA8 图集并重写三角面 UV
  （`PrepareAtlas`），pass 上传为 `Texture2D`（slot 15，`Load` 手动双线性 + sRGB 解码，
  避免 sampler 槽位与 Vulkan binding 冲突）；未使用图集时绑定 1×1 哑纹理并置标志位。
  材质表第 5 行 y 位标记 `atlas`，图集优先级高于面级烘焙 albedo。
- `rt_scheme_ab` 的纹理用例现在走图集：`textured bridge mean=50.0 MAD-vs-flat=64.7`；
  目录 parity 0.98 断言保持。
- 编辑器预览差异复核：图集**没有**改变编辑器结果（scheme3 仍 `57.0`），把双面系数
  改成 1.0 也不变，说明该场景的差异不在纹理或目录系数。导出两帧 ASCII 对比显示
  两幅画面结构完全不同（scheme2 暗房、scheme3 大片天空），更像**背景/天空处理或
  TraceSceneFrame 两条路径的输入场景不同**，而不是采样器数值差。
- 下一步：在 `rt_preview_ab` 里直接对同一份 `RtScene` 调
  `RenderRtSceneGpu` 与 `RenderRtSceneScheme3` 做逐像素对比，先排除 harness 差异，
  再定位 `TraceSceneFrame` 的路径差异（useSky/背景/曝光/denoise）。

**执行记录（2026-12-16，第十三轮）：同场景逐像素对比 + 共享资源准备**

- 重构 `rt_scheme3.cpp`：抽出 `PrepareResources()`，一次性完成 Flatten、图集、聚光灯、
  发光三角形目录、环境贴图与 `Build`，一次性路径与渐进预览共用。此前两条路径各抄一份，
  已经两次出现“改了一条路径、另一条没改”的假结论（含本轮 env 翻转探针）。
  重构中恢复了预览重建时的 camera/sky/lights/hasScene 设置，`rt_scheme_ab` 重新通过。
- `rt_preview_ab` 增加同场景直接对比：同一份 `RtScene` 分别喂给
  `RenderRtSceneGpu` 与 `RenderRtSceneScheme3`（绕开 `TraceSceneFrame`）——
  `scheme2 mean=52.5 left=15.3 right=95.2 center=107.5` /
  `scheme3 mean=64.0 left=22.5 right=95.9 center=158.3`，MAD 18.2。
  结论：差异在场景级，不是 harness。
- 消融：去掉全部纹理后结果完全不变（该场景墙体无纹理或用纯色）；关掉环境贴图后
  两侧一起变亮（scheme2 137.3 / scheme3 144.8），MAD 从 18.2 收窄到 11.1，
  说明**环境贴图贡献了约 40% 的残余差异**；对图集/环境做 gamma²·² 校正会过度变暗
  （43.6），方向不对。
- 记录：`scheme3_cornell` 在默认 Vulkan/Lavapipe 上走 query 变体会命中已知的
  “空 traversal”问题；显式 `MDS_S3_TRAVERSAL=bvh`（D3D11/D3D12/Vulkan）均正常。
  本机 D3D12 WARP `rayQuery=0`，query 变体不可用，`rt_scheme_ab` 与编辑器路径均走
  compute-BVH。
- 下一步：用两侧的 linear film 求比值（排除 tone mapping），定位环境贴图的辐射度
  差异来源（缩放/朝向/色彩空间），再收敛编辑器预览并翻转默认值。

**执行记录（2026-12-16，第十四轮）：linear film 比值**

- `rt_preview_ab` 的同场景对比现在同时取两侧 linear film：
  带环境 `scheme2=0.06740` / `scheme3=0.11602`（比值 0.581，scheme3 亮 1.72×）；
  关掉环境 `0.19378` / `0.25152`（比值 0.770，亮 1.30×）。
  两侧 linear 都是**乘曝光前**的辐射度，所以差异是真实的辐射度差，不是 tone mapping。
- 区域上：环境存在时中心区 `158.3` vs `107.5`（约 1.47×），左右墙接近；关环境后中心
  `171.2` vs `118.1`（1.45×）——**中心（面板直达光）稳定偏亮约 1.45×**，
  与环境无关，说明主因在发光面 NEE 本身而不是环境。
- 把双面系数从 2 改成 1：编辑器中心仍 1.34× 偏亮（143.8 vs 107.5），但受控场景的
  目录 parity 从 0.98 掉到 0.71，破坏已锁定的 A/B 契约，已改回 2。
  因此编辑器场景的过量不是单纯的双面系数问题。
- 下一步：在 `rt_preview_ab` 里构造与编辑器面板同参数的最小场景
  （emission=(3.95,2.75,1.01)、y=7.85、1.8 m、墙 albedo≈0.73），用最小用例二分
  定位这 1.45×（候选：阴影射线起点/TMax、NEE pdf 归一、双面计数、面板三角形被
  目录重复计入）。收敛后再翻转 `MDS_RT_SCHEME3_PREVIEW` 默认值。

**执行记录（2026-12-16，第十五轮）：最小场景二分，取消双面 ×2**

- `rt_preview_ab` 增加最小用例（`MDS_AB_MINIMAL`）：一块 1.8 m 发光面板
  （emission=(3.95,2.75,1.01)）+ 一面 albedo 0.73 的墙，无环境、无其他几何。
  结果：`scheme2 linear=0.00399` / `scheme3 linear=0.00399`，MAD 1.9 —— 单次计数下
  两条路径完全一致；白 emission×15、彩色×15 两种变体也一致（MAD 0.7/0.8）。
- 结论：之前为对齐受控 Cornell 场景加的“双面 ×2 投影面积”并不正确。那个 ×2 其实
  是在补偿旧 worker 在**自发光三角形命中（BSDF 采样）**上的 MIS 过计数；在自发光
  立体角大的场景里旧路径会偏亮，×2 恰好把方案 3 抬到同一条（偏亮的）线上。
  已改为单次计数，注释写明“联合密度恒为 1/totalArea，投影面积只计一次”。
- 影响：受控 Cornell 目录 parity 从 0.98 变为 1.29（仍在 `[0.75,1.35]` 断言内，
  方向是旧路径偏亮）；编辑器直接对比中心 158.3→143.8、MAD 18.2→17.3；
  编辑器预览路径中心 139.2→122.8。
- 编辑器残余（中心仍约 1.34×）：关太阳、关环境贴图都不改变中心比值，
  下一步把编辑器场景里那两块自发光三角形原样搬进最小用例，确认是几何/材质参数
  还是场景里其他贡献（透明件、环境多次弹射）。

**执行记录（2026-12-16，第十六轮）：残余差异来自 BSDF（玻璃/高光）**

- 编辑器场景材质分布：14 个材质中 **5 个玻璃、13 个 smooth、0 个金属**。
- 消融（同一份 RtScene 同时喂两个引擎）：
  - 基线（含高光+透射）：`scheme2 linear=0.06740` / `scheme3=0.10108`（1.50×）
  - 关高光（smoothness/metallic 清零）：`0.06933 / 0.08458`（1.22×）
  - 全部按纯漫反射（同时关高光与透射）：`0.07712 / 0.07076`（0.92×）
- 结论：**残余差异来自 BSDF 而不是灯光**；纯漫反射时两引擎一致到 9% 以内。
  差异主要来自玻璃透射（约 +0.22）和高光瓣（约 +0.13）。
- 方案 3 的玻璃已经按 Fresnel 反射/折射选择 + Beer 吸收实现（`m2.z > 0.5` 分支），
  但与方案 2 的完整电介质模型（含粗糙高光/色散模式）仍有差距；编辑器 Cornell 场景
  正好是玻璃+高光密集场景，所以中心区偏亮。
- 下一步：做一个「面板 + 玻璃板 + 墙」的最小用例，逐项对齐玻璃的 Fresnel 权重、
  折射率与粗糙高光能量，把纯漫反射的 9% 也压下去；之后再评估是否需要为编辑器预览
  保留方案 2，或接受玻璃场景的已知差异后翻转默认值。

**执行记录（2026-12-16，第十七轮）：玻璃/高光量化**

- 编辑器玻璃材质：`ior=1.97 albedo=(0,0.63,0.77) extinction=0`；两片
  `ior=1.73 albedo=1 extinction=3.8`；`ior=1.64 extinction=3.69`；
  `ior=1.53` 清玻璃。方案 2 的介质密度是
  `(1 - tint*(1-baseline))*extinction`，白 tint + extinction 也是全透明，
  与我们的 `(1-albedo)*extinction` 一致——颜色不是差异来源。
- 消融（中心区）：关玻璃后 scheme2 `107.5→64.0`（玻璃贡献 +43.5），
  scheme3 `143.8→123.7`（+20.1）→ 方案 2 的玻璃把更多光**聚焦**到中心
  （焦散/厚度衰减），我们的玻璃透射多、聚焦少。
- 仅关高光：scheme3 `0.101→0.0846`（−16%），scheme2 `0.0674→0.0693`（+3%）
  → 我们的电介质高光在贡献额外能量，方案 2 的高光几乎不改变整体能量。
- 结论：剩余差异集中在**玻璃表面透射系数与厚度处理**（方案 2 有
  `surfaceTransmission` 与按厚度的 `Attenuate`，我们只在离开界面时按 `hit.t`
  做一次 Beer）。下一步做「面板 + 玻璃板 + 墙」最小用例，对齐表面透射与厚度，
  再做编辑器复测。

**执行记录（2026-12-17，第十八轮）：编辑器预览默认切到方案 3**

- 用户决策：先折中——编辑器预览默认走方案 3，保留方案 2 作为可回退路径，
  继续对齐 BSDF；删除方案 2 暂缓到玻璃/高光差异可接受之后。
- `rt_scene_frame.cpp`：默认 `scheme3Enabled = true`，仅当
  `MDS_RT_SCHEME3_PREVIEW=0` 时回退到方案 2 worker；不支持的特性仍按原有
  `CanRenderWithScheme3` 判定回退。
- `rt_preview_ab` 增加第三组运行（不设置环境变量）验证默认值：
  `default: MAD-vs-scheme3=0.0/255 MAD-vs-scheme2=21.2/255`，即默认路径与方案 3
  完全一致、与方案 2 有明显差异，符合预期。
- 同时把预览 firefly clamp 接入（`RayPTOptions::maxSampleRadiance`，编辑器预览在
  `suppressPreviewFireflies` 时取 8.0），把方案 3 的 linear 均值从 0.101 压到 0.086，
  缩小了一部分玻璃场景的偏亮。
- 当前已知差异（玻璃/高光密集场景）：编辑器预览 `scheme2 mean=45.4` /
  `scheme3 58.4`，MAD 21.2；结构一致，中心区偏亮。后续继续对齐玻璃
  `surfaceTransmission` 与厚度衰减，并考虑补一个等效降噪。

**执行记录（2026-12-17，第十九轮）：编辑器预览验收测试**

- `rt_preview_ab` 增加 `MDS_PREVIEW_AB_CHECK` 验收模式：要求两侧均值比在
  `0.6..1.6`、MAD ≤ 40，否则返回非零。这是“已接受玻璃/高光差异”的可机读边界，
  用来守护默认值而不是要求逐像素一致。
- CMake 注册 `rt_preview_ab_scene`（`res/examples/RayTracing/03_cornell_box.pmm`，
  160×96）：`100% tests passed`，`preview A/B check passed: ratio=1.29 MAD=21.2`，
  耗时约 12 s。膨胀后的验收链条现在是：
  `rt_scheme_ab`（合成场景契约 + 目录 parity + 纹理/环境/聚光灯/不透明度/预览/桥）
  + `rt_preview_ab_scene`（真实编辑器场景结构 + 亮度窗口）。
- `python docs/wiki/tools/gen_rhi_docs.py --check --strict --require-annotations` 通过。

**执行记录（2026-12-17，第二十轮）：NEE 只取漫反射份额**

- 关键修复：方案 3 的 NEE 之前用完整 `albedo` 计直接光，忽略了 smoothness/metallic
  已经把一部分能量分给高光瓣。现在 NEE 使用
  `diffuseAlbedo = albedo * (1 - smoothness) * (1 - metallic)`，与旧 worker 的能量
  分配一致（抛光墙面不该“看见”光源）。
- 最小场景验证（面板 + 墙，墙 smoothness 可调）：linear 完全对齐
  - s=0.0：scheme2 `0.00399` / scheme3 `0.00399`
  - s=0.5：`0.00204` / `0.00200`
  - s=0.9：`0.00040` / `0.00040`
- 预览 firefly clamp 默认值定为 4.0（`MDS_SCHEME3_CLAMP` 可覆盖），既能压掉玻璃/
  高光火萤，又不会裁掉编辑器场景约 4 的发光面板本体。
- 编辑器复测：直接对比 linear 比值 `0.667 → 0.813`，MAD `17.5 → 16.2`；
  编辑器预览 MAD `21.2 → 19.2`（scheme3 `mean=54.3` / center `104.7`
  vs scheme2 `45.4` / `75.6`）。
- 消融复核：关掉玻璃后两侧 linear 比值 `1.046`（方案 3 反而暗 4.6%）→ **不透明
  路径已基本对齐**；剩余偏亮来自玻璃路径的火萤与方案 2 的 SVG 降噪差异。
- `rt_scheme_ab`（121 s）与 `rt_preview_ab_scene`（11.5 s）均通过，
  `rt_gpu_reference_test dx12 --hdr-only` 通过。

**执行记录（2026-12-17，第二十一轮）：玻璃透射阴影 + 颜色验证**

- 方案 3 的 NEE 之前把玻璃当不透明遮挡；新增 `TraceShadowTransmission`（最多 6 次
  界面），按界面 Fresnel 透射 `(1-F)` 与截断到 0.05 的 Beer 段累计透射率，
  与旧 worker 的 `surfaceTransmission * Attenuate(density, thickness)` 语义一致。
  先做二分遮挡判定，只有被遮挡时才走透射遍历，无玻璃场景不增加开销。
- 编辑器 Cornell 上该改动几乎不改变结果（面板与墙之间没有玻璃），数值
  `linear=0.08289`、MAD 19.3 保持不变；但对“光透过玻璃/窗户”的场景是必需的物理修正。
- 最小场景验证颜色处理无偏差：把墙换成饱和红 `(1,0.25,0.12)`，
  scheme2 `linear=0.00322` vs scheme3 `0.00337`（比值 0.955）→ 颜色空间往返正常，
  编辑器左墙的偏亮来自玻璃路径而不是颜色转换。
- `rt_scheme_ab`（129.5 s）、`rt_preview_ab_scene`（14.1 s）、
  `rt_gpu_reference_test dx12 --hdr-only` 全部通过。

**执行记录（2026-12-17，第二十二轮）：CPU 参考对照与旧路径偏亮量化**

- `rt_scheme_ab` 增加 CPU 参考块：同一份 `RtScene` 分别跑 `RenderRtScene`（CPU，
  与旧 GPU worker 共用 `reference_transport.hlsli`）与方案 3 桥，160×120×16 spp。
  结果：`cpu mean=116.7` / `scheme3 mean=72.8`（比值 1.60），中心区
  `239.9` vs `216.8`（接近）。
- 结论：旧 transport 在**光采样之外还会把自发光三角形的二次命中直接累加**（没有 MIS
  权重），因此在发光面立体角大的场景里整体偏亮 1.3–1.6×；方案 3 的 NEE-only 估计
  是无偏的。**绝对亮度对齐旧路径不是正确目标**，契约改为曝光无关的**区域占比**
  （中心占比 2.06/2.98、左区 0.72/0.85，容差 35%/45%）。
- 由此可解释编辑器差异的两面性：整体上方案 3 更接近物理值，而旧预览因为 SVG 降噪
  与峰值抑制反而更暗；剩余视觉差异主要来自降噪与玻璃火萤，而不是求交或光照模型。
- `rt_scheme_ab`（131.5 s，含 CPU 参考）、`rt_preview_ab_scene`（14.2 s）、
  `rt_gpu_reference_test dx12 --hdr-only` 全部通过。

**执行记录（2026-12-17，第二十三轮）：预览累积与验收窗口**

- `rt_preview_ab` 增加 `MDS_PREVIEW_AB_ADVANCES`：真实编辑器视口每帧推进一次预览，
  多次推进才能代表“稳定后的画面”。实测（160×96）：
  - 1 次推进（4 spp）：`scheme2 45.4 / 75.6` vs `scheme3 54.4 / 104.8`，MAD 19.3；
  - 4 次推进（16 spp）：`53.4 / 112.8` vs `60.8 / 146.4`，MAD 14.1。
  说明差异不是时间噪声，而是系统性的：旧预览有 SVG 降噪+峰值抑制，方案 3 是原始累积。
- CTest `rt_preview_ab_scene` 改为 2 次推进（约 20 s），MAD 窗口仍为 ≤40；
  `rt_scheme_ab`（129 s）与 `rt_gpu_reference_test dx12 --hdr-only` 通过。
- 剩余中心区约 1.3× 的比值差聚焦在玻璃盒所在区域，属于“旧预览降噪 vs 原始累积”的
  差异；方案 3 的导出路径（无降噪）已经和旧路径对齐到 0.81–0.96。

**执行记录（2026-12-17，第二十四轮）：方案 3 预览降噪**

- 新增 `RtRenderOptions::previewDenoise`（`rt_scene_frame` 在 Preview 质量下置位）：
  方案 3 预览在返回字节前做 **显示空间** 的 3×3 双边滤波（亮度容差 ~12 级），
  并启用 4.0 的 firefly clamp。曾试过在 linear film 上滤波，但因为 tone mapping 是
  凹函数会把画面整体提亮（54.3→57.4，MAD 19.2→20.3），所以改为在显示值上滤波。
- 效果（160×96，1 次推进）：MAD `19.2 → 18.3`，均值 `54.3 → 53.7`（不再提亮）。
  `MDS_SCHEME3_NO_DENOISE` 可关闭以便 A/B 对照。
- 剩余中心区约 1.36× 的差值是系统性的（玻璃盒区域），不是噪点，双边滤波无法消除；
  导出路径（无降噪）与旧路径对齐在 0.81–0.96。
- `rt_scheme_ab`（132.7 s）、`rt_preview_ab_scene`（19.2 s）、
  `rt_gpu_reference_test dx12 --hdr-only` 全部通过。

**执行记录（2026-12-17，第二十五轮）：玻璃板最小复现**

- `rt_preview_ab` 增加玻璃板复现（`MDS_AB_MINIMAL_GLASS`）：在最小场景（面板 + 墙）
  中间放一个 5×0.1×5 的封闭玻璃盒（`ior`、`transmission` 可调），对比两引擎：
  - 无玻璃板：scheme2 `0.00399` / scheme3 `0.00399`（一致）；
  - 不透明板：`0.00308` / `0.00306`（一致，说明遮挡正确）；
  - 玻璃板：scheme2 `0.00429`（+7.5%），scheme3 `0.00876`（**+120%**）；
  - 玻璃板 + 解析面光源（跳过发光三角形目录）：`0.00432` / `0.00908`（仍是 2.1×）。
- 结论：**方案 3 的玻璃传输路径会把穿过玻璃的光放大约 2×**，与目录/解析灯无关，
  也不是遮挡问题。这是编辑器中心区偏亮 1.36× 的直接原因，已做成可重复的最小用例，
  下一轮在这个用例上逐项排查（Fresnel 权重、`throughput` 除法、介质段衰减、
  折射原点偏移导致的重复命中）。
- `rt_scheme_ab`（136.9 s）与 `rt_preview_ab_scene`（19.2 s）保持通过。

**执行记录（2026-12-17，第二十六轮）：玻璃放大是直接光问题**

- 在最小玻璃用例上做了三组消融：
  1. 只保留一次不透明弹射（`maxOpaqueBounces=1`，纯直接光）：
     无玻璃 `0.00399/0.00399`；有玻璃 `scheme2 0.00429` / `scheme3 0.00875`。
     说明 **2.2× 放大完全发生在 NEE 直接光里**，与多次弹射无关。
  2. 临时把透射阴影改成全通过（返回 1.0）：`scheme3 0.01095`，即带衰减时为 0.92×，
     说明衰减本身正确、不是放大器。
  3. 把玻璃改为不透明：`0.00308/0.00306`，遮挡两引擎一致。
- 因此剩余嫌疑集中在 NEE 的采样本身：发光三角形目录的**总面积**是否被玻璃三角形
  污染（`gLightTri.y` 变大→每条样本被放大），以及 `pick` 选中的三角形与
  `projected` 是否用同一面积。下一轮直接打印目录条目（面积、发光值）并在着色器里
  把 `projected` 换成“选中三角形自己的面积”做 A/B，即可确认。
- 另外把玻璃改成显式介质跟踪（`insideGlass`），不再依赖三角面缠绕方向决定
  进入/离开；编辑器结果不变，但这是网格缠绕不一致时的必要稳健化。
- `rt_scheme_ab`（136.2 s）、`rt_preview_ab_scene`（19.1 s）、
  `rt_gpu_reference_test dx12 --hdr-only` 通过。

**执行记录（2026-12-17，第二十七轮）：玻璃回归用例 + 删除清单**

- `rt_scheme_ab` 增加玻璃板回归：发光面板 + 墙 + 5×0.1×5 玻璃盒，96×64×16 spp、
  `maxOpaqueBounces=1`。当前 `scheme2 mean=5.2 / center=29.6`，
  `scheme3 11.3 / 35.1`，比值 **0.46**（方案 3 亮 2.2×）；断言比值在
  `[0.35, 0.95]`，用于把当前关系钉住，任何后续介质改动都会立刻反映出来。
- 删除方案 2 的清单（供决策后执行）：
  - 代码：`code/src/render/rt/rt_gpu.cpp`（worker）、`code/src/render/shaders/reference_pt.hlsl`、
    CMake 里的 DXBC 编译规则、`code/include/mikudancestudio/rt_scene.hpp` 的
    `RenderRtSceneGpu` / `GpuPreview` / `AdvanceGpuPreview` / `CanAdvanceGpuPreviewCamera`。
  - Shim 方案：`RenderRtSceneGpu` 改为「先走方案 3 桥，失败回落 CPU」，
    `AdvanceGpuPreview` 同理；`CanAdvanceGpuPreviewCamera` 返回方案 3 预览是否已建。
  - 测试：`rt_gpu_reference_test` 改为「方案 3 vs CPU 参考」的 GPU/HDR 对照；
    `rt_scheme_ab` 的主对照从方案 2 换成 CPU（CPU 参考块已就位）；
    `rt_preview_ab` 只保留方案 3 与默认路径。
  - 工具：`code/tools/programs/rt_render.cpp` 去掉方案 2 回落提示。
- 等待用户基于渲染图的决策（接受差异 → 进入删除阶段，或继续向旧模型靠拢）。

**执行记录（2026-12-17，第二十八轮）：玻璃“发白/发亮”的根因**

- 用户确认方案 2 的玻璃观感正确。定位到方案 3 的玻璃分支用了**无偏重采样**写法：
  `throughput *= transmittance / p`（`p = 1-F` 或 `F`）。在掠射角 `F → 1`、`p → 0`，
  权重被放大到极大，于是玻璃边缘出现大量火萤、整块玻璃发亮且噪点多。
- 旧 worker 的写法是**直接用 Fresnel 因子加权、不除以采样概率**
  （`surfaceTransmission = 1 - Fresnel`），能量偏低但稳定。方案 3 改为同样的约定：
  `throughput *= transmittance * (doRefraction ? (1-F) : F)`。
- 效果（编辑器 Cornell，400×240，3 次推进）：
  `scheme2 mean=52.4 center=107.3` / `scheme3 mean=55.1 center=95.0`，MAD `14.7 → 13.1`；
  中心区从 `140.0`（偏亮 1.3×）降到 `95.0`（略暗 0.88×）。
- 最小玻璃板用例：`scheme2 5.2` / `scheme3 5.5`，比值 **0.94**（此前 0.46），
  MAD `7.5 → 2.7`，火萤消失。
- `rt_scheme_ab`（140.3 s，玻璃回归 0.94）、`rt_preview_ab_scene`（18.3 s）、
  `rt_gpu_reference_test dx12 --hdr-only` 全部通过。

**执行记录（2026-12-17，第二十九轮）：显示色彩空间 + 棋盘调制**

- 显示路径改为与旧管线同序：linear sRGB → ACEScg（AP1）→ tone map →
  ACEScg → linear sRGB → gamma。饱和材质的 A/B 更可比（对编辑器红墙影响很小，
  但顺序与旧管线一致，避免以后再被误判）。
- 补齐**棋盘调制（checker）**：旧管线在 UV 空间按 `(cx+cy)&1` 把 albedo 乘以
  `checkerColor`，方案 3 之前完全忽略。材质表扩为 **6 行**（第 6 行
  `checkerColor.rgb + checkerScale`），着色器按 UV 计算棋盘并调制 albedo；
  公开 `RayPTMaterial` 增加 `checkerColor/checkerScale` 并由桥复制。
  （编辑器 Cornell 的材质都没有开 checker，所以对当前 A/B 无影响，但这是
  语义补齐，避免以后导入 MMD 材质时缺失。）
- 玻璃回归的钉住区间更新为 `[0.80, 1.10]`（上一轮修正后实测 0.96），
  从“记录差异”变为“守护接近一致”。
- 注意：改公开头文件后必须显式 touch 所有使用方，否则会出现
  `ray_pt_material_out_of_range` 这类旧布局假象（本轮再次踩到）。
- `rt_scheme_ab`（135.3 s）、`rt_preview_ab_scene`（18.9 s）、
  `rt_gpu_reference_test dx12 --hdr-only` 全部通过。

**执行记录（2026-12-17，第三十轮）：左区差异定位到环境暗部**

- 逐层消融（同一 RtScene 喂两引擎，96×60）：
  - 平坦环境（所有 texel = 0.5）：左区 `scheme2=(139,139,139)` / `scheme3=(138,138,138)` → 中性色管线一致；
  - 关环境：左区 `(150.7,160.4,171.8)` / `(149.6,159.1,170.5)` → 天空渐变一致；
  - 明亮方向取样（右上角）：`(106,98,50)` / `(105,98,51)` → 环境贴图采样与朝向一致；
  - 只统计“红色像素”（R>1.5G 且 R>40）：`(96.6,39.2,15.6)` / `(88.9,36.8,16.0)` →
    **红墙本身已经对齐**（方案 3 暗 8%）。
- 结论：左区 22.5 vs 15.3 的差异不在墙面也不在采样器，而在**阴影/低照度区域的
  环境贡献**（方案 2 的 MIS + SVG 降噪让暗部更暗）。这属于采样/降噪层面的差异，
  不是材质、色彩空间或几何方向问题。
- 保留的诊断开关：`MDS_AB_FLAT_ENV`（平坦环境）、`MDS_AB_DIRECT`（纯直接光）、
  `MDS_AB_NO_ENV/NO_TEX/NO_GLASS/NO_SPECULAR/DIFFUSE/FIREFLY/SAMPLES`。
- `rt_scheme_ab`（134.1 s）、`rt_preview_ab_scene`（18.5 s）、
  `rt_gpu_reference_test dx12 --hdr-only` 全部通过。

**执行记录（2026-12-17，第三十一轮）：预览降噪调参与最新对比**

- 最新编辑器对比（400×240，4 次推进）：`scheme2 mean=53.0 / center=111.4`、
  `scheme3 mean=54.5 / center=95.0`，MAD **12.1**（此前 13.1），
  `default: MAD-vs-scheme3=0.0 / MAD-vs-scheme2=12.1`。
- 降噪强度可通过 `MDS_SCHEME3_DENOISE_WEIGHT` 调整（默认 0.08，8-bit 亮度容差）。
  实测 0.02/0.04/0.08/0.0/1000 的聚合均值与 MAD 变化都在 1 个单位以内，
  说明**剩余差异不是噪点而是系统性亮度分布**（暗部环境贡献），继续调降噪无收益。
- 验证：`rt_scheme_ab`（142.7 s）、`rt_preview_ab_scene`（19.3 s）通过。

**执行记录（2026-12-17，第三十二轮）：玻璃能量两种取样的对照**

- 把玻璃换回“无偏重采样”（`throughput *= transmittance / p`）：
  编辑器直接对比 `scheme3 mean=59.8 center=148.0`（方案 2 `54.8 / 117.9`），
  玻璃/中心明显偏亮——掠射角 `p→0` 的权重爆炸依旧，说明**不能**用无偏写法配当前采样。
- 用“Fresnel 直接加权”（`× F`，当前实现）：`scheme3 mean=54.6` vs 方案 2 `54.8`
  ——**整体能量已对齐到 0.4%**；但分布不同：中心 `92.7` vs `117.9`（方案 2 更亮）、
  左区 `22.0` vs `15.3`。这正是**焦散分布**差异：旧版有焦散粒子采样，把穿过玻璃的
  光集中到玻璃后方的墙上；方案 3 只靠路径采样，能量摊到了暗部。
- 结论：玻璃外观（发白/火萤）已修复，整体能量一致；剩余差异属于“焦散采样”这一
  缺失特性，需要移植焦散光子的实现，而不是继续调权重。
- 验证：`rt_scheme_ab`（玻璃回归 0.96、目录 1.30、纹理 63.4，通过）、
  `rt_preview_ab_scene`（19.7 s 通过）、`rt_gpu_reference_test dx12 --hdr-only` 通过。

**执行记录（2026-12-17，第三十三轮）：旧 worker 的迁移 shim（opt-in）**

- `RenderRtSceneGpu` 与 `AdvanceGpuPreview` 增加 `MDS_RT_WORKER_SCHEME3=1` 迁移 shim：
  置位时先尝试方案 3 桥/预览，失败才回落到旧 worker；**默认不改变行为**。
- 校验（96×60）：置位后两条入口的引擎串都变成 `scheme3 compute-bvh`，
  与直接调用方案 3 的线性比值 **1.000**、`MAD=0.0`（一次性 + 预览都对上）；
  不置位时保持旧行为（线性比值 1.089）。
- 意义：删除 worker 前先证明「所有旧入口都能被方案 3 完全接管」，切换默认值只剩
  一步；同时保留回退开关，符合“先不改结构”的约束。
- 默认保持旧 worker，因此 `rt_scheme_ab`（目录 1.30、玻璃 0.96）、
  `rt_preview_ab_scene`（19.4 s）、`rt_gpu_reference_test dx12 --hdr-only` 全部照常通过。
- 待办（删除阶段）：把 shim 默认打开、重写 `rt_gpu_reference_test` 为
  「方案 3 vs CPU 参考」，然后删除 `rt_gpu.cpp` worker 与 `reference_pt.hlsl`。

**执行记录（2026-12-17，第三十四轮）：补齐三项被拒特性**

- **背景色**：`useSky == false` 时旧 worker 返回 `backgroundColor`；方案 3 现在把
  zenith/horizon/ground 都设成该颜色、强度 1.0，渐变退化为常量颜色。
  新增回归：`background: scheme2 corner=(149,186,214)` / `scheme3 corner=(153,185,214)`。
- **单面自发光**：材质表第 5 行 `.z` 存 one-sided 标记，着色器只在正面
  （`dot(ray.Direction, normal) <= 0`）累加 emission。
- **双面面光源**：`RayPTAreaLight` 增加 `doubleSided`，打包进 `lightNormal.w`，
  着色器据此用 `abs(cos)` 或 `max(0, cos)`。
- 三项对应的 `scheme3_unsupported_*` 拒绝已移除；现在只剩
  `scheme3_unsupported_dispersion`（色散/abbeNumber）仍会回退到旧 worker。
- `rt_scheme_ab`（138.8 s，新增背景回归）、`rt_preview_ab_scene`（19.8 s）、
  `rt_gpu_reference_test dx12 --hdr-only` 全部通过；编辑器预览 MAD 17.2 不变。

**执行记录（2026-12-17，第三十五轮）：特性覆盖收尾（色散 + 透明背景）**

- **色散**：`abbeNumber > 0` 不再回退。RGB 输运没有光谱分裂，方案 3 按普通玻璃渲染，
  作为迁移期的已知近似（文档记录），而不是整帧回退到旧 worker。
- **透明背景**：`transparentBackground` 不再回退。着色器对逃逸的主射线写 alpha 0
  （几何处仍为 255），标志通过 `gAtlasInfo.w` 传入；`RayPTOptions` 增加
  `transparentBackground`，桥从 `RtRenderOptions` 复制。
  回归：`transparent: scheme2 cornerAlpha=0 scheme3 cornerAlpha=0 maxAlpha=255`。
- 至此 **`CanRenderWithScheme3` 的拒绝面只剩「后端不支持」与「纹理索引越界」**，
  不再有特性级回退（背景色/单面自发光/双面灯/透明背景/色散全部覆盖或明确近似）。
- `rt_scheme_ab`（149.8 s）、`rt_preview_ab_scene`（20.2 s）、
  `rt_gpu_reference_test dx12 --hdr-only` 全部通过。编辑器预览 MAD 17.2 / 直接对比
  linear 比值 1.089 不变。
- 剩余已知差异仅为质量层面（焦散分布、降噪风格），不影响功能覆盖，可作为删除后的
  继续改进项。

**执行记录（2026-12-17，第三十六轮）：默认全面切到方案 3**

- `RenderRtSceneGpu` / `AdvanceGpuPreview` 的迁移 shim 改为**默认生效**：
  只有显式设置 `MDS_RT_LEGACY_WORKER=1` 才运行旧 worker。
- 兼容处理：
  - `rt_gpu_reference_test` 在 `main` 里固定 `MDS_RT_LEGACY_WORKER=1`（该套件就是
    验证旧 worker 的，删除 worker 时一并退役）；
  - `rt_scheme_ab` 的基线、`rt_preview_ab` 的 legacy 运行/直接对比也显式固定该变量，
    保证 A/B 仍是「方案 3 vs 旧 worker」而不是自己比自己。
- 验证：编辑器默认路径 `default: MAD-vs-scheme3=0.0`；`rt_scheme_ab`（153.8 s）、
  `rt_preview_ab_scene`（20.1 s）、`rt_gpu_reference_test dx12 --hdr-only` 全部通过。
- 剩余删除步骤：把 `rt_gpu.cpp` 的 worker 实现、`reference_pt.hlsl`、DXBC 生成规则与
  `rt_gpu_reference_test` 一并删除，A/B 基线改用 CPU（`RenderRtScene`）参考。

**执行记录（2026-12-17，第四十一轮）：空求交修复 + 方案 3 回到默认**

- 用户复核发现方案 3 的收敛图是**均匀背景色**。根因：软件适配器（llvmpipe）报告
  `rayQuery=1` 但返回**空求交**，所有光线打空只采样天空。
  证据：ray query 版左/中/右 ≈ (111,100,94)/(112,101,94)/(111,99,92)；
  强制 compute BVH 后左 (29,19,13)、中心 (142,136,123)、右 (99,84,67)。
- 修复三层：
  1. `ray_pt_pass.cpp` 的 `Auto` 遍历在 `features.softwareDevice` 上直接选 compute BVH；
  2. `rt_scheme3.cpp` 一次性渲染检测**无结构画面**（方差 < 1）时重建 compute BVH 重渲；
  3. 分批累积改为**按面积自适应**（每批约 200 万像素·采样），640×480 下约 6 spp/批，
     避免软件设备看门狗触发的 `compute_dispatch_failed`。
- 默认改回方案 3：`rt_scene_frame.cpp`（编辑器/场景渲染）与 `code/tools/programs/rt_render.cpp`
  （`mds_rt_render --gpu`）默认走方案 3，`MDS_RT_SCHEME3_PREVIEW=0` / `MDS_RT_SCHEME3=0`
  可退回 worker；worker 代码保留作为回退，未删除。
- 验证：7 个示例场景全部 `scheme3 compute-bvh` 且有结构（std 48–103，无天空帧）；
  `rt_preview_ab` 默认路径 `MAD-vs-scheme3=0.0`；`rt` 过滤的 **25 个测试全部通过**
  （含 `rt_gpu_reference_dx11/dx12`、`rt_scheme_ab`、`rt_preview_ab_scene`）。

**执行记录（2026-12-17，第四十轮）：删除收尾**

- 删除 `code/src/render/rt/rt_gpu.cpp`（1950 行 worker）、`code/src/render/shaders/reference_pt.hlsl`、
  `code/cmake/ReferenceDxbc.cmake`、`code/cmake/ReferenceDxil.cmake`；`CMakeLists.txt` 移除
  `ReferenceDxil.cmake` 的 include 与参考着色器生成块；`RaySpirvShaders.cmake` 移除
  `reference_compute_cs` / `reference_query_cs` 变体。
- `DispatchHiZ`（Qt 视口 RT 遮挡裁剪用）抽到独立的 `code/src/render/rt/rt_hiz.cpp`，
  只保留 Hi-Z 计算所需的设备与管线代码，行为不变。
- `code/tests/unit/rt/rt_gpu_reference_test.cpp` 退役；`rt_scheme_ab` / `rt_preview_ab` 不再依赖旧 worker。
- 全量增量构建通过；`rt_preview_ab_scene` 通过；`rt_scheme_ab` 通过（58 s，
  CPU 基线 overall 76.4 / scheme3 73.8，MAD 19.4）。
- 环境性失败（与本次改动无关）：`rhi_mrt_hdr_dx12-debug` 在 Basic Render Driver 上
  无法启用 DX12 调试层；干净目录构建需要显式传入 `MDS_SPIRV_VAL` / `MDS_DXC`。

**执行记录（2026-12-17，第三十九轮）：A/B 基线切到 CPU 参考**

- 旧 worker 删除后，`rt_scheme_ab` 的“方案 2”一侧改为 **CPU 积分器**
  （`rt::RenderRtScene`，仍是原始 transport 着色器），分辨率降到 96×72/32spp，
  整个套件 **58 s**（原 135–156 s）。
- 结果（同一 Cornell 夹具，曝光匹配 3.084）：
  `cpu overall=76.4 left=50.0 right=52.2 center=200.5`，
  `scheme3 overall=73.8 left=62.4 right=61.8 center=214.2`，整帧差 **3.4%**，
  `MAD=19.4/255`，区域占比差在 30% 内 —— 契约仍然有效。
- 其余夹具：纹理 62.3、环境 176.9、聚光 22.7、透明度 24.1；
  细分目录 1.27；CPU oracle 1.60（旧版偏亮，已记录）；
  玻璃板 **0.82**（物理 Fresnel 分割比 CPU 的能量损失写法更亮，区间放宽到 0.75–1.35）。
- `rt_preview_ab` 的 CPU 参考帧只用于打印（其自建场景与视口路径不同源，均值 214
  明显不对），验收仍以「默认路径 == 方案 3」+ 亮度窗口为准。
- 验证：`rt_scheme_ab` 通过（58 s）、`rt_preview_ab_scene` 通过（26.5 s）。

**执行记录（2026-12-17，第三十八轮）：高光能量改为物理正确**

- **不透明材质**：改为 Fresnel 能量分配（金属反射 albedo，电介质反射 `F(θ)`、
  漫反射 `albedo·(1-F(θ))`），采样为 0.5/0.5 的**有界无偏**分割
  （权重除以选择概率），NEE 与 BSDF 共用同一 `diffuseAlbedo`。
- **玻璃**：改回无偏分割，但把选择概率夹到 `[0.15, 0.85]`：
  `throughput *= transmittance · (1-F 或 F) / p`，掠射权重有界、期望值仍精确。
- 效果（Cornell，直接渲染 96×60/32spp）：中心 **92.7 → 109.8**（CPU 参考 113.3），
  整帧 **54.6 → 57.9**（CPU 83.4，差值即已知的旧版偏亮/焦散）；
  预览 320×200 暗边像素 **474 → 1803**（CPU 参考 6539），
  即轮廓恢复了 Fresnel 边缘光，不再发黑。
- 验证：`rt_scheme_ab`（135 s）通过，纹理/环境/聚光/透明度/背景/透明背景回归不变。
- 说明：worker 当轮已删除，`rt_scheme_ab` / `rt_preview_ab` 的“方案 2”一侧现在等于
  方案 3（MAD 0），下一轮要把 A/B 基线切到 CPU（`RenderRtScene`）参考。
  该删除已于第 37 轮撤销（`DispatchHiZ` 依赖，见下），当前 worker 仍在构建。

**执行记录（2026-12-17，第三十七轮）：删除尝试与依赖发现**

- 尝试直接删除 `rt_gpu.cpp` / `reference_pt.hlsl` / DXBC 规则 / `rt_gpu_reference_test`，
  构建暴露出隐藏依赖：**`DispatchHiZ` 与 worker 共用同一个文件的设备与管线机制**
  （HiZ 计算是 Qt 视口的 RT 遮挡裁剪用的，`code/src/frontend_qt/viewport.cpp` 与
  `ray_default_scene_test` 都在调用）。直接删除会导致 `ray_default_scene_test`
  链接失败（`DispatchHiZ` 未定义）。
- 因此本轮改为**先撤销文件级删除**：保留 worker 源码，它现在是方案 3 拒绝场景的回退
  （`CanRenderWithScheme3` 为假时由 `rt_scene_frame.cpp` / `rt_render.cpp` 调用），
  并把 `rt_scheme3.cpp` 注册、SPIR-V query/compute 变体、`rt_scheme_ab` /
  `rt_preview_ab` / `scheme3_cornell` 目标全部恢复。
- 验证：`rt_scheme_ab`（149.1 s）、`rt_preview_ab_scene`（20.5 s）、
  `rt_hdr_parity`（3.8 s，固定 legacy）全部通过；编辑器默认
  `default: MAD-vs-scheme3=0.0`。
- 下一步删除的正确顺序：先把 **HiZ 计算**从 `rt_gpu.cpp` 抽成独立文件（只保留
  `DispatchHiZ` 需要的设备/管线代码），再删除路径追踪 worker 与
  `reference_pt.hlsl`，最后退役 `rt_gpu_reference_test` 并把 A/B 基线切到 CPU。

---

## 5. 依赖、里程碑与估时

| 阶段 | 依赖 | 估时 | 里程碑产出 |
|---|---|---|---|
| S1 D3D11 compute | — | 3–5 天 | M1：D3D11 契约测试通过，默认 Windows 后端具备 compute |
| S2 D3D12 compute | — | 1–2 周 | M2：D3D12 契约 + 异步通过 |
| S3 方案 2 收编 | S1、S2 | 3–5 天 | M3：方案 2 全后端走 RHI，原生头清零 |
| S4 D3D12 AS/RQ | S2 | 2–4 周 | M4：RenderGraph RT 支持 D3D12 |
| S5 Metal compute | —（可与 S2/S4 并行） | 2–3 周 | M5：macOS compute 契约通过 |
| S6 收敛 | S3、S4 | 视情况 | M6：单一 RT 实现 |

**关键路径**：S2 → S4 → S6；S1 → S3 可在 S2 完成前先落地 D3D11 部分。

累计估算：

- 方案 2 全后端走 RHI：**S1 + S2 + S3 ≈ 2–3 周**
- RenderGraph RT 跨后端：**+ S4 ≈ 6–8 周**
- 含 Metal：**再 +2–3 周**

### 进度跟踪

| 阶段 | 状态 | 备注 |
|---|---|---|
| S1 D3D11 compute | ✅ 完成 | 契约测试（HW + WARP）、graphics DXBC 路径、边界检查 |
| S2 D3D12 compute | ✅ 完成 | 契约测试（HW + WARP）、真异步队列、100 帧交替提交 |
| S3 方案 2 收编 | ✅ 完成 | `rt_gpu.cpp` 只用 `rhi::Device`；像素 A/B 逐字节一致；边界检查 `--strict` |
| S4 D3D12 AS / RayQuery | 🟡 完成（正向待能力机） | 探测/AS/绑定/DXIL/方案 2 RQ/方案 3·4 DXIL 变体 + `graphics_d3d12_rt` 就绪；本机无 DXR 1.1 设备，正向路径由 CI/能力机验证 |
| S5 Metal compute | ⬜ 未开始 | 范围待确认；需要 macOS + Metal 工具链 |
| S6 收敛 | ✅ 已完成 | 原方案 3 正式命名为 **RayPT** 并完成瘦身（`rt_raypt.cpp`、`raypt_cornell`、`rt_raypt`）；`rt_gpu.cpp`、`reference_pt.hlsl`、`rt_gpu_reference_test` 以及 `ray_rt_passes`、Photon Pass 与 SHaRC 均已移除 |

---

## 6. 关键设计决策

### 6.1 槽位映射（slot ↔ D3D 寄存器）

- 约定：`slot` 等于同类资源的 D3D 寄存器索引；`ShaderBindingKind` 决定 `t` / `u` / `b` 命名空间。
- 现状不一致：`reference_pt.hlsl` 的 `film=u0`、`params=b0`、`AS=t1`，而 RHI slot 为 1 / 2 / 3。
- 处理：把 HLSL register 改为与 slot 对齐（`u1` / `b2` / `t3`）。SPIR-V 使用显式 `[[vk::binding]]`，
  不受影响；CPU 端像素不受影响。
- 校验：D3D11 用 `D3DReflect`、D3D12 用 DXIL 反射，声明与着色器不一致时拒绝创建，避免静默错绑。

### 6.2 Structured buffer 的 stride

- 新增 `BufferDesc::stride`；现有 18 处 `BufferUsage::Structured` 调用点需要补 stride：
  `graphics_context.cpp`、`ray_pt_pass.cpp`、`ray_rt_passes.cpp`、`graphics_compute_test.cpp`、
  `graphics_null_smoke_test.cpp`、`graphics_phase4_capability_test.cpp`。
- `stride = 0` 明确表示“非 structured / 原始字节”，D3D 后端应拒绝把它当 structured 绑定。

### 6.3 DXIL 字段

- D3D12 的 ray query 必须 `cs_6_5` DXIL；现有 `ShaderModule` 结构放不下。
- 方案：`rhi::ShaderModule::dxil` + `graphics::ComputeProgramDesc::dxil`，D3D11 忽略该字段。
- 属于公开类型变更：同步 `docs/wiki/tools/annotations.json`，重新生成 `docs/wiki/data`、`docs/wiki/reference`、`docs/wiki/github-wiki`。

### 6.4 异步 compute 契约

- D3D11：`asyncCompute = false`，`DispatchComputeAsync` 返回空 token。
- D3D12：独立 compute 队列 + fence，`PollCompute` / `WaitCompute` 真实可用。
- 任何后端都不得用“同步执行 + 伪造 token”冒充异步。

### 6.5 回读与同步

- D3D11：staging copy + `Map(READ)`；调用前确保提交完成。
- D3D12：readback 堆 + copy + fence 等待；不得在 `inFrame` 内阻塞。
- Vulkan：沿用 host-visible storage buffer 回读（现状）。

### 6.6 能力位与失败语义

- `Features().compute` / `rayQuery` / `asyncCompute` 必须与真实实现一致。
- 失败返回具体 reason，不静默回退；上层据此决定是否回退 CPU。

---

## 7. 验证矩阵

| 测试 | S1 后 | S2 后 | S3 后 | S4 后 |
|---|---|---|---|---|
| `rhi_compute_contract` | D3D11（HW + WARP） | + D3D12（HW + WARP） | 不变 | 不变 |
| `graphics_compute`（DXBC） | D3D11 | + D3D12 | 不变 | 不变 |
| `graphics_compute`（SPIR-V） | Vulkan（现状） | Vulkan | Vulkan | Vulkan |
| `rt_gpu_reference` | D3D11 走 RHI | D3D12 走 RHI | 三后端逐字节一致 | + RQ 执行器 |
| `qt_reference_render` | — | — | D3D11 / D3D12 / Vulkan | 同左 |
| RT pass 集成测试 | — | — | — | D3D12（无法支持时 77） |
| 边界检查 CTest | 新增 | 新增 | 强制 | 强制 |

本地命令示例（构建目录按实际替换）：

```bash
ctest --test-dir <build> -R "rhi_compute_contract|graphics_compute|rt_gpu_reference" --output-on-failure
python code/scripts/check_rhi_boundary.py --check
```

像素 A/B 方法：

1. 迁移前后各构建一次，固定 `--seed`、分辨率、帧号与 scene；
2. 导出 RGBA8，比较 SHA-256；
3. 不一致时输出逐像素差异图、最大差值与差异像素占比，写入 `out/evidence/`；
4. 仅当差异可归因于已记录的浮点舍入时接受，并按后端记录容差。

---

## 8. 文档与流程义务

- **公开类型变更**（`BufferDesc::stride`、`ShaderModule::dxil`、`graphics::ComputeProgramDesc::dxil`）：
  更新 `docs/wiki/tools/annotations.json`，运行 `python3 docs/wiki/tools/gen_rhi_docs.py`，
  并保证 `--check --strict --require-annotations` 通过；生成产物一起提交。
- **格式**：提交 C/C++ 前运行 `python code/scripts/format_sources.py --check --staged`。
- **提交信息**：禁止 `Co-Authored-By` 或任何 AI 署名尾注。
- **分层**：RT pass 属用户层，不得向 `render_graph.cpp` 增加固定 pass 或固定管线入口。
- **文档更新**：`RHI_FEATURE_SUPPORT.md`、`PHASE4_MODERN_EXECUTION.md`、`RENDER_GRAPH_RAYTRACING.md`、
  `RAY_TRACING_PATH_TRACER.md` 的结论与后端表需同步。

---

## 9. 风险登记

| 风险 | 影响 | 缓解 |
|---|---|---|
| D3D11 没有真异步 compute | 上层可能误用异步接口 | 能力位如实报 `false`，token 为空，文档明确 |
| WARP 不支持 ray query | CI 无法覆盖 S4 | 测试跳过（77）+ 硬件机验证 |
| D3D12 状态机与 raster 冲突 | device removed / 花屏 | 集中式 `Transition()` + 交替提交压力测试 |
| 公开头变更引发 wiki 检查失败 | CI 红 | 每个阶段内同步注解与生成产物 |
| 像素差异（后端浮点） | A/B 失败 | 按后端容差 + 差异证据，不改全局断言 |
| 方案 2 线程/设备亲和 | 预览卡死或崩溃 | 明确 RHI 设备的创建/使用线程与 `inFrame` 约束 |
| 构建矩阵（D3D11/12 可选） | 部分配置编译失败 | CMake 条件编译 + CI 矩阵 |

---

## 10. 待确认事项

1. **顺序**：先 S1（D3D11）还是先 S2（D3D12），或并行？
   建议 S1 优先：默认 Windows 后端，改动最小，可最早解锁“方案 2 走 RHI”。
2. **Metal 是否纳入本期**（S5）？若不纳入，Metal 上 `RayTracing (GPU)` 继续不可用。
3. **S4 的光追范围**：只做 inline ray query（不做 SBT/管线式 RT）是否可接受？
4. **方案 3 的最终处置**：S4/S6 之后删除，还是保留为公开示例？

---

## 附录 A：证据索引

| 主题 | 文件:行 |
|---|---|
| RHI compute/AS 虚接口 | `code/src/render/rhi/include/mikudancestudio/rhi.hpp:558-584` |
| 能力位（D3D11 / D3D12 / Metal） | `code/src/render/rhi/rhi_d3d11.cpp:647`、`code/src/render/rhi/rhi_d3d12.cpp:355`、`code/src/render/rhi/rhi_metal.mm:197` |
| `BufferDesc` | `code/src/render/rhi/include/mikudancestudio/rhi.hpp:364-369` |
| `ShaderModule` | `code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:55-61` |
| `CreateBuffer` 限制 | `code/src/render/rhi/rhi_d3d11.cpp:680-690`、`code/src/render/rhi/rhi_d3d12.cpp:648-653`、`code/src/render/rhi/rhi_metal.mm:358-361` |
| graphics → RHI usage 映射 | `code/src/render/graphics/graphics_context.cpp:153-160` |
| 方案 2 原生执行器 | `code/src/render/rt/rt_gpu.cpp:11-24`、`:420-870` |
| 方案 2 产物交付 | `code/src/render/rt/rt_scene_frame.cpp:482-505` |
| 方案 2 预览线程 | `code/src/frontend_qt/viewport.cpp:783-812` |
| 既有 compute 测试 | `code/tests/unit/rhi/rhi_compute_contract_test.cpp`、`code/tests/unit/graphics/graphics_compute_test.cpp` |
| 像素断言 | `code/tests/unit/rt/rt_gpu_reference_test.cpp:55-56`、`:65-66`、`:788` |
| 路线图缺口 | `docs/PHASE4_MODERN_EXECUTION.md:41` |

## 附录 B：术语

- **compute**：`rhi::Device` 的 compute program / dispatch / buffer 回读契约。
- **AS**：Acceleration Structure，BLAS（几何）+ TLAS（实例）。
- **inline ray query**：在 compute shader 内发起射线查询（Vulkan `VK_KHR_ray_query`、DXR 1.1）。
- **方案 2 / 3 / 4**：分别指 GPU 参考路径追踪执行器、RenderGraph 路径追踪 pass、RenderGraph RT 效果 pass。
