# 平台后端

D3D9 / D3D11 / D3D12 / Vulkan / Metal 的工厂、统计、诊断读取和后端专属辅助类型。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`BorrowedModelTextureCache`](#type-rhi-borrowedmodeltexturecache) | 类 | D3D9 借用式模型纹理缓存：在已激活场景中临时绑定材质纹理并绘制，返回前恢复外部绑定 |
| [`BorrowedOverlayCache`](#type-rhi-borrowedoverlaycache) | 类 | D3D9 借用式覆盖层缓存：缓存 HUD 精灵/文字图集并按 revision 复用 |
| [`D3D11Bundle`](#type-rhi-d3d11bundle) | 结构体 | D3D11 创建产物：device、swapchain、创建阶段/错误、适配器、厂商/设备 id 和模型支持 |
| [`D3D11CreationStage`](#type-rhi-d3d11creationstage) | 枚举 | D3D11 创建失败阶段：`Parameters`、`NativeDevice`、`Shaders`、`Targets`、`Ready`、`Compatibility` |
| [`D3D11Driver`](#type-rhi-d3d11driver) | 枚举 | D3D11 驱动类型：`Hardware` 或 `Warp` |
| [`D3D11ReplayTiming`](#type-rhi-d3d11replaytiming) | 结构体 | D3D11 回放的 GPU 时间戳：有效/不连续标记、频率和秒数 |
| [`D3D12Bundle`](#type-rhi-d3d12bundle) | 结构体 | D3D12 创建产物：device、swapchain、创建阶段/错误、适配器、厂商/设备 id 和模型支持 |
| [`D3D12CreationStage`](#type-rhi-d3d12creationstage) | 枚举 | D3D12 创建失败阶段：`Parameters`、`NativeDevice`、`Queue`、`Shaders`、`Targets`、`Ready`、`Compatibility` |
| [`D3D12Driver`](#type-rhi-d3d12driver) | 枚举 | D3D12 驱动类型：`Hardware` 或 `Warp` |
| [`D3D12Options`](#type-rhi-d3d12options) | 结构体 | D3D12 创建选项：模型兼容选项和调试层 |
| [`D3D12Stats`](#type-rhi-d3d12stats) | 结构体 | D3D12 统计：提交、完成、管线创建、资源上传、buffer 分配/复用、退役资源和调试错误 |
| [`MetalStats`](#type-rhi-metalstats) | 结构体 | Metal 后端统计：提交、完成、呈现和回读次数 |
| [`OverlayAtlasSlot`](#type-rhi-overlayatlasslot) | 枚举 | D3D9 覆盖层图集槽：`Sprite` 或 `Text` |
| [`OverlayCacheStats`](#type-rhi-overlaycachestats) | 结构体 | 覆盖层缓存统计：上传和命中次数 |
| [`VulkanBundle`](#type-rhi-vulkanbundle) | 结构体 | Vulkan 创建产物：device、swapchain、适配器名、创建原因/错误 |
| [`VulkanDriver`](#type-rhi-vulkandriver) | 枚举 | Vulkan 驱动类型：`Hardware` 或 `Software` |
| [`VulkanOptions`](#type-rhi-vulkanoptions) | 结构体 | Vulkan 创建选项：模型选项、校验层、加载器路径、表面源和性能分析 |
| [`VulkanStats`](#type-rhi-vulkanstats) | 结构体 | Vulkan 统计：提交、管线、上传、缓冲、等待、校验错误、呈现、回读、时间戳和显存分配 |
| [`VulkanSurfaceLossPoint`](#type-rhi-vulkansurfacelosspoint) | 枚举 | Vulkan 表面丢失注入点：`Acquire` 或 `Present`，仅用于验收测试 |

<a id="type-rhi-borrowedmodeltexturecache"></a>

### BorrowedModelTextureCache <sub>类</sub>

D3D9 借用式模型纹理缓存：在已激活场景中临时绑定材质纹理并绘制，返回前恢复外部绑定。

```cpp
class BorrowedModelTextureCache
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:40`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L40)

**方法**

<details><summary><code>virtual ~BorrowedModelTextureCache() = default</code></summary>

</details>

<details><summary><code>virtual bool DrawMaterial(const std::array<const MaterialTextureAsset*, 3>& textures, const void* vertices, std::size_t vertexBytes, const void* indices, std::size_t indexBytes, std::uint32_t first, std::uint32_t count, BatchRasterState raster, InSceneIndexedDraw draw, long* result, bool readOnly = false, bool* issued = nullptr, const MaterialShaderInputs* shaderInputs = nullptr) = 0</code></summary>

Only non-null entries replace a native binding. Disabled/stale stages stay borrowed; all external bindings restore before returning.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `textures` | `const std::array<const MaterialTextureAsset*, 3>&` | - |
| `vertices` | `const void*` | - |
| `vertexBytes` | `std::size_t` | - |
| `indices` | `const void*` | - |
| `indexBytes` | `std::size_t` | - |
| `first` | `std::uint32_t` | - |
| `count` | `std::uint32_t` | - |
| `raster` | `BatchRasterState` | - |
| `draw` | `InSceneIndexedDraw` | - |
| `result` | `long*` | - |
| `readOnly` | `bool` | `false` |
| `issued` | `bool*` | `nullptr` |
| `shaderInputs` | `const MaterialShaderInputs*` | `nullptr` |

```cpp
auto result = borrowedModelTextureCache.DrawMaterial(textures, vertices, vertexBytes, indices, indexBytes, first, count, raster, draw, result, readOnly, issued, shaderInputs);
```

</details>

<details><summary><code>bool Draw(const MaterialTextureAsset& toon, const void* vertices, std::size_t vertexBytes, const void* indices, std::size_t indexBytes, std::uint32_t first, std::uint32_t count, BatchRasterState raster, InSceneIndexedDraw draw, long* result, bool readOnly = false, bool* issued = nullptr)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `toon` | `const MaterialTextureAsset&` | - |
| `vertices` | `const void*` | - |
| `vertexBytes` | `std::size_t` | - |
| `indices` | `const void*` | - |
| `indexBytes` | `std::size_t` | - |
| `first` | `std::uint32_t` | - |
| `count` | `std::uint32_t` | - |
| `raster` | `BatchRasterState` | - |
| `draw` | `InSceneIndexedDraw` | - |
| `result` | `long*` | - |
| `readOnly` | `bool` | `false` |
| `issued` | `bool*` | `nullptr` |

```cpp
auto result = borrowedModelTextureCache.Draw(toon, vertices, vertexBytes, indices, indexBytes, first, count, raster, draw, result, readOnly, issued);
```

</details>

<details><summary><code>virtual OverlayCacheStats Stats() const = 0</code></summary>

```cpp
auto result = borrowedModelTextureCache.Stats();
```

</details>

---

<a id="type-rhi-borrowedoverlaycache"></a>

### BorrowedOverlayCache <sub>类</sub>

D3D9 借用式覆盖层缓存：缓存 HUD 精灵/文字图集并按 revision 复用。

```cpp
class BorrowedOverlayCache
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:30`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L30)

**方法**

<details><summary><code>virtual ~BorrowedOverlayCache() = default</code></summary>

</details>

<details><summary><code>virtual bool Draw(OverlayAtlasSlot slot, std::uint64_t revision, TextureDesc texture, TexturePixels pixels, const void* vertices, std::size_t bytes, SamplerDesc sampler, InSceneLineDraw draw, long* drawResult, bool readOnlyDepthStencil = false) = 0</code></summary>

A matching revision may omit pixels. A new revision must supply RGBA8.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `slot` | `OverlayAtlasSlot` | - |
| `revision` | `std::uint64_t` | - |
| `texture` | `TextureDesc` | - |
| `pixels` | `TexturePixels` | - |
| `vertices` | `const void*` | - |
| `bytes` | `std::size_t` | - |
| `sampler` | `SamplerDesc` | - |
| `draw` | `InSceneLineDraw` | - |
| `drawResult` | `long*` | - |
| `readOnlyDepthStencil` | `bool` | `false` |

```cpp
auto result = borrowedOverlayCache.Draw(slot, revision, texture, pixels, vertices, bytes, sampler, draw, drawResult, readOnlyDepthStencil);
```

</details>

<details><summary><code>virtual OverlayCacheStats Stats(OverlayAtlasSlot slot) const = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `slot` | `OverlayAtlasSlot` | - |

```cpp
auto result = borrowedOverlayCache.Stats(slot);
```

</details>

---

<a id="type-rhi-d3d11bundle"></a>

### D3D11Bundle <sub>结构体</sub>

D3D11 创建产物：device、swapchain、创建阶段/错误、适配器、厂商/设备 id 和模型支持。

> Destruction order: swapchain before device. Cache owners must die first.

```cpp
struct D3D11Bundle
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:37`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L37)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `device` | `std::unique_ptr<Device>` | - | - |
| `swapchain` | `std::unique_ptr<Swapchain>` | - | - |
| `creationError` | `std::int64_t` | `0` | - |
| `stage` | `D3D11CreationStage` | `D3D11CreationStage::Parameters` | - |
| `adapterName` | `std::string` | - | - |
| `vendorId` | `std::uint32_t` | `0` | - |
| `deviceId` | `std::uint32_t` | `0` | - |
| `modelSupport` | `D3D11ModelSupport` | - | - |
| `creationReason` | `std::string` | - | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-rhi-d3d11creationstage"></a>

### D3D11CreationStage <sub>枚举</sub>

D3D11 创建失败阶段：`Parameters`、`NativeDevice`、`Shaders`、`Targets`、`Ready`、`Compatibility`。

```cpp
enum class D3D11CreationStage
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:13`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L13)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Parameters` | `0` | - |
| `NativeDevice` | `1` | - |
| `Shaders` | `2` | - |
| `Targets` | `3` | - |
| `Ready` | `4` | - |
| `Compatibility` | `5` | - |

---

<a id="type-rhi-d3d11driver"></a>

### D3D11Driver <sub>枚举</sub>

D3D11 驱动类型：`Hardware` 或 `Warp`。

```cpp
enum class D3D11Driver
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:9`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L9)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Hardware` | `0` | - |
| `Warp` | `1` | - |

---

<a id="type-rhi-d3d11replaytiming"></a>

### D3D11ReplayTiming <sub>结构体</sub>

D3D11 回放的 GPU 时间戳：有效/不连续标记、频率和秒数。

```cpp
struct D3D11ReplayTiming
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:31`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L31)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `valid` | `bool` | `false` | - |
| `disjoint` | `bool` | `false` | - |
| `frequency` | `std::uint64_t` | `0` | - |
| `gpuSeconds` | `double` | `0` | - |

---

<a id="type-rhi-d3d12bundle"></a>

### D3D12Bundle <sub>结构体</sub>

D3D12 创建产物：device、swapchain、创建阶段/错误、适配器、厂商/设备 id 和模型支持。

> Destroy the swapchain and all resource/cache owners before the device. The queue, allocators, descriptors and fence are owned by the device.

```cpp
struct D3D12Bundle
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp:36`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp#L36)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `device` | `std::unique_ptr<Device>` | - | - |
| `swapchain` | `std::unique_ptr<Swapchain>` | - | - |
| `creationError` | `std::int64_t` | `0` | - |
| `stage` | `D3D12CreationStage` | `D3D12CreationStage::Parameters` | - |
| `adapterName` | `std::string` | - | - |
| `creationReason` | `std::string` | - | - |
| `vendorId` | `std::uint32_t` | `0` | - |
| `deviceId` | `std::uint32_t` | `0` | - |
| `modelSupport` | `ModelSupport` | - | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-rhi-d3d12creationstage"></a>

### D3D12CreationStage <sub>枚举</sub>

D3D12 创建失败阶段：`Parameters`、`NativeDevice`、`Queue`、`Shaders`、`Targets`、`Ready`、`Compatibility`。

```cpp
enum class D3D12CreationStage
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp#L12)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Parameters` | `0` | - |
| `NativeDevice` | `1` | - |
| `Queue` | `2` | - |
| `Shaders` | `3` | - |
| `Targets` | `4` | - |
| `Ready` | `5` | - |
| `Compatibility` | `6` | - |

---

<a id="type-rhi-d3d12driver"></a>

### D3D12Driver <sub>枚举</sub>

D3D12 驱动类型：`Hardware` 或 `Warp`。

```cpp
enum class D3D12Driver
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp#L8)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Hardware` | `0` | - |
| `Warp` | `1` | - |

---

<a id="type-rhi-d3d12options"></a>

### D3D12Options <sub>结构体</sub>

D3D12 创建选项：模型兼容选项和调试层。

```cpp
struct D3D12Options
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp:21`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp#L21)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `model` | `ModelOptions` | - | - |
| `debugLayer` | `bool` | `false` | - |

---

<a id="type-rhi-d3d12stats"></a>

### D3D12Stats <sub>结构体</sub>

D3D12 统计：提交、完成、管线创建、资源上传、buffer 分配/复用、退役资源和调试错误。

```cpp
struct D3D12Stats
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp#L25)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `submissions` | `std::uint64_t` | `0` | - |
| `completed` | `std::uint64_t` | `0` | - |
| `pipelineCreations` | `std::uint64_t` | `0` | - |
| `resourceUploads` | `std::uint64_t` | `0` | - |
| `bufferAllocations` | `std::uint64_t` | `0` | DEFAULT buffers and UPLOAD buffers respectively; upload allocations also include frame constants and texture staging, not only dynamic geometry. |
| `uploadBufferAllocations` | `std::uint64_t` | `0` | - |
| `uploadBufferReuses` | `std::uint64_t` | `0` | - |
| `uploadBytes` | `std::uint64_t` | `0` | - |
| `retiringResources` | `std::size_t` | `0` | - |
| `debugErrors` | `unsigned` | `0` | - |

---

<a id="type-rhi-metalstats"></a>

### MetalStats <sub>结构体</sub>

Metal 后端统计：提交、完成、呈现和回读次数。

```cpp
struct MetalStats
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp:5`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp#L5)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `submissions` | `std::uint64_t` | `0` | - |
| `completed` | `std::uint64_t` | `0` | - |
| `presentations` | `std::uint64_t` | `0` | - |
| `readbacks` | `std::uint64_t` | `0` | - |

---

<a id="type-rhi-overlayatlasslot"></a>

### OverlayAtlasSlot <sub>枚举</sub>

D3D9 覆盖层图集槽：`Sprite` 或 `Text`。

```cpp
enum class OverlayAtlasSlot
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:22`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L22)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Sprite` | `0` | - |
| `Text` | `1` | - |

---

<a id="type-rhi-overlaycachestats"></a>

### OverlayCacheStats <sub>结构体</sub>

覆盖层缓存统计：上传和命中次数。

```cpp
struct OverlayCacheStats
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:26`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L26)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `uploads` | `std::uint64_t` | `0` | - |
| `hits` | `std::uint64_t` | `0` | - |

---

<a id="type-rhi-vulkanbundle"></a>

### VulkanBundle <sub>结构体</sub>

Vulkan 创建产物：device、swapchain、适配器名、创建原因/错误。

```cpp
struct VulkanBundle
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:38`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L38)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `device` | `std::unique_ptr<Device>` | - | - |
| `swapchain` | `std::unique_ptr<Swapchain>` | - | - |
| `adapterName` | `std::string` | - | - |
| `creationReason` | `std::string` | - | - |
| `creationError` | `std::int32_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-rhi-vulkandriver"></a>

### VulkanDriver <sub>枚举</sub>

Vulkan 驱动类型：`Hardware` 或 `Software`。

```cpp
enum class VulkanDriver
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:7`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L7)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Hardware` | `0` | - |
| `Software` | `1` | - |

---

<a id="type-rhi-vulkanoptions"></a>

### VulkanOptions <sub>结构体</sub>

Vulkan 创建选项：模型选项、校验层、加载器路径、表面源和性能分析。

```cpp
struct VulkanOptions
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L11)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `model` | `ModelOptions` | - | - |
| `validation` | `bool` | `false` | - |
| `loaderPath` | `std::string` | - | - |
| `surface` | `std::shared_ptr<const VulkanSurfaceSource>` | - | - |
| `profiling` | `bool` | `false` | Opt-in acceptance telemetry. Ordinary rendering allocates no query pools. |

---

<a id="type-rhi-vulkanstats"></a>

### VulkanStats <sub>结构体</sub>

Vulkan 统计：提交、管线、上传、缓冲、等待、校验错误、呈现、回读、时间戳和显存分配。

```cpp
struct VulkanStats
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:19`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L19)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `submissions` | `std::uint64_t` | `0` | - |
| `completed` | `std::uint64_t` | `0` | - |
| `pipelineCreations` | `std::uint64_t` | `0` | - |
| `resourceUploads` | `std::uint64_t` | `0` | - |
| `bufferAllocations` | `std::uint64_t` | `0` | Native buffer allocations include frame uniforms and transfer/readback staging. Wait counters count only boundaries observed still pending. |
| `bufferUploadBytes` | `std::uint64_t` | `0` | - |
| `timelineWaits` | `std::uint64_t` | `0` | - |
| `idleWaits` | `std::uint64_t` | `0` | - |
| `frameWaits` | `std::uint64_t` | `0` | - |
| `transferWaits` | `std::uint64_t` | `0` | - |
| `uploadBusyRejects` | `std::uint64_t` | `0` | - |
| `retiringResources` | `std::size_t` | `0` | - |
| `peakRetiringResources` | `std::size_t` | `0` | - |
| `validationErrors` | `unsigned` | `0` | - |
| `lastError` | `std::int32_t` | `0` | - |
| `presentations` | `std::uint64_t` | `0` | - |
| `readbacks` | `std::uint64_t` | `0` | - |
| `swapchainRebuilds` | `std::uint64_t` | `0` | - |
| `gpuTimingSupported` | `bool` | `false` | Advertised queue capability; a virtual driver can still return only zero-duration intervals. Consumers must not report those as 0 ms work. |
| `gpuFrames` | `std::uint64_t` | `0` | - |
| `gpuNanoseconds` | `std::uint64_t` | `0` | - |
| `waitNanoseconds` | `std::uint64_t` | `0` | - |
| `acquireNanoseconds` | `std::uint64_t` | `0` | - |
| `presentNanoseconds` | `std::uint64_t` | `0` | - |
| `allocatedBytes` | `std::uint64_t` | `0` | Backend-owned VkDeviceMemory allocations, including host-visible staging; excludes driver-private allocations and swapchain images. Not total VRAM. |
| `peakAllocatedBytes` | `std::uint64_t` | `0` | - |

---

<a id="type-rhi-vulkansurfacelosspoint"></a>

### VulkanSurfaceLossPoint <sub>枚举</sub>

Vulkan 表面丢失注入点：`Acquire` 或 `Present`，仅用于验收测试。

```cpp
enum class VulkanSurfaceLossPoint
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:57`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L57)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Acquire` | `0` | - |
| `Present` | `1` | - |

---

## 别名

- [`D3D11CompatibilityResult`](#type-rhi-d3d11compatibilityresult) = `ModelCompatibilityResult`
- [`D3D11ModelCompatibility`](#type-rhi-d3d11modelcompatibility) = `ModelCompatibility`
- [`D3D11ModelOptions`](#type-rhi-d3d11modeloptions) = `ModelOptions`
- [`D3D11ModelSupport`](#type-rhi-d3d11modelsupport) = `ModelSupport`
- [`InSceneIndexedDraw`](#type-rhi-insceneindexeddraw) = `std::function<long(IDirect3DDevice9*, unsigned, unsigned, unsigned)>`
- [`InSceneLineDraw`](#type-rhi-inscenelinedraw) = `std::function<long(IDirect3DDevice9*, unsigned, unsigned)>`

<a id="type-rhi-d3d11compatibilityresult"></a>

### D3D11CompatibilityResult <sub>别名</sub>

D3D11 模型兼容检查结果别名（`ModelCompatibilityResult`）。

```cpp
using D3D11CompatibilityResult = ModelCompatibilityResult;
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:24`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L24)

---

<a id="type-rhi-d3d11modelcompatibility"></a>

### D3D11ModelCompatibility <sub>别名</sub>

D3D11 模型兼容模式别名（`ModelCompatibility`）。

> Measured DX9 arithmetic compatibility, opt-in and single-sample only. This describes implemented math; equivalence still requires a per-GPU image gate.

```cpp
using D3D11ModelCompatibility = ModelCompatibility;
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:23`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L23)

---

<a id="type-rhi-d3d11modeloptions"></a>

### D3D11ModelOptions <sub>别名</sub>

D3D11 模型选项别名（`ModelOptions`）。

```cpp
using D3D11ModelOptions = ModelOptions;
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:29`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L29)

---

<a id="type-rhi-d3d11modelsupport"></a>

### D3D11ModelSupport <sub>别名</sub>

D3D11 模型支持信息别名（`ModelSupport`）。

```cpp
using D3D11ModelSupport = ModelSupport;
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:30`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L30)

---

<a id="type-rhi-insceneindexeddraw"></a>

### InSceneIndexedDraw <sub>别名</sub>

D3D9 场景内索引绘制回调：参数为原生设备、首索引、索引数和起始顶点；返回 HRESULT。

```cpp
using InSceneIndexedDraw = std::function<long(IDirect3DDevice9*, unsigned, unsigned, unsigned)>;
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:21`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L21)

---

<a id="type-rhi-inscenelinedraw"></a>

### InSceneLineDraw <sub>别名</sub>

D3D9 场景内线段绘制回调：参数为原生设备、顶点数和起始顶点；返回 HRESULT。

> Borrow an already active D3D9 scene for one line batch. The callback keeps host draw interception (MME) in the application; the adapter owns the vertex buffer and restores all device state before returning.

```cpp
using InSceneLineDraw = std::function<long(IDirect3DDevice9*, unsigned, unsigned)>;
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:20`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L20)

---

## 自由函数

#### `AcquireD3D11Backbuffer`

获取 D3D11 后缓冲诊断引用；调用方必须在 ResizeBuffers 前 Release。

```cpp
bool AcquireD3D11Backbuffer(Device&, ID3D11Texture2D**)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `ID3D11Texture2D**` | - |

返回：`bool`

```cpp
auto result = AcquireD3D11Backbuffer(device, data);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:70`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L70)

---

#### `ApplicationOverlayCacheStats`

读取应用级 D3D9 覆盖层缓存统计。

```cpp
OverlayCacheStats ApplicationOverlayCacheStats(IDirect3DDevice9* device, OverlayAtlasSlot slot)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |
| `slot` | `OverlayAtlasSlot` | - |

返回：`OverlayCacheStats`

```cpp
auto result = ApplicationOverlayCacheStats(device, slot);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:74`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L74)

---

#### `CaptureD3D9GeneratedMips`

通过显式点采样读取捕获 DX9 隐藏的 AUTOGEN mip 级别。

```cpp
HRESULT CaptureD3D9GeneratedMips(IDirect3DDevice9*, IDirect3DTexture9*, bool sceneActive, ModelTextureData&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `IDirect3DDevice9*` | - |
| `-` | `IDirect3DTexture9*` | - |
| `sceneActive` | `bool` | - |
| `-` | `ModelTextureData&` | - |

返回：`HRESULT`

```cpp
auto result = CaptureD3D9GeneratedMips(data, data2, sceneActive, modelTextureData);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9_mip_capture.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9_mip_capture.hpp#L11)

---

#### `CheckD3D11ModelCompatibility`

D3D11 模型兼容检查（兼容旧拼写）。

```cpp
constexpr D3D11CompatibilityResult CheckD3D11ModelCompatibility(D3D11ModelCompatibility mode, bool shaderDoubles)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `mode` | `D3D11ModelCompatibility` | - |
| `shaderDoubles` | `bool` | - |

返回：`D3D11CompatibilityResult`

```cpp
auto result = CheckD3D11ModelCompatibility(mode, shaderDoubles);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L25)

---

#### `CreateBorrowedModelTextureCache`

创建 D3D9 借用式模型纹理缓存。

```cpp
std::unique_ptr<BorrowedModelTextureCache> CreateBorrowedModelTextureCache(IDirect3DDevice9*)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `IDirect3DDevice9*` | - |

返回：`std::unique_ptr<BorrowedModelTextureCache>`

```cpp
auto result = CreateBorrowedModelTextureCache(data);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:61`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L61)

---

#### `CreateBorrowedOverlayCache`

创建 D3D9 借用式覆盖层缓存。

```cpp
std::unique_ptr<BorrowedOverlayCache> CreateBorrowedOverlayCache(IDirect3DDevice9* device)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |

返回：`std::unique_ptr<BorrowedOverlayCache>`

```cpp
auto result = CreateBorrowedOverlayCache(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:72`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L72)

---

#### `CreateD3D11Device`

创建 D3D11 窗口设备。

```cpp
D3D11Bundle CreateD3D11Device(const SwapchainDesc&, D3D11Driver, D3D11ModelOptions = {})
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SwapchainDesc&` | - |
| `-` | `D3D11Driver` | - |
| `-` | `D3D11ModelOptions` | `{}` |

返回：`D3D11Bundle`

```cpp
auto result = CreateD3D11Device(swapchainDesc, d3D11Driver, d3D11ModelOptions);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:49`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L49)

---

#### `CreateD3D11ModelTexture`

创建 D3D11 模型纹理。

```cpp
Handle CreateD3D11ModelTexture(Device&, const ModelTextureData&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `const ModelTextureData&` | - |

返回：`Handle`

```cpp
auto result = CreateD3D11ModelTexture(device, modelTextureData);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:61`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L61)

---

#### `CreateD3D11OffscreenDevice`

创建 D3D11 离屏设备（无 HWND/交换链）。

```cpp
D3D11Bundle CreateD3D11OffscreenDevice(std::uint32_t width, std::uint32_t height, D3D11Driver, D3D11ModelOptions = {})
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `-` | `D3D11Driver` | - |
| `-` | `D3D11ModelOptions` | `{}` |

返回：`D3D11Bundle`

```cpp
auto result = CreateD3D11OffscreenDevice(width, height, d3D11Driver, d3D11ModelOptions);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:51`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L51)

---

#### `CreateD3D12Device`

创建 D3D12 窗口设备。

```cpp
D3D12Bundle CreateD3D12Device(const SwapchainDesc&, D3D12Driver, D3D12Options = {})
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SwapchainDesc&` | - |
| `-` | `D3D12Driver` | - |
| `-` | `D3D12Options` | `{}` |

返回：`D3D12Bundle`

```cpp
auto result = CreateD3D12Device(swapchainDesc, d3D12Driver, d3D12Options);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp:47`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp#L47)

---

#### `CreateD3D12OffscreenDevice`

创建 D3D12 离屏设备（无 HWND/交换链）。

```cpp
D3D12Bundle CreateD3D12OffscreenDevice(std::uint32_t width, std::uint32_t height, D3D12Driver, D3D12Options = {})
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `-` | `D3D12Driver` | - |
| `-` | `D3D12Options` | `{}` |

返回：`D3D12Bundle`

```cpp
auto result = CreateD3D12OffscreenDevice(width, height, d3D12Driver, d3D12Options);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp:49`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp#L49)

---

#### `CreateD3D9Device`

包装已存在的原生 IDirect3DDevice9，创建 RHI 设备。

```cpp
std::unique_ptr<Device> CreateD3D9Device(IDirect3DDevice9* device)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |

返回：`std::unique_ptr<Device>`

```cpp
auto result = CreateD3D9Device(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L11)

---

#### `CreateD3D9Swapchain`

为已存在的原生 DX9 设备创建交换链控制器。

```cpp
std::unique_ptr<Swapchain> CreateD3D9Swapchain(Device&, IDirect3DDevice9*)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `IDirect3DDevice9*` | - |

返回：`std::unique_ptr<Swapchain>`

```cpp
auto result = CreateD3D9Swapchain(device, data);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:13`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L13)

---

#### `CreateD3D9TexturePreparer`

创建 DX9 纹理准备服务；DLL 缺失时返回空。

```cpp
std::unique_ptr<TexturePreparer> CreateD3D9TexturePreparer(IDirect3DDevice9* device)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |

返回：`std::unique_ptr<TexturePreparer>`

```cpp
auto result = CreateD3D9TexturePreparer(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:15`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L15)

---

#### `CreateMetalDevice`

创建 Metal 窗口设备。

```cpp
BackendDevice CreateMetalDevice(const SwapchainDesc&, const BackendOptions&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SwapchainDesc&` | - |
| `-` | `const BackendOptions&` | - |

返回：`BackendDevice`

```cpp
auto result = CreateMetalDevice(swapchainDesc, backendOptions);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp:10`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp#L10)

---

#### `CreateMetalOffscreenDevice`

创建 Metal 离屏设备。

```cpp
OffscreenBackendDevice CreateMetalOffscreenDevice(unsigned width, unsigned height, const BackendOptions&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `unsigned` | - |
| `height` | `unsigned` | - |
| `-` | `const BackendOptions&` | - |

返回：`OffscreenBackendDevice`

```cpp
auto result = CreateMetalOffscreenDevice(width, height, backendOptions);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp#L8)

---

#### `CreateVulkanDevice`

创建 Vulkan 窗口设备。

```cpp
VulkanBundle CreateVulkanDevice(const SwapchainDesc&, VulkanDriver = VulkanDriver::Hardware, VulkanOptions = {})
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SwapchainDesc&` | - |
| `-` | `VulkanDriver` | `VulkanDriver::Hardware` |
| `-` | `VulkanOptions` | `{}` |

返回：`VulkanBundle`

```cpp
auto result = CreateVulkanDevice(swapchainDesc, vulkanDriver, vulkanOptions);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:67`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L67)

---

#### `CreateVulkanOffscreenDevice`

创建 Vulkan 离屏设备（无线/交换链扩展）。

```cpp
VulkanBundle CreateVulkanOffscreenDevice(std::uint32_t width, std::uint32_t height, VulkanDriver = VulkanDriver::Hardware, VulkanOptions = {})
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `-` | `VulkanDriver` | `VulkanDriver::Hardware` |
| `-` | `VulkanOptions` | `{}` |

返回：`VulkanBundle`

```cpp
auto result = CreateVulkanOffscreenDevice(width, height, vulkanDriver, vulkanOptions);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:51`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L51)

---

#### `DeferVulkanAcquireForTest`

一次性注入 `VK_NOT_READY` 图像获取，不破坏交换链。

```cpp
bool DeferVulkanAcquireForTest(Device&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |

返回：`bool`

```cpp
auto result = DeferVulkanAcquireForTest(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:65`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L65)

---

#### `DrawCachedHudSpriteInScene`

在已激活 DX9 场景中绘制缓存 HUD 精灵。

```cpp
bool DrawCachedHudSpriteInScene(IDirect3DDevice9* device, OverlayAtlasSlot slot, std::uint64_t revision, TextureDesc texture, TexturePixels pixels, const void* vertices, std::size_t bytes, SamplerDesc sampler, InSceneLineDraw draw, long* drawResult, bool readOnlyDepthStencil = false)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |
| `slot` | `OverlayAtlasSlot` | - |
| `revision` | `std::uint64_t` | - |
| `texture` | `TextureDesc` | - |
| `pixels` | `TexturePixels` | - |
| `vertices` | `const void*` | - |
| `bytes` | `std::size_t` | - |
| `sampler` | `SamplerDesc` | - |
| `draw` | `InSceneLineDraw` | - |
| `drawResult` | `long*` | - |
| `readOnlyDepthStencil` | `bool` | `false` |

返回：`bool`

```cpp
auto result = DrawCachedHudSpriteInScene(device, slot, revision, texture, pixels, vertices, bytes, sampler, draw, drawResult, readOnlyDepthStencil);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:75`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L75)

---

#### `DrawHudSpriteInScene`

在已激活 DX9 场景中绘制 HUD 精灵。

```cpp
bool DrawHudSpriteInScene(IDirect3DDevice9* device, TextureDesc texture, TexturePixels pixels, const void* vertices, std::size_t bytes, SamplerDesc sampler, InSceneLineDraw draw, long* drawResult, bool readOnlyDepthStencil = false)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |
| `texture` | `TextureDesc` | - |
| `pixels` | `TexturePixels` | - |
| `vertices` | `const void*` | - |
| `bytes` | `std::size_t` | - |
| `sampler` | `SamplerDesc` | - |
| `draw` | `InSceneLineDraw` | - |
| `drawResult` | `long*` | - |
| `readOnlyDepthStencil` | `bool` | `false` |

返回：`bool`

```cpp
auto result = DrawHudSpriteInScene(device, texture, pixels, vertices, bytes, sampler, draw, drawResult, readOnlyDepthStencil);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:83`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L83)

---

#### `DrawModelBatchInScene`

在已激活 DX9 场景中借用材质状态绘制一个模型批次。

```cpp
bool DrawModelBatchInScene(IDirect3DDevice9* device, const void* vertices, std::size_t vertexBytes, const void* indices, std::size_t indexBytes, std::uint32_t firstIndex, std::uint32_t indexCount, BatchRasterState raster, InSceneIndexedDraw draw, long* drawResult, bool readOnlyDepthStencil = false, bool* drawIssued = nullptr)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |
| `vertices` | `const void*` | - |
| `vertexBytes` | `std::size_t` | - |
| `indices` | `const void*` | - |
| `indexBytes` | `std::size_t` | - |
| `firstIndex` | `std::uint32_t` | - |
| `indexCount` | `std::uint32_t` | - |
| `raster` | `BatchRasterState` | - |
| `draw` | `InSceneIndexedDraw` | - |
| `drawResult` | `long*` | - |
| `readOnlyDepthStencil` | `bool` | `false` |
| `drawIssued` | `bool*` | `nullptr` |

返回：`bool`

```cpp
auto result = DrawModelBatchInScene(device, vertices, vertexBytes, indices, indexBytes, firstIndex, indexCount, raster, draw, drawResult, readOnlyDepthStencil, drawIssued);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:66`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L66)

---

#### `DrawSelectionBoxInScene`

在已激活 DX9 场景中绘制选择框。

```cpp
bool DrawSelectionBoxInScene(IDirect3DDevice9* device, const void* vertices, std::size_t bytes, InSceneLineDraw draw, long* drawResult, bool readOnlyDepthStencil = false)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |
| `vertices` | `const void*` | - |
| `bytes` | `std::size_t` | - |
| `draw` | `InSceneLineDraw` | - |
| `drawResult` | `long*` | - |
| `readOnlyDepthStencil` | `bool` | `false` |

返回：`bool`

```cpp
auto result = DrawSelectionBoxInScene(device, vertices, bytes, draw, drawResult, readOnlyDepthStencil);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:80`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L80)

---

#### `ForgetApplicationOverlayCache`

释放应用级 D3D9 覆盖层缓存。

```cpp
void ForgetApplicationOverlayCache(IDirect3DDevice9* device)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |

返回：`void`

```cpp
ForgetApplicationOverlayCache(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp:73`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9.hpp#L73)

---

#### `LoseVulkanSurfaceForTest`

一次性注入 Vulkan 表面丢失，用于验收真实重建路径。

```cpp
bool LoseVulkanSurfaceForTest(Device&, VulkanSurfaceLossPoint)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `VulkanSurfaceLossPoint` | - |

返回：`bool`

```cpp
auto result = LoseVulkanSurfaceForTest(device, vulkanSurfaceLossPoint);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:63`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L63)

---

#### `QueryD3D11ModelSupport`

查询 D3D11 的模型兼容支持。

```cpp
D3D11ModelSupport QueryD3D11ModelSupport(Device&, D3D11ModelCompatibility)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `D3D11ModelCompatibility` | - |

返回：`D3D11ModelSupport`

```cpp
auto result = QueryD3D11ModelSupport(device, d3D11ModelCompatibility);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:53`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L53)

---

#### `QueryD3D12Stats`

查询 D3D12 后端统计。

```cpp
D3D12Stats QueryD3D12Stats(Device&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |

返回：`D3D12Stats`

```cpp
auto result = QueryD3D12Stats(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp:51`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp#L51)

---

#### `QueryMetalStats`

查询 Metal 后端统计。

```cpp
MetalStats QueryMetalStats(Device&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |

返回：`MetalStats`

```cpp
auto result = QueryMetalStats(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp#L11)

---

#### `QueryVulkanStats`

查询 Vulkan 后端统计。

```cpp
VulkanStats QueryVulkanStats(Device&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |

返回：`VulkanStats`

```cpp
auto result = QueryVulkanStats(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:53`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L53)

---

#### `ReadD3D11Offscreen`

读取 D3D11 离屏目标。

```cpp
bool ReadD3D11Offscreen(Device&, RgbaImage&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `RgbaImage&` | - |

返回：`bool`

```cpp
auto result = ReadD3D11Offscreen(device, rgbaImage);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:60`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L60)

---

#### `ReadD3D11Swapchain`

诊断读取 D3D11 交换链（EndFrame 之后、Present 之前，仅单样本 RGBA8）。

```cpp
bool ReadD3D11Swapchain(Device&, RgbaImage&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `RgbaImage&` | - |

返回：`bool`

```cpp
auto result = ReadD3D11Swapchain(device, rgbaImage);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:57`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L57)

---

#### `ReadD3D12Swapchain`

读取 D3D12 交换链。

```cpp
bool ReadD3D12Swapchain(Device&, RgbaImage&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `RgbaImage&` | - |

返回：`bool`

```cpp
auto result = ReadD3D12Swapchain(device, rgbaImage);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp:52`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp#L52)

---

#### `ReadMetalPresentation`

读取 Metal 当前呈现。

```cpp
bool ReadMetalPresentation(Device&, RgbaImage&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `RgbaImage&` | - |

返回：`bool`

```cpp
auto result = ReadMetalPresentation(device, rgbaImage);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_metal.hpp#L12)

---

#### `ReadVulkanPresentation`

读取 Vulkan 当前呈现。

```cpp
bool ReadVulkanPresentation(Device&, RgbaImage&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `RgbaImage&` | - |

返回：`bool`

```cpp
auto result = ReadVulkanPresentation(device, rgbaImage);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:66`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L66)

---

#### `RemoveD3D12DeviceForTest`

隔离测试用：移除 D3D12 原生设备。

```cpp
bool RemoveD3D12DeviceForTest(Device&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |

返回：`bool`

```cpp
auto result = RemoveD3D12DeviceForTest(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp:56`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d12.hpp#L56)

---

#### `ReplayD3D11ModelPrefix`

从 clear 到指定绘制数重放 D3D11 模型前缀，并可返回 GPU 时间。

```cpp
ModelReplayResult ReplayD3D11ModelPrefix(Device&, const ModelReplayStream&, std::size_t drawCount, RgbaImage&, D3D11ReplayTiming* timing = nullptr)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `-` | `const ModelReplayStream&` | - |
| `drawCount` | `std::size_t` | - |
| `-` | `RgbaImage&` | - |
| `timing` | `D3D11ReplayTiming*` | `nullptr` |

返回：`ModelReplayResult`

```cpp
auto result = ReplayD3D11ModelPrefix(device, modelReplayStream, drawCount, rgbaImage, timing);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:67`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L67)

---

#### `ResizeD3D11Offscreen`

调整 D3D11 离屏目标；epoch 前进并保留上传。

```cpp
bool ResizeD3D11Offscreen(Device&, std::uint32_t width, std::uint32_t height)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |

返回：`bool`

```cpp
auto result = ResizeD3D11Offscreen(device, width, height);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp:59`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d11.hpp#L59)

---

#### `SetVulkanQueueBlockedForTest`

隔离离屏测试用：阻塞/释放 Vulkan 队列完成。

```cpp
bool SetVulkanQueueBlockedForTest(Device&, bool blocked)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Device&` | - |
| `blocked` | `bool` | - |

返回：`bool`

```cpp
auto result = SetVulkanQueueBlockedForTest(device, blocked);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp:56`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_vulkan.hpp#L56)

---
