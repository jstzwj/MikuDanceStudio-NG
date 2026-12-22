<!-- 注意：本文件是 UTF-8 中文文档。禁止用 PowerShell 的 Get-Content/Set-Content/WriteAllText
     做批量替换（本机 PS 默认按 ANSI 往返，已损坏过同类文档）。只用编辑/写文件工具修改。 -->

# Scheme3 追平 Scheme2 / Scheme2 清退：盘点与定稿计划 v0.2

> **2026-12-22 清理完成（用户批准）**：在 `720aef62` 完成 Scheme 3 主要能力追平（完整介质栈、玻璃双端点、HERO/色散、面光源 MIS、太阳 guiding、D3D11/D3D12 预编译 compute-BVH）并将 caustic/glint 搁置为非阻塞已知缺口后，经用户确认在**不改动 RHI 层**的前提下直接执行 Scheme 2 清退：
> - 抽离 `DispatchHiZ` 至 `code/src/render/rt/ray_hiz.cpp`；
> - 删除 `rt_gpu.cpp`、`reference_pt.hlsl`、`reference_temporal.hlsli`、`ReferenceDxbc.cmake`、`ReferenceDxil.cmake`、`rt_gpu_reference_test.cpp` 与 SPIR-V `reference_compute_cs`/`reference_query_cs`；
> - 移除 `rt_scene.hpp`、`rt_scene_frame.cpp`、`rt_render.cpp`、`main.cpp`、`viewport.cpp` 中的方案 2 入口、回退与开关（`--rt-scheme2`、`MDS_RT_SCHEME3*`、`MDS_RT_LEGACY_WORKER`、`requestSharedFrame`）；
> - `rt_preview_ab` 改为 CPU 参考 vs Scheme 3 预览对照，`rt_scheme_ab_test` 补回 HDR 线性 film 读回契约；
> - 保留 CPU 参考 `rt_scene.cpp`、`reference_transport.hlsli`、`ray_rt_passes`、SHaRC 与 Photon Pass；
> - 随后将原 Scheme 3 正式命名为 **RayPT**（`rt_raypt.cpp`、`raypt_cornell.cpp`、`rt_raypt_test.cpp`、`RenderRtSceneRayPT` / `AdvanceRayPTPreview*` / `RayPTPreview` / `ResidentRayPTPreview`、`MDS_RAYPT_*`），并进一步完成第二轮瘦身：移除 `ray_rt_passes`（含 `ray_scene_bridge.cpp` 中的软光追桥与 `graphics_lavapipe_rt_test`）、焦散 Photon Pass（含 `RayPhotonCS` / `rt_d3d11_photon_test`）以及可选 SHaRC 缓存（含 `MDS_SHARC_SDK_ROOT` 与 6 个 SHaRC SPIR-V 变体），全程不改动 RHI 层。
> 以下保留原 v0.2 计划正文作为历史记录。

> 2026-12-21 · W557/W555 · 牵头：技术总监 · 配合：图形图像、测试开发、构建发布、客户端（Android 设备）
> 状态：**inventory done；计划 v0.2 定稿；等待 0.0.11 放行后的资源窗口。当前不改生产代码、不删 Scheme2、不启动追平编码、不引依赖、不操作设备。**
> 执行基线：Chief 口径 **按 Scheme2 实际 GPU 能力完全追平，不静默降级、不走丢功能的 3 周捷径**；G1–G5 通过后才清理。
> 资源窗口：0.0.11（12-24 20:00）放行后，由项管分配图形图像 1 人主责；不占 0.0.10/0.0.11、不抢 0.0.12 新建工程 P0。
> 证据分级：[仓库事实] 代码/测试/文档；[推断/估算] 工程判断、非承诺；[未验证] 未实测。

---

## A. Inventory（done）与 HERO/光谱归属核实

### A.1 结论

1. **inventory 已完成**：Scheme2/Scheme3 的代码边界、入口、开关、回退、工具、测试、文档漂移均已盘点；不把旧文档“方案2已删除/方案3缺纹理”当现状。
2. **HERO/光谱已核实为 Scheme2 实际 GPU 能力，不是仅 CPU oracle**（依据见 A.2）。因此按 Chief 口径纳入追平，执行 **6–8 周完整路径**；不走丢功能的 3 周捷径。
3. **当前未追平/未批准的关键缺口**：
   - 玻璃端点：`glass_full` 约 **1.054–1.056**；
   - 焦散/glint：最新 `after-sun-fix` 证据为 **0.608**，历史 baseline 为 **1.097**（方向反转，**必须先重定基线**）；
   - **HERO/光谱与 `abbeNumber` 色散**：Scheme3 仅 RGB，当前静默忽略色散；
   - GPU 采样噪声自报 **1.1–3.8×**；独立 seed 下 `glossy_area` 约 **0.796/0.805**（32spp seed13/41），T-007 未关单；
   - 预览/导出/CLI/Android/D3D11/Metal/性能矩阵无完整 Scheme3-vs-Scheme2 证据。
4. **当前默认与回退**：`rt_scene_frame.cpp` 默认 Scheme3，失败/被禁用时仍回退 Scheme2；`rt_render.cpp` 用 `MDS_RT_SCHEME3=0`；Qt `--rt-scheme2` 实际设置 `MDS_RT_SCHEME3_PREVIEW=0`；`MDS_RT_LEGACY_WORKER` 仅被工具写入、未发现生产读取。**门禁前保留这些回退，不由本次清理。**
5. **共享实现必须保留**：`reference_transport.hlsli`、CPU 参考 `rt_scene.cpp`；`DispatchHiZ` 被 `frontend_qt/viewport.cpp` 与 `ray_default_scene_test.cpp` 共用，删除 `rt_gpu.cpp` 前先抽出。

### A.2 HERO/光谱核实结论与依据

**结论：HERO/保真光谱与 `abbeNumber` 色散是 Scheme2 GPU worker 的实际编译/执行能力，不只是 CPU oracle。**

- 根 `CMakeLists.txt:230`：`MDS_RT_SPECTRAL_MODE` 默认 **HERO**；`:250-259` 生成 `reference_shader` 时写入 `#define MDS_RT_SPECTRAL_MODE MDS_RT_@MDS_RT_SPECTRAL_MODE@`。
- `code/cmake/RaySpirvShaders.cmake:128-130` 用该 `reference_shader` 编译 Scheme2 的 `reference_compute_cs`/`reference_query_cs`；`rt_gpu.cpp` 使用 `reference_hlsl.hpp`/运行时 HLSL 路径。
- `reference_spectrum.hlsli:9-10` 在未外部定义时也默认 HERO；`reference_transport.hlsli`/`GlassIor` 在非 RGB 模式下按 `abbeNumber` 计算色散。
- `rt_gpu_reference_test.cpp` 有 `MDS_EXPECT_HERO` + `abbeNumber` 断言；`MDS_RT_SPECTRAL_MODE=RGB` 是可选编译模式（`portable-editor/CMakeLists.txt:76,83`）。
- 因此 **HERO + 色散纳入追平**；`RGB` 作为可选模式兼容/对照。`SINGLE`/`FULL` 是可选构建模式，需在范围评审中逐项明确是否属于公开承诺；未明确前不得删除 Scheme2 或淡化其能力。CPU HERO/RGB oracle 与 `reference_transport.hlsli` 保留。

### A.3 代码边界与开关速览

| 路径/组件 | 代码 | 当前定位 |
|---|---|---|
| Scheme2 GPU worker | `rt_gpu.cpp`：`RenderRtSceneGpu`/`AdvanceGpuPreview`/`CanAdvanceGpuPreviewCamera`；`reference_pt.hlsl` 及 Scheme2 生成着色器；`caustic_catalogue.inl`/`reference_bvh.inl` | 迁移/对照；维持到 G5 |
| Scheme3 | `rt_scheme3.cpp`：`RenderRtSceneScheme3`/`AdvanceScheme3Preview*`/`Scheme3Preview`；`ray_pt_pass.cpp` 等；`rt_scene_frame.cpp` 默认 | 唯一目标 GPU RT 主路径 |
| 回退 | `rt_scene_frame.cpp:670-758` 默认 Scheme3，失败/禁用回退 Scheme2；`rt_render.cpp` `MDS_RT_SCHEME3=0`；`main.cpp --rt-scheme2`→`MDS_RT_SCHEME3_PREVIEW=0` | 门禁前保留；清理时显式化 |
| 死开关/双轨 | `MDS_RT_LEGACY_WORKER` 仅 `rt_preview_ab` 写入、生产未读；`MDS_RT_SCHEME3` 与 `MDS_RT_SCHEME3_PREVIEW` 语义不统一 | 清理项；先标注，不改行为 |
| 测试/工具 | `rt_parity_ab`（CPU vs Scheme3）；`rt_scheme_ab_test`（Scheme2+Scheme3 对照）；`rt_preview_ab`；`rt_gpu_reference_test`/`rt_hdr_parity`；`scheme3_cornell`；Qt `qt_reference_render_test` | 保留/迁移；Scheme2-only 测试门禁后迁移至 CPU oracle |
| 文档漂移 | `RHI_COMPUTE_BACKFILL_PLAN.md` “仍保留/已删除/S6 完成”矛盾；`rt_scheme3.cpp` 顶部过期注释 | 清理阶段修正，当前只记录 |

---

## B. G1–G5 门禁与通过判据

### G1 功能等价（硬门禁）
- Scheme2 实际 GPU 能力（默认 HERO、`abbeNumber` 色散、焦散/glint、玻璃端点、纹理/环境/聚光/透明/面光/正交等）全部由 Scheme3 支持，或由 Chief/产品逐项批准并登记差异（内容、影响、替代 UX）。
- 不允许静默忽略可见特性；不允许新增 Scheme2-only 功能；`CanRenderWithScheme3`/运行时失败必须明确原因。
- Scheme3 现有 resident 预览/SVGF/SHaRC/去噪能力不得回退。

### G2 画质/数值（硬门禁）
- 先重定基线：固定 caustic 口径（当前 0.608 vs 历史 1.097），复测 `glass_full` 约 1.054–1.056。
- `rt_parity_ab --gate --samples 32` 全量通过，**无 `knownGap`**；去掉 knownGap 后重新强制。
- `glossy_area` 独立 seed（至少 7/13/41）通过；或经 CTO 批准的稳健统计门禁。**T-007 不关单前不宣称数值追平；不放宽到 1.12、不只跑 seed7。**
- 噪声：先测 64/128/256 spp 曲线，再定阈值/是否移植；不得静默接受 1.1–3.8× 差距。
- 新增 dispersion/Abbe 探针、玻璃/焦散专项、导出/预览 A/B；CPU oracle 为真值，Scheme2 作功能/回归对照；差异不得大于已批准容差。

### G3 性能（硬门禁）
- 记录 D3D12/D3D11、Vulkan 硬件/软件、Android 真机的预览帧时间、导出吞吐、内存/包体；同场景/分辨率/spp 对 Scheme2 基线。
- 阈值由基线测量后 CTO/项管确认；不以门禁运行时间替代用户路径性能；未测不承诺。

### G4 平台/流程/错误（硬门禁）
- 预览、导出、CLI（`mds_rt_render`/`rt_preview_ab`/`rt_parity_ab`）均走 Scheme3；Windows/Android 至少各一条真实入口端到端证据。
- D3D11/D3D12/Vulkan/Metal 按实际构建目标逐项标已测/明确不支持；无隐性回退、无 Scheme2 回退；错误/能力门控语义明确。
- 相关 CTest、格式、`check_build_paths.py --root .`、`check_out_layout.py --strict` 全绿。

### G5 清退验收
- G1–G4 + CTO 技术复核 + 测试开发/验收独立复核 + Chief/项管签收后，才允许清理。
- 清退顺序：先移除 CLI/env 切换（`--rt-scheme2`、`MDS_RT_SCHEME3`、`MDS_RT_SCHEME3_PREVIEW=0` 回退、`MDS_RT_LEGACY_WORKER`）→ 去 `rt_scene_frame` 回退 → 抽 `DispatchHiZ` 后删 `rt_gpu.cpp`/`reference_pt.hlsl` 及 Scheme2 专用着色器 → 迁移/删 Scheme2 专用测试/工具 → 更新 CMake/CI/文档 → 全量测试 + `git grep` 无 Scheme2 生产引用。
- 保留 CPU `rt_scene.cpp`/`reference_transport.hlsli`；不误删共享实现；分阶段可回滚；不夹带 0.0.x 功能改动。

---

## C. 任务分解（负责人/工时/前置/交付物/验收）

> 工时粗估 ±50%，非承诺；负责人建议，最终由项管排期/资源确认。当前 **不改生产代码**。

### C.0 门禁前弃用标记（0.0.10 源码冻结期间：只做文档/工单标记）
| 项 | 负责人 | 工时 | 前置 | 交付物 | 验收 |
|---|---|---|---|---|---|
| 文档/工单标记 | CTO 主责，图形/项管知悉 | 0.5 人日 | 本计划 v0.2 | 本计划 §C.2 清单、任务板记录、禁止新增 Scheme2-only 说明 | 不改源码/不删代码/不影响 0.0.10 冻结；项管可查 |
| **源码注释/标记** | 图形图像（或 CTO 经批准） | 0.5 人日 | **0.0.10 对外发布（12-22 20:00）后**；随 0.0.11 重建验证；不得在 0.0.10 源码冻结期改源码 | 源码注释/工单标记（仅注释/无行为变化） | 0.0.11 重建通过、测试无行为差异、diff 仅注释；0.0.10 门禁不受影响 |

**弃用标记清单（行号/文件以当前源码为准）**：
- `rt_gpu.cpp` 文件头：Scheme2 legacy worker，deprecated，仅至 G5，禁止新增能力；
- `rt_scene.hpp`：`RenderRtSceneGpu`/`AdvanceGpuPreview`/`CanAdvanceGpuPreviewCamera` API 注释 deprecated；
- `rt_scene_frame.cpp` 回退分支：标“临时 Scheme2 回退；G5 前保留，不得扩大”；
- `reference_pt.hlsl`、Scheme2 专用 DXBC/DXIL/SPIR-V 生成路径：标 deprecated，不删除；
- `main.cpp --rt-scheme2`、`rt_render.cpp` `MDS_RT_SCHEME3`、`rt_preview_ab` 的 `MDS_RT_LEGACY_WORKER`：标 deprecated/仅对照；说明 `MDS_RT_LEGACY_WORKER` 无生产读取；
- Scheme2 专用测试/对照（`rt_gpu_reference_test`、`rt_scheme_ab_test`/`rt_preview_ab` 的 Scheme2 侧）：标迁移中，门禁后迁移到 CPU oracle；
- 文档：`RHI_COMPUTE_BACKFILL_PLAN.md` 等增加更正说明，消除“已删除/仍保留”矛盾；
- **不标 deprecated**：`DispatchHiZ`、`reference_transport.hlsli`、`rt_scene.cpp`（共享 CPU/降级依赖）；`DispatchHiZ` 在清理前抽出。

### C.1 下一窗口：1–3 天级实验（12-25–12-31，第 1 周）
| 实验 | 负责人 | 工时 | 前置 | 交付物 | 验收/决策 |
|---|---|---|---|---|---|
| `glossy_area` 独立 seed 方差/T-007 | 图形 | 1–3 天 | 基线固定 | 独立 seed（7/13/41 等）复测报告；方差根因/稳健门禁方案 | T-007 不关单；不放宽到 1.12；不只看 seed7；是否需修采样/门禁评审 |
| 玻璃端点 T1 | 图形 | 1–2 天 | 基线 | env-gated 实验 + 参考/Scheme3 归属结论 | `glass_full` 进入窗口并去 knownGap，或明确剩余根因与后继 |
| 焦散基线/光子密度 T2 前置 | 图形 | 1–2 天 | 先重定 caustic 基线 0.608/旧 1.097 口径 | 新基线 JSON/日志 + 光子密度曲线 | 判断光子参数化能否收敛；不收敛转 2–3 周目录/pilot/light walk |
| 噪声曲线 T3 前置 | 图形 + 测试 | 1 天 | — | 64/128/256 spp 曲线（glossy/玻璃等） | 明确噪声差距是否常量因子/是否需移植采样 |
| 色散探针量化 T4 前置 | 图形 | 2–3 天 | — | dispersion 探针（可观测棱镜/高色散球+高对比背景） | 确认可见色散差异幅度，支撑 HERO 追平/范围确认 |

**范围决策检查点：2026-12-31**。图形图像汇总实验报告；CTO/项管复核是否仍守 6–8 周完整路径；若大项需更久，报 Chief 决策，不默认忽略缺口。

### C.2 后续大项、平台与门禁
| 工作包 | 负责人 | 工时 | 前置 | 交付物 | 验收 |
|---|---|---|---|---|---|
| HERO/光谱/`abbeNumber` 色散追平 | 图形 + CTO | 2–3 周 | 第 1 周实验/范围确认 | Scheme3 光谱/色散实现、RGB 兼容/登记、dispersion probe | G2 色散/HERO/现有探针通过；无静默忽略；CPU oracle 不回归 |
| 焦散目录/pilot/light walk（若不收敛） | 图形 | 2–3 周 | 光子实验结论 + Chief/项管确认 | 焦散实现与专项探针 | `caustic` 关闭 knownGap；条纹/焦点区达标；不默认省略 |
| 平台/性能/导出/CLI 矩阵 | 图形 + 客户端/Android + 测试 | 3–5 天 | 追平项完成 | 后端/平台/导出/CLI 证据 + perf 基线 | G3/G4 全绿；无隐性回退；Android/Windows 端到端 |
| G1–G4 复核 | CTO + 测试 + 验收 | 1–2 天 | 上述完成 | G1–G4 复核报告 | 全量门禁/独立 seed/性能/平台证据；CTO 复核 |
| G5 清理 | 图形 + 构建 + 测试 | 约 1 周 | G1–G4 + 签收 | 清理提交、测试/文档迁移、`git grep` 证据 | `git grep` 无生产 Scheme2 引用；全量测试、格式/路径/out、验收签收；可回滚 |

### C.3 资源（申请项管确认）
- 图形图像 **1 人主责**：12-25 起约 **5 人日/周**（最低 4 人日/周；低于则日期顺延）；第 1 周按 1–3 天实验，不做大项盲目开工。
- 测试开发 1–2 人日/门禁节点（含独立 seed、限制/噪声/平台）；验收 1–2 人日；构建发布 0.5 人日/候选；客户端 Android 1 人日/平台矩阵；CTO 0.5 人日/周。
- 不自行外协、下载、改预算；新 GPU 功能/工具需求先报 Chief。

---

## D. 具体日期与窗口（2026-12-21 起）

| 节点 | 日期 | 说明 |
|---|---|---|
| 0.0.10 对外 | 12-22 20:00 | 源码冻结期只做文档/工单标记；不改源码、不删代码 |
| 0.0.10 后源码标记 | 12-22 20:00 后 | 仅注释/无行为变化，随 0.0.11 重建验证；不占 0.0.11 |
| 0.0.11 放行 | 12-24 20:00 | 三核心；不抽取图形图像提前做 Scheme3 |
| **Scheme3 资源窗口启动** | **12-25** | 图形图像 1 人；0.0.12 新建工程（12-25 20:00）**不抢图形图像**；如确需支持先报项管 |
| 第 1 周实验完成/范围决策 | **12-31** | 完成 `glossy_area`、玻璃、焦散基线/光子密度、噪声、色散实验；决定是否仍守 6–8 周并报 Chief/项管 |
| **完整追平案（当前执行基线）G1–G4** | **2027-02-05 至 02-19** | 6–8 周（HERO/色散 + 焦散目录 + 其余缺口/平台/性能/导出） |
| 完整案 G5 清理 | **2027-02-12 至 02-26** | G1–G4 + 签收后约 1 周；完成前不删 Scheme2 |
| **快速追平案（仅对照，当前不采用）** | 门禁约 2027-01-15；清理约 01-22 | 仅在 Chief 后续**明确批准**具体近似/范围削减后启用；不静默采用、不丢功能 |

- 资源窗口每后移 1 周，上述日期相应后移；若 0.0.11 延期，12-25 窗口顺延并报 Chief/项管。
- 0.0.12（12-25 20:00）新建工程 P0 不占用图形图像；测试/构建资源冲突由项管排期。
- 第 1 周实验若证明 HERO/色散或焦散目录超出 6–8 周，立即报 Chief 重新排期，不默认丢功能/不删 Scheme2。

---

## E. 测试开发 / 验收 / 构建配合

- **测试开发**：① 第 1 周独立执行 `glossy_area` 独立 seed（7/13/41）、噪声 64/128/256、玻璃/焦散/色散探针；② 门禁节点 1–2 人日独立回归（全量 CTest、导出/预览/CLI、平台矩阵）；③ 验收 Scheme2-only 测试迁移到 CPU oracle 不降覆盖；④ 不修改生产代码。
- **验收 Agent**：独立复核 G1–G4（含已知缺口已关闭、独立 seed、性能/平台/导出）；清理前后独立验收；不以“代码存在/仅固定 seed 通过”代替；写入验收报告。
- **构建发布**：① 0.0.10/0.0.11 期间不引入 Scheme3 追平改动；② 0.0.10 后源码注释标记随 0.0.11 重建验证（diff 仅注释）；③ Scheme3 里程碑候选构建、SHA/清单/漂移记录；④ 清退后重建验证 + `check_build_paths`/`check_out_layout`/格式门禁；⑤ 不在 0.0.10 冻结期改源码。
- **客户端**：提供 Android 真机/后端起止与能力矩阵证据；0.0.12 不受影响；不操作非授权设备。
- **产品/Chief**：仅对 G1 中“可接受差异”或清理范围变更签字；当前不批准静默近似。

---

## F. 风险与回滚

| 风险 | 影响 | 缓解/回滚 |
|---|---|---|
| HERO/色散、焦散目录均为 2–3 周大项 | 6–8 周可能超出；清理延后 | 第 1 周先实验；12-31 检查点复核；超期报 Chief 重排；不删 Scheme2 |
| `glossy_area` 独立 seed 方差/T-007 | 数值门禁不可信 | 先修面光源高光方差或稳健门禁评审；不放宽到 1.12；T-007 不关单不宣称追平 |
| caustic 口径冲突（0.608 vs 1.097） | 错误验收/误判 | 先重定基线并固化；不复用旧数字；新基线入证据 |
| 资源被 0.0.10/0.0.11/0.0.12 抽走 | 日期滑期 | 不占 P0/P1；12-25 窗口；0.0.12 不抢图形；冲突由项管报 Chief 顺延 |
| 平台/后端（Android/Metal/D3D11）缺证据 | 清退后不可用/隐性回退 | G4 平台矩阵；无证据不删回退；明确不支持与 UX |
| 清理误删共享实现 | CPU oracle/函数不可用 | 保留 `reference_transport.hlsli`/`rt_scene.cpp`；先抽 `DispatchHiZ`；分阶段提交/可回滚 |
| 文档/开关漂移 | 误判能力/死开关 | 本轮弃用清单；清理时 `git grep` + 文档同提交 |
| 0.0.10 冻结期间误改源码 | 影响 P0 | 冻结期仅文档/工单；源码标记等 12-22 20:00 后并随 0.0.11 重建验证 |
| 回滚预案 | 追平引入回归 | 门禁前保留 Scheme2 回退；每阶段独立提交；保留实验基线/旧基线 JSON；G5 前不做删除；清理后按提交回滚（不恢复 Scheme2 公开入口前先评审） |

---

## G. Hybrid（Ray-MMD 混合光追）继续 blocked

- 用户方向已记录：[RAY_MMD_HYBRID_RT_ROADMAP.md](RAY_MMD_HYBRID_RT_ROADMAP.md)（W553）。
- `tree-c74d7122c855d3e8` 在我侧 Unknown；已建可用的 hybrid 工作树 **`tree-5475f493f55a71eb`**（program / hybrid-plan / rt-shadows / rtao / surfel-gi / ssr-rt-fallback / hybrid-acceptance，**全部 blocked**）。
- 前置 = **本线 `tree-55e28b162e383103` 的 Scheme3 追平门禁 G1–G4 + Scheme2 清理 G5 完全落实**；前置完成前不出 hybrid-plan、不改 Ray-MMD/RT 代码、不占资源。

---

## 任务树与同步

- 工作树：**`tree-55e28b162e383103`**（inventory done；catchup/cleanup/acceptance pending）。
- `tree-2eb0b0c5899be833`：项管侧 inventory 已 done；后续以本工作树为准，请项管同步任务板。
- Hybrid 工作树：`tree-5475f493f55a71eb`，全部 blocked（§G）。
- 当前无生产代码改动、无删除、无依赖引入；完成回执同步 Chief/项管/图形/测试/验收/构建/产品。

---

## 证据索引

- 边界/开关：`code/src/render/rt/rt_gpu.cpp`、`rt_scheme3.cpp`、`rt_scene_frame.cpp`；`code/tools/programs/rt_render.cpp`、`rt_preview_ab.cpp`、`rt_parity_ab.cpp`、`scheme3_cornell.cpp`；`code/src/frontend_qt/main.cpp`。
- HERO 证据：`CMakeLists.txt:230,250-259`、`code/cmake/RaySpirvShaders.cmake:128-130`、`reference_spectrum.hlsli`、`reference_transport.hlsli`、`rt_gpu_reference_test.cpp`、`portable-editor/CMakeLists.txt:76,83`。
- 测试/构建：`rt_gpu_reference_test.cpp`、`rt_scheme_ab_test.cpp`、`code/cmake/SceneRender.cmake`、`code/cmake/portable-editor/CMakeLists.txt`、`export_job.cpp`、`viewport.cpp`；`DispatchHiZ` 调用方 `viewport.cpp`、`ray_default_scene_test.cpp`。
- 基线证据：`out/evidence/rt-parity/baseline.json`（旧：glass_full 1.056205、caustic 1.096627）、`out/evidence/rt-parity/after-sun-fix.json`（新：glass_full 1.054257、caustic 0.608427）。
- 文档：`SCHEME3_CPU_PARITY_REPORT.md`、`SCHEME3_CPU_PARITY_NEXT_STEPS.md`、`SCHEME3_CPU_PARITY_PLAN.md`、`RAY_TRACING_PATH_TRACER.md`、`docs/architecture/RHI_COMPUTE_BACKFILL_PLAN.md`、`docs/ray/svgf.md`。
