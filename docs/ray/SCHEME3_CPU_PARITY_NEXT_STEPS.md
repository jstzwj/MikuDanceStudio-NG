<!-- 注意：本文件是 UTF-8 中文文档。禁止用 PowerShell 的 Get-Content/Set-Content/WriteAllText
     做批量替换（本机 PS 默认按 ANSI 往返，已损坏过同类文档）。只用编辑/写文件工具修改。 -->

# 方案 3 对齐：接下来要做什么

> 日期：2026-12-18　前置阅读：[对齐计划](SCHEME3_CPU_PARITY_PLAN.md)、[验收报告](SCHEME3_CPU_PARITY_REPORT.md)
> 当前状态：门禁 **30 项通过 + 2 个已知缺口**（`glass_full` 5.6%、`caustic` 9.7%），
> P0/P1/P2/P3 已完成，P4/P5/P6 未完成。本文是接手清单，按优先级排序。

## 0. 先做（半天，阻塞其他所有事）

### 0.1 提交当前工作树

工作树有 46 项改动全部未提交（其中与本次对齐相关的新文件：`code/src/render/rt/rt_scheme3.cpp`、
`code/tools/programs/rt_parity_ab.cpp`、`code/tools/programs/rt_preview_ab.cpp`、`code/tools/programs/scheme3_cornell.cpp`、
`code/tests/unit/rt/rt_scheme_ab_test.cpp`、`code/src/render/scene_passes/ray/ray_scene_bvh.hpp`、两份 `docs/SCHEME3_*`）。

```console
# 1) 格式检查（本机缺 clang-format 21.1.8，需先安装，见 docs/FORMATTING.md）
python code/scripts/format_sources.py --check --staged

# 2) 建议按主题拆分提交，便于回退
git add code/src/render/rt/rt_scheme3.cpp code/src/render/scene_passes/ray/ code/tools/programs/rt_parity_ab.cpp ...
git commit -m "render(rt): 方案 3 与 CPU 参考传输对齐（P0-P3）"
```

规则（`AGENTS.md`）：**不得**在 commit message 里加 `Co-Authored-By: Claude` 或任何 AI 署名。

### 0.2 固化基线

```console
out/build/rt_parity_ab --gate --samples 32 \
    --json out/evidence/rt-parity/baseline.json --images out/evidence/rt-parity/images
```

把 `baseline.json` 与 `baseline.log` 一并提交（或存到 CI artifact），后续每项工作都与它对比。

---

## T1　玻璃端点缺口（5.6%）　优先级最高，范围最小

**现状**：`glass_full` 比值 1.056；透过率 CPU 0.893 / GPU 0.848 / 解析 ≈0.92；双板 `glass_full2`
只有 1.018，证明**不是**每界面因子。定位到 CPU `SpecularStep` 的 `liveMass` 语义——它对两个 Fresnel
分支都做端点评估，再把“命中分支质量之和”乘回继续传播的路径；两条分支都命中时该值等于 1，透射
路径就丢掉了 `(1-f)`。

**要做的**：

1. 在 `code/src/render/shaders/reference_transport.hlsli` 的 `SpecularStep` 加一个 env-gated 变体：
   续传权重从 `liveMass` 换成固定的 `(1-f)`（等价于“每条路径只跟一个分支”）。开关建议
   `MDS_RT_GLASS_ENDPOINT=1`，在 C++ 侧读取后走已有的 `RtRenderOptions` 或编译期宏。
2. 用开关对比：
   ```console
   out/build/rt_parity_ab --probe glass_full --samples 32
   MDS_RT_GLASS_ENDPOINT=1 out/build/rt_parity_ab --probe glass_full --samples 32
   ```
   判据：比值从 1.056 落到 ~1.00（±0.01）即证实假设。
3. 依结果二选一：
   - **证实** → 修参考实现，并单独验证 `rt_hdr_parity`、`rt_scheme_ab`、`rt_preview_ab_scene`
     不回归；参考侧改动会影响所有 CPU 输出，必须独立提交并记录前后数值。
   - **未证实** → 说明是方案 3 缺端点项，改在 `ray_pt_passes.hlsl` 的玻璃分支补 `liveMass` 权重。
4. 关闭缺口：去掉 `code/tools/programs/rt_parity_ab.cpp` 里 `glass_full` 的 `knownGap`，让 `--gate` 强制它。

**验收**：`glass_full` 进入 0.95–1.05 且门禁不再报 GAP；`glass_full2`、`glass_colored`、
`glass_nested`、`glass_rough` 保持现状（1.018/1.030/1.036/1.034）。

**风险**：动参考传输会改变 CPU 基准本身，所有既有基线要重跑。

**工作量**：验证 0.5 天；若修参考再 0.5–1 天。

---

## T2　焦散缺口（整帧 9.7%，焦点区 16%）　P5 正题

**现状**：`caustic` 比值 1.097；中间三分区 CPU 147.4 / GPU 126.5。方案 3 每相机样本只发 1 个光子
并做屏幕空间 splat；CPU 有焦散目录 + 太阳 pilot + light walk + 能量再分配。

**先做便宜的实验（1–2 天，可能就此收敛）**：

1. 光子密度参数化：`RayPTOptions::photonSamplesPerPixel`（默认 2）试 4/8/16，看焦点区是否收敛。
   ```console
   out/build/rt_parity_ab --probe caustic --samples 32 --noise 3
   ```
   注意光子数会线性增加耗时，门禁仍在 400 s 量级。
2. 若增大光子数后焦点区从 −16% 收窄到 −5% 以内，则只需把默认值调到合适档位 + 在预览档位保留
   低值（按 `samplesPerPixel` 自适应），不必移植目录。

**若仍不收敛，再考虑移植**（2–3 周）：

- 对照 `reference_transport.hlsli` 的焦散相关函数（`ProbeGlint`、`TraceSensor` 的太阳尾部再分配），
  把“目录 + pilot + light walk”作为新 pass 接进 `rt_scheme3.cpp` 的图；
- 验收用 `caustic` + 新增一个“焦散条纹”探针（细几何遮挡，检查条纹位置而非仅能量）。

**验收**：`caustic` 进入 0.95–1.05，中间三分区 ±10%；去掉 `knownGap`。

---

## T3　采样噪声（GPU 是 CPU 的 1.1–3.8 倍）　先做前置实验，不要直接移植

**现状**：四次分层尝试全部回退（见计划 §7.14）。关键结论：在 8–32 spp 上，低差异采样并不优于
白噪声（完整 Sobol 移植让 `glossy` 噪声恶化 24%，虽然均值无偏）。

**前置实验（1 天）**：把噪声验收档位提高到 64/128/256 spp，画“噪声–样本数”曲线：

```console
foreach ($s in 32,64,128,256) { out/build/rt_parity_ab --probe glossy --samples $s --noise 3 }
```

- 若 GPU/CPU 噪声比随 spp 明显下降（例如 3.8 → 1.5），说明差距主要是**常量因子**（光子/次级
  估计），P4 优先级下降，转去做 T2。
- 若比值基本不变，才说明采样序列本身是瓶颈，再考虑整套移植。

**若确定要移植**：计划 §7.14 已留有完整实现片段（`kPathDirections[432]` + `PathSample` + Owen
置乱抖动），但**必须**先解决“只在低样本数下更差”的问题——建议的落地条件是同时提高预览默认 spp
或只在累积采样（progressive）阶段启用。

**验收**：同一 spp 下 GPU/CPU 噪声比 ≤1.2（当前 1.1–3.8）。

---

## T4　光谱与色散（P5，工作量最大）

**现状**：CPU-HERO 与 CPU-RGB 的均值差 ≤0.7%（计划 §7.11），所以**均值不用管**；差的是结构——
色散条纹、彩色焦散。方案 3 完全是 RGB，没有 `abbeNumber`。

**先量化，再决定是否移植**（2–3 天）：

1. 加一个“色散可观测”探针：棱镜或高色散玻璃球 + 高对比背景条纹，让 CPU 的 HERO 产生可见色散。
   先确认 `rt::RtMaterial::abbeNumber` 在 CPU 侧如何影响 IOR（`reference_spectrum.hlsli`）。
2. 用 `rt_parity_ab --probe dispersion` 看两侧差异是否真的显著。若 CPU 也没有明显色散（例如
   材质未设置 `abbeNumber`），这个缺口可能不存在，P5 只剩焦散。
3. 若确有结构差异，再评估移植 HERO（48 波段 + SPIR-V/DXIL/compute-BVH 变体），这是 2–3 周量级，
   建议单独排期。

**验收**：色散条纹位置/宽度与 CPU 一致；所有现有探针均值不回归。

---

## T5　P6 收口清理（1 周）

1. 删除/迁出方案 2 残留：`code/src/render/rt/rt_gpu.cpp`、`code/src/render/shaders/reference_pt.hlsl`、
   `code/tests/unit/rt/rt_gpu_reference_test.cpp`。删前先把仍被使用的 `DispatchHiZ` 抽到独立文件。
2. 修正 `docs/architecture/RHI_COMPUTE_BACKFILL_PLAN.md` 里“S6 已完成 / 方案 2 已删除”的表述——工作树里它
   还在编译，文档必须与代码一致。
3. 更新三份 RT 文档的支持矩阵（`RAY_TRACING_PATH_TRACER.md`、`RENDER_GRAPH_RAYTRACING.md`、
   本对齐计划）。

**验收**：全量 ctest 通过；`git grep rt_gpu` 只剩历史记录；文档声明与代码一致。

---

## T6　工具与 CI 增强（可并行，按需）

| 项 | 价值 | 做法 |
| --- | --- | --- |
| 门禁提速 | 400 s → 目标 <100 s | `RenderRtSceneScheme3` 每个探针新建离屏设备（~10 s/探针）。抽一个可复用的 host/会话，探针间复用设备与已编译 shader |
| 基线 diff | 防回归 | 加 `--compare baseline.json`：输出“哪些探针比值变化 >1%”的表格，替代人工看数字 |
| 噪声入 JSON | 已做 | 已含 `noise_cpu/noise_gpu/peak_*/known_gap`，可直接归档 |
| 多 backend | 覆盖 D3D11/Vulkan | `--backend vulkan` 已在开关里，但门禁只跑 dx12；给 quick 子集加一个 vulkan 变体 |

---

## 建议排期

| 顺序 | 任务 | 工作量 | 交付判据 |
| --- | --- | --- | --- |
| 1 | 0.1/0.2 提交与固化基线 | 0.5 天 | 工作树干净、基线入库 |
| 2 | T1 玻璃端点 | 1 天 | `glass_full` 关闭 GAP |
| 3 | T2 焦散（先参数化实验） | 1–2 天（或 2–3 周） | `caustic` 关闭 GAP 或明确不收敛 |
| 4 | T3 采样前置实验 | 1 天 | 得到噪声–样本数曲线，决定是否投入 |
| 5 | T4 色散探针与量化 | 2–3 天 | 明确“是否存在色散缺口” |
| 6 | T5 P6 清理 | 1 周 | 方案 2 残留清零、文档一致 |
| 7 | T6 工具增强 | 按需 | 门禁提速、基线 diff |

## 每次改动后的固定动作

```console
# 门禁（全量，约 400 s）
out/build/rt_parity_ab --gate --samples 32 --json out/evidence/rt-parity/baseline.json
# 快速回归（约 87 s）
out/build/rt_parity_ab --quick --gate --samples 8 --width 32 --height 24
# 相关单测
ctest --test-dir out/build -R "rt_scheme_ab|rt_preview_ab_scene|rt_hdr_parity|rt_parity_ab"
```

两条硬规则（计划 §5）：**归因前先做单变量对照**；**中文文档不要经 shell 往返**。
