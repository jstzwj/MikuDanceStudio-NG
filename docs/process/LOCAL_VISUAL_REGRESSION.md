# 本机视觉回归必读（Xwayland + RADV）

**适用范围**：在这台 Linux 开发机上运行、截图或评审 MikuDanceStudio NG 编辑器的
视觉结果，尤其是视口、相机、模型加载、合成和窗口呈现相关的改动。

**先看结论**：本机编辑器可以通过 Xwayland 使用真实 AMD RADV 设备呈现并截图；
`graphics_api_window` 这类 WSI 测试挂起，不代表编辑器窗口无法验证。本文件把
2026-12-05 实机截图验证的流程、坑和判读标准固定下来；在得出“本机无法截图/
无法验证”的结论前，先按这里走一遍。

最后验证：2026-12-05（验证时 `HEAD=9c39aba`；之后的提交没有改变本流程）。

**本次验证记录**：在同一台机器上以 `DISPLAY=:0`、Qt xcb、`MDS_GPU_DRIVER=hardware`
启动 `build/MikuDanceStudioNG`，分别截取空编辑器与载入 Sour 式初音ミク White
（`mmd_resource/sour-miku/miku/miku.pmx`）的场景，均为 1600×980，`app.log` 为空，
视口由 AMD RADV 正常呈现。证据：
`out/evidence/ui-launch/miku-editor-1600x980.png`（SHA-256
`e890c64b9e3501e0be264144364b8675a65852aa77150a17f815cd43106e8486`）。
仓库根目录旧的 `miku-editor*.png` 是早期 lavapipe/无 DRI3 路径的黑视口截图，
不能当作本机硬件基线。

相关文档：[Linux Vulkan 黑屏排查](../platforms/LINUX_VULKAN_BLACK_VIEWPORT.md)（设备/DRI3 原理）、
[踩坑与排障](../porting/PITFALLS.md)、[Qt 主界面对齐](../architecture/QT_UI_ALIGNMENT.md)、
[整帧视觉验收](../platforms/P4_VISUAL_COMPOSITE.md)。

## 1. 本机固定环境

| 项 | 值 |
|---|---|
| 会话 | GNOME Wayland；非图形 shell 里 `DISPLAY`、`WAYLAND_DISPLAY` 可能为空 |
| X 服务器 | Xwayland `:0`，带 DRI3 |
| Xauthority | `/run/user/1000/.mutter-Xwaylandauth.DFGRT3`（以实际 `Xwayland -auth` 参数为准） |
| GPU | `/dev/dri/renderD128` 存在；Vulkan 适配器 `AMD Radeon Graphics (RADV RENOIR)` |
| 可执行文件 | `build/MikuDanceStudioNG` |
| Qt 与工具链 | `source .toolchain/env.sh` 后可用（Qt 在 `.toolchain/root`） |
| 截图辅助脚本 | `.toolchain/gui/run_shot.sh`、`xwd2png.py`（开发者本地文件，不入库） |

固定启动环境：

```bash
cd /path/to/MikuDanceStudio
source .toolchain/env.sh
export DISPLAY=:0
export XAUTHORITY=/run/user/1000/.mutter-Xwaylandauth.DFGRT3
export QT_QPA_PLATFORM=xcb
export MDS_GPU_DRIVER=hardware
unset VK_ICD_FILENAMES VK_DRIVER_FILES MDS_GPU_BACKEND LIBGL_ALWAYS_SOFTWARE
```

用 `xdpyinfo | grep -w DRI3` 和 `ls /dev/dri/renderD128` 确认前提。若 `DISPLAY`
为空，从 `ps -u "$(id -u)" -o args= | grep '[X]wayland '` 取 `:N` 和 `-auth`
路径。

## 2. 基线截图：空编辑器

首选现成脚本（`.toolchain/gui/run_shot.sh` 是本地文件；不存在时用后面的手动流程）：

```bash
mkdir -p out/evidence/ui-launch
MDS_SHOT_MODE=display \
MDS_SHOT_OUT=out/evidence/ui-launch/editor-empty.png \
./.toolchain/gui/run_shot.sh
```

脚本会启动 1600×980 窗口，按 `_NET_WM_PID` 匹配本次进程，再用 `xwd -id` 抓
客户端区域。成功输出应类似：

```text
mode: display (hardware Vulkan, DISPLAY=:0)
window id: 0xe00007
Width: 1600
Height: 980
Map State: IsViewable
wrote .../editor-empty.png (1600x980, 32bpp, BGRA)
```

`app.log` 为空、状态栏没有 `vulkan_1_3_features_unavailable`，才算硬件路径成立。

没有脚本时手动抓，但**不要用 `xwd -root`**（本机 Xwayland 会报
`unable to get image at 0x0+0+0`），必须按窗口 id 抓：

```bash
./build/MikuDanceStudioNG -geometry 1600x980+0+0 >/tmp/mds-app.log 2>&1 &
PID=$!
sleep 6
WID=$(xdotool search --pid "$PID" --name 'MikuDanceStudio-NG' | head -1)
xwininfo -id "$WID" | grep -E 'Width|Height|Map State'
xwd -id "$WID" -silent -out /tmp/mds-shot.xwd
python3 .toolchain/gui/xwd2png.py /tmp/mds-shot.xwd out/evidence/ui-launch/editor-empty.png
```

mutter 会给主窗口套一层更大的重父框架；按 PID + `WM_CLASS=MikuDanceStudioNG`
过滤，不要按标题里带 `mutter-x11-frames` 的那个窗口抓。

## 3. 带模型的回归截图

### 3.1 必须用“可被编辑器打开”的 PMM

PMM v2 的模型记录保存**完整的骨骼名和形态名列表**，载入时
`SceneRuntime::MapNames` 要求这些名字与 PMX 资源里的骨骼/形态**逐项、唯一、数量
一致**。用 `code/tests/scripts/cpu_import_fixture.py` 那类只写 `M`/`F` 名字的合成 PMM 去打开
真实 PMX，会得到：

```text
pmm-model-name-mismatch
```

这不是渲染错误。`EditorSession::Open` 在 `window.show()` 之前失败，随后弹出的
`QMessageBox` 在本机表现为一个 **100×30、unmapped 的 “Operation failed”** 窗口，
`app.log` 仍为空，看起来像卡死。先修 PMM，不要查 Vulkan/Wayland。

**推荐生成方式**：用编辑器自己的 `EditorSession` 导入模型再保存，不要手写
PMM 二进制。本机一次性小工具的核心逻辑：

```cpp
mikudancestudio::editor::EditorSession session;
std::string reason;
session.New(reason);
session.ImportModel(modelPath, reason);

// 相机键：eye 是环绕中心，target 是旋转角（度），distance 必须为负。
session.Edit("shot-camera", [](auto& document, std::string& why) {
    if (document.cameraKeys.dense.empty()) {
        why = "no-camera-key";
        return false;
    }
    auto& key = document.cameraKeys.dense.front();
    key.eye = {0.0f, 10.0f, 0.0f};
    key.target = {0.0f, 0.0f, 0.0f};
    key.distance = -45.0f;
    key.fov = 30;
    key.parentModel = -1;   // 关键：默认 0 会把相机挂到模型骨骼上
    key.parentBone = -1;
    return true;
}, reason);

session.SelectModel(255, reason);  // 255 = 相机视图；否则是贴近模型的编辑视图
session.Save(pmmPath, atomicWrite, reason);
```

小工具不需要新增 CMake 目标：`ninja -C build -t commands cpu/editor_session_test`
拿到 `editor_session_test` 的链接行，替换测试对象即可（包含路径取
`include`、`code/src/render/rhi/include`、`code/third_party/mmeffect/include`）。这是本地
一次性验证工具，不要为此改构建图。

### 3.2 相机键的四个坑

1. **`parentModel`/`parentBone` 默认是 0，但“绑定相机”的表示和未绑定不同。**
   不显式设为 `-1` 时，相机被挂到 0 号模型的 0 号骨骼；绑定态的有效距离取自
   相机键的 `eye[2]`（相机面板的 Z 显示为它的相反数），键里的 `distance` 不参与
   视图。若只按未绑定写法给出 `eye={0,10,0}`、`distance=-45`，绑定态有效距离
   就是 0，视口会**全白、无网格无模型、也没有报错**，且 software/hardware 表现
   相同（这是 CPU 侧相机数据，不是后端问题）。生成截图场景时要么设
   `parentModel=parentBone=-1`，要么按绑定态写 `eye[2]`（例如 `eye={0,10,-45}`、
   `distance=0`）。详见 [踩坑记录第 5 条](../porting/PITFALLS.md)。
2. **`distance` 用负数**（本机 `-45` 可用）。正值会把相机放到错误一侧，视口为空。
3. **`eye` 是环绕中心，不是相机世界坐标；`target` 是旋转角（度），不是 look-at
   点。** 想要正面全身像，用：
   `eye={0,10,0}`、`target={0,0,0}`、`distance=-45`、`fov=30`。
4. **选中模型（slot 0..254）时是贴近模型的编辑视图**，真实模型容易被裁掉头部，
   只剩躯干/骨架。要整身构图就 `SelectModel(255)` 切到相机视图。

### 3.3 启动与抓图

```bash
./build/MikuDanceStudioNG -geometry 1600x980+0+0 /path/to/scene.pmm \
  >/tmp/mds-app.log 2>&1 &
```

等 10–20 秒（真实模型有贴图、物理初始化），确认进程还活着、窗口标题是
`... - scene.pmm` 而不是 `untitled.pmm`，再按 3.1 的 `xwd -id` 流程抓图。
模型截图建议放：

```text
out/evidence/ui-launch/<日期>-<场景>-1600x980.png
```

`out/` 已被 gitignore，不要覆盖仓库根目录下用户自己的 `miku-editor*.png`。

### 3.4 GNOME 桌面：窗口装饰与整屏限制

本机桌面是 **GNOME Shell 50.1 / Wayland**，`:0` 上的 Xwayland 只是它的一部分。
截图时有两个和普通 X11 桌面不同的地方。

**GNOME 的截图 D-Bus 不对普通进程开放。** 直接调用会被拒：

```bash
gdbus call --session --dest org.gnome.Shell.Screenshot \
  --object-path /org/gnome/Shell/Screenshot \
  --method org.gnome.Shell.Screenshot.Screenshot false false /tmp/gnome.png
# Error: GDBus.Error:org.freedesktop.DBus.Error.AccessDenied: Screenshot is not allowed
```

补上 `DISPLAY`/`XAUTHORITY` 也一样；`ScreenshotWindow`、`ScreenshotArea` 同样被拒。
portal 的 `org.freedesktop.portal.Screenshot` 需要用户在 GNOME 弹窗里授权，自动化
不要用。**所以自动化截图只能走 `xwd -id`；要整屏（含 GNOME 顶栏）就人工按
`PrintScreen`。**

**标题栏画在 mutter 的 frame 窗口上，不在客户区截图里。** Xwayland 窗口被
`mutter-x11-frames` 重父，Adwaita 标题栏和窗口阴影属于外层 frame。本机窗口树示例：

```text
0xa000a6 "MikuDanceStudio-NG - miku-lead.pmm": ("mutter-x11-frames" ...)  1650x1067+-25+-25
  0xc00007 "MikuDanceStudio-NG - miku-lead.pmm": ("MikuDanceStudioNG" ...)  1600x980+25+62
```

按用途选窗口：

| 用途 | 目标窗口 | 本机输出 |
|---|---|---|
| 像素/视觉基线（§2、§3.3） | 客户区，`WM_CLASS=MikuDanceStudioNG` | 1600×980 |
| 交付/说明图，需体现 GNOME 窗口 | 外层 frame，`WM_CLASS=mutter-x11-frames` | 1625×1042 |

frame 几何是 1650×1067、位于 `(-25,-25)`；`xwd` 输出的 1625×1042 是屏幕内部分，
左上各缺 25 px 阴影。**frame 图不能当像素基线**，也不要拿它的尺寸判断窗口是否
1600×980。

取外层 frame（`WID` 必须是 §2 验证过的 `IsViewable` 客户区窗口）：

```bash
FRAME=$(xwininfo -id "$WID" | awk -F': *' '/Parent window id/ {print $2}' | awk '{print $1}')
xprop -id "$FRAME" WM_CLASS   # 期望 mutter-x11-frames；显示 MikuDanceStudioNG 或为空说明没取到 frame
xwd -id "$FRAME" -silent -out /tmp/mds-frame.xwd
python3 .toolchain/gui/xwd2png.py /tmp/mds-frame.xwd out/evidence/ui-launch/gnome-window.png
```

示例（2026-12-05，Sour 式初音ミク White，RADV 硬件路径）：
`out/evidence/ui-launch/2026-12-05-gnome-titlebar-1625x1042.png`，
SHA-256 `823b6c68a17428b1d1415391118cd7c0912fdc3fe8fb0a7139d3c87d83876f04`；
同一窗口的客户区是 `2026-12-05-gnome-client-1600x980.png`，
SHA-256 `8e641b29bbbdef845e0012b0a46015f2df98be72b5eec6b7a44304e554ada297`。

其余 GNOME 相关行为：

- Wayland 下窗口位置由合成器决定，`-geometry` 只保证尺寸；实际位置可能在顶栏
  下方（本机 `+0+37`）。同机可同时有多个编辑器实例，抓图前按 `_NET_WM_PID`
  锁定本次进程，不要按标题通配。
- `xwd` 对未映射窗口会报 `X Error ... 73 (X_GetImage) ... BadMatch`，通常就是
  §3.1 的“`show()` 前被错误框阻塞”，不是 GNOME 不支持截图；先修 PMM。
- 从非图形 shell 进入时 `XDG_SESSION_TYPE=tty`、`DISPLAY`/`WAYLAND_DISPLAY` 为空
  是正常的。确认会话：

```bash
loginctl show-session 1 -p Type -p Active   # Type=wayland, Active=yes
gnome-shell --version                       # GNOME Shell 50.1
ls -l /run/user/1000/wayland-0              # 会话的 Wayland socket
```

## 4. 判读标准

一次本机视觉回归通过，至少同时满足：

- 窗口 `1600×980`、`Map State: IsViewable`；打开 PMM 时标题包含项目名。
- 启动日志为空（`run_shot.sh` 的 `app.log`，或手动重定向的日志），状态栏无
  `vulkan_1_3_features_unavailable` 等后端错误。
- 左侧时间轴行完整（camera/light/shadow/gravity 或模型轨道），底部
  model/camera/light/self_shadow/accessory/view 面板完整。
- 视口不是纯黑或纯白：有地面网格、坐标轴；模型场景应看到完整模型（本例为
  正面 T-pose 的 Sour 式初音ミク White）。
- 留 PNG 与 `sha256sum`。参考基线（2026-12-05，硬件 RADV）：
  `out/evidence/ui-launch/miku-editor-1600x980.png`，
  SHA-256 `e890c64b9e3501e0be264144364b8675a65852aa77150a17f815cd43106e8486`。

视觉判断以整帧并排对照为准。边缘抗锯齿、网格线覆盖等像素差异不能直接等同于
回归；严格的整帧数值门槛见 [P4_VISUAL_COMPOSITE.md](../platforms/P4_VISUAL_COMPOSITE.md)。

## 5. 常见失败对照

| 现象 | 根因 | 处理 |
|---|---|---|
| 视口全黑，状态栏 `vulkan_1_3_features_unavailable` | 进程只看到 lavapipe，或 X server 无 DRI3 | 按 [Linux Vulkan 黑屏排查](../platforms/LINUX_VULKAN_BLACK_VIEWPORT.md) 查 `/dev/dri`、DRI3、ICD 环境 |
| 视口全白，相机面板“距离”为 0/空白，software/hardware 相同 | 相机绑定了模型骨骼，但 `eye[2]` 是 0（只写了未绑定态的 `distance`） | 设 `parentModel=parentBone=-1`，或按绑定态写 `eye[2]` 并把 `distance` 置 0（§3.2、[踩坑记录第 5 条](../porting/PITFALLS.md)） |
| 模型只剩躯干/骨架，头部被裁 | 处于模型编辑视图，构图过近 | `SelectModel(255)` 用相机视图，或调 distance/fov |
| 100×30 的 unmapped “Operation failed”，日志为空 | PMM 骨骼/形态名与 PMX 不匹配等载入校验失败 | 用 `EditorSession` 生成 PMM；在 gdb 断 `EditorSession::Open` 读 `reason` |
| `xwd -root` 报 `unable to get image at 0x0+0+0` | 本机 Xwayland 限制 | 改为 `xwd -id <主窗口>` |
| `gdbus … org.gnome.Shell.Screenshot` 报 `AccessDenied: Screenshot is not allowed` | GNOME 50 的 shell 截图接口不对普通进程开放 | 用 `xwd -id` 抓窗口；整屏人工 `PrintScreen`（§3.4） |
| `xwd` 报 `BadMatch … X_GetImage`，窗口 `IsUnMapped` | 编辑器卡在 `show()` 前的错误框（PMM 载入失败） | 见 §3.1 修 PMM；不要重试截图 |
| 图里有 GNOME 标题栏，但不是 1600×980 | 抓的是 `mutter-x11-frames` 外层 frame | 交付图可用；像素对照改抓客户区（§3.4） |
| `xdotool mousemove` 后指针仍在 0,0 | 本机 Xwayland 不接受指针 warp | 不要用点击坐标做自动化；用文件/会话 API 驱动场景 |
| 窗口是 1024×768 且标题 `untitled.pmm` | 打开 PMM 失败，卡在错误框，`-geometry` 还没生效 | 先修 PMM，不要调窗口参数 |

## 6. 边界与禁止事项

- **如果 `graphics_api_window` 在 WSI 初始化阶段挂起，不要据此宣布“本机无法做
  窗口呈现验证”。** 编辑器自身的 present 路径可用；上面的截图就是实机证据。
  但反过来也不成立：这张图不能证明 `graphics_api_window` 测试通过，它是独立问题。
- **硬件路径才是视觉基线。** Xvfb/lavapipe 路径仅用于没有 DRI3 时确认“能不能
  出图”，不作为像素/视觉结论的依据；Xvfb 没有 DRI3，hardware 在那里本来就不能
  present。但不要因此说软件路径不可用：本机 lavapipe 报告
  `shaderSignedZeroInfNanPreserveFloat32 = true`，RHI 的 Vulkan 1.3 特征门槛能
  通过，`--gpu-driver software` 的编辑器已在 Xvfb 和 Xwayland 上实测出图（空场景
  `out/evidence/ui-launch/camera-attach-2026-12-05/software-empty-xvfb-1600x980.png`，
  模型场景同目录 `software-model-xwayland-1625x1042.png`）。软件路径失败时先看
  设备/ICD 选择原因，不要归因于缺少 `float32Preserve`。
- 不要用鼠标坐标自动化本机 UI（见上表）。需要特定场景时，用 PMM/会话数据构造，
  而不是点击“load”再操作文件对话框。
- 每次临时生成的 PMM、启动的编辑器进程要清理；证据 PNG 留在
  `out/evidence/ui-launch/`，不要写进仓库根目录，也不要覆盖用户已有截图。
- **整屏自动截图在本机不可用。** GNOME 50 拒绝外部进程的
  `org.gnome.Shell.Screenshot`，portal 又需要人工授权；需要含顶栏的整屏证据时
  人工 `PrintScreen` 并注明是人工截图。自动化证据一律是窗口级 `xwd`；要 GNOME
  标题栏就按 §3.4 抓外层 frame。

## 7. 最小记录模板

做任何视口/相机/合成改动后，把下面内容写进 PR 或交付说明：

```text
日期 / 提交:
命令与环境: DISPLAY=:0, xcb, MDS_GPU_DRIVER=hardware, RADV
场景: 空场景 / PMM + 模型 + 相机键
截图: out/evidence/ui-launch/<name>.png
SHA-256:
app.log: 空 / 内容
结果: 通过项、可疑项、未覆盖项
```

空场景和带模型场景至少各重截一次；只截空网格不足以覆盖模型、相机和合成路径。

## 8. 开跑前检查清单

- [ ] 已 `source .toolchain/env.sh`，确认 `:0`、DRI3、`/dev/dri/renderD128`。
- [ ] 已设置 `QT_QPA_PLATFORM=xcb`、`MDS_GPU_DRIVER=hardware`，并清掉
      `VK_ICD_FILENAMES`/`VK_DRIVER_FILES`/软件驱动残留。
- [ ] 空编辑器截图通过：1600×980、网格可见、无后端错误、日志为空。
- [ ] 模型场景用 `EditorSession` 生成的 PMM；相机 `parentModel=-1`、
      `parentBone=-1`、`distance` 为负，并已 `SelectModel(255)`。
- [ ] 截图时进程仍存活，标题包含项目名，视口有完整模型而不是白屏/特写。
- [ ] 记录命令、环境、PMM/模型、PNG 路径和 SHA-256，清理临时 PMM 与进程。
- [ ] 需要 GNOME 标题栏的交付图时，按 §3.4 抓外层 frame，并注明含装饰边、
      不能替代客户区像素基线。
