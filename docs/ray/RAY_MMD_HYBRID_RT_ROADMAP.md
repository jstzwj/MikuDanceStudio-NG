<!-- 注意：本文件是 UTF-8 中文文档。禁止用 PowerShell 的 Get-Content/Set-Content/WriteAllText
     做批量替换（本机 PS 默认按 ANSI 往返，已损坏过同类文档）。只用编辑/写文件工具修改。 -->

# Ray-MMD 混合光追路线（预研记录，未启动）

> 2026-12-21 · W553 · CTO 牵头，图形图像主实现（待项管排期）
> 状态：**只记录路线图 + 依赖；不是立项，不是实现，不写生产代码、不下载/不引入依赖、不排日期承诺**。
> 硬前置：**Scheme3 追平 Scheme2 的门禁 G1–G4 通过，且 Scheme2 清理完全落实（tree-55e28b162e383103 完成）后**，才解除 blocked、出 hybrid-plan、分阶段实现。当前所有 hybrid 任务 blocked。
> 资源边界：不占 0.0.10（06:30 候选/12-22 20:00）、0.0.11（12-24 20:00 三核心）、0.0.12（12-25 新建工程）已排 P0/P1；不打断 Scheme3 追平/Scheme2 清理；不自行外协/增预算/引新 GPU 功能，需先报 Chief。

## 1. 用户方向（已记录）

在 Scheme3 追平 Scheme2、Scheme2 清理完全落实后，**逐步**给 Ray-MMD 渲染路径增加混合光追能力：

1. Ray-MMD 路径的 **PSSM 阴影 → RT 阴影**；
2. **AO → RTAO**；
3. **GI → SurfelGI（仅 Diffuse）**；
4. **SSR 的未命中区域用光追补全**（保留现有 SSR，不是从零新增 SSR；见 §2）。

遇到不会的部分参考 **Scheme3 实现**，不重复造轮子。具体复用/新写边界在 hybrid-plan 阶段按代码核实后确定。

## 2. 当前代码事实（只读核对，W553 时点）

### 2.1 Ray-MMD 路径现状

- **PSSM**：`RayPSSMCascadePass`（`ray_passes_stage1.cpp:210-258`；四档级联；材质 `PSSMCascadePS` 在 `ray_programs.cpp`），`ray_passes_stage3.cpp:559` 接入。
- **AO**：`RaySSAOVisibilityPass`（`ray_passes_stage1.cpp:261-294`；由 SSDO 流程使用）；`ray_config.cpp` 有 SSDO/SSR 开关。
- **GI/SSDO**：`RaySSDOPass`（`ray_passes_stage2.cpp:119-184`，Horizon Occlusion + bilateral blur）；`ray_passes_stage3.cpp:563-628`。
- **SSR 已存在**：`RaySSRPass`（`ray_passes_stage2.cpp:453-549`，ConeTrace + BlurX/Y + Combine）；配置 `enableSSR`（`ray_config.cpp:230`）。因此“添加 SSR”技术要求应按 **保留现有 SSR，增加 RT 补全其未命中区域** 处理，待产品/Chief 在 hybrid-plan 中确认。
- **RT 现有资产**：`ray_rt_passes.cpp` 的 `RayTracedScenePass`/`RayTracedShadowMaskPass`（`ray_rt_passes.cpp:432-470`，分别 dispatch path/shadow mask compute）；配置 `rt_shadows`（`ray_config.cpp:245-246`）；`ray_rt_passes.hlsl`/`ray_rt_shadow_mask_cs` 等。是否已具备可直接复用的 RTAO 输出需在 hybrid-plan 核对，当前不把它宣称为完成。
- **Scheme3 侧可参考/复用**：`rt_scheme3.cpp`、`ray_pt_pass.cpp`、`ray_scene_bvh.hpp`、`ray_scene_bridge.cpp` 等（BVH/TLAS、路径追踪、预览去噪等）；具体共享接口待 hybrid-plan 设计，不在本记录中写实现。

### 2.2 约束

- 不改变经典壳；不破坏 RayDefault/Scheme3/CPU oracle；不把混合光追与 Scheme3 主路径混为一谈。
- Ray-MMD 材质/MME/导出/截图兼容性、已有 G-buffer/延迟管线、物理/相机/时间轴不变性，都必须在后续验收矩阵中覆盖。
- 不得为混合光追绕过平面/设计总纲或现有 RT 资源边界；不重复维护两套不兼容 RT 资产栈。

## 3. 后续计划（前置解除后出正式 hybrid-plan）

建议顺序：**RT 阴影 → RTAO → SurfelGI（仅 Diffuse）→ SSR 未命中区域 RT 补全**；每阶段可单独开关/回退/比较，避免一次性大改。

正式 hybrid-plan 必须包含（当前不展开、不排期）：

1. 架构/RenderGraph 阶段：Ray-MMD deferred G-buffer → RT 阴影/RTAO/SurfelGI/SSR-RT 补全的顺序；与现有 `ray_passes_stage1/2/3` 的衔接；不硬编码场景 pass 到系统层。
2. G-buffer 与 RT 资产共享：深度/法线/材质/粗糙度/发光、BVH/TLAS/加速结构、相机/场景更新、与 Scheme3 资产的生命周期和线程边界。
3. 质量/性能/确定性：去噪/降噪、时间稳定性、闪烁/漏光/接触阴影、脚部/透明/半透明/玻璃的处理边界；固定 seed/A-B 像素/数值门禁；性能预算与低档降级。
4. 兼容性：Ray-MMD 材质/MME 可移植子集、导出、截图、经典壳、RayDefault、Scheme3、CPU oracle；Android/Windows/后端矩阵。
5. 回退/错误语义：混合光追不可用时的降级（但不隐性回退到 Scheme2）；能力门控与用户说明。
6. 验收矩阵：每阶段功能/画质/性能/平台/导出/回归；测试开发/验收独立复核；CTO 技术把关。
7. 工时/风险/里程碑/资源：由项管在 Scheme3 门禁完成、前瞻资源可用后排定；不挤占其他 P0/P1。

任何新 GPU 功能/外部工具/预算先报 Chief，由项管排期；本记录不构成承诺。

## 4. 依赖与状态

| 任务（建议） | 状态 | 前置 |
|---|---|---|
| program / hybrid-plan / rt-shadows / rtao / surfel-gi / ssr-rt-fallback / hybrid-acceptance | **blocked** | Scheme3 追平 Scheme2 门禁 G1–G4 + Scheme2 清理 G5 完全落实（tree-55e28b162e383103） |
| W553 本记录 | 已完成 | 仅路线图/预研记录，无代码改动 |

## 5. 证据索引

- `code/src/render/scene_passes/ray/ray_passes_stage1.cpp`、`ray_passes_stage2.cpp`、`ray_passes_stage3.cpp`
- `code/src/render/scene_passes/ray/ray_programs.cpp`、`ray_config.cpp`
- `code/src/render/scene_passes/ray/ray_rt_passes.cpp`、`ray_rt_passes.hlsl`
- `code/src/render/rt/rt_scheme3.cpp`、`ray_pt_pass.cpp`、`ray_scene_bvh.hpp`、`ray_scene_bridge.cpp`
- 前置：`docs/ray/SCHEME3_VS_SCHEME2_TRANSITION.md`、tree-55e28b162e383103
