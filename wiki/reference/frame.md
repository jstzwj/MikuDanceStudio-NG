# 帧图与渲染通道

RenderFrame 是不可变 CPU 帧快照：目标、资源版本和有序 Pass 都写成数据，交给 SceneRenderer 校验并提交。

头文件：`src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp`, `src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp`, `src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`AttachmentLoad`](#type-rhi-attachmentload) | 枚举 | 附件载入操作：`Load`、`Clear` 或 `Discard` |
| [`AttachmentReadback`](#type-rhi-attachmentreadback) | 结构体 | 附件回读：目标描述和紧密排列的原生值字节 |
| [`AttachmentStore`](#type-rhi-attachmentstore) | 枚举 | 附件存储操作：`Store` 或 `Discard` |
| [`FrameAttachment`](#type-rhi-frameattachment) | 结构体 | 帧图中的附件引用：目标 id、load/store、清屏值和 resolve 目标 |
| [`FramePass`](#type-rhi-framepass) | 结构体 | 一个有序渲染通道：颜色/深度附件、采样目标、绘制列表、MRT 颜色附件和显式 mip 生成操作 |
| [`FrameTarget`](#type-rhi-frametarget) | 结构体 | 帧图中的渲染目标：id、`RenderTextureDesc` 和可选跨帧历史清屏色 |
| [`PassAttachment`](#type-rhi-passattachment) | 结构体 | 原生 Pass 附件：纹理句柄、load/store、清屏值、resolve 目标 |
| [`RenderFrame`](#type-rhi-renderframe) | 结构体 | 一帧的不可变 CPU 描述：目标、资源版本、Pass 和可选最终颜色 |
| [`RenderPassDesc`](#type-rhi-renderpassdesc) | 结构体 | 原生显式渲染通道描述：单颜色/深度、采样纹理和 MRT 颜色列表 |
| [`RenderPassState`](#type-rhi-renderpassstate) | 类 | 后端共享的 Pass 状态跟踪器：注册渲染纹理、校验 Pass、mip 生成、采样/读取权限和初始化状态 |
| [`RenderTextureDesc`](#type-rhi-rendertexturedesc) | 结构体 | 离屏渲染纹理描述：尺寸、格式、访问位、mip/层/样本数 |
| [`SharedFrameTargets`](#type-rhi-sharedframetargets) | 类 | 帧内共享目标注册表：按 CPU 身份声明唯一目标，并发放可解析的租约 |
| [`SharedTargetLease`](#type-rhi-sharedtargetlease) | 结构体 | 共享帧目标租约：identity + epoch |
| [`TextureAccess`](#type-rhi-textureaccess) | 枚举 | 纹理访问位掩码：颜色附件、深度模板附件、采样、拷贝源，可用 `operator\|` 组合 |

<a id="type-rhi-attachmentload"></a>

### AttachmentLoad <sub>枚举</sub>

附件载入操作：`Load`、`Clear` 或 `Discard`。

```cpp
enum class AttachmentLoad
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:31`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L31)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Load` | `0` | - |
| `Clear` | `1` | - |
| `Discard` | `2` | - |

---

<a id="type-rhi-attachmentreadback"></a>

### AttachmentReadback <sub>结构体</sub>

附件回读：目标描述和紧密排列的原生值字节。

```cpp
struct AttachmentReadback
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:73`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L73)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `description` | `RenderTextureDesc` | - | - |
| `bytes` | `std::vector<std::uint8_t>` | - | Tightly packed native-value rows: RGBA8, IEEE binary16 RGBA (8 bytes), IEEE float32 R32, or D24(low)/S8(high). No UNORM conversion for floats. |

---

<a id="type-rhi-attachmentstore"></a>

### AttachmentStore <sub>枚举</sub>

附件存储操作：`Store` 或 `Discard`。

```cpp
enum class AttachmentStore
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:36`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L36)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Store` | `0` | - |
| `Discard` | `1` | - |

---

<a id="type-rhi-frameattachment"></a>

### FrameAttachment <sub>结构体</sub>

帧图中的附件引用：目标 id、load/store、清屏值和 resolve 目标。

```cpp
struct FrameAttachment
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:13`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L13)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `target` | `std::uint64_t` | `0` | - |
| `load` | `AttachmentLoad` | `AttachmentLoad::Clear` | - |
| `store` | `AttachmentStore` | `AttachmentStore::Store` | - |
| `clear` | `ClearColor` | - | - |
| `clearDepth` | `float` | `1` | - |
| `clearStencil` | `std::uint8_t` | `0` | - |
| `resolve` | `std::uint64_t` | `0` | - |

---

<a id="type-rhi-framepass"></a>

### FramePass <sub>结构体</sub>

一个有序渲染通道：颜色/深度附件、采样目标、绘制列表、MRT 颜色附件和显式 mip 生成操作。

```cpp
struct FramePass
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:22`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L22)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `name` | `std::string` | - | - |
| `color` | `std::optional<FrameAttachment>` | - | - |
| `depthStencil` | `std::optional<FrameAttachment>` | - | - |
| `sampled` | `std::vector<std::uint64_t>` | - | - |
| `draws` | `std::vector<ModelReplayDraw>` | - | - |
| `colors` | `std::vector<FrameAttachment>` | - | - |
| `generateMips` | `std::uint64_t` | `0` | A separate operation with no attachments, samples or draws. |

---

<a id="type-rhi-frametarget"></a>

### FrameTarget <sub>结构体</sub>

帧图中的渲染目标：id、`RenderTextureDesc` 和可选跨帧历史清屏色。

```cpp
struct FrameTarget
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:6`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L6)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `id` | `std::uint64_t` | `0` | - |
| `description` | `RenderTextureDesc` | - | - |
| `history` | `std::optional<ClearColor>` | - | Explicit cross-frame RGBA8 history. Initialized to this color after allocation/reset/replacement; ordinary targets remain frame-local. |

---

<a id="type-rhi-passattachment"></a>

### PassAttachment <sub>结构体</sub>

原生 Pass 附件：纹理句柄、load/store、清屏值、resolve 目标。

```cpp
struct PassAttachment
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:40`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L40)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `texture` | `Handle` | - | - |
| `load` | `AttachmentLoad` | `AttachmentLoad::Clear` | - |
| `store` | `AttachmentStore` | `AttachmentStore::Store` | - |
| `clear` | `ClearColor` | - | - |
| `clearDepth` | `float` | `1` | - |
| `clearStencil` | `std::uint8_t` | `0` | - |
| `resolve` | `Handle` | - | Optional single-sample color destination, resolved at EndRenderPass. Same format/extent, distinct resource; the source store is independent. |

---

<a id="type-rhi-renderframe"></a>

### RenderFrame <sub>结构体</sub>

一帧的不可变 CPU 描述：目标、资源版本、Pass 和可选最终颜色。交给 `SceneRenderer` 前必须通过 `ValidateRenderFrame`。

> One CPU snapshot per immutable resource ID. Target IDs are a separate scene namespace and name mutable render products, never immutable upload versions.

```cpp
struct RenderFrame
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:33`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L33)

**构造一个最小帧**

```cpp
using namespace mikudancestudio::rhi;

RenderFrame frame;
frame.finalColor = 1; // 可选：最终颜色输出目标
frame.targets = {{1, {1280, 720, TextureFormat::Rgba8,
                       TextureAccess::ColorAttachment | TextureAccess::CopySource}}};

const float vertices[][8] = {
    {-1, -1, .5f, 0, 0, -1, 0, 0},
    { 3, -1, .5f, 0, 0, -1, 0, 0},
    {-1,  3, .5f, 0, 0, -1, 0, 0}};
ModelReplayResource geometry;
geometry.key = {1, 1};
geometry.bytes.resize(sizeof(vertices));
std::memcpy(geometry.bytes.data(), vertices, sizeof(vertices));
frame.resources = {geometry};

ModelReplayDraw draw;
draw.indexed = false;
draw.vertices = geometry.key;
draw.drawVertexCount = 3;

FramePass pass;
pass.color = FrameAttachment{1};
pass.draws = {draw};
frame.passes = {pass};

if (!ValidateRenderFrame(frame))
    return false;
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `source` | `HistoryIdentity` | - | - |
| `targets` | `std::vector<FrameTarget>` | - | - |
| `resources` | `std::vector<ModelReplayResource>` | - | - |
| `passes` | `std::vector<FramePass>` | - | - |
| `finalColor` | `std::uint64_t` | `0` | Optional final RGBA8 render product. Copied to the selected output after all passes; no CPU readback or implicit scaling. Zero preserves legacy use. |

---

<a id="type-rhi-renderpassdesc"></a>

### RenderPassDesc <sub>结构体</sub>

原生显式渲染通道描述：单颜色/深度、采样纹理和 MRT 颜色列表。`color` 旧拼写不能与 `colors` 混用；同一 Pass 内不允许采样反馈。

```cpp
struct RenderPassDesc
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:51`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L51)

**直接使用 Device 记录一个空 Pass**

```cpp
using namespace mikudancestudio::rhi;

RenderTextureDesc description{256, 256, TextureFormat::Rgba8,
                              TextureAccess::ColorAttachment | TextureAccess::CopySource};
Handle color = device.CreateRenderTexture(description);
if (!color || !device.BeginFrame({0, 0, 0, 1}))
    return false;

RenderPassDesc pass;
pass.color = PassAttachment{color};
const bool recorded = device.BeginRenderPass(pass) && device.EndRenderPass();
return device.EndFrame() && recorded;
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `color` | `std::optional<PassAttachment>` | - | Legacy single-color spelling. Do not combine with colors. |
| `depthStencil` | `std::optional<PassAttachment>` | - | - |
| `sampled` | `std::vector<Handle>` | - | Every render-texture sample must be declared here, including Load passes. Same-pass feedback and reading undefined/discarded contents are invalid. |
| `colors` | `std::vector<PassAttachment>` | - | Dense ordered attachments, mapped to SV_Target0..N-1. Common blend and write-mask state applies to every target; independent blending is absent. |

---

<a id="type-rhi-renderpassstate"></a>

### RenderPassState <sub>类</sub>

后端共享的 Pass 状态跟踪器：注册渲染纹理、校验 Pass、mip 生成、采样/读取权限和初始化状态。

> Shared validation for Null and native backends. The owner registers only successfully created native resources. Validation has no native side effects; initialization is committed at End, after the backend accepts the pass.

```cpp
class RenderPassState
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:82`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L82)

**方法**

<details><summary><code>bool Register(Handle, const RenderTextureDesc&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |
| `-` | `const RenderTextureDesc&` | - |

```cpp
auto result = renderPassState.Register(handle, renderTextureDesc);
```

</details>

<details><summary><code>bool Erase(Handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = renderPassState.Erase(handle);
```

</details>

<details><summary><code>bool Begin(const RenderPassDesc&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderPassDesc&` | - |

```cpp
auto result = renderPassState.Begin(renderPassDesc);
```

</details>

<details><summary><code>bool End()</code></summary>

```cpp
auto result = renderPassState.End();
```

</details>

<details><summary><code>bool CanGenerateMips(Handle) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = renderPassState.CanGenerateMips(handle);
```

</details>

<details><summary><code>bool GenerateMips(Handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = renderPassState.GenerateMips(handle);
```

</details>

<details><summary><code>bool Active() const</code></summary>

```cpp
auto result = renderPassState.Active();
```

</details>

<details><summary><code>bool CanSample(Handle) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = renderPassState.CanSample(handle);
```

</details>

<details><summary><code>bool CanRead(Handle) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = renderPassState.CanRead(handle);
```

</details>

<details><summary><code>const RenderTextureDesc* Description(Handle) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = renderPassState.Description(handle);
```

</details>

<details><summary><code>std::vector<TextureFormat> ColorFormats() const</code></summary>

```cpp
auto result = renderPassState.ColorFormats();
```

</details>

<details><summary><code>unsigned Samples() const</code></summary>

```cpp
auto result = renderPassState.Samples();
```

</details>

<details><summary><code>const RenderPassDesc& Current() const</code></summary>

```cpp
auto result = renderPassState.Current();
```

</details>

<details><summary><code>const std::string& Reason() const</code></summary>

```cpp
auto result = renderPassState.Reason();
```

</details>

<details><summary><code>void InvalidateContents()</code></summary>

```cpp
renderPassState.InvalidateContents();
```

</details>

---

<a id="type-rhi-rendertexturedesc"></a>

### RenderTextureDesc <sub>结构体</sub>

离屏渲染纹理描述：尺寸、格式、访问位、mip/层/样本数。多采样附件只有一级 mip，且不能直接采样或 CPU 传输。

```cpp
struct RenderTextureDesc
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:20`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L20)

**创建可采样颜色目标**

```cpp
using namespace mikudancestudio::rhi;

RenderTextureDesc description;
description.width = 1024;
description.height = 1024;
description.format = TextureFormat::Rgba16Float;
description.access = TextureAccess::ColorAttachment | TextureAccess::Sampled |
                     TextureAccess::CopySource;
Handle target = device.CreateRenderTexture(description);
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `format` | `TextureFormat` | `TextureFormat::Rgba8` | - |
| `access` | `std::uint32_t` | `std::uint32_t(TextureAccess::ColorAttachment)` | - |
| `mips` | `std::uint32_t` | `1` | Single layer; samples are 1/2/4/8. Multisampled attachments have one mip and cannot be sampled or transferred directly. Unsupported ranges are rejected, never silently narrowed. |
| `layers` | `std::uint32_t` | `1` | - |
| `samples` | `std::uint32_t` | `1` | - |

---

<a id="type-rhi-sharedframetargets"></a>

### SharedFrameTargets <sub>类</sub>

帧内共享目标注册表：按 CPU 身份声明唯一目标，并发放可解析的租约。相同身份、相同描述复用同一 target id。

```cpp
class SharedFrameTargets
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp:15`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp#L15)

**多个消费者共享一个中间目标**

```cpp
using namespace mikudancestudio::rhi;

RenderFrame frame;
SharedFrameTargets registry(frame);
std::string reason;
SharedTargetLease producer, consumer;
RenderTextureDesc description{512, 512, TextureFormat::Rgba8,
                              TextureAccess::ColorAttachment | TextureAccess::Sampled};

if (!registry.Declare(1, description, producer, reason) ||
    !registry.Declare(1, description, consumer, reason))
    return false; // 后一个声明复用同一个 target

RenderTargetReference reference;
return registry.Resolve(consumer, reference, reason);
```

**方法**

<details><summary><code>explicit SharedFrameTargets(RenderFrame&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `RenderFrame&` | - |

```cpp
SharedFrameTargets instance(renderFrame);
```

</details>

<details><summary><code>bool Declare(std::uint64_t identity, const RenderTextureDesc&, SharedTargetLease&, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `identity` | `std::uint64_t` | - |
| `-` | `const RenderTextureDesc&` | - |
| `-` | `SharedTargetLease&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = sharedFrameTargets.Declare(identity, renderTextureDesc, sharedTargetLease, reason);
```

</details>

<details><summary><code>bool Resolve(SharedTargetLease, RenderTargetReference&, std::string& reason) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `SharedTargetLease` | - |
| `-` | `RenderTargetReference&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = sharedFrameTargets.Resolve(sharedTargetLease, renderTargetReference, reason);
```

</details>

<details><summary><code>void Reset()</code></summary>

Invalidates all leases, including when a caller starts a replacement frame.

```cpp
sharedFrameTargets.Reset();
```

</details>

---

<a id="type-rhi-sharedtargetlease"></a>

### SharedTargetLease <sub>结构体</sub>

共享帧目标租约：identity + epoch。`SharedFrameTargets::Reset` 或替换帧之后租约失效。

```cpp
struct SharedTargetLease
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp#L12)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `identity` | `std::uint64_t` | `0` | - |
| `epoch` | `std::uint64_t` | `0` | - |

---

<a id="type-rhi-textureaccess"></a>

### TextureAccess <sub>枚举</sub>

纹理访问位掩码：颜色附件、深度模板附件、采样、拷贝源，可用 `operator|` 组合。

```cpp
enum class TextureAccess : std::uint32_t
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L8)

继承/实现：`std`, `::`, `uint32_t`

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `ColorAttachment` | `1` | - |
| `DepthStencilAttachment` | `2` | - |
| `Sampled` | `4` | - |
| `CopySource` | `8` | - |

---

## 自由函数

#### `AppendPostProcess`

原子地追加一个全屏后处理 Pass 并选择其输出。成功时 `frame.finalColor` 变为输出目标。

```cpp
inline bool AppendPostProcess(RenderFrame& frame, std::uint64_t input, std::uint64_t output, unsigned width, unsigned height, PostProcessState effect = {PostProcessMode::Copy})
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `RenderFrame&` | - |
| `input` | `std::uint64_t` | - |
| `output` | `std::uint64_t` | - |
| `width` | `unsigned` | - |
| `height` | `unsigned` | - |
| `effect` | `PostProcessState` | `{PostProcessMode::Copy}` |

返回：`bool`

```cpp
auto result = AppendPostProcess(frame, input, output, width, height, effect);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_post_process.hpp:28`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_post_process.hpp#L28)

---

#### `ApplyFrameMultisampling`

把单样本帧图转换为多重采样附件并解析回原身份；失败保持原帧不变。

```cpp
ModelReplayResult ApplyFrameMultisampling(RenderFrame&, unsigned samples)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `RenderFrame&` | - |
| `samples` | `unsigned` | - |

返回：`ModelReplayResult`

```cpp
auto result = ApplyFrameMultisampling(renderFrame, samples);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:47`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L47)

---

#### `AttachFullscreenTriangle`

把共享的不可变全屏三角形顶点接入绘制。

```cpp
inline bool AttachFullscreenTriangle(RenderFrame& frame, ModelReplayDraw& draw)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `RenderFrame&` | - |
| `draw` | `ModelReplayDraw&` | - |

返回：`bool`

```cpp
auto result = AttachFullscreenTriangle(frame, draw);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_post_process.hpp:7`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_post_process.hpp#L7)

---

#### `ColorAttachments`

返回 Pass 的颜色附件列表（旧 `color` + 新 `colors`）。

```cpp
auto ColorAttachments(const Pass& p)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `p` | `const Pass&` | - |

返回：`auto`

```cpp
auto result = ColorAttachments(p);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:61`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L61)

---

#### `EqualRenderTextureDesc`

比较两个渲染纹理描述是否完全相同。

```cpp
bool EqualRenderTextureDesc(const RenderTextureDesc&, const RenderTextureDesc&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderTextureDesc&` | - |
| `-` | `const RenderTextureDesc&` | - |

返回：`bool`

```cpp
auto result = EqualRenderTextureDesc(renderTextureDesc, renderTextureDesc2);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:30`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L30)

---

#### `FlattenRenderFrame`

把 `RenderFrame` 转成旧资源准备路径使用的 `ModelReplayStream`。

```cpp
ModelReplayStream FlattenRenderFrame(const RenderFrame&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderFrame&` | - |

返回：`ModelReplayStream`

```cpp
auto result = FlattenRenderFrame(renderFrame);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:50`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L50)

---

#### `operator|`

把 `TextureAccess` 位组合成 `uint32_t` 访问掩码。

```cpp
constexpr std::uint32_t operator|(TextureAccess a, TextureAccess b)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `a` | `TextureAccess` | - |
| `b` | `TextureAccess` | - |

返回：`std::uint32_t`

```cpp
auto result = operator|(a, b);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:14`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L14)

---

#### `operator|`

把 `TextureAccess` 位组合成 `uint32_t` 访问掩码。

```cpp
constexpr std::uint32_t operator|(std::uint32_t a, TextureAccess b)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `a` | `std::uint32_t` | - |
| `b` | `TextureAccess` | - |

返回：`std::uint32_t`

```cpp
auto result = operator|(a, b);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:17`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L17)

---

#### `PrimaryAttachment`

返回 Pass 的主附件（颜色优先，其次深度）。

```cpp
const auto* PrimaryAttachment(const Pass& p)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `p` | `const Pass&` | - |

返回：`const auto*`

```cpp
auto result = PrimaryAttachment(p);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:67`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L67)

---

#### `SharedFrameTargetId`

把 CPU 身份转换成共享帧目标的 id；零或越界身份返回 0。

```cpp
inline std::uint64_t SharedFrameTargetId(std::uint64_t identity)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `identity` | `std::uint64_t` | - |

返回：`std::uint64_t`

```cpp
auto result = SharedFrameTargetId(identity);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp#L8)

---

#### `ValidateRenderFrame`

完整校验帧图：目标、资源版本、附件、采样依赖、可见性和最终颜色。只读，不修改输入。

```cpp
ModelReplayResult ValidateRenderFrame(const RenderFrame&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderFrame&` | - |

返回：`ModelReplayResult`

```cpp
auto result = ValidateRenderFrame(renderFrame);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:42`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L42)

---

#### `ValidRenderTextureDesc`

校验渲染纹理描述的尺寸、样本、mip 和访问位。

```cpp
bool ValidRenderTextureDesc(const RenderTextureDesc&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderTextureDesc&` | - |

返回：`bool`

```cpp
auto result = ValidRenderTextureDesc(renderTextureDesc);
```

来源：[`src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:29`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L29)

---

## 常量

### `FramePassLimit`

```cpp
inline constexpr unsigned FramePassLimit = 4096
```

单帧 Pass 数量上限（4096）。
