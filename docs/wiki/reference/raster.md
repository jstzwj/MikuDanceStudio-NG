# 光栅与绘制

固定管线和模型批次共用的光栅、深度、混合、模板、视口与绘制描述。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`BatchCull`](#type-rhi-batchcull) | 枚举 | 批次剔除方向：不剔除、顺时针或逆时针 |
| [`BatchRasterState`](#type-rhi-batchrasterstate) | 结构体 | 模型批次光栅状态：深度测试/写入、Alpha 混合、深度比较、混合因子、剔除和线框 |
| [`BlendFactor`](#type-rhi-blendfactor) | 枚举 | 混合因子枚举（DX9 风格），用于源/目标颜色与 alpha 混合 |
| [`CompareOp`](#type-rhi-compareop) | 枚举 | 固定管线比较函数：`Always`、`LessEqual`、`Greater` 或 `GreaterEqual` |
| [`DepthComparison`](#type-rhi-depthcomparison) | 枚举 | 完整深度比较函数：`Never` 到 `Always`，模型和通用着色器管线使用 |
| [`FixedColorStage`](#type-rhi-fixedcolorstage) | 枚举 | 固定管线颜色阶段：仅漫反射，或纹理×漫反射 |
| [`FixedPipelineState`](#type-rhi-fixedpipelinestate) | 结构体 | 固定管线完整状态：拓扑、顶点布局、混合、深度、剔除、光照、alpha test、模板和采样器 |
| [`IndexedDraw`](#type-rhi-indexeddraw) | 结构体 | 索引绘制描述：顶点/索引句柄、索引范围、顶点数和顶点布局，并携带提交身份 |
| [`ModelCapabilities`](#type-rhi-modelcapabilities) | 结构体 | 模型管线能力：支持的布局、索引/非索引、线段、mip、sRGB、离屏/呈现和最大绘制数 |
| [`NonIndexedDraw`](#type-rhi-nonindexeddraw) | 结构体 | 非索引绘制描述：顶点句柄、首顶点、顶点数和显式布局；旧固定绘制可以省略布局 |
| [`PrimitiveTopology`](#type-rhi-primitivetopology) | 枚举 | 图元拓扑：三角形列表或线段列表 |
| [`RasterCull`](#type-rhi-rastercull) | 枚举 | 固定管线剔除：不剔除或逆时针 |
| [`StencilOperation`](#type-rhi-stenciloperation) | 枚举 | 固定管线模板操作：`Keep` 或 `Replace` |
| [`VertexLayout`](#type-rhi-vertexlayout) | 枚举 | 顶点布局：位置颜色、模型位置法线 UV、屏幕位置颜色(UV)，以及 PMX 的 1–4 组附加 UV |

<a id="type-rhi-batchcull"></a>

### BatchCull <sub>枚举</sub>

批次剔除方向：不剔除、顺时针或逆时针。

```cpp
enum class BatchCull
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:90`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L90)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `None` | `0` | - |
| `Clockwise` | `1` | - |
| `CounterClockwise` | `2` | - |

---

<a id="type-rhi-batchrasterstate"></a>

### BatchRasterState <sub>结构体</sub>

模型批次光栅状态：深度测试/写入、Alpha 混合、深度比较、混合因子、剔除和线框。

```cpp
struct BatchRasterState
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:95`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L95)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `depthTest` | `bool` | `true` | - |
| `depthWrite` | `bool` | `true` | - |
| `alphaBlend` | `bool` | `true` | - |
| `depthCompare` | `DepthComparison` | `DepthComparison::LessEqual` | - |
| `sourceBlend` | `BlendFactor` | `BlendFactor::SourceAlpha` | - |
| `destinationBlend` | `BlendFactor` | `BlendFactor::InvSourceAlpha` | - |
| `cull` | `BatchCull` | `BatchCull::CounterClockwise` | - |
| `wireframe` | `bool` | `false` | Triangle edges retain depth, culling, interpolation and blending rules. |

---

<a id="type-rhi-blendfactor"></a>

### BlendFactor <sub>枚举</sub>

混合因子枚举（DX9 风格），用于源/目标颜色与 alpha 混合。

```cpp
enum class BlendFactor
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:77`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L77)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Zero` | `0` | - |
| `One` | `1` | - |
| `SourceColor` | `2` | - |
| `InvSourceColor` | `3` | - |
| `SourceAlpha` | `4` | - |
| `InvSourceAlpha` | `5` | - |
| `DestinationAlpha` | `6` | - |
| `InvDestinationAlpha` | `7` | - |
| `DestinationColor` | `8` | - |
| `InvDestinationColor` | `9` | - |
| `SourceAlphaSaturate` | `10` | - |

---

<a id="type-rhi-compareop"></a>

### CompareOp <sub>枚举</sub>

固定管线比较函数：`Always`、`LessEqual`、`Greater` 或 `GreaterEqual`。

```cpp
enum class CompareOp
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:58`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L58)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Always` | `0` | - |
| `LessEqual` | `1` | - |
| `Greater` | `2` | - |
| `GreaterEqual` | `3` | - |

---

<a id="type-rhi-depthcomparison"></a>

### DepthComparison <sub>枚举</sub>

完整深度比较函数：`Never` 到 `Always`，模型和通用着色器管线使用。

> Model batches use a separate, complete raster contract. Texture cascades, lights and material constants are still borrowed by the first DX9 adapter.

```cpp
enum class DepthComparison
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:67`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L67)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Never` | `0` | - |
| `Less` | `1` | - |
| `Equal` | `2` | - |
| `LessEqual` | `3` | - |
| `Greater` | `4` | - |
| `NotEqual` | `5` | - |
| `GreaterEqual` | `6` | - |
| `Always` | `7` | - |

---

<a id="type-rhi-fixedcolorstage"></a>

### FixedColorStage <sub>枚举</sub>

固定管线颜色阶段：仅漫反射，或纹理×漫反射。

```cpp
enum class FixedColorStage
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:111`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L111)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `DiffuseOnly` | `0` | - |
| `TextureDiffuseModulate` | `1` | - |

---

<a id="type-rhi-fixedpipelinestate"></a>

### FixedPipelineState <sub>结构体</sub>

固定管线完整状态：拓扑、顶点布局、混合、深度、剔除、光照、alpha test、模板和采样器。`SelectionBoxPipeline()`/`HudSpritePipeline()` 提供两个常用预设。

```cpp
struct FixedPipelineState
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:446`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L446)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `topology` | `PrimitiveTopology` | `PrimitiveTopology::LineList` | - |
| `layout` | `VertexLayout` | `VertexLayout::ScreenPositionColor` | - |
| `alphaBlend` | `bool` | `true` | - |
| `depthTest` | `bool` | `false` | - |
| `depthWrite` | `bool` | `false` | - |
| `depthCompare` | `CompareOp` | `CompareOp::Always` | - |
| `cull` | `RasterCull` | `RasterCull::None` | - |
| `lighting` | `bool` | `false` | - |
| `colorStage` | `FixedColorStage` | `FixedColorStage::DiffuseOnly` | - |
| `alphaTest` | `bool` | `false` | - |
| `alphaCompare` | `CompareOp` | `CompareOp::Always` | - |
| `alphaReference` | `std::uint8_t` | `0` | - |
| `stencilTest` | `bool` | `false` | - |
| `stencilCompare` | `CompareOp` | `CompareOp::Always` | - |
| `stencilReference` | `std::uint32_t` | `0` | - |
| `stencilReadMask` | `std::uint32_t` | `0xff` | - |
| `stencilWriteMask` | `std::uint32_t` | `0xffffffff` | - |
| `stencilPass` | `StencilOperation` | `StencilOperation::Keep` | - |
| `sampler` | `SamplerDesc` | `{}` | - |

---

<a id="type-rhi-indexeddraw"></a>

### IndexedDraw <sub>结构体</sub>

索引绘制描述：顶点/索引句柄、索引范围、顶点数和顶点布局，并携带提交身份。

```cpp
struct IndexedDraw
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:439`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L439)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `vertices` | `Handle` | - | - |
| `indices` | `Handle` | - | - |
| `firstIndex` | `std::uint32_t` | `0` | - |
| `indexCount` | `std::uint32_t` | `0` | - |
| `vertexCount` | `std::uint32_t` | `0` | - |
| `layout` | `VertexLayout` | `VertexLayout::PositionColor` | - |
| `submission` | `SubmissionIdentity` | `{}` | - |

---

<a id="type-rhi-modelcapabilities"></a>

### ModelCapabilities <sub>结构体</sub>

模型管线能力：支持的布局、索引/非索引、线段、mip、sRGB、离屏/呈现和最大绘制数。

```cpp
struct ModelCapabilities
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:498`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L498)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `supported` | `bool` | `false` | - |
| `positionColor` | `bool` | `false` | - |
| `positionNormalUv` | `bool` | `false` | - |
| `indexed` | `bool` | `false` | - |
| `nonIndexed` | `bool` | `false` | - |
| `lines` | `bool` | `false` | - |
| `explicitMips` | `bool` | `false` | - |
| `generateMips` | `bool` | `false` | - |
| `srgb` | `bool` | `false` | - |
| `offscreen` | `bool` | `false` | - |
| `presentation` | `bool` | `false` | - |
| `maxDraws` | `std::uint32_t` | `0` | - |

---

<a id="type-rhi-nonindexeddraw"></a>

### NonIndexedDraw <sub>结构体</sub>

非索引绘制描述：顶点句柄、首顶点、顶点数和显式布局；旧固定绘制可以省略布局。

```cpp
struct NonIndexedDraw
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:490`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L490)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `vertices` | `Handle` | - | - |
| `firstVertex` | `std::uint32_t` | `0` | - |
| `vertexCount` | `std::uint32_t` | `0` | - |
| `submission` | `SubmissionIdentity` | `{}` | - |
| `layout` | `std::optional<VertexLayout>` | - | Legacy fixed draws inherit their pipeline layout. Model draws must name their layout explicitly; a 16-byte model vertex is not a HUD vertex. |

---

<a id="type-rhi-primitivetopology"></a>

### PrimitiveTopology <sub>枚举</sub>

图元拓扑：三角形列表或线段列表。

```cpp
enum class PrimitiveTopology
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:54`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L54)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `TriangleList` | `0` | - |
| `LineList` | `1` | - |

---

<a id="type-rhi-rastercull"></a>

### RasterCull <sub>枚举</sub>

固定管线剔除：不剔除或逆时针。

```cpp
enum class RasterCull
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:107`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L107)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `None` | `0` | - |
| `CounterClockwise` | `1` | - |

---

<a id="type-rhi-stenciloperation"></a>

### StencilOperation <sub>枚举</sub>

固定管线模板操作：`Keep` 或 `Replace`。

```cpp
enum class StencilOperation
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:115`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L115)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Keep` | `0` | - |
| `Replace` | `1` | - |

---

<a id="type-rhi-vertexlayout"></a>

### VertexLayout <sub>枚举</sub>

顶点布局：位置颜色、模型位置法线 UV、屏幕位置颜色(UV)，以及 PMX 的 1–4 组附加 UV。`AdditionalVertexUvs`/`IsModelVertexLayout` 提供派生判断。

```cpp
enum class VertexLayout
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:35`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L35)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `PositionColor` | `0` | - |
| `PositionNormalUv` | `1` | - |
| `ScreenPositionColor` | `2` | - |
| `ScreenPositionColorUv` | `3` | - |
| `PositionNormalUv1` | `4` | - |
| `PositionNormalUv2` | `5` | - |
| `PositionNormalUv3` | `6` | - |
| `PositionNormalUv4` | `7` | - |

---

## 自由函数

#### `AdditionalVertexUvs`

返回 `VertexLayout` 对应的 PMX 附加 UV 组数（0–4）；没有附加 UV 的布局返回 0。

```cpp
constexpr unsigned AdditionalVertexUvs(VertexLayout layout)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `layout` | `VertexLayout` | - |

返回：`unsigned`

```cpp
auto result = AdditionalVertexUvs(layout);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:46`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L46)

---

#### `HudSpritePipeline`

HUD 精灵固定管线预设：在选择框预设基础上改为三角形列表和屏幕 UV 布局。

```cpp
constexpr FixedPipelineState HudSpritePipeline()
```

返回：`FixedPipelineState`

```cpp
auto result = HudSpritePipeline();
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:484`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L484)

---

#### `IsModelVertexLayout`

判断顶点布局是否是模型布局（含 PMX 附加 UV）。

```cpp
constexpr bool IsModelVertexLayout(VertexLayout layout)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `layout` | `VertexLayout` | - |

返回：`bool`

```cpp
auto result = IsModelVertexLayout(layout);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:51`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L51)

---

#### `SelectionBoxPipeline`

选择框固定管线预设：深度测试、背面剔除、光照、alpha test、模板替换。

```cpp
constexpr FixedPipelineState SelectionBoxPipeline()
```

返回：`FixedPipelineState`

```cpp
auto result = SelectionBoxPipeline();
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:467`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L467)

---
