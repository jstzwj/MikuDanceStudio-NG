# SVGF 降噪开发路线

> 状态：RayPT 的交互 GPU 路径追踪预览已接入时域重投影和两轮方差引导滤波。光栅管线不使用此实现。
> 目标读者：实现者、评审者。
> 适用范围：`ray::` 用户层渲染管线（Ray-MMD 19-pass 光栅管线）与 RT/PT 离屏管线。
> 相关文档：[RenderGraph](../architecture/RENDER_GRAPH.md)、[RenderGraph 光线追踪](RENDER_GRAPH_RAYTRACING.md)、
> [路径追踪器](RAY_TRACING_PATH_TRACER.md)、[本地视觉回归](../process/LOCAL_VISUAL_REGRESSION.md)。

## 当前实现与使用

在编辑器中选择 **RayTracing (GPU)**：RayPT 的不透明交互预览默认使用 SVGF。
在场景的 `.ray.txt` 中设 `svgf_enabled = false` 可关闭时域滤波；环境变量
`MDS_RAYPT_NO_DENOISE=1` 同时关闭 RayPT 的 SVGF 和备用双边滤波，便于 A/B 对照。
可调参数为 `svgf_history_max`、`svgf_alpha_min`、`svgf_depth_rel`、`svgf_normal_dot`；
历史上限设为 1 可单独查看空间滤波。

Vulkan RayPT 的桌面视口支持零像素读回的 GPU 常驻预览路径，详见 [Vulkan 常驻预览](RAYPT_RESIDENT_PREVIEW.md)。

### RayPT：采样计数与显示历史是两回事

- 相机移动会为新视角重置原始 film；HUD 仍只报真实的 `spp`。停稳时继续累积原始 film，
  不把已经累积进去的样本再与旧画面混合一次。
- 相机移动时，SVGF 用像素中心射线记录的世界位置、法线和材质/反照率特征重投影到上一帧，
  排除越界、遮挡变化或特征不符的历史。随后用亮度矩估计方差，并以步长 1、2 做两轮
  3×3 à-trous 保边滤波。玻璃、透明和强视角相关反射直接使用当前 film。
- 几何、材质或光照改变时丢弃历史；不跟踪变形网格。Android Vulkan 驻留预览直接在 GPU 上
  接入缩放和画面合成；同步捕获与离线导出不使用 SVGF 显示历史。

### 旧版参考光追（方案 2，已退役）

> 该旧路径（`AdvanceGpuPreview` / `ReferenceCS` / `reference_temporal.hlsli`）已随方案 2 清理移除；下文仅保留历史记录。

不支持方案 3 而回退至旧版 GPU 参考追踪时，只有显式设置 `svgf_enabled = true` 才启用旧实现。
旧路径走 `TraceSceneFrame` → `AdvanceGpuPreview` → `ReferenceCS`。
它已经持有跨帧的线性 film 缓冲，能直接在显示转换前处理 ACEScg 辐射度。
§3 的 B2 约束针对另一条 RenderGraph RT 路线。当前方案复用已有 UAV，
由 `reference_temporal.hlsli` 负责历史累积、方差估计和重建。

- 视图或姿势更新时，按原宽高比最多着色 65,536 个点，每点 1 spp，限制为
  两次非玻璃和六次玻璃交互，跳过焦散训练。每帧推进采样序号。
- 相机运动按世界位置投影到上一帧。网格变形依靠稳定的三角形顺序和重心坐标还原
  前一帧位置。投影越界、深度或法线不符、材质变化及大位移会拒绝历史。
  尺寸、投影或大角度切换会重置历史。玻璃和高光表面依据第一交点近似运动，
  最多保留 6 帧，快速变化的折射像仍可能滞后。
- 两份历史交替保存颜色、深度、法线、材质、亮度矩与长度。单轮 3×3 保边滤波后
  双线性放大到视口，最后做显示转换。空间滤波结果只用于显示。
- D3D12 相机更新只上传场景头和相机参数，将三个阶段与读回放在同一条命令列表。
  停稳后从 1 spp 启动全分辨率渐进累积。CPU、透明背景和离线输出走常规积分器。

### 旧版参考光追的本机验证

TITAN Xp、D3D12 Compute、主光源康奈尔盒，输出 808×606，内部 295×221。
120 帧绕 Y 轴旋转，预热 10 帧后，单次 GPU 预览调用含读回平均 8.85 ms，
P95 12.53 ms。计时范围为已加载场景的相机更新，整窗呈现和动画网格更新需要独立测量。
第 50 至 70 帧，历史上限从 1 增至 32 后，8 位显示亮度平均帧差从 33.69 降到
3.83，15×15 墙面区域平均标准差从 31.40 降到 4.92。帧差同时包含真实运动。
本机图像和统计在 `out/evidence/ui-launch/rt-temporal/`。

以下保留最初的分阶段规划及各路线的目标；其中的默认策略、计划参数和资源规格不是 RayPT 的实现说明。

## 0. TL;DR

- **要做什么**：给 1~2 spp 的蒙特卡洛输出加"时域重投影累积 + 方差引导的 à-trous 重建"，
  让噪声在 30fps 下稳定，而不是靠堆采样数。
- **现在缺什么**：没有运动矢量；RT/PT 的 compute 输出进不了图形域（storage texture 只有
  `Rgba8Unorm`，且不能被图形 pass 采样）；没有跨帧持久的降噪历史。
- **推荐顺序**：先做光栅域可移植版（Track A）。它不依赖 compute、所有后端都能跑，
  顺带修掉现有 TAA 的拖影；RT 域版本（Track B）等 compute→graphics 桥打通后再接。
- **工作量**：Track A 约 17 人日，Track B 追加 5 人日，其中 P0 决策门占 1 天。

## 1. 目标与非目标

### 1.1 目标

1. 1~2 spp 的路径追踪 / RT 输出，在 1080p 下滤波开销 ≤ 2.5 ms（3 次迭代）。
2. 时域稳定：相机匀速运动时无可见拖影、无逐帧沸腾。
3. 保边：几何边（法线/深度跳变）不被抹，亮度边在 HDR 线性域内按方差自适应保留。
4. 可移植：图形域实现，D3D9 / D3D11 / D3D12 / Vulkan / Metal 同一套 pass。
5. 默认关闭，开关与参数走 `.ray.txt`，不改变现有画面基线。

### 1.2 非目标

1. 不追求离线质量，不替代 OIDN / 累积收敛 / 32 spp 参考图。
2. 不做透明、头发、粒子、景深、运动模糊像素的降噪（G-buffer 不完整）。
3. 不改 MMD 默认 toon 管线的外观与性能基线。
4. 不照搬参考实现的代码（见 §10 版权条目）。

## 2. 现状盘点

| 能力 | 现状 | 位置 |
| --- | --- | --- |
| RenderGraph 用户层 pass | `RenderGraphPass` + `Setup/Execute`，transient / imported 资源，支持历史纹理 | `code/include/mikudancestudio/graphics/render_graph.hpp` |
| 光栅管线 | 19 个 pass，双 4-MRT G-Buffer（不透明 GB1..4 + 透明 GB5..8） | `code/include/mikudancestudio/ray_render_passes.hpp`、`code/src/render/scene_passes/ray/ray_passes_stage*.cpp` |
| G-Buffer 内容 | GB1 反照率+光滑度（RGBA8）、GB2 编码法线+customA（RGBA8）、GB3 f0/customB（RGBA8）、GB4 viewZ+自发光+visibility+**packedModel**（RGBA16F） | `code/src/render/shaders/ray_stage1.hlsl` |
| 深度 | `DepthMain`，`Depth32FloatStencil8` | `code/src/render/scene_passes/ray/ray_pass_internal.hpp` |
| TAA | Halton 抖动 + 3×3 YCoCg 方差裁剪 + 历史混合；**历史按 `uv + jitter` 采样，没有重投影** | `code/src/render/shaders/ray_stage3.hlsl`、`ray_scene_bridge.cpp` |
| 历史纹理样板 | bridge 每帧建 `importedTaaHistory` 并加 `RayTAAHistoryStorePass` 拷入 | `code/src/render/scene_passes/ray/ray_scene_bridge.cpp` |
| RT 管线 | Vulkan ray query，compute pass，输出 `Rgba8Unorm`（已 tonemap），只在测试里用 | `code/include/mikudancestudio/ray_rt_passes.hpp` |
| 路径追踪器 | `RtRenderOptions` 离线出图（默认 16 spp），无实时预览、无去噪 | `code/include/mikudancestudio/rt_scene.hpp` |
| 已有格式 | `Rgba8Unorm` / `Rgba16Float` / `R16Float` / `R32Float` / `R8Unorm` / `Depth32FloatStencil8`；**无 `Rg16Float`** | `code/include/mikudancestudio/graphics/types.hpp` |
| compute 纹理 | 仅支持 `Rgba8Unorm`；compute pass 在全部 render 之后执行，不能引用 render target | `types.hpp`、`docs/ray/RENDER_GRAPH_RAYTRACING.md` §3.3/§9 |

**结论**：时域和空域滤波所需的原料有一半（深度、法线、ID、历史纹理机制），
缺的是运动矢量、HDR 信号源、以及 RT 域的回流通道。

## 3. 阻塞项

| ID | 缺口 | 影响 | 解决阶段 |
| --- | --- | --- | --- |
| B1 | 无运动矢量 | 时域无法重投影，相机一动就糊；现有 TAA 同病 | P1 |
| B2 | compute→graphics 无 GPU 桥；storage texture 只有 RGBA8 | RT/PT 输出无法进入滤波链，且 LDR 会让方差引导失效 | P0 决策 / P6 |
| B3 | 历史纹理每帧重建，无跨帧持有与失效机制 | 时域累积不成立；resize / 切场景会花屏 | P2 |
| B4 | 没有 HDR 线性中间缓冲约定 | 高光/自发光被截断，`σ_l·√variance` 失去意义 | P2 |
| B5 | 参数与配置面 | 无法 A/B、无法调参 | P4 |

## 4. 路线选择

| | Track A：光栅域（推荐先做） | Track B：RT 域 |
| --- | --- | --- |
| 信号源 | G-Buffer 域的低样本效果（抖动软阴影 / AO / 未来随机采样项），或替换现有 TAA | `RayTracedScenePass` / `RayTracedShadowMaskPass` 的 1 spp 输出 |
| 依赖 | 无（B1/B3/B4 在图形域内解决） | B2 必须先打通：compute→graphics 桥 + `Rgba16Float` storage |
| 后端 | 全后端 | 仅 Vulkan（ray query） |
| 收益 | 全平台可用；顺手修 TAA 拖影；为后续效果铺路 | 质量收益最大（RT 是真正的噪声源） |
| 风险 | 当前光栅管线没有真正的随机噪声源，需要先有消费者 | 桥不改，整条路线无意义 |

**决策门 D0（P0 结束时拍板）**：RT 是否要进编辑器管线？是 → 追加 P6；
否 → 只做 Track A，Track B 记录为"待桥"。判断依据见 `docs/ray/RENDER_GRAPH_RAYTRACING.md` §9/§10。

两条路线的**核心滤波链是同一套**（运动矢量 → 时域 → 方差 → à-trous → 合成），
差异只在 §2 的输入纹理来自哪里。实现时按"信号源无关"设计，避免写两遍。

## 5. 分阶段计划

### P0 决策与脚手架（1 人日）

- 确认设备能力：`Graphics::Info().QueryFormat(Rgba16Float, Render|Sampled)` 在 D3D9 / D3D11 / D3D12 /
  Vulkan / Metal 上是否都可用；`R16Float` 是否可作颜色附件；MRT 是否已达 4 上限。
- 定 D0。
- 建最小骨架：两个全屏 pass，fp16 渲染目标 ping-pong，`ImportTexture` 持久历史，
  跑通"写—读—下一帧读"的闭环。
- 验收：新增 `code/tests/ray_svgf_scaffold_test.cpp` 通过；五后端至少本机 D3D9 / D3D11 / Vulkan 起得来。

### P1 运动矢量（3 人日）

- 新增 `RayMotionVectorPass`（全屏）：从 `DepthMain` + GB4 的 `viewZ` 重建 view/world 位置，
  用**上一帧 viewProj** 重投影到上一帧 UV，输出 `Rgba16Float`：`xy` = 屏幕像素位移，
  `z` = 线性深度，`w` = `max(|dFdx(z)|, |dFdy(z)|)`。
- 需要 bridge 跨帧保存上一帧相机矩阵（当前 `RaySceneInputs` 只有本帧与 `taaJitterUv`）。
- 已知限制：只处理相机运动。骨骼动画的顶点位移会被判为 disocclusion 而重置历史，
  表现为动画角色身上噪声偏高。可选增强见风险表。
- 验收：静态相机时矢量恒为 0；相机水平平移时位移方向与幅度正确（像素级断言）；
  现有 TAA 改用它做重投影后，平移序列帧差能量下降 ≥ 30%。

### P2 时域累积（3 人日）

- 新增 `RayTemporalAccumulationPass`：颜色 EMA + 一阶/二阶矩 + 历史长度 + 方差。
- 有效性判定（全部通过才累积）：UV 在界内、相对深度差 ≤ 阈值、法线点积 ≥ 阈值、
  `packedModel` 的模型 ID 相同；无效像素 `alpha = 1`、`N = 1`。
- 对无效掩码做 3×3 膨胀（论文做法），避免移动边缘出现未重置的裂缝。
- 历史纹理改为 bridge 跨帧持有：resize、切场景、切渲染管线时销毁重建并清屏。
- 验收：静态序列 60 帧后方差收敛；切相机时第一帧无残留；resize 无花屏。

### P3 à-trous 空间滤波（4 人日）

- 新增 `RayAtrousPass`，按 `step = 1,2,4,8,16` 实例化 N 次，5×5 B3 核，ping-pong。
- 颜色与方差同链：方差用权重平方归一化。
- 中心像素按核中心权重参与，归一化除以 `Σw`。
- 验收：与离线参考（同参数 CPU 实现或 Python 脚本）逐像素误差 < 1e-3；
  单 pass 视觉上噪声下降、法线边保留。

### P4 合成、接入与调参（3 人日）

- 合成顺序：滤波输出 →（可选 firefly clamp）→ 现有 tonemap / TAA → 最终输出。
  **滤波必须在 tonemap 之前、HDR 线性域内**。
- Track A 接入点：替换 `RayAntiAliasingPass` 的 TAA 分支为"SVGF + 轻量 TAA"，
  或新增 Stage 3 的 `RayDenoisePass` 挂在 SSR/SSDO 之后。
- Track B 接入点：等 B2 打通后接 `RayTracedScenePass` 的 HDR 输出。
- `RayConfig` 新增键并完成 parse / serialize / `.ray.txt` 文档（见 §8）。
- 验收：开关切换画面一致；关闭时与基线逐像素相同。

### P5 验证与性能（3 人日）

- 指标化验收（见 §9），证据写入 `out/evidence/ui-launch/`。
- 性能剖析：1080p 下逐 pass GPU 时间；确认 3 次迭代 ≤ 2.5 ms。
- 回归：全部 `ray_stage*_passes_test`、`graphics_lavapipe_rt_test` 保持通过（SVGF 默认关闭）。

### P6（可选）Track B：RT 域接入（5 人日，依赖 B2）

- 打通 compute→graphics：`CopyComputeTexture` 到 `Rgba16Float` render texture，或允许图形 pass
  采样 compute 纹理；storage texture 增加 `Rgba16Float` 支持。
- RT 输出改为 HDR 线性（ACES 与 tonemap 后移），滤波后再 tonemap。
- 接 `RayTracedShadowMaskPass` 的 RTAO 通道做单通道降噪（成本最低的验证）。
- 验收：Lavapipe 384² 与参考 32 spp 图 PSNR 提升 ≥ 3 dB；1080p 硬件 RT 目标 ≤ 4 ms。

## 6. 算法规格

### 6.1 时域累积

```text
alpha = 1 / clamp(N, 1, N_max)          // N_max 默认 32
c_hist = lerp(c_prev, c_cur, alpha)
m1     = lerp(m1_prev, L(c_cur), alpha)
m2     = lerp(m2_prev, L(c_cur)^2, alpha)
var    = max(0, m2 - m1^2)
```

`L()` 用 Rec.709 亮度系数。历史长度 `N` 存在 moments 纹理的 `.w`，上一帧线性深度存在 `.z`
（省一张纹理，`Rgba16Float` 足够）。

### 6.2 边缘停止

```text
w_z = exp(-|z_p - z_q| / (sigma_z * |grad_z(p) · (q - p)| + eps))
w_n = pow(saturate(dot(n_p, n_q)), sigma_n)
w_l = exp(-|L_p - L_q| / (sigma_l * sqrt(var_p) + eps))
w   = w_z * w_n * w_l * b3(p - q)
```

- `z` 用 view-space 线性深度，`q - p` 是屏幕像素位移，`grad_z` 单位是"每像素"。
- `sigma_l` 用 **HDR 亮度单位**（论文取 4），不是 [0,1] 归一化后的值。
- `var_p` 用中心像素当前迭代的方差，随颜色一起在 à-trous 中传递。

### 6.3 核

5×5 可分离 B3 样条：`[1/16, 1/4, 3/8, 1/4, 1/16]`，中心权重 `3/8 × 3/8`。
方差分支权重取 `w^2`，除以 `(Σw)^2` 归一化。

### 6.4 参数表

| 参数 | 默认 | 范围 | 说明 |
| --- | --- | --- | --- |
| `svgf_enabled` | `false` | — | 总开关，默认关闭保证基线不变 |
| `svgf_iterations` | `4` | 1..5 | 迭代次数，5 为论文值 |
| `svgf_history_max` | `32` | 1..64 | `N_max` |
| `svgf_sigma_l` | `4.0` | 0.1..16 | 亮度边阈值（HDR 单位） |
| `svgf_sigma_n` | `128` | 1..512 | 法线边锐度 |
| `svgf_sigma_z` | `1.0` | 0.01..4 | 深度边阈值 |
| `svgf_depth_rel` | `0.05` | 0.01..0.2 | 重投影相对深度容差 |
| `svgf_normal_dot` | `0.9` | 0.5..1 | 重投影法线容差（点积） |
| `svgf_firefly_clamp` | `8.0` | 0 = 关 | 滤波前亮度钳制，抑制萤火虫 |
| `svgf_alpha_min` | `0.05` | 0.01..1 | 历史混合下限，防迟滞 |

## 7. 资源规格

| 纹理 | 格式 | 尺寸 | 生命周期 | 内容 |
| --- | --- | --- | --- | --- |
| `colorHistory` | `Rgba16Float` | W×H | 跨帧持有 | rgb = 累积颜色，a = 方差 |
| `momentsHistory` | `Rgba16Float` | W×H | 跨帧持有 | x = m1，y = m2，z = 上帧线性深度，w = N |
| `motion` | `Rgba16Float` | W×H | 图内 transient | xy = 像素位移，z = 线性深度，w = 深度梯度 |
| `atrousA/B` | `Rgba16Float` | W×H | 图内 transient | 颜色 + 方差 ping-pong |
| `depth` | 复用 `DepthMain` | W×H | 已有 | 深度 |
| `normal` | 复用 GB2 | W×H | 已有 | 法线 |
| `id` | 复用 GB4.w | W×H | 已有 | packedModel |

显存：1080p 下 5 张 `Rgba16Float` ≈ 5 × 16 MB ≈ 80 MB（含 ping-pong 与历史）。

## 8. 配置键（`.ray.txt`）

沿用 `RayConfig` / `ParseRayConfigText` / `SerializeRayConfigText` 的既有模式，
键名与 §6.4 一致（`svgf_iterations` 等）。实现位置：
`code/include/mikudancestudio/ray_config.hpp`、`code/src/render/scene_passes/ray/ray_config.cpp`。
新增键必须同时出现在序列化输出里，保证 round-trip。

## 9. 验收标准

| 维度 | 指标 | 目标 |
| --- | --- | --- |
| 降噪 | 平坦区域 15×15 亮度标准差（滤波前 / 后） | 下降 ≥ 60% |
| 保边 | Sobel 边缘能量比（滤波后 / 前） | ≥ 90% |
| 时序稳定 | 相机绕 Y 慢速旋转 120 帧，帧间差均值 | 无尖峰；与 32 spp 参考 PSNR 稳定 |
| 拖影 | 平移/旋转序列人工评审 + 帧差图 | 无可见残影 |
| 性能 | 1080p 滤波总耗时（3 次迭代） | ≤ 2.5 ms；5 次 ≤ 3.5 ms |
| 回归 | `ray_*_test`、`graphics_lavapipe_rt_test` | 全绿（默认关闭时逐像素一致） |
| 证据 | `out/evidence/ui-launch/svgf-*.png` | 前/后对比 + 差异图 |

## 10. 风险与缓解

| 风险 | 影响 | 缓解 |
| --- | --- | --- |
| MMD 的 alpha 头发/裙摆 | G-buffer 只有最前一层，降噪会出黑边、渗色 | 只对不透明 GB1..4 生效；用 stencil 排除 alpha 像素；透明层维持现有 forward 合成 |
| 骨骼动画无运动矢量 | 角色身上历史反复重置，噪声偏高 | 先接受；后续用上一帧 bone matrices 单独渲染一张 velocity pass（成本约 +1 次蒙皮 draw） |
| D3D9 格式限制 | fp16 MRT、采样、清屏行为不一致 | P0 用 `QueryFormat` 逐后端探测；D3D9 降级为"时域 + 3×3 双边"，不做 5 次迭代 |
| Lavapipe 是 CPU 设备 | 测试超时 | 降噪测试固定 256²/384²，不进 1080p 用例 |
| 现有 TAA 被替换 | 画面基线变化 | SVGF 默认关闭；开启时才走新路径；`ray_stage3_passes_test` 增加双分支断言 |
| 参考实现版权 | 法律风险 | 仓库 `jacquespillet/SVGF` 无 LICENSE（默认保留所有权利），且其 TAA 来自 Shadertoy（默认 CC BY-NC-SA 3.0）。**只参考论文与本文件规格，不复制任何代码** |

## 11. 工程约束（仓库规则）

- **分层**：SVGF pass 属于用户层，放 `code/src/render/scene_passes/ray/`，编译进
  `mikudancestudio_ray_scene_passes`；不得进入 `mikudancestudio_graphics`，
  `render_graph.cpp` 不得 include。
- **公共头文件**：新增 `code/include/mikudancestudio/ray_svgf_passes.hpp` 时，确认是否属于
  `docs/wiki/tools/gen_rhi_docs.py` 的覆盖范围；若需要，登记 `HEADER_ORDER` / `HEADER_GROUP`
  并补 `docs/wiki/tools/annotations.json` 中文摘要，跑
  `python3 docs/wiki/tools/gen_rhi_docs.py --check --strict --require-annotations`。
- **着色器**：HLSL 放 `code/src/render/shaders/`（新增 `ray_svgf.hlsl` 或并入 `ray_stage3.hlsl`），
  经 `code/cmake/RaySpirvShaders.cmake` 构建期编译嵌入。
- **格式化**：提交前 `python code/scripts/format_sources.py --check --staged`。
- **提交信息**：不得添加 `Co-Authored-By` 或任何 AI 署名。
- **测试**：新增 `code/tests/ray_svgf_passes_test.cpp`，复用 `code/tests/support/ray_pass_fixture.hpp`；
  CTest 命名与标签沿用 `graphics;ray`。
- **文档**：本文件随阶段推进更新"状态"与勾选项；视觉证据按
  `docs/process/LOCAL_VISUAL_REGRESSION.md` 的流程产出。

## 12. 里程碑

| 阶段 | 内容 | 交付物 | 估时 | 依赖 |
| --- | --- | --- | --- | --- |
| P0 | 决策门 + 脚手架 | 能力矩阵表、骨架测试 | 1 d | — |
| P1 | 运动矢量 | `RayMotionVectorPass` + 像素测试 | 3 d | P0 |
| P2 | 时域累积 | `RayTemporalAccumulationPass` + 历史管理 | 3 d | P1 |
| P3 | à-trous | `RayAtrousPass` + 参考实现对照 | 4 d | P2 |
| P4 | 合成/接入/参数 | `.ray.txt` 键、开关、UI 钩子 | 3 d | P3 |
| P5 | 验证与性能 | 指标报告、证据、回归 | 3 d | P4 |
| P6 | Track B（可选） | RT 域降噪 | 5 d | B2 打通 |

Track A 合计 17 人日，Track B 追加 5 人日。

## 13. 未决问题

1. Track A 的第一位消费者是谁？现有 SSDO/SSR 是确定性采样，没有噪声；
   若不计划引入抖动采样效果，Track A 的收益主要是"替换 TAA 的重投影"。
2. 运动矢量只做相机级（P1 方案），还是直接做骨骼级 velocity pass？
   后者多一次蒙皮 draw，但 MMD 场景的正确性提升明显。
3. RT 域（Track B）是否在近期排期？这决定 B2 是否要提前到 P0。
