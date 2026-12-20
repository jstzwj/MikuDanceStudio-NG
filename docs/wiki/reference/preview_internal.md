# 交互预览内部实现

应用内部的同设备预览接线，不属于公开 API；设备、借用上下文及帧租约有严格的线程和生命周期约束。

头文件：`code/src/render/rt/rt_resident_preview.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`ResidentScheme3Preview`](#type-rt-residentscheme3preview) | 类 | 在 Vulkan 呈现设备上保存 Scheme 3 累积、降噪资源和不可变 RGBA8 快照池 |

<a id="type-rt-residentscheme3preview"></a>

### ResidentScheme3Preview <sub>类</sub>

在 Vulkan 呈现设备上保存 Scheme 3 累积、降噪资源和不可变 RGBA8 快照池。仅由设备所有者线程使用，在设备退出前释放。

> Device-owner-thread state, released before its borrowed device is retired. A snapshot is immutable for the lifetime of the FrameCopy lease.

```cpp
class ResidentScheme3Preview
```

来源：[`code/src/render/rt/rt_resident_preview.hpp:10`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rt/rt_resident_preview.hpp#L10)

**方法**

<details><summary><code>explicit ResidentScheme3Preview(rhi::Device&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `rhi::Device&` | - |

```cpp
ResidentScheme3Preview instance(device);
```

</details>

<details><summary><code>~ResidentScheme3Preview()</code></summary>

</details>

<details><summary><code>ResidentScheme3Preview(const ResidentScheme3Preview&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ResidentScheme3Preview&` | - |

```cpp
ResidentScheme3Preview instance(residentScheme3Preview);
```

</details>

<details><summary><code>ResidentScheme3Preview& operator=(const ResidentScheme3Preview&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ResidentScheme3Preview&` | - |

</details>

<details><summary><code>bool Advance(const std::shared_ptr<ReferencePreview>& owner, const RtScene*, const RtCamera*, const Float3* sun, const RtRenderOptions&, const rhi::BackendOptions&, unsigned width, unsigned height, Result&, std::string& engine, std::string& reason, const std::atomic_bool* cancelled)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `owner` | `const std::shared_ptr<ReferencePreview>&` | - |
| `-` | `const RtScene*` | - |
| `-` | `const RtCamera*` | - |
| `sun` | `const Float3*` | - |
| `-` | `const RtRenderOptions&` | - |
| `-` | `const rhi::BackendOptions&` | - |
| `width` | `unsigned` | - |
| `height` | `unsigned` | - |
| `-` | `Result&` | - |
| `engine` | `std::string&` | - |
| `reason` | `std::string&` | - |
| `cancelled` | `const std::atomic_bool*` | - |

```cpp
auto result = residentScheme3Preview.Advance(owner, data, data2, sun, rtRenderOptions, backendOptions, width, height, result, engine, reason, cancelled);
```

</details>

<details><summary><code>void Collect()</code></summary>

```cpp
residentScheme3Preview.Collect();
```

</details>

**嵌套类型**：`Result`

---

## 嵌套类型

<a id="type-rt-residentscheme3preview-result"></a>

### ResidentScheme3Preview::Result <sub>结构体</sub>

一次 GPU 预览推进的结果，包括持有不可变快照的共享租约以及当前累积样本数。

```cpp
struct Result
```

来源：[`code/src/render/rt/rt_resident_preview.hpp:17`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rt/rt_resident_preview.hpp#L17)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `image` | `std::shared_ptr<const rhi::ResidentRgbaTexture>` | - | - |
| `samples` | `unsigned` | `0` | - |

---

## 别名

- [`ResidentPreviewDispatch`](#type-rt-residentpreviewdispatch) = `std::function<bool(const std::function<bool(ResidentScheme3Preview&)>&)>`

<a id="type-rt-residentpreviewdispatch"></a>

### ResidentPreviewDispatch <sub>别名</sub>

调度同设备 GPU 工作的同步回调；场景烘焙和独立设备回退留在发起任务的线程。

> Runs only the same-device GPU work on the device owner. Scene cooking and the independent fallback renderer remain on the calling worker.

```cpp
using ResidentPreviewDispatch = std::function<bool(const std::function<bool(ResidentScheme3Preview&)>&)>;
```

来源：[`code/src/render/rt/rt_resident_preview.hpp:34`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rt/rt_resident_preview.hpp#L34)

---

## 自由函数

#### `TraceSceneFrameResident`

优先在呈现设备上生成交互光追快照；不支持时沿用独立设备或 CPU 路径，保持同一帧描述。

```cpp
bool TraceSceneFrameResident(const SceneRenderList&, const SceneDisplayOptions&, const std::filesystem::path&, rhi::RenderFrame&, std::string&, const rhi::BackendOptions&, const std::atomic_bool*, const std::shared_ptr<rt::ReferencePreview>&, bool restart, bool cameraOnly, const rt::ResidentPreviewDispatch&, // Document renderWidth/renderHeight; zero keeps the // viewport-derived bounded fallback. unsigned previewWidth = 0, unsigned previewHeight = 0)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SceneRenderList&` | - |
| `-` | `const SceneDisplayOptions&` | - |
| `-` | `const std::filesystem::path&` | - |
| `-` | `rhi::RenderFrame&` | - |
| `-` | `std::string&` | - |
| `-` | `const rhi::BackendOptions&` | - |
| `-` | `const std::atomic_bool*` | - |
| `-` | `const std::shared_ptr<rt::ReferencePreview>&` | - |
| `restart` | `bool` | - |
| `cameraOnly` | `bool` | - |
| `-` | `const rt::ResidentPreviewDispatch&` | - |
| `previewWidth` | `unsigned` | `0` |
| `previewHeight` | `unsigned` | `0` |

返回：`bool`

```cpp
auto result = TraceSceneFrameResident(sceneRenderList, sceneDisplayOptions, path, renderFrame, string, backendOptions, flag, referencePreview, restart, cameraOnly, residentPreviewDispatch, previewWidth, previewHeight);
```

来源：[`code/src/render/rt/rt_resident_preview.hpp:41`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rt/rt_resident_preview.hpp#L41)

---
