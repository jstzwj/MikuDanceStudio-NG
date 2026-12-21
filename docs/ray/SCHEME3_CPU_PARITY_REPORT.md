<!-- 注意：本文件是 UTF-8 中文文档。禁止用 PowerShell 的 Get-Content/Set-Content/WriteAllText
     做批量替换（本机 PS 默认按 ANSI 往返，已损坏过同类文档）。只用编辑/写文件工具修改。 -->

# 方案 3 ↔ CPU 参考光追 对齐验收报告

> 日期：2026-12-18　对应计划：[SCHEME3_CPU_PARITY_PLAN.md](SCHEME3_CPU_PARITY_PLAN.md)
> 结论：**P0/P1/P2/P3 的验收项全部落地，30 项探针门禁全绿，2 个已知缺口（玻璃端点 5.6%、
> 焦散 9.7%）已量化并纳入跟踪**；P4/P5 的结构性工作已定界并留有负结果与前置条件。

## 1. 结论摘要

| 维度 | 状态 | 证据 |
| --- | --- | --- |
| 对照工具与基线 | 完成 | `code/tools/programs/rt_parity_ab.cpp`、`--gate`、`--quick`、`--noise`、`--json/--images` |
| 传输对齐（非玻璃） | 完成 | 30 项门禁中 28 项 PASS，比值 0.996–1.017 |
| 玻璃与介质 | 基本完成 | 玻璃矩阵 1.030–1.042；透过看受光表面仍有 5.6% 缺口 |
| 场景输入（纹理/相机/太阳） | 完成 | 纹理 1.001、正交 1.007、有限太阳 1.011 |
| 光谱 | 已量化，未移植 | CPU-HERO/RGB 均值差异 ≤0.7%（§7.11） |
| 采样噪声 | 已建仪器，四次尝试回退 | GPU 噪声为 CPU 的 1.1–3.8 倍（§7.14） |
| 焦散/glint | 已量化，未移植 | 焦点区低 16%（§7.16） |

**一句话**：方案 3 在“均值、通道、亮度分布、高光形状”四个维度上已与 CPU 参考一致（唯一例外是
两个已定界的缺口）；剩余差异集中在**采样噪声**与**焦散/色散等结构项**，它们需要移植参考实现的
对应子系统，而不是继续调参。

## 2. 方法与门禁

- **对照工具**：同一份 `rt::RtScene`，CPU 用 `rt::RenderRtScene`、方案 3 用 `rt::RenderRtSceneScheme3`；
  两侧固定 `exposure=1`、相同弹射上限与 seed，**不**启用预览限幅/双边降噪/自动曝光匹配。
- **指标**：线性 RGB 均值、亮度比、逐通道比、显示域 MAD、覆盖率 alpha、三分区亮度、最亮 5% 均值、
  可选逐像素噪声。
- **门禁规则**（`--gate`）：亮度比落在各自窗口内（多数 0.97–1.03，高光/玻璃 0.95–1.05）＋逐通道
  ±12% ＋三分区 ±25% ＋最亮 5% ±15%（CPU 峰值 >64/255 时）＋透明背景比覆盖率 alpha。
- **已知缺口通道**：`knownGap` 探针输出 `GAP`、保留在 JSON 与报告中，但不阻塞 `--gate`；只有
  非缺口探针越界才返回 1。缺口修复后去掉标记，门禁自动重新强制它。
- **快速子集**：`--quick --gate --samples 8 --width 32 --height 24` 覆盖 7 个传输族，CTest
  条目 `rt_parity_ab_quick`，实测 87 s。
- **参考基准双份**：`rt_parity_ab`（CPU-HERO）与 `rt_parity_ab_rgb`（CPU-RGB，另编一份参考库）
  用于把“光谱影响”和“传输影响”分开。

复现：

```console
# 全量（约 390 s）
out/build/rt_parity_ab --gate --samples 32 \
    --json out/evidence/rt-parity/baseline.json --images out/evidence/rt-parity/images
# 快速子集（约 87 s）
out/build/rt_parity_ab --quick --gate --samples 8 --width 32 --height 24
# 噪声
out/build/rt_parity_ab --probe glossy --samples 8 --noise 3
# 光谱预算
out/build/rt_parity_ab_rgb --json out/evidence/rt-parity/cpu-rgb.json
out/build/rt_parity_ab     --json out/evidence/rt-parity/cpu-hero.json
```

## 3. 验收结果（64×48，32 spp，seed 7，D3D12）

30 项全部通过，2 项以已知缺口登记：

| 探针 | 比值 | 状态 | 说明 |
| --- | --- | --- | --- |
| background | 1.000 | PASS | 逃逸射线纯背景色 |
| calibration | 1.002 | PASS | 闭式解锚点（CPU −6.0%、GPU −5.1%） |
| calibration_analytic | 1.002 | PASS | 同一夹具的解析光 |
| diffuse_sun | 1.001 | PASS | 方向光 + 白墙/地面 |
| sun_soft | 1.011 | PASS | 角半径 6.9°，半影结构 |
| area_emissive | 1.000 | PASS | 发光几何（单面灯具） |
| area_big | 1.000 | PASS | 大发光板（MIS 覆盖） |
| area_analytic | 0.998 | PASS | 解析矩形光 |
| area_analytic_geo | 0.996 | PASS | 几何对照 |
| glossy | 0.998 | PASS | 电介质光滑球（参考 GGX） |
| metal | 1.001 | PASS | 导体球 |
| glossy_area | 1.017 | PASS | 面光源下的高光 |
| spot | 1.004 | PASS | 聚光灯锥 + 遮挡 |
| two_lights | 1.002 | PASS | 双彩色面光源 |
| opacity | 0.999 | PASS | 覆盖率阴影 |
| glass | 1.042 | PASS | 薄玻璃盒 |
| glass_colored | 1.030 | PASS | 厚红吸收玻璃 |
| glass_nested | 1.036 | PASS | 双壳介质 |
| glass_rough | 1.034 | PASS | 粗糙电介质 |
| glass_transmit | 1.002 | PASS | 透过看逃逸背景 |
| glass_oblique | 1.003 | PASS | 45° 透过 |
| glass_side | 1.004 | PASS | 玻璃移出画面 |
| glass_full_open | 1.003 | PASS | 透过率参照（无板） |
| glass_full2 | 1.018 | PASS | 双板串联（证明缺口非每界面因子） |
| texture | 1.001 | PASS | 红白棋盘 |
| texture_grey | 1.001 | PASS | 中性棋盘 |
| texture_solid | 1.001 | PASS | 纯色饱和纹理 |
| ortho | 1.007 | PASS | 正交相机 |
| env | 1.001 | PASS | 等距柱状环境 |
| transparent | 1.004 | PASS | 覆盖 alpha 0.500/0.500 |
| **glass_full** | **1.056** | **GAP** | 透过玻璃看受光表面（§7.10） |
| **caustic** | **1.097** | **GAP** | 玻璃球聚焦阳光，焦点区低 16%（§7.16） |

> 注（2026-12-20 复核）：上表是太阳盘 MIS 修复前（`out/evidence/rt-parity/baseline.json`，
> 2026-12-18 09:07）的基线。`5021946f` 修复太阳重复计入后，`glossy_area` 在 32 spp 的 GPU 均值由
> 0.03037 降到 0.02810（比值 1.099），属方差受限：8/16/32/64 spp 为 1.086/1.088/1.099/0.942，
> CPU 均值稳定在 0.0309 附近；该提交记录曾把探针窗口放宽到 0.90–1.10（详见计划 §7.18）。
> 同一修复后 `diffuse_sun`/`sun_soft`/`glossy` 分别为 0.998/1.000/1.000。
>
> **CTO W353 审批（2026-12-20）：不批准把 `glossy_area` 窗口改动提交，T-007 保持未关单**；
> 独立种子 13=0.796、41=0.805（32 spp）与硬件 Vulkan 1.111139/1.116、软件 lavapipe
> 1.104178/1.113 的失败继续作为负结果记录。主线和门禁窗口保持 0.95–1.05；先修面光源高光采样
> 方差（太阳 guiding/面光源 MIS/更强 NEE）或以“带不确定度/收敛判据的稳健统计门禁”另立项评审，
> 不得放宽到 1.12、不得只用固定 seed7 关单。本注只作归因更正与负结果文档，不含代码/窗口改动。

## 4. 已修复的缺陷（13 项）

| # | 缺陷 | 影响 → 修复后 |
| --- | --- | --- |
| 1 | `useSky=false` 把太阳一起关掉 | 4 个探针整帧全黑 → 正常 |
| 2 | 阴影射线用未偏移距离设 TMax | 直接光损失 40–55% → 1.516→1.158 |
| 3 | Fresnel 损失全额记在漫反射 | calibration 1.718→1.002 |
| 4 | 波瓣固定 50/50 | 纯漫反射多出 ~F 能量 |
| 5 | 漫反射份额缺 `(1-smoothness)` | glossy 0.938→0.992 |
| 6 | 纹理先 sRGB 插值再解码 + 图集无 padding | texture 1.101→1.001 |
| 7 | 无正交相机 | ortho 0.292→1.004 |
| 8 | 介质衰减把 ACEScg 当 sRGB 用 | 彩色玻璃红通道 1.088→1.045 |
| 9 | 玻璃 Fresnel 用 Schlick 且 η 反了 | nested 1.085→1.033 |
| 10 | 阴影射线忽略覆盖率 | opacity 1.168→0.993 |
| 11 | 高光波瓣是插值近似、太阳/聚光灯无高光 | glossy 0.995→0.998、metal→1.001 |
| 12 | 面光源/目录 NEE 只评估漫反射 | 面光源高光完全缺失 → glossy_area 1.017 |
| 13 | 阴影射线玻璃 Fresnel 用未翻转法线 | 玻璃阴影被整体挡死 |

另有三项能力补齐：**正交相机**、**有限太阳角半径**、**目录 NEE/BSDF 的平衡启发式 MIS**。

## 5. 两个已知缺口

1. **玻璃端点（5.6%）**：整帧“玻璃 + 受光墙面”，实测透过率 CPU 0.893 / GPU 0.848 / 解析 ≈0.92；
   双板（4 界面）比值反而降到 1.018，证明不是每界面因子。定位到 CPU `SpecularStep` 的 `liveMass`
   语义（对两个 Fresnel 分支都做端点评估后把命中分支质量之和乘回继续路径）。要动参考代码才能证实，
   超出“方案 3 对齐”的范围。
2. **焦散（9.7% 整帧 / 16% 焦点区）**：方案 3 每样本一个光子 + 屏幕空间 splat；CPU 有焦散目录、
   太阳 pilot、light walk 与能量再分配。

## 6. 负结果与教训（避免重复投入）

- **采样分层四次尝试全部回退**（§7.14）：R2 序列、哈希偏移、仅 Sobol 抖动、完整 Sobol 维度块。
  均值在前三次有偏（最高 21%），第四次无偏但 `glossy` 噪声恶化 24%。结论：8–32 spp 档位上低差异
  采样并不优于白噪声，P4 的推进前提是先把比较档位提高到 64–256 spp。
- **三次把差异归给参考实现，三次都是探针的错**：`area_emissive` 的“CPU 偏高 4.3%”实为发光面片
  双面/单面不一致；`glass_full` 的“CPU 亮 15%”实为地板被放进了玻璃内部；第三处“CPU 衰减算少了”
  是三分区口径未排除反射。教训已写入计划 §5：先做“只改一个变量”的对照。
- **文档编码事故四次**：本机 PowerShell 按 ANSI 往返会破坏 UTF-8 中文文档。已在文档头写明禁止
  shell 批量替换，并改用编辑/写文件工具。

## 7. 剩余工作与优先级

1. **玻璃端点缺口**：在参考实现里用 env-gated 开关验证 `liveMass` 语义（改动必须在参考侧并单独
   验证 `rt_hdr_parity` / `rt_scheme_ab` 不回归），据此决定修参考还是给方案 3 补端点项。
2. **焦散与 glint（P5）**：移植焦散目录/pilot/light walk，或给光子 pass 加焦散专用重要性采样；
   验收用 `caustic` 探针（当前 GAP）。
3. **光谱与色散（P5）**：HERO 光谱对均值影响 ≤0.7%，收益在色散条纹与彩色焦散，需要光谱传输 +
   `abbeNumber`，工作量最大。
4. **采样（P4）**：先把噪声验收档位提到 64–256 spp，再评估是否需要整套 Sobol；当前白噪声在
   预览档位上并不劣于分层实现。
5. **收口（P6）**：删除/迁出 `rt_gpu.cpp` 与 `reference_pt.hlsl`（方案 2），修复
   `RHI_COMPUTE_BACKFILL_PLAN.md` 中“S6 已完成”的文档与代码不一致，并更新三份 RT 文档的支持矩阵。

## 8. 复现环境

- Windows x64，MSVC 14.44，CMake + Ninja，D3D12（Microsoft Basic Render Driver，compute-BVH）。
- 参考实现默认 `MDS_RT_SPECTRAL_MODE=HERO`；`rt_parity_ab_rgb` 使用 RGB 变体。
- 本机构建有两个已知坑（`pool = console` 的 glob 校验卡死、改公开头文件后必须重编依赖测试对象），
  绕过方式见计划 §7.4。
