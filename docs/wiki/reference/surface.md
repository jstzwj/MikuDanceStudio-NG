# 窗口表面与交换链

宿主窗口租约、交换链描述、表面健康状态和重建结果。平台窗口类型只在本组出现，不进入场景层。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi_surface.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp`, `code/src/render/rhi/include/mikudancestudio/vulkan_surface.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`NativeWindow`](#type-rhi-nativewindow) | 结构体 | 后端解释的原生窗口不透明令牌：窗口系统 + 句柄；不在 RHI 中引入 Win32 类型 |
| [`PresentMode`](#type-rhi-presentmode) | 枚举 | 呈现模式：`Immediate` 或 `VSync` |
| [`RebuildReason`](#type-rhi-rebuildreason) | 枚举 | 交换链重建原因：`Resize`、`TemporaryLoss` 或 `DeviceReplacement` |
| [`RebuildResult`](#type-rhi-rebuildresult) | 枚举 | 交换链重建结果：`Success`、`Invalid`、`Unsupported`、`Busy`、`RetryLater`、`ReplacementRequired` 或 `Failed` |
| [`SurfaceColor`](#type-rhi-surfacecolor) | 枚举 | 表面颜色格式：`Rgba8` 或 `Rgb8` |
| [`SurfaceDepth`](#type-rhi-surfacedepth) | 枚举 | 表面深度格式：`None`、`Depth16`、`Depth24Stencil8` 或 `Depth24` |
| [`SurfaceHealth`](#type-rhi-surfacehealth) | 枚举 | 表面健康状态：`Ready`、`TemporaryLost`、`Resettable`、`Removed`、`Unknown`、`Suspended`、`Busy` |
| [`SurfaceSwap`](#type-rhi-surfaceswap) | 枚举 | 交换效果：`Discard` 或 `Copy`（`Copy` 仅限单样本） |
| [`Swapchain`](#type-rhi-swapchain) | 类 | 交换链控制器契约：描述、能力查询、健康、原生错误、重建和退役 |
| [`SwapchainDesc`](#type-rhi-swapchaindesc) | 结构体 | 交换链完整描述：原生窗口、尺寸、颜色/深度格式、样本/质量、呈现模式、窗口化和交换效果 |
| [`SwapchainSupport`](#type-rhi-swapchainsupport) | 结构体 | 交换链能力：支持、resize、reset、谁拥有 reset/设备替换，以及质量级别数 |
| [`VulkanSurfaceSource`](#type-rhi-vulkansurfacesource) | 结构体 | Vulkan 专用表面源：实例扩展和原生创建回调；RHI 创建并拥有 `VkSurfaceKHR` |
| [`WindowSurfaceSource`](#type-rhi-windowsurfacesource) | 结构体 | 宿主窗口/显示/图层的租约与健康回调；不包含任何图形 API 入口点 |
| [`WindowSystem`](#type-rhi-windowsystem) | 枚举 | 原生窗口系统：`None`、`Win32`、`Cocoa`、`Xcb`、`Wayland` 或 `Android` |

<a id="type-rhi-nativewindow"></a>

### NativeWindow <sub>结构体</sub>

后端解释的原生窗口不透明令牌：窗口系统 + 句柄；不在 RHI 中引入 Win32 类型。

```cpp
struct NativeWindow
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:14`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L14)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `system` | `WindowSystem` | `WindowSystem::None` | - |
| `handle` | `std::uintptr_t` | `0` | - |

---

<a id="type-rhi-presentmode"></a>

### PresentMode <sub>枚举</sub>

呈现模式：`Immediate` 或 `VSync`。

```cpp
enum class PresentMode
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:28`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L28)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Immediate` | `0` | - |
| `VSync` | `1` | - |

---

<a id="type-rhi-rebuildreason"></a>

### RebuildReason <sub>枚举</sub>

交换链重建原因：`Resize`、`TemporaryLoss` 或 `DeviceReplacement`。

```cpp
enum class RebuildReason
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:70`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L70)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Resize` | `0` | - |
| `TemporaryLoss` | `1` | - |
| `DeviceReplacement` | `2` | - |

---

<a id="type-rhi-rebuildresult"></a>

### RebuildResult <sub>枚举</sub>

交换链重建结果：`Success`、`Invalid`、`Unsupported`、`Busy`、`RetryLater`、`ReplacementRequired` 或 `Failed`。

```cpp
enum class RebuildResult
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:75`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L75)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Success` | `0` | - |
| `Invalid` | `1` | - |
| `Unsupported` | `2` | - |
| `Busy` | `3` | - |
| `RetryLater` | `4` | - |
| `ReplacementRequired` | `5` | - |
| `Failed` | `6` | - |

---

<a id="type-rhi-surfacecolor"></a>

### SurfaceColor <sub>枚举</sub>

表面颜色格式：`Rgba8` 或 `Rgb8`。

```cpp
enum class SurfaceColor
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:18`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L18)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Rgba8` | `0` | - |
| `Rgb8` | `1` | - |

---

<a id="type-rhi-surfacedepth"></a>

### SurfaceDepth <sub>枚举</sub>

表面深度格式：`None`、`Depth16`、`Depth24Stencil8` 或 `Depth24`。

```cpp
enum class SurfaceDepth
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:22`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L22)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `None` | `0` | - |
| `Depth16` | `1` | - |
| `Depth24Stencil8` | `2` | - |
| `Depth24` | `3` | - |

---

<a id="type-rhi-surfacehealth"></a>

### SurfaceHealth <sub>枚举</sub>

表面健康状态：`Ready`、`TemporaryLost`、`Resettable`、`Removed`、`Unknown`、`Suspended`、`Busy`。

```cpp
enum class SurfaceHealth
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:59`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L59)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Ready` | `0` | - |
| `TemporarilyLost` | `1` | - |
| `Resettable` | `2` | - |
| `Removed` | `3` | - |
| `Unknown` | `4` | - |
| `Suspended` | `5` | - |
| `Busy` | `6` | No presentation image available yet; retry on a later frame without rebuilding the surface or invalidating resources. |

---

<a id="type-rhi-surfaceswap"></a>

### SurfaceSwap <sub>枚举</sub>

交换效果：`Discard` 或 `Copy`（`Copy` 仅限单样本）。

```cpp
enum class SurfaceSwap
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:32`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L32)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Discard` | `0` | - |
| `Copy` | `1` | - |

---

<a id="type-rhi-swapchain"></a>

### Swapchain <sub>类</sub>

交换链控制器契约：描述、能力查询、健康、原生错误、重建和退役。设备必须比控制器活得久。

> The controller owns presentation parameters and reset sequencing, not the scene, CPU assets or native device lifetime. Device must outlive controller.

```cpp
class Swapchain
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:91`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L91)

**方法**

<details><summary><code>virtual ~Swapchain() = default</code></summary>

</details>

<details><summary><code>virtual SwapchainDesc Description() const = 0</code></summary>

```cpp
auto result = swapchain.Description();
```

</details>

<details><summary><code>virtual SwapchainSupport Query(const SwapchainDesc&) const = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SwapchainDesc&` | - |

```cpp
auto result = swapchain.Query(swapchainDesc);
```

</details>

<details><summary><code>virtual SurfaceHealth Health() const = 0</code></summary>

```cpp
auto result = swapchain.Health();
```

</details>

<details><summary><code>virtual std::int64_t LastNativeError() const</code></summary>

Native diagnostic only; portable callers branch on RebuildResult.

```cpp
auto result = swapchain.LastNativeError();
```

</details>

<details><summary><code>virtual RebuildResult Rebuild(const SwapchainDesc&, RebuildReason) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SwapchainDesc&` | - |
| `-` | `RebuildReason` | - |

```cpp
auto result = swapchain.Rebuild(swapchainDesc, rebuildReason);
```

</details>

<details><summary><code>virtual bool WaitIdle()</code></summary>

Wait for all submitted presentation work without retiring the swapchain. Close paths must call this before releasing resources referenced by the last presented command buffer.

```cpp
auto result = swapchain.WaitIdle();
```

</details>

<details><summary><code>virtual bool Retire() = 0</code></summary>

Terminal: stop old submissions before application replaces the device. Release/rebind caches first when possible; keep CPU assets for reupload.

```cpp
auto result = swapchain.Retire();
```

</details>

---

<a id="type-rhi-swapchaindesc"></a>

### SwapchainDesc <sub>结构体</sub>

交换链完整描述：原生窗口、尺寸、颜色/深度格式、样本/质量、呈现模式、窗口化和交换效果。

```cpp
struct SwapchainDesc
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:36`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L36)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `window` | `NativeWindow` | - | - |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `color` | `SurfaceColor` | `SurfaceColor::Rgba8` | - |
| `depth` | `SurfaceDepth` | `SurfaceDepth::Depth24Stencil8` | - |
| `samples` | `std::uint32_t` | `1` | - |
| `quality` | `std::uint32_t` | `0` | - |
| `present` | `PresentMode` | `PresentMode::VSync` | - |
| `windowed` | `bool` | `true` | - |
| `swap` | `SurfaceSwap` | `SurfaceSwap::Discard` | - |

---

<a id="type-rhi-swapchainsupport"></a>

### SwapchainSupport <sub>结构体</sub>

交换链能力：支持、resize、reset、谁拥有 reset/设备替换，以及质量级别数。

```cpp
struct SwapchainSupport
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:84`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L84)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `supported` | `bool` | `false` | - |
| `resize` | `bool` | `false` | - |
| `reset` | `bool` | `false` | - |
| `controllerOwnsReset` | `bool` | `false` | - |
| `applicationOwnsDeviceReplacement` | `bool` | `true` | - |
| `qualityLevels` | `std::uint32_t` | `0` | - |

---

<a id="type-rhi-vulkansurfacesource"></a>

### VulkanSurfaceSource <sub>结构体</sub>

Vulkan 专用表面源：实例扩展和原生创建回调；RHI 创建并拥有 `VkSurfaceKHR`。

```cpp
struct VulkanSurfaceSource : WindowSurfaceSource
```

来源：[`code/src/render/rhi/include/mikudancestudio/vulkan_surface.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/vulkan_surface.hpp#L12)

继承/实现：`WindowSurfaceSource`

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `instanceExtensions` | `std::vector<std::string>` | - | - |
| `create` | `std::function<std::int32_t(std::uintptr_t, const VulkanProcLookup&, std::uint64_t&)>` | - | - |

---

<a id="type-rhi-windowsurfacesource"></a>

### WindowSurfaceSource <sub>结构体</sub>

宿主窗口/显示/图层的租约与健康回调；不包含任何图形 API 入口点。

> The host owns the native window/display/layer. Physical pixel dimensions are supplied separately by SwapchainDesc; a lease survives all native GPU users. Cocoa = CAMetalLayer*, Win32 = HWND, Android = ANativeWindow*; Xcb/Wayland = window/surface token. No graphics API entry points or instance extensions belong to this contract.

```cpp
struct WindowSurfaceSource
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_surface.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_surface.hpp#L12)

**把宿主窗口交给 RHI**

```cpp
using namespace mikudancestudio::rhi;

std::string reason;
auto surface = CreateWindowSurface(
    /*NativeWindow*/ {WindowSystem::Xcb, windowId},
    /*display*/ connection,
    /*lease*/ hostLease,
    [] { return SurfaceHealth::Ready; },
    reason);
if (!surface)
    return reason;

BackendOptions options;
options.surface = surface; // Vulkan 等后端使用；D3D 可只依赖 SwapchainDesc.window
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `window` | `NativeWindow` | - | - |
| `display` | `std::uintptr_t` | `0` | - |
| `lease` | `std::shared_ptr<void>` | - | - |
| `health` | `std::function<SurfaceHealth()>` | - | - |

---

<a id="type-rhi-windowsystem"></a>

### WindowSystem <sub>枚举</sub>

原生窗口系统：`None`、`Win32`、`Cocoa`、`Xcb`、`Wayland` 或 `Android`。

> Opaque window token interpreted only by the selected backend. No Win32 types.

```cpp
enum class WindowSystem
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:6`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L6)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `None` | `0` | - |
| `Win32` | `1` | - |
| `Cocoa` | `2` | - |
| `Xcb` | `3` | - |
| `Wayland` | `4` | - |
| `Android` | `5` | - |

---

## 别名

- [`VulkanProcLookup`](#type-rhi-vulkanproclookup) = `std::function<void*(const char*)>`

<a id="type-rhi-vulkanproclookup"></a>

### VulkanProcLookup <sub>别名</sub>

Vulkan 过程地址查询函数：输入名称，返回函数指针。

> The host owns the native window and supplies physical pixel dimensions. The lease keeps its display/window/layer alive through device teardown. RHI creates and owns VkSurfaceKHR, swapchains and their synchronization. No Vulkan or platform SDK types cross this boundary.

```cpp
using VulkanProcLookup = std::function<void*(const char*)>;
```

来源：[`code/src/render/rhi/include/mikudancestudio/vulkan_surface.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/vulkan_surface.hpp#L11)

---

## 自由函数

#### `CreateNativeVulkanSurface`

从原生窗口参数直接创建 Vulkan 表面源。

```cpp
std::shared_ptr<const VulkanSurfaceSource> CreateNativeVulkanSurface(NativeWindow, std::uintptr_t display, std::shared_ptr<void> lease, std::function<SurfaceHealth()> health, std::string& reason)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `NativeWindow` | - |
| `display` | `std::uintptr_t` | - |
| `lease` | `std::shared_ptr<void>` | - |
| `health` | `std::function<SurfaceHealth()>` | - |
| `reason` | `std::string&` | - |

返回：`std::shared_ptr<const VulkanSurfaceSource>`

```cpp
auto result = CreateNativeVulkanSurface(nativeWindow, display, lease, health, reason);
```

来源：[`code/src/render/rhi/include/mikudancestudio/vulkan_surface.hpp:22`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/vulkan_surface.hpp#L22)

---

#### `CreateVulkanSurface`

从通用 `WindowSurfaceSource` 创建 Vulkan 专用表面源。

```cpp
std::shared_ptr<const VulkanSurfaceSource> CreateVulkanSurface(std::shared_ptr<const WindowSurfaceSource>, std::string& reason)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `std::shared_ptr<const WindowSurfaceSource>` | - |
| `reason` | `std::string&` | - |

返回：`std::shared_ptr<const VulkanSurfaceSource>`

```cpp
auto result = CreateVulkanSurface(windowSurfaceSource, reason);
```

来源：[`code/src/render/rhi/include/mikudancestudio/vulkan_surface.hpp:17`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/vulkan_surface.hpp#L17)

---

#### `CreateWindowSurface`

校验并创建宿主窗口表面租约源；不创建任何图形 API 表面。

```cpp
inline std::shared_ptr<const WindowSurfaceSource> CreateWindowSurface(NativeWindow window, std::uintptr_t display, std::shared_ptr<void> lease, std::function<SurfaceHealth()> health, std::string& reason)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `window` | `NativeWindow` | - |
| `display` | `std::uintptr_t` | - |
| `lease` | `std::shared_ptr<void>` | - |
| `health` | `std::function<SurfaceHealth()>` | - |
| `reason` | `std::string&` | - |

返回：`std::shared_ptr<const WindowSurfaceSource>`

```cpp
auto result = CreateWindowSurface(window, display, lease, health, reason);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_surface.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_surface.hpp#L25)

---

#### `ValidSwapchainDesc`

检查交换链描述的平台、尺寸、格式和样本组合是否合法。

```cpp
inline bool ValidSwapchainDesc(const SwapchainDesc& d)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `d` | `const SwapchainDesc&` | - |

返回：`bool`

```cpp
auto result = ValidSwapchainDesc(d);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp:46`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp#L46)

---

#### `ValidWindowSurface`

检查窗口表面源是否包含句柄、租约、健康回调和平台显示信息。

```cpp
inline bool ValidWindowSurface(const WindowSurfaceSource& source)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `const WindowSurfaceSource&` | - |

返回：`bool`

```cpp
auto result = ValidWindowSurface(source);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_surface.hpp:18`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_surface.hpp#L18)

---
