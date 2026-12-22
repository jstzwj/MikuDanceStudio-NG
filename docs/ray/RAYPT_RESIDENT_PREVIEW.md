# RayPT 桌面 Vulkan 视口的 GPU 常驻预览路径

> 说明：早期实验性的 Vulkan SHaRC 辐射度缓存已随 2026-12-22 光追瘦身移除；本文保留当前有效的桌面 Vulkan GPU 常驻预览路径与验证方法。

## 桌面 Vulkan 视口的 GPU 常驻路径

- 在桌面 Qt 编辑器的首选项中选择 Vulkan 后端和 **RayTracing (GPU)**。显示不透明的交互式 RayPT 预览时，ray query 和 compute-BVH 都在视口的 Vulkan 设备上运行。缩放和启用时的降噪（SVGF / 双边滤波）在 GPU 上完成，视口直接消费同一设备的 RGBA8 纹理，不需要预览像素经 CPU 读回再上传；呈现后的引擎诊断含 `resident`。
- 这不是全 GPU 管线：CPU 仍构建/更新场景、提交命令并等待 GPU fence，变更后的场景数据仍可能从 CPU 上传。兼容路径、透明预览、同步捕获和离线导出不享受上述无像素读回保证；D3D 和 Metal 的行为不变。
- 若常驻资源不可用，仍可走原有兼容路径。启动前设置 `MDS_RAYPT_NO_RESIDENT=1` 可强制禁用常驻，用于 A/B 对照；若需关闭预览降噪，可设置 `MDS_RAYPT_NO_DENOISE=1`。视口的 Vulkan 读回计数只覆盖呈现设备，不包含兼容路径在独立工作设备上的读回；做对照时也要核对 `resident` 标记。

## 验证

- 在桌面 Vulkan 构建中运行 `ctest --test-dir <构建目录> -R '^rt_preview_resident_vulkan_' --output-on-failure`。两项离屏回归分别选择硬件和软件 Vulkan（无对应设备时跳过），检查同设备快照可连续累积、被旧帧持有的纹理不被改写、正常流程没有像素读回或重传。测试最后才主动读回，对比快照和渲染目标的字节。这不替代可见窗口验收。
- 验证原生 Qt 交换链时，设置 `MDS_TEST_REFERENCE_RESIDENT_PRESENT=1`，从仓库根目录直接运行 `<构建目录>/qt_reference_render_test res/assets res/examples/RayTracing/03_cornell_box.pmm`，不要通过使用 Qt offscreen 的默认 CTest 项。Windows 用 `QT_QPA_PLATFORM=windows`，测试建立透明、不可聚焦的窗口；Linux 仅在隔离的 X11/Wayland 显示环境中运行，并设置 `MDS_QT_ISOLATED_DISPLAY=1`。测试检查实际 Vulkan 呈现次数、样本推进和常驻帧的呈现设备读回计数。再加 `MDS_RAYPT_NO_RESIDENT=1` 运行一次，应仍呈现但不再有 `resident` 标记。这项检查不采集屏幕像素。
