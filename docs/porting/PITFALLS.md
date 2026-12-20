# 踩坑与排障记录

本文件只收录**可复用、可复现**的踩坑结论；一次性失败、完整验收数据和逐像素证据仍留在对应阶段记录和 `docs/evidence/`。每条按“现象 → 根因 → 判断 → 处理 → 证据 → 适用范围”组织。

> 本机视觉回归（Xwayland/RADV 截图、PMM 与相机键、判读标准）见
> [本机视觉回归必读](../process/LOCAL_VISUAL_REGRESSION.md)。

## 1. Linux Qt 视口全黑：先查设备和 DRI3，不要先改渲染代码

**现象**

Qt 编辑器主界面正常，只有 3D 视口全黑；底部状态栏可能出现：

```text
vulkan_1_3_features_unavailable: [lvmpipe (LLVM 21.1.8, 256 bits)
                                  Vulkan 1.4 type=4 driver-or-api-mismatch]
```

**根因**

不是 PMM/模型加载失败，也不是 Linux 没有 Vulkan，而是当前进程拿不到能用于该窗口呈现的 Vulkan 设备：

- `bwrap --dev /dev` 会重建最小 `/dev`，里面没有 `/dev/dri`，只能枚举到 lavapipe；
- Xvfb 没有 DRI3，真实 GPU 即使被枚举到，也无法通过 `vkGetPhysicalDeviceSurfaceSupportKHR` 的呈现队列检查；
- lavapipe 是 CPU 设备（`VK_PHYSICAL_DEVICE_TYPE_CPU`），硬件选择器会拒绝它；
- 没有 device/swapchain 时 `Viewport::Render` 在 `controller_.Open` 就失败，连 `PresentError` 都没有设备可用，原生子窗口保持全黑。错误原因只在状态栏，`app.log` 可能为空。

**判断**

```bash
ls -l /dev/dri/
env | grep -E 'MDS_GPU|VK_'
xdpyinfo | grep -w DRI3
```

再用同一环境跑离屏 CLI，确认是环境问题还是渲染代码问题：

```bash
source .toolchain/env.sh
./build/cpu/mds_render_cli \
  --input tests/data/p4_composite/scene.pmx --assets res/assets \
  --output /tmp/hw --backend vulkan --driver hardware \
  --frames 2 --width 320 --height 240
```

**处理**

- 在真实桌面会话中运行，确保有 `/dev/dri/renderD128` 和 DRI3；
- 不要把 `MDS_GPU_DRIVER=software`、`VK_ICD_FILENAMES=...lvp_icd.json` 等遗留到硬件路径；
- 必须用沙箱时至少 `--dev-bind /dev /dev`，不要用 `--dev /dev`；
- SSH/systemd/沙箱缺少 render ACL 时，把用户加入 `render,video` 组后重新登录；
- Xvfb 上硬件 Vulkan 不可用，这是 X server 没有 DRI3 的限制；无头截图走 `MDS_SHOT_MODE=xvfb` 的软件路径。

**边界**

`LIBGL_ALWAYS_SOFTWARE=1` 只影响 OpenGL，不会让 Vulkan 退回 lavapipe；`MDS_GPU_DRIVER=software` 也不是本项目自研的 CPU 渲染路径，而是图形 API 自带的软件设备。详见 [Linux Vulkan 黑屏排查](../platforms/LINUX_VULKAN_BLACK_VIEWPORT.md)。

## 2. Vulkan/RADV 没有 D24S8：FX 深度附件要用协商格式

**现象**

Ray-MMD 场景在 Vulkan 上还没提交任何 pass 就失败：

```text
vulkan adapter: AMD Radeon Graphics (RADV RENOIR)
render_texture_format_not_supported
```

**根因**

FX 深度附件请求的是 exact `TextureFormat::Depth24Stencil8`。在 RADV/Mesa 26.0.8 上：

```text
VK_FORMAT_D24_UNORM_S8_UINT optimalTilingFeatures = 0
VK_FORMAT_D32_SFLOAT_S8_UINT 支持的深度附件格式
```

Vulkan 中 D24S8 是**可选**格式，不能假定所有驱动都支持。RHI 本身已经为附件专用的 `DepthStencil` 协商了 `attachmentDepthFormat`，但 `SceneEffects` 之前只对 Metal 使用协商格式，对 Vulkan 仍硬编码 exact D24S8。

**判断**

在失败目标上打印格式、用途、mips/samples 和 `render/sampled/readback` 能力；本次定位到 `fmt=Depth24Stencil8, access=DepthStencilAttachment, render=0`。也可以直接用 `vkGetPhysicalDeviceFormatProperties` 查 `optimalTilingFeatures`。

**处理**

深度格式策略集中到 `FxDepthFormat()`：

```cpp
rhi::TextureFormat FxDepthFormat(rhi::Backend backend) {
    return backend == rhi::Backend::Metal || backend == rhi::Backend::Vulkan
               ? rhi::TextureFormat::DepthStencil
               : rhi::TextureFormat::Depth24Stencil8;
}
```

- Vulkan/Metal：用附件专用的协商深度格式；
- D3D（含 D3D9/D3D11/D3D12）和 Null：保留 exact D24S8；
- 不要通过放宽 `FormatFeatures` 或伪造 D24S8 能力来“修”这个问题。

**证据**

- 修复提交：`18bb018`
- 回归测试：`5fd4adf`，测试名 `mme_fx_depth_format`
- 临时改回旧行为时测试失败：`Vulkan: expected 4, got 1`；恢复后通过
- 实机：AMD RADV RENOIR 上 `mme_ray_scene_test` 的 front/orbit 点光开关、motion、22 帧远距扫描通过

**边界**

这次 Ray 实机用的是生成 PMX fixture（单个三角形），没有 Sour Miku，也没有 DX9 A/B；它证明的是执行链路和深度格式协商，不是完整 Ray-MMD 视觉等价。D3D11/DX12 路径保持 D24S8，本次未在 Windows 上复验。

## 3. Qt 媒体容器的时长/帧率头不可信

**现象**

导出的 Matroska/PCM 一秒片段被声明成 **1.783 秒**；AVI/MJPEG 的帧率头出现**十倍**错误；Qt 的 QuickTime 选项实际映射到 MP4。

**根因**

Qt 6.8 的写入器在这些容器/编解码组合上会生成错误的时长或帧率元数据；这是容器层问题，不是场景时间或编码帧数算错。

**处理**

- 只开放经过实际封装时长检查的容器；
- 首批只承诺 MP4 的 MPEG-4/AAC 和 MJPEG/PCM（`ipcm`）两档；
- 不把 QuickTime 命名为 MOV，不在成品文件上事后修补元数据；
- 每个档位都核对实际编码器、标称帧率、容器总时长和解码内容；PCM 样本数要精确；
- 六小时时长/任意实体音频设备的墙钟资格仍单独验收，不能用逻辑消费代替。

**证据**

[CROSS_PLATFORM_P6.md](../platforms/CROSS_PLATFORM_P6.md) 的 P6.1/P6.3 记录；首批能力范围只到明确的 SDR 子集。

## 4. FX9/Ray 的部分 `static` 不是编译期常量：必须按 draw 参数求值

**现象**

严格源码导入在 Ray 根效果上失败：

```text
MME_legacy_static_initializer at ray.fx:61, mSSAOScale
```

实例初始化随后报告：

```text
MME_runtime/mSSAOScale/default_reference_or_function
```

下一个是依赖视口宽高比的 `BloomScale`。此外，测试配置中 18 个 sampler 声明带有执行 profile 之外的状态（例如 `Gbuffer1Map` 的 min/mag `NONE`、`BloomSamp1st` 的 black border），测试配置里单 pass 最多 13 个原生像素采样绑定。

**根因**

- FX9 的非 const `static` 初始化器可以依赖**当前 draw 的实时 controller 值**（`mSSAOScale`、`BloomScale` 等），不是源码里的常量；
- sampler 的 min/mag/mip、border、compile arguments 可以是 pass 级甚至 pass 内特化的，不能按全局声明一把抓；
- FX9 preshader 的 multiply-add 顺序、D3DX 相机逆矩阵/Direction 舍入会进入最终像素；只替换一个矩阵求逆 helper 可能让差异更大（实测 lit D3D outlier 从 74 增到 90）。

**处理**

- 从当前 draw 的参数快照求值 shader-private 初始化器，再写入编译后的常量块；不要要求调用方把它们改成全局参数；
- 视口相关 `static const`（如 `BloomScale`）交给 shader 编译/特化阶段；
- 按实际 use 做 pass-local sampler 分配和 compile-argument 特化，保留 16 槽布局和 13 个同时绑定的上限；
- 数值诊断要逐层比较 native register bytes、插值方向和投影 XY，不能只看最终图；
- 目标格式（A8/L8/R32F）和通道语义按 DX9 实测建模，不要用 RGBA8 近似。

**证据**

[RHI_MME_RAY_MATERIAL.md](../rhi/RHI_MME_RAY_MATERIAL.md) 的 “Controller-derived shader initializers”“Viewport constants and target declarations”“Root rendering with generated inputs”和预 shading/preshader 章节；`ray.fx` SHA-256 为 `602f106f...1408b4`，与 Windows 记录一致。

**边界**

以上结论来自已测的 Ray 配置和公开 fixture，不代表任意 FX9、任意 Ray 场景或所有平台都已通过。Metal 实机、完整角色资产和严格 DX9 全帧 A/B 仍需单独验收；Qt 编辑器在 Windows 仍有同帧 DX9 回退，macOS/Linux 没有等价回退。

## 5. 视口全白但状态栏无错误：先区分相机绑定模型的相机键表示

**现象**

编辑器主界面和时间轴正常，3D 视口纯白（或只剩中心一个像素/一条细线），没有
地面网格也没有模型；`software`（lavapipe）和 `hardware`（RADV）结果相同，
`app.log` 为空，状态栏没有任何后端错误。相机面板的“距离”显示 `0.00` 或空白，
“跟随骨骼”一栏显示已绑定。

**根因**

PMM 相机键的 `parentModel >= 0` 表示相机绑定到模型骨骼。绑定态下 MMD（以及本
项目按原机码移植的 `SetupFrameWorldTransform`）把相机键的 `position` 当作视图
偏移：`ViewOffsetX/Y = position.x/y`、`CameraDistance = position.z`；键里的
`distance` 字段在绑定态**不参与视图**。如果场景生成器按未绑定写法只设置
`eye`（环绕中心）和 `distance`，再把 `parentModel` 设成 0，`position.z` 通常还是
0，绑定态的有效距离就是 0：相机落在骨骼/模型内部，画面全白。这是 CPU 侧相机
数据，两个后端会得到同样的空白，所以**不是 software/hardware 或 RHI 问题**。

编辑器相机面板在绑定态把 Z 显示为 `-position.z`、把距离固定显示为 0，正好对应
这个表示。

代码路径：`src/render/debug_geometry.cpp` 的 `SetupFrameWorldTransform`（原机码
移植，绑定态覆盖 `ViewOffsetX/Y`、`CameraDistance`）；Qt 侧对应
`src/render/scene_frame_producer.cpp` 的 `Camera()`；面板显示镜像在
`src/frontend_qt/editor_window.cpp`，编辑镜像在 `src/frontend_qt/editor_input.cpp`。

**判断**

- 相机面板：绑定态“距离”是 0/空白、Z 是 0；
- 用 `PmmSceneDocument` 读 `cameraKeys.dense[0]`，确认
  `parentModel >= 0 && eye[2] == 0`；
- 把同一 PMM 的 `parentModel`/`parentBone` 改回 `-1` 再打开，若网格和模型立刻
  恢复，就是本条；若仍然全白，再按第 1 条查设备；
- 对照场景：`parentModel=0`、`parentBone=0`、`eye={0,10,-45}`、`distance=0`，
  在 software/hardware 下都应正常出图。

**处理**

- 截图/测试场景优先用未绑定相机：`parentModel=parentBone=-1`、
  `eye={0,10,0}`、`distance=-45`（负值），并 `SelectModel(255)`；
- 确实要绑定相机时按绑定态写 `eye[2]`（相机面板 Z 的相反数，例如
  `eye={0,10,-45}`），把 `distance` 置 0；不要把未绑定态的 `distance` 直接留给
  绑定态；
- 不要让生成工具里“默认 0”的 `parentModel` 混进可打开的场景；生成 PMM 后至少
  核对一次首帧相机面板/视口；
- 目前相机面板的父级下拉框只改 `parentModel`/`parentBone`，不会把当前
  `distance` 搬进 `eye[2]`。从普通的未绑定相机（`eye[2]=0`、`distance=-45`）
  直接绑定模型后，绑定态相机位置变成骨骼 + `(0,10,0)`，视口会白屏。绑定后请在
  绑定态 Z 栏输入距离（会写入 `eye[2]`），或先把 `distance` 加到 `eye[2]` 再
  绑定；解绑本身通常不会白屏，因为绑定态的位置已经带有 Z 偏移。

**证据**

`out/evidence/ui-launch/camera-attach-2026-12-05/`（同一个 `miku.pmx`，同一未绑定
相机，只改 `parentModel` 和 `eye[2]`）：

- `unparented-software-1024x768.png`：`parent=-1`，正常显示模型与网格；
- `attached-mirrored-software-1024x768.png`、
  `attached-mirrored-hardware-1049x793.png`：`parent=0, eye.z=-45, distance=0`，
  两个后端都正常出图；
- `attached-zero-distance-software-1024x768.png`、
  `attached-zero-distance-hardware-1049x793.png`：`parent=0, eye.z=0,
  distance=-45`，两个后端都只剩空白/细线；
- `hardware-on-xvfb-no-dri3-1600x980.png` 是另一类黑屏（状态栏
  `graphics/present queue required`），不要和本条混淆。

**边界**

本机 Xvfb 没有 DRI3，hardware 在 Xvfb 上本来就无法 present；Xvfb 的 software 能
出图只说明交互视口链路可用，不能作为硬件像素基线。绑定相机的像素是否与
MikuMikuDance 原生完全等价，仍需独立的实机 A/B。

## 6. 其他已有记录

这些主题已经有专门文档，复用前先看最新章节，不要直接套用旧结论：

| 主题 | 入口 |
|---|---|
| CI 缓存、DXC 下载、历史红灯 | [CI_STATUS.md](../process/CI_STATUS.md) |
| 原生 EDIT/IME/多行、字体裁切、混合 DPI | [P4_PMM_COMPATIBILITY.md](../platforms/P4_PMM_COMPATIBILITY.md)、[P4_EDIT_CLIENT_PARITY.md](../platforms/P4_EDIT_CLIENT_PARITY.md)、[P4_SHOWN_UI_QUALIFICATION.md](../platforms/P4_SHOWN_UI_QUALIFICATION.md) |
| x87/D3DX 舍入、结构布局、Kinect/OpenNI | [X64_RECONSTRUCTION.md](X64_RECONSTRUCTION.md)、[PORTING_STATUS.md](PORTING_STATUS.md) |
| RHI 数值差异与后端契约 | [RHI_ARCHITECTURE.md](../architecture/RHI_ARCHITECTURE.md)、[RHI_FEATURE_SUPPORT.md](../rhi/RHI_FEATURE_SUPPORT.md) 及各 `RHI_*.md` |
| 发布签名、dSYM、便携包重定位 | [RELEASES.md](../process/RELEASES.md)、[DISTRIBUTION.md](../process/DISTRIBUTION.md) |
| 手动诊断工具 | [tools/README.md](../../code/tools/README.md) |

维护规则：新增踩坑条目必须能给出复现条件、判断依据和适用范围；一次性失败留在阶段记录或 Git 历史，不把单次环境异常写成通用结论。

## 7. Lavapipe ray query: the same scene randomly misses all geometry

**Symptom**

The multi-bounce path tracer (RayTracedPathTracePass) sometimes renders the
expected scene and sometimes only the sky for identical inputs. A two-triangle
emissive quad already reproduces it: about half of the runs are black (no hit)
and half are white (hit). The existing RayTracedScenePass on the same Lavapipe
device is deterministic.

**Ruled out**

Camera and parameter UBO (verified by encoding eye/forward into the output),
mesh data (bounds, finite positions, index range), BLAS/TLAS ordering, two- or
many-instance TLAS, host WaitForPending before dispatch, double-building the
resources and resubmitting the command buffer.

**Handling**

* The GPU path tracer is marked experimental; graphics_pm_rt_path_test only
  runs with MDS_RUN_GPU_RT_TEST=1.
* Checked-in stills and mds_rt_render output use the CPU path tracer
  (
t::RenderRtScene), which is deterministic and covered by
  
t_path_tracer / 
t_render_example.
* mds_rt_render --gpu is available for experiments on RT-capable hardware.

**Evidence**

out/tmp/ diagnostics from the full, probe and minimal-quad runs: identical
inputs, alternating hit/miss across processes on Mesa 26.3.1 lavapipe
(LLVM 23.1.6, Vulkan 1.4.363).

**Scope**

Lavapipe software Vulkan; unknown on hardware RT GPUs. Revisit when wiring the
GPU pass into the editor viewport.

## 8. Windows 增量构建：改头文件不重编，链接偶发 LNK1168

**现象**

在中文区域设置的 MSVC 上，修改 `rhi.hpp` / `rhi_shader.hpp` 这类被大量
翻译单元包含的头文件后，`cmake --build` 只重编了其中一两个 `.obj`，其余
目标仍链接旧对象；表现为“改过的公开结构布局和库不一致”，例如 RHI 契约测试
在 `NullDevice::PrepareComputeProgram` 里以访问违反崩溃。日志里的
`注意: 包含文件:` 是中文 `/showIncludes` 输出。

另一个独立现象：全量构建时随机某个 `.exe` 链接失败：

```text
LINK : fatal error LNK1168: 无法打开 xxx_test.exe 进行写入
```

每次失败的目标不同，重试即可继续，最终能构建完成。

**根因**

- Ninja 的 MSVC 依赖信息来自 `/showIncludes` 前缀；工具链输出被本地化成
  `注意: 包含文件:` 后，CMake 生成的前缀编码与控制台代码页不一致，Ninja 匹配
  不上，`.ninja_deps` 不含头文件依赖，头文件时间戳变化不会触发重编（见下方
  2026-12-20 补充）。
- LNK1168 来自杀毒软件（Windows Defender 实时防护）在链接器写完 PE 后抢占
  文件句柄；多个目标并行链接时更容易撞上。

**判断**

```powershell
# 头文件比对象新却没有重编，即为依赖信息失效
Get-Item src/render/rhi/include/mikudancestudio/rhi.hpp | Select-Object LastWriteTime
Get-Item out/build-s1/CMakeFiles/mikudancestudio_rhi.dir/src/render/rhi/rhi_null.cpp.obj |
    Select-Object LastWriteTime
```

**处理**

- 用修好 `/showIncludes` 前缀的根 `CMakeLists.txt` 重新 configure 构建树（见下方
  补充）；改动公开头文件后删除对应目标的 `.obj` 目录再构建；发布/提交前的
  全量验证建议直接 clean 构建。
- 给构建目录加 Defender 排除：`Add-MpPreference -ExclusionPath <out 目录>`
  （需要管理员权限）；无权限时对失败目标重试或 `-j 1` 串行链接。

**补充（2026-12-20，中文 Build Tools 14.44）**：该机器上 `set VSLANG=1033` 后
`cl /showIncludes` 仍输出 `注意: 包含文件:`，`VSLANG` 不改变本地化资源，所以“设
VSLANG”这条路在本机无效。真正的根因是 `cl.exe` 以 UTF-8 输出该前缀，而 CMake
3.31 的编译器探测按控制台输出代码页（本机 CP936）解码，写进
`CMakeFiles/rules.ninja` 的 `msvc_deps_prefix` 变成 `娉ㄦ剰: 鍖呭惈鏂囦欢:` 这类
乱码，Ninja 匹配不上，所有对象都记录为 `#deps 0`。

根 `CMakeLists.txt` 现在在 `project()` 之后用 `ENCODING UTF8` 重新探测 C++ 编译器的
`/showIncludes` 前缀并写入 `CMAKE_CL_SHOWINCLUDES_PREFIX`；重新 configure 后
`ninja -C out/build -t deps <obj>` 能列出头文件依赖，改头文件会触发依赖它的
`.cpp` 重编。旧的、带 `#deps 0` 对象的新构建树不会因此自动重编历史对象，编辑过
公共头后仍需删除受影响目标的对象目录重建（或直接 clean 构建）：

```powershell
Remove-Item -Recurse -Force out\build\CMakeFiles\<target>.dir
```

表现可以很隐蔽：修改 `editor_window.hpp` 后只有直接改过的 `.cpp` 重编，其余目标链接旧
对象，运行期在 `EditorWindow::RefreshScopes` 里以 `0xFA`（`int side_ = 250` 被当成指针）
崩溃；2026-12-20 15:34 构建的 `out/dist/MikuDanceStudioNG.exe` 启动即因
`std::length_error` → `std::terminate` → `abort`（0xC0000409）闪退，干净重建后恢复。
判定方法与上面的 RHI 例子相同：比头文件和 `.obj` 的时间戳，或直接检查
`ninja -C out/build -t deps <obj>` 是否为 `#deps 0`。

**证据**

2026-12-14 的 S1 实现：`rhi_shader.hpp` 修改时间为 6:02:22，
`rhi_null.cpp.obj` 仍是 6:00:39，ninja 判定为最新，测试在
`PrepareComputeProgram` 崩溃；删除对象目录重建后通过。同一次构建里
`graphics_api_multiscene_command_ab_test` 等三个目标的 LNK1168 在重试后消失。

**适用范围**

Windows + Ninja + 本地化 MSVC 工具链；不影响 Linux/macOS 构建。
