# 帧图与渲染通道

RenderFrame 是不可变 CPU 帧快照：目标、资源版本和有序 Pass 都写成数据，交给 SceneRenderer 校验并提交。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`AttachmentLoad`](#type-rhi-attachmentload) | 枚举 | 附件载入操作：`Load`、`Clear` 或 `Discard` |
| [`AttachmentReadback`](#type-rhi-attachmentreadback) | 结构体 | 附件回读：目标描述和紧密排列的原生值字节；depth 读取返回深度 aspect 的 4 字节 D32/D24 值 |
| [`AttachmentStore`](#type-rhi-attachmentstore) | 枚举 | 附件存储操作：`Store` 或 `Discard` |
| [`FrameAttachment`](#type-rhi-frameattachment) | 结构体 | 帧图中的附件引用：目标 id、load/store、清屏值和 resolve 目标 |
| [`FrameCopy`](#type-rhi-framecopy) | 结构体 | 将帧内 RGBA8 上传纹理、共享 GPU 缓冲区或同设备驻留 GPU 纹理精确复制到同尺寸、单采样的 RGBA8 颜色目标 |
| [`FrameGraphEdge`](#type-rhi-framegraphedge) | 结构体 | 帧图依赖边：`producer` Pass 先于 `consumer` 访问 `target`，覆盖 RAW/WAR/WAW |
| [`FrameGraphLifetime`](#type-rhi-framegraphlifetime) | 结构体 | 目标生命周期：按输出 Pass 索引记录首次/末次使用、是否被读，用于诊断和临时资源别名规划 |
| [`FrameGraphOptions`](#type-rhi-framegraphoptions) | 结构体 | 帧图编译选项：是否重排独立 Pass、合并相邻 Pass、删除空 Pass、裁剪中间 Store，以及是否保留所有外部可见目标 |
| [`FrameGraphPlan`](#type-rhi-framegraphplan) | 结构体 | 编译后的帧图计划：调度后的 `RenderFrame`、每个输出 Pass 的输入索引、依赖边、目标生命周期和统计 |
| [`FrameGraphScheduleCache`](#type-rhi-framegraphschedulecache) | 类 | 逐帧匹配附件描述和读写依赖，复用调度顺序与生命周期统计 |
| [`FrameGraphStats`](#type-rhi-framegraphstats) | 结构体 | 一次帧图编译的统计：输入/输出 Pass 数、删除/合并/重排数、依赖边数、最大同时存活目标数、别名候选和 Store 裁剪数 |
| [`FramePass`](#type-rhi-framepass) | 结构体 | 一个有序渲染通道：颜色/深度附件、采样目标、绘制列表、MRT 颜色附件、显式 mip 生成或纹理拷贝操作 |
| [`FrameTarget`](#type-rhi-frametarget) | 结构体 | 帧图中的渲染目标，包含 id、RenderTextureDesc、可选跨帧历史清屏色和外部初始化标记 |
| [`PassAttachment`](#type-rhi-passattachment) | 结构体 | 原生 Pass 附件：纹理句柄、load/store、清屏值、resolve 目标 |
| [`RenderFrame`](#type-rhi-renderframe) | 结构体 | 后端渲染帧：targets/resources/passes/finalColor，并支持 shadowOnly 无 RGBA8 最终颜色的阴影输出 |
| [`RenderPassDesc`](#type-rhi-renderpassdesc) | 结构体 | 原生显式渲染通道描述，包含单颜色、深度、采样纹理和 MRT 颜色列表 |
| [`RenderPassState`](#type-rhi-renderpassstate) | 类 | 后端共享的 Pass 状态跟踪器：注册渲染纹理、校验 Pass、mip 生成、采样/读取权限、初始化状态和拷贝后的目标初始化标记 |
| [`RenderTextureDesc`](#type-rhi-rendertexturedesc) | 结构体 | 离屏渲染纹理描述：尺寸、格式、访问位、mip/层/样本数 |
| [`ResidentRgbaTexture`](#type-rhi-residentrgbatexture) | 结构体 | 与提交端使用同一 RHI 设备的不可变 RGBA8 纹理快照 |
| [`SharedFrameTargets`](#type-rhi-sharedframetargets) | 类 | 帧内共享目标注册表：按 CPU 身份声明唯一目标，并发放可解析的租约 |
| [`SharedTargetLease`](#type-rhi-sharedtargetlease) | 结构体 | 共享帧目标租约：identity + epoch |
| [`TextureAccess`](#type-rhi-textureaccess) | 枚举 | 纹理访问位掩码：颜色附件、深度模板附件、采样、拷贝源，可用 `operator\|` 组合 |

<a id="type-rhi-attachmentload"></a>

### AttachmentLoad <sub>枚举</sub>

附件载入操作：`Load`、`Clear` 或 `Discard`。

```cpp
enum class AttachmentLoad
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:32`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L32)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Load` | `0` | - |
| `Clear` | `1` | - |
| `Discard` | `2` | - |

---

<a id="type-rhi-attachmentreadback"></a>

### AttachmentReadback <sub>结构体</sub>

附件回读：目标描述和紧密排列的原生值字节；depth 读取返回深度 aspect 的 4 字节 D32/D24 值。

```cpp
struct AttachmentReadback
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:90`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L90)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:37`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L37)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:16`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L16)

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

<a id="type-rhi-framecopy"></a>

### FrameCopy <sub>结构体</sub>

将帧内 RGBA8 上传纹理、共享 GPU 缓冲区或同设备驻留 GPU 纹理精确复制到同尺寸、单采样的 RGBA8 颜色目标。三种来源互斥，拷贝后目标视为已初始化。

> Exactly one source: a frame-local RGBA8 upload, a shared GPU buffer from a compatible device, or a resident GPU texture on the very same Device.

```cpp
struct FrameCopy
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:35`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L35)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `source` | `ReplayResourceKey` | - | - |
| `destination` | `std::uint64_t` | `0` | - |
| `shared` | `std::shared_ptr<const SharedRgbaBuffer>` | `{}` | - |
| `resident` | `std::shared_ptr<const ResidentRgbaTexture>` | `{}` | - |

---

<a id="type-rhi-framegraphedge"></a>

### FrameGraphEdge <sub>结构体</sub>

帧图依赖边：`producer` Pass 先于 `consumer` 访问 `target`，覆盖 RAW/WAR/WAW。索引对应输入 `RenderFrame::passes`。

```cpp
struct FrameGraphEdge
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp:28`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp#L28)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `producer` | `std::uint32_t` | `0` | - |
| `consumer` | `std::uint32_t` | `0` | - |
| `target` | `std::uint64_t` | `0` | - |

---

<a id="type-rhi-framegraphlifetime"></a>

### FrameGraphLifetime <sub>结构体</sub>

目标生命周期：按输出 Pass 索引记录首次/末次使用、是否被读，用于诊断和临时资源别名规划。

```cpp
struct FrameGraphLifetime
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp:33`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp#L33)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `target` | `std::uint64_t` | `0` | - |
| `firstPass` | `std::uint32_t` | `0` | - |
| `lastPass` | `std::uint32_t` | `0` | - |
| `used` | `bool` | `false` | - |
| `read` | `bool` | `false` | - |

---

<a id="type-rhi-framegraphoptions"></a>

### FrameGraphOptions <sub>结构体</sub>

帧图编译选项：是否重排独立 Pass、合并相邻 Pass、删除空 Pass、裁剪中间 Store，以及是否保留所有外部可见目标。默认开启调度/合并/裁剪，同时保留所有 target，因此 `ReadTarget` 仍可读取任意声明目标。

> Options for the deterministic frame-graph compiler. Transformations are explicit and can be disabled independently; the emitted frame is always revalidated before it is returned.

```cpp
struct FrameGraphOptions
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp:10`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp#L10)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `reorder` | `bool` | `true` | Move independent passes earlier when they write the same target set as the previous pass. Dependent passes never reorder. |
| `mergePasses` | `bool` | `true` | Merge adjacent passes with compatible attachments and load/store state. |
| `cullEmptyPasses` | `bool` | `true` | Drop passes without attachments, samples, mip generation or draws. |
| `trimIntermediateStores` | `bool` | `true` | Turn an intermediate Store into Discard when no later pass reads the contents and a later write replaces the whole target. FinalColor, history and externally visible final stores are retained. |
| `preserveExternalTargets` | `bool` | `true` | Keep every declared target externally visible. When false, only finalColor and history targets are roots; unreferenced writer passes and their now-unused uploads are removed. ReadTarget callers need true. |

---

<a id="type-rhi-framegraphplan"></a>

### FrameGraphPlan <sub>结构体</sub>

编译后的帧图计划：调度后的 `RenderFrame`、每个输出 Pass 的输入索引、依赖边、目标生命周期和统计。失败时为空。

> A compiled plan. `schedule[i]` is the input pass index emitted at position i; merged passes retain the earlier pass index. Edges refer to input indices.

```cpp
struct FrameGraphPlan
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp:48`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp#L48)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `frame` | `RenderFrame` | - | - |
| `schedule` | `std::vector<std::uint32_t>` | - | - |
| `edges` | `std::vector<FrameGraphEdge>` | - | - |
| `lifetimes` | `std::vector<FrameGraphLifetime>` | - | - |
| `stats` | `FrameGraphStats` | - | - |

---

<a id="type-rhi-framegraphschedulecache"></a>

### FrameGraphScheduleCache <sub>类</sub>

逐帧匹配附件描述和读写依赖，复用调度顺序与生命周期统计。每次使用当前帧的绘制参数、上传快照和目标句柄。

> Single-entry cache for ordered graphs. Owns only a structural key, pass indices and scheduling statistics. Dynamic draws and resources are rebound from the caller's frame. Options requiring transformations use the full compiler.

```cpp
class FrameGraphScheduleCache
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp:59`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp#L59)

**方法**

<details><summary><code>ModelReplayResult Compile(RenderFrame&, const FrameGraphOptions&, FrameGraphStats&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `RenderFrame&` | - |
| `-` | `const FrameGraphOptions&` | - |
| `-` | `FrameGraphStats&` | - |

```cpp
auto result = frameGraphScheduleCache.Compile(renderFrame, frameGraphOptions, frameGraphStats);
```

</details>

<details><summary><code>std::uint64_t Hits() const</code></summary>

```cpp
auto result = frameGraphScheduleCache.Hits();
```

</details>

---

<a id="type-rhi-framegraphstats"></a>

### FrameGraphStats <sub>结构体</sub>

一次帧图编译的统计：输入/输出 Pass 数、删除/合并/重排数、依赖边数、最大同时存活目标数、别名候选和 Store 裁剪数。

```cpp
struct FrameGraphStats
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp:39`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp#L39)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `inputPasses` | `std::uint32_t` | `0` | - |
| `outputPasses` | `std::uint32_t` | `0` | - |
| `culledPasses` | `std::uint32_t` | `0` | - |
| `mergedPasses` | `std::uint32_t` | `0` | - |
| `reorderedPasses` | `std::uint32_t` | `0` | - |
| `edges` | `std::uint32_t` | `0` | - |
| `maxLiveTargets` | `std::uint32_t` | `0` | - |
| `transientTargets` | `std::uint32_t` | `0` | - |
| `aliasCandidates` | `std::uint32_t` | `0` | - |
| `trimmedStores` | `std::uint32_t` | `0` | - |

---

<a id="type-rhi-framepass"></a>

### FramePass <sub>结构体</sub>

一个有序渲染通道：颜色/深度附件、采样目标、绘制列表、MRT 颜色附件、显式 mip 生成或纹理拷贝操作。

```cpp
struct FramePass
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:41`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L41)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `name` | `std::string` | - | - |
| `color` | `std::optional<FrameAttachment>` | - | - |
| `depthStencil` | `std::optional<FrameAttachment>` | - | - |
| `sampled` | `std::vector<std::uint64_t>` | - | - |
| `draws` | `std::vector<ModelReplayDraw>` | - | - |
| `colors` | `std::vector<FrameAttachment>` | - | - |
| `generateMips` | `std::uint64_t` | `0` | A separate operation with no attachments, samples or draws. |
| `copy` | `std::optional<FrameCopy>` | - | A separate copy operation with no attachments, samples or draws. `destination` is marked initialized after the copy. |

---

<a id="type-rhi-frametarget"></a>

### FrameTarget <sub>结构体</sub>

帧图中的渲染目标，包含 id、RenderTextureDesc、可选跨帧历史清屏色和外部初始化标记。跨帧历史支持可采样的单级 RGBA8 和 RGBA16F 纹理。

```cpp
struct FrameTarget
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:6`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L6)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `id` | `std::uint64_t` | `0` | - |
| `description` | `RenderTextureDesc` | - | - |
| `history` | `std::optional<ClearColor>` | - | Cross-frame RGBA8 or RGBA16F history. Clear to this color on allocation, reset or replacement. Ordinary targets remain frame-local. |
| `initialized` | `bool` | `false` | The target already contains valid contents at frame entry. Used by imported/persistent targets shared between render graphs. |

---

<a id="type-rhi-passattachment"></a>

### PassAttachment <sub>结构体</sub>

原生 Pass 附件：纹理句柄、load/store、清屏值、resolve 目标。

```cpp
struct PassAttachment
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:41`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L41)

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

后端渲染帧：targets/resources/passes/finalColor，并支持 shadowOnly 无 RGBA8 最终颜色的阴影输出。

> One CPU snapshot per immutable resource ID. Target IDs are a separate scene namespace and name mutable render products, never immutable upload versions.

```cpp
struct RenderFrame
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:55`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L55)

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

**注意**

- shadowOnly=true 时允许没有 RGBA8 finalColor；depth-only shadow producer 使用 DepthStencil + Sampled 目标。
- 普通颜色帧的 finalColor 必须是 RGBA8；shadow target 不能直接作为 finalColor。
- FramePass 的附件、采样目标和资源版本必须显式声明，ValidateRenderFrame 会拒绝未声明引用。

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `source` | `HistoryIdentity` | - | - |
| `targets` | `std::vector<FrameTarget>` | - | - |
| `resources` | `std::vector<ModelReplayResource>` | - | - |
| `passes` | `std::vector<FramePass>` | - | - |
| `finalColor` | `std::uint64_t` | `0` | Optional final RGBA8 render product. Copied to the selected output after all passes; no CPU readback or implicit scaling. Zero preserves legacy use. |
| `shadowOnly` | `bool` | `false` | Shadow-only frames may omit an RGBA8 final color; their outputs are declared shadow targets such as R32Float + depth. |

---

<a id="type-rhi-renderpassdesc"></a>

### RenderPassDesc <sub>结构体</sub>

原生显式渲染通道描述，包含单颜色、深度、采样纹理和 MRT 颜色列表。旧字段 `color` 与 `colors` 互斥，同一 Pass 内禁止采样反馈。`drawCountHint` 提供预计绘制次数，供后端选择并行录制策略。零值使用串行录制。

```cpp
struct RenderPassDesc
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:52`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L52)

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
| `drawCountHint` | `std::uint32_t` | `0` | Scheduling hint only. Zero selects the normal serial recording path. |

---

<a id="type-rhi-renderpassstate"></a>

### RenderPassState <sub>类</sub>

后端共享的 Pass 状态跟踪器：注册渲染纹理、校验 Pass、mip 生成、采样/读取权限、初始化状态和拷贝后的目标初始化标记。

> Shared validation for Null and native backends. The owner registers only successfully created native resources. Validation has no native side effects; initialization is committed at End, after the backend accepts the pass.

```cpp
class RenderPassState
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:99`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L99)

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

<details><summary><code>bool MarkInitialized(Handle)</code></summary>

Mark a registered target initialized without a render pass. Used by operations that fully overwrite a target, such as texture copies.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = renderPassState.MarkInitialized(handle);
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

<details><summary><code>bool CanSampleOutsidePass(Handle) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = renderPassState.CanSampleOutsidePass(handle);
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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:21`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L21)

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

<a id="type-rhi-residentrgbatexture"></a>

### ResidentRgbaTexture <sub>结构体</sub>

与提交端使用同一 RHI 设备的不可变 RGBA8 纹理快照。生产者完成写入后提供共享生命周期租约，确保帧、预备帧或进行中的拷贝持有引用期间纹理仍然有效且内容不变。

> Completed, immutable level-zero RGBA8 snapshot on the submitting Device. The producer supplies a shared lifetime lease that keeps the texture alive and unchanged until all referencing frames, prepared frames and in-flight copies release it. The producer must complete writes before publishing it.

```cpp
struct ResidentRgbaTexture
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:29`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L29)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `texture` | `Handle` | - | - |
| `width` | `unsigned` | `0` | - |
| `height` | `unsigned` | `0` | - |

---

<a id="type-rhi-sharedframetargets"></a>

### SharedFrameTargets <sub>类</sub>

帧内共享目标注册表：按 CPU 身份声明唯一目标，并发放可解析的租约。相同身份、相同描述复用同一 target id。

```cpp
class SharedFrameTargets
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp:15`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp#L15)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp#L12)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:9`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L9)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_post_process.hpp:28`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_post_process.hpp#L28)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:72`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L72)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_post_process.hpp:7`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_post_process.hpp#L7)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:64`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L64)

---

#### `CompileRenderGraph`

编译帧图：从附件/采样/mip/load 推导 RAW/WAR/WAW 依赖，按依赖拓扑调度，可选合并 Pass、裁剪无用 Store 和删除不可达 Pass，最后用 `ValidateRenderFrame` 校验输出。

```cpp
ModelReplayResult CompileRenderGraph(const RenderFrame&, const FrameGraphOptions&, FrameGraphPlan&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderFrame&` | - |
| `-` | `const FrameGraphOptions&` | - |
| `-` | `FrameGraphPlan&` | - |

返回：`ModelReplayResult`

```cpp
auto result = CompileRenderGraph(renderFrame, frameGraphOptions, frameGraphPlan);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp:75`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp#L75)

---

#### `CompileRenderGraph`

编译帧图：从附件/采样/mip/load 推导 RAW/WAR/WAW 依赖，按依赖拓扑调度，可选合并 Pass、裁剪无用 Store 和删除不可达 Pass，最后用 `ValidateRenderFrame` 校验输出。

```cpp
ModelReplayResult CompileRenderGraph(RenderFrame&, const FrameGraphOptions&, FrameGraphStats* = nullptr)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `RenderFrame&` | - |
| `-` | `const FrameGraphOptions&` | - |
| `-` | `FrameGraphStats*` | `nullptr` |

返回：`ModelReplayResult`

```cpp
auto result = CompileRenderGraph(renderFrame, frameGraphOptions, data);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp:77`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp#L77)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:31`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L31)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:75`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L75)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:15`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L15)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:18`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L18)

---

#### `PrimaryAttachment`

返回 Pass 的主附件（颜色优先，其次深度）。

```cpp
auto PrimaryAttachment(const Pass& p) -> const typename decltype(p.colors)::value_type*
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `p` | `const Pass&` | - |

返回：`auto`

```cpp
auto result = PrimaryAttachment(p);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:71`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L71)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shared_targets.hpp#L8)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp:67`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp#L67)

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

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp:30`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp#L30)

---

## 常量

### `FramePassLimit`

```cpp
inline constexpr unsigned FramePassLimit = 4096
```

单帧 Pass 数量上限（4096）。
