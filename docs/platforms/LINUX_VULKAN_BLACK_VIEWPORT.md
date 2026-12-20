# Linux 下视口黑屏：Vulkan 设备、DRI3 与截图路径

本文记录一次 Linux 编辑器截图“视口全黑”的排查。现象是 Qt 编辑器主界面正常，
只有 3D 视图全黑，底部状态栏显示类似：

```text
vulkan_1_3_features_unavailable: [lvmpipe (LLVM 21.1.8, 256 bits)
                                  Vulkan 1.4 type=4 driver-or-api-mismatch]
```

这不是 PMM／模型加载失败，也不是 Linux 没有 Vulkan，而是**当前进程没有拿到
可用于该窗口呈现的 Vulkan 设备**。修复点是启动环境，不是渲染代码。

> 常规的本机视觉回归流程（空场景/模型场景截图、PMM 与相机键、判读标准）见
> [本机视觉回归必读](../process/LOCAL_VISUAL_REGRESSION.md)。

## 1. 结论

黑屏的完整链条是：

1. Qt 编辑器默认使用 `BackendDriver::Hardware`，Linux 上默认后端是 Vulkan。
2. 截图进程位于 `bwrap --dev /dev` 沙箱，或运行在 Xvfb 上：
   - `bwrap --dev /dev` 会重建一个最小 `/dev`，其中没有 `/dev/dri`，进程只能
     枚举到 lavapipe；
   - Xvfb 没有 DRI3，真实 GPU 即使被枚举到，也无法通过
     `vkGetPhysicalDeviceSurfaceSupportKHR` 的呈现队列检查。
3. lavapipe 是 CPU 设备（`VK_PHYSICAL_DEVICE_TYPE_CPU`，即 `type=4`）。硬件的
   选择器明确拒绝 CPU 设备，于是没有任何 physical device。
4. 没有 device/swapchain 时，`Viewport::Render` 在 `controller_.Open` 就返回
   失败；此时连“显示错误帧”的 `PresentError` 也没有设备可用，原生子窗口保持
   全黑。错误原因显示在状态栏；本次运行的 `app.log` 为空，因此排查时要看界面状态栏。

`MDS_GPU_DRIVER=software` 的含义是**选择图形 API 自带的软件设备**，不是本项目
自研的 CPU 渲染路径：

| 后端 | `Software` 的实际设备 |
|---|---|
| Vulkan（Linux） | Mesa lavapipe（llvmpipe 的 CPU 光栅化），命令仍走 Vulkan |
| Vulkan（Android） | 模拟器 guest 的 CPU Vulkan 设备（同样按 `deviceType == CPU` 选择） |
| D3D11 | WARP（`D3D_DRIVER_TYPE_WARP`） |
| D3D12 | WARP adapter |
| Metal | 不支持，返回 `metal_software_driver_not_supported` |

项目里独立的 CPU 场景／预览代码（`scene_cpu_*`、`model_cpu_preview` 等）不经过
RHI，与这个环境变量无关。

## 2. 代码路径

- 设备类别只有 `Hardware` / `Software` 两档：
  [rhi_backend.hpp](../../code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp)。
- 后端到设备的映射：
  [rhi_backend.cpp](../../code/src/render/rhi/rhi_backend.cpp)。
- Vulkan hardware 模式拒绝 CPU 设备：
  [vulkan/vulkan_device.cpp](../../code/src/render/vulkan/vulkan_device.cpp) 中
  `cpu != (driver == VulkanDriver::Software)`。
- 对每个候选设备检查呈现队列／surface 支持：
  [vulkan/vulkan_device.cpp](../../code/src/render/vulkan/vulkan_device.cpp) 中的
  `vkGetPhysicalDeviceSurfaceSupportKHR`。
- 失败原因的拼装：
  `vulkan_1_3_features_unavailable: <候选设备列表>`。
- 视口在 `controller_.Open` 失败后直接返回：
  [viewport.cpp](../../code/src/frontend_qt/viewport.cpp)。
- 状态栏显示后端原因：
  [editor_window.cpp](../../code/src/frontend_qt/editor_window.cpp) 的 `UpdateFrame`。

## 3. 快速诊断

在出问题的同一环境（同一终端、同一沙箱）里执行：

```bash
ls -l /dev/dri/
# 正常应有 renderD128；沙箱内 --dev /dev 时会缺失

env | grep -E 'MDS_GPU|VK_'
# MDS_GPU_DRIVER=software、VK_ICD_FILENAMES=.../lvp_icd.json
# 等限制都会改变结果

source .toolchain/env.sh
./build/cpu/mds_render_cli \
  --input code/tests/data/p4_composite/scene.pmx --assets res/assets \
  --output /tmp/hw --backend vulkan --driver hardware \
  --frames 2 --width 320 --height 240
# 硬件正常时：P3 scene rendered: AMD Radeon Graphics (RADV RENOIR), frames=2
```

想复现“只剩 lavapipe”的失败信息，可以只暴露软件 ICD：

```bash
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json \
./build/cpu/mds_render_cli \
  --input code/tests/data/p4_composite/scene.pmx --assets res/assets \
  --output /tmp/lvp --backend vulkan --driver hardware \
  --width 32 --height 32
# render_error:vulkan_1_3_features_unavailable:
#   [llvmpipe (LLVM 21.1.8, 256 bits) Vulkan 1.4 type=4 driver-or-api-mismatch]
```

检查显示服务器是否支持 DRI3：

```bash
# 真实 GNOME/Xwayland 会话（下面以 :0 为例）
DISPLAY=:0 XAUTHORITY=/run/user/1000/.mutter-Xwaylandauth.* \
  xdpyinfo | grep -w DRI3        # 有输出表示支持 DRI3
# Xvfb :99
DISPLAY=:99 xdpyinfo | grep -w DRI3   # 无输出，硬件 Vulkan 不能呈现
```

Xvfb 上启动硬件路径时，`app.log` 通常还会出现：

```text
MESA: info: vulkan: No DRI3 support detected - required for presentation
```

## 4. 推荐的运行方式

### 4.1 真实桌面（硬件）

在图形会话里正常启动即可，不要设置 `MDS_GPU_DRIVER=software`，也不要设置
`VK_ICD_FILENAMES` / `VK_DRIVER_FILES`：

```bash
cd /path/to/MikuDanceStudio
source .toolchain/env.sh
./build/MikuDanceStudioNG
```

从非图形 shell 启动、或需要脚本自动截取窗口时，使用同一会话的 Xwayland
（本机验证的硬件路径；Vulkan 仍由 AMD RADV 等真实设备呈现）：

```bash
source .toolchain/env.sh
export DISPLAY=:0
export XAUTHORITY=/run/user/1000/.mutter-Xwaylandauth.*
export QT_QPA_PLATFORM=xcb
./build/MikuDanceStudioNG
```

原生 Wayland（`QT_QPA_PLATFORM=wayland`）的 Qt 插件与 Wayland surface 代码都已
编译；但从非会话 shell 启动时 Qt 可能报
`qt.qpa.wayland: There are no outputs - creating placeholder screen`，因此本仓库
的自动硬件截图走 Xwayland；没有 Xwayland 时退回 Xvfb 软件路径。

### 4.2 无头 UI 截图（软件）

Xvfb 没有 DRI3，只能使用软件 Vulkan；用 `MDS_SHOT_MODE=xvfb` 让脚本启动
Xvfb 并选择 lavapipe 即可，画面正确但速度慢：

```bash
MDS_SHOT_MODE=xvfb MDS_SHOT_OUT=miku-editor.png \
  ./.toolchain/gui/run_shot.sh
```

### 4.3 无头离屏出图（可用硬件）

离屏渲染不需要 DRI3。`mds_render_cli --driver hardware` 和编辑器的离屏导出
都可以直接使用真实 GPU；这也是无显示环境下验证硬件路径的首选方式。

## 5. 截图脚本的两种模式

本地辅助脚本 `.toolchain/gui/run_shot.sh`（不入库）现在支持：

```text
MDS_SHOT_MODE=auto|display|xvfb   # 默认 auto
  display/hardware: 真实 X11/Xwayland + 硬件 Vulkan
  xvfb/software:    Xvfb :99 + lavapipe 软件 Vulkan
MDS_SHOT_OUT=...                  # 输出 PNG
MDS_SHOT_GEOM=...                 # 窗口尺寸，默认 1600x980+0+0
```

- `auto`：优先真实 X／Xwayland（要求 DRI3），否则退回 Xvfb。
- `display`：不启动 Xvfb，不使用 `LIBGL_ALWAYS_SOFTWARE`，显式
  `MDS_GPU_DRIVER=hardware`，通过 Xwayland 的窗口 id 做 xwd 截图。Vulkan 仍由
  RADV 等真实设备呈现。
- `xvfb`：启动 `Xvfb :99`，强制 `MDS_GPU_DRIVER=software` 与
  `LIBGL_ALWAYS_SOFTWARE=1`，用 lavapipe 截图。

示例：

```bash
# 硬件（真实桌面）：输出 mode: display (hardware Vulkan, DISPLAY=:0)
MDS_SHOT_MODE=display MDS_SHOT_OUT=/tmp/hw.png ./.toolchain/gui/run_shot.sh

# 软件（无 DRI3 环境）：输出 mode: xvfb (software Vulkan/lavapipe, DISPLAY=:99)
MDS_SHOT_MODE=xvfb MDS_SHOT_OUT=/tmp/sw.png ./.toolchain/gui/run_shot.sh
```

脚本优先用 `_NET_WM_PID`（存在时）匹配本次启动的 PID，再用 `WM_CLASS` 排除
mutter 的重父窗口；因此不会抓取重父窗口。

本机验证结果：

- `MDS_SHOT_MODE=display`：`1600x980` 客户端截图，`app.log` 为空，画面正常。
- `MDS_SHOT_MODE=xvfb`：`1600x980` 客户端截图，画面正常（lavapipe）。
- 两条路径的像素结果可能不同（例如地面轴线的抗锯齿／颜色），软件路径仅用于
  没有 DRI3 的环境，不作为硬件像素基准。

## 6. 权限与沙箱

- 图形会话里 `/dev/dri/renderD128` 通常是 `root:render 0660`，logind 会为活动
  会话用户加 ACL。SSH、systemd 服务或部分沙箱没有这个 ACL，会退化成
  “只看到 lavapipe”。持久修复：

  ```bash
  sudo usermod -aG render,video "$USER"   # 重新登录
  ```

- 不要用 `bwrap --dev /dev` 运行需要 GPU 的编辑器；它挂载的是最小 `/dev`。需要
  沙箱时至少用 `--dev-bind /dev /dev`，或使用允许访问 `/dev/dri` 的权限模式。
- 检查脚本或启动器是否遗留了 `MDS_GPU_DRIVER=software`、`VK_ICD_FILENAMES`、
  `VK_DRIVER_FILES`、`MDS_GPU_BACKEND`。
- `LIBGL_ALWAYS_SOFTWARE=1` 只影响 OpenGL，不会让 Vulkan 选择 lavapipe。

## 7. 已知限制

- Xvfb 无法使用硬件 Vulkan：这是 X 服务器没有 DRI3 的限制，不是应用配置问题。
- GNOME Wayland 下，非 shell 客户端调用
  `org.gnome.Shell.Screenshot.ScreenshotWindow` 会被拒绝
  （`AccessDenied: ScreenshotWindow is not allowed`）。本脚本因此优先使用同一
  会话的 Xwayland 窗口截图；自动化截图依赖 Xwayland。
- 没有 Xwayland 的纯 Wayland 会话，自动化桌面截图需要 portal（会弹授权框）或
  手动截图；此时可用 `MDS_SHOT_MODE=xvfb` 的软件路径完成无头截图。

## 8. 相关文件

- 设备类别与选项：[rhi_backend.hpp](../../code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp)
- 后端选择与 software 映射：[rhi_backend.cpp](../../code/src/render/rhi/rhi_backend.cpp)
- Vulkan 设备选择与呈现检查：[vulkan/vulkan_device.cpp](../../code/src/render/vulkan/vulkan_device.cpp)
- Vulkan surface（xcb／wayland）：[vulkan_surface.cpp](../../code/src/render/vulkan/vulkan_surface.cpp)
- Qt 原生 surface 桥接：[surface.cpp](../../code/src/frontend_qt/surface.cpp)
- 编辑器设备创建：[editor_window.cpp](../../code/src/frontend_qt/editor_window.cpp)
- 视口失败路径：[viewport.cpp](../../code/src/frontend_qt/viewport.cpp)
- 本地截图脚本：`.toolchain/gui/run_shot.sh`（开发者本地，未入库）
