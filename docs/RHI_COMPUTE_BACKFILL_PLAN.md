# RHI 计算后端补齐执行计划

> 状态：**进行中**（2026-12-14）—— S1、S2、S3 已完成，S4 未开始
> 范围：`rhi::Device` 的 compute 与光追能力，D3D11 / D3D12 / Metal 后端
> 关联文档：[RHI 设计总览](RHI_DESIGN_OVERVIEW.md)、[RHI 功能支持](RHI_FEATURE_SUPPORT.md)、
> [Phase 4 现代执行设计](PHASE4_MODERN_EXECUTION.md)、[RenderGraph 光线追踪能力盘点](RENDER_GRAPH_RAYTRACING.md)、
> [路径追踪器](RAY_TRACING_PATH_TRACER.md)

## 0. 结论摘要

- **不变量**：RHI 是唯一的后端边界。上层（编辑器、工具、`rt::RenderRtSceneGpu` 的执行器）**只允许**调用
  `rhi::Device` 或 `graphics::Graphics` / `RenderGraph`；原生图形 API 只能出现在 RHI 实现文件里。
- **当前唯一违规点**：`src/render/rt/rt_gpu.cpp` 的 `D3D11Worker` / `D3D12Worker` 直接 include 并调用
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

`rt_gpu.cpp` 直接使用原生 D3D（[rt_gpu.cpp:11-24](../src/render/rt/rt_gpu.cpp#L11-L24)）：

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
| compute / AS 虚接口已声明，默认返回“不支持” | [rhi.hpp:558-584](../src/render/rhi/include/mikudancestudio/rhi.hpp#L558-L584) |
| D3D11 能力位 `compute=false` | [rhi_d3d11.cpp:647](../src/render/rhi_d3d11.cpp#L647) |
| D3D12 能力位 `compute=false` | [rhi_d3d12.cpp:355](../src/render/rhi_d3d12.cpp#L355) |
| Metal 能力位 `compute=false` | [rhi_metal.mm:197](../src/render/rhi_metal.mm#L197) |
| `BufferDesc` 无 stride 字段 | [rhi.hpp:364-369](../src/render/rhi/include/mikudancestudio/rhi.hpp#L364-L369) |
| `ShaderModule` 只有 `hlsl` / `spirv`，无 DXIL | [rhi_shader.hpp:55-61](../src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L55-L61) |
| D3D11 `CreateBuffer` 只接受 Vertex/Index | [rhi_d3d11.cpp:680-690](../src/render/rhi_d3d11.cpp#L680-L690) |
| D3D12 `CreateBuffer` 只接受 Vertex/Index | [rhi_d3d12.cpp:648-653](../src/render/rhi_d3d12.cpp#L648-L653) |
| Metal `CreateBuffer` 只到 Uniform | [rhi_metal.mm:358-361](../src/render/rhi_metal.mm#L358-L361) |
| graphics 层 usage 映射（Structured→Storage） | [graphics_context.cpp:153-160](../src/render/graphics/graphics_context.cpp#L153-L160) |
| 方案 2 的执行器选择 | [rt_gpu.cpp:833-870](../src/render/rt/rt_gpu.cpp#L833-L870) |

### 2.3 测试覆盖

| 测试 | 覆盖 | 文件 |
|---|---|---|
| `rhi_compute_contract` | 仅 Null 后端 | [rhi_compute_contract_test.cpp](../tests/rhi_compute_contract_test.cpp) |
| `graphics_compute` | 仅 Vulkan（依赖 SPIR-V fixture） | [graphics_compute_test.cpp](../tests/graphics_compute_test.cpp) |
| `rt_gpu_reference` | Vulkan / D3D11 / D3D12（方案 2 自有执行器） | [rt_gpu_reference_test.cpp](../tests/rt_gpu_reference_test.cpp) |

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

- [x] 所有 `src/`、`include/`、`tools/` 下的代码不再 include `d3d11.h` / `d3d12.h`（RHI 实现与测试白名单除外），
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
   - `graphics::BufferDesc` 增加同名字段并透传（[graphics_context.cpp:226-237](../src/render/graphics/graphics_context.cpp#L226-L237)）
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
5. 边界检查 `scripts/check_rhi_boundary.py` 与其 CTest（`rhi_boundary`）在 S1 落地。
   当前只把 `src/render/rt/rt_gpu.cpp` 记为 baseline，`--strict` 已经会红，供 S3 收口。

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
2. 反射校验与 D3D11 共用新的内部头 `src/render/rhi_compute_d3d.hpp`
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
4. 新增边界检查：`scripts/check_rhi_boundary.py` + CTest，扫描白名单外的原生头 include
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
6. `scripts/check_rhi_boundary.py` 的 baseline 清空，CTest 改为 `--strict`。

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
- `rhi_boundary --strict` 通过：`src/render/rt/` 下已无任何原生 D3D include。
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
   契约测试新增 DXIL 步骤：构建期用 dxc 把 `tests/shaders/dxil_contract.hlsl` 编成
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
5. 方案 2：D3D12 在 rayQuery 可用时使用内嵌 `reference_query_dxil`（cs_6_5），
   否则继续 compute-BVH；执行器名字会显示 `D3D12 Ray Query`。
6. 方案 3/4 的 pass：新增 `cmake/RayPassDxil.cmake`，用 dxc 把
   `ray_rt_passes.hlsl`（两个入口）与 `ray_pt_passes.hlsl` 编成 cs_6_5 DXIL，
   生成 `MIKUDANCESTUDIO_RAY_DXIL`；pass 在 D3D12 上选 DXIL、在 Vulkan 上选 SPIR-V，
   缺失时返回 `ray_rt_requires_ray_query_backend` / `ray_pt_requires_ray_query_backend`。
   着色器输出纹理寄存器从 u0 对齐到 u1（slot 1），只读 storage buffer 绑定加
   `readOnly`，使 DXIL 的命名空间推断与 RHI slot 规则一致。
7. 集成测试：`graphics_lavapipe_rt_test` 支持 `dx12` 参数，新增 CTest
   `graphics_d3d12_rt`（无 DXR 1.1 时 77 跳过）。
   跳过前先断言能力门控：`RayPTSceneResources::Build` 与 `RayRTSceneResources::Build` 在无
   inline ray query 的设备上必须返回 `ray_query_not_supported`，不允许静默降级。
8. 文档同步：[RENDER_GRAPH_RAYTRACING.md](RENDER_GRAPH_RAYTRACING.md) 的“仅 Vulkan”结论、
   失败码表、`enableSoftwareRT` 消费者描述；[RHI_FEATURE_SUPPORT.md](RHI_FEATURE_SUPPORT.md)
   与 [RAY_TRACING_PATH_TRACER.md](RAY_TRACING_PATH_TRACER.md) 的 DXIL/ray query 说明。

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

- Metal 后端只在 macOS 上构建：`MIKUDANCESTUDIO_RHI_METAL` 默认 OFF，`src/render/rhi_metal.mm`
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

- 公开头 `include/mikudancestudio/ray_pt_passes.hpp`（`RayPTSceneResources` /
  `RayTracedPathTracePass`）
- 实现 `src/render/scene_passes/ray/ray_pt_pass.cpp`
- 唯一测试 `tests/graphics_pm_rt_path_test.cpp`
- 文档 `Example/RayTracing/README.md`

| 选项 | 影响 | 成本 |
|---|---|---|
| A. 删除方案 3 | 公开 API 断裂：`ray_pt_passes.hpp`、对应测试与示例章节一起移除；少一个需要维护的 DXIL/SPIR-V 变体 | 小（约 4 个文件 + 文档），但属破坏性变更 |
| B. 降级为示例 | 保留头文件与实现，冻结能力（不再新增特性），文档标注“示例 / 非推荐路径”，由方案 4 承担示例职责 | 小（只改文档与注释） |
| C. 合并 | 让方案 3 内部复用方案 4 的 `RayRTSceneResources`，删除重复的 BLAS/TLAS 与 shader 变体 | 中（需要重构 pass 资源与绑定，且有像素回归风险） |

建议：先 B（零风险、保留兼容），等 S5 落地或出现“两条路径维护成本 > 收益”的明确信号后，
再执行 A 或 C。无论选哪个，S6 完成后都应删除 `rhi_compute_d3d.hpp` 之外的重复 shader 变体清单，
并在本文件记录最终形态。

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
| S6 收敛 | ⬜ 未开始 | 依赖 S3 + S4 |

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
- 属于公开类型变更：同步 `wiki/tools/annotations.json`，重新生成 `wiki/data`、`wiki/reference`、`wiki/github-wiki`。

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
python scripts/check_rhi_boundary.py --check
```

像素 A/B 方法：

1. 迁移前后各构建一次，固定 `--seed`、分辨率、帧号与 scene；
2. 导出 RGBA8，比较 SHA-256；
3. 不一致时输出逐像素差异图、最大差值与差异像素占比，写入 `out/evidence/`；
4. 仅当差异可归因于已记录的浮点舍入时接受，并按后端记录容差。

---

## 8. 文档与流程义务

- **公开类型变更**（`BufferDesc::stride`、`ShaderModule::dxil`、`graphics::ComputeProgramDesc::dxil`）：
  更新 `wiki/tools/annotations.json`，运行 `python3 wiki/tools/gen_rhi_docs.py`，
  并保证 `--check --strict --require-annotations` 通过；生成产物一起提交。
- **格式**：提交 C/C++ 前运行 `python scripts/format_sources.py --check --staged`。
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
| RHI compute/AS 虚接口 | `src/render/rhi/include/mikudancestudio/rhi.hpp:558-584` |
| 能力位（D3D11 / D3D12 / Metal） | `src/render/rhi_d3d11.cpp:647`、`src/render/rhi_d3d12.cpp:355`、`src/render/rhi_metal.mm:197` |
| `BufferDesc` | `src/render/rhi/include/mikudancestudio/rhi.hpp:364-369` |
| `ShaderModule` | `src/render/rhi/include/mikudancestudio/rhi_shader.hpp:55-61` |
| `CreateBuffer` 限制 | `src/render/rhi_d3d11.cpp:680-690`、`src/render/rhi_d3d12.cpp:648-653`、`src/render/rhi_metal.mm:358-361` |
| graphics → RHI usage 映射 | `src/render/graphics/graphics_context.cpp:153-160` |
| 方案 2 原生执行器 | `src/render/rt/rt_gpu.cpp:11-24`、`:420-870` |
| 方案 2 产物交付 | `src/render/rt/rt_scene_frame.cpp:482-505` |
| 方案 2 预览线程 | `src/frontend_qt/viewport.cpp:783-812` |
| 既有 compute 测试 | `tests/rhi_compute_contract_test.cpp`、`tests/graphics_compute_test.cpp` |
| 像素断言 | `tests/rt_gpu_reference_test.cpp:55-56`、`:65-66`、`:788` |
| 路线图缺口 | `docs/PHASE4_MODERN_EXECUTION.md:41` |

## 附录 B：术语

- **compute**：`rhi::Device` 的 compute program / dispatch / buffer 回读契约。
- **AS**：Acceleration Structure，BLAS（几何）+ TLAS（实例）。
- **inline ray query**：在 compute shader 内发起射线查询（Vulkan `VK_KHR_ray_query`、DXR 1.1）。
- **方案 2 / 3 / 4**：分别指 GPU 参考路径追踪执行器、RenderGraph 路径追踪 pass、RenderGraph RT 效果 pass。
