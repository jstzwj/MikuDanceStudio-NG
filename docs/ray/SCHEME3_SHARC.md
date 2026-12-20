# 方案 3 Vulkan 预览：可选 SHaRC 辐射度缓存

SHaRC（Spatially Hashed Radiance Cache）用世界空间中的缓存近似部分间接光照。它是默认关闭的**有偏预览模式**，不取代路径追踪基准，也不保证提速或改善画质。离线导出、同步捕获、线性输出和透明背景预览均不使用它。

## 构建与启用

1. 单独获取 NVIDIA 的 [SHaRC SDK v1.8.3](https://github.com/NVIDIA-RTX/SHARC/tree/4e21b585c33c83d723ca9a1e11bbb1090d145793)，按该 SDK 的 `License.md` 使用。项目不自动下载或内置 SDK；使用上述固定提交以匹配着色器接口。
2. 配置现有 Vulkan 构建时加上 `-DMIKUDANCESTUDIO_RHI_VULKAN=ON` 和 `-DMDS_SHARC_SDK_ROOT=<本地 SDK 根目录>`，使用支持 SPIR-V 的 DXC。`MDS_SHARC_SDK_ROOT` 留空即可按原方式构建。
3. 启动编辑器前在其进程环境中设 `MDS_SCHEME3_SHARC=1`，并在 Vulkan 后端选择 **RayTracing (GPU)**。取消该环境变量后重启编辑器即可关闭。方案 3 必须启用；`MDS_RT_SCHEME3_PREVIEW=0` 会选择旧路径。若需测试缓存而不做显示降噪，可同时设 `MDS_SCHEME3_NO_DENOISE=1`。

Vulkan 设备须启用着色器 64 位整数、储存缓冲区 64 位原子操作、16 位浮点和储存缓冲区 16 位访问。支持 ray query 和 compute-BVH 两种遍历。缺 SDK、设备功能不符或可选资源初始化失败时仍使用普通方案 3 预览；渲染器标记 `SHaRC unavailable`，诊断原因输出到 stderr。已开始提交的失败帧会作废，不在同一帧重放。

## 桌面 Vulkan 视口的 GPU 常驻路径

- 在桌面 Qt 编辑器的首选项中选择 Vulkan 后端和 **RayTracing (GPU)**。显示不透明的交互式方案 3 预览时，ray query 和 compute-BVH 都在视口的 Vulkan 设备上运行。缩放和启用时的降噪在 GPU 上完成，视口直接消费同一设备的 RGBA8 纹理。启用或关闭 SHaRC 都不需要预览像素经 CPU 读回再上传；呈现后的引擎诊断含 `resident`。
- 这不是全 GPU 管线：CPU 仍构建/更新场景、提交命令并等待 GPU fence，变更后的场景数据仍可能从 CPU 上传。兼容路径、透明预览、同步捕获和离线导出不享受上述无像素读回保证；D3D 和 Metal 的行为不变。
- 若常驻资源不可用，仍可走原有兼容路径。启动前设置 `MDS_SCHEME3_NO_RESIDENT=1` 可强制禁用常驻，用于 A/B 对照。视口的 Vulkan 读回计数只覆盖呈现设备，不包含兼容路径在独立工作设备上的读回；做对照时也要核对 `resident` 标记。

## 预热、查询与生命周期

- 每个预览最多保留 262,144 项（缓存缓冲区约 10 MiB）。首帧清空缓存；每次推进从至少 4×4 的像素区块分别选一条具有独立抖动的训练路径，每次最多训练 131,072 条。归并阶段更新可查询数据并回收过期项。
- 前两次成功推进标为 `SHaRC warmup`：训练缓存，但相机采样保持原路径。之后标为 `SHaRC`，表示已允许查询，不代表所有像素或当前帧都有命中。训练样本不计入 HUD 的 `spp`。
- 只有从漫反射不透明点到达的第一处后续不透明、非发光且低镜面权重表面才可查询，要求至少三次不透明反弹预算和足够长的路径段。玻璃路径、透明表面、相机射线的首个交点和查找未命中仍按原逻辑追踪。
- 纯相机移动重置当前视角的 film，但保留固定世界空间网格锚点及缓存。几何、姿势、材质或光照编辑及重启、尺寸或设备切换会使缓存失效；若仅相机更新传入的有效太阳方向改变，也会重新预热。无场景的后续推进沿用上次完整场景的选项。

## 验证

- 在桌面 Vulkan 构建中运行 `ctest --test-dir <构建目录> -R '^rt_preview_resident_vulkan_' --output-on-failure`。两项离屏回归分别选择硬件和软件 Vulkan（无对应设备时跳过），检查同设备快照可连续累积、被旧帧持有的纹理不被改写、正常流程没有像素读回或重传。测试最后才主动读回，对比快照和渲染目标的字节。这不替代可见窗口验收。
- 验证原生 Qt 交换链时，设置 `MDS_TEST_REFERENCE_RESIDENT_PRESENT=1`，从仓库根目录直接运行 `<构建目录>/qt_reference_render_test res/assets res/examples/RayTracing/03_cornell_box.pmm`，不要通过使用 Qt offscreen 的默认 CTest 项。Windows 用 `QT_QPA_PLATFORM=windows`，测试建立透明、不可聚焦的窗口；Linux 仅在隔离的 X11/Wayland 显示环境中运行，并设置 `MDS_QT_ISOLATED_DISPLAY=1`。测试检查实际 Vulkan 呈现次数、样本推进和常驻帧的呈现设备读回计数。再加 `MDS_SCHEME3_NO_RESIDENT=1` 运行一次，应仍呈现但不再有 `resident` 标记。这项检查不采集屏幕像素。
- 如已构建 SDK 且软件 Vulkan ICD 满足上述要求，设置 `MDS_SCHEME3_SHARC=1` 后运行 `rt_scheme_ab_test --resident software`，检查同一常驻路径按两帧预热、一帧查询推进，且仍无像素读回或重传。缓存命中由下方的专用场景检查。
- 不设置 `MDS_TEST_SCHEME3_SHARC` 运行 `rt_scheme_ab_test`：其中 D3D12 预览对照确认默认关闭，且不支持时即使请求也能按原样累计。
- 用含 SDK 的构建及具备上述 Vulkan 能力的软件 ICD，设置 `MDS_TEST_SCHEME3_SHARC=1` 运行 `rt_scheme_ab_test`：确认头两次预热与普通预览逐像素相同、相机复用与光照失效符合预期，以及启用选项不修改离线 RGBA8 或线性输出。测试也在专用场景中固定着色器和采样种子，对比预热与清空缓存后的线性输出，验证确实有查询命中；对 compute-BVH 及设备支持时的 ray query 分别测试。
- 对缺所需功能的 Vulkan 硬件（或不含 SDK 的 Vulkan 构建），用 `MDS_TEST_SCHEME3_SHARC=fallback` 运行该测试，确认逐像素回退且能继续累计。
- 目视或计时 A/B 建议用静止的漫反射室内场景，固定视口尺寸、相机、样本数和降噪设置，在预热后比较。分别记录端到端预览耗时和对离线高样本参考图的偏差，不能只依据 `SHaRC` 标记或单帧差异判断收益。
