# 场景提交与预览

场景层：Prepare/Submit/Collect、窗口预览控制器，以及屏幕纹理历史等场景级产物。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_scene_preview.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_screen_texture.hpp`, `code/src/render/rhi/include/mikudancestudio/screen_capture.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`FrameOutput`](#type-rhi-frameoutput) | 枚举 | `SceneRenderer::Prepare` 的输出用途：离屏或呈现 |
| [`ModelReplayDraw`](#type-rhi-modelreplaydraw) | 结构体 | 一次模型重放绘制：管线、可选通用着色器、资源版本、纹理/target 引用、索引/非索引范围和阴影元数据 |
| [`ModelReplayEvent`](#type-rhi-modelreplayevent) | 结构体 | 重放事件：序号、操作、资源 key、绘制和标签 |
| [`ModelReplayOp`](#type-rhi-modelreplayop) | 枚举 | 重放操作：`Clear`、`PublishResource`、`Draw` 或 `Unsupported` |
| [`ModelReplayResource`](#type-rhi-modelreplayresource) | 结构体 | 不可变重放资源：顶点/索引/纹理、资源 key、布局、格式和字节 |
| [`ModelReplayResult`](#type-rhi-modelreplayresult) | 结构体 | 重放/场景操作结果：`success`、`sequence`、`draws` 和 `reason`，可转 `bool` |
| [`ModelReplayStream`](#type-rhi-modelreplaystream) | 结构体 | CPU 重放流：目标描述、身份、清屏、已知初始化区域、完整性和事件列表 |
| [`PreparedModelFrame`](#type-rhi-preparedmodelframe) | 类 | `SceneRenderer::Prepare` 产出的已准备帧；只能移动，由 Prepare 创建、Submit 消费 |
| [`PreviewDrawTimings`](#type-rhi-previewdrawtimings) | 结构体 | 窗口绘制的 CPU 分段耗时（毫秒），包括准备、提交、Present 和资源回收 |
| [`PreviewState`](#type-rhi-previewstate) | 枚举 | 预览控制器状态：`Closed`、`Ready`、`Suspended`、`Blocked` 或 `Failed` |
| [`RenderTargetReference`](#type-rhi-rendertargetreference) | 结构体 | 帧内可变渲染目标引用：id 与尺寸 |
| [`ReplayResourceKey`](#type-rhi-replayresourcekey) | 结构体 | 重放资源版本 key：`id + version`，用于不可变字节快照 |
| [`ReplayResourceKind`](#type-rhi-replayresourcekind) | 枚举 | 重放资源种类：顶点、索引或纹理 |
| [`ReplayShader`](#type-rhi-replayshader) | 结构体 | 重放绘制使用的通用着色器：管线、常量、采样器和纹理绑定 |
| [`ReplayShaderTextureBinding`](#type-rhi-replayshadertexturebinding) | 结构体 | 通用着色器纹理绑定：槽位、不可变纹理 key、帧内 target 引用或同设备常驻存储纹理句柄 |
| [`ScenePreviewController`](#type-rhi-scenepreviewcontroller) | 类 | 窗口预览的单线程控制器：设备/交换链/场景生命周期、Resize、后端切换、Draw、Block/Resume 和 Close |
| [`SceneRenderer`](#type-rhi-scenerenderer) | 类 | 场景层核心：把 `RenderFrame`/`ModelReplayStream` 校验并准备为 `PreparedModelFrame`，再提交、回收、回读和卸载；单所有者、渲染线程使用 |
| [`SceneRendererStats`](#type-rhi-scenerendererstats) | 结构体 | 场景层上传、目标重建、提交、缓冲池和资源生命周期统计 |
| [`ScreenCaptureKind`](#type-render-screencapturekind) | 枚举 | PMM/MMD 原始屏幕捕获模式：`Disabled`、`FullFrame`、`CropFourByThree`、`BackgroundRefresh` |
| [`ScreenCaptureRect`](#type-render-screencapturerect) | 结构体 | 屏幕捕获矩形（像素，左/上/右/下） |
| [`ScreenTextureConsumer`](#type-rhi-screentextureconsumer) | 结构体 | 屏幕纹理消费者定位：pass 下标和 draw 下标 |
| [`ScreenTextureHistory`](#type-rhi-screentexturehistory) | 类 | 屏幕纹理 CPU 历史游标：`Apply` 修改帧并申请捕获，`Commit` 在提交成功后推进历史；重建或重复准备不推进 |

<a id="type-rhi-frameoutput"></a>

### FrameOutput <sub>枚举</sub>

`SceneRenderer::Prepare` 的输出用途：离屏或呈现。

```cpp
enum class FrameOutput
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp:6`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp#L6)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Offscreen` | `0` | - |
| `Presentation` | `1` | - |

---

<a id="type-rhi-modelreplaydraw"></a>

### ModelReplayDraw <sub>结构体</sub>

一次模型重放绘制：管线、可选通用着色器、资源版本、纹理/target 引用、索引/非索引范围和阴影元数据。

```cpp
struct ModelReplayDraw
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:52`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L52)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `sceneObject` | `std::uint64_t` | `0` | Optional host scene identity, consumed before generic frame assembly. Never used as a native resource key or persisted in GPU caches. |
| `sceneSubset` | `int` | `-1` | - |
| `pipeline` | `ModelPipeline` | - | - |
| `shader` | `std::optional<ReplayShader>` | - | Generic program replaces the legacy material pipeline and its bindings. |
| `vertices` | `ReplayResourceKey` | - | - |
| `indices` | `ReplayResourceKey` | - | - |
| `textures` | `std::array<ReplayResourceKey, 3>` | `{}` | - |
| `targetTextures` | `std::array<RenderTargetReference, 3>` | `{}` | Exactly one source per active stage. Only RenderFrame may resolve these; its pass must declare the initialized, stored target in sampled. |
| `firstIndex` | `std::uint32_t` | `0` | - |
| `indexCount` | `std::uint32_t` | `0` | - |
| `vertexCount` | `std::uint32_t` | `0` | - |
| `indexed` | `bool` | `true` | Indexed: vertexCount bounds every index; nonindexed range fields zero. Nonindexed: no index key/range/vertexCount; firstVertex + drawVertexCount address the published vertex snapshot. Counts are vertices, not primitives. |
| `firstVertex` | `std::uint32_t` | `0` | - |
| `drawVertexCount` | `std::uint32_t` | `0` | - |
| `shadowTarget` | `std::uint64_t` | `0` | Mutable frame target, valid only in RenderFrame and declared by its pass. Kept separate from immutable material upload keys. |
| `shadowCaster` | `std::optional<BatchCull>` | - | CPU producer metadata used to construct the depth pass from the same immutable vertex/index versions as the material pass. |
| `sceneAuxiliary` | `std::optional<render::SceneDrawFamily>` | - | Host outline / projected-shadow geometry has its own MMDPass selection. |

---

<a id="type-rhi-modelreplayevent"></a>

### ModelReplayEvent <sub>结构体</sub>

重放事件：序号、操作、资源 key、绘制和标签。

```cpp
struct ModelReplayEvent
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:86`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L86)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `sequence` | `std::uint64_t` | `0` | - |
| `op` | `ModelReplayOp` | `ModelReplayOp::Unsupported` | - |
| `resource` | `ReplayResourceKey` | - | - |
| `draw` | `ModelReplayDraw` | - | - |
| `label` | `std::string` | - | - |

---

<a id="type-rhi-modelreplayop"></a>

### ModelReplayOp <sub>枚举</sub>

重放操作：`Clear`、`PublishResource`、`Draw` 或 `Unsupported`。

```cpp
enum class ModelReplayOp
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:80`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L80)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Clear` | `0` | - |
| `PublishResource` | `1` | - |
| `Draw` | `2` | - |
| `Unsupported` | `3` | - |

---

<a id="type-rhi-modelreplayresource"></a>

### ModelReplayResource <sub>结构体</sub>

不可变重放资源：顶点/索引/纹理、资源 key、布局、格式和字节。

```cpp
struct ModelReplayResource
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:22`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L22)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `vertexLayout` | `VertexLayout` | `VertexLayout::PositionNormalUv` | - |
| `key` | `ReplayResourceKey` | - | - |
| `kind` | `ReplayResourceKind` | `ReplayResourceKind::Vertices` | - |
| `indexFormat` | `IndexFormat` | `IndexFormat::UInt16` | - |
| `bytes` | `SnapshotBytes` | - | - |
| `texture` | `ModelTextureData` | - | - |

---

<a id="type-rhi-modelreplayresult"></a>

### ModelReplayResult <sub>结构体</sub>

重放/场景操作结果：`success`、`sequence`、`draws` 和 `reason`，可转 `bool`。

```cpp
struct ModelReplayResult
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:108`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L108)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `success` | `bool` | `false` | - |
| `sequence` | `std::uint64_t` | `0` | - |
| `draws` | `std::size_t` | `0` | - |
| `reason` | `std::string` | - | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-rhi-modelreplaystream"></a>

### ModelReplayStream <sub>结构体</sub>

CPU 重放流：目标描述、身份、清屏、已知初始化区域、完整性和事件列表。

```cpp
struct ModelReplayStream
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:93`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L93)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `target` | `HistoryDesc` | - | A clear-only scene has exactly one event and no resources. RGBA8 + D24S8, clear depth=1/stencil=0, one target. |
| `source` | `HistoryIdentity` | - | - |
| `clear` | `ClearColor` | - | - |
| `initializedRegion` | `std::optional<ModelViewport>` | - | Absent: all target pixels known after clear. Native DX9 Clear can cover only its viewport: then pixels outside this rectangle are unspecified. Replay returns a full-size image; compare only this explicitly known area. Every draw viewport must stay inside it; prior contents are not inferred. |
| `complete` | `bool` | `false` | - |
| `resources` | `std::vector<ModelReplayResource>` | - | - |
| `events` | `std::vector<ModelReplayEvent>` | - | - |

---

<a id="type-rhi-preparedmodelframe"></a>

### PreparedModelFrame <sub>类</sub>

`SceneRenderer::Prepare` 产出的已准备帧；只能移动，由 Prepare 创建、Submit 消费。

```cpp
class PreparedModelFrame
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp#L25)

**方法**

<details><summary><code>PreparedModelFrame()</code></summary>

```cpp
PreparedModelFrame instance();
```

</details>

<details><summary><code>~PreparedModelFrame()</code></summary>

</details>

<details><summary><code>PreparedModelFrame(PreparedModelFrame&&) noexcept</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `PreparedModelFrame&&` | - |

```cpp
PreparedModelFrame instance(preparedModelFrame);
```

</details>

<details><summary><code>PreparedModelFrame& operator=(PreparedModelFrame&&) noexcept</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `PreparedModelFrame&&` | - |

</details>

<details><summary><code>PreparedModelFrame(const PreparedModelFrame&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const PreparedModelFrame&` | - |

```cpp
PreparedModelFrame instance(preparedModelFrame);
```

</details>

<details><summary><code>PreparedModelFrame& operator=(const PreparedModelFrame&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const PreparedModelFrame&` | - |

</details>

---

<a id="type-rhi-previewdrawtimings"></a>

### PreviewDrawTimings <sub>结构体</sub>

窗口绘制的 CPU 分段耗时（毫秒），包括准备、提交、Present 和资源回收。成功呈现时还记录单调时钟时间戳。

> CPU wall time in milliseconds. Submit includes any backend acquisition wait.

```cpp
struct PreviewDrawTimings
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_preview.hpp:13`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_preview.hpp#L13)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `prepareMs` | `double` | `0` | - |
| `submitMs` | `double` | `0` | - |
| `presentMs` | `double` | `0` | - |
| `collectMs` | `double` | `0` | - |
| `presentCompletedNs` | `std::int64_t` | `0` | steady clock, set on successful Present |

---

<a id="type-rhi-previewstate"></a>

### PreviewState <sub>枚举</sub>

预览控制器状态：`Closed`、`Ready`、`Suspended`、`Blocked` 或 `Failed`。

```cpp
enum class PreviewState
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_preview.hpp:5`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_preview.hpp#L5)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Closed` | `0` | - |
| `Ready` | `1` | - |
| `Suspended` | `2` | - |
| `Blocked` | `3` | - |
| `Failed` | `4` | - |

---

<a id="type-rhi-rendertargetreference"></a>

### RenderTargetReference <sub>结构体</sub>

帧内可变渲染目标引用：id 与尺寸。尺寸是引用契约的一部分，改变尺寸需要重建 CPU 绘制。

> Mutable RGBA8 product, distinct from immutable upload versions. History survives frames only when explicitly declared by the owning FrameTarget. Dimensions are part of the reference: resizing requires rebuilding CPU draws.

```cpp
struct RenderTargetReference
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:33`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L33)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `target` | `std::uint64_t` | `0` | - |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |

---

<a id="type-rhi-replayresourcekey"></a>

### ReplayResourceKey <sub>结构体</sub>

重放资源版本 key：`id + version`，用于不可变字节快照。

> CPU-owned snapshots, never native handles. A version identifies immutable bytes within one stream. Publish events make versions visible in draw order.

```cpp
struct ReplayResourceKey
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L11)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `id` | `std::uint64_t` | `0` | - |
| `version` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>bool operator<(const ReplayResourceKey& b) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `b` | `const ReplayResourceKey&` | - |

</details>

---

<a id="type-rhi-replayresourcekind"></a>

### ReplayResourceKind <sub>枚举</sub>

重放资源种类：顶点、索引或纹理。

```cpp
enum class ReplayResourceKind
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:17`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L17)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Vertices` | `0` | - |
| `Indices` | `1` | - |
| `Texture` | `2` | - |

---

<a id="type-rhi-replayshader"></a>

### ReplayShader <sub>结构体</sub>

重放绘制使用的通用着色器：管线、常量、采样器和纹理绑定。

```cpp
struct ReplayShader
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:46`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L46)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `pipeline` | `ShaderPipeline` | - | - |
| `constants` | `std::vector<ShaderConstantBinding>` | - | - |
| `samplers` | `std::vector<ShaderSamplerBinding>` | - | - |
| `textures` | `std::vector<ReplayShaderTextureBinding>` | - | - |

---

<a id="type-rhi-replayshadertexturebinding"></a>

### ReplayShaderTextureBinding <sub>结构体</sub>

通用着色器纹理绑定：槽位、不可变纹理 key、帧内 target 引用或同设备常驻存储纹理句柄。

```cpp
struct ReplayShaderTextureBinding
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:37`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L37)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `unsigned` | `0` | - |
| `texture` | `ReplayResourceKey` | - | - |
| `target` | `RenderTargetReference` | - | - |
| `residentTexture` | `Handle` | `{}` | Optional same-device storage/compute texture (Rgba8, Rgba16Float or R32Float). Mutually exclusive with `texture` and `target`; valid only when owned by the submitting Device. |

---

<a id="type-rhi-scenepreviewcontroller"></a>

### ScenePreviewController <sub>类</sub>

窗口预览的单线程控制器：设备/交换链/场景生命周期、Resize、后端切换、Draw、Block/Resume 和 Close。平台宿主只提供窗口和 extent。

> Single render-thread controller. A platform host owns the actual window and forwards its extent; this class owns device replacement and scene lifetime. No legacy GPU objects, capture APIs or platform window types enter this layer.

```cpp
class ScenePreviewController
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_preview.hpp:20`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_preview.hpp#L20)

**打开预览并绘制一帧**

```cpp
using namespace mikudancestudio::rhi;

ScenePreviewController preview;
SwapchainDesc description;
description.window = {WindowSystem::Win32, hwnd};
description.width = 1280;
description.height = 720;
description.present = PresentMode::VSync;

BackendOptions options;
options.backend = DefaultBackend();

if (!preview.Open(description, options))
    return preview.Reason();
if (!preview.Draw(frame))
    return preview.Reason();
preview.Resize(1920, 1080);
preview.Close();
```

**方法**

<details><summary><code>ScenePreviewController() = default</code></summary>

```cpp
ScenePreviewController instance();
```

</details>

<details><summary><code>~ScenePreviewController()</code></summary>

</details>

<details><summary><code>ScenePreviewController(const ScenePreviewController&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ScenePreviewController&` | - |

```cpp
ScenePreviewController instance(scenePreviewController);
```

</details>

<details><summary><code>ScenePreviewController& operator=(const ScenePreviewController&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ScenePreviewController&` | - |

</details>

<details><summary><code>bool Open(const SwapchainDesc&, const BackendOptions&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SwapchainDesc&` | - |
| `-` | `const BackendOptions&` | - |

```cpp
auto result = scenePreviewController.Open(swapchainDesc, backendOptions);
```

</details>

<details><summary><code>bool Resize(std::uint32_t width, std::uint32_t height)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |

```cpp
auto result = scenePreviewController.Resize(width, height);
```

</details>

<details><summary><code>bool ReplaceDevice()</code></summary>

```cpp
auto result = scenePreviewController.ReplaceDevice();
```

</details>

<details><summary><code>bool SwitchBackend(const BackendOptions&)</code></summary>

Rebuild GPU ownership while retaining CPU versions. On creation failure, restore the previous backend and report false with a usable controller.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const BackendOptions&` | - |

```cpp
auto result = scenePreviewController.SwitchBackend(backendOptions);
```

</details>

<details><summary><code>bool SwitchBackend(const SwapchainDesc&, const BackendOptions&)</code></summary>

Cross-API changes use a fresh native window so presentation ownership never overlaps. Create first, then retire the old surface; failed creation leaves the current renderer usable.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SwapchainDesc&` | - |
| `-` | `const BackendOptions&` | - |

```cpp
auto result = scenePreviewController.SwitchBackend(swapchainDesc, backendOptions);
```

</details>

<details><summary><code>bool Draw(const ModelReplayStream&, RgbaImage* acceptanceImage = nullptr)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ModelReplayStream&` | - |
| `acceptanceImage` | `RgbaImage*` | `nullptr` |

```cpp
auto result = scenePreviewController.Draw(modelReplayStream, acceptanceImage);
```

</details>

<details><summary><code>bool Draw(const RenderFrame&, RgbaImage* acceptanceImage = nullptr, PreviewDrawTimings* timings = nullptr)</code></summary>

Caller builds the final target at the current surface extent. Shadow target dimensions and camera inputs are preserved, with no CPU readback.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderFrame&` | - |
| `acceptanceImage` | `RgbaImage*` | `nullptr` |
| `timings` | `PreviewDrawTimings*` | `nullptr` |

```cpp
auto result = scenePreviewController.Draw(renderFrame, acceptanceImage, timings);
```

</details>

<details><summary><code>bool Unload()</code></summary>

```cpp
auto result = scenePreviewController.Unload();
```

</details>

<details><summary><code>bool Close()</code></summary>

```cpp
auto result = scenePreviewController.Close();
```

</details>

<details><summary><code>void Block(const char* reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `const char*` | - |

```cpp
scenePreviewController.Block(reason);
```

</details>

<details><summary><code>void Resume()</code></summary>

```cpp
scenePreviewController.Resume();
```

</details>

<details><summary><code>PreviewState State() const</code></summary>

```cpp
auto result = scenePreviewController.State();
```

</details>

<details><summary><code>const std::string& Reason() const</code></summary>

```cpp
auto result = scenePreviewController.Reason();
```

</details>

<details><summary><code>const std::string& Adapter() const</code></summary>

```cpp
auto result = scenePreviewController.Adapter();
```

</details>

<details><summary><code>Device* GetDevice() const</code></summary>

```cpp
auto result = scenePreviewController.GetDevice();
```

</details>

<details><summary><code>SceneRenderer* GetRenderer() const</code></summary>

```cpp
auto result = scenePreviewController.GetRenderer();
```

</details>

<details><summary><code>const BackendOptions& Options() const</code></summary>

```cpp
auto result = scenePreviewController.Options();
```

</details>

---

<a id="type-rhi-scenerenderer"></a>

### SceneRenderer <sub>类</sub>

场景层核心：把 `RenderFrame`/`ModelReplayStream` 校验并准备为 `PreparedModelFrame`，再提交、回收、回读和卸载；单所有者、渲染线程使用。

> Single owner / render thread. The device must outlive the renderer. Frames are CPU command snapshots, not a second native device or GPU resource owner.

```cpp
class SceneRenderer
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp:41`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp#L41)

**Prepare → Submit → Collect**

```cpp
using namespace mikudancestudio::rhi;

auto native = CreateOffscreenBackendDevice(1280, 720, {});
if (!native)
    return false;

SceneRenderer renderer(*native.device);
PreparedModelFrame prepared;
if (!renderer.Prepare(1, frame, prepared))
    return false;

CompletionToken token;
if (!renderer.Submit(prepared, token))
    return false;
if (!native.device->WaitCompletion(token, 5000) || !renderer.Collect())
    return false;

AttachmentReadback pixels;
if (!renderer.ReadTarget(1, 1, pixels)) // 诊断/验收
    return false;
return renderer.Unload(1);
```

**注意**

- Unload 的 keepTarget 和 keepTarget2 参数可保留最多两个历史目标，同时清理当前帧的资源和版本记录。传入不存在的目标会失败并保留原场景。
- SetReplayPoolBudget 启用已完成的静态顶点、索引和纹理上传缓存。按资源键、描述和全部内容匹配，动态缓冲和在途资源按原规则退役。默认预算为零，Detach 会释放缓存。
- SetTargetPoolBudget 按估算字节数限制空闲渲染目标。默认预算为零。开启后，已完成的帧内目标可以跨场景卸载复用，显式历史与预初始化输入独立分配。
- 目标规格必须完全匹配。设备代次变化会淘汰旧缓存，Detach 会释放整个池。调低预算后的多余资源进入退役队列，由 Collect 回收。

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `BufferSlots` | `unsigned` | `4` | Per logical resource in a single-version stream, including its current allocation. Explicit simultaneous versions raise the bound to active+1. Reuse never overwrites a current version or pending GPU submission. |

**方法**

<details><summary><code>explicit SceneRenderer(Device&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |

```cpp
SceneRenderer instance(device);
```

</details>

<details><summary><code>~SceneRenderer()</code></summary>

</details>

<details><summary><code>SceneRenderer(const SceneRenderer&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SceneRenderer&` | - |

```cpp
SceneRenderer instance(sceneRenderer);
```

</details>

<details><summary><code>SceneRenderer& operator=(const SceneRenderer&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SceneRenderer&` | - |

</details>

<details><summary><code>ModelReplayResult Prepare(std::uint64_t scene, const ModelReplayStream&, PreparedModelFrame&, FrameOutput = FrameOutput::Offscreen)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `scene` | `std::uint64_t` | - |
| `-` | `const ModelReplayStream&` | - |
| `-` | `PreparedModelFrame&` | - |
| `-` | `FrameOutput` | `FrameOutput::Offscreen` |

```cpp
auto result = sceneRenderer.Prepare(scene, modelReplayStream, preparedModelFrame, frameOutput);
```

</details>

<details><summary><code>ModelReplayResult Prepare(std::uint64_t scene, const RenderFrame&, PreparedModelFrame&, FrameOutput = FrameOutput::Offscreen)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `scene` | `std::uint64_t` | - |
| `-` | `const RenderFrame&` | - |
| `-` | `PreparedModelFrame&` | - |
| `-` | `FrameOutput` | `FrameOutput::Offscreen` |

```cpp
auto result = sceneRenderer.Prepare(scene, renderFrame, preparedModelFrame, frameOutput);
```

</details>

<details><summary><code>bool ReadTarget(std::uint64_t scene, std::uint64_t target, AttachmentReadback&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `scene` | `std::uint64_t` | - |
| `target` | `std::uint64_t` | - |
| `-` | `AttachmentReadback&` | - |

```cpp
auto result = sceneRenderer.ReadTarget(scene, target, attachmentReadback);
```

</details>

<details><summary><code>Handle TargetHandle(std::uint64_t scene, std::uint64_t target) const</code></summary>

Native GPU handle of a resident render target in `scene`, or invalid when absent. Allows same-device compute passes in an interleaved RenderGraph to read rendered targets without CPU readback.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `scene` | `std::uint64_t` | - |
| `target` | `std::uint64_t` | - |

```cpp
auto result = sceneRenderer.TargetHandle(scene, target);
```

</details>

<details><summary><code>ModelReplayResult Submit(const PreparedModelFrame&, CompletionToken&)</code></summary>

No target reconstruction, uploads, validation scans, or readback here. A new Prepare for the same scene invalidates the prior prepared frame.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const PreparedModelFrame&` | - |
| `-` | `CompletionToken&` | - |

```cpp
auto result = sceneRenderer.Submit(preparedModelFrame, completionToken);
```

</details>

<details><summary><code>bool Collect()</code></summary>

```cpp
auto result = sceneRenderer.Collect();
```

</details>

<details><summary><code>bool Unload(std::uint64_t scene, std::uint64_t keepTarget = 0, std::uint64_t keepTarget2 = 0)</code></summary>

Retire all frame resources and version stamps. Up to two named history targets can remain resident for the next submission under the same scene ID.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `scene` | `std::uint64_t` | - |
| `keepTarget` | `std::uint64_t` | `0` |
| `keepTarget2` | `std::uint64_t` | `0` |

```cpp
auto result = sceneRenderer.Unload(scene, keepTarget, keepTarget2);
```

</details>

<details><summary><code>void SetTargetPoolBudget(std::size_t bytes)</code></summary>

Opt in to recycling completed, frame-local attachments across scene unloads. The budget covers estimated idle image bytes. Zero disables it.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `bytes` | `std::size_t` | - |

```cpp
sceneRenderer.SetTargetPoolBudget(bytes);
```

</details>

<details><summary><code>void SetReplayPoolBudget(std::size_t bytes)</code></summary>

Optional cache of completed immutable uploads. Namespace/version validation still applies, and a hit requires identical descriptors and payload.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `bytes` | `std::size_t` | - |

```cpp
sceneRenderer.SetReplayPoolBudget(bytes);
```

</details>

<details><summary><code>bool Rebind(Device&, std::uint32_t timeoutMs = 5000)</code></summary>

Wait for old-device work before releasing handles, retain CPU snapshots.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `timeoutMs` | `std::uint32_t` | `5000` |

```cpp
auto result = sceneRenderer.Rebind(device, timeoutMs);
```

</details>

<details><summary><code>bool Detach(std::uint32_t timeoutMs = 5000)</code></summary>

Release old GPU ownership while preserving CPU versions. Required before recreating a removed native device on APIs that reuse per-adapter devices.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `timeoutMs` | `std::uint32_t` | `5000` |

```cpp
auto result = sceneRenderer.Detach(timeoutMs);
```

</details>

<details><summary><code>SceneRendererStats Stats() const</code></summary>

```cpp
auto result = sceneRenderer.Stats();
```

</details>

---

<a id="type-rhi-scenerendererstats"></a>

### SceneRendererStats <sub>结构体</sub>

场景层上传、目标重建、提交、缓冲池和资源生命周期统计。targetCreations 与 targetReuses 分别累计新建与复用次数，pooledTargets 和 pooledTargetBytes 记录空闲目标数量与估算字节数。replayReuses 和 pooledReplayBytes 记录免上传复用次数与缓存估算字节数。

> Scene namespaces must be nonzero and unique while loaded. Versions identify immutable content, not GPU handles. Explicit unload allows namespace reuse.

```cpp
struct SceneRendererStats
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp#L12)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `uploads` | `std::uint64_t` | `0` | - |
| `uploadBytes` | `std::uint64_t` | `0` | - |
| `textureUploads` | `std::uint64_t` | `0` | - |
| `targetRebuilds` | `std::uint64_t` | `0` | - |
| `submissions` | `std::uint64_t` | `0` | - |
| `bufferCreations` | `std::uint64_t` | `0` | - |
| `bufferReuses` | `std::uint64_t` | `0` | - |
| `bufferWaits` | `std::uint64_t` | `0` | - |
| `pooledBuffers` | `std::size_t` | `0` | - |
| `pooledBufferBytes` | `std::size_t` | `0` | - |
| `residentBufferBytes` | `std::size_t` | `0` | - |
| `retiringBufferBytes` | `std::size_t` | `0` | - |
| `peakRetiringResources` | `std::size_t` | `0` | - |
| `residentResources` | `std::size_t` | `0` | - |
| `retiringResources` | `std::size_t` | `0` | - |
| `cpuResources` | `std::size_t` | `0` | - |
| `residentTargets` | `std::size_t` | `0` | - |
| `targetCreations` | `std::uint64_t` | `0` | - |
| `targetReuses` | `std::uint64_t` | `0` | - |
| `pooledTargets` | `std::size_t` | `0` | - |
| `pooledTargetBytes` | `std::size_t` | `0` | - |
| `replayReuses` | `std::uint64_t` | `0` | - |
| `pooledReplayBytes` | `std::size_t` | `0` | - |

---

<a id="type-render-screencapturekind"></a>

### ScreenCaptureKind <sub>枚举</sub>

PMM/MMD 原始屏幕捕获模式：`Disabled`、`FullFrame`、`CropFourByThree`、`BackgroundRefresh`。

> Values are the original PMM/MMD capture modes.

```cpp
enum class ScreenCaptureKind : std::int32_t
```

来源：[`code/src/render/rhi/include/mikudancestudio/screen_capture.hpp:5`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/screen_capture.hpp#L5)

继承/实现：`std`, `::`, `int32_t`

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Disabled` | `0` | - |
| `FullFrame` | `1` | - |
| `CropFourByThree` | `2` | - |
| `BackgroundRefresh` | `3` | - |

---

<a id="type-render-screencapturerect"></a>

### ScreenCaptureRect <sub>结构体</sub>

屏幕捕获矩形（像素，左/上/右/下）。

```cpp
struct ScreenCaptureRect
```

来源：[`code/src/render/rhi/include/mikudancestudio/screen_capture.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/screen_capture.hpp#L11)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `left` | `int` | `0` | - |
| `top` | `int` | `0` | - |
| `right` | `int` | `0` | - |
| `bottom` | `int` | `0` | - |

---

<a id="type-rhi-screentextureconsumer"></a>

### ScreenTextureConsumer <sub>结构体</sub>

屏幕纹理消费者定位：pass 下标和 draw 下标。

```cpp
struct ScreenTextureConsumer
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_screen_texture.hpp:5`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_screen_texture.hpp#L5)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `pass` | `std::size_t` | `0` | - |
| `draw` | `std::size_t` | `0` | - |

---

<a id="type-rhi-screentexturehistory"></a>

### ScreenTextureHistory <sub>类</sub>

屏幕纹理 CPU 历史游标：`Apply` 修改帧并申请捕获，`Commit` 在提交成功后推进历史；重建或重复准备不推进。

> CPU history cursor; GPU resources belong exclusively to SceneRenderer. Apply reads the previous successful capture. Commit only after submission succeeds; rebuilding or repeating a prepared frame never advances history.

```cpp
class ScreenTextureHistory
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_screen_texture.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_screen_texture.hpp#L11)

**申请屏幕历史纹理**

```cpp
using namespace mikudancestudio::rhi;

RenderFrame frame = BuildSceneFrame();
ScreenTextureHistory history;
std::vector<ScreenTextureConsumer> consumers{{/*pass*/ 0, /*draw*/ 0}};

if (!history.Apply(frame, consumers, ScreenCaptureKind::FullFrame,
                   /*finalColor*/ 1, /*background*/ {}, 1024))
    return false;
if (!renderer.Prepare(1, frame, prepared) || !renderer.Submit(prepared, token))
    return false;
history.Commit(); // 只有提交成功后才推进
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `FirstTarget` | `std::uint64_t` | `0xffff000000000001ull` | - |

**方法**

<details><summary><code>bool Apply(RenderFrame& frame, const std::vector<ScreenTextureConsumer>& consumers, render::ScreenCaptureKind mode, std::uint64_t finalColor, RenderTargetReference background = {}, unsigned captureSize = 1024)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `RenderFrame&` | - |
| `consumers` | `const std::vector<ScreenTextureConsumer>&` | - |
| `mode` | `render::ScreenCaptureKind` | - |
| `finalColor` | `std::uint64_t` | - |
| `background` | `RenderTargetReference` | `{}` |
| `captureSize` | `unsigned` | `1024` |

```cpp
auto result = screenTextureHistory.Apply(frame, consumers, mode, finalColor, background, captureSize);
```

</details>

<details><summary><code>void Commit()</code></summary>

```cpp
screenTextureHistory.Commit();
```

</details>

<details><summary><code>void Reset()</code></summary>

```cpp
screenTextureHistory.Reset();
```

</details>

<details><summary><code>std::uint64_t ReadTarget() const</code></summary>

```cpp
auto result = screenTextureHistory.ReadTarget();
```

</details>

---

## 自由函数

#### `ComposeModelReplay`

把后缀绘制追加到完整前缀历史，保留初始 clear 和已知区域；失败不修改输出。

```cpp
ModelReplayResult ComposeModelReplay(const ModelReplayStream& prefix, const ModelReplayStream& suffix, ModelReplayStream& output)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `prefix` | `const ModelReplayStream&` | - |
| `suffix` | `const ModelReplayStream&` | - |
| `output` | `ModelReplayStream&` | - |

返回：`ModelReplayResult`

```cpp
auto result = ComposeModelReplay(prefix, suffix, output);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:130`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L130)

---

#### `RunIndependentRhiPreview`

独立 RHI 预览入口：在旧编辑器/MME/DX9 引导之前运行，拥有自己的导入/会话和原生窗口。

```cpp
int RunIndependentRhiPreview(int argc, wchar_t** argv)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `argc` | `int` | - |
| `argv` | `wchar_t**` | - |

返回：`int`

```cpp
auto result = RunIndependentRhiPreview(argc, argv);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_preview_host.hpp:5`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_preview_host.hpp#L5)

---

#### `ScreenSourceRect`

按捕获模式计算源矩形；四比三裁剪保留原始双精度和向零截断。

```cpp
inline ScreenCaptureRect ScreenSourceRect(ScreenCaptureRect source, ScreenCaptureKind mode)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `ScreenCaptureRect` | - |
| `mode` | `ScreenCaptureKind` | - |

返回：`ScreenCaptureRect`

```cpp
auto result = ScreenSourceRect(source, mode);
```

来源：[`code/src/render/rhi/include/mikudancestudio/screen_capture.hpp:15`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/screen_capture.hpp#L15)

---

#### `ValidateModelReplay`

校验整条重放流（包括边界之后的事件），不修改设备或流，也不做文件格式序列化。

```cpp
ModelReplayResult ValidateModelReplay(const ModelReplayStream&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ModelReplayStream&` | - |

返回：`ModelReplayResult`

```cpp
auto result = ValidateModelReplay(modelReplayStream);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp:117`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp#L117)

---
