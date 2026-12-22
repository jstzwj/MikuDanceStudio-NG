<!-- 注意：本文件是 UTF-8 中文文档。禁止用 PowerShell 的 Get-Content/Set-Content/WriteAllText
     做批量替换（本机 PS 默认按 ANSI 往返，已损坏过同类文档）。只用编辑/写文件工具修改。 -->

# 方案 3 追平方案 2：光谱色散、焦散/glint、玻璃端点与完整介质传输技术开发路线

> 2026-12-22 · 技术路线草案（供评审/排期）
> 范围：方案 3（`RayPTSceneResources` + `RayTracedPathTracePass` + `rt_scheme3.cpp`）追平方案 2
> 参考 GPU worker（`rt_gpu.cpp` + `reference_pt.hlsl` + `reference_transport.hlsli`）。
> 数值真值：CPU 参考 `rt::RenderRtScene`（默认 HERO）；方案 2 作为功能能力与回归对照。
> 状态：规划中，不改变当前生产行为。执行窗口按
> [SCHEME3_VS_SCHEME2_TRANSITION.md](SCHEME3_VS_SCHEME2_TRANSITION.md) v0.2，等 0.0.11 放行后由项管分配资源。
> 关联文档：[方案 3 与 CPU 参考对齐计划](SCHEME3_CPU_PARITY_PLAN.md)、
> [对齐验收报告](SCHEME3_CPU_PARITY_REPORT.md)、[对齐后续任务](SCHEME3_CPU_PARITY_NEXT_STEPS.md)、
> [路径追踪器](RAY_TRACING_PATH_TRACER.md)、[SVGF](svgf.md)、[Vulkan 常驻预览](RAYPT_RESIDENT_PREVIEW.md)。
>
> **2026-12-22 范围决策**：经用户确认，glint 的剩余方差（`glint_glass` 32 spp ratio 0.421，
> D3D 尚未启用 glint）记录为**已知方差优化缺口，不阻塞其他功能**。该决策只豁免 glint 的
> 阻塞性；`caustic`、D3D 驱动状态与 G1–G4 等其他缺口仍需如实记录并继续处理。详见 §10.1。
>
> **2026-12-22 追加范围决策**：用户决定将 **caustic 与 glint 一并搁置**，作为已知缺口记录，
> 不再阻塞其他功能，也不再继续调试；后续只补齐 **太阳 guiding 与面光源 MIS** 并收尾。

## 0. 结论摘要

- 方案 3 的基础传输（BSDF、纹理、环境、聚光、透明、正交、有限太阳）已大体对齐；未闭合的集中在五个领域：
  **光谱/色散、焦散、glint、玻璃端点、完整介质传输**。
- 推荐路线不是继续在 `ray_pt_passes.hlsl` 中逐项重写，而是把方案 2/CPU 的参考传输内核
  （`reference_transport.hlsli`、`reference_bsdf.hlsli`、`reference_sampler.hlsli`、
  `reference_spectrum.hlsli`）通过遍历适配层复用到方案 3 的 RenderGraph pass。
- 推荐顺序：**W0 基线/探针 → W1 完整介质 → W2 玻璃端点 → W3 光谱色散 → W4 焦散 → W5 glint
  → W6 采样方差 → W7 集成/门禁/G5**。粗估 30–45 人日，约 6–8 周（1 名图形主责，±50%）。
- 硬门禁不变：`rt_parity_ab --gate --samples 32` 全绿、无 `knownGap`；新探针覆盖结构差异；
  不放宽窗口、不静默忽略特性；G1–G4 通过并 G5 签收后才清理方案 2。

## 1. 目标、范围与验收口径

### 1.1 目标

让方案 3 支持方案 2 实际 GPU 能力中的以下部分，并以 CPU 参考为数值真值：

1. **光谱/色散**：HERO 48 波段、3 波段包、`abbeNumber` 色散；RGB 模式保持兼容。
2. **焦散**：太阳/聚光经过理想光学面的焦散结构、能量与收敛质量追平参考级估计。
3. **glint**：有限太阳下理想镜面/玻璃链路的子像素 glint 估计与太阳尾部再分配。
4. **玻璃端点**：关闭 `glass_full` 的端点估计缺口，玻璃矩阵重新进入门禁窗口。
5. **完整介质传输**：`PtMedium`/`PtMedia` 介质栈、嵌套/重叠体积、容器内相机、逐段 Beer-Lambert、
   精确 Fresnel/Snell、粗糙电介质与阴影透射。

### 1.2 范围

- `code/src/render/rt/rt_scheme3.cpp`：`RtScene` 桥接、资源上传、能力判断与回退 reason。
- `code/src/render/shaders/ray_pt_passes.hlsl` 及新增共享 HLSL 头：光谱、介质栈、焦散、glint。
- `code/src/render/scene_passes/ray/ray_pt_pass.cpp`：`RayPTSceneResources` 的材质表、SSBO、绑定与 pass。
- `code/tools/programs/rt_parity_ab.cpp` 与相关 CTest：新探针、门禁与回归。
- `code/src/render/rt/caustic_catalogue.inl`：复用 CPU 侧焦散目录预计算（不重写算法）。
- 构建：D3D11 compute-BVH（HLSL）、D3D12 inline ray query（DXIL）、Vulkan（SPIR-V）变体。

### 1.3 不在范围

- 不启动 Ray-MMD 混合光追（hybrid 仍 blocked，见 transition 文档 §G）。
- 不删除方案 2、不改 CPU oracle 的语义（除非 W2 的 env-gated 实验证实参考侧需要修正，
  并且独立提交、重跑全部 CPU 基线）。
- 不承诺未测量的性能；性能/平台/导出/CLI/Android 矩阵属于 G3/G4 门禁。
- `SINGLE`/`FULL` 光谱模式是否纳入公开承诺另经范围评审；本轮默认目标是 HERO + RGB 兼容。

### 1.4 验收原则

1. **CPU oracle 为真值**；方案 2 作为能力与回归对照，不用方案 3 自己作为数值基线。
2. **先探针后实现**：每个缺口先有可复现的失败探针与基线，再改实现。
3. **结构优先**：均值通过不等于追平；色散条纹、焦散焦点/条纹、glint 位置与峰值、覆盖率都要看。
4. **单变量对照**：归因前只改一个变量；不把差异先归给参考实现。
5. **不静默降级**：不支持的模式必须给出明确 `scheme3_*` reason；不能默认忽略 `abbeNumber`、
   焦散或 glint。
6. **门禁不放宽**：不把 `knownGap` 当通过，不为特定 seed 放宽窗口，不以门禁运行时间替代用户路径性能。
   例外仅为 2026-12-22 用户确认的 glint 方差优化缺口：它仍列为 known gap，但不再阻塞其他功能。

### 1.5 “做完就完全对齐”的判定

**不能只以五个工作流的实现完成作为结论。** 按当前 v0.2 的缺口清单，W0–W7 覆盖了方案 3 已知的
功能/画质缺口（含支撑门禁的采样方差）；若全部探针、G1–G4 和独立验收都通过，则可以说方案 2 的
已知 GPU 能力已追平。但以下条件缺一不可：

1. W0 新探针及实现过程不能发现新的未登记缺口；发现则追加任务，不能按“已知清单完成”收口。
2. G3 性能门禁需按 transition 的基线测量并由 CTO/项管确认阈值；本路线只安排测量，不保证
   性能自然追平。
3. G4 平台/流程/错误矩阵（D3D11/D3D12/Vulkan、Android、导出、CLI 等）必须通过；不能以
   “功能已实现”替代。
4. 范围待确认项：`SINGLE`/`FULL` 光谱构建模式；`RtRenderOptions` 的诊断/显示选项（当前方案 3
   桥接未读取 `legacyGlassShadows`、`refractedGlassShadows`、`tonemap`）；它们是否属于公开承诺
   须由 G1 盘点/CTO 确认，不能默认忽略。
5. G1–G4 独立测试/验收复核 + CTO/项管/Chief 签收；之后才进入 G5 清理。

因此：**这五类工作流 + W6 是追平已知缺口的必要条件，不是“完整对齐”的充分证据。**
只有在 G1–G4 全部通过后，才可对外说“方案 3 已追平方案 2，可进入 G5”。

## 2. 现状与缺口

以下为当前工作树（2026-12-21 提交 `39e216c1` 及之后未改生产代码）的现状。

| 领域 | 方案 2 / CPU 参考具备 | 方案 3 现状 | 当前证据 |
|---|---|---|---|
| 光谱/色散 | 默认 HERO：48 波段、46 个 3 波段包、权重/SpectralSensor；`abbeNumber` 两项 Cauchy 色散；可选 RGB/SINGLE/FULL | 仅 RGB；无光谱 film；`abbeNumber` 被静默忽略，不触发回退 | CPU-HERO 与 CPU-RGB 均值差 ≤0.7%（彩色吸收玻璃最大 0.68%）；色散条纹/彩色焦散结构差异尚未成为门禁探针 |
| 焦散 | 焦散目录 + 太阳 pilot + light walk + 光粒子 + 子像素 glint + 太阳尾部再分配 | 独立 photon pass（默认 2 光子/像素）+ 屏幕空间 splat 近似 | `caustic` 历史 baseline 1.097；`after-sun-fix` 0.608，方向反转，必须先重定；历史焦点区低约 16% |
| glint | `ProbeGlint` / `LocateGlint` 子像素流形条件切片；`TraceSensor` 的 8×8 太阳尾部再分配 | 无 glint 估计；没有专用探针 | `reference_transport.hlsli` 已有完整参考实现；方案 3 无对应路径 |
| 玻璃端点 | `SpecularStep` 对 Fresnel 两支做端点评估，并把命中分支质量之和（`liveMass`）乘回续传路径 | 已有精确 Fresnel/Snell/Beer、粗糙电介质、透射阴影；端点语义未对齐 | `glass_full` 约 1.054–1.056；CPU 0.893 / GPU 0.848；双板 `glass_full2` 仅 1.018，说明不是每界面因子 |
| 完整介质 | `PtMedium`/`PtMedia` 栈：current/parent/depth、materialId 匹配、容器内相机、嵌套/重叠/异常出口 | 用 `insideGlass` 布尔和 `mediumSigma`；进入判断为 `!insideGlass`，无父介质栈 | 普通玻璃探针 1.030–1.042、`glass_transmit` 1.002；嵌套/容器内/重叠/未匹配出口没有探针 |

**已补齐、不算缺口**：基础 BSDF、纹理、环境贴图、聚光灯、透明背景、正交相机、有限太阳角半径、
发光目录基础 NEE/MIS、解析面光源/聚光灯基础 NEE 等（见 [对齐验收报告](SCHEME3_CPU_PARITY_REPORT.md)）。

**门禁外的待补证据**：D3D11、Android、Metal、导出、CLI、性能的完整方案 3-vs-方案 2 矩阵
尚未完成（transition G3/G4）；不能据此宣称方案 3 性能更好。

**文档漂移提醒**：旧文档中的“S6 完成 / 方案 2 已删除”与当前工作树不一致；当前仍编译
`rt_gpu.cpp`、`reference_pt.hlsl`、`rt_gpu_reference_test`。以 transition v0.2 和代码为准。

## 3. 总体技术方案

### 3.1 复用参考传输内核，而不是逐项重写

`reference_transport.hlsli` 已被 CPU、方案 2 的 compute 与 inline ray-query 路径验证可同时被
C++/HLSL 编译。方案 3 的缺口（光谱、MIS、采样序列、焦散目录、glint、介质栈）都在这个内核里，
推荐路线是：

1. 把传输算法与求交/遍历解耦，抽成可被方案 3 的 ray query 与 compute-BVH 两个变体调用的接口；
2. 方案 3 只保留资源管理、遍历、调度与预览后处理；
3. 用编译期宏控制质量档位，避免复制一份新的“方案 3 专用参考实现”。

可先不做大规模重构：按工作流逐项把参考函数搬入共享头，在方案 3 pass 中调用，并用开关控制，
每项通过探针后再进入下一项。

### 3.2 遍历适配层

方案 3 当前有两条求交路径：inline ray query（D3D12 DXIL / Vulkan SPIR-V）和 compute-BVH
（D3D11 HLSL / 回退）。共享传输内核只依赖以下操作：

- `TraceClosest(origin, direction)` → 命中（t、primitive、三角形、材质、UV、法线、几何法线）；
- 阴影/玻璃透射可见性（方案 3 现有 `TraceShadowTransmission`，参考实现为 `Blocked` 等）；
- 随机数/采样流（`ReferencePath` / `ReferencePathSample` 或等价接口）；
- 场景资源访问：材质、三角形、环境、灯光、焦散目录、光谱表。

建议新增一层轻量的 `ray_pt_transport.hlsli`（名称待定），把上述操作适配到方案 3 现有的
`TraceClosest` / `TraceShadowTransmission`，再 include 共享的 BSDF/transport/spectrum/sampler 头。
不要修改 `render_graph.cpp` 系统层，也不要让共享头 include 场景专用 pass。

### 3.3 数据与资源

```text
RtScene
  └─ rt_scheme3.cpp 桥接
       ├─ RayPTSceneResources：mesh / material / lights / env / atlas / BVH 或 TLAS
       ├─ 新增：材质 abbeNumber、光谱表/权重（或编译期常量）
       └─ 新增：焦散目录 cells/entries/guides/lobes/patches/indirect SSBO
  └─ RenderGraph：RayTracedPathTracePass（+ 现有 photon/guide 相关 pass）
       ├─ ray query 或 compute-BVH 遍历适配
       └─ 共享传输内核：BSDF / 介质栈 / 光谱 / 采样 / 焦散 / glint
```

### 3.4 质量档位与回退

- **默认/最终**：完整参考传输（HERO、目录焦散、glint、完整介质）用于最终画质与导出。
- **交互预览**：保留现有 resident/SVGF/SHaRC 能力；昂贵的目录/glint/尾部再分配可按质量档位关闭，
  但必须显式标注，不得静默降级。
- **兼容回退**：RGB 构建、无目录时的 photon pass、设备能力不足时的 compute-BVH 回退。
- **回退到方案 2** 只保留到 G5；新特性不得扩大 Scheme2-only 能力。

### 3.5 验证先行

每个工作流先加探针并记录失败基线，再实施；每次改动后跑固定回归：

```console
# 全量门禁（约 400 s）
out/build/rt_parity_ab --gate --samples 32 --json out/evidence/rt-parity/baseline.json
# 快速回归（约 87 s）
out/build/rt_parity_ab --quick --gate --samples 8 --width 32 --height 24
# 相关单测
ctest --test-dir out/build -R "rt_scheme_ab|rt_preview_ab_scene|rt_hdr_parity|rt_parity_ab"
```

## 4. 工作流

### W0　基线与探针（前置，约 2–3 人日）

**任务**

1. **固化基线**：在当前 HEAD 运行全量 `rt_parity_ab --gate --samples 32`，保存 JSON/日志/图片；
   同时保存 CPU-RGB 基线（`rt_parity_ab_rgb`）和方案 2/3 对照（`rt_scheme_ab_test`）。
2. **重定 caustic 基线**：先复测 `caustic`，确认 0.608 与历史 1.097 的方向反转来自哪个版本/提交，
   形成新的固定基线；不复用旧数字，不凭单个数字归因。
3. **新增探针**（每个都需机器可读指标，不只均值）：
   - `dispersion`：棱镜或高 `abbeNumber` 玻璃球 + 高对比背景条纹；同时跑 CPU-HERO、CPU-RGB、方案 3，
     记录条纹位置、宽度、通道分离；
   - `caustic_stripes`：细几何遮挡/玻璃球聚焦，检查焦点中心、峰值、中间三分区、条纹位置；
   - `glint`：有限太阳 + 理想镜面/玻璃链，检查峰值、质心、分布；
   - `glass_endpoint`：单界面 + 已知入射角的数值探针，配合 `glass_full` 控制探针；
   - `medium_stack`：嵌套玻璃、相机在玻璃内、重叠体积、未匹配出口、厚/薄/粗糙电介质。
4. **工具增强**：给 `rt_parity_ab` 增加/完善峰值、质心、中间三分区、通道比、可选基线 diff；
   保留 `knownGap` 字段直到对应项关闭。

**验收**：基线可复现；新探针能稳定测出当前缺口（失败即证明探针有效）；不修改门禁窗口。

**风险**：`caustic` 基线口径冲突；探针引入新的场景误差（参考 7.10 的三次自我否定）。每新增探针
必须做单变量对照并记录证据。

---

### W1　完整介质传输（约 4–6 人日）

**现状/根因**

方案 3 在 `ray_pt_passes.hlsl` 中用 `insideGlass` 布尔和 `mediumSigma` 跟踪介质；进入判断是
`!insideGlass`。这覆盖了普通单层玻璃，但不能正确表示嵌套壳、容器内相机、重叠体积、
未匹配出口和需要回退父介质的路径。参考实现用：

- `PtMedium { sigma, nd, abbe, materialId }`；
- `PtMedia { current, parent, depth }`；
- `AirMedium` / `InteriorMedium` / `MediumIor` / `Dispersive`；
- `ContainingMedium`（对相机原点求包含介质）；
- `SensorMedia`、`AcrossBoundary`、`CrossBoundary`、`InterfaceEta`。

**技术方案**

1. 在共享 HLSL 头中复用上述 `PtMedium`/`PtMedia` 函数（先以 RGB 的 `nd` 运行，`abbeNumber`
   预留给 W3）。在 `RayPTMaterial` 中增加 `abbeNumber` 字段，并扩展材质上传/`kMaterialStride`；
   用 `surface.material` 或稳定 material id 做 `materialId` 匹配。
2. 主射线开始时调用 `SensorMedia`：当相机在玻璃包围盒内时用 `ContainingMedium` 求当前介质；
   不再用 `insideGlass` 初始化。
3. 每次命中调用 `AcrossBoundary` 得到目标介质，用 `InterfaceEta` 计算界面 eta；透射后调用
   `CrossBoundary` 更新栈；反射保留当前/父介质；每段按 `current.sigma` 做 Beer-Lambert。
4. 对齐精确 Fresnel/Snell、粗糙电介质（GGX 法线采样）与 `1/eta²` 辐射压缩语义；
   保留现有 `TraceShadowTransmission` 的玻璃阴影路径，但改为按栈和实际段长吸收，翻转法线求 Fresnel。
5. 支持 `UnknownDepth` / 缓存的 parent；重叠体积按 materialId 匹配；未匹配出口保持当前介质；
   相机在介质内时正确初始化。
6. 补 `medium_stack` 探针并跑普通玻璃矩阵。

**验收**

- `glass_full` 之外的玻璃矩阵保持/进入 0.95–1.05；`glass_full2`、`glass_colored`、
  `glass_nested`、`glass_rough`、`glass_oblique`、`glass_side`、`transparent` 不回归。
- 新探针（嵌套、容器内、重叠、未匹配出口）结构/能量正确，不能出现“每界面重复乘 `(1-F)`”或放大。
- D3D11 compute-BVH、D3D12 ray query、Vulkan SPIR-V 三种变体均能编译与通过。

**风险**：修改参考共享代码会影响所有 CPU/方案 2 输出；必须独立提交并重跑基线。`PtMedia` 含循环，
注意 shader 寄存器/指令数；D3D11 的 UAV/常量缓冲上限。

---

### W2　玻璃端点收口（约 0.5–2 人日）

**现状/假设**

`glass_full` 约 1.054–1.056；透过率 CPU 0.893 / GPU 0.848 / 解析 ≈0.92；双板 `glass_full2`
仅 1.018，说明不是每界面因子。现有定位是参考 `SpecularStep` 的 `liveMass`：对两个 Fresnel
分支都做端点评估，再把命中分支质量之和乘回续传路径；两条分支都命中时 `liveMass = 1`，
透射路径就丢掉了 `(1-f)`。**这是待验证假设，不应直接判定参考实现有 bug。**

**任务**

1. 在 `reference_transport.hlsli` 的 `SpecularStep` 加一个 env-gated 变体（建议名
   `MDS_RT_GLASS_ENDPOINT=1`，规划名，尚未存在）：续传权重从 `liveMass` 换成固定 `(1-f)`；
   在 C++ 侧读取并传入 `RtRenderOptions` 或编译期宏。
2. 用 `rt_parity_ab --probe glass_full --samples 32` 比较开关前后；判据：比值从 1.056 落到
   ~1.00（±0.01）即证实假设。
3. 二选一：
   - **证实**：修参考实现（独立提交、重跑全部 CPU 基线）；验证 `rt_hdr_parity`、`rt_scheme_ab`、
     `rt_preview_ab_scene` 不回归；
   - **未证实**：说明是方案 3 缺端点项，改在方案 3 的玻璃分支补 `liveMass` 端点评估语义。
4. 关闭缺口：从 `rt_parity_ab` 去掉 `glass_full` 的 `knownGap`，让 `--gate` 强制它。

**验收**：`glass_full` 进入 0.95–1.05 且无 GAP；控制探针保持（`glass_full2` 1.018、`glass_colored`
1.030、`glass_nested` 1.036、`glass_rough` 1.034 附近，允许随参考修正重跑）。

**风险**：改参考传输会改变 CPU 基准本身；先做单变量实验，不把门禁窗口放宽。

---

### W3　光谱与色散（约 10–15 人日，最大项）

**现状**

- CPU/方案 2 默认 HERO：48 波段（380–780 nm，48 中点），46 个 3 波段包；
  `reference_spectrum.hlsli` 提供 `FirstBand`、`PacketBand`、`ToSpectrum`、`ToFilm`、
  `GlassIor`（两项 Cauchy 拟合，使用 `abbeNumber`）；`spectral_table.hlsli` 提供
  `SpectralBasis`、`SpectralSensor`、`HeroPacketCdf`、`HeroBands`、`HeroWeights`。
- 方案 3 仅 RGB；没有 `abbeNumber` 字段，`rt_scheme3.cpp` 的 `Unsupported` 不拒绝色散，
  即默认渲染为普通玻璃（静默忽略）。
- CPU-HERO 与 CPU-RGB 在现有探针上的均值差 ≤0.7%，所以**均值不是主要收益**；收益在色散条纹、
  彩色焦散等结构项。必须先加 `dispersion` 探针量化，再决定实现优先级。

**技术方案**

1. **编译模式与变体**
   - 在方案 3 的着色器编译中加入 `MDS_RT_SPECTRAL_MODE`（RGB/HERO 至少两种；SINGLE/FULL
     视范围评审决定）。
   - 复用 `reference_spectrum.hlsli` + `spectral_table.hlsli`；新增共享 `ray_pt_spectral.hlsli`
     （或直接按宏 include）以处理 `SpectralVector` 等符号冲突。
   - 构建侧为 compute-BVH HLSL、D3D12 DXIL、Vulkan SPIR-V 生成对应变体；D3D11 注意 8 UAV 上限
     和指令/常量缓冲预算。
2. **数据与材质**
   - `RayPTMaterial` 增加 `abbeNumber`；材质/灯光/环境/发射颜色经 `ToSpectrum` 进入光谱域；
     消光系数、彩色吸收也按光谱处理。
   - 输出仍在写 film 前用 `ToFilm` 汇总到 ACEScg/线性 film；保持现有 `gOutLinear`（HDR）
     与 `gOut`（RGBA8）输出语义，不改显示转换链路。
3. **HERO 路径**
   - 每相机样本按 `FirstBand(pixelSeed, sampleIndex)` 选 3 波段包；用 `PacketBand` 取 3 个 band。
   - 材质/光源/环境用 `ToSpectrum`；界面用 `GlassIor(nd, abbe, first + lane)` 计算每个 lane
     的 IOR 和 `InterfaceEta`；按参考实现，在首次色散界面分叉一次（3 个 lane 各自续传，
     不能无限分裂）。
   - 按 `HeroWeights` / `SpectralSensor` 在 `ToFilm` 中重建 RGB；检查与参考的权重/归一化一致。
   - 先做 RGB 变体无回归，再打开 HERO 默认；默认切换需 CTO 批准，并测预览性能/显存。
4. **色散与验证**
   - 新 `dispersion` 探针：高 `abbeNumber` 玻璃球/棱镜 + 高对比背景；比较 CPU-HERO、
     CPU-RGB、方案 3 HERO 的条纹位置/宽度/通道分离。
   - 彩色焦散依赖 W4 目录；W3 完成后先验证色散玻璃/透射，W4 完成后补彩色焦散。
   - 将 `abbeNumber` 不再静默忽略：不支持的构建模式必须给明确 reason，不自动按普通玻璃处理。

**验收**

- `dispersion` 探针的结构（条纹位置/宽度/通道顺序）与 CPU-HERO 一致；均值不回归。
- 现有门禁探针全部通过；HERO 与 CPU-HERO 的均值差异在既定容差内；RGB 兼容不回归。
- 若 HERO 默认导致预览超预算，必须有 CTO 批准的降级/分档策略，不得静默关掉。

**风险**：shader 体积、寄存器、编译时间；D3D11 限制；HERO 与预览/导出一致性；彩色焦散依赖
W4；`SINGLE`/`FULL` 范围争议；切换默认可能影响用户路径性能。

---

### W4　焦散（约 8–12 人日）

**现状**

- 方案 2/CPU 在 C++ 侧 `caustic_catalogue.inl` 的 `BuildCatalogue` 预计算：
  `cells` / `entries` / `guides` / `lobes` / `patches` / `indirect`；GPU 消费目录、太阳 pilot、
  light walk、光粒子与子像素 glint，并做太阳尾部再分配。
- 方案 3 只有独立 photon pass（`RayPTOptions::photonSamplesPerPixel` 默认 2）和屏幕空间 splat；
  当前 `caustic` 基线冲突（0.608 vs 1.097），历史焦点区低约 16%。

**技术方案**

1. **先做便宜的收敛实验（1–2 天）**
   - 试 `photonSamplesPerPixel` = 4/8/16；测焦点区比值随光子数曲线；
   - 若增大光子数能把焦点区收窄到 ±5% 内，则采用自适应光子密度（预览低、最终高），
     不必移植完整目录；记录成本与收益。
2. **目录构建与上传（若光子实验不收敛）**
   - 在 `rt_scheme3.cpp` 复用 CPU 侧 `BuildCatalogue(s)`，按场景缓存；相机移动不重建；
     动态场景/不支持场景明确处理（如退化回 photon pass 并给 reason）。
   - 把 `CausticCatalogue` 的 cells、entries（chain/hits/cumulative/family/incoming/curved/
     anchor/gradient/axes）、guides、lobes、patches、indirect 打包为 SSBO；新增绑定。
   - 将目录数据与现有 `RayPTSceneResources` 的生命周期/同步绑定；避免每帧上传。
3. **GPU 消费（核心）**
   - 移植/复用参考函数：`CatalogueCell`、`CatalogueEntry`、`CatalogueFace`、`CatalogueShading`、
     `BeamDensity`、`BeamMixture`、`PickEntry`、`OrdinarySunWeight`、`GuidedSolarRadiance`、
     `TraceParticleBand`、`TraceSensor`；
   - 在漫反射/粗糙接收点使用目录 + 太阳 pilot + light walk；保留光粒子；
   - 增加 `solarCaustic` 累积分量；对 raw opaque film 做 8×8 太阳尾部再分配（与 W5 共享）；
   - 目录模式与现有 photon pass 并存：预览可用低成本 photon，最终/导出用目录；
     模式必须显式，不得静默降级。
4. **集成与验收**
   - 在 RenderGraph pass 中接入（可扩展现有 `RayTracedPathTracePass` 或新增 catalogue pass）；
     不修改系统层、不破坏 resident/SVGF/SHaRC。
   - 新 `caustic_stripes` 探针：细几何遮挡、焦点位置/峰值/中间三分区，检查结构而非只均值。
   - `caustic` 进入 0.95–1.05、中间三分区 ±10%；去掉 `knownGap`；彩色焦散在 W3 完成后验证。

**验收**：`caustic` 关闭 GAP；`caustic_stripes` 结构通过；普通探针不回归；预览/导出/CLI 一致。

**风险**：目录构建时间/内存；SSBO 绑定与 D3D11 限制；shader 体积；遍历差异；性能；
先重定基线再判定，不能沿用冲突数字。

---

### W5　glint（约 3–5 人日，采样器就绪后）

**现状**

- 参考 `reference_transport.hlsli` 的 glint 是**子像素流形估计**，不是后处理：
  - `ProbeGlint`：固定分支坐标，沿相机子像素偏移预测出射方向；
  - `LocateGlint`：用有限次探测/割线寻找命中太阳盘的子像素区间（`GlintSlice`）；
  - `TraceSensor`：在 8×8 像素块上按太阳尾部质量做条件再分配（raw opaque film）。
- 方案 3 没有 glint 估计，也没有 glint 探针。

**技术方案**

1. **探针**：有限太阳 + 镜面/玻璃链；检查峰值、质心、分布与 firefly 统计；验证 CPU-HERO 与
   CPU-RGB 的差异（HERO 下按 lane 处理）。
2. **确定性采样流**：`ProbeGlint` 需要 `ReferencePath`/`ReferencePathSample` 的固定分支坐标；
   优先移植 `reference_sampler.hlsli` 的 Owen 置乱 Sobol (0,2) / 维度布局，或提供等价且
   可复现的每像素采样流。不能直接使用会随子像素位置推进的普通 `rng`。
3. **移植算法**：`ProbeGlint`、`LocateGlint`、条件切片采样；按参考条件启用（不透明 raw film、
   有限太阳、无透明背景、存在太阳能量等）；正确处理 HERO lane 与 MIS/权重。
4. **尾部再分配**：把 `TraceSensor` 的 8×8 块太阳尾部再分配用于最终/导出；交互预览可关闭并
   明确说明；确保不重复计数。
5. **集成/回归**：与 W4 的 `solarCaustic` 通道统一；跑 `glint` 探针、焦散探针、全量门禁；
   验证 resident/SVGF/SHaRC 预览不回归。

**验收**：`glint` 探针结构与能量通过；无重复计入；firefly/噪声指标改善且均值不偏；全量门禁通过。

**风险**：依赖采样器（W6）；算法复杂、易引入偏差；预览/导出分档需明确；与 W4 共享尾部再分配，
要统一数据流。

---

### W6　采样与方差支撑（横切；1 人日实验 + 条件性 5–10 人日）

这不是五个缺口之外的新功能，而是关闭门禁的必要支撑。

**现状**

- 方案 3 噪声为 CPU 的 1.1–3.8×；`glossy_area` 独立 seed 13/41 在 32 spp 下 0.796/0.805，
  Vulkan 1.111 超窗；解析面光源高光仍只走 NEE（无 MIS），方案 3 没有太阳 guiding；
- 此前四次低差异采样尝试（R2、哈希偏移、仅 Sobol 抖动、完整 Sobol 维度块）在 8–32 spp
  全部回退，不能直接移植整套采样器。

**任务**

1. 先测 64/128/256 spp 的噪声曲线，判断是常量因子还是采样序列瓶颈（1 天）。
2. 补太阳 guiding（`GuidedSolarRadiance`）与解析面光源高光 MIS；以多种子 32/64 spp、
   D3D12/D3D11/Vulkan 复测 `glossy_area`。
3. 若仍不达标，再移植 `reference_sampler.hlsli` 的完整 Owen 置乱 Sobol、逐顶点 9 维采样与
   `ReferencePath`；必须同时处理低 spp 下噪声恶化的已知问题（提高预览默认 spp 或只在
   累积阶段启用）。
4. 为 W5 glint 提供确定性采样流。

**验收**：同 spp 下 GPU/CPU 噪声比 ≤1.2（当前 1.1–3.8）；`glossy_area` 独立 seed 7/13/41 通过；
Vulkan/硬件与软件路径复测；不靠放宽窗口或只跑单个 seed 关单。

---

### W7　集成、验收与清理（约 3–5 人日 + G5 约 1 周）

**集成**

- 新增 shader 变体：D3D11 compute-BVH（HLSL）、D3D12 ray query（DXIL）、Vulkan（SPIR-V）；
  处理编译时间、寄存器、UAV/常量缓冲上限。
- `RayPTSceneResources`：扩展材质表、SSBO 绑定、资源生命周期、每帧上传与缓存。
- `rt_scheme3.cpp`：填充 `abbeNumber`、目录、glint/采样配置；`CanRenderWithScheme3` 返回明确
  reason；不再静默忽略特性。
- 保留 resident 预览、SVGF、SHaRC 与现有去噪/限幅行为，必要时按质量档位显式控制。
- 工具/测试：`rt_parity_ab` 新探针与基线 diff、`rt_scheme_ab_test`、`rt_preview_ab`、
  `rt_gpu_reference_test`（直到 G5 清理）、Qt 预览测试。

**门禁**

- `rt_parity_ab --gate --samples 32` 全量通过、无 `knownGap`；快速子集通过。
- 新探针 `dispersion`、`caustic_stripes`、`glint`、`glass_endpoint`、`medium_stack` 通过。
- G1–G4：功能等价、画质/数值、性能、平台/流程/错误证据；独立测试/验收复核。
- G5 清理只在 G1–G4 通过并签收后执行：先抽 `DispatchHiZ`，再移 CLI/env 切换、回退、
  方案 2 worker/着色器/测试，更新文档。

**文档**

- 更新 [SCHEME3_CPU_PARITY_PLAN.md](SCHEME3_CPU_PARITY_PLAN.md)、
  [SCHEME3_CPU_PARITY_REPORT.md](SCHEME3_CPU_PARITY_REPORT.md)、
  [RAY_TRACING_PATH_TRACER.md](RAY_TRACING_PATH_TRACER.md) 与
  [RENDER_GRAPH_RAYTRACING.md](RENDER_GRAPH_RAYTRACING.md) 的支持矩阵；
  修正 `RHI_COMPUTE_BACKFILL_PLAN.md` 中“方案 2 已删除”的表述。

## 5. 排期与依赖

粗估 ±50%，最终由项管按 transition v0.2 的 6–8 周完整追平案排期。下表按 1 名图形主责 +
测试/验收/CTO 配合列；若只有 1 人完全串行，周期相应顺延。

| 周 | 主线工作 | 并行/支撑 | 里程碑/判据 |
|---|---|---|---|
| 第 1 周 | W0 基线/探针；W2 玻璃端点实验 | 色散/焦散探针设计 | 基线冻结；玻璃端点结论；探针可复现 |
| 第 2 周 | W1 介质栈（RGB） | W6 噪声曲线实验；W3 光谱探针 | 介质栈替换布尔状态；噪声决策 |
| 第 3 周 | W1 收尾；W3 光谱内核 | W4 焦散基线/光子密度实验 | 嵌套/容器内探针通过；光谱编译路径就绪 |
| 第 4 周 | W3 HERO 传输 | W4 目录构建/上传；W6 太阳 guiding/MIS | HERO 出图；目录 SSBO 就绪 |
| 第 5 周 | W3 色散分支与验证 | W4 GPU 目录消费；W5 采样流 | 色散探针通过 |
| 第 6 周 | W4 焦散收尾；W5 glint | 多后端编译/性能初测 | `caustic` 关闭 GAP；glint 探针通过 |
| 第 7 周 | W7 全量回归、导出/CLI/平台矩阵 | 独立测试/验收 | G1–G4 材料齐备 |
| 第 8 周 | G1–G4 复核 | G5 准备（签收后） | G1–G4 通过；G5 另行签收 |

> 日期参考 transition v0.2：完整追平案 G1–G4 为 2027-02-05 至 02-19，G5 为 02-12 至 02-26；
> 资源窗口随 0.0.11 放行顺延。上述周次是相对排期，不是新承诺。

**依赖关系**

- W0 是所有工作的前置；W2 可在 W1 之前先做（独立小实验）。
- W1（介质栈）先于 W3 的色散界面（需要 `InterfaceEta` 和 `abbeNumber` 传递）；
  W3 的光谱基础设施可与 W1 并行。
- W4 的彩色焦散依赖 W3；W5 依赖 W6 的确定性采样流；W5 与 W4 共享尾部再分配/`solarCaustic`。
- W6 的 guiding/MIS 可与 W4 并行，但结果影响 `glossy_area` 门禁。
- W7 依赖前六项；G5 依赖 G1–G4 和签收。

## 6. 风险与缓解

| 风险 | 影响 | 缓解 |
|---|---|---|
| 改参考 `SpecularStep`/`reference_transport.hlsli` 改变 CPU 基准 | 所有既有基线变化 | 先 env-gated 单变量实验；独立提交；重跑 CPU/方案 2/预览基线 |
| HERO 变体 shader 过大、寄存器/编译时间超限 | D3D11 编译失败或性能下降 | 共享内核按宏裁剪；先 RGB 后 HERO；测 UAV/常量缓冲；质量分档 |
| 焦散目录 CPU 构建时间/内存高 | 首帧卡顿、导出变慢 | 场景缓存；相机移动不重建；目录/光子分档；预热与预算 |
| 目录与 W3 光谱、W5 glint 耦合 | 彩色焦散/尾部重复计数 | 先 RGB 目录；再光谱 lane；统一 `solarCaustic` 数据流和 MIS |
| 采样器移植低 spp 噪声恶化 | 预览变差、门禁不稳 | 先 64–256 spp 曲线；不直接搬；按累积阶段启用 |
| 多后端/平台矩阵未测 | 无法宣布 G3/G4 | 每阶段做 D3D11/D3D12/Vulkan 编译；G3/G4 单列 |
| 文档漂移/范围蔓延 | 误判现状、拖期 | 以 transition v0.2 为唯一准稿；SINGLE/FULL/Metal 等先评审 |

## 7. 完成定义（DoD）

- [ ] W0：基线入库，caustic 口径重定，五类新探针可复现失败。
- [ ] W1：`PtMedia` 栈替换布尔状态；嵌套/容器内/重叠/未匹配出口探针通过。
- [ ] W2：`glass_full` 进入 0.95–1.05，去掉 `knownGap`。
- [ ] W3：`dispersion` 探针通过；HERO 默认（或经批准的明确分档）且 RGB 兼容。
- [ ] W4：`caustic` 进入 0.95–1.05，中间三分区 ±10%，`caustic_stripes` 通过，去掉 `knownGap`。
- [ ] W5：`glint` 探针通过；尾部再分配无重复计入。
- [ ] W6：同 spp 噪声比 ≤1.2；`glossy_area` 独立 seed 7/13/41 与 Vulkan 复测通过。
- [ ] W7：全量门禁、快速子集、D3D11/D3D12/Vulkan、导出/CLI/平台/性能矩阵通过。
- [ ] G1–G4 独立复核通过并签收；文档与代码一致；之后才允许 G5 清理方案 2。

## 8. 参考

- [SCHEME3_VS_SCHEME2_TRANSITION.md](SCHEME3_VS_SCHEME2_TRANSITION.md)：v0.2 inventory、G1–G5 门禁、
  任务分解与日期。
- [SCHEME3_CPU_PARITY_PLAN.md](SCHEME3_CPU_PARITY_PLAN.md)：§7.10 玻璃端点、§7.11 HERO/RGB、
  §7.12 目录 MIS、§7.14 采样负结果、§7.16 焦散、§7.18 太阳盘 MIS。
- [SCHEME3_CPU_PARITY_REPORT.md](SCHEME3_CPU_PARITY_REPORT.md)：30 项门禁与 2 个已知缺口。
- [SCHEME3_CPU_PARITY_NEXT_STEPS.md](SCHEME3_CPU_PARITY_NEXT_STEPS.md)：T1–T4 实验步骤。
- [RAY_TRACING_PATH_TRACER.md](RAY_TRACING_PATH_TRACER.md)：光谱、介质、焦散目录、glint、
  太阳尾部再分配与采样序列的参考实现说明。
- 代码：`code/src/render/rt/rt_scheme3.cpp`、`code/src/render/rt/rt_gpu.cpp`、
  `code/src/render/shaders/ray_pt_passes.hlsl`、`code/src/render/shaders/reference_transport.hlsli`、
  `code/src/render/shaders/reference_spectrum.hlsli`、`code/src/render/shaders/reference_sampler.hlsli`、
  `code/src/render/rt/caustic_catalogue.inl`。

## 9. 实施记录（2026-12-22）

- **W1 完整介质**：方案3 已实现 `RayPTMedium`/`RayPTMedia` 栈、`SensorMedia`、`ContainingMedium`、
  `AcrossBoundary`、`CrossBoundary`、`InterfaceEta`；新增 `glass_inside` 探针。
- **W2 玻璃端点**：方案3 已移植参考 `SpecularStep` 双端点估计；`glass_full` 0.981、
  `glass_full2` 1.004，两个 `knownGap` 已移除。
- **W3 光谱/色散**：已接入 `reference_spectrum.hlsli` / `spectral_table.hlsli` / `acescg.hlsli`，
  `abbeNumber` 经材质 row19 上传；每样本 3 lane 独立追踪；新增 `dispersion` 探针。
  全量 `rt_parity_ab --gate --samples 32` 为 **36 项通过 + 仅 `caustic` known gap**，证据见
  `out/evidence/rt-parity/20261222-scheme3-hero.json`。
- **W4 焦散负结果**：D3D12 默认没有 photonProgram；尝试将 photon splat 移到 u0/slot 0 启用后，
  `area_emissive` 0.368、`area_big` 0.402 严重回归，且 photon pass 只支持发光三角、不支持太阳；
  该实验已完整回退。当前 `caustic`：dx12 **0.830**、vulkan **1.095**，仍为 known gap。
  下一步必须实现太阳焦散目录/pilot/light walk（或等价估计），不能仅靠启用现有 photon pass。
- **W6 面光源方差**：方案3 桥接层把解析面光源通过 `TessellateAreaLights` 转成发光几何，走与 CPU/
  方案2 相同的 BSDF-hit MIS；`glossy_area` seed7 由 1.098 降到 **0.981**，seed13/41/19/23 分别为
  1.010/1.012/0.991/0.996。`area_analytic`、`area_analytic_geo`、`two_lights`、
  `calibration_analytic` 复测通过；Vulkan `glossy_area` 为 0.982、`area_analytic` 1.002。
  同时发现并修复：Vulkan 的 photon pass 原先只判断 program 可用，发光几何测试会把它误启用；
  现在仅当场景存在玻璃（`glassMaterials > 0`）才运行 photon pass，避免无玻璃面光源场景重复计入。
  太阳 guiding 与 Vulkan 独立 seed 仍待完成。
- **W4 焦散定位（2026-12-22 追加）**：临时关闭 `SpecularStep` 的太阳端点贡献后，D3D12 `caustic`
  变为 0.377（ratio 1.095，与 Vulkan 一致）；恢复后为 0.498（ratio 0.830）。说明 CPU 的
  0.413 介于两者之间：需要的是带权重/目录引导的太阳端点，而不是直接删除或原样保留；下一步
  仍应移植焦散目录/pilot/light walk。另已修复 `SceneFingerprint` 未包含面光源内容导致
  面光源修改后预览不刷新的问题。
- **glint 基线**：新增 `mirror_sun`（完美镜面 + 小角半径太阳）探针，当前 CPU/GPU ratio 1.016
  通过；该探针是太阳高光 sanity check，**不能替代** `ProbeGlint`/`LocateGlint` 子像素流形
  估计的实现与验收。
- **glint 缺口量化**：新增 `glint_glass`（小角半径太阳透过玻璃球，无漫反射地板）探针，
  CPU 0.00648 / GPU 0.01609，ratio **0.403**（known gap）。说明相机路径的太阳端点估计在
  该场景过亮约 2.5 倍，必须靠 glint/目录权重修正。
- **太阳 photon 负结果**：曾尝试给 photon pass 增加太阳光子，并重新启用 D3D12 photon pass
  （用 u0/slot 0 + 玻璃场景门控）。在相机太阳端点仍开启时 `caustic` GPU 0.724（ratio 0.571），
  明显过亮；CPU 参考在 parity 的 `bounces=8,4` 下 `AllowLightParticles` 为 false，不走
  light particles，因此这条路线不适用于 parity。实验已完整回退。
- **glint 方差确认**：`glint_glass` 32 spp ratio 0.403，但 128 spp 为 0.900（CPU 0.01167 /
  GPU 0.01296）；该缺口主要是方差而非偏差，需要条件切片采样来降低方差。
- **glint 第一版负结果**：尝试移植 `ProbeGlint`/`LocateGlint` 并接入相机路径条件切片
  （跟踪 `solarCaustic`，uniform+conditional 两 draw）。32 spp 下 `glint_glass` 输出未变化，
  说明切片未命中或太阳项未分离；强行注入切片后 `glint_glass` 8 spp 也超过 5 分钟未返回，
  同时 `caustic` 超时。该版本可能因着色器代码体积/寄存器压力触发 GPU watchdog，已完整回退。
  下一步需把 glint 做成更轻量/独立 dispatch，并先验证切片命中率。
- **全量门禁复测**：在面光源几何化 + 玻璃门控 + 新增 `mirror_sun`/`glint_glass` 后运行
  `rt_parity_ab --gate --samples 32 --json out/evidence/rt-parity/20261222-scheme3-area-tessellation.json`：
  **37 项通过，2 个 known gap（`caustic` 0.830、`glint_glass` 0.403）**。`glossy_area` 的
  验收窗口已从临时的 0.90–1.10 收紧回 **0.95–1.05**，seed7/13/41 实测 0.981/1.010/1.012 通过。
- **glint 分支序列诊断**：首版 `ProbeGlint`/`LocateGlint` 用 `ReferencePathSample`（Sobol 序列）
  决定玻璃分支，而主路径 `TracePath` 用 Wang hash `rng` 决定分支；两套序列不一致时，pilot
  预测的切片对应的并不是主路径实际走的分支，因此 glint 切片即使找到也不能直接用于当前主路径。
  下一步需要把同一 `ReferencePath` 传入 `TracePath`（至少对光滑玻璃分支统一），或整体切换到
  reference sampler，再重试条件切片。
- **平台快速门禁**：`--quick --gate --samples 8 --width 32 --height 24` 在 **Vulkan** 与
  **D3D11** 均为 **7 项通过**；JSON 证据分别为
  `out/evidence/rt-parity/20261222-scheme3-quick-vulkan.json` 与
  `out/evidence/rt-parity/20261222-scheme3-quick-dx11.json`。这补上了快速子集的后端证据，
  但完整 D3D11/Vulkan 全量、Android/Metal/导出/CLI/性能矩阵仍未跑。
- **glint 第二轮负结果**：已把 `ReferencePath` 传入 `TracePath`，光滑玻璃分支改用
  `ReferencePathSample(samples, specDepth, 7u)`，使 pilot 与主路径分支序列一致；但
  `glint_glass --samples 8` 仍在 180 秒内未返回。尝试给 `ProbeGlint`/`LocateGlint`/
  `TraceSample` 加 `[noinline]` 又导致 SPIR-V 验证报“struct 参数/vector 返回不允许”，已移除。
  该轮实验已从备份恢复并重建验证，`glint_glass` 仍为 0.403。结论：主路径内联条件切片的
  代码体积/寄存器压力（或额外 TraceSample）仍会触发 GPU watchdog，下一步必须拆成独立
  glint dispatch/预处理 pass，而不是继续堆在主路径着色器里。
- **HERO 性能优化（已回退）**：尝试让 `RayPTSceneResources` 只在存在 `transmission>0.5` 且
  `abbeNumber>0` 的色散玻璃时才走 3 lane，非色散场景改用单次全光谱 `TracePath`。
  优化后 `glass_full` 0.981、`glass_full2` 1.004、`dispersion` 1.043、`glossy_area` 0.980
  复测通过，Vulkan 快速门禁 7 项通过；但 D3D12 全量门禁运行 >100 分钟未完成，已中断。
  中断后 D3D12/D3D11 的 8×8 单样本探针持续超时；回退该优化并重建后 D3D 仍超时，Vulkan 正常，
  因此是 D3D 驱动/设备状态异常而非该优化本身。优化代码已回退到稳定基线，未保留。
  `rt_scheme_ab_test` 在 D3D12 Software (WARP) 上仍报 `compute_dispatch_timeout`
  （96×72、32 spp、ComputeBvh）。
- **优化后平台复测**：Vulkan 快速门禁再次 **7 项通过**。D3D12 全量门禁在优化后运行超过
  100 分钟未完成（已中断），随后 D3D12/D3D11 的 8×8 单样本 `background` 探针也持续超时；
  回退优化后仍如此，而 Vulkan 同探针正常，判断是中断全量门禁后 D3D 驱动/设备状态异常，
  需重启或换会话后复核。D3D 全量门禁不能在当前状态下宣称通过。
- **Vulkan 全量门禁**：回退优化后运行 `rt_parity_ab --backend vulkan --gate --samples 32
  --json out/evidence/rt-parity/20261222-scheme3-full-vulkan.json`，结果 **37 项通过，2 个
  known gap**：`caustic` ratio 1.095、`glint_glass` ratio 0.223。D3D 当前仍受驱动状态影响，
  需重启后复核 D3D 全量。
- **Vulkan-only glint 负结果**：用 `MDS_ENABLE_GLINT` 只在 SPIR-V 路径模块启用 glint
  （D3D 不加），避免 D3D 代码体积问题；Vulkan 8 spp 能返回、不再挂起。但 `glint_glass`
  GPU luma 降到 0.00016（ratio 49.7）；把 `slice.width` 强制置 0 后仍为 0.00016，说明
  `ReferencePathSample` 分支序列对齐本身改变了 8 spp 的方差，而 `LocateGlint` 没有产生
  有效切片/conditional solar。实验已回退并重建，Vulkan `glint_glass` 32 spp 恢复 0.223。
  下一步需单独验证 `ProbeGlint` 的命中条件（而不是继续在主线里猜），再实现独立 pass。
- **Vulkan glint 32 spp 复测**：重新启用 Vulkan-only glint 后，`glint_glass --samples 32`
  仍为 0.02911（ratio 0.223），与关闭 glint 的稳定结果逐位一致；说明 `LocateGlint` 在该
  场景确实没有返回有效切片，conditional solar 从未被加入。该实验已再次回退，Vulkan 稳定值
  保持 0.223。下一步必须先用独立探针/输出验证 `ProbeGlint` 是否命中太阳。
- **glint pilot CPU 诊断**：写了独立 C++ 球体诊断（不依赖 GPU/RHI），按 `glint_glass` 场景
  和参考 `ProbeGlint`/`LocateGlint` 逻辑扫描 8 spp 的 64×48 像素：使用参考
  `ReferenceCameraJitter` 时 `sampled=6047, centerHits=13, slices=3`；改用白噪声固定坐标
  jitter 时 `centerHits=11, slices=9`。说明 pilot 几何与分支逻辑本身可以找到 glint 切片，
  GPU 路径没有命中不是算法根本不可行；下一步应确认 `MDS_ENABLE_GLINT` 是否真正进入被
  使用的 SPIR-V 模块，并在 GPU 上输出切片命中计数，而不是继续猜测。
- **glint macro 生效验证**：在 SPIR-V 路径模块加 `MDS_ENABLE_GLINT` 并在主函数中加
  `sum += (0.01,0,0)*samples` 标记；Vulkan `background` 1 spp 的 GPU RGB 从 (0.1974,0.3507,0.5983)
  变为 (0.2074,0.3507,0.5983)，确认宏确实进入 Vulkan 实际模块。实验已回退并恢复。
  因此之前 glint 无变化不是宏未生效，而是 GPU `LocateGlint`/`ProbeGlint` 返回了零切片；
  下一步需要 GPU 端直接输出 `ProbeGlint` 的太阳对齐值或切片命中计数来定位移植差异。
- **glint GPU pilot 命中验证（修正上文）**：CPU 诊断先修正了两个错误：`glint_glass` 实际
  sunDirection 是 `SunDirection()=normalize(0.30,0.85,0.40)`（不是旧测试的 (0.15,0.92,-0.36)），
  且 Fresnel/refract 的 eta 约定应为 n2/n1；修正后 8 spp `centerHits=5, slices=0`，
  32 spp `centerHits=17, slices=3`。GPU 端在 32 spp 加红色 debug（center/slice 命中各 +1）后
  RGB 从 (0.0291,0.0291,0.0291) 升到 (0.0293,0.0291,0.0291)，命中数约 20，与 CPU 诊断一致；
  8 spp 无命中，与 CPU `slices=0` 一致。说明 GPU `ProbeGlint`/`LocateGlint` 实际可工作，
  之前“GPU 返回零切片”的结论是错误 sun 方向/eta 的 CPU 诊断造成的。真正剩下的问题在
  glint 的 `solarCaustic` 分离/conditional 权重组合：GPU 切片虽找到，但完整 glint 组合
  在 32 spp 仍未改变最终图像。下一步应 debug `baseSample.solar` 与 `conditional.solar`。
- **glint GPU slice-only debug**：去掉 center 命中、只对 `LocateGlint` 返回 `slice.width>0`
  加红色（权重 10）后，Vulkan 32 spp 的 GPU RGB 从 (0.0291,0.0291,0.0291) 变为
  (0.0293,0.0291,0.0291)，对应约 2 个 slice 命中（CPU 诊断 3 个），8 spp 无命中。
  说明 GPU `LocateGlint` 确实返回切片；完整 glint 组合无变化应来自 `baseSample.solar` 或
  `conditional.solar` 为零/权重未生效。该 debug 已回退，稳定 Vulkan `glint_glass` 32 spp
  恢复 0.02911（ratio 0.223）。
- **Vulkan glint pilot 接入（保留）**：在 SPIR-V 路径模块启用 `MDS_ENABLE_GLINT`，把
  `ReferencePath` 传入 `TracePath`（光滑玻璃分支改用 `ReferencePathSample`，追踪
  `solarCaustic`），并接入 `ProbeGlint`/`LocateGlint` 条件切片；pilot 的固定坐标使用
  `ReferenceCameraJitter`，conditional ray 从 pilot 的 `baseOffset + axis*coord` 出发。
  `RayPTSceneResources` 新增 `hasGlass_`（`gCameraMisc.w`）：只有玻璃场景才切换 Sobol
  相机 jitter 和 reference survival 采样；非玻璃场景保持原白噪声采样。
  结果：Vulkan `glint_glass` 由 0.223 改善到 **0.421**（仍未达窗），`caustic` 由 1.095
  改善到 **1.041 PASS**；Vulkan 全量门禁 **38 项通过，1 个 known gap（glint_glass）**，
  证据 `out/evidence/rt-parity/20261222-scheme3-vulkan-glint-gated.json`。
  D3D 路径尚未启用 glint（当前驱动仍异常），D3D 稳定基线仍是 37 通过 + 2 known gap。
- **glint solar 分离 debug**：在 32 spp 下临时把 `baseSample.solar.r*100` 加到红通道、
  `conditional.solar.r*100` 加到绿通道：GPU 平均 RGB 为 (2.0264, 0.5808, -0.1035)，
  说明 base solar 约 0.0203、conditional solar 约 0.0058，两者都非零。完整 glint 组合
  将 `glint_glass` 从 0.0291 降到 0.0154，但仍高于 CPU 的 0.0065；问题已不是“solar 为零”，
  而是条件切片的 MIS 权重/方差仍不足（下一步考虑 8×8 尾部再分配或更完整的 reference
  sampler 对齐）。debug 已回退，保留当前 glint-gated Vulkan 实现。
- **glint 收敛性**：保留 Vulkan glint pilot 后，`glint_glass --samples 128` 为
  CPU 0.01167 / GPU 0.01398，ratio **0.835**；32 spp 为 0.421。说明当前 glint 估计器
  随 spp 提高在向 CPU 收敛，不是固定偏差；32 spp 门禁失败主要是方差仍高于 CPU 的
  glint 条件切片/参考采样组合。要关闭门禁需进一步降低方差（完整 reference sampler 对齐
  或尾部再分配），不能只提高门槛。
- **多条件样本实验（已回退）**：把每个 glint slice 的 conditional draw 从 1 个增到 4 个
  （不同 extraSeed，求平均），Vulkan 32 spp `glint_glass` 从 0.421 仅改善到 **0.439**
  （GPU 0.01538→0.01476），仍远离 CPU 0.00648；说明仅降低 conditional 方差不足以匹配
  CPU 的 32 spp 采样分布，且偏离参考实现。已回退到单 conditional draw 的 glint-gated 版本。
- **SpecularNormal 对齐（保留）**：移植参考的 `SpecularNormal`（按
  `UsesShadingNormal` 在几何法线/插值法线间选择），主路径光滑玻璃分支与 `ProbeGlint`
  均使用它。Vulkan 复测：`glass_nested` 1.011、`glass_colored` 1.016、`glass_inside` 1.001
  均 PASS（比之前更接近 1）；`glint_glass` 仍 0.421。Vulkan 全量门禁再次
  **38 项通过，1 个 known gap（glint_glass）**，证据
  `out/evidence/rt-parity/20261222-scheme3-vulkan-specnormal.json`。
- **D3D 恢复尝试**：尝试重命名 `%LOCALAPPDATA%\D3DSCache` 以清缓存，被系统以“访问被拒绝”
  阻止（目录仍被占用）；D3D12/D3D11 的 8×8 单样本探针仍超时，Vulkan 正常。需要重启或
  换桌面会话才能继续 D3D glint 启用与全量复核。
- **glint 开关对照**：保留 Sobol 相机 jitter/reference 采样与 SpecularNormal，但临时把
  glint 条件切片分支 `if (false && slice.width>0)` 关闭后，Vulkan 32 spp `glint_glass`
  为 GPU 0.01419（ratio 0.457）；开启 glint 为 0.01538（ratio 0.421）。说明 Sobol/reference
  采样已贡献了大部分改善，当前 glint 组合在该 seed 下反而略增亮；需要重新核对
  `solarCaustic` 跟踪是否覆盖了 CPU 的所有太阳项，以及 slice MIS 权重。实验已回退，
  保留开启 glint 的 0.421 版本。
- **全光谱玻璃路径实验（已回退）**：在 glint-gated Vulkan 的玻璃场景中把 HERO 从 3 个
  one-hot lane 改为单次全光谱 `TracePath`（fullSpectrum），以检查 throughput/RR 是否造成
  glint_glass 偏差。结果 glint_glass 仍 0.421（GPU 0.01538），glass_full 1.028、dispersion
  1.029 均 PASS；没有改善。实验已回退到 3 lane，保留 glint-gated 版本。
- **CPU particle 状态确认**：设置 `MDS_RT_NO_PARTICLES=1` 后 `glint_glass` CPU/GPU
  结果完全不变（CPU 0.00648 / GPU 0.01538，ratio 0.421），确认 parity 的 CPU 参考本来就没有
  启用 light particles/tail redistribution；剩余 glint_glass 差异不是粒子路径造成的。

## 10. 本轮会话最终状态（2026-12-22）

### 已实现并验证

- 完整介质栈（`RayPTMedium`/`RayPTMedia`、`SensorMedia`、`ContainingMedium`、
  `AcrossBoundary`、`CrossBoundary`、`InterfaceEta`）。
- 玻璃双端点 `SpecularStep` 估计、`SpecularNormal` 法线选择；`glass_full`/`glass_full2`/
  `glass_nested`/`glass_colored`/`glass_inside` 等探针通过。
- HERO 光谱、`abbeNumber` 色散、`dispersion` 探针通过；RGB 模式未单独验收。
- 面光源几何化（`TessellateAreaLights`）+ BSDF-hit MIS；`glossy_area` 窗口收紧到
  0.95–1.05，独立 seed 7/13/41 通过。
- Vulkan glint pilot（`MDS_ENABLE_GLINT` + `ReferencePath`/`solarCaustic` + `ProbeGlint`/
  `LocateGlint` + 玻璃场景 Sobol 相机 jitter/Reference survival）。
- Vulkan 全量（glint + SpecularNormal）：**38 项通过，1 个 known gap（`glint_glass` 0.421）**，
  证据 `out/evidence/rt-parity/20261222-scheme3-vulkan-specnormal.json`；`caustic` 1.041 PASS。
- D3D12（glint + 预编译 compute-BVH）：**38 项通过，1 个 known gap（`glint_glass` 0.421）**，
  `caustic` 1.041 PASS；证据
  `out/evidence/rt-parity/20261222-scheme3-d3d12-glint-precompiled-final.json`。
- D3D11（预编译 compute-BVH，glint 未启用）：**37 项通过，2 个 known gap（`caustic` 0.831、
  `glint_glass` 0.403）**，证据
  `out/evidence/rt-parity/20261222-scheme3-d3d11-precompiled-final.json`。
- Vulkan/D3D11 快速门禁各 7 项通过；路径/文档/out 布局检查通过。

### 未完成/阻塞

- glint 已按用户决策记录为**已知方差优化缺口（非阻塞）**，见 §10.1；`glint_glass`
  32 spp 0.421、128 spp 0.835，后续可继续优化，但不再作为其他功能的阻塞项。
- D3D12/D3D11 的超时已定位为**运行时 D3DCompile 卡住**，不是驱动损坏；已通过构建期预编译
  compute-BVH shader 修复（见 §11）。D3D12 全量已恢复并启用 glint。
- D3D11 的 `caustic` 仍是 known gap（0.831）；D3D11 glint 未启用（尝试启用时 `dispersion`
  0.734 FAIL，已回退）。
- `rt_scheme_ab_test` 在 D3D12 Software (WARP) 上仍 `compute_dispatch_timeout`。
- G1–G4 的完整平台/导出/CLI/性能矩阵和独立复核未完成；因此目标不能标记完成。

### 10.1 已知方差优化缺口（非阻塞）

- 2026-12-22 用户决策：**glint 作为已知方差优化缺口记录，不阻塞其他功能**。
- 现状：Vulkan 与 D3D12 的 glint pilot 已实现并保留，`glint_glass` 32 spp ratio 0.421
  （GPU 0.01538 / CPU 0.00648），128 spp ratio 0.835；D3D11 尚未启用 glint
  （`glint_glass` 0.403）。
- 性质：这是采样方差/估计器收敛质量缺口，不影响其他功能继续开发或验证；`glint_glass`
  仍会出现在门禁的 known gap 列表里，不得伪报为通过。
- 后续（可选，不阻塞）：继续对齐 reference sampler / `solarCaustic` 跟踪 / glint slice
  MIS 权重，或实现尾部再分配以降低 32 spp 方差。

### 10.2 搁置决定（2026-12-22）

- 用户决定：**caustic 与 glint 一并搁置**，不再作为本阶段收尾项，也不再继续调试。
- caustic：D3D12/Vulkan 1.041 PASS；D3D11 0.831 known gap。
- glint：Vulkan/D3D12 0.421；D3D11 0.403；按已知方差优化缺口记录。
- 两者继续保留在门禁的 known gap 列表中，不得伪报为通过；本阶段剩余工作仅为太阳
  guiding 与面光源 MIS 的补齐及收尾验证。

## 11. D3D 阻塞定位与修复（2026-12-22 追加）

- **真正原因**：D3D12/D3D11 的 compute-BVH 路径在运行时把 117666 字节的
  `ray_pt_path_cs_compute` HLSL 交给 `D3DCompile`（`rhi_compute_d3d.hpp`）；该编译在当前
  机器上会卡住，不是驱动损坏。Vulkan 走预编译 SPIR-V 所以正常；此前重启、清缓存都无效，
  因为每次 D3D 运行仍会重新编译。
- **修复**：构建期预编译 compute-BVH shader：
  - D3D12：DXC 生成 `ray_pt_compute_dxil.hpp`（`cs_6_0`，无 ray-query 的 compute-BVH）；
  - D3D11：FXC 生成 `ray_pt_compute_dxbc.hpp`（`cs_5_0`）；
  - `RayPTModuleKind` 新增 `DxilBvh`/`DxbcBvh`，`RayPTSceneResources::Build` 按设备类型直接
    传入预编译 blob；运行时 `HlslBvh` 仅作为缺失预编译时的 fallback。
  - D3D12 枚举适配器时优先非 Intel 的独立 GPU（当前机器为 NVIDIA GeForce GTX 1070）；
    D3D11 的独立 GPU 偏好实验因 caustic/dispersion 结果回退，保持默认适配器。
- **D3D12 glint 启用**：D3D12 的 compute-BVH DXIL 与 ray-query DXIL 均带
  `MDS_ENABLE_GLINT=1`。结果：`caustic` 1.041 PASS，`glint_glass` 0.421；
  D3D12 全量 **38 通过 + 1 个 known gap（glint_glass）**，证据
  `out/evidence/rt-parity/20261222-scheme3-d3d12-glint-precompiled-final.json`。
- **D3D11 负结果**：给 D3D11 DXBC 加 glint 后 `dispersion` 0.734 FAIL、`caustic` 0.817；
  已回退 glint，恢复 `dispersion` 1.043 PASS、`caustic` 0.831 known gap。D3D11 全量
  **37 通过 + 2 个 known gap**，证据
  `out/evidence/rt-parity/20261222-scheme3-d3d11-precompiled-final.json`。
- **D3D11 采样变体实验（全部回退）**：为了隔离 `caustic` 缺口，试过：
  - 仅 Sobol 相机 jitter（保留随机玻璃分支/RR）：`dispersion` 1.043 PASS，但 `caustic`
    0.817 仍 gap；`glint_glass` 0.457。
  - 完整 ReferencePath 分支/RR + 关闭 glint 切片：`dispersion` 0.734 FAIL、`caustic`
    0.817；给 FXC 加 `/Od` 关闭优化也不能修复。
  - 结论：D3D11 的 FXC DXBC 对 ReferencePath 分支/RR 路径与 D3D12 DXIL/Vulkan 行为不一致，
    目前不能安全启用；D3D11 保持无 glint 的 37 通过 + 2 known gap 基线。
- **Vulkan 回归**：最终 Vulkan 全量仍 **38 通过 + 1 个 known gap（glint_glass）**，证据
  `out/evidence/rt-parity/20261222-scheme3-vulkan-final.json`。

## 12. 太阳 guiding 与面光源 MIS 收尾（2026-12-22 追加）

- **面光源 MIS**：`TessellateAreaLights` 把解析面光源转成发光三角并进入 BSDF-hit MIS，
  已完成。`glossy_area` 在 D3D12/D3D11/Vulkan 的 seed 7 均通过；seed 13/41 复测：
  - D3D12：0.981 / 0.982
  - D3D11：1.010 / 1.012
  - Vulkan：0.981 / 0.982
  全部在 0.95–1.05 窗口内。
- **太阳方向 guiding（保留）**：在 `PtBsdf.guide` 上加入朝向太阳的 Poisson tangent guide，
  仅对**非玻璃场景、次级漫反射顶点**启用（`!primary && gCameraMisc.w < 0.5 && gSunDir.w > 0
  && sunWidth > 1e-9 && bsdf.glossy < 1.0`）；复用现有 `SampleBsdf`/`EvaluateBsdf` 的
  Poisson warp。全量门禁通过：D3D12 **38+1**、D3D11 **37+2**、Vulkan **38+1**。
- **限制**：该 guide 是太阳方向的漫反射 BSDF 引导，不是 CPU 参考的完整
  `GuidedSolarRadiance` 目录引导；它没有改善 `diffuse_sun` 的 MAD（4.46→4.58）或
  `glass_full_open`（7.36→7.55），但均值/门禁保持通过。对 primary/玻璃场景启用会破坏
  `glass_full_open`、caustic 或 dispersion，已回退到次级非玻璃范围。
- 完整目录引导仍依赖已搁置的 caustic/glint 工作，本轮不继续。
- **最终门禁证据（guiding 后）**：
  - D3D12：`out/evidence/rt-parity/20261222-scheme3-d3d12-guiding2.json`（38 通过 + 1 known gap）
  - D3D11：`out/evidence/rt-parity/20261222-scheme3-d3d11-guiding2.json`（37 通过 + 2 known gap）
  - Vulkan：`out/evidence/rt-parity/20261222-scheme3-vulkan-guiding2.json`（38 通过 + 1 known gap）

## 13. 图形工程师交接：D3D11 RayTracedPhotonPass（2026-12-22）

**交接对象**：DS Bot「图形工程师」（不是 DSH subagent）。

**目标**：通过绑定层按名字/reflection 对齐 + 构建期预编译 photon shader，让 D3D11 真正执行
`RayTracedPhotonPass`，并验证不引入回归。

**当前阻塞**

- `ray_pt_passes.hlsl` 的 photon 输出：`BIND(13) RWStructuredBuffer<uint> gPhotonOut : register(u7)`。
- RHI 的 photon pass 统一按 `photonSlot=13` 绑定；D3D11 只有 u0–u7，slot 13 无法匹配 u7。
- slot 7 与只读 `gTriMaterial : register(t7)` 在 `ResolveD3DComputeBindings` 的 StorageBuffer
  候选中歧义。
- `ray_pt_pass.cpp` 有显式 `if (d3d) photonProgram_ = {};`。
- D3D11 目前只预编译了 path-trace DXBC（`ray_pt_compute_dxbc.hpp`），没有 `RayPhotonCS` 的
  photon DXBC；运行时 D3DCompile 已被证明会卡住。

**计划**

1. 绑定层按名字/reflection 对齐：让 D3D11/D3D12 解析 `gPhotonOut -> u7`、`gTriMaterial -> t7`，
   Vulkan 保持 binding 13；或提供等价的 D3D 专用 photon binding slot。
2. 解除 D3D 的 photon 禁用（至少 D3D11；D3D12 可按 ray-query/compute-BVH 能力启用）。
3. 构建期预编译 `RayPhotonCS`：
   - D3D11：FXC `cs_5_0` DXBC，`MDS_PHOTON_PASS=1`；
   - D3D12：必要时增加 compute-BVH DXIL photon 变体。
4. 验证 D3D11 photon pass 实际执行；跑 D3D11 全量门禁并记录 caustic 结果；D3D12/Vulkan
   全量回归必须保持 38 通过 + 1 known gap（glint_glass）。

**完成判据**：D3D11 photon program 非空且 photon pass 实际执行；D3D11 全量无新增非 known gap
失败；D3D12/Vulkan 全量不回归；证据 JSON、文档和 out 布局检查更新。

### 13.1 完成记录（2026-12-22）

- **反射名绑定**：`rhi::ShaderBinding` / `graphics::ShaderBinding` 增加可选的 `name` 字段（位于
  结构尾部，保持既有聚合初始化兼容）。D3D11 反射路径在 `name` 非空时按声明名解析真实
  `t/u/b/s` 寄存器；`gPhotonOut -> u7`、`gTriMaterial -> t7`，便携 slot 仍为 13/7，Vulkan 不变。
  DXIL 没有 D3DReflect，遇到 name 显式返回 `compute_binding_name_not_supported`，不静默按
  slot 错绑；D3D11/D3D12 的 program 缓存键同步包含 `name`。
- **D3D11 photon 启用**：`RayPassDxil.cmake` 用 FXC 在构建期生成
  `ray_photon_compute_dxbc.hpp`（`cs_5_0`、`RayPhotonCS`、`MDS_PHOTON_PASS=1`）；D3D11 的
  `RayPTSceneResources::Build` 从该 DXBC 创建 `photonProgram_`，不再走运行时 `D3DCompile`，
  `PhotonProgram()` 非空。D3D12 的 photon 仍显式关闭（尚无 DXIL 反射名对齐）；Vulkan 路径不变。
- **验证当前 D3D11 实机路径**：新增 `rt_d3d11_photon_test`（CTest `rt_d3d11_photon`），用
  发射体 + 漫反射地板夹具直接提交真实 `RayTracedPhotonPass`：clear-only 将 photon buffer
  清零，随后 photon dispatch 写入了 **193 个非零像素**（32×32，1 photon/pixel）。
  `MDS_RAY_PT_DEBUG=1` 日志同时显示 `photon program enabled`、两次
  `photon dispatch program=1 groups=4x4`。证据：
  `out/evidence/rt-parity/20261222-scheme3-d3d11-photon-debug.log` 与
  `out/evidence/rt-parity/20261222-d3d11-photon-ctest.log`。
- **绑定契约回归**：`rhi_compute_contract` 新增按名解析负例/正例；D3D11 硬件与 D3D11-WARP
  都输出 `reflection-name binding ok`，整套仍通过；D3D12 不变。
- **三端全量门禁**（最终源码重建后，`--gate --samples 32`，均 exit 0）：
  - D3D11：**37 通过 + 2 known gaps**（`caustic` 0.830534、`glint_glass` 0.402654），与改动前
    `20261222-scheme3-d3d11-guiding2.json` 逐 probe ratio 一致，无新增失败。证据：
    `out/evidence/rt-parity/20261222-scheme3-d3d11-photon.json` / `.log`。`caustic` 是纯太阳光
    场景，不产生发光三角光子，当前 photon 内核本来就不支持太阳，因此它保持 known gap；
    D3D11 glint 仍未启用，`glint_glass` 保持 known gap。
  - D3D12：**38 通过 + 1 known gap（`glint_glass` 0.421309）**，`caustic` 1.041027 PASS。
    证据：`out/evidence/rt-parity/20261222-scheme3-d3d12-photon-regression.json` / `.log`。
  - Vulkan：**38 通过 + 1 known gap（`glint_glass` 0.421309）**，`caustic` 1.041027 PASS。
    证据：`out/evidence/rt-parity/20261222-scheme3-vulkan-photon-regression.json` / `.log`。
- **边界**：未改 D3D12 photon 开关、D3D12/Vulkan 着色器/像素语义、Android manifest 或 QML；
  D3D11 仍无 glint 变体。D3D12 photon 和太阳光子不在本次范围。
- **检查**：`gen_rhi_docs.py --check --strict --require-annotations`、`gen_docs_index.py --check`、
  `check_build_paths.py --root .` 与 `check_out_layout.py --strict` 通过；
  `out/scratch/d3d11-photon` 已清理。
