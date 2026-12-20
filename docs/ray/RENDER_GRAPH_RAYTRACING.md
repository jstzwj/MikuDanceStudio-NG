# RenderGraph 光线追踪（Ray Query）能力盘点

> 状态：**Vulkan 与 D3D12（DXR tier 1.1 + SM 6.5）**。系统层已具备加速结构（AS）导入与
> 图内 RT dispatch；用户层有两个可直接用的 RT pass；但 RT **尚未接入编辑器 / MMD 默认渲染管线**，
> 目前唯一消费者是 `code/tests/unit/graphics/graphics_lavapipe_rt_test.cpp`（`graphics_lavapipe_rt` 与
> `graphics_d3d12_rt` 两个 CTest，能力不足时 77 跳过）。D3D12 路径已由 RHI 实现并通过能力探测，
> 但本机 GTX 1070 与 D3D12 WARP 都低于 tier 1.1，功能验证留待支持 DXR 1.1 的设备。
>
> 相关文档：[公共 RenderGraph](../architecture/RENDER_GRAPH.md)、[RHI 设计总览](../architecture/RHI_DESIGN_OVERVIEW.md)、
> [RHI/MME Ray 材质](../rhi/RHI_MME_RAY_MATERIAL.md)。

## 1. 结论

| 层级 | 已有能力 | 位置 |
|---|---|---|
| 设备探测 | `GraphicsFeatures::rayQuery` / `softwareDevice`，随 `SystemInfoSnapshot` 暴露 | `code/include/mikudancestudio/graphics/system_info.hpp` |
| 资源创建 | BLAS / TLAS 创建与销毁（三角形几何 + 实例 transform/mask/customIndex） | `code/include/mikudancestudio/graphics/graphics.hpp` |
| 图内绑定 | `ImportAccelerationStructure` / `ResolveAccelerationStructure`、`RenderGraphComputeBindings::accelerationStructures` | `code/include/mikudancestudio/graphics/render_graph.hpp` |
| 图内派发 | `DispatchRayQuery`（与 `DispatchCompute` 同路径，额外打 RT 标记） | 同上 |
| 统计 / 诊断 | `RenderGraphStats::rayTracingPasses` / `importedAccelerationStructures`；`ray_query_not_supported` 等失败码 | 同上 |
| 用户层 pass | 全场景 RT 成片 pass（主射线 + 太阳阴影 + RTAO + 1 次反射 + ACES/伽马）；阴影/AO 可见性 mask pass | `code/include/mikudancestudio/ray_rt_passes.hpp`、`code/src/render/scene_passes/ray/ray_rt_passes.cpp` |
| 着色器 | 两个 `cs_6_5` inline RayQuery compute，构建期 DXC → SPIR-V → 嵌入头 | `code/src/render/shaders/ray_rt_passes.hlsl`、`code/cmake/RaySpirvShaders.cmake` |
| 场景输入 | `RayRTMeshInput`（位置/索引/逐三角形法线/反照率/粗糙度/金属度/实例矩阵/mask） | `code/include/mikudancestudio/ray_rt_passes.hpp` |
| 配置 | `.ray.txt` 的 `rt_enabled`、`rt_shadows`、`rt_reflections`、`rt_ao_samples`、`rt_floor_reflectivity` | `code/src/render/scene_passes/ray/ray_config.cpp` |
| 输出 | RGBA8 storage texture + CPU 回读 `ReadOutputRgba` | `ray_rt_passes.hpp` |
| 集成度 | 只被 RT 集成测试使用；默认 Ray-MMD RenderGraph 管线（`ray_passes_stage*.cpp`）没有 RT 分支 | — |

一句话：**能力是“完整的 Vulkan inline ray query 图内派发 + 一个自带着色的全屏 RT pass”，但还是一条
与光栅管线并行的、靠测试驱动的独立支线。**

## 2. 分层与调用链

```text
用户层（应用 / 测试）
  RayRTSceneResources::Build()          // 建 BLAS/TLAS + 属性缓冲 + compute 程序（帧外，同步等待）
  RayRTSceneResources::UpdateParams()   // 相机/太阳/天空/RT 开关 → UBO
  RenderGraph::ImportAccelerationStructure / ImportBuffer / ImportComputeTexture
  AddPass<RayTracedScenePass | RayTracedShadowMaskPass>
        │  Setup: DispatchRayQuery(program, bindings, ceil(w/8), ceil(h/8), 1)
        ▼
系统层（graphics::RenderGraph）
  Compile: 校验 rayQuery → 记录 compute dispatch → 统计 rayTracingPasses
        │  compute pass 在全部 render 命令编译完成后、帧提交前按声明顺序执行
        ▼
公共 Graphics / CommandBuffer
  Graphics::CreateBottomLevelAS / CreateTopLevelAS / CreateComputeProgram / DispatchCompute
        ▼
rhi::Device（VulkanDevice 与 D3D12Device 实现 AS 路径）
  Vulkan: VK_KHR_acceleration_structure + VK_KHR_ray_query + bufferDeviceAddress
  D3D12:  DXR tier 1.1 + SM 6.5（BLAS/TLAS + inline ray query，cs_6_5 DXIL）
```

分层约束（`AGENTS.md`）保持成立：`render_graph.cpp` 不 include 任何 RT pass；RT pass 只依赖
`graphics/` 公开头文件，编译进独立的 `mikudancestudio_ray_scene_passes` 目标，不属于
`mikudancestudio_graphics`。

## 3. 系统层能力

### 3.1 设备能力探测

- 后端在 `vkCreateDevice` 前探测 `VK_KHR_acceleration_structure`、
  `VK_KHR_deferred_host_operations`、`VK_KHR_ray_query` 三个扩展，并要求
  `bufferDeviceAddress && accelerationStructure && rayQuery` 同时为真；满足时启用扩展链并置
  `rayQuerySupported`（`code/src/render/rhi/rhi_vulkan.cpp`）。
- 该探测对**所有** Vulkan 物理设备生效：硬件 RT GPU 自动可用；Lavapipe 走 CPU 设备路径。
- `Capabilities::softwareDevice` = `VK_PHYSICAL_DEVICE_TYPE_CPU`，经
  `SystemInfoSnapshot::features` 暴露给应用。
- `GraphicsHost::CreateOffscreenSoftware()` 强制选择 CPU Vulkan 设备（驱动侧要求 Vulkan 1.3，
  `driver == Software` 时只接受 `deviceType == CPU`），是当前本机验证 RT 的入口。
- 其他后端（D3D9 / D3D11 / Metal / Null）没有任何 AS 实现，`features.rayQuery` 恒为
  `false`；RT pass 会以 `ray_query_not_supported` 失败。
- D3D12 的探测要求 `ID3D12Device5`、`D3D12_FEATURE_D3D12_OPTIONS5.RaytracingTier >= TIER_1_1`
  与 `D3D12_FEATURE_SHADER_MODEL >= 6.5` 同时成立；任一不满足时 `features.rayQuery` 为
  `false`，`CreateBottomLevelAS` 以 `ray_query_tier_below_1_1` /
  `ray_query_shader_model_below_6_5` 等具体原因失败，而不是只给笼统的“不支持”。
  inline ray query 由预编译 DXIL（`ShaderModule::dxil`，cs_6_5）驱动：DXIL 没有
  `D3DReflect`，绑定命名空间由声明种类加 `ShaderBinding::readOnly` 决定。

### 3.2 加速结构创建（公共 Graphics 层）

```cpp
AccelerationStructureHandle CreateBottomLevelAS(
    const AccelerationStructureTriangleGeometry* geometries, std::size_t count, std::string& reason);
AccelerationStructureHandle CreateTopLevelAS(
    const AccelerationStructureInstance* instances, std::size_t count, std::string& reason);
void Destroy(AccelerationStructureHandle handle);
```

- 只能表达**三角形几何**：紧排或带 stride 的 `float3` 顶点、可选 `uint32` 索引、`opaque` 标志；
  没有 AABB、曲线、顶点/索引格式选择，也没有 alpha 测试。
- 实例：行主序 3×4 object→world、`customIndex`（24 bit）、`mask`、`forceOpaque`。
- 创建时机：必须在帧外（`inFrame == false`）。Vulkan 侧把顶点/索引/实例拷进临时 host-visible
  buffer，用 `vkCmdBuildAccelerationStructuresKHR` 在 transfer 上构建，提交后**阻塞等待完成**
  （5 s 超时），再插入
  `ACCELERATION_STRUCTURE_BUILD → ACCELERATION_STRUCTURE_READ|COMPUTE_SHADER` 的全局 barrier。
  因此单次 `Build` 的耗时是同步的，不能放在每帧热路径上。
- 构建 flag 固定 `PREFER_FAST_TRACE`；没有 compact、refit、增量更新或 GPU 端构建。

### 3.3 图内导入与 RT 派发

```cpp
RenderGraphAccelerationStructureHandle
RenderGraph::ImportAccelerationStructure(AccelerationStructureHandle accelerationStructure);
AccelerationStructureHandle
RenderGraph::ResolveAccelerationStructure(RenderGraphAccelerationStructureHandle handle) const;

void RenderGraphPassBuilder::DispatchRayQuery(
    ComputeProgramHandle program, const ComputeBindings& bindings,
    std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ);
void RenderGraphPassBuilder::DispatchRayQuery(
    ComputeProgramHandle program, const RenderGraphComputeBindings& bindings,
    std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ);
```

- AS 句柄是图内局部身份（`nextAccelerationStructure` 从 `1 << 62` 起分配），图**不拥有** AS，
  调用方必须在提交帧完成前保持其存活；图不会销毁它。
- 导入要求图处于 recording 状态；AS 为空时报 `invalid_render_graph_acceleration_structure`；
  `Import` 本身不检查设备能力，能力校验发生在 `Compile`（见 3.4）。
- `DispatchRayQuery` 内部就是 `DispatchCompute` + `pass->rayTracing = true`；反过来，任何
  compute pass 只要绑定了 AS，也会被自动标记为 RT pass，并强制 `allowMerge = false`。
- 图内 compute 执行模型（v1 契约）：所有 compute pass 在 render 命令编译完成之后、帧提交之前，
  按**声明顺序**执行；同步 dispatch 会先等待已发出的 async compute fence。RT pass 因此天然
  排在所有光栅 pass 之后，且不参与 `nativePassBatching`。
- 被 culling 的判定：`hasCompute` 的 pass 是 culling 的根，RT pass 不会因为没有指向 final output
  的写而消失。
- 统计：`RenderGraphStats::rayTracingPasses` 统计实际保留下来的 RT pass；
  `importedAccelerationStructures` 按 *Import 调用次数* 累加（不是去重计数）。

### 3.4 失败语义

| 失败码 | 触发点 |
|---|---|
| `render_graph_not_recording` | `Begin` 之前或 `End` 之后调用 `ImportAccelerationStructure` |
| `invalid_render_graph_acceleration_structure` | 导入空 AS 句柄 |
| `unknown_render_graph_acceleration_structure` | 绑定未导入 / 不属于本图的 AS 句柄 |
| `ray_query_not_supported` | `Compile` 时存在 RT pass 但设备 `features.rayQuery == false`；或 `Build` 时设备不支持 |
| `ray_query_tier_below_1_1` / `ray_query_shader_model_below_6_5` / `ray_query_device5_unavailable` | D3D12 探测失败的具体原因（AS 创建时返回，便于区分驱动能力差异） |
| `invalid_render_graph_compute_pass` | 空 program、零 group、或 bindings 全空 |
| `invalid_blas_input` / `invalid_blas_geometry` / `empty_blas_geometry` | BLAS 入参非法 |
| `invalid_tlas_input` / `unknown_blas_handle` / `invalid_tlas_blas_handle` | TLAS 入参或 BLAS 句柄非法 |
| `blas_creation_failed` / `tlas_creation_failed` / `*_build_submit_failed` | 后端创建或提交失败 |

## 4. 后端契约（Vulkan）

- 设备特性：Vulkan 1.2 `bufferDeviceAddress` + `VK_KHR_acceleration_structure` + `VK_KHR_ray_query`，
  同时启用 `VK_KHR_deferred_host_operations`；`vkGetBufferDeviceAddress` 等 6 个入口点必须全部
  可加载，否则 `rayQuerySupported` 回落为 `false`。
- 描述符：compute descriptor pool 在 RT 可用时追加 `VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR`
  （同步池与 async 池各一份），`ShaderBindingKind::AccelerationStructure` 映射到该描述符类型。
- 校验：dispatch 前逐 binding 检查 AS 资源存在且已上传，否则
  `compute_acceleration_structure_required`。
- 布局：AS 只需在 dispatch 时处于可读状态；构建期 barrier 已覆盖
  `ACCELERATION_STRUCTURE_READ`。图内没有针对 AS 的额外 barrier/生命周期跟踪（AS 是静态导入）。
- 回读：`Graphics::ReadComputeTexture` 把 RT 的 RGBA8 storage texture 拷回 CPU；调用前必须确保
  之前提交的帧已完成（测试用 `GraphicsFence::Wait`）。

## 5. 用户层 RT 单元

### 5.1 `RayRTSceneResources`（`code/include/mikudancestudio/ray_rt_passes.hpp`）

```cpp
bool Build(const std::vector<RayRTMeshInput>& meshes, std::uint32_t width,
           std::uint32_t height, std::string& reason);
bool UpdateParams(const RayRTCamera& camera, const RayConfig& config,
                  std::uint32_t frameSeed, std::string& reason);
bool ReadOutputRgba(std::vector<std::uint8_t>& outRgba, std::string& reason) const;
void Release();
```

`Build` 做的事情（全部帧外、同步）：

1. 每个 mesh 建一个 BLAS（单几何、`opaque = true`；除“有无索引”外没有其它几何变体），
   `forceOpaque` 实例标志固定为真。
2. 汇总逐三角形属性：8 个 float/三角形 = `[normal.xyz, metallic]` + `[albedo.rgb, roughness]`；
   缺省法线用叉积现场计算并用法线矩阵变换，`roughness` 夹到 `[0.04, 1]`。
3. 建 TLAS（mesh 顺序 = 实例顺序，`customIndex` = 实例序号）与 `instanceOffset` SSBO。
4. 建 RGBA8 storage texture 作为输出、160 B 的 constant buffer 作为参数。
5. 用嵌入的 SPIR-V 建两个 compute program（binding 见 5.4）。

`Release()` 会销毁全部 BLAS/TLAS/缓冲/程序/texture；`Build` 开头先 `Release()`，因此不支持增量重建。

### 5.2 输入 `RayRTMeshInput`

| 字段 | 含义 | 缺省 |
|---|---|---|
| `positions` | 紧排 `float3` 顶点 | 必填，≥3 顶点 |
| `indices` | `uint32` 三角形索引 | 空 = 顶点顺序即三角形 |
| `triangleNormals` | 逐三角形法线 | 空 = 叉积计算 |
| `triangleAlbedos` | 逐三角形反照率 | 空 = 用 `albedo` |
| `albedo` / `roughness` / `metallic` | 材质标量 | `{0.85,0.85,0.85}` / `0.45` / `0` |
| `transform` | 行主序 3×4 实例矩阵 | 单位阵 |
| `mask` | 实例 mask | `0xFF` |

### 5.3 参数 `RayRTCamera` + `RayConfig`

`UpdateParams` 写入的 160 B UBO：

- 相机：eye、`tan(fovY/2)`、right/up/forward、aspect、width/height；左手系
  `forward = normalize(target - eye)`、`right = normalize(cross(up, forward))`、
  `up = cross(forward, right)`。
- 太阳：单位方向、强度、颜色。
- 天空：zenith / horizon / ground 三色 + `iblIntensity * 0.55`。
- RT：`rtShadows`、`rtReflections`、`rtAoSamples`、`frameSeed`（RTAO 抖动种子）。
- 复用屏幕空间参数：AO 半径 = `max(ssdoRadius * 2.5, 0.5)`，AO/阴影 bias = 0.02。

参数缓冲是普通 host-visible constant buffer，调用方负责在提交前写完；`UpdateParams` 不等待 GPU。

### 5.4 两个 pass

| Pass | 程序 | 输出 |
|---|---|---|
| `RayTracedScenePass` | `ray_rt_path_cs` / `RayTracedPathCS` | 着色后的 LDR RGBA（ACES + 2.2 伽马，已 tonemap） |
| `RayTracedShadowMaskPass` | `ray_rt_shadow_mask_cs` / `RayTracedShadowMaskCS` | `R = 太阳可见性`、`G = 命中 mask`、`B = RTAO`、`A = 1`；天空像素为 `(1,0,1,1)` |

两者 binding 布局一致：

| slot | 资源 | 说明 |
|---|---|---|
| 0 | TLAS | `RaytracingAccelerationStructure` |
| 1 | `RWTexture2D<float4>` | RGBA8 输出（graph storage texture） |
| 2 | cbuffer 160 B | 相机/太阳/天空/开关 |
| 3 | `StructuredBuffer<float4>` | 逐三角形 2×`float4` 属性 |
| 4 | `StructuredBuffer<uint>` | 实例 → 基础三角形偏移 |

dispatch 统一 `(ceil(w/8), ceil(h/8), 1)`，`numthreads(8,8,1)`；两个 pass 的 `Execute()` 为空，
工作全部在 `Setup()` 里以 `DispatchRayQuery` 声明。

### 5.5 着色器实际能力（`code/src/render/shaders/ray_rt_passes.hlsl`）

- **主射线**：全屏重建相机射线，`TMin 0.001 / TMax 10000`，`RAY_FLAG_FORCE_OPAQUE`；
  未命中走解析天空（zenith/horizon/ground 渐变 + 太阳圆盘 + 光晕），不采样 skybox 贴图。
- **太阳阴影**：命中点沿太阳方向做 any-hit 遮挡（`ACCEPT_FIRST_HIT_AND_END_SEARCH`），
  仅当 `rtShadows` 且 `N·L > 0` 时执行。
- **RTAO**：余弦半球采样，最多 16 个样本（`min(sampleCount, 16)`），半径取 AO 半径，
  固定 bias；每像素按 `frameSeed` 做哈希抖动。
- **反射**：单次镜面反射，仅 `smoothness > 0.25`（即 `roughness < 0.75`）时追踪；
  Fresnel + `smoothness²` 加权，命中后对反射点再算一次太阳阴影和一次近似反射着色，未命中采样天空。
- **直接光**：GGX / Smith / Schlick，仅太阳一个方向光，`kD = (1-F)(1-metallic)`。
- **间接光**：天空/地面半球 IBL 乘以 RTAO。
- **输出**：`ACESFilmic(radiance * max(exposure, 0.05))` → 伽马 2.2 → RGBA8。
- 不使用 SBT、不走 raygen/miss/closest-hit 管线、没有 any-hit 着色器、没有去噪或时间累积；
  `RayConfig` 里的解析灯、SSR/SSDO/SSSS、Bloom/DOF/描边等一律不参与 RT 成片。

### 5.6 输出

RT 输出是独立的 **compute storage texture**（`Rgba8Unorm`），可以：

- CPU 回读：`ReadOutputRgba`（测试与离屏导出用）；
- 作为其它 compute pass 的 storage texture（UAV）继续读写。

不可以：作为 RenderGraph 最终颜色附件、作为图形 pass 的 sampled 输入、或直接上屏。
`graphics_lavapipe_rt_test.cpp` 因此额外加了一个 8×8 dummy render target 作为 `SetFinalOutput`。

## 6. 配置面

`.ray.txt`（`ParseRayConfigText`）识别的 RT 键：

| 键 | 字段 | 默认 | 是否被 RT 着色器消费 |
|---|---|---|---|
| `rt_enabled` / `enable_software_rt` | `enableSoftwareRT` | `false` | 是（`ray_scene_bridge.cpp` 在 rayQuery 可用时选择 Lavapipe 软件 RT 帧） |
| `rt_shadows` | `rtShadows` | `true` | 是（`flags.x`） |
| `rt_reflections` | `rtReflections` | `true` | 是（`flags.y`） |
| `rt_ao_samples` | `rtAoSamples` | `4` | 是（`flags.z`，着色器上限 16） |
| `rt_floor_reflectivity` | `rtFloorReflectivity` | `0.45` | **否**（解析后无引用） |

注意：`RayRTSceneResources::Build` 只看设备 `features.rayQuery`，不看 `enableSoftwareRT`；
是否走 RT 路径完全由调用方决定。

## 7. 图内最小用法

```cpp
#include "mikudancestudio/ray_rt_passes.hpp"

using namespace mikudancestudio;

// 1) 帧外：建 AS / 程序 / 输出纹理，并写参数
ray::RayRTSceneResources rt;
std::string reason;
if (!rt.Build(meshes, 1920, 1080, reason))
    return false;                       // reason 见 §3.4
rt.UpdateParams(camera, rayConfig, frameSeed, reason);

// 2) 帧内：每帧重建图并导入资源
graphics::RenderGraph graph;
graph.Begin(reason);
const auto rtHandles = ray::ImportRayRTResources(graph, rt);
graph.AddPass<ray::RayTracedScenePass>("ray_scene", rt, rtHandles);

auto present = graph.AddPass("present");
present.UseColorBuffer(color, 0, graphics::LoadOp::Clear);
graph.SetFinalOutput(color);
graph.End(reason);

// 3) 编译 + 提交 + 回读
graphics::CommandBuffer commands;
graphics::RenderTextureHandle finalTarget;
graph.Compile(commands, finalTarget, reason);
graphics::GraphicsFence fence;
host.SubmitCommandBuffer(commands, &fence, reason);
fence.Wait(15000);
rt.ReadOutputRgba(rgba, reason);
```

`graph.Stats().rayTracingPasses == 1`、`computePasses == 1`、
`importedAccelerationStructures == 1` 可作为图正确性的断言（测试即如此检查）。

## 8. 验证

`code/tests/unit/graphics/graphics_lavapipe_rt_test.cpp`（CTest 名 `graphics_lavapipe_rt`，标签
`graphics;ray;rt;lavapipe`，超时 180 s，无法启用软件 Vulkan 时返回 77 跳过）：

1. `GraphicsHost::CreateOffscreenSoftware` 选中 `softwareDevice && rayQuery` 的设备；
2. 解析层场景（地板 + 两个盒子）：shadow mask 的命中率、阴影区像素数、开/关阴影的亮度差、
   地板上的 1 次反射红色分量偏移；
3. `.ray.txt` 的 5 个 RT 键解析；
4. 真实 Sour Miku PMX 模型（131143 个三角形）+ 高光地板，在 384×384 上跑完整 RT 成片，
   校验中心与天空亮度差，并把 RGBA 证据写到
   `out/evidence/ui-launch/miku-lavapipe-rt-384x384.rgba`；解析场景的证据写到
   `out/evidence/ui-launch/lavapipe-rt-analytic-256x256.rgba`。

本机 Lavapipe（llvmpipe, LLVM 21.1.8）实测输出：

```text
Lavapipe RT Device: llvmpipe (LLVM 21.1.8, 256 bits) (software=1 rayQuery=1 compute=1)
Lavapipe RT ShadowMask: floorHit=1.000 shadowedPx=2074 litPx=40433
Lavapipe RT Shadow Check: withShadows=0.598 withoutShadows=0.846
Lavapipe RT Reflection Check: maxRedShift=0.075 strongReflPx=5113
Sour Miku Lavapipe RT PASSED (131143 triangles, 384x384, skyLuma=0.875 centerLuma=0.780)
graphics_lavapipe_rt_test ALL PASSED
```

运行方式（构建目录按实际配置替换）：

```bash
ctest --test-dir <build-dir> -R graphics_lavapipe_rt --output-on-failure
# 或直接跑二进制（路径以实际构建目录为准）
./<build-dir>/graphics_lavapipe_rt_test
```

## 9. 能力边界与缺口

| 缺口 | 影响 / 说明 |
|---|---|
| 未接入编辑器与默认 MMD 管线 | `ray_passes_stage*.cpp` 没有 RT 分支；`enableSoftwareRT` 无消费者；RT 只出现在测试里 |
| 与光栅管线无混合 | compute pass 不能绑定同一张图里的 render target（depth/normal/color）；RT pass 只能自己重建主射线，做不了混合式（hybrid）去噪/复用 G-buffer |
| 输出不能回图形域 | compute storage texture 不能作 final output、不能被图形 pass 采样；只能 CPU 回读或继续当 UAV |
| AS 是静态的 | `Build` 帧外同步重建，无 refit/增量更新；每帧移动的骨骼/顶点动画需要重新 `Build` 并付出同步等待 |
| 只有不透明三角形 | 无 alpha test / any-hit / 透明排序；所有射线 `FORCE_OPAQUE` |
| 无 SBT / 管线式 RT | inline ray query 而已，没有 raygen/closest-hit/miss shader、无 payload 属性、无递归 |
| 光照模型是简化的 | 只有太阳方向光 + 半球 IBL；`RayConfig` 的解析灯、SSS、SSR、Bloom、DOF、描边都不参与；无多次弹射 GI |
| 无去噪 / 时间累积 | 1 spp 主射线 + 最多 16 样本 RTAO，依赖固定场景与解析天空；`frameSeed` 只用于 AO 抖动 |
| 参数与场景不同步 | 相机/太阳/天空要调用方手工填 `RayRTCamera` 与 `RayConfig`；不从 `SceneFrame` 相机或 MMD 灯光读取 |
| 配置项有空转 | `rtFloorReflectivity` 解析但无引用；`enableSoftwareRT` 只是标记 |
| 硬件 RT 未验证 | 代码路径对硬件 GPU 自动启用（只要驱动暴露 ray query 扩展），但本机只有 Lavapipe 实测；其它驱动的 SPIR-V 校验与 AS 行为未验证 |
| 性能/内存未量化 | 只有 256²/384² 离屏测试，无 1080p、无三角形上限、无 VRAM 预算数据 |

## 10. 若要继续推进（建议顺序）

1. **打通 compute → graphics 的纹理桥**：让 RT 输出能作为 sampled texture 被图形 pass 读取，
   或允许 `CopyComputeTexture` 到 render target。这是接入编辑器的前置条件。
2. **让 RT 读取 G-buffer**：把深度/法线暴露给 compute pass（新 binding 种类），才能做
   “光栅主可见性 + RT 阴影/反射/AO” 的混合路径，避免全屏重算主射线。
3. **用 `SceneFrame` 驱动参数**：相机、太阳、天空、模型几何从场景帧生成 `RayRTMeshInput`，
   替换测试里的手工场景。
4. **AS 缓存与按需重建**：按模型/子网格缓存 BLAS，只在变换或顶点变化时重建 TLAS/BLAS；
   把同步等待移出交互帧。
5. **硬件 RT 与像素回归**：在 RT 硬件 GPU 上跑同一套测试，并与 Lavapipe 结果做 A/B；
   把 RT 的证据纳入 `docs/process/LOCAL_VISUAL_REGRESSION.md` 的流程。
