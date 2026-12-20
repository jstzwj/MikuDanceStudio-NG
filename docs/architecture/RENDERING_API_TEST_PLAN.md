# 渲染封装层测试与 A/B 计划

> 配套文档：[渲染封装层设计](RENDERING_API_ENCAPSULATION.md)、[Unity 渲染上层 API 参考](UNITY_RENDERING_API_REFERENCE.md)。
> 本计划覆盖 M1–M7 的单元测试、GPU 集成、A/B 验收与 CI 策略。
> 原则：**没有测量的能力不算支持；Skip 不算通过；容差只在明确记录处使用。**

## 0. 测试原则

1. **契约优先**：先在 Null/无 GPU 环境验证命令、句柄、Pass、池、SystemInfo 的语义，再接原生后端。
2. **同一输入**：A/B 的 baseline 与 candidate 必须消费同一份 CPU 场景、同一帧号、同一设备/格式；只改变被测路径。
3. **逐字节优先**：静态/确定性场景要求 RGBA8/深度逐字节一致；浮点目标允许的误差必须单独记录。
4. **失败可解释**：每个负向用例断言具体 `reason`，不只断言 `false`。
5. **无隐藏降级**：不支持的命令/格式/采样数必须在提交前失败；不能靠"后端静默近似"通过。
6. **可回滚**：每个里程碑都有开关/旧路径；测试必须覆盖"关掉新路径"的默认行为。
7. **证据保留**：A/B 输出 JSON/CSV、图像哈希、统计与设备信息；失败用例保留最小复现。
8. **只测 URP/SRP 模型**：不测 Built-in 的 `CameraEvent`/`LightEvent`；主路径是"调度快照 + Submit"。

---

## 1. 测试分层

| 层 | 运行环境 | 目标 | 典型耗时 |
| --- | --- | --- | --- |
| L0 编译/权限 | 编译器 + CMake | 公共头不含 RHI；应用目标无法 include RHI | 秒级 |
| L1 契约（Null） | 无 GPU | 录制、校验、池、SystemInfo、恒等编译 | 秒级 |
| L2 编译/图 | Null + 纯 CPU | Pass 推断、依赖、优化、确定性 | 秒级 |
| L3 GPU 离屏 | DX11/DX12/Vulkan/Metal | 实际像素、MSAA、MRT、历史、缩放 | 分钟 |
| L4 真实素材 | 真实 PMD/PMX/PMM | 同帧 A/B、导入/材质/阴影/MME | 分钟 |
| L5 性能/A-B | 独立进程/上下文 | CPU/GPU 时间、内存、命令/Pass 数 | 分钟 |

L0/L1/L2 必须跨平台、无窗口；L3 之后才需要原生设备。

---

## 2. 里程碑验收表

| 阶段 | 必过测试 | 退出条件 | 回滚 |
| --- | --- | --- | --- |
| M0 文档 | 评审 | 语义冻结；开放问题有结论 | 无代码 |
| M1 契约 | GAPI-CB-001..008、POOL-001..008、SI-001..008、PERM-001..005 | 公共头无 RHI；Null 录制/池/查询全绿 | 删除新目标 |
| M2 恒等编译 + Submit | 全部 L1/L2 + SCHED-001..006 + GAPI-GPU-001..004 + AB-001 | 简单场景逐字节；无 RHI 泄漏 | 关开关 |
| M3 试点 | GAPI-GPU-005..008 + AB-002..003 | 后处理/覆盖层同帧零差异；默认不变 | 开关回退 |
| M4 完整场景 | GAPI-GPU-009..014 + AB-004..006 | 模型/阴影/屏幕历史/设备替换通过 | 开关回退 |
| M5 全后端 | 各后端矩阵 + AB-007..009 | DX12/Vulkan/Metal 验收；性能记录 | 按后端禁用 |
| M6 图优化 | GRAPH-001..012 + AB-010..012 | 优化开/关像素一致；性能不退化 | 优化开关 |
| M7 权限锁 | PERM-001..008 + 全量回归 | 应用只链 `mikudancestudio_graphics` | 恢复旧目标 |

> 每个阶段结束都要更新 [RHI 功能支持](../rhi/RHI_FEATURE_SUPPORT.md) 或新增对应状态文档；不能只靠测试名。

M1 当前落地的 CTest：

- `graphics_api_contract`：公共头编译、录制/校验、Pool、SystemInfo 默认值、Graphics 未初始化诊断。
- `graphics_api_internal`：Null 设备的 SystemInfo 映射（能力、格式、MSAA、epoch 安装）。
- `graphics_api_permission`：公共 graphics 头不引用 `rhi::`/原生 API（M7 再把 include 路径物理隔离）。

M2 当前落地的 CTest：

- `graphics_api_frame`：快照 → 恒等编译 → `ValidateRenderFrame`；覆盖清屏、临时 RT、RGBA8 Blit，以及 Draw/Copy 的显式不支持。
- `graphics_api_gpu`：Vulkan 离屏清屏与 A→B Copy 回读；无 Vulkan 设备时以 77 跳过。

M3 当前落地的 CTest：

- `graphics_api_host`：公共 `GraphicsHost` + `Graphics` 的离屏 clear/blit 回读、帧外调度拒绝、统计。
- `graphics_api_host` 现在也验证真实 `GraphicsFence`：`Submit(&fence)` → `Wait` → `IsComplete`，以及 pending 帧的 `BeginFrame` 拒绝。
- `graphics_api_ab`：公共 Graphics 路径与直接 RHI 路径的 RGBA8 字节级 A/B；无 Vulkan 设备时以 77 跳过。

M4a 当前落地的 CTest：

- `graphics_api_draw`：公共 Mesh/Texture/Material + `DrawMesh` 的 Vulkan 红三角与绿色贴图四边形回读；无 Vulkan 设备时以 77 跳过。

M4b 当前落地的 CTest：

- `graphics_api_model`：真实 `miku.pmx` → SceneRuntime/SceneFrameProducer → Vulkan 离屏执行/回读；模型或资源缺失时以 77 跳过。

M5b 当前落地的 CTest：

- `graphics_api_window`：X11/XCB 窗口创建、Present、resize 和 `ReadPresentation`；无 X display 时以 77 跳过，当前环境实际为 skip。

M5c 当前落地的 CTest：

- `graphics_api_model_ab`：`miku.pmx` 场景帧分别走直接 RHI 与公共 `SceneFrame → GraphicsHost`，RGBA8 回读字节级 A/B；模型/资源缺失时以 77 跳过。

M6a 当前落地的 CTest：

- `graphics_api_scene`：公共 `GraphicsScene::Load/Build` 生成 `miku.pmx` SceneFrame，`GraphicsHost::SubmitFrame` 提交并回读；模型/资源缺失时以 77 跳过。

M6i 当前落地的 CTest：

- `graphics_api_camera`：`miku.pmx` + 相机 VMD，Seek 0/60 两帧经 `GraphicsHost` 提交并回读，验证相机覆盖生效且帧不同；模型/资产/相机缺失时以 77 跳过。

M6t 当前落地的覆盖：

- `graphics_api_camera` 增加 `FrameCount`/`CurrentFrame` 与越界 Seek 快速失败断言。

M6k 当前落地的 CTest：

- `graphics_api_errors`：宿主单例/帧状态机/空 SceneFrame/离屏 Present/Resize/无效 fence/销毁后调用等公共错误路径。

M6an 当前落地的覆盖：

- `graphics_api_errors` 增加窗口/离屏创建参数校验。

M6o 当前落地的 CTest：

- `graphics_api_motion`：`miku.pmx` + 合成模型 VMD（331 骨骼键），Seek 0/30 两帧经公共 GraphicsHost 提交并回读，验证骨骼动作生效且帧不同。

M6p 当前落地的 CTest：

- `graphics_api_motion_extra`：全骨骼旋转、全表情置 1 两条合成 VMD，Seek 0/30 两帧回读不同；每条用例使用独立 GraphicsHost。

M6q 当前落地的 CTest：

- `graphics_api_multiscene`：同一 GraphicsHost 连续提交两个 GraphicsScene（A→B→A），验证 scene id 隔离资源版本。

M6ar 当前落地的覆盖：

- `graphics_api_multiscene` 增加 B 提交后显式回读 A 的断言。

M6as 当前落地的覆盖：

- `graphics_api_multiscene` 增加 A/B 连续 in-flight 提交与统一收集。

M6at 当前落地的覆盖：

- `graphics_api_multiscene` 的 A/B 连续提交改为各自 fence，并依次等待。

M6au 当前落地的 CTest：

- `graphics_api_inflight`：同一 GraphicsScene 的 frame 0/10 两个 SceneFrame 连续提交/回读。

M6av 追加边界：

- 同场景 in-flight 帧回读会指向同一最终目标；需要 per-frame 命名空间才能保留历史像素。

M6aw/M6az 当前落地的覆盖：

- `graphics_api_inflight` 同场景两帧并发提交；相机不同则回读不同，验证 per-frame 命名空间。

M6ba 当前落地的覆盖：

- `graphics_api_inflight` 同场景 4 帧并发、相邻帧不同、组卸载后回读失败。

M6bb 当前落地的覆盖：

- `graphics_api_inflight` 增加单帧 ReleaseFrame 与释放后回读失败。

M6bc 当前落地的 CTest：

- `graphics_api_frame_lifetime`：SceneFrame 析构后回读失败。

M6bd 当前落地的 CTest：

- `graphics_api_stress`：同场景 12 帧连续 Build/Submit/Read/析构。

M6be 追加覆盖：

- `graphics_api_stress` 在结束时断言 runtime `sceneFrames` 为空。

M6bg 追加覆盖：

- `graphics_api_stress` 记录 12 帧前后 RSS，并断言增长低于 128 MiB。

M6bi 当前落地的 CTest：

- `graphics_api_teardown`：pending 帧未等待时销毁 host，再创建新 host。

M6bj 当前落地的覆盖：

- `graphics_api_inflight` / `graphics_api_stress` 增加 LiveFrameCount/PendingFrameCount 断言。

M6bk 追加覆盖：

- `graphics_api_stress` 记录 12 帧前后 fd 数，允许增长不超过 8。

M6bm 追加覆盖：

- `graphics_api_stress` 断言 Vulkan `peakAllocatedBytes > 0` 并输出 current/peak。

M6bl 当前落地的 CTest：

- `graphics_api_camera_manual`：默认相机 vs 手动相机像素不同，非法参数拒绝。

M6bn 当前落地的 CTest：

- `graphics_api_camera_keys`：手动相机 0/30 关键帧，两帧像素不同。

M6bo 追加覆盖：

- `graphics_api_camera_keys` 增加 0/15/30 中点插值断言。

M6bp 追加覆盖：

- `graphics_api_camera_keys` 验证固定相机清除 key 后 frame 0/30 一致、且不再等于 key30。

M6bq 追加覆盖：

- `graphics_api_camera_keys` 比较线性/Bezier 曲线在 frame 15 的输出。

M6br 追加覆盖：

- `graphics_api_camera_keys` 对 position 通道应用 Bezier，比较线性/曲线中点。

M6bs 追加覆盖：

- `graphics_api_camera_keys` 对 fov 通道比较线性/曲线中点。

M6bu 追加覆盖：

- `graphics_api_camera_keys` 对 distance 通道比较线性/曲线中点。

M6bw 追加覆盖：

- `graphics_api_camera_keys` 对 rotation 通道比较线性/曲线中点。

M6by 追加覆盖：

- `graphics_api_camera_keys` 删除 frame 30 key 后回退到剩余 key。

M6bz 当前落地的 CTest：

- `graphics_api_pmm_accessory`：`bound-v2.pmm` 的 accessory 路径加载/渲染。

M6ca 追加覆盖：

- `graphics_api_pmm_accessory` 比较 accessory frame 0/10。

M6cb 当前落地的 CTest：

- `graphics_api_pmm_v1`：`ik-v1.pmm` + `articulated.pmd` 基础渲染。

M6cc 追加覆盖：

- `graphics_api_camera_manual` 比较 perspective 0/1。

M6cd 当前落地的覆盖：

- `graphics_api_pmm_v1` 改用 `bound-v1.pmm`，覆盖 v1 相机父表转换与 accessory。

M6ce 追加覆盖：

- `graphics_api_pmm_v1` 比较 frame 0/10。

M6cf 追加覆盖：

- `graphics_api_pmm_v1` 断言 camera parent 骨骼世界位置变化。

M6ci 追加覆盖：

- `graphics_api_pmm_v1` 断言最终相机 world 矩阵变化。

M6cg 追加覆盖：

- `graphics_api_camera` 验证相机 VMD 优先于手动 key/固定相机。

M6ch 追加覆盖：

- `graphics_api_errors` 增加空帧 Read/Release 与未知 scene 卸载。

M6cj 追加覆盖：

- `graphics_api_errors` 增加缺失/非法 PMM、相机 VMD、模型 VMD。

M6ck 追加覆盖：

- `graphics_api_pmm` 相机 frame 0/60 逐字段对照。

M6cl 追加覆盖：

- PMM 相机字段对照增加 perspective。

M6cn 追加覆盖：

- `graphics_api_pmm_accessory` 删除 accessory 文件后返回 `accessory_source_missing`。

M6co 追加覆盖：

- `graphics_api_pmm_accessory` 写入非法内容，断言解析错误非空。

M6cp 追加覆盖：

- `graphics_api_pmm_v1` 对照 Pose 相机 parent 字段与 camera key。

M6cq 追加覆盖：

- `graphics_api_pmm_v1` 遍历 sparse camera key 对照 parent 字段。

M6cr 追加覆盖：

- `graphics_api_pmm_v1` 验证 Seek(FrameCount) 越界。

M6cs 当前落地的 CTest：

- `graphics_api_camera_key_single`：单 key FrameCount/越界/出帧。

M6ct 追加覆盖：

- `graphics_api_camera_key_single` 用 CurrentCamera 验证单 key 字段夹取。

M6cu 追加覆盖：

- `graphics_api_pmm_v1` 用 CurrentCamera 对照 session 默认相机字段。

M6cv 当前落地的覆盖：

- `graphics_api_model_ab` 改为设备串行化，连续两次全量套件通过。

M6cw 当前落地的 CTest：

- `graphics_api_multiscene_stress`：双场景交替 6 帧/场景，帧登记清零。

M6cx 追加覆盖：

- `graphics_api_multiscene_stress` 断言 Vulkan peakAllocatedBytes > 0。

M6cy 追加覆盖：

- `graphics_api_multiscene_stress` 双场景不同相机，每帧输出不同。

M6cz 追加覆盖：

- `graphics_api_inflight` 断言 `Graphics::Stats().executions` 增加。

M6da 追加覆盖：

- `graphics_api_inflight` 断言 `compiledPasses` 增加。

M6db 追加覆盖：

- `graphics_api_pmm_v1` 对照 CurrentCamera 的 parentModel/parentBone。

M6dd 当前落地的覆盖：

- `graphics_api_camera_manual` 设置 parent 相机并回读 parent 字段。

M6de 当前落地的 CTest：

- `graphics_api_camera_parent`：父骨骼动作 frame 0/30，父相机输出不同。

M6df 追加覆盖：

- `graphics_api_camera_parent` 比较父相机与无父相机，frame 0/30 均不同。

M6dg 追加覆盖：

- `graphics_api_errors` 断言 `commandsRecorded` 增加。

M6dh 追加覆盖：

- `graphics_api_camera_keys` 删除 key 后 FrameCount 回退；固定相机后回到 0。

M6di 追加覆盖：

- `graphics_api_camera_keys` 断言 HasFrameRange true/false。

M6dj 追加覆盖：

- `graphics_api_pmm` 断言 PlaybackRange 有效。

M6dk 追加覆盖：

- `graphics_api_pmm` 设置 2/5 并读回，6/5 返回非法。

M6dl 追加覆盖：

- `graphics_api_pmm` 设置裁剪后 Seek 1/6 越界、2/5 允许。

M6dm 追加覆盖：

- `graphics_api_pmm` Advance 2→3→4→5 后 `playback_end_reached`。

M6dn 追加覆盖：

- `graphics_api_pmm` loop=true 时 5→2 回绕。

M6do 追加覆盖：

- `graphics_api_camera_key_single` 末尾 Advance 越界。

M6dp 追加覆盖：

- `graphics_api_camera_key_single` loop=true 时末尾 10→0 回绕。

M6dq 追加覆盖：

- `graphics_api_camera_key_single` 回绕后 Build/Read 成功。

M6dr 追加覆盖：

- `graphics_api_camera_key_single` loop 连续 20 次 Advance+Build。

M6ds 追加覆盖：

- `graphics_api_pmm` 30 FPS 下 AdvanceTime 推进 2 帧。

M6dt 追加覆盖：

- `graphics_api_pmm` 两次半帧累计推进 1 帧。

M6du 追加覆盖：

- `graphics_api_pmm` ResetPlaybackClock 后半帧重新计时。

M6dv 追加覆盖：

- `graphics_api_pmm` 显式 Seek 清空亚帧余数。

M6dw 追加覆盖：

- `graphics_api_camera_key_single` 独立模型设置裁剪返回 `graphics_scene_pmm_required`。

M6dx 追加覆盖：

- `graphics_api_camera_key_single` 独立模型设置 2/5 并 Advance 到 3。

M6dy 追加覆盖：

- `graphics_api_camera_key_single` 设置新裁剪后半帧重新计时。

M6dz 追加覆盖：

- `graphics_api_camera_key_single` 当前帧 0 设置 2/5 后夹到 2。

M6ea 追加覆盖：

- `graphics_api_permission` 禁止公共 Graphics 头引用内部 runtime/producer。

M6eb 追加覆盖：

- `graphics_api_pmm` AdvanceTime 从 4 跨 5 回绕到 2，最终 3。

M6ec 追加覆盖：

- `graphics_api_pmm` AdvanceTime 10 帧跨多次循环最终 4。

M6ed 追加覆盖：

- `graphics_api_pmm` 多次循环后 8 次 Advance+Build。

M6ee 追加覆盖：

- `graphics_api_pmm` 循环帧 Submit/Read 非空。

M6ef 追加覆盖：

- `graphics_api_pmm` 24 帧循环后 Live/Pending 不增加。

M6eg 追加覆盖：

- `graphics_api_pmm` 循环后 peak>0 且 current<=peak。

M6eh 追加覆盖：

- `graphics_api_permission` 编译公共 graphics.hpp 成功、内部 runtime 头失败。

M6ei 追加覆盖：

- `graphics_api_permission` 探测 5 个内部 graphics 头均不可达。

M6ej 追加覆盖：

- `graphics_api_camera_manual` ClearCameraOverride 后 CurrentCamera false。

M6ek 追加覆盖：

- `graphics_api_pmm_v1` 清除手动相机后恢复 session 相机。

M6el 追加覆盖：

- 清除后 position/rotation/distance/fov/perspective/parent 全字段一致。

M6em 当前落地的检查：

- CMake 配置期断言 Graphics 公共 include 不含 `code/src/`。

M6en 追加覆盖：

- `graphics_api_camera_key_single` 清除裁剪后 Seek 0 恢复。

M6eo 追加覆盖：

- `graphics_api_camera_key_single` 清除后 PlaybackRange false。

M6ep 追加覆盖：

- `graphics_api_pmm` 清除裁剪后 Seek 0 恢复。

M6eq 追加覆盖：

- `graphics_api_pmm` 清除后 PlaybackRange false。

M6er 追加覆盖：

- `graphics_api_pmm` 清除后重新设置 0/5 并读回。

M6es 追加覆盖：

- `graphics_api_pmm` SaveScene 后重载 PlaybackRange 仍为 0/5。

M6et 追加覆盖：

- `graphics_api_pmm` 两次 SaveScene 字节一致。

M6eu 追加覆盖：

- `graphics_api_camera_key_single` SaveScene 返回 `graphics_scene_pmm_required`。

M6ev 追加覆盖：

- `graphics_api_pmm` 缺失目录保存返回 `graphics_scene_save_open_failed`。

M6ew 追加覆盖：

- `graphics_api_pmm` 写 `/dev/full` 返回 `graphics_scene_save_failed`。

M6ex 追加覆盖：

- `graphics_api_pmm` SaveScene 重载后首帧字节一致。

M6ey 追加覆盖：

- `graphics_api_pmm` 保存后 frame 0..5 全帧字节一致；`/dev/full` 写入失败。

M6ez 追加覆盖：

- `graphics_api_pmm` 保存后 frame 0..10 全部一致。

M6fa 记录：

- PMM v1 `SaveScene` 探测失败，未纳入通过用例。

M6fb 追加覆盖：

- `graphics_api_pmm_v1` SaveScene 返回 `graphics_scene_save_unsupported_v1`。

M6fc 记录：

- 保存 PMM 在无显式 modelPath 时返回 `graphics_scene_assets_missing`，未纳入通过用例。

M6fd 追加覆盖：

- `graphics_api_pmm` 保存 PMM 无 modelPath 自包含加载并渲染非空。

M6fe 追加覆盖：

- self-contained PMM 模型路径先 CP932 解码；未新增非 ASCII fixture。

M6ff 记录：

- 非 ASCII PMM fixture 返回 `pmm-model-name-mismatch`，未纳入。

M6fg 当前落地的 CTest：

- `graphics_api_pmm_unicode`：CP932 `モデル.pmx` 自包含加载/渲染。

M6fh 追加覆盖：

- `graphics_api_pmm_unicode` 使用 `テクスチャ.bmp` 非 ASCII 纹理。

M6fi 追加覆盖：

- `graphics_api_pmm_unicode` 加载 `アクセサリ.x` accessory。

M6fj 追加覆盖：

- `graphics_api_pmm_unicode` accessory frame 0/10 不同。

M6fk 追加覆盖：

- `graphics_api_pmm_unicode` 保存/重载 `保存.pmm`。

M6fl 记录：

- Unicode 保存重载可渲染，但首帧不保证与原场景字节一致。

M6fm 记录：

- 显式 modelPath 重载仍不同，差异在保存内容。

M6fn 追加覆盖：

- `graphics_api_pmm_unicode` 两次 Unicode SaveScene 字节一致。

M6fo 追加覆盖：

- `graphics_api_pmm` AdvanceTime 负数/NaN 返回 `playback_time_invalid`。

M6fp 追加覆盖：

- `graphics_api_pmm` AdvanceTime(+∞) 返回 `playback_time_invalid`。

M6fq 追加覆盖：

- `graphics_api_pmm` AdvanceTime(1e12) 返回 `playback_time_too_long`。

M6fr 追加覆盖：

- `graphics_api_pmm` SetAdvanceFrameLimit(2) 后 3 帧返回 too_long。

M6fs 追加覆盖：

- `graphics_api_pmm` SetAdvanceFrameLimit(0) 保持原值。

M6ft 追加覆盖：

- `graphics_api_camera_key_single` 默认 AdvanceFrameLimit=1,000,000。

M6fu 追加覆盖：

- 测试引用 `kDefaultAdvanceFrameLimit` 常量。

M6fv 当前落地的 CTest：

- `graphics_api_command_snapshot`：Execute 后 Clear 仍提交旧快照。

M6fw 当前落地的复测：

- 完整 graphics 套件连续两轮均 44 通过、1 skip。

M6fx 追加覆盖：

- `graphics_api_multiscene_stress` 双场景 12 帧/场景。

M6fy 追加覆盖：

- `graphics_api_pmm_unicode` 自包含与显式 modelPath frame 0 一致。

M6fz 追加覆盖：

- Unicode 保存前后相机字段与 FrameCount 一致。

M6ga 追加覆盖：

- `graphics_api_pmm_unicode` 保存 `保存 场景.pmm`。

M6gb 追加覆盖：

- `graphics_api_pmm_unicode` 保存 `保存 (1) [a,b].pmm`。

M6gc 追加覆盖：

- `graphics_api_camera_manual` HasCameraOverride true/false。

M6gd 追加覆盖：

- fixed/key 相机查询组合。

M6ge 追加覆盖：

- fixed 后加 key，HasFixedCamera=false、HasCameraKeys=true。

M6gf 追加覆盖：

- 删除 key 后 fixed 相机恢复。

M6gg 追加覆盖：

- fixed 恢复后 frame 0 与固定相机帧一致。

M6gh 追加覆盖：

- fixed 恢复后 frame 0/10/20/30 一致。

M6gi 追加覆盖：

- fixed 恢复后 frame 0..30 逐帧一致。

M6gj 追加覆盖：

- `graphics_api_camera_keys` ClearCameraKeys 保留 fixed。

M6gk 追加覆盖：

- 第二次 ClearCameraKeys 返回 false。

M6gl 追加覆盖：

- `graphics_api_pmm` SaveScene("") 返回 open_failed。

M6gm 追加覆盖：

- SaveScene("") 返回 `graphics_scene_save_empty_path`。

M6gn 追加覆盖：

- SaveScene("/tmp") 返回 `graphics_scene_save_open_failed`。

M6go 追加覆盖：

- SaveScene 缺失目录/目录路径返回细分 reason。

M6gp 追加覆盖：

- SaveScene 到 `/sys` 返回 permission_denied/read_only。

M6gq 记录：

- Unicode SaveScene 输出与原始 PMM 字节一致；重载首帧差异源自动画场景顺序。

M6gr 当前落地的 CTest：

- `graphics_api_scene_order`：A→B→A 两次 A 帧一致。

M6gs 记录：

- accessory 后重新渲染原场景一致；差异集中在 accessory 之后 Load 保存场景。

M6gt 当前落地的 CTest：

- `graphics_api_load_order`：渲染 A/B 后再加载 C，C 与 A 一致。

M6gu 追加覆盖：

- `graphics_api_pmm_unicode` 在 accessory 之前保存/重载首帧一致。

M6gv 追加覆盖：

- `graphics_api_pmm_unicode` accessory 后原场景首帧不变。

M6gw 追加覆盖：

- `graphics_api_pmm` SetPlaybackRange(0,100) 夹到 0/10。

M6gx 追加覆盖：

- SetPlaybackRange(20,25) 返回 `playback_range_invalid`。

M6gy 追加覆盖：

- 单帧 5/5 区间 Seek 5 成功、Seek 4 越界。

M6gz 追加覆盖：

- 单帧区间 loop=false Advance 返回 `playback_end_reached`；loop=true 停留 5。

M6ha 追加覆盖：

- Unicode 保存前后 PlaybackRange/FrameCount 一致。

M6hb 追加覆盖：

- 设置 loop=true 保存/重载后 loop=false。

M6hc 追加覆盖：

- 设置 loop=true 保存/重载后 loop=true（持久化）。

M6hd 记录：

- loop 持久化；裁剪值持久化但加载后不自动强制。

M6he 追加覆盖：

- enforcePlaybackRange 加载后 Seek 6 越界、loop 5→0。

M6hg 当前落地的复测：

- 完整套件连续两轮均 46 通过、1 skip。

M6hh 追加覆盖：

- 原始 PMM enforcePlaybackRange 加载/Seek start。

M6hi 追加覆盖：

- enforce Seek end 成功、end+1 越界。

M6hj 追加覆盖：

- `graphics_api_pmm_v1` enforce start/end/end+1。

M6hk 追加覆盖：

- enforce 后 ClearPlaybackRange，Seek 0 恢复。

M7 stage 1 当前落地的 CTest：

- `graphics_api_scene_command_ab`：旧 SceneFrame 提交 vs 新 BuildCommandBuffer，frame 0..10 字节级一致。

M7 stage 1 追加覆盖：

- `graphics_api_pmm_command_ab`：PMM/accessory frame 0..10 新旧路径字节一致。
- `GraphicsHost::SubmitFrame` 走 CommandBuffer 后，既有 48 项 graphics 测试仍通过。
M7 权限迁移验证：

- `graphics_api_permission`：公共 `graphics.hpp` 可编译，内部 `graphics_runtime.hpp` 不可达。
- RHI 头已移入 `code/src/render/rhi/include/`，公共 include 不再包含 RHI。
- `graphics_api_permission` 额外探测 `rhi.hpp` / `rhi_scene_renderer.hpp` / `rhi_frame_passes.hpp` 不可达。
- 全量 52 项 graphics 测试：51 通过、1 个窗口测试 skip。

M7 stage 2 追加验证：

- `SceneFrame` 不再保存 native RenderFrame；
- `SceneFrameAccess::Get` 删除；
- `graphics_api_model_ab`、`graphics_api_scene_command_ab` 仍通过。

M7 stage 3 追加验证：

- `BuildCommandBuffer` 与 `SceneFrameAccess::Make` 都编译为 `FrameCommandStream + ResourceRegistry`；
- 删除 `AttachCompiledScene` / `CompiledSceneFrame` native 输入桥；
- 全部 scene/PMM/Unicode/multiscene 命令 A/B 通过；
- `model_ab` 仍以直接 RHI 为旧路径基准通过。

M7 stage 3b 追加验证：

- `graphics_api_scene_compiler`：program 共享同一资源表；
- 命令流声明 target；
- 全量 53 项 graphics 测试：52 通过、1 个窗口测试 skip。

M7 stage 3c 追加验证：

- `graphics_api_scene_compiler` 的 dead pass 断言；
- dead pass 在命令化前被删除。

M7 stage 3d 追加验证：

- `graphics_api_pmm_unicode` 覆盖 accessory-after-load：
  - 保存场景 baseline；
  - accessory 场景渲染；
  - 再加载保存场景首帧字节一致。

M7 stage 3e 追加验证：

- `graphics_api_scene_compiler`：
  - dead pass 删除；
  - 同 target/load/store 的连续 pass 合并；
  - draw 顺序保留。

M7 stage 3f 追加验证：

- `graphics_api_pmm_v1` 要求 v1 `SaveScene` 成功；
- v1 相机 parent 字段在保存校验时归零；
- v2/Unicode 保存回归继续通过。

动画 VMD A/B：

- `graphics_api_motion_command_ab`：
  - 模型 VMD frame 0 vs 30 必须改变 GPU readback；
  - 相机 VMD + 模型动画 frame 0/10/20/30 新旧入口字节一致。

M6bx 追加覆盖：

- `graphics_api_camera_keys` 对三轴 rotation 比较线性/曲线中点。

M6s 当前落地的 CTest：

- `graphics_api_scene_lifetime`：提交/回读后销毁 GraphicsScene，验证自动卸载、回读失败与幂等显式卸载。

M6u 当前落地的 CTest：

- `graphics_api_pmm`：Python fixture 生成 `v2.pmm` + `triangle.pmx`，经公共 GraphicsScene 加载 PMM、提交并回读首帧。

M6z 当前落地的覆盖：

- `graphics_api_pmm` 增加 frame 0/10 逐帧 A/B，`FrameCount` 由 PMM 键轨道最大帧计算。

M6ab 当前落地的覆盖：

- `graphics_api_pmm` 增加槽 1 VMD 轨道替换，frame 0/10 两帧 A/B。

M6ad 当前落地的覆盖：

- `graphics_api_pmm` 增加 PMM + 相机 VMD 轨道替换的加载/帧范围/首帧回读。

M6ae 当前落地的覆盖：

- `graphics_api_pmm` 相机子用例增加 frame 0/60 A/B。

M6aa 当前落地的 CTest：

- `graphics_api_ik`：`miku.pmx` 的 18 根 IK 骨骼目标位移，Seek 0/30 两帧回读不同。

M6af 当前落地的 CTest：

- `graphics_api_physics`：`sdef-physics-v2.pmm` + 双 `articulated.pmx`，物理关/开切换后继续出帧。

M6ag 当前落地的覆盖：

- `graphics_api_physics` 增加 frame 10 物理开/关同帧 A/B。

M6ah 当前落地的覆盖：

- `graphics_api_physics` 增加 frame 10 骨骼世界位置差异断言。

M6ay 当前落地的覆盖：

- `graphics_api_physics` 增加物理地面关/开切换。

M6ai 当前落地的 CTest：

- `graphics_api_material`：`miku.pmx` 的 21 个材质 Morph，Seek 0/30 两帧回读不同。

M6aj 当前落地的覆盖：

- `graphics_api_pmm` 增加 legacy `modelMotionPath` 对 PMM 槽 1 的 frame 0/10 A/B。

M6ak 当前落地的覆盖：

- `graphics_api_pmm` 的 legacy 入口增加 Morph `F` 轨道 frame 0/10 A/B。

M6al 当前落地的覆盖：

- `graphics_api_pmm` 的 legacy 入口增加显示轨道可见/隐藏 frame 0/10 A/B。

M6ax 当前落地的覆盖：

- `graphics_api_pmm` 增加 PMM FPS 60 成功、45 拒绝的断言。

M6am 当前落地的 CTest：

- `graphics_api_ik_toggle`：`articulated.pmx` 的 IK 链 `I` enabled 0/1，frame 0/10 回读不同。

M6ap 当前落地的覆盖：

- `graphics_api_ik_toggle` 同时运行独立模型与 PMM 场景的 IK enabled A/B。

M6aq 当前落地的 CTest：

- `graphics_api_ik_multi`：`miku.pmx` 18 条 IK 链目标位移 + 同帧 enabled on/off A/B。

M6ao 当前落地的覆盖：

- PMM 轨道去重/display 保留由现有 `graphics_api_pmm` 与 `graphics_api_ik_toggle` 回归覆盖。

M6v 当前落地的 CTest：

- `graphics_api_pmm_multi`：Python fixture 生成双模型 `multi.pmm`，按槽注入两个模型并回读首帧。

M6w 当前落地的覆盖：

- `graphics_api_pmm_multi` 改用显式 `GraphicsModelSlot`，验证槽 1/2 映射。

M6x 当前落地的覆盖：

- `graphics_api_pmm_multi` 使用不同模型（triangle/outline）填充槽 1/2，并对比单槽帧，验证第二槽参与渲染。

M6ac 当前落地的覆盖：

- `graphics_api_pmm_multi` 增加双槽 VMD 替换，frame 0/10 与无 VMD 帧对比。

M6y 当前落地的覆盖：

- `graphics_api_pmm` 增加 PMM + `modelMotions` 的显式拒绝断言。

M6r 当前落地的覆盖：

- `graphics_api_multiscene` 增加 `UnloadScene`、重复卸载、卸载后回读失败断言。

M6l 当前落地的 CTest：

- `graphics_api_camera_math`：VMD 两段相机键的独立 Bezier 求值与 PMM `EvaluatePmmCameraTrack` 逐通道数值对照；相机缺失时以 77 跳过。

M6m 当前落地的覆盖：

- `graphics_api_camera_math` 已扩到 VMD 全部连续键对（本机 269 键 / 117 可用键对），并修复 Bezier 恒等曲线误判。

M6n 当前落地的覆盖：

- `graphics_api_camera_math` 对全部可用键对分别跑 Seek/Playback，共 234 次数值对照。

M6j 当前落地的覆盖：

- `graphics_api_camera` 改用 VMD 四段 Bezier 逐通道插值；仍未做与 PMM evaluator 的逐通道数值对照。

M6b 当前落地的 CTest：

- `graphics_api_draw_ab`：公共 CommandBuffer/DrawMesh 编译路径与手写 RenderFrame 的 64×64 RGBA8 字节级 A/B；无 Vulkan 时以 77 跳过。

M6c 当前落地的 CTest：

- `graphics_api_advanced_ab`：索引 + 贴图 + 深度附件的公共编译路径与手写帧 64×64 RGBA8 字节级 A/B；无 Vulkan 时以 77 跳过。

M6d 当前落地的 CTest：

- `graphics_api_multipass_ab`：不透明 + 半透明双 Draw、深度附件、Blit 第二 Pass 的公共编译路径与手写帧字节级 A/B；无 Vulkan 时以 77 跳过。

M6e 当前落地的 CTest：

- `graphics_api_mrt_ab`：两个颜色附件 + 深度附件的公共 `SetRenderTargets` 清屏与手写帧字节级 A/B；MRT Draw 明确返回 `mrt_draw_not_supported`。

M6f 当前落地的 CTest：

- `graphics_api_srgb_ab`：sRGB 采样纹理 + 索引三角形，公共编译路径与手写帧 64×64 RGBA8 字节级 A/B；无 Vulkan 时以 77 跳过。

M6g 当前落地的 CTest：

- `graphics_api_mip_ab`：`GenerateLinear` 的 CPU mip 链 + mip Linear 采样，公共编译路径与手写多级纹理帧字节级 A/B；无 Vulkan 时以 77 跳过。

M6h 当前落地的覆盖：

- `graphics_api_internal` 增加 sRGB mip 线性空间单元测试（2×2 黑白 → 1×1 约 188）。



---

## 3. 单元/契约测试（L1/L2）

### 3.1 CommandBuffer

调度语义：`ExecuteCommandBuffer` 只复制命令到当前帧；`Submit` 统一校验/编译/提交。测试不要依赖"调用即执行"。

| ID | 用例 | 断言 |
| --- | --- | --- |
| GAPI-CB-001 | 录制顺序 | `SetTarget → DrawA → SetTarget → DrawB → Blit` 编译后顺序一致 |
| GAPI-CB-002 | `Clear()` | 命令数/大小为 0；名称保留；再次录制成功 |
| GAPI-CB-003 | 重复调度 | 同一缓冲区调度两次 → 帧内两份快照；输出与两次绘制一致 |
| GAPI-CB-004 | 调度后复用 | 调度后 `Clear()`/`Release()` 不影响已调度快照；再 `Get` 可复用 |
| GAPI-CB-005 | 无帧调度 | 未 `BeginFrame` 时 `ExecuteCommandBuffer` → `no_active_frame`，无提交 |
| GAPI-CB-006 | 失效/跨 context 句柄 | `Validate` 失败，reason 为 `invalid_resource`/`foreign_resource` |
| GAPI-CB-007 | 资源类型错误 | Texture 当 RenderTarget、Mesh 当 Texture → 失败 |
| GAPI-CB-008 | 目标不匹配 | 颜色/深度尺寸、采样数、格式不一致 → 失败 |
| GAPI-CB-009 | MRT 上限 | 超过 `limits.maxColorAttachments` → `too_many_color_attachments` |
| GAPI-CB-010 | Load 前未初始化 | 第二个 Pass Load 上一帧未写目标 → `load_before_write` |
| GAPI-CB-011 | Discard + Store | `Discard` load 且 `Store` → `undefined_attachment_store` |
| GAPI-CB-012 | 无目标绘制 | 无显式目标且帧无默认目标 → `no_active_target` |
| GAPI-CB-013 | Blit 自身 | src == dst → `invalid_blit`；不提交 |
| GAPI-CB-014 | Blit 目标副作用 | Blit 后 Draw 落到 dest；后续 SetTarget 恢复 |
| GAPI-CB-015 | 临时 RT 生命周期 | Get → 使用 → Release；Release 后再用 → `released_temporary` |
| GAPI-CB-016 | 临时 RT 自动释放 | Submit 结束仍未释放 → 资源表无残留；下一帧可复用 |
| GAPI-CB-017 | GenerateMips 非法 | 无 mip / 未初始化 → 失败；合法目标产生 mip |
| GAPI-CB-018 | CopyTexture 规则 | 格式/尺寸/MSAA 不匹配 → 失败；合法 RGBA8 拷贝逐字节；已由 `graphics_api_copy_texture` / `rhi_copy_texture` 覆盖 |
| GAPI-CB-019 | Fence 顺序 | Create → Wait；未完成时 Wait 超时；完成后成功 |
| GAPI-CB-020 | Async 白名单 | DrawMesh 进入 async → `unsupported_async_command`；允许集合通过 |
| GAPI-CB-021 | `sizeInBytes` | 录制增长；Clear 归零；估算与实际命令数一致 |
| GAPI-CB-022 | 不支持命令 | 未实现命令 → 记录期/Validate 明确失败，不产生部分提交 |
| GAPI-CB-023 | 预算 | 超过 draw/常量字节 → `draw_budget_exceeded`/`constant_budget_exceeded` |
| GAPI-CB-024 | 确定性 | 同一命令流重复编译，`CompiledFrame::hash` 一致 |
| GAPI-CB-025 | Submit 失败 | 整帧校验失败 → 无 GPU 提交、无 Present；旧帧不变 |
| GAPI-CB-026 | 立即版 | `ExecuteCommandBufferImmediate` 立即提交单缓冲区，不参与整帧建图 |
| GAPI-CB-027 | 多缓冲区顺序 | 调度 A → B → A；Submit 按 A/B/A 顺序执行 |
| GAPI-CB-028 | 帧边界 | Submit 后未重新 BeginFrame 的 Execute → `no_active_frame` |
| GAPI-CB-029 | 调度快照 | 调度后 Clear/改写原缓冲区，已调度帧不变 |
| GAPI-CB-030 | 帧内多次调度 | 同一缓冲区同一帧调度两次 → 两次绘制，顺序正确 |
| GAPI-CB-031 | 调度后销毁资源 | Schedule → Destroy(mesh) → Submit 失败 `invalid_resource`，无提交、无崩溃 |

### 3.2 CommandBufferPool

| ID | 用例 | 断言 |
| --- | --- | --- |
| POOL-001 | Get | 返回空、已 Clear、state=idle |
| POOL-002 | Release/Get 复用 | 指针/槽位复用；`reuses` 增加；无新分配 |
| POOL-003 | 调度后回收 | Execute 后立即 Release；Get 复用容器，不影响已调度帧 |
| POOL-004 | 重复释放 | 第二次 Release → `double_release`，不破坏池 |
| POOL-005 | 跨 context 释放 | 拒绝并保留原 context 所有权 |
| POOL-006 | 池上限 | 达到上限 → `nullptr`/`pool_exhausted`，统计可见 |
| POOL-007 | 统计 | gets/releases/reuses/allocations/waits/inFlight 与操作数一致 |
| POOL-008 | 线程隔离 | 两个渲染线程各自 Get/Release，不共享槽位 |

### 3.3 SystemInfo

| ID | 用例 | 断言 |
| --- | --- | --- |
| SI-001 | 快照一致性 | `deviceType`、`maxColorAttachments`、`maxDrawsPerFrame` 与 Null 设备一致 |
| SI-002 | 格式 × 用途 | 同一格式 render/sample/blend/readback 分别正确 |
| SI-003 | MSAA | `QueryMsaaSamples` 与 `FormatFeatures.sampleCounts` 位掩码一致 |
| SI-004 | 未知值 | 未实现能力返回 false/0/`known=false`，不伪装支持 |
| SI-005 | 设备替换 | `epoch+1`；旧快照失效；新快照重新查询 |
| SI-006 | 无 context | 返回保守默认值；查询不崩溃、不创建设备 |
| SI-007 | 查询无副作用 | 连续查询不改变设备/资源/统计 |
| SI-008 | 约定字段 | `usesReversedZBuffer`/`graphicsUvStartsAtTop`/`usesLoadStoreActions` 与后端约定一致 |

### 3.4 权限/构建（L0）

| ID | 用例 | 断言 |
| --- | --- | --- |
| PERM-001 | 公共头自包含 | 只给公共 include 路径，`graphics.hpp` 可编译 |
| PERM-002 | 负向 include | 只给公共 include 路径时 include `rhi.hpp` **必须失败** |
| PERM-003 | 公共符号扫描 | 公共头无 `rhi::`、`Device`、`Swapchain`、`CompletionToken` |
| PERM-004 | 应用源码扫描 | `code/src/render` 之外无 `rhi*.hpp` include（M7 起） |
| PERM-005 | 链接边界 | 应用目标不链接 `mikudancestudio_rhi`/后端库 |
| PERM-006 | 诊断隔离 | `mikudancestudio_graphics_diagnostics` 不被产品目标链接 |
| PERM-007 | 运行时句柄 | 伪造/跨 context/过期句柄被拒绝 |
| PERM-008 | 头文件依赖 | 公共头的 include 图不含原生 API 头 |

### 3.5 FrameCompiler / RenderGraph（L2）

| ID | 用例 | 断言 |
| --- | --- | --- |
| GRAPH-001 | 恒等 lowering | 命令流 → 预期 `RenderFrame` 的 targets/passes/draws |
| GRAPH-002 | Pass 推断 | 目标切换、Blit、Copy、Mips 各自成 Pass |
| GRAPH-003 | Draw 顺序 | 同一目标内 draw 顺序不变 |
| GRAPH-004 | 采样依赖 | 上一 Pass 输出作为 sampled 时显式声明 |
| GRAPH-005 | Feedback | 同 Pass 写+读 → `attachment_feedback` |
| GRAPH-006 | 临时资源 | 生命周期正确；未释放资源在执行末尾回收 |
| GRAPH-007 | MSAA | `ApplyFrameMultisampling` 等价；resolve 身份正确 |
| GRAPH-008 | 历史 | `FrameTarget.history` 初始化/跨帧语义保持 |
| GRAPH-009 | finalColor | 显式选择；未初始化/不可 CopySource → 失败 |
| GRAPH-010 | 死代码消除（M6） | 未被消费的 Pass/资源被删除；输出不变 |
| GRAPH-011 | Pass 合并（M6） | 可合并 Pass 合并；像素逐字节不变；Pass 数下降 |
| GRAPH-012 | 别名/load-store 规划（M6） | 生命周期不重叠的临时目标有别名候选统计；Store 裁剪后像素不变 |
| GRAPH-013 | Hash/缓存 | 同一输入 → 同一 hash；不同输入 → 不同 hash |
| GRAPH-014 | 预算 | 超过 target/pass/draw 上限 → 提交前失败 |

> GRAPH-010..011 已由 `rhi_render_graph` 覆盖；GRAPH-012 的目标生命周期与别名候选
> 已有统计，但尚未把两个目标身份重写成同一原生分配。关闭 `FrameGraphOptions`
> 对应开关时仍走 GRAPH-001..009 的顺序路径。

> 2026-12-05：公共作者层由 `graphics_render_graph_test` 覆盖（图级 culling/生命周期/
> transient/别名/MSAA/final output/错误路径）；`graphics_shader_program_test` 覆盖
> 自定义 Program、RenderTarget 采样、常量、MRT，以及 Vulkan 上的像素验证。
> 公共图在 lowering 后仍走 `CompileRenderGraph`，因此 GRAPH-010..012 的 IR 规则同样生效。
>
> Phase 4 compute：`graphics_compute_test` 在 Vulkan 上通过 storage buffer + compute
> dispatch 写入 64 个已知值并经 `ReadBuffer` 回读，验证多 storage buffer + constant
> buffer + `WriteBuffer` 重派发、immutable RGBA8 纹理采样 + sampler、storage texture/UAV
> 写入与回读，以及 RenderGraph compute pass；可用第二队列时验证
> `DispatchComputeAsync` + `ComputeFence`，验证 compute 等待图形 fence，以及图形提交
> 通过 `ComputeFence` 在 GPU 上等待 compute timeline；`rhi_compute_contract_test` 覆盖 Null 的
> 命令/资源契约；`graphics_null_smoke_test` 覆盖公共 `GraphicsHost(Null)` 的 RenderGraph
> clear 与同步/异步 compute；`graphics_phase4_capability_test` 验证 async 边界；
> `graphics_compute_test` 覆盖 graph buffer 句柄、图拥有 transient buffer、RenderGraph
> 异步 compute fence、同图异步→同步 compute 顺序，以及 host 提交时的自动 GPU 等待；
> `graphics_render_graph_test` 覆盖 `nativePassBatching` 的 Pass 边界削减、显式
> `AddBarrier`/`AddDepthBarrier` 边界（深度路径含提交与像素验证）和 RenderFunc
> 默认禁止合并。真正的 Vulkan subpass 仍未覆盖。

### 3.6 URP 调度契约（SCHED）

| ID | 用例 | 断言 |
| --- | --- | --- |
| SCHED-001 | 帧内调度 | `BeginFrame` → 调度两个缓冲区 → `Submit`，按调度顺序执行一次 |
| SCHED-002 | 重复 Submit | 同一帧第二次 `Submit` → `frame_already_submitted`，无第二次 GPU 提交 |
| SCHED-003 | 空帧 | 只 `BeginFrame`/`Submit`，执行 clear-only 帧，不崩溃 |
| SCHED-004 | 立即版隔离 | `ExecuteCommandBufferImmediate` 不需要帧，不进入下一帧的图 |
| SCHED-005 | 帧后调度 | `Submit` 后未重新 `BeginFrame` → `no_active_frame` |
| SCHED-006 | 默认目标 | 命令未显式设目标时使用 `BeginFrame` 的 defaultTarget；无默认目标则失败 |


---

## 4. GPU/集成测试（L3/L4）

### 4.1 后端矩阵

| 后端 | 变体 | 必过量 |
| --- | --- | --- |
| Null | — | 全部 L1/L2 |
| DX11 | 硬件、WARP | 清屏、三角形、纹理、MSAA、后处理、覆盖层 |
| DX12 | 硬件、WARP、debug layer | 同上 + descriptor/barrier 校验 |
| Vulkan | 硬件、lavapipe、validation | 同上 + synchronization validation |
| Metal | 原生 | 同上（按现有 CI 范围） |
| DX9 | 仅兼容/诊断 | 不纳入新 API 主路径；A/B 仅作参照 |

### 4.2 场景

| ID | 场景 | 关注点 |
| --- | --- | --- |
| GAPI-GPU-001 | 纯清屏 | 目标/颜色/深度 clear、无残留 |
| GAPI-GPU-002 | 单三角形 | 顶点布局、视口、深度/混合 |
| GAPI-GPU-003 | 纹理四边形 | UV、采样器、sRGB、alpha |
| GAPI-GPU-004 | 两 Pass 链 | SetTarget/Pass 推断、采样依赖 |
| GAPI-GPU-005 | 全屏后处理 | Blit/材质、load/store、finalColor |
| GAPI-GPU-006 | 覆盖层 | 屏幕空间布局、混合、深度关闭 |
| GAPI-GPU-007 | MSAA | 4/8 采样、resolve、重复执行 |
| GAPI-GPU-008 | MRT/HDR | 4 附件、RGBA16F、混合 |
| GAPI-GPU-009 | 自阴影 + 主场景 | R32F、深度、采样、Pass 顺序 |
| GAPI-GPU-010 | screen.bmp 历史 | 双缓冲、帧间依赖、Commit 时机 |
| GAPI-GPU-011 | 动态几何 | 版本更新、缓冲复用、池上限 |
| GAPI-GPU-012 | 缩放/零尺寸 | Resize、暂停、恢复、旧帧失效 |
| GAPI-GPU-013 | 设备替换 | 旧句柄失效、CPU 重传、fence |
| GAPI-GPU-014 | 真实 PMD/PMX/PMM | 导入、材质、描边、物理/姿态 |
| GAPI-GPU-015 | MME 可移植子集 | material-v1/post-v1/MRT；不支持回退 |

### 4.3 断言

- 像素：RGBA8 逐字节；R32F/RGBA16F 按已有容差规则；深度按 `1e-6` 或现有门禁。
- 状态：目标尺寸/格式/采样数、draw/pass 数、finalColor 哈希。
- 生命周期：300 帧后资源数/池数稳定；无句柄泄漏；fence 全部完成。
- 失败：非法命令不产生提交；旧 `PreparedFrame`/旧句柄被拒绝。

---

## 5. A/B 测试

### 5.1 基线（baseline）与候选（candidate）

- **Baseline**：当前生产路径——`SceneFrameProducer`/`EditorSceneProducer` → `RenderFrame` → `ScenePreviewController` → `SceneRenderer`。
- **Candidate**：新路径——`CommandBuffer`（调度快照）→ `FrameCompiler`（M2 恒等）→ `RenderFrame` → 同一 `SceneRenderer` → 同一后端。
- **单一变量**：除录制/编译层外，CPU 场景、draw 列表、资源版本、目标尺寸、后端、驱动、帧号完全一致。
  0. **夹具**：创建两个独立的 offscreen 上下文（baseline 直接走现有 `RenderFrame`，candidate 走 `Graphics`），共享同一份 CPU 场景/资源字节；各自读回 RGBA8/D24S8 后比较。
- **两种模式**：
  1. **同帧双目标**（首选，L3/L4）：同一 CPU 帧分别执行 baseline 与 candidate 到两个离屏目标，读回比较；避免帧间动画/物理变化。
  2. **配对运行**（性能，L5）：两个进程/上下文各跑一次，输入固定；用于 GPU 时间与 CPU 时间，避免同帧缓存互相污染。

### 5.2 场景矩阵

| 维度 | 取值 |
| --- | --- |
| 后端 | Null、DX11 HW/WARP、DX12 HW/WARP/debug、Vulkan HW/lavapipe、Metal |
| 场景 | 空帧、PMD、PMX、自阴影、后处理、screen.bmp、MME material/post/MRT、覆盖层 |
| 分辨率 | 640×480、1280×720、1920×1080、非 16:9 |
| 生命周期 | 首帧、重复帧、300 帧、resize、零尺寸、设备替换 |
| 优化 | `optimize=false`（M2–M5）、`optimize=true`（M6） |
| 采样 | 1x、4x、8x（按后端支持） |

### 5.3 指标

| 类别 | 指标 | 采集方式 |
| --- | --- | --- |
| 正确性 | RGBA8/深度逐字节差异、像素差计数、finalColor 哈希 | `ReadTarget`/离屏回读 |
| 结构 | draw 数、pass 数、barrier 数、resolve 数 | `SceneRendererStats` + 编译器统计 |
| CPU | prepare/compile/submit ms、池 get/release、分配次数 | `std::chrono` + 自定义计数器 |
| GPU | 帧时间/Pass 时间（可用时） | 后端 timestamp（DX11/DX12/Vulkan） |
| 内存 | 临时目标字节、缓冲/纹理驻留、池字节 | 资源表/统计 |
| 稳定性 | 300 帧资源增长、fence 积压、池等待 | 统计快照 |

### 5.4 验收阈值

**正确性（硬门禁）**：

- 所有确定性场景：RGBA8/深度逐字节一致；像素差 = 0。
- 浮点目标：按现有文档记录的容差（如 RGBA16F 1 ULP）单独判定，不允许全局放宽。
- 不允许"多一帧/少一帧"或额外 Present；帧计数必须一致。
- 不允许资源泄漏：300 帧后驻留资源/池字节回到稳态。

**性能（软门禁，先测量后定阈值）**：

- M2/M3：候选路径 CPU P50 不超过 baseline 的 **+3%**，P95 不超过 **+5%**；若超出，先用编译缓存/池化修正，不能直接放宽。
- M6：优化开 vs 优化关，像素一致；CPU/GPU 不得比 M5 基线退化超过 **2%**；优化应至少在一个场景显示 pass/barrier/临时内存下降。
- 所有阈值以同机、同驱动、同分辨率、预热 3 帧、采样 ≥30 帧为准；报告 P50/P95/最大值与方差。
- 阈值不是承诺；首次测量后若方差大于阈值，先改测量方法（更多样本、隔离进程），再改阈值并在文档记录。

### 5.5 报告格式

每次 A/B 输出：

```json
{
  "milestone": "M2",
  "backend": "dx11",
  "driver": "...",
  "scene": "pmx_self_shadow",
  "resolution": [1280, 720],
  "baseline": {"hash": "...", "draws": 123, "passes": 5, "cpu_p50_ms": 1.23},
  "candidate": {"hash": "...", "draws": 123, "passes": 5, "cpu_p50_ms": 1.27},
  "pixel_diff": 0,
  "result": "pass"
}
```

图像/哈希/CSV 存入 `docs/evidence/` 或构建目录，不把大图提交进仓库。

---

## 6. CI 与运行策略

| 标签/目标 | 内容 | 触发 |
| --- | --- | --- |
| `gapi_contract` | L0/L1/L2，Null/无窗口 | 每次提交 |
| `gapi_gpu` | DX11/DX12 WARP、Vulkan lavapipe；可选硬件 | 每次提交/夜间 |
| `gapi_metal` | 原生 Metal | macOS CI/手动 |
| `gapi_ab` | 真实 PMD/PMX/PMM A/B | 配置素材后运行；未配置返回 77 |
| `gapi_perf` | L5 性能 | 夜间/手动，不作为普通提交门禁 |

规则：

- 设备不可用返回 77 只表示"未运行"，**不能算通过**；报告里单列 skip。
- 原生 validation layer/debug layer 失败必须单列，不能被"像素通过"覆盖。
- A/B 失败保留最小复现（命令流 dump + 资源描述 + 目标哈希）。
- 每个里程碑的 A/B 结果写入对应文档，附环境与日期。

---

## 7. 退出标准（Definition of Done）

一个阶段完成，必须同时满足：

1. 该阶段所有必过测试在目标平台通过（或明确记录未运行原因）。
2. A/B 硬门禁通过：像素/深度/帧计数/资源稳态。
3. 公共头/权限测试通过（M1 起每阶段都跑）。
4. 默认路径行为不变；新路径可一键关闭。
5. 文档更新：API 语义、已知限制、A/B 结果、回滚方法。
6. 没有新增 RHI 类型泄漏到应用层；没有新增隐式降级。

---

## 8. 风险与应对

| 风险 | 测试应对 |
| --- | --- |
| 录制/编译开销 | 池化、编译缓存；L5 性能门禁 |
| 调度/复用 | GAPI-CB-003..005、POOL-003 |
| 图优化改变像素 | GRAPH-010..012 + 逐字节 A/B；`FrameGraphOptions` 分项开关 |
| 设备替换/句柄失效 | GAPI-GPU-013、PERM-007 |
| MSAA/历史边界 | GAPI-GPU-007/010、GRAPH-007/008 |
| MME 回退 | GAPI-GPU-015；失败不进入新路径 |
| 权限回退 | PERM-001..008；M7 前逐步收紧 |
| 测试不稳定 | 固定种子/固定 CPU 输入；同帧双目标优先；skip 单列 |
