# 应用层图形接口

CommandBuffer / Graphics / SystemInfo / CommandBufferPool：应用层录制、调度、能力查询与命令缓冲区复用；RHI 类型不进入这一层。

头文件：`include/mikudancestudio/graphics/command_buffer.hpp`, `include/mikudancestudio/graphics/command_buffer_pool.hpp`, `include/mikudancestudio/graphics/graphics.hpp`, `include/mikudancestudio/graphics/system_info.hpp`, `include/mikudancestudio/graphics/types.hpp`, `include/mikudancestudio/graphics_host.hpp`, `include/mikudancestudio/graphics_scene.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`BlendFactor`](#type-graphics-blendfactor) | 枚举 | 混合因子；与 RHI 的 BatchRasterState 对应 |
| [`BufferDesc`](#type-graphics-bufferdesc) | 结构体 | 通用缓冲描述：用途、字节数与是否动态更新 |
| [`BufferUsage`](#type-graphics-bufferusage) | 枚举 | GraphicsBuffer 的用途：顶点、索引、常量或结构化缓冲 |
| [`ByteView`](#type-graphics-byteview) | 结构体 | 只读字节视图；命令与资源创建会复制所需字节，不持有调用方内存 |
| [`Color`](#type-graphics-color) | 结构体 | 线性 RGBA 颜色值，用于清屏与历史初始化 |
| [`CommandBuffer`](#type-graphics-commandbuffer) | 类 | 有序 CPU 命令流：录制目标、视口、管线、绘制、Blit、临时 RT 与 Fence；不直接触碰 GPU |
| [`CommandBufferPool`](#type-graphics-commandbufferpool) | 类 | 命令缓冲区容器池：Get 返回已清空缓冲区；调度复制命令后即可 Release |
| [`CompareOp`](#type-graphics-compareop) | 枚举 | 深度/模板比较函数；不包含设备相关行为 |
| [`ComputeQueueType`](#type-graphics-computequeuetype) | 枚举 | 异步计算队列偏好；M4 前 API 保留但返回 not_implemented |
| [`CullMode`](#type-graphics-cullmode) | 枚举 | 三角形剔除模式：不剔除、顺时针或逆时针 |
| [`DeviceLimits`](#type-graphics-devicelimits) | 结构体 | 设备维度/数量上限与常量缓冲约束；0 表示未知或未实现，不保证显存充足 |
| [`FormatSupport`](#type-graphics-formatsupport) | 结构体 | 某格式在查询用途下的能力；known=false 表示未知，不等于支持 |
| [`FormatUsage`](#type-graphics-formatusage) | 枚举 | 格式能力查询的用途维度：渲染、采样、混合或回读 |
| [`Graphics`](#type-graphics-graphics) | 类 | 应用层执行入口：帧作用域内调度 CommandBuffer，Submit 编译并执行；创建 RenderTexture/Mesh/Texture/Material |
| [`GraphicsBufferHandle`](#type-graphics-graphicsbufferhandle) | 结构体 | 不透明通用缓冲句柄；由 Graphics::CreateBuffer 返回 |
| [`GraphicsCamera`](#type-graphics-graphicscamera) | 结构体 | 手动相机参数：position/rotation/distance/fov/perspective、逐通道 Bezier interpolation，以及可选的 parentModel/parentBone（通过模型骨骼 attachment 组合相机世界变换） |
| [`GraphicsDeviceType`](#type-graphics-graphicsdevicetype) | 枚举 | 应用层可见的后端类别，用于诊断与能力查询；不携带原生设备或句柄 |
| [`GraphicsFeatures`](#type-graphics-graphicsfeatures) | 结构体 | 已实现的图形特性开关；`copyTexture` 只在后端实现精确纹理拷贝时为 true，不报告 API 理论能力 |
| [`GraphicsFence`](#type-graphics-graphicsfence) | 结构体 | 公共不透明完成令牌：Submit 成功后返回；IsComplete 轮询、Wait 等待并收集当前帧，ReadTarget 也会等待 |
| [`GraphicsFenceType`](#type-graphics-graphicsfencetype) | 枚举 | GraphicsFence 的同步类型：图形队列或异步队列 |
| [`GraphicsFormat`](#type-graphics-graphicsformat) | 枚举 | 公共纹理/渲染目标格式；由 Graphics 层映射到 RHI 内部格式，sRGB 与线性 UNORM 分开表达 |
| [`GraphicsHost`](#type-graphics-graphicshost) | 类 | 宿主生命周期边界：离屏或窗口上下文、帧提交/回读/释放、LiveFrameCount/PendingFrameCount/MemoryStats；普通应用不接触 Device/Swapchain |
| [`GraphicsMemoryStats`](#type-graphics-graphicsmemorystats) | 结构体 | 后端内存只读统计：当前 allocatedBytes 与峰值 peakAllocatedBytes；Vulkan 为 backend-owned VkDeviceMemory，非 Vulkan 返回零 |
| [`GraphicsModelMotion`](#type-graphics-graphicsmodelmotion) | 结构体 | 按模型槽的 VMD 动作描述：slot 为槽号，path 为动作文件；独立模型走 MotionClip，PMM 场景通过 session 轨道替换 |
| [`GraphicsModelSlot`](#type-graphics-graphicsmodelslot) | 结构体 | PMM 显式模型槽：slot 为 PMM 槽号，path 为该槽模型文件；优先于按位置排列的 modelPaths |
| [`GraphicsResult`](#type-graphics-graphicsresult) | 结构体 | 执行/创建结果：success 加可读 reason；失败不产生半帧 |
| [`GraphicsScene`](#type-graphics-graphicsscene) | 类 | 场景层便捷入口：加载 PMX 或 PMM + 资产 + 可选 VMD，按帧 Seek/Advance/AdvanceTime 生成不可变 SceneFrame；提供相机覆盖/清除/keys 清除、播放范围/循环/时钟/帧数上限、物理/FPS 设置与 PMM SaveScene，析构时自动 UnloadScene |
| [`GraphicsSceneDesc`](#type-graphics-graphicsscenedesc) | 结构体 | 场景加载描述：scenePath/modelPath/modelPaths/modelSlots、cameraMotionPath/modelMotionPath、assetsDirectory、尺寸与 enforcePlaybackRange（加载时恢复 PMM 裁剪为强制约束） |
| [`GraphicsStats`](#type-graphics-graphicsstats) | 结构体 | 应用层执行统计：执行次数、编译帧数、校验失败、命令/Pass 数与池字节 |
| [`GraphicsWindowDesc`](#type-graphics-graphicswindowdesc) | 结构体 | 窗口宿主创建参数：系统、原生窗口句柄、XCB/Wayland display 指针和初始客户区尺寸；句柄生命周期由宿主保证 |
| [`GraphicsWindowSystem`](#type-graphics-graphicswindowsystem) | 枚举 | 宿主窗口系统枚举：Win32/Cocoa/XCB/Wayland/Android；只出现在 graphics_host.hpp，普通应用不接触原生窗口类型 |
| [`IndexFormat`](#type-graphics-indexformat) | 枚举 | 索引宽度：16 位或 32 位 |
| [`LoadOp`](#type-graphics-loadop) | 枚举 | Pass 附件的加载策略：保留、清空或丢弃旧内容 |
| [`MaterialDesc`](#type-graphics-materialdesc) | 结构体 | 材质描述：内置模型材质或程序化材质，加显式光栅状态 |
| [`MaterialHandle`](#type-graphics-materialhandle) | 结构体 | 不透明材质句柄；由 Graphics::CreateMaterial 返回 |
| [`MaterialKind`](#type-graphics-materialkind) | 枚举 | 材质种类：内置模型材质或未来注册的通用着色器程序 |
| [`Matrix4x4`](#type-graphics-matrix4x4) | 结构体 | 行主序、行向量约定的 4x4 矩阵；投影深度区间为 D3D 的 [0,1] |
| [`MeshDesc`](#type-graphics-meshdesc) | 结构体 | 网格描述：顶点布局、索引格式与顶点/索引字节；由 Graphics 复制为不可变资源版本 |
| [`MeshHandle`](#type-graphics-meshhandle) | 结构体 | 不透明网格句柄；由 Graphics::CreateMesh 返回，跨 context 使用会被拒绝 |
| [`PoolStats`](#type-graphics-poolstats) | 结构体 | CommandBufferPool 统计：获取、释放、复用、分配次数与池字节 |
| [`RasterState`](#type-graphics-rasterstate) | 结构体 | 公共光栅状态：深度测试/写入、比较函数、混合因子、剔除与线框；与 RHI 的 BatchRasterState 对应 |
| [`RenderTargetBinding`](#type-graphics-rendertargetbinding) | 结构体 | 单个颜色或深度附件：纹理句柄、load/store、清屏值 |
| [`RenderTargetReadback`](#type-graphics-rendertargetreadback) | 结构体 | 公共渲染目标回读结果：尺寸、公共格式与紧密排列的 RGBA8/深度字节；仅用于验证、导出和 A/B，不作为每帧业务读回路径 |
| [`RenderTextureDesc`](#type-graphics-rendertexturedesc) | 结构体 | 渲染目标描述：尺寸、格式、访问位、mip/层/采样数与可选跨帧历史 |
| [`RenderTextureHandle`](#type-graphics-rendertexturehandle) | 结构体 | 不透明渲染目标句柄；由 Graphics::CreateRenderTexture 或 CommandBuffer::GetTemporaryRT 返回 |
| [`SceneFrame`](#type-graphics-sceneframe) | 类 | 不透明场景帧：由场景层生产、宿主内部导入 Graphics；携带 scene id，支持同一宿主隔离多个 GraphicsScene 的资源版本 |
| [`StoreOp`](#type-graphics-storeop) | 枚举 | Pass 附件的存储策略：写回或丢弃本次结果 |
| [`SynchronisationStage`](#type-graphics-synchronisationstage) | 枚举 | Fence 插入阶段：顶点处理或像素处理之后 |
| [`SystemInfo`](#type-graphics-systeminfo) | 类 | 能力快照入口：Current 返回当前上下文快照，Refresh 在设备重建后重新查询；未知能力保持保守值 |
| [`SystemInfoSnapshot`](#type-graphics-systeminfosnapshot) | 结构体 | 当前 Graphics 上下文的能力快照：设备、上限、特性、格式支持与坐标约定；设备替换后 epoch 递增 |
| [`TextureAccess`](#type-graphics-textureaccess) | 枚举 | RenderTexture 的访问位：颜色/深度附件、可采样、可拷贝回读；创建后不可更改 |
| [`TextureDesc`](#type-graphics-texturedesc) | 结构体 | 采样纹理描述：尺寸、格式与 mip 策略；创建时复制像素 |
| [`TextureHandle`](#type-graphics-texturehandle) | 结构体 | 不透明采样纹理句柄；由 Graphics::CreateTexture 返回 |
| [`TextureMipPolicy`](#type-graphics-texturemippolicy) | 枚举 | 采样纹理的 mip 策略：单层或生成线性 mip 链 |
| [`VertexLayout`](#type-graphics-vertexlayout) | 枚举 | 公共顶点布局；与便携 RHI 的顶点布局一一映射，支持 PMX 的 0–4 组附加 UV |
| [`Viewport`](#type-graphics-viewport) | 结构体 | 目标像素空间的视口；左上原点、整数覆盖、深度区间 [minDepth,maxDepth] |

<a id="type-graphics-blendfactor"></a>

### BlendFactor <sub>枚举</sub>

混合因子；与 RHI 的 BatchRasterState 对应。

```cpp
enum class BlendFactor
```

来源：[`include/mikudancestudio/graphics/types.hpp:34`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L34)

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

<a id="type-graphics-bufferdesc"></a>

### BufferDesc <sub>结构体</sub>

通用缓冲描述：用途、字节数与是否动态更新。

```cpp
struct BufferDesc
```

来源：[`include/mikudancestudio/graphics/types.hpp:144`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L144)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `usage` | `BufferUsage` | `BufferUsage::Constant` | - |
| `size` | `std::size_t` | `0` | - |
| `dynamic` | `bool` | `false` | - |

---

<a id="type-graphics-bufferusage"></a>

### BufferUsage <sub>枚举</sub>

GraphicsBuffer 的用途：顶点、索引、常量或结构化缓冲。

```cpp
enum class BufferUsage
```

来源：[`include/mikudancestudio/graphics/types.hpp:32`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L32)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Vertex` | `0` | - |
| `Index` | `1` | - |
| `Constant` | `2` | - |
| `Structured` | `3` | - |

---

<a id="type-graphics-byteview"></a>

### ByteView <sub>结构体</sub>

只读字节视图；命令与资源创建会复制所需字节，不持有调用方内存。

```cpp
struct ByteView
```

来源：[`include/mikudancestudio/graphics/types.hpp:66`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L66)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `data` | `const void*` | `nullptr` | - |
| `size` | `std::size_t` | `0` | - |

---

<a id="type-graphics-color"></a>

### Color <sub>结构体</sub>

线性 RGBA 颜色值，用于清屏与历史初始化。

```cpp
struct Color
```

来源：[`include/mikudancestudio/graphics/types.hpp:71`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L71)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `r` | `float` | `0` | - |
| `g` | `float` | `0` | - |
| `b` | `float` | `0` | - |
| `a` | `float` | `1` | - |

---

<a id="type-graphics-commandbuffer"></a>

### CommandBuffer <sub>类</sub>

有序 CPU 命令流：录制目标、视口、管线、绘制、Blit、临时 RT 与 Fence；不直接触碰 GPU。

> Ordered CPU command stream. Recording does not touch the GPU; Graphics owns scheduling and frame submission.

```cpp
class CommandBuffer
```

来源：[`include/mikudancestudio/graphics/command_buffer.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/command_buffer.hpp#L12)

**方法**

<details><summary><code>CommandBuffer()</code></summary>

```cpp
CommandBuffer instance();
```

</details>

<details><summary><code>~CommandBuffer()</code></summary>

</details>

<details><summary><code>CommandBuffer(CommandBuffer&&) noexcept</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `CommandBuffer&&` | - |

```cpp
CommandBuffer instance(commandBuffer);
```

</details>

<details><summary><code>CommandBuffer& operator=(CommandBuffer&&) noexcept</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `CommandBuffer&&` | - |

</details>

<details><summary><code>CommandBuffer(const CommandBuffer&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const CommandBuffer&` | - |

```cpp
CommandBuffer instance(commandBuffer);
```

</details>

<details><summary><code>CommandBuffer& operator=(const CommandBuffer&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const CommandBuffer&` | - |

</details>

<details><summary><code>void SetRenderTarget(RenderTextureHandle color, RenderTextureHandle depth = {}, LoadOp colorLoad = LoadOp::Clear, StoreOp colorStore = StoreOp::Store, LoadOp depthLoad = LoadOp::Clear, StoreOp depthStore = StoreOp::Store, Color clear = {0, 0, 0, 1}, float clearDepth = 1, std::uint8_t clearStencil = 0)</code></summary>

Render target / pass state.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `color` | `RenderTextureHandle` | - |
| `depth` | `RenderTextureHandle` | `{}` |
| `colorLoad` | `LoadOp` | `LoadOp::Clear` |
| `colorStore` | `StoreOp` | `StoreOp::Store` |
| `depthLoad` | `LoadOp` | `LoadOp::Clear` |
| `depthStore` | `StoreOp` | `StoreOp::Store` |
| `clear` | `Color` | `{0, 0, 0, 1}` |
| `clearDepth` | `float` | `1` |
| `clearStencil` | `std::uint8_t` | `0` |

```cpp
commandBuffer.SetRenderTarget(color, depth, colorLoad, colorStore, depthLoad, depthStore, clear, clearDepth, clearStencil);
```

</details>

<details><summary><code>void SetRenderTargets(const RenderTargetBinding* colors, std::size_t colorCount, const RenderTargetBinding* depth = nullptr)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `colors` | `const RenderTargetBinding*` | - |
| `colorCount` | `std::size_t` | - |
| `depth` | `const RenderTargetBinding*` | `nullptr` |

```cpp
commandBuffer.SetRenderTargets(colors, colorCount, depth);
```

</details>

<details><summary><code>void ClearRenderTarget(bool color, bool depth, bool stencil, Color clear, float clearDepth, std::uint8_t clearStencil)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `color` | `bool` | - |
| `depth` | `bool` | - |
| `stencil` | `bool` | - |
| `clear` | `Color` | - |
| `clearDepth` | `float` | - |
| `clearStencil` | `std::uint8_t` | - |

```cpp
commandBuffer.ClearRenderTarget(color, depth, stencil, clear, clearDepth, clearStencil);
```

</details>

<details><summary><code>void SetViewport(Viewport viewport)</code></summary>

Pipeline and bindings.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `viewport` | `Viewport` | - |

```cpp
commandBuffer.SetViewport(viewport);
```

</details>

<details><summary><code>void SetPipeline(MaterialHandle material, int pass = -1)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `material` | `MaterialHandle` | - |
| `pass` | `int` | `-1` |

```cpp
commandBuffer.SetPipeline(material, pass);
```

</details>

<details><summary><code>void SetTexture(std::uint32_t slot, TextureHandle texture)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `slot` | `std::uint32_t` | - |
| `texture` | `TextureHandle` | - |

```cpp
commandBuffer.SetTexture(slot, texture);
```

</details>

<details><summary><code>void SetConstantBuffer(std::uint32_t slot, ByteView bytes)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `slot` | `std::uint32_t` | - |
| `bytes` | `ByteView` | - |

```cpp
commandBuffer.SetConstantBuffer(slot, bytes);
```

</details>

<details><summary><code>void DrawMesh(MeshHandle mesh, const Matrix4x4& world, MaterialHandle material, std::uint32_t submesh = 0, int pass = -1)</code></summary>

Draw / copy / post-process.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `mesh` | `MeshHandle` | - |
| `world` | `const Matrix4x4&` | - |
| `material` | `MaterialHandle` | - |
| `submesh` | `std::uint32_t` | `0` |
| `pass` | `int` | `-1` |

```cpp
commandBuffer.DrawMesh(mesh, world, material, submesh, pass);
```

</details>

<details><summary><code>void Blit(TextureHandle source, RenderTextureHandle destination, MaterialHandle material = {})</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `TextureHandle` | - |
| `destination` | `RenderTextureHandle` | - |
| `material` | `MaterialHandle` | `{}` |

```cpp
commandBuffer.Blit(source, destination, material);
```

</details>

<details><summary><code>void Blit(RenderTextureHandle source, RenderTextureHandle destination, MaterialHandle material = {})</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `RenderTextureHandle` | - |
| `destination` | `RenderTextureHandle` | - |
| `material` | `MaterialHandle` | `{}` |

```cpp
commandBuffer.Blit(source, destination, material);
```

</details>

<details><summary><code>void CopyTexture(TextureHandle source, RenderTextureHandle destination)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `TextureHandle` | - |
| `destination` | `RenderTextureHandle` | - |

```cpp
commandBuffer.CopyTexture(source, destination);
```

</details>

<details><summary><code>void GenerateMips(RenderTextureHandle texture)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderTextureHandle` | - |

```cpp
commandBuffer.GenerateMips(texture);
```

</details>

<details><summary><code>TemporaryTextureId GetTemporaryRT(const RenderTextureDesc& description)</code></summary>

Temporary render targets. The returned handle is valid until Release.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const RenderTextureDesc&` | - |

```cpp
auto result = commandBuffer.GetTemporaryRT(description);
```

</details>

<details><summary><code>void ReleaseTemporaryRT(TemporaryTextureId texture)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `TemporaryTextureId` | - |

```cpp
commandBuffer.ReleaseTemporaryRT(texture);
```

</details>

<details><summary><code>void SetGlobalTexture(std::uint32_t name, TextureHandle texture)</code></summary>

Global shader state (recorded for later compilation).

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `std::uint32_t` | - |
| `texture` | `TextureHandle` | - |

```cpp
commandBuffer.SetGlobalTexture(name, texture);
```

</details>

<details><summary><code>void SetGlobalFloat(std::uint32_t name, float value)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `std::uint32_t` | - |
| `value` | `float` | - |

```cpp
commandBuffer.SetGlobalFloat(name, value);
```

</details>

<details><summary><code>void SetGlobalVector(std::uint32_t name, float x, float y, float z, float w)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `std::uint32_t` | - |
| `x` | `float` | - |
| `y` | `float` | - |
| `z` | `float` | - |
| `w` | `float` | - |

```cpp
commandBuffer.SetGlobalVector(name, x, y, z, w);
```

</details>

<details><summary><code>void BeginSample(const char* name)</code></summary>

Profiling and synchronization.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `const char*` | - |

```cpp
commandBuffer.BeginSample(name);
```

</details>

<details><summary><code>void EndSample()</code></summary>

```cpp
commandBuffer.EndSample();
```

</details>

<details><summary><code>GraphicsFence CreateGraphicsFence(GraphicsFenceType type, SynchronisationStage stage)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `type` | `GraphicsFenceType` | - |
| `stage` | `SynchronisationStage` | - |

```cpp
auto result = commandBuffer.CreateGraphicsFence(type, stage);
```

</details>

<details><summary><code>void WaitOnGraphicsFence(GraphicsFence fence)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `fence` | `GraphicsFence` | - |

```cpp
commandBuffer.WaitOnGraphicsFence(fence);
```

</details>

<details><summary><code>void Clear()</code></summary>

Lifecycle / diagnostics.

```cpp
commandBuffer.Clear();
```

</details>

<details><summary><code>bool Empty() const</code></summary>

```cpp
auto result = commandBuffer.Empty();
```

</details>

<details><summary><code>std::size_t SizeInBytes() const</code></summary>

```cpp
auto result = commandBuffer.SizeInBytes();
```

</details>

<details><summary><code>bool Validate(std::string& reason) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `std::string&` | - |

```cpp
auto result = commandBuffer.Validate(reason);
```

</details>

<details><summary><code>void SetName(const std::string& name)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `const std::string&` | - |

```cpp
commandBuffer.SetName(name);
```

</details>

<details><summary><code>const std::string& Name() const</code></summary>

```cpp
auto result = commandBuffer.Name();
```

</details>

---

<a id="type-graphics-commandbufferpool"></a>

### CommandBufferPool <sub>类</sub>

命令缓冲区容器池：Get 返回已清空缓冲区；调度复制命令后即可 Release。

> Reuses CPU command containers. Scheduling copies commands into the frame stream, so a buffer can be released immediately after ExecuteCommandBuffer.

```cpp
class CommandBufferPool
```

来源：[`include/mikudancestudio/graphics/command_buffer_pool.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/command_buffer_pool.hpp#L8)

**方法**

<details><summary><code>static CommandBuffer* Get(const char* name = nullptr)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `const char*` | `nullptr` |

```cpp
auto result = CommandBufferPool::Get(name);
```

</details>

<details><summary><code>static bool Release(CommandBuffer* buffer)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `buffer` | `CommandBuffer*` | - |

```cpp
auto result = CommandBufferPool::Release(buffer);
```

</details>

<details><summary><code>static PoolStats Stats()</code></summary>

```cpp
auto result = CommandBufferPool::Stats();
```

</details>

---

<a id="type-graphics-compareop"></a>

### CompareOp <sub>枚举</sub>

深度/模板比较函数；不包含设备相关行为。

```cpp
enum class CompareOp
```

来源：[`include/mikudancestudio/graphics/types.hpp:33`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L33)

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

<a id="type-graphics-computequeuetype"></a>

### ComputeQueueType <sub>枚举</sub>

异步计算队列偏好；M4 前 API 保留但返回 not_implemented。

```cpp
enum class ComputeQueueType
```

来源：[`include/mikudancestudio/graphics/types.hpp:49`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L49)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Default` | `0` | - |
| `Background` | `1` | - |
| `Urgent` | `2` | - |

---

<a id="type-graphics-cullmode"></a>

### CullMode <sub>枚举</sub>

三角形剔除模式：不剔除、顺时针或逆时针。

```cpp
enum class CullMode
```

来源：[`include/mikudancestudio/graphics/types.hpp:47`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L47)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `None` | `0` | - |
| `Clockwise` | `1` | - |
| `CounterClockwise` | `2` | - |

---

<a id="type-graphics-devicelimits"></a>

### DeviceLimits <sub>结构体</sub>

设备维度/数量上限与常量缓冲约束；0 表示未知或未实现，不保证显存充足。

```cpp
struct DeviceLimits
```

来源：[`include/mikudancestudio/graphics/types.hpp:166`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L166)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `maxTextureSize` | `std::uint32_t` | `0` | - |
| `maxRenderTargetSize` | `std::uint32_t` | `0` | - |
| `maxColorAttachments` | `std::uint32_t` | `0` | - |
| `constantBufferAlignment` | `std::uint32_t` | `16` | - |
| `maxConstantBufferBytes` | `std::uint64_t` | `0` | - |
| `maxFrameConstantBytes` | `std::uint64_t` | `0` | - |

---

<a id="type-graphics-formatsupport"></a>

### FormatSupport <sub>结构体</sub>

某格式在查询用途下的能力；known=false 表示未知，不等于支持。

```cpp
struct FormatSupport
```

来源：[`include/mikudancestudio/graphics/types.hpp:159`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L159)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `known` | `bool` | `false` | - |
| `render` | `bool` | `false` | - |
| `sample` | `bool` | `false` | - |
| `blend` | `bool` | `false` | - |
| `readback` | `bool` | `false` | - |
| `sampleCounts` | `std::uint32_t` | `1` | Bit set for each supported sample count: 1 \| 2 \| 4 \| 8. |

---

<a id="type-graphics-formatusage"></a>

### FormatUsage <sub>枚举</sub>

格式能力查询的用途维度：渲染、采样、混合或回读。

```cpp
enum class FormatUsage
```

来源：[`include/mikudancestudio/graphics/types.hpp:20`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L20)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Render` | `0` | - |
| `Sample` | `1` | - |
| `Blend` | `2` | - |
| `Readback` | `3` | - |

---

<a id="type-graphics-graphics"></a>

### Graphics <sub>类</sub>

应用层执行入口：帧作用域内调度 CommandBuffer，Submit 编译并执行；创建 RenderTexture/Mesh/Texture/Material。已支持 clear/copy/基础 DrawMesh，模型场景与编辑器接入仍在推进。

> Execution entry for the application layer. M1 only validates and reports that no Graphics context is initialized; M2 wires the frame compiler.

```cpp
class Graphics
```

来源：[`include/mikudancestudio/graphics/graphics.hpp:9`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/graphics.hpp#L9)

**方法**

<details><summary><code>static GraphicsResult ExecuteCommandBuffer(CommandBuffer& buffer)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `buffer` | `CommandBuffer&` | - |

```cpp
auto result = Graphics::ExecuteCommandBuffer(buffer);
```

</details>

<details><summary><code>static GraphicsResult Submit(GraphicsFence* fence = nullptr)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `fence` | `GraphicsFence*` | `nullptr` |

```cpp
auto result = Graphics::Submit(fence);
```

</details>

<details><summary><code>static GraphicsResult ExecuteCommandBufferImmediate(CommandBuffer& buffer, GraphicsFence* fence = nullptr)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `buffer` | `CommandBuffer&` | - |
| `fence` | `GraphicsFence*` | `nullptr` |

```cpp
auto result = Graphics::ExecuteCommandBufferImmediate(buffer, fence);
```

</details>

<details><summary><code>static GraphicsResult ExecuteCommandBufferAsync(CommandBuffer& buffer, ComputeQueueType queueType)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `buffer` | `CommandBuffer&` | - |
| `queueType` | `ComputeQueueType` | - |

```cpp
auto result = Graphics::ExecuteCommandBufferAsync(buffer, queueType);
```

</details>

<details><summary><code>static MeshHandle CreateMesh(const MeshDesc& description, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const MeshDesc&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::CreateMesh(description, reason);
```

</details>

<details><summary><code>static TextureHandle CreateTexture(const TextureDesc& description, ByteView pixels, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const TextureDesc&` | - |
| `pixels` | `ByteView` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::CreateTexture(description, pixels, reason);
```

</details>

<details><summary><code>static RenderTextureHandle CreateRenderTexture(const RenderTextureDesc& description, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const RenderTextureDesc&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::CreateRenderTexture(description, reason);
```

</details>

<details><summary><code>static MaterialHandle CreateMaterial(const MaterialDesc& description, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const MaterialDesc&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::CreateMaterial(description, reason);
```

</details>

<details><summary><code>static GraphicsBufferHandle CreateBuffer(const BufferDesc& description, ByteView bytes, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const BufferDesc&` | - |
| `bytes` | `ByteView` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::CreateBuffer(description, bytes, reason);
```

</details>

<details><summary><code>static void Destroy(MeshHandle handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `handle` | `MeshHandle` | - |

```cpp
Graphics::Destroy(handle);
```

</details>

<details><summary><code>static void Destroy(TextureHandle handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `handle` | `TextureHandle` | - |

```cpp
Graphics::Destroy(handle);
```

</details>

<details><summary><code>static void Destroy(RenderTextureHandle handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `handle` | `RenderTextureHandle` | - |

```cpp
Graphics::Destroy(handle);
```

</details>

<details><summary><code>static void Destroy(MaterialHandle handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `handle` | `MaterialHandle` | - |

```cpp
Graphics::Destroy(handle);
```

</details>

<details><summary><code>static void Destroy(GraphicsBufferHandle handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `handle` | `GraphicsBufferHandle` | - |

```cpp
Graphics::Destroy(handle);
```

</details>

<details><summary><code>static const SystemInfoSnapshot& Info()</code></summary>

```cpp
auto result = Graphics::Info();
```

</details>

<details><summary><code>static GraphicsStats Stats()</code></summary>

```cpp
auto result = Graphics::Stats();
```

</details>

---

<a id="type-graphics-graphicsbufferhandle"></a>

### GraphicsBufferHandle <sub>结构体</sub>

不透明通用缓冲句柄；由 Graphics::CreateBuffer 返回。

```cpp
struct GraphicsBufferHandle
```

来源：[`include/mikudancestudio/graphics/types.hpp:114`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L114)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

---

<a id="type-graphics-graphicscamera"></a>

### GraphicsCamera <sub>结构体</sub>

手动相机参数：position/rotation/distance/fov/perspective、逐通道 Bezier interpolation，以及可选的 parentModel/parentBone（通过模型骨骼 attachment 组合相机世界变换）。

```cpp
struct GraphicsCamera
```

来源：[`include/mikudancestudio/graphics_scene.hpp:30`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics_scene.hpp#L30)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `position` | `std::array<float, 3>` | `{}` | - |
| `rotation` | `std::array<float, 3>` | `{}` | - |
| `distance` | `float` | `-45` | - |
| `fov` | `float` | `45` | - |
| `perspective` | `std::uint8_t` | `0` | - |
| `interpolation` | `std::array<std::array<std::uint8_t, 4>, 6>` | `{}` | Per-channel Bezier controls x1,x2,y1,y2: position xyz, rotation, distance, fov. All-zero is linear. |
| `parentModel` | `std::int32_t` | `-1` | Read back by CurrentCamera; SetCamera/SetCameraKey reject explicit parent overrides until bone-attached camera editing is supported. |
| `parentBone` | `std::int32_t` | `-1` | - |

---

<a id="type-graphics-graphicsdevicetype"></a>

### GraphicsDeviceType <sub>枚举</sub>

应用层可见的后端类别，用于诊断与能力查询；不携带原生设备或句柄。

```cpp
enum class GraphicsDeviceType
```

来源：[`include/mikudancestudio/graphics/types.hpp:10`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L10)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Unknown` | `0` | - |
| `Null` | `1` | - |
| `Direct3D9` | `2` | - |
| `Direct3D11` | `3` | - |
| `Direct3D12` | `4` | - |
| `Vulkan` | `5` | - |
| `Metal` | `6` | - |

---

<a id="type-graphics-graphicsfeatures"></a>

### GraphicsFeatures <sub>结构体</sub>

已实现的图形特性开关；`copyTexture` 只在后端实现精确纹理拷贝时为 true，不报告 API 理论能力。

```cpp
struct GraphicsFeatures
```

来源：[`include/mikudancestudio/graphics/types.hpp:172`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L172)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `compute` | `bool` | `false` | - |
| `instancing` | `bool` | `false` | - |
| `asyncCompute` | `bool` | `false` | - |
| `multisampledTextures` | `bool` | `false` | - |
| `wireframe` | `bool` | `false` | - |
| `offscreen` | `bool` | `false` | - |
| `presentation` | `bool` | `false` | - |
| `history` | `bool` | `false` | - |
| `copyTexture` | `bool` | `false` | - |
| `graphicsFence` | `bool` | `false` | - |

---

<a id="type-graphics-graphicsfence"></a>

### GraphicsFence <sub>结构体</sub>

公共不透明完成令牌：Submit 成功后返回；IsComplete 轮询、Wait 等待并收集当前帧，ReadTarget 也会等待。业务层不应在渲染线程长期阻塞等待。

```cpp
struct GraphicsFence
```

来源：[`include/mikudancestudio/graphics/types.hpp:202`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L202)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>bool IsValid() const</code></summary>

```cpp
auto result = graphicsFence.IsValid();
```

</details>

<details><summary><code>bool IsComplete() const</code></summary>

```cpp
auto result = graphicsFence.IsComplete();
```

</details>

<details><summary><code>bool Wait(std::uint32_t timeoutMs)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `timeoutMs` | `std::uint32_t` | - |

```cpp
auto result = graphicsFence.Wait(timeoutMs);
```

</details>

---

<a id="type-graphics-graphicsfencetype"></a>

### GraphicsFenceType <sub>枚举</sub>

GraphicsFence 的同步类型：图形队列或异步队列。

```cpp
enum class GraphicsFenceType
```

来源：[`include/mikudancestudio/graphics/types.hpp:50`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L50)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `GraphicsQueueSynchronisation` | `0` | - |
| `AsyncQueueSynchronisation` | `1` | - |

---

<a id="type-graphics-graphicsformat"></a>

### GraphicsFormat <sub>枚举</sub>

公共纹理/渲染目标格式；由 Graphics 层映射到 RHI 内部格式，sRGB 与线性 UNORM 分开表达。

```cpp
enum class GraphicsFormat
```

来源：[`include/mikudancestudio/graphics/types.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L11)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Rgba8Unorm` | `0` | - |
| `Rgba8Srgb` | `1` | - |
| `R8Unorm` | `2` | - |
| `R32Float` | `3` | - |
| `Rgba16Float` | `4` | - |
| `Depth24Stencil8` | `5` | - |
| `Depth32FloatStencil8` | `6` | - |

---

<a id="type-graphics-graphicshost"></a>

### GraphicsHost <sub>类</sub>

宿主生命周期边界：离屏或窗口上下文、帧提交/回读/释放、LiveFrameCount/PendingFrameCount/MemoryStats；普通应用不接触 Device/Swapchain。

```cpp
class GraphicsHost
```

来源：[`include/mikudancestudio/graphics_host.hpp:51`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics_host.hpp#L51)

**方法**

<details><summary><code>static std::unique_ptr<GraphicsHost> CreateOffscreen(std::uint32_t width, std::uint32_t height, GraphicsDeviceType deviceType, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `deviceType` | `GraphicsDeviceType` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = GraphicsHost::CreateOffscreen(width, height, deviceType, reason);
```

</details>

<details><summary><code>static std::unique_ptr<GraphicsHost> CreateForWindow(const GraphicsWindowDesc& window, GraphicsDeviceType deviceType, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `window` | `const GraphicsWindowDesc&` | - |
| `deviceType` | `GraphicsDeviceType` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = GraphicsHost::CreateForWindow(window, deviceType, reason);
```

</details>

<details><summary><code>~GraphicsHost()</code></summary>

</details>

<details><summary><code>GraphicsHost(const GraphicsHost&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const GraphicsHost&` | - |

```cpp
GraphicsHost instance(graphicsHost);
```

</details>

<details><summary><code>GraphicsHost& operator=(const GraphicsHost&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const GraphicsHost&` | - |

</details>

<details><summary><code>bool BeginFrame(std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.BeginFrame(reason);
```

</details>

<details><summary><code>bool EndFrame(std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.EndFrame(reason);
```

</details>

<details><summary><code>bool ReadTarget(RenderTextureHandle target, RenderTargetReadback& readback, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `target` | `RenderTextureHandle` | - |
| `readback` | `RenderTargetReadback&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.ReadTarget(target, readback, reason);
```

</details>

<details><summary><code>bool ReadTarget(const SceneFrame& frame, RenderTargetReadback& readback, std::string& reason)</code></summary>

Explicit scene namespace; avoids relying on the most recently submitted scene when several SceneFrames are alive.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |
| `readback` | `RenderTargetReadback&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.ReadTarget(frame, readback, reason);
```

</details>

<details><summary><code>bool ReadPresentation(RenderTargetReadback& readback, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `readback` | `RenderTargetReadback&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.ReadPresentation(readback, reason);
```

</details>

<details><summary><code>bool SubmitFrame(const SceneFrame& frame, GraphicsFence* fence, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |
| `fence` | `GraphicsFence*` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.SubmitFrame(frame, fence, reason);
```

</details>

<details><summary><code>bool SubmitCommandBuffer(CommandBuffer& commands, GraphicsFence* fence, std::string& reason)</code></summary>

Execute a compiled CommandBuffer through the public scheduling path and finish the implicit frame. Caller must not have BeginFrame active.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `commands` | `CommandBuffer&` | - |
| `fence` | `GraphicsFence*` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.SubmitCommandBuffer(commands, fence, reason);
```

</details>

<details><summary><code>bool UnloadScene(std::uint64_t scene, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `scene` | `std::uint64_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.UnloadScene(scene, reason);
```

</details>

<details><summary><code>bool ReleaseFrame(const SceneFrame& frame, std::string& reason)</code></summary>

Release one frame's render-scene resources; later frames of the same logical scene remain readable.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.ReleaseFrame(frame, reason);
```

</details>

<details><summary><code>std::size_t LiveFrameCount() const</code></summary>

Diagnostic counts: submitted-but-unreleased frame namespaces and submitted-but-not-yet-collected frames.

```cpp
auto result = graphicsHost.LiveFrameCount();
```

</details>

<details><summary><code>std::size_t PendingFrameCount() const</code></summary>

```cpp
auto result = graphicsHost.PendingFrameCount();
```

</details>

<details><summary><code>GraphicsMemoryStats MemoryStats() const</code></summary>

Backend-owned device memory when available; zeros for non-Vulkan.

```cpp
auto result = graphicsHost.MemoryStats();
```

</details>

<details><summary><code>bool Resize(std::uint32_t width, std::uint32_t height, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.Resize(width, height, reason);
```

</details>

<details><summary><code>bool Present(std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.Present(reason);
```

</details>

<details><summary><code>GraphicsDeviceType DeviceType() const</code></summary>

```cpp
auto result = graphicsHost.DeviceType();
```

</details>

<details><summary><code>SystemInfoSnapshot Info() const</code></summary>

```cpp
auto result = graphicsHost.Info();
```

</details>

---

<a id="type-graphics-graphicsmemorystats"></a>

### GraphicsMemoryStats <sub>结构体</sub>

后端内存只读统计：当前 allocatedBytes 与峰值 peakAllocatedBytes；Vulkan 为 backend-owned VkDeviceMemory，非 Vulkan 返回零。

> Host-only lifetime owner. Applications record through CommandBuffer/Graphics; device and swapchain details stay inside the implementation.

```cpp
struct GraphicsMemoryStats
```

来源：[`include/mikudancestudio/graphics_host.hpp:46`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics_host.hpp#L46)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `allocatedBytes` | `std::uint64_t` | `0` | - |
| `peakAllocatedBytes` | `std::uint64_t` | `0` | - |

---

<a id="type-graphics-graphicsmodelmotion"></a>

### GraphicsModelMotion <sub>结构体</sub>

按模型槽的 VMD 动作描述：slot 为槽号，path 为动作文件；独立模型走 MotionClip，PMM 场景通过 session 轨道替换。

```cpp
struct GraphicsModelMotion
```

来源：[`include/mikudancestudio/graphics_scene.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics_scene.hpp#L25)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint8_t` | `1` | - |
| `path` | `std::filesystem::path` | - | - |

---

<a id="type-graphics-graphicsmodelslot"></a>

### GraphicsModelSlot <sub>结构体</sub>

PMM 显式模型槽：slot 为 PMM 槽号，path 为该槽模型文件；优先于按位置排列的 modelPaths。

```cpp
struct GraphicsModelSlot
```

来源：[`include/mikudancestudio/graphics_scene.hpp:20`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics_scene.hpp#L20)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint8_t` | `1` | - |
| `path` | `std::filesystem::path` | - | - |

---

<a id="type-graphics-graphicsresult"></a>

### GraphicsResult <sub>结构体</sub>

执行/创建结果：success 加可读 reason；失败不产生半帧。

```cpp
struct GraphicsResult
```

来源：[`include/mikudancestudio/graphics/types.hpp:179`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L179)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `success` | `bool` | `false` | - |
| `reason` | `std::string` | - | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-graphicsscene"></a>

### GraphicsScene <sub>类</sub>

场景层便捷入口：加载 PMX 或 PMM + 资产 + 可选 VMD，按帧 Seek/Advance/AdvanceTime 生成不可变 SceneFrame；提供相机覆盖/清除/keys 清除、播放范围/循环/时钟/帧数上限、物理/FPS 设置与 PMM SaveScene，析构时自动 UnloadScene。

> Scene-layer convenience above Graphics: loads one PMX model and produces immutable SceneFrames. It owns CPU scene state, never a Device or Swapchain.

```cpp
class GraphicsScene
```

来源：[`include/mikudancestudio/graphics_scene.hpp:68`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics_scene.hpp#L68)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `kDefaultAdvanceFrameLimit` | `std::uint32_t` | `1000000` | - |

**方法**

<details><summary><code>static std::unique_ptr<GraphicsScene> Load(const GraphicsSceneDesc& description, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const GraphicsSceneDesc&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = GraphicsScene::Load(description, reason);
```

</details>

<details><summary><code>~GraphicsScene()</code></summary>

</details>

<details><summary><code>GraphicsScene(const GraphicsScene&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const GraphicsScene&` | - |

```cpp
GraphicsScene instance(graphicsScene);
```

</details>

<details><summary><code>GraphicsScene& operator=(const GraphicsScene&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const GraphicsScene&` | - |

</details>

<details><summary><code>bool Seek(std::uint32_t frame, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `std::uint32_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.Seek(frame, reason);
```

</details>

<details><summary><code>bool Advance(std::string& reason)</code></summary>

Advance one frame; explicit playback trim wins over track-length bounds.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.Advance(reason);
```

</details>

<details><summary><code>bool AdvanceTime(double seconds, std::string& reason)</code></summary>

Convert elapsed seconds to whole frames using the scene's FPS limit.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `seconds` | `double` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.AdvanceTime(seconds, reason);
```

</details>

<details><summary><code>void ResetPlaybackClock()</code></summary>

Drop retained sub-frame time, e.g. after an explicit Seek.

```cpp
graphicsScene.ResetPlaybackClock();
```

</details>

<details><summary><code>void SetAdvanceFrameLimit(std::uint32_t frames)</code></summary>

Maximum frames one AdvanceTime call may advance (default 1,000,000).

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frames` | `std::uint32_t` | - |

```cpp
graphicsScene.SetAdvanceFrameLimit(frames);
```

</details>

<details><summary><code>std::uint32_t AdvanceFrameLimit() const</code></summary>

```cpp
auto result = graphicsScene.AdvanceFrameLimit();
```

</details>

<details><summary><code>void SetPlaybackLoop(bool enabled)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `enabled` | `bool` | - |

```cpp
graphicsScene.SetPlaybackLoop(enabled);
```

</details>

<details><summary><code>bool PlaybackLoop() const</code></summary>

```cpp
auto result = graphicsScene.PlaybackLoop();
```

</details>

<details><summary><code>bool Build(SceneFrame& frame, std::string& reason) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `SceneFrame&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.Build(frame, reason);
```

</details>

<details><summary><code>bool BuildCommandBuffer(CommandBuffer& commands, RenderTextureHandle& target, std::string& reason) const</code></summary>

Compile the current scene frame into the public command-buffer transport. Stage 1 carries an already compiled scene payload; submission goes through Graphics::ExecuteCommandBuffer/Submit rather than GraphicsHost::SubmitFrame.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `commands` | `CommandBuffer&` | - |
| `target` | `RenderTextureHandle&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.BuildCommandBuffer(commands, target, reason);
```

</details>

<details><summary><code>std::uint64_t SceneId() const</code></summary>

```cpp
auto result = graphicsScene.SceneId();
```

</details>

<details><summary><code>std::uint32_t FrameCount() const</code></summary>

Highest camera/model VMD frame + 1; zero when no motion track is loaded.

```cpp
auto result = graphicsScene.FrameCount();
```

</details>

<details><summary><code>bool HasFrameRange() const</code></summary>

False when no VMD/manual-key range is known; Seek is then delegated to the runtime without a public upper bound.

```cpp
auto result = graphicsScene.HasFrameRange();
```

</details>

<details><summary><code>bool PlaybackRange(std::uint32_t& start, std::uint32_t& end) const</code></summary>

PMM playback trim from the session timeline; false for standalone scenes or invalid/empty ranges.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `start` | `std::uint32_t&` | - |
| `end` | `std::uint32_t&` | - |

```cpp
auto result = graphicsScene.PlaybackRange(start, end);
```

</details>

<details><summary><code>bool SetPlaybackRange(std::uint32_t start, std::uint32_t end, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `start` | `std::uint32_t` | - |
| `end` | `std::uint32_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.SetPlaybackRange(start, end, reason);
```

</details>

<details><summary><code>bool SaveScene(const std::filesystem::path& path, std::string& reason) const</code></summary>

Persist the current PMM session (timeline/camera edits) to a file.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `path` | `const std::filesystem::path&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.SaveScene(path, reason);
```

</details>

<details><summary><code>void ClearPlaybackRange()</code></summary>

Remove the explicit playback trim; Seek is bounded by FrameCount only.

```cpp
graphicsScene.ClearPlaybackRange();
```

</details>

<details><summary><code>std::uint32_t CurrentFrame() const</code></summary>

```cpp
auto result = graphicsScene.CurrentFrame();
```

</details>

<details><summary><code>bool SetPhysicsMode(unsigned mode, std::string& reason)</code></summary>

Delegate to the CPU runtime's physics mode (0 off, 1 on).

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `mode` | `unsigned` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.SetPhysicsMode(mode, reason);
```

</details>

<details><summary><code>bool SetFpsLimit(unsigned limit, std::string& reason)</code></summary>

PMM FPS limit (30/60/1000); not a frame-range limit.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `limit` | `unsigned` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.SetFpsLimit(limit, reason);
```

</details>

<details><summary><code>bool SetPhysicsFloor(bool enabled, std::string& reason)</code></summary>

Physics floor/collision ground; rendering floor visibility is separate.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `enabled` | `bool` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.SetPhysicsFloor(enabled, reason);
```

</details>

<details><summary><code>bool SetCamera(const GraphicsCamera& camera, std::string& reason)</code></summary>

Manual camera override for frames built after this call. A loaded camera VMD still wins on subsequent Seek calls.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `camera` | `const GraphicsCamera&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.SetCamera(camera, reason);
```

</details>

<details><summary><code>bool SetCameraKey(std::uint32_t frame, const GraphicsCamera& camera, std::string& reason)</code></summary>

Manual camera keyframes; applied by Seek when no camera VMD is loaded.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `std::uint32_t` | - |
| `camera` | `const GraphicsCamera&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.SetCameraKey(frame, camera, reason);
```

</details>

<details><summary><code>bool RemoveCameraKey(std::uint32_t frame, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `std::uint32_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.RemoveCameraKey(frame, reason);
```

</details>

<details><summary><code>bool CurrentCamera(GraphicsCamera& camera) const</code></summary>

Effective camera for the current frame when a manual/camera override is active; false when the scene uses its default/session camera only.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `camera` | `GraphicsCamera&` | - |

```cpp
auto result = graphicsScene.CurrentCamera(camera);
```

</details>

<details><summary><code>bool HasCameraOverride() const</code></summary>

```cpp
auto result = graphicsScene.HasCameraOverride();
```

</details>

<details><summary><code>bool HasFixedCamera() const</code></summary>

```cpp
auto result = graphicsScene.HasFixedCamera();
```

</details>

<details><summary><code>bool HasCameraKeys() const</code></summary>

```cpp
auto result = graphicsScene.HasCameraKeys();
```

</details>

<details><summary><code>bool ClearCameraKeys()</code></summary>

Remove manual camera keys while retaining a fixed camera override.

```cpp
auto result = graphicsScene.ClearCameraKeys();
```

</details>

<details><summary><code>void ClearCameraOverride()</code></summary>

Drop fixed/manual camera keys and restore the session/default camera.

```cpp
graphicsScene.ClearCameraOverride();
```

</details>

---

<a id="type-graphics-graphicsscenedesc"></a>

### GraphicsSceneDesc <sub>结构体</sub>

场景加载描述：scenePath/modelPath/modelPaths/modelSlots、cameraMotionPath/modelMotionPath、assetsDirectory、尺寸与 enforcePlaybackRange（加载时恢复 PMM 裁剪为强制约束）。

```cpp
struct GraphicsSceneDesc
```

来源：[`include/mikudancestudio/graphics_scene.hpp:45`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics_scene.hpp#L45)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `modelPath` | `std::filesystem::path` | - | - |
| `assetsDirectory` | `std::filesystem::path` | - | - |
| `enforcePlaybackRange` | `bool` | `false` | Restore PMM timeline playback trim as an enforced range on load. |
| `scenePath` | `std::filesystem::path` | - | Optional PMM scene; modelPath supplies the fallback resolved model bytes. |
| `modelPaths` | `std::vector<std::filesystem::path>` | - | Optional PMM slot mapping: index N-1 supplies slot N. Missing entries fall back to modelPath. |
| `modelSlots` | `std::vector<GraphicsModelSlot>` | - | Explicit PMM slot mapping; takes precedence over modelPaths. |
| `modelMotions` | `std::vector<GraphicsModelMotion>` | - | Optional per-slot VMD action tracks. |
| `cameraMotionPath` | `std::filesystem::path` | - | Optional VMD camera track; applied as a standalone camera override. |
| `modelMotionPath` | `std::filesystem::path` | - | Optional model VMD bound to slot 0. |
| `width` | `std::uint32_t` | `128` | - |
| `height` | `std::uint32_t` | `128` | - |

---

<a id="type-graphics-graphicsstats"></a>

### GraphicsStats <sub>结构体</sub>

应用层执行统计：执行次数、编译帧数、校验失败、命令/Pass 数与池字节。

```cpp
struct GraphicsStats
```

来源：[`include/mikudancestudio/graphics/types.hpp:185`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L185)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `executions` | `std::uint64_t` | `0` | - |
| `compiledFrames` | `std::uint64_t` | `0` | - |
| `validationFailures` | `std::uint64_t` | `0` | - |
| `commandsRecorded` | `std::uint64_t` | `0` | - |
| `compiledPasses` | `std::uint64_t` | `0` | - |
| `poolBytes` | `std::size_t` | `0` | - |

---

<a id="type-graphics-graphicswindowdesc"></a>

### GraphicsWindowDesc <sub>结构体</sub>

窗口宿主创建参数：系统、原生窗口句柄、XCB/Wayland display 指针和初始客户区尺寸；句柄生命周期由宿主保证。

```cpp
struct GraphicsWindowDesc
```

来源：[`include/mikudancestudio/graphics_host.hpp:36`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics_host.hpp#L36)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `system` | `GraphicsWindowSystem` | `GraphicsWindowSystem::Xcb` | - |
| `handle` | `std::uintptr_t` | `0` | - |
| `display` | `std::uintptr_t` | `0` | XCB/Wayland: Display*/wl_display*; Win32/Cocoa/Android: 0. |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |

---

<a id="type-graphics-graphicswindowsystem"></a>

### GraphicsWindowSystem <sub>枚举</sub>

宿主窗口系统枚举：Win32/Cocoa/XCB/Wayland/Android；只出现在 graphics_host.hpp，普通应用不接触原生窗口类型。

```cpp
enum class GraphicsWindowSystem
```

来源：[`include/mikudancestudio/graphics_host.hpp:34`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics_host.hpp#L34)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Win32` | `0` | - |
| `Cocoa` | `1` | - |
| `Xcb` | `2` | - |
| `Wayland` | `3` | - |
| `Android` | `4` | - |

---

<a id="type-graphics-indexformat"></a>

### IndexFormat <sub>枚举</sub>

索引宽度：16 位或 32 位。

```cpp
enum class IndexFormat
```

来源：[`include/mikudancestudio/graphics/types.hpp:31`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L31)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `UInt16` | `0` | - |
| `UInt32` | `1` | - |

---

<a id="type-graphics-loadop"></a>

### LoadOp <sub>枚举</sub>

Pass 附件的加载策略：保留、清空或丢弃旧内容。

```cpp
enum class LoadOp
```

来源：[`include/mikudancestudio/graphics/types.hpp:21`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L21)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Load` | `0` | - |
| `Clear` | `1` | - |
| `Discard` | `2` | - |

---

<a id="type-graphics-materialdesc"></a>

### MaterialDesc <sub>结构体</sub>

材质描述：内置模型材质或程序化材质，加显式光栅状态。

```cpp
struct MaterialDesc
```

来源：[`include/mikudancestudio/graphics/types.hpp:137`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L137)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `kind` | `MaterialKind` | `MaterialKind::BuiltinModel` | - |
| `raster` | `RasterState` | - | - |
| `program` | `std::uint32_t` | `0` | Opaque id from a future program registry; zero for built-in materials. |

---

<a id="type-graphics-materialhandle"></a>

### MaterialHandle <sub>结构体</sub>

不透明材质句柄；由 Graphics::CreateMaterial 返回。

```cpp
struct MaterialHandle
```

来源：[`include/mikudancestudio/graphics/types.hpp:111`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L111)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

---

<a id="type-graphics-materialkind"></a>

### MaterialKind <sub>枚举</sub>

材质种类：内置模型材质或未来注册的通用着色器程序。

```cpp
enum class MaterialKind
```

来源：[`include/mikudancestudio/graphics/types.hpp:48`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L48)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `BuiltinModel` | `0` | - |
| `Program` | `1` | - |

---

<a id="type-graphics-matrix4x4"></a>

### Matrix4x4 <sub>结构体</sub>

行主序、行向量约定的 4x4 矩阵；投影深度区间为 D3D 的 [0,1]。

> Row-major, row-vector convention, matching the portable RHI boundary.

```cpp
struct Matrix4x4
```

来源：[`include/mikudancestudio/graphics/types.hpp:81`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L81)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `m` | `float` | `{}` | - |

---

<a id="type-graphics-meshdesc"></a>

### MeshDesc <sub>结构体</sub>

网格描述：顶点布局、索引格式与顶点/索引字节；由 Graphics 复制为不可变资源版本。

```cpp
struct MeshDesc
```

来源：[`include/mikudancestudio/graphics/types.hpp:130`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L130)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `layout` | `VertexLayout` | `VertexLayout::PositionNormalUv` | - |
| `indexFormat` | `IndexFormat` | `IndexFormat::UInt16` | - |
| `vertices` | `ByteView` | - | - |
| `indices` | `ByteView` | - | - |

---

<a id="type-graphics-meshhandle"></a>

### MeshHandle <sub>结构体</sub>

不透明网格句柄；由 Graphics::CreateMesh 返回，跨 context 使用会被拒绝。

```cpp
struct MeshHandle
```

来源：[`include/mikudancestudio/graphics/types.hpp:102`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L102)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

---

<a id="type-graphics-poolstats"></a>

### PoolStats <sub>结构体</sub>

CommandBufferPool 统计：获取、释放、复用、分配次数与池字节。

```cpp
struct PoolStats
```

来源：[`include/mikudancestudio/graphics/types.hpp:191`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L191)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `gets` | `std::uint64_t` | `0` | - |
| `releases` | `std::uint64_t` | `0` | - |
| `reuses` | `std::uint64_t` | `0` | - |
| `allocations` | `std::uint64_t` | `0` | - |
| `bytes` | `std::size_t` | `0` | - |

---

<a id="type-graphics-rasterstate"></a>

### RasterState <sub>结构体</sub>

公共光栅状态：深度测试/写入、比较函数、混合因子、剔除与线框；与 RHI 的 BatchRasterState 对应。

```cpp
struct RasterState
```

来源：[`include/mikudancestudio/graphics/types.hpp:93`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L93)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `depthTest` | `bool` | `true` | - |
| `depthWrite` | `bool` | `true` | - |
| `alphaBlend` | `bool` | `true` | - |
| `depthCompare` | `CompareOp` | `CompareOp::LessEqual` | - |
| `sourceBlend` | `BlendFactor` | `BlendFactor::SourceAlpha` | - |
| `destinationBlend` | `BlendFactor` | `BlendFactor::InvSourceAlpha` | - |
| `cull` | `CullMode` | `CullMode::CounterClockwise` | - |
| `wireframe` | `bool` | `false` | - |

---

<a id="type-graphics-rendertargetbinding"></a>

### RenderTargetBinding <sub>结构体</sub>

单个颜色或深度附件：纹理句柄、load/store、清屏值。

```cpp
struct RenderTargetBinding
```

来源：[`include/mikudancestudio/graphics/types.hpp:150`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L150)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `texture` | `RenderTextureHandle` | - | - |
| `load` | `LoadOp` | `LoadOp::Clear` | - |
| `store` | `StoreOp` | `StoreOp::Store` | - |
| `clear` | `Color` | `{0, 0, 0, 1}` | - |
| `clearDepth` | `float` | `1` | - |
| `clearStencil` | `std::uint8_t` | `0` | - |

---

<a id="type-graphics-rendertargetreadback"></a>

### RenderTargetReadback <sub>结构体</sub>

公共渲染目标回读结果：尺寸、公共格式与紧密排列的 RGBA8/深度字节；仅用于验证、导出和 A/B，不作为每帧业务读回路径。

```cpp
struct RenderTargetReadback
```

来源：[`include/mikudancestudio/graphics/types.hpp:196`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L196)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `format` | `GraphicsFormat` | `GraphicsFormat::Rgba8Unorm` | - |
| `bytes` | `std::vector<std::uint8_t>` | - | - |

---

<a id="type-graphics-rendertexturedesc"></a>

### RenderTextureDesc <sub>结构体</sub>

渲染目标描述：尺寸、格式、访问位、mip/层/采样数与可选跨帧历史。

```cpp
struct RenderTextureDesc
```

来源：[`include/mikudancestudio/graphics/types.hpp:120`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L120)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `format` | `GraphicsFormat` | `GraphicsFormat::Rgba8Unorm` | - |
| `access` | `std::uint32_t` | `TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource` | - |
| `mips` | `std::uint32_t` | `1` | - |
| `layers` | `std::uint32_t` | `1` | - |
| `samples` | `std::uint32_t` | `1` | - |
| `history` | `std::optional<Color>` | - | Optional cross-frame history; only RGBA8 targets can declare it. |

---

<a id="type-graphics-rendertexturehandle"></a>

### RenderTextureHandle <sub>结构体</sub>

不透明渲染目标句柄；由 Graphics::CreateRenderTexture 或 CommandBuffer::GetTemporaryRT 返回。

```cpp
struct RenderTextureHandle
```

来源：[`include/mikudancestudio/graphics/types.hpp:108`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L108)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

---

<a id="type-graphics-sceneframe"></a>

### SceneFrame <sub>类</sub>

不透明场景帧：由场景层生产、宿主内部导入 Graphics；携带 scene id，支持同一宿主隔离多个 GraphicsScene 的资源版本。

> Immutable scene snapshot produced by the scene layer and imported into the Graphics host. Applications never inspect or construct RHI frames directly.

```cpp
class SceneFrame
```

来源：[`include/mikudancestudio/graphics_host.hpp:13`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics_host.hpp#L13)

**方法**

<details><summary><code>SceneFrame()</code></summary>

```cpp
SceneFrame instance();
```

</details>

<details><summary><code>~SceneFrame()</code></summary>

</details>

<details><summary><code>SceneFrame(SceneFrame&&) noexcept</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `SceneFrame&&` | - |

```cpp
SceneFrame instance(sceneFrame);
```

</details>

<details><summary><code>SceneFrame& operator=(SceneFrame&&) noexcept</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `SceneFrame&&` | - |

</details>

<details><summary><code>SceneFrame(const SceneFrame&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SceneFrame&` | - |

```cpp
SceneFrame instance(sceneFrame);
```

</details>

<details><summary><code>SceneFrame& operator=(const SceneFrame&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SceneFrame&` | - |

</details>

<details><summary><code>bool Empty() const</code></summary>

```cpp
auto result = sceneFrame.Empty();
```

</details>

<details><summary><code>RenderTextureHandle FinalTarget() const</code></summary>

Final RGBA8 target identity; zero when the frame has no final product.

```cpp
auto result = sceneFrame.FinalTarget();
```

</details>

<details><summary><code>std::uint64_t SceneId() const</code></summary>

Scene namespace used by the host; distinct per GraphicsScene.

```cpp
auto result = sceneFrame.SceneId();
```

</details>

---

<a id="type-graphics-storeop"></a>

### StoreOp <sub>枚举</sub>

Pass 附件的存储策略：写回或丢弃本次结果。

```cpp
enum class StoreOp
```

来源：[`include/mikudancestudio/graphics/types.hpp:22`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L22)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Store` | `0` | - |
| `Discard` | `1` | - |

---

<a id="type-graphics-synchronisationstage"></a>

### SynchronisationStage <sub>枚举</sub>

Fence 插入阶段：顶点处理或像素处理之后。

```cpp
enum class SynchronisationStage
```

来源：[`include/mikudancestudio/graphics/types.hpp:51`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L51)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `VertexProcessing` | `0` | - |
| `PixelProcessing` | `1` | - |

---

<a id="type-graphics-systeminfo"></a>

### SystemInfo <sub>类</sub>

能力快照入口：Current 返回当前上下文快照，Refresh 在设备重建后重新查询；未知能力保持保守值。

> Capability snapshot for the current Graphics context. Values are conservative: unsupported/unknown capabilities report false/0/known=false, never a guess.

```cpp
class SystemInfo
```

来源：[`include/mikudancestudio/graphics/system_info.hpp:30`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/system_info.hpp#L30)

**方法**

<details><summary><code>static const SystemInfoSnapshot& Current()</code></summary>

```cpp
auto result = SystemInfo::Current();
```

</details>

<details><summary><code>static bool Refresh(std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `std::string&` | - |

```cpp
auto result = SystemInfo::Refresh(reason);
```

</details>

---

<a id="type-graphics-systeminfosnapshot"></a>

### SystemInfoSnapshot <sub>结构体</sub>

当前 Graphics 上下文的能力快照：设备、上限、特性、格式支持与坐标约定；设备替换后 epoch 递增。

```cpp
struct SystemInfoSnapshot
```

来源：[`include/mikudancestudio/graphics/system_info.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/system_info.hpp#L8)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `epoch` | `std::uint64_t` | `0` | - |
| `deviceType` | `GraphicsDeviceType` | `GraphicsDeviceType::Unknown` | - |
| `deviceName` | `std::string` | - | - |
| `adapterName` | `std::string` | - | - |
| `apiVersion` | `std::string` | - | - |
| `limits` | `DeviceLimits` | - | - |
| `features` | `GraphicsFeatures` | - | - |
| `maxDrawsPerFrame` | `std::uint32_t` | `0` | - |
| `usesReversedZBuffer` | `bool` | `false` | - |
| `usesLoadStoreActions` | `bool` | `true` | - |
| `graphicsUvStartsAtTop` | `bool` | `true` | - |
| `formats` | `std::array<FormatSupport, 7>` | `{}` | Indexed by GraphicsFormat; filled by the context capability probe. |

**方法**

<details><summary><code>FormatSupport QueryFormat(GraphicsFormat format, FormatUsage usage) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `format` | `GraphicsFormat` | - |
| `usage` | `FormatUsage` | - |

```cpp
auto result = systemInfoSnapshot.QueryFormat(format, usage);
```

</details>

<details><summary><code>std::uint32_t QueryMsaaSamples(GraphicsFormat format) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `format` | `GraphicsFormat` | - |

```cpp
auto result = systemInfoSnapshot.QueryMsaaSamples(format);
```

</details>

<details><summary><code>bool SupportsMsaa(GraphicsFormat format, std::uint32_t samples) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `format` | `GraphicsFormat` | - |
| `samples` | `std::uint32_t` | - |

```cpp
auto result = systemInfoSnapshot.SupportsMsaa(format, samples);
```

</details>

---

<a id="type-graphics-textureaccess"></a>

### TextureAccess <sub>枚举</sub>

RenderTexture 的访问位：颜色/深度附件、可采样、可拷贝回读；创建后不可更改。

```cpp
enum class TextureAccess : std::uint32_t
```

来源：[`include/mikudancestudio/graphics/types.hpp:53`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L53)

继承/实现：`std`, `::`, `uint32_t`

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `ColorAttachment` | `1` | - |
| `DepthStencilAttachment` | `2` | - |
| `Sampled` | `4` | - |
| `CopySource` | `8` | - |

---

<a id="type-graphics-texturedesc"></a>

### TextureDesc <sub>结构体</sub>

采样纹理描述：尺寸、格式与 mip 策略；创建时复制像素。

```cpp
struct TextureDesc
```

来源：[`include/mikudancestudio/graphics/types.hpp:87`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L87)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `format` | `GraphicsFormat` | `GraphicsFormat::Rgba8Unorm` | - |
| `mips` | `TextureMipPolicy` | `TextureMipPolicy::SingleLevel` | - |

---

<a id="type-graphics-texturehandle"></a>

### TextureHandle <sub>结构体</sub>

不透明采样纹理句柄；由 Graphics::CreateTexture 返回。

```cpp
struct TextureHandle
```

来源：[`include/mikudancestudio/graphics/types.hpp:105`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L105)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

---

<a id="type-graphics-texturemippolicy"></a>

### TextureMipPolicy <sub>枚举</sub>

采样纹理的 mip 策略：单层或生成线性 mip 链。

```cpp
enum class TextureMipPolicy
```

来源：[`include/mikudancestudio/graphics/types.hpp:85`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L85)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `SingleLevel` | `0` | - |
| `GenerateLinear` | `1` | - |

---

<a id="type-graphics-vertexlayout"></a>

### VertexLayout <sub>枚举</sub>

公共顶点布局；与便携 RHI 的顶点布局一一映射，支持 PMX 的 0–4 组附加 UV。

```cpp
enum class VertexLayout
```

来源：[`include/mikudancestudio/graphics/types.hpp:23`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L23)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `PositionColor` | `0` | - |
| `PositionNormalUv` | `1` | - |
| `PositionNormalUv1` | `2` | - |
| `PositionNormalUv2` | `3` | - |
| `PositionNormalUv3` | `4` | - |
| `PositionNormalUv4` | `5` | - |

---

<a id="type-graphics-viewport"></a>

### Viewport <sub>结构体</sub>

目标像素空间的视口；左上原点、整数覆盖、深度区间 [minDepth,maxDepth]。

```cpp
struct Viewport
```

来源：[`include/mikudancestudio/graphics/types.hpp:75`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L75)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `x` | `std::uint32_t` | `0` | - |
| `y` | `std::uint32_t` | `0` | - |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `minDepth` | `float` | `0` | - |
| `maxDepth` | `float` | `1` | - |

---

## 别名

- [`TemporaryTextureId`](#type-graphics-temporarytextureid) = `RenderTextureHandle`

<a id="type-graphics-temporarytextureid"></a>

### TemporaryTextureId <sub>别名</sub>

临时渲染目标的句柄别名；在 ReleaseTemporaryRT 前有效。

```cpp
using TemporaryTextureId = RenderTextureHandle;
```

来源：[`include/mikudancestudio/graphics/types.hpp:117`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L117)

---

## 自由函数

#### `operator|`

合并 TextureAccess 访问位，生成 RenderTextureDesc::access 的位掩码。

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

来源：[`include/mikudancestudio/graphics/types.hpp:59`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L59)

---

#### `operator|`

合并 TextureAccess 访问位，生成 RenderTextureDesc::access 的位掩码。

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

来源：[`include/mikudancestudio/graphics/types.hpp:62`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/include/mikudancestudio/graphics/types.hpp#L62)

---
