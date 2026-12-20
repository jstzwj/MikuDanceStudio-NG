# 资源描述

句柄、缓冲区、纹理、采样器和显式历史状态。所有描述都是值语义，创建后由设备返回带 generation 的弱句柄。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`AccelerationStructureGeometry`](#type-rhi-accelerationstructuregeometry) | 结构体 | 光线追踪底层加速结构（BLAS）的三角形几何输入：对象空间 float3 顶点位置、可选 uint32 索引与不透明标记 |
| [`AccelerationStructureInstance`](#type-rhi-accelerationstructureinstance) | 结构体 | 光线追踪顶层加速结构（TLAS）的实例描述：引用 BLAS 句柄、3×4 行主序仿射变换矩阵、customIndex、可见性掩码与强制不透明标记 |
| [`BufferDesc`](#type-rhi-bufferdesc) | 结构体 | 创建缓冲区的描述：用途、字节数、动态标记、索引格式，以及 storage 缓冲区的结构化元素步长（0 表示原始字节视图） |
| [`BufferUsage`](#type-rhi-bufferusage) | 枚举 | 缓冲区用途：顶点、索引、常量或 storage（结构化）缓冲区 |
| [`ClearColor`](#type-rhi-clearcolor) | 结构体 | RGBA 浮点清屏颜色，默认不透明黑 |
| [`ColorResolveRule`](#type-rhi-colorresolverule) | 枚举 | 多重采样历史颜色的解析规则：不解析、线性 UNORM 或 sRGB |
| [`ComputeToken`](#type-rhi-computetoken) | 结构体 | 异步 compute 的完成令牌：设备 identity 与单调值，用于 PollCompute/WaitCompute |
| [`Handle`](#type-rhi-handle) | 结构体 | 设备资源的弱句柄：`index`、`generation` 与 `device` 共同防止悬空和跨设备误用 |
| [`HistoryAccess`](#type-rhi-historyaccess) | 枚举 | 历史捕获/恢复的实现方式：原生、驱动扩展、绘制重放或不支持 |
| [`HistoryCapabilities`](#type-rhi-historycapabilities) | 结构体 | 设备显式历史能力：颜色/深度/模板的捕获与恢复、逐样本、解析颜色、线性/sRGB 解析和完整绘制重放 |
| [`HistoryData`](#type-rhi-historydata) | 结构体 | 一次历史捕获的 CPU 数据：描述、身份、RGBA 字节和 depth/stencil 字节 |
| [`HistoryDesc`](#type-rhi-historydesc) | 结构体 | 显式跨帧历史的完整描述：尺寸、样本数、表示方式、解析规则、颜色/深度/模板通道和样本模式身份 |
| [`HistoryIdentity`](#type-rhi-historyidentity) | 结构体 | 历史数据的身份：场景、帧、绘制序号、源设备和设备 epoch |
| [`HistoryReplayBoundary`](#type-rhi-historyreplayboundary) | 结构体 | 绘制重放计划的边界：目标描述、事件数量、是否从 clear 开始，以及事件/资源是否完整记录且受支持 |
| [`HistoryReplayEvent`](#type-rhi-historyreplayevent) | 枚举 | 历史重放事件类型：`Clear`、`Draw`、`TargetChange` 或 `ResourceUpdate` |
| [`HistoryRepresentation`](#type-rhi-historyrepresentation) | 枚举 | 历史存储表示：单样本、逐样本或解析后颜色 |
| [`HistoryResult`](#type-rhi-historyresult) | 枚举 | 历史捕获/恢复结果：成功、不支持、参数非法或设备丢失 |
| [`IndexFormat`](#type-rhi-indexformat) | 枚举 | 索引格式：16 位或 32 位无符号整数 |
| [`SamplerAddress`](#type-rhi-sampleraddress) | 枚举 | 采样寻址方式：Wrap、Clamp 或透明边框 |
| [`SamplerDesc`](#type-rhi-samplerdesc) | 结构体 | 采样器描述：min/mag/mip 过滤、UV 寻址、各向异性和 mip 使用开关 |
| [`SamplerFilter`](#type-rhi-samplerfilter) | 枚举 | 采样过滤方式：Point、Linear 或 Anisotropic |
| [`SharedRgbaBuffer`](#type-rhi-sharedrgbabuffer) | 结构体 | 已完成写入的不可变 RGBA8 显存快照 |
| [`SubmissionIdentity`](#type-rhi-submissionidentity) | 结构体 | 一次绘制的提交身份：设备 identity 与 epoch |
| [`TextureDesc`](#type-rhi-texturedesc) | 结构体 | 创建纹理的描述：宽高、格式、mip 策略和 storage/UAV 标记 |
| [`TextureFormat`](#type-rhi-textureformat) | 枚举 | 纹理格式：`Rgba8`、`Depth24Stencil8`、`R32Float`、`Rgba16Float`、附件专用 `DepthStencil`、`R8Unorm`，以及双通道 8 位的 `Rg8Unorm` 和单通道半浮点的 `R16Float` |
| [`TextureFormatCapabilities`](#type-rhi-textureformatcapabilities) | 结构体 | 某纹理格式的能力：渲染、采样、混合、回读、渲染 mip，以及支持的附件样本数位集 |
| [`TexturePixels`](#type-rhi-texturepixels) | 结构体 | CPU 侧纹理上传视图：指针、行跨度和总字节数 |
| [`TextureResidency`](#type-rhi-textureresidency) | 枚举 | 设备替换/reset 后已有纹理的驻留判定：不可用、保留、需要重传或被新设备替换 |

<a id="type-rhi-accelerationstructuregeometry"></a>

### AccelerationStructureGeometry <sub>结构体</sub>

光线追踪底层加速结构（BLAS）的三角形几何输入：对象空间 float3 顶点位置、可选 uint32 索引与不透明标记。

```cpp
struct AccelerationStructureGeometry
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:515`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L515)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `positions` | `const float*` | `nullptr` | Tightly or strided packed float3 vertex positions in object space. |
| `vertexCount` | `std::uint32_t` | `0` | - |
| `vertexStride` | `std::uint32_t` | `12` | - |
| `indices` | `const std::uint32_t*` | `nullptr` | Optional uint32 triangle indices (3 per triangle). When null, vertices are consumed sequentially as triangles. |
| `indexCount` | `std::uint32_t` | `0` | - |
| `opaque` | `bool` | `true` | - |

---

<a id="type-rhi-accelerationstructureinstance"></a>

### AccelerationStructureInstance <sub>结构体</sub>

光线追踪顶层加速结构（TLAS）的实例描述：引用 BLAS 句柄、3×4 行主序仿射变换矩阵、customIndex、可见性掩码与强制不透明标记。

```cpp
struct AccelerationStructureInstance
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:526`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L526)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `blas` | `Handle` | - | - |
| `transform` | `float` | `{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}` | Row-major 3x4 affine object-to-world transform (identity by default). |
| `customIndex` | `std::uint32_t` | `0` | - |
| `mask` | `std::uint8_t` | `0xFF` | - |
| `forceOpaque` | `bool` | `true` | - |

---

<a id="type-rhi-bufferdesc"></a>

### BufferDesc <sub>结构体</sub>

创建缓冲区的描述：用途、字节数、动态标记、索引格式，以及 storage 缓冲区的结构化元素步长（0 表示原始字节视图）。

```cpp
struct BufferDesc
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:369`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L369)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `usage` | `BufferUsage` | `BufferUsage::Vertex` | - |
| `size` | `std::size_t` | `0` | - |
| `dynamic` | `bool` | `false` | - |
| `indexFormat` | `IndexFormat` | `IndexFormat::UInt16` | - |
| `stride` | `std::uint32_t` | `0` | Element stride for BufferUsage::Storage. Nonzero declares a structured buffer; zero keeps a raw byte view. Structured compute bindings require the stride the shader declares, so a backend must not guess it. |

---

<a id="type-rhi-bufferusage"></a>

### BufferUsage <sub>枚举</sub>

缓冲区用途：顶点、索引、常量或 storage（结构化）缓冲区。

```cpp
enum class BufferUsage
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L25)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Vertex` | `0` | - |
| `Index` | `1` | - |
| `Uniform` | `2` | - |
| `Storage` | `3` | - |

---

<a id="type-rhi-clearcolor"></a>

### ClearColor <sub>结构体</sub>

RGBA 浮点清屏颜色，默认不透明黑。

```cpp
struct ClearColor
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:436`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L436)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `red` | `float` | `0` | - |
| `green` | `float` | `0` | - |
| `blue` | `float` | `0` | - |
| `alpha` | `float` | `1` | - |

---

<a id="type-rhi-colorresolverule"></a>

### ColorResolveRule <sub>枚举</sub>

多重采样历史颜色的解析规则：不解析、线性 UNORM 或 sRGB。

```cpp
enum class ColorResolveRule
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:153`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L153)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `None` | `0` | - |
| `LinearUnorm` | `1` | - |
| `Srgb` | `2` | - |

---

<a id="type-rhi-computetoken"></a>

### ComputeToken <sub>结构体</sub>

异步 compute 的完成令牌：设备 identity 与单调值，用于 PollCompute/WaitCompute。

```cpp
struct ComputeToken
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:511`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L511)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `device` | `std::uint64_t` | `0` | - |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-rhi-handle"></a>

### Handle <sub>结构体</sub>

设备资源的弱句柄：`index`、`generation` 与 `device` 共同防止悬空和跨设备误用。`operator bool` 同时要求 `generation` 与 `device` 非零。

```cpp
struct Handle
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:406`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L406)

**创建、使用并销毁纹理**

```cpp
using namespace mikudancestudio::rhi;

TextureDesc desc;
desc.width = 256;
desc.height = 256;
desc.format = TextureFormat::Rgba8;

Handle texture = device.CreateTexture(desc);
if (!texture)
    return; // 分配失败
device.BindTexture(0, texture);
device.DrawIndexed(draw);
device.Destroy(texture);
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `index` | `std::uint32_t` | `0` | - |
| `generation` | `std::uint32_t` | `0` | - |
| `device` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-rhi-historyaccess"></a>

### HistoryAccess <sub>枚举</sub>

历史捕获/恢复的实现方式：原生、驱动扩展、绘制重放或不支持。

```cpp
enum class HistoryAccess
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:158`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L158)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Unsupported` | `0` | - |
| `Native` | `1` | - |
| `DriverExtension` | `2` | - |
| `DrawReplay` | `3` | - |

---

<a id="type-rhi-historycapabilities"></a>

### HistoryCapabilities <sub>结构体</sub>

设备显式历史能力：颜色/深度/模板的捕获与恢复、逐样本、解析颜色、线性/sRGB 解析和完整绘制重放。默认全部不支持，后端只报告已实现的操作。

```cpp
struct HistoryCapabilities
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:179`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L179)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `colorCapture` | `HistoryAccess` | `HistoryAccess::Unsupported` | - |
| `depthCapture` | `HistoryAccess` | `HistoryAccess::Unsupported` | - |
| `stencilCapture` | `HistoryAccess` | `HistoryAccess::Unsupported` | - |
| `colorRestore` | `HistoryAccess` | `HistoryAccess::Unsupported` | - |
| `depthRestore` | `HistoryAccess` | `HistoryAccess::Unsupported` | - |
| `stencilRestore` | `HistoryAccess` | `HistoryAccess::Unsupported` | - |
| `perSampleCapture` | `bool` | `false` | - |
| `perSampleRestore` | `bool` | `false` | - |
| `resolvedColorCapture` | `bool` | `false` | - |
| `linearResolve` | `bool` | `false` | - |
| `srgbResolve` | `bool` | `false` | - |
| `completeDrawReplay` | `bool` | `false` | A replay planner can populate this only after ALL preceding draws, clears and target changes have supported, ordered representations. |
| `maxSamples` | `std::uint32_t` | `1` | - |

---

<a id="type-rhi-historydata"></a>

### HistoryData <sub>结构体</sub>

一次历史捕获的 CPU 数据：描述、身份、RGBA 字节和 depth/stencil 字节。

```cpp
struct HistoryData
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:197`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L197)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `description` | `HistoryDesc` | - | - |
| `identity` | `HistoryIdentity` | - | - |
| `rgba` | `std::vector<std::uint8_t>` | - | Texel-major, then sample-major. RGBA8 and packed D24(low)/S8(high). ResolvedColor stores ONE RGBA per pixel and no depth/stencil plane. |
| `depthStencil` | `std::vector<std::uint32_t>` | - | - |

---

<a id="type-rhi-historydesc"></a>

### HistoryDesc <sub>结构体</sub>

显式跨帧历史的完整描述：尺寸、样本数、表示方式、解析规则、颜色/深度/模板通道和样本模式身份。

```cpp
struct HistoryDesc
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:170`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L170)

**捕获单样本历史**

```cpp
using namespace mikudancestudio::rhi;

HistoryDesc description;
description.width = 1280;
description.height = 720;
description.representation = HistoryRepresentation::SingleSample;
description.color = description.depth = description.stencil = true;

if (!CanCaptureHistory(device.HistoryFeatures(), description))
    return false;
HistoryData data;
return device.CaptureHistory(description, data) == HistoryResult::Success;
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `samples` | `std::uint32_t` | `1` | - |
| `quality` | `std::uint32_t` | `0` | - |
| `representation` | `HistoryRepresentation` | `HistoryRepresentation::SingleSample` | - |
| `resolve` | `ColorResolveRule` | `ColorResolveRule::None` | - |
| `color` | `bool` | `true` | - |
| `depth` | `bool` | `true` | - |
| `stencil` | `bool` | `true` | - |
| `samplePattern` | `std::uint64_t` | `0` | Numeric sample index alone does not identify sample locations. Backends must agree on a nonzero pattern identity for exact per-sample transfer. |

---

<a id="type-rhi-historyidentity"></a>

### HistoryIdentity <sub>结构体</sub>

历史数据的身份：场景、帧、绘制序号、源设备和设备 epoch。

```cpp
struct HistoryIdentity
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:194`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L194)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `scene` | `std::uint64_t` | `0` | - |
| `frame` | `std::uint64_t` | `0` | - |
| `drawSequence` | `std::uint64_t` | `0` | - |
| `sourceDevice` | `std::uint64_t` | `0` | - |
| `deviceEpoch` | `std::uint64_t` | `0` | - |

---

<a id="type-rhi-historyreplayboundary"></a>

### HistoryReplayBoundary <sub>结构体</sub>

绘制重放计划的边界：目标描述、事件数量、是否从 clear 开始，以及事件/资源是否完整记录且受支持。

```cpp
struct HistoryReplayBoundary
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:211`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L211)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `identity` | `HistoryIdentity` | - | - |
| `target` | `HistoryDesc` | - | - |
| `eventCount` | `std::uint64_t` | `0` | - |
| `startsAtClear` | `bool` | `false` | - |
| `allEventsRecorded` | `bool` | `false` | - |
| `allResourcesVersioned` | `bool` | `false` | - |
| `allEventsSupported` | `bool` | `false` | - |

---

<a id="type-rhi-historyreplayevent"></a>

### HistoryReplayEvent <sub>枚举</sub>

历史重放事件类型：`Clear`、`Draw`、`TargetChange` 或 `ResourceUpdate`。

```cpp
enum class HistoryReplayEvent
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:205`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L205)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Clear` | `0` | - |
| `Draw` | `1` | - |
| `TargetChange` | `2` | - |
| `ResourceUpdate` | `3` | - |

---

<a id="type-rhi-historyrepresentation"></a>

### HistoryRepresentation <sub>枚举</sub>

历史存储表示：单样本、逐样本或解析后颜色。

```cpp
enum class HistoryRepresentation
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:148`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L148)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `SingleSample` | `0` | - |
| `PerSample` | `1` | - |
| `ResolvedColor` | `2` | - |

---

<a id="type-rhi-historyresult"></a>

### HistoryResult <sub>枚举</sub>

历史捕获/恢复结果：成功、不支持、参数非法或设备丢失。

```cpp
enum class HistoryResult
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:164`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L164)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Success` | `0` | - |
| `Unsupported` | `1` | - |
| `Invalid` | `2` | - |
| `DeviceLost` | `3` | - |

---

<a id="type-rhi-indexformat"></a>

### IndexFormat <sub>枚举</sub>

索引格式：16 位或 32 位无符号整数。

```cpp
enum class IndexFormat
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:31`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L31)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `UInt16` | `0` | - |
| `UInt32` | `1` | - |

---

<a id="type-rhi-sampleraddress"></a>

### SamplerAddress <sub>枚举</sub>

采样寻址方式：Wrap、Clamp 或透明边框。

```cpp
enum class SamplerAddress
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:289`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L289)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Wrap` | `0` | - |
| `Clamp` | `1` | - |
| `TransparentBorder` | `2` | - |

---

<a id="type-rhi-samplerdesc"></a>

### SamplerDesc <sub>结构体</sub>

采样器描述：min/mag/mip 过滤、UV 寻址、各向异性和 mip 使用开关。

```cpp
struct SamplerDesc
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:294`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L294)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `min` | `SamplerFilter` | `SamplerFilter::Anisotropic` | - |
| `mag` | `SamplerFilter` | `SamplerFilter::Anisotropic` | - |
| `mip` | `SamplerFilter` | `SamplerFilter::Anisotropic` | - |
| `u` | `SamplerAddress` | `SamplerAddress::Wrap` | - |
| `v` | `SamplerAddress` | `SamplerAddress::Wrap` | - |
| `maxAnisotropy` | `std::uint32_t` | `1` | - |
| `mipmaps` | `bool` | `true` | False clamps every implicit or explicit LOD to the uploaded base level. The mip filter remains defined so disabling mips never changes min/mag. |

---

<a id="type-rhi-samplerfilter"></a>

### SamplerFilter <sub>枚举</sub>

采样过滤方式：Point、Linear 或 Anisotropic。

```cpp
enum class SamplerFilter
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:284`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L284)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Point` | `0` | - |
| `Linear` | `1` | - |
| `Anisotropic` | `2` | - |

---

<a id="type-rhi-sharedrgbabuffer"></a>

### SharedRgbaBuffer <sub>结构体</sub>

已完成写入的不可变 RGBA8 显存快照。兼容设备通过共享句柄导入，提交端持有导入资源直到帧完成。

> An immutable, completed RGBA8 snapshot. Native memory is retained until all frames referencing the snapshot have released it.

```cpp
struct SharedRgbaBuffer
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:400`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L400)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `backend` | `Backend` | `Backend::Null` | - |
| `width` | `unsigned` | `0` | - |
| `height` | `unsigned` | `0` | - |
| `native` | `std::shared_ptr<void>` | - | - |
| `deviceId` | `std::array<std::uint8_t, 16>` | `{}` | - |

---

<a id="type-rhi-submissionidentity"></a>

### SubmissionIdentity <sub>结构体</sub>

一次绘制的提交身份：设备 identity 与 epoch。与当前 `DeviceStatus` 不一致时，绘制必须在提交前被拒绝。

```cpp
struct SubmissionIdentity
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:362`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L362)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `device` | `std::uint64_t` | `0` | - |
| `epoch` | `std::uint64_t` | `0` | - |

---

<a id="type-rhi-texturedesc"></a>

### TextureDesc <sub>结构体</sub>

创建纹理的描述：宽高、格式、mip 策略和 storage/UAV 标记。

```cpp
struct TextureDesc
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:379`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L379)

**创建并上传 RGBA8 纹理**

```cpp
using namespace mikudancestudio::rhi;

TextureDesc desc;
desc.width = image.width;
desc.height = image.height;
desc.format = TextureFormat::Rgba8;
desc.mips = TextureDesc::Mips::GenerateLinear;

Handle texture = device.CreateTexture(desc);
if (!texture)
    return false;
return device.UploadTexture(texture, {image.pixels.data(), image.width * 4, image.pixels.size()});
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `format` | `TextureFormat` | `TextureFormat::Rgba8` | - |
| `mips` | `Mips` | `Mips::SingleLevel` | - |
| `storage` | `bool` | `false` | Storage textures are sampled/readable and exposed as UAV/storage-image bindings; they are not render-target attachments. |

**嵌套类型**：`Mips`

---

<a id="type-rhi-textureformat"></a>

### TextureFormat <sub>枚举</sub>

纹理格式：`Rgba8`、`Depth24Stencil8`、`R32Float`、`Rgba16Float`、附件专用 `DepthStencil`、`R8Unorm`，以及双通道 8 位的 `Rg8Unorm` 和单通道半浮点的 `R16Float`。

```cpp
enum class TextureFormat
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:119`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L119)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Rgba8` | `0` | - |
| `Depth24Stencil8` | `1` | - |
| `R32Float` | `2` | - |
| `Rgba16Float` | `3` | - |
| `DepthStencil` | `4` | Attachment-only depth [0,1] and 8-bit stencil. The backend negotiates D24_UNORM_S8 or D32_FLOAT_S8; no packed representation, sampling or readback is promised. Depth24Stencil8 retains its exact format contract. |
| `R8Unorm` | `5` | - |
| `Rg8Unorm` | `6` | 双通道 8 位（`A8L8` / DXGI `R8G8_UNORM` / `VK_FORMAT_R8G8_UNORM`）；可渲染、可采样、可回读，没有深度或 sRGB 变体。 |
| `R16Float` | `7` | 单通道半浮点（`R16F` / `VK_FORMAT_R16_SFLOAT`）；可渲染、可采样、可回读，没有深度或 sRGB 变体。 |

---

<a id="type-rhi-textureformatcapabilities"></a>

### TextureFormatCapabilities <sub>结构体</sub>

某纹理格式的能力：渲染、采样、混合、回读、渲染 mip，以及支持的附件样本数位集。样本标志描述单样本能力。

```cpp
struct TextureFormatCapabilities
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:139`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L139)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `render` | `bool` | `false` | - |
| `sampled` | `bool` | `false` | - |
| `blend` | `bool` | `false` | - |
| `readback` | `bool` | `false` | - |
| `renderMips` | `bool` | `false` | - |
| `sampleCounts` | `unsigned` | `1` | Bit set for each supported attachment sample count (1 \| 2 \| 4 \| 8). Multisampled attachments have explicit color resolves, no direct sampling or CPU transfer. A format's sampled/readback flags describe single samples. |

---

<a id="type-rhi-texturepixels"></a>

### TexturePixels <sub>结构体</sub>

CPU 侧纹理上传视图：指针、行跨度和总字节数。

> Rgba8 uses four bytes per pixel in R,G,B,A order at the portable boundary. Backend upload code performs any native channel swizzle.

```cpp
struct TexturePixels
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:393`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L393)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `data` | `const void*` | `nullptr` | - |
| `rowPitch` | `std::size_t` | `0` | - |
| `bytes` | `std::size_t` | `0` | - |

---

<a id="type-rhi-textureresidency"></a>

### TextureResidency <sub>枚举</sub>

设备替换/reset 后已有纹理的驻留判定：不可用、保留、需要重传或被新设备替换。

```cpp
enum class TextureResidency
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:420`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L420)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Unavailable` | `0` | - |
| `Retained` | `1` | - |
| `Reupload` | `2` | - |
| `DeviceReplaced` | `3` | - |

---

## 嵌套类型

<a id="type-rhi-texturedesc-mips"></a>

### TextureDesc::Mips <sub>枚举</sub>

纹理 mip 策略：`SingleLevel` 只上传一级；`GenerateLinear` 由后端生成线性 mip。

```cpp
enum class Mips
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:380`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L380)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `SingleLevel` | `0` | - |
| `GenerateLinear` | `1` | - |

---

## 自由函数

#### `CanCaptureHistory`

判断设备能否按描述捕获历史（按颜色/深度/模板分别检查）。

```cpp
inline bool CanCaptureHistory(const HistoryCapabilities& c, const HistoryDesc& d)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `c` | `const HistoryCapabilities&` | - |
| `d` | `const HistoryDesc&` | - |

返回：`bool`

```cpp
auto result = CanCaptureHistory(c, d);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:250`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L250)

---

#### `CanReplayHistory`

判断设备能力与重放边界是否允许完整的绘制重放。

```cpp
inline bool CanReplayHistory(const HistoryCapabilities& c, const HistoryReplayBoundary& boundary)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `c` | `const HistoryCapabilities&` | - |
| `boundary` | `const HistoryReplayBoundary&` | - |

返回：`bool`

```cpp
auto result = CanReplayHistory(c, boundary);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:219`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L219)

---

#### `CanRestoreHistory`

判断设备能否把历史恢复到目标描述。

```cpp
inline bool CanRestoreHistory(const HistoryCapabilities& c, const HistoryDesc& source, const HistoryDesc& target)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `c` | `const HistoryCapabilities&` | - |
| `source` | `const HistoryDesc&` | - |
| `target` | `const HistoryDesc&` | - |

返回：`bool`

```cpp
auto result = CanRestoreHistory(c, source, target);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:264`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L264)

---

#### `ClassifyTexture`

按当前/上传时的设备身份与生命周期能力判断纹理驻留状态。

```cpp
inline TextureResidency ClassifyTexture(DeviceStatus current, DeviceStatus uploaded, ResourceLifecycleCapabilities caps)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `current` | `DeviceStatus` | - |
| `uploaded` | `DeviceStatus` | - |
| `caps` | `ResourceLifecycleCapabilities` | - |

返回：`TextureResidency`

```cpp
auto result = ClassifyTexture(current, uploaded, caps);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:426`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L426)

---

#### `IsDepthStencil`

判断格式是否是深度/模板格式。

```cpp
inline bool IsDepthStencil(TextureFormat f)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `f` | `TextureFormat` | - |

返回：`bool`

```cpp
auto result = IsDepthStencil(f);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:135`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L135)

---

#### `TexturePixelBytes`

返回某纹理格式每像素字节数。

```cpp
unsigned TexturePixelBytes(TextureFormat)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `TextureFormat` | - |

返回：`unsigned`

```cpp
auto result = TexturePixelBytes(textureFormat);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:138`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L138)

---

#### `ValidHistoryData`

校验历史数据字节数与描述一致。

```cpp
inline bool ValidHistoryData(const HistoryData& data)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `data` | `const HistoryData&` | - |

返回：`bool`

```cpp
auto result = ValidHistoryData(data);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:240`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L240)

---

#### `ValidHistoryDesc`

校验显式历史描述：尺寸、样本、表示、解析规则、通道和样本模式是否自洽。

```cpp
inline bool ValidHistoryDesc(const HistoryDesc& d)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `d` | `const HistoryDesc&` | - |

返回：`bool`

```cpp
auto result = ValidHistoryDesc(d);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:218`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L218)

---
