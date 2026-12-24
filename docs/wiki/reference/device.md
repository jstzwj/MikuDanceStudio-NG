# 设备与能力

后端选择、设备抽象、能力查询、完成令牌和资源生命周期。应用代码通常不直接持有 Device，而是通过 SceneRenderer 或 ScenePreviewController 使用它。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`Backend`](#type-rhi-backend) | 枚举 | 图形后端标识 |
| [`BackendDevice`](#type-rhi-backenddevice) | 结构体 | 窗口后端的创建产物：成功时同时给出 `device` 与 `swapchain`；`operator bool` 检查两者是否都非空 |
| [`BackendDriver`](#type-rhi-backenddriver) | 枚举 | 后端驱动偏好：`Hardware` 使用硬件适配器，`Software` 使用 WARP（D3D11/D3D12）或软件 Vulkan 等实现 |
| [`BackendOptions`](#type-rhi-backendoptions) | 结构体 | 创建后端设备的输入：后端、驱动、模型兼容选项、调试层、材质采样策略、Vulkan 库路径、宿主表面和性能分析开关 |
| [`Capabilities`](#type-rhi-capabilities) | 结构体 | 后端实际启用的能力：着色器、compute、异步 compute、纹理渲染目标、设备丢失、纹理复制、光线查询及可选着色器特性 |
| [`CompletionState`](#type-rhi-completionstate) | 枚举 | `PollCompletion` 的返回状态：`Invalid`、`Pending`、`Complete` 或 `DeviceLost` |
| [`CompletionToken`](#type-rhi-completiontoken) | 结构体 | 一次提交的完成令牌，由 `SignalCompletion` 产生 |
| [`Device`](#type-rhi-device) | 类 | 所有后端的抽象设备契约：资源创建、固定/模型/通用管线绘制、显式 Pass、纹理拷贝、历史捕获、完成令牌和 reset 协议 |
| [`DeviceState`](#type-rhi-devicestate) | 枚举 | 设备适配器状态：`Unknown`、`Ready`、`ResetPending` 或 `Removed` |
| [`DeviceStatus`](#type-rhi-devicestatus) | 结构体 | 设备身份与 epoch 快照，用于判断句柄、纹理和提交是否仍属于当前设备 |
| [`OffscreenBackendDevice`](#type-rhi-offscreenbackenddevice) | 结构体 | 离屏后端创建产物：只有 `device`，没有 `swapchain`；失败时用 `reason`、`adapter`、`nativeError` 诊断 |
| [`RasterCapabilities`](#type-rhi-rastercapabilities) | 结构体 | 光栅能力，目前只有 `wireframe` |
| [`RenderTargetLimits`](#type-rhi-rendertargetlimits) | 结构体 | 渲染目标宽高上限；`0` 表示未知或不支持，不代表可用显存 |
| [`ResourceLifecycleCapabilities`](#type-rhi-resourcelifecyclecapabilities) | 结构体 | 设备 reset/replacement 后的资源保留策略：静态 buffer、Rgba8 纹理、动态 buffer 以及原生 reset 的所有权 |
| [`ShaderCapabilities`](#type-rhi-shadercapabilities) | 结构体 | 通用着色器能力：HLSL/SPIR-V、常量/纹理/采样器槽位、常量对齐、每帧常量上限和颜色附件数 |

<a id="type-rhi-backend"></a>

### Backend <sub>枚举</sub>

图形后端标识。决定 `BackendAvailable` 与 `CreateBackendDevice` 选择哪套原生实现；`Null` 只用于契约测试和离屏校验。

```cpp
enum class Backend
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:19`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L19)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Null` | `0` | - |
| `D3D9` | `1` | - |
| `D3D11` | `2` | - |
| `D3D12` | `3` | - |
| `Vulkan` | `4` | - |
| `Metal` | `5` | - |

---

<a id="type-rhi-backenddevice"></a>

### BackendDevice <sub>结构体</sub>

窗口后端的创建产物：成功时同时给出 `device` 与 `swapchain`；`operator bool` 检查两者是否都非空。失败时 `reason`、`adapter`、`nativeError` 提供诊断。

> Factory owns native API selection. Destruction order is intentional: all SceneRenderer owners must detach before the swapchain and device are freed.

```cpp
struct BackendDevice
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp:28`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp#L28)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `device` | `std::unique_ptr<Device>` | - | - |
| `swapchain` | `std::unique_ptr<Swapchain>` | - | - |
| `reason` | `std::string` | - | - |
| `adapter` | `std::string` | - | - |
| `nativeError` | `std::int64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-rhi-backenddriver"></a>

### BackendDriver <sub>枚举</sub>

后端驱动偏好：`Hardware` 使用硬件适配器，`Software` 使用 WARP（D3D11/D3D12）或软件 Vulkan 等实现。

```cpp
enum class BackendDriver
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp:10`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp#L10)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Hardware` | `0` | - |
| `Software` | `1` | - |

---

<a id="type-rhi-backendoptions"></a>

### BackendOptions <sub>结构体</sub>

创建后端设备的输入：后端、驱动、模型兼容选项、调试层、材质采样策略、Vulkan 库路径、宿主表面和性能分析开关。

```cpp
struct BackendOptions
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp:14`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp#L14)

**创建离屏设备**

```cpp
using namespace mikudancestudio::rhi;

BackendOptions options;
options.backend = Backend::Vulkan;
options.driver = BackendDriver::Hardware;
options.debugLayer = true;

auto native = CreateOffscreenBackendDevice(1920, 1080, options);
if (!native)
    return native.reason; // 例如 "vulkan_loader_missing"
auto& device = *native.device;
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `backend` | `Backend` | `Backend::D3D11` | - |
| `driver` | `BackendDriver` | `BackendDriver::Hardware` | - |
| `model` | `ModelOptions` | - | - |
| `debugLayer` | `bool` | `false` | - |
| `materialSampling` | `MaterialSamplingPolicy` | `MaterialSamplingPolicy::PortableTrilinear` | ScenePreviewController applies this to its private pipeline copy. Direct/offscreen consumers explicitly call ApplyMaterialSampling. |
| `vulkanLibrary` | `std::string` | - | - |
| `surface` | `std::shared_ptr<const WindowSurfaceSource>` | - | - |
| `profiling` | `bool` | `false` | - |

---

<a id="type-rhi-capabilities"></a>

### Capabilities <sub>结构体</sub>

后端实际启用的能力：着色器、compute、异步 compute、纹理渲染目标、设备丢失、纹理复制、光线查询及可选着色器特性。

```cpp
struct Capabilities
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:307`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L307)

**注意**

- Vulkan 后端在显式启用对应构建宏时按需协商这两项可选着色器特性；缺少任意一项不影响设备创建，未启用时报告 false。

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `shaders` | `bool` | `false` | - |
| `compute` | `bool` | `false` | - |
| `textureRenderTargets` | `bool` | `false` | - |
| `deviceLoss` | `bool` | `false` | - |
| `copyTexture` | `bool` | `false` | - |
| `asyncCompute` | `bool` | `false` | A second compute queue exists and the backend can submit compute work asynchronously with a pollable/waitable token. |
| `rayQuery` | `bool` | `false` | Inline ray tracing (Vulkan VK_KHR_acceleration_structure + VK_KHR_ray_query), available on both hardware RT GPUs and software Vulkan (Lavapipe). |
| `softwareDevice` | `bool` | `false` | Backend selected a CPU/software rasterizer & ray tracer (e.g. Lavapipe). |
| `shaderInt64Atomics` | `bool` | `false` | 已启用 64 位整数着色器运算及存储缓冲区 64 位整数原子操作。 |
| `shaderFloat16Storage` | `bool` | `false` | 已启用原生 16 位浮点着色器运算及 16 位存储缓冲区访问。 |

---

<a id="type-rhi-completionstate"></a>

### CompletionState <sub>枚举</sub>

`PollCompletion` 的返回状态：`Invalid`、`Pending`、`Complete` 或 `DeviceLost`。

```cpp
enum class CompletionState
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:539`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L539)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Invalid` | `0` | - |
| `Pending` | `1` | - |
| `Complete` | `2` | - |
| `DeviceLost` | `3` | - |

---

<a id="type-rhi-completiontoken"></a>

### CompletionToken <sub>结构体</sub>

一次提交的完成令牌，由 `SignalCompletion` 产生。令牌与渲染目标尺寸无关，只由后端判定完成。

> Completion is independent of target epoch: resizing does not change which queue/device submitted prior work. Only the backend determines completion.

```cpp
struct CompletionToken
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:512`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L512)

**等待 GPU 完成**

```cpp
using namespace mikudancestudio::rhi;

CompletionToken token = device.SignalCompletion();
if (!token)
    return false;
if (device.PollCompletion(token) == CompletionState::Pending)
    device.WaitCompletion(token, 5000);
return device.PollCompletion(token) == CompletionState::Complete;
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `device` | `std::uint64_t` | `0` | - |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-rhi-device"></a>

### Device <sub>类</sub>

所有后端的抽象设备契约：资源创建、固定/模型/通用管线绘制、显式 Pass、纹理拷贝、历史捕获、完成令牌和 reset 协议。应用层优先使用 `SceneRenderer`/`ScenePreviewController`；直接调用 `Device` 的通常是后端、测试和诊断工具。

```cpp
class Device
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:558`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L558)

**注意**

- DispatchComputeBatch 依次执行同步计算，可选返回每次分派的 GPU 纳秒数。零表示缺少可用计时样本。Vulkan 在同一命令缓冲区内用屏障保留读写顺序。
- SharedRgbaDeviceId 返回可共享 RGBA 快照的物理适配器标识。Windows Vulkan 可按队列顺序导出单采样 RGBA8 目标，ShareRgba 的 defer 允许接收端在导入时等待。

**方法**

<details><summary><code>virtual ~Device() = default</code></summary>

</details>

<details><summary><code>virtual Backend BackendType() const = 0</code></summary>

```cpp
auto result = device.BackendType();
```

</details>

<details><summary><code>virtual Capabilities Features() const = 0</code></summary>

```cpp
auto result = device.Features();
```

</details>

<details><summary><code>virtual RenderTargetLimits TargetLimits() const</code></summary>

```cpp
auto result = device.TargetLimits();
```

</details>

<details><summary><code>virtual RasterCapabilities RasterFeatures() const</code></summary>

```cpp
auto result = device.RasterFeatures();
```

</details>

<details><summary><code>virtual ShaderCapabilities ShaderFeatures() const</code></summary>

```cpp
auto result = device.ShaderFeatures();
```

</details>

<details><summary><code>virtual TextureFormatCapabilities FormatFeatures(TextureFormat) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `TextureFormat` | - |

```cpp
auto result = device.FormatFeatures(textureFormat);
```

</details>

<details><summary><code>virtual bool PrepareShaderPipeline(const ShaderPipeline&)</code></summary>

CPU/native shader creation and reflection before any frame is submitted.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ShaderPipeline&` | - |

```cpp
auto result = device.PrepareShaderPipeline(shaderPipeline);
```

</details>

<details><summary><code>virtual bool SetShaderPipeline(const ShaderPipeline&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ShaderPipeline&` | - |

```cpp
auto result = device.SetShaderPipeline(shaderPipeline);
```

</details>

<details><summary><code>virtual bool BindShaderResources(const ShaderResourceBindings&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ShaderResourceBindings&` | - |

```cpp
auto result = device.BindShaderResources(shaderResourceBindings);
```

</details>

<details><summary><code>virtual const char* ShaderDiagnostic() const</code></summary>

```cpp
auto result = device.ShaderDiagnostic();
```

</details>

<details><summary><code>virtual bool PrepareComputeProgram(const ComputeProgramDesc&)</code></summary>

Compute is a separate pipeline stage and resource contract. Backends without compute leave these defaults in place and report Capabilities.compute = false.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ComputeProgramDesc&` | - |

```cpp
auto result = device.PrepareComputeProgram(computeProgramDesc);
```

</details>

<details><summary><code>virtual Handle CreateBottomLevelAS(const AccelerationStructureGeometry*, std::size_t)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const AccelerationStructureGeometry*` | - |
| `-` | `std::size_t` | - |

```cpp
auto result = device.CreateBottomLevelAS(data, value);
```

</details>

<details><summary><code>virtual Handle CreateTopLevelAS(const AccelerationStructureInstance*, std::size_t)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const AccelerationStructureInstance*` | - |
| `-` | `std::size_t` | - |

```cpp
auto result = device.CreateTopLevelAS(data, value);
```

</details>

<details><summary><code>virtual bool DispatchCompute(const ComputeProgramDesc&, const ComputeBinding*, std::size_t, const ComputeTextureBinding*, std::size_t, const ComputeStorageTextureBinding*, std::size_t, const ComputeSamplerBinding*, std::size_t, std::uint32_t, std::uint32_t, std::uint32_t, const ComputeAccelerationStructureBinding* = nullptr, std::size_t = 0)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ComputeProgramDesc&` | - |
| `-` | `const ComputeBinding*` | - |
| `-` | `std::size_t` | - |
| `-` | `const ComputeTextureBinding*` | - |
| `-` | `std::size_t` | - |
| `-` | `const ComputeStorageTextureBinding*` | - |
| `-` | `std::size_t` | - |
| `-` | `const ComputeSamplerBinding*` | - |
| `-` | `std::size_t` | - |
| `-` | `std::uint32_t` | - |
| `-` | `std::uint32_t` | - |
| `-` | `std::uint32_t` | - |
| `-` | `const ComputeAccelerationStructureBinding*` | `nullptr` |
| `-` | `std::size_t` | `0` |

```cpp
auto result = device.DispatchCompute(computeProgramDesc, data, value, data2, value2, data3, value3, data4, value4, value5, value6, value7, data5, value8);
```

</details>

<details><summary><code>virtual bool DispatchComputeBatch(const ComputeDispatch*, std::size_t count, std::uint64_t* gpuNanoseconds = nullptr)</code></summary>

Ordered synchronous dispatches. Optional output has one GPU duration per dispatch in nanoseconds, zero when the backend has no timestamp sample.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ComputeDispatch*` | - |
| `count` | `std::size_t` | - |
| `gpuNanoseconds` | `std::uint64_t*` | `nullptr` |

```cpp
auto result = device.DispatchComputeBatch(data, count, gpuNanoseconds);
```

</details>

<details><summary><code>virtual bool ReadTexture(Handle, void*, std::size_t, std::size_t)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |
| `-` | `void*` | - |
| `-` | `std::size_t` | - |
| `-` | `std::size_t` | - |

```cpp
auto result = device.ReadTexture(handle, data, value, value2);
```

</details>

<details><summary><code>virtual ComputeToken DispatchComputeAsync(const ComputeProgramDesc&, const ComputeBinding*, std::size_t, const ComputeTextureBinding*, std::size_t, const ComputeStorageTextureBinding*, std::size_t, const ComputeSamplerBinding*, std::size_t, std::uint32_t, std::uint32_t, std::uint32_t, CompletionToken, const ComputeAccelerationStructureBinding* = nullptr, std::size_t = 0)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ComputeProgramDesc&` | - |
| `-` | `const ComputeBinding*` | - |
| `-` | `std::size_t` | - |
| `-` | `const ComputeTextureBinding*` | - |
| `-` | `std::size_t` | - |
| `-` | `const ComputeStorageTextureBinding*` | - |
| `-` | `std::size_t` | - |
| `-` | `const ComputeSamplerBinding*` | - |
| `-` | `std::size_t` | - |
| `-` | `std::uint32_t` | - |
| `-` | `std::uint32_t` | - |
| `-` | `std::uint32_t` | - |
| `-` | `CompletionToken` | - |
| `-` | `const ComputeAccelerationStructureBinding*` | `nullptr` |
| `-` | `std::size_t` | `0` |

```cpp
auto result = device.DispatchComputeAsync(computeProgramDesc, data, value, data2, value2, data3, value3, data4, value4, value5, value6, value7, completionToken, data5, value8);
```

</details>

<details><summary><code>virtual CompletionState PollCompute(ComputeToken)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `ComputeToken` | - |

```cpp
auto result = device.PollCompute(computeToken);
```

</details>

<details><summary><code>virtual bool WaitCompute(ComputeToken, std::uint32_t)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `ComputeToken` | - |
| `-` | `std::uint32_t` | - |

```cpp
auto result = device.WaitCompute(computeToken, value);
```

</details>

<details><summary><code>virtual void SetComputeWait(ComputeToken)</code></summary>

Make the next graphics submission wait for compute completion on the GPU.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `ComputeToken` | - |

```cpp
device.SetComputeWait(computeToken);
```

</details>

<details><summary><code>virtual bool ReadBuffer(Handle, void*, std::size_t)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |
| `-` | `void*` | - |
| `-` | `std::size_t` | - |

```cpp
auto result = device.ReadBuffer(handle, data, value);
```

</details>

<details><summary><code>virtual DeviceStatus Status() const</code></summary>

```cpp
auto result = device.Status();
```

</details>

<details><summary><code>virtual ResourceLifecycleCapabilities ResourceLifecycleFeatures() const</code></summary>

```cpp
auto result = device.ResourceLifecycleFeatures();
```

</details>

<details><summary><code>virtual HistoryCapabilities HistoryFeatures() const</code></summary>

Unsupported by default. Capabilities describe implemented operations, never an API's hypothetical ability or the presence of MSAA alone.

```cpp
auto result = device.HistoryFeatures();
```

</details>

<details><summary><code>virtual HistoryResult CaptureHistory(const HistoryDesc&, HistoryData& output)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const HistoryDesc&` | - |
| `output` | `HistoryData&` | - |

```cpp
auto result = device.CaptureHistory(historyDesc, output);
```

</details>

<details><summary><code>virtual HistoryResult RestoreHistory(const HistoryDesc&, const HistoryData&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const HistoryDesc&` | - |
| `-` | `const HistoryData&` | - |

```cpp
auto result = device.RestoreHistory(historyDesc, historyData);
```

</details>

<details><summary><code>virtual Handle CreateBuffer(BufferDesc description, const void* initialData = nullptr) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `BufferDesc` | - |
| `initialData` | `const void*` | `nullptr` |

```cpp
auto result = device.CreateBuffer(description, initialData);
```

</details>

<details><summary><code>virtual Handle CreateTexture(TextureDesc description) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `TextureDesc` | - |

```cpp
auto result = device.CreateTexture(description);
```

</details>

<details><summary><code>virtual bool UploadTexture(Handle texture, TexturePixels pixels) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `Handle` | - |
| `pixels` | `TexturePixels` | - |

```cpp
auto result = device.UploadTexture(texture, pixels);
```

</details>

<details><summary><code>virtual bool CopyTexture(Handle source, Handle destination)</code></summary>

Exact RGBA8 level-zero copy from an immutable sampled texture to a single-sample RGBA8 render target. Unsupported by default.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `Handle` | - |
| `destination` | `Handle` | - |

```cpp
auto result = device.CopyTexture(source, destination);
```

</details>

<details><summary><code>virtual std::optional<std::array<std::uint8_t, 16>> SharedRgbaDeviceId() const</code></summary>

Physical adapter identifier for compatible shared RGBA producers and consumers. An empty result requires the portable upload path.

```cpp
auto result = device.SharedRgbaDeviceId();
```

</details>

<details><summary><code>virtual std::shared_ptr<const SharedRgbaBuffer> ShareRgba(Handle, unsigned, unsigned, bool defer = false)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |
| `-` | `unsigned` | - |
| `-` | `unsigned` | - |
| `defer` | `bool` | `false` |

```cpp
auto result = device.ShareRgba(handle, value, value2, defer);
```

</details>

<details><summary><code>virtual bool CopySharedRgba(const SharedRgbaBuffer&, Handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SharedRgbaBuffer&` | - |
| `-` | `Handle` | - |

```cpp
auto result = device.CopySharedRgba(sharedRgbaBuffer, handle);
```

</details>

<details><summary><code>virtual bool BindTexture(std::uint32_t slot, Handle texture) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `slot` | `std::uint32_t` | - |
| `texture` | `Handle` | - |

```cpp
auto result = device.BindTexture(slot, texture);
```

</details>

<details><summary><code>virtual bool Upload(Handle buffer, std::size_t offset, const void* data, std::size_t size) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `buffer` | `Handle` | - |
| `offset` | `std::size_t` | - |
| `data` | `const void*` | - |
| `size` | `std::size_t` | - |

```cpp
auto result = device.Upload(buffer, offset, data, size);
```

</details>

<details><summary><code>virtual bool Destroy(Handle resource) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `resource` | `Handle` | - |

```cpp
auto result = device.Destroy(resource);
```

</details>

<details><summary><code>virtual bool BeginFrame(ClearColor clear) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `clear` | `ClearColor` | - |

```cpp
auto result = device.BeginFrame(clear);
```

</details>

<details><summary><code>virtual bool SetFixedPipeline(FixedPipelineState pipeline) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `pipeline` | `FixedPipelineState` | - |

```cpp
auto result = device.SetFixedPipeline(pipeline);
```

</details>

<details><summary><code>NonIndexedDraw Record(NonIndexedDraw draw) const</code></summary>

Stamp when recording, never when executing an already recorded command.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `draw` | `NonIndexedDraw` | - |

```cpp
auto result = device.Record(draw);
```

</details>

<details><summary><code>IndexedDraw Record(IndexedDraw draw) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `draw` | `IndexedDraw` | - |

```cpp
auto result = device.Record(draw);
```

</details>

<details><summary><code>virtual bool Draw(NonIndexedDraw draw) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `draw` | `NonIndexedDraw` | - |

```cpp
auto result = device.Draw(draw);
```

</details>

<details><summary><code>virtual bool DrawIndexed(IndexedDraw draw) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `draw` | `IndexedDraw` | - |

```cpp
auto result = device.DrawIndexed(draw);
```

</details>

<details><summary><code>virtual bool SetModelPipeline(const ModelPipeline&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ModelPipeline&` | - |

```cpp
auto result = device.SetModelPipeline(modelPipeline);
```

</details>

<details><summary><code>virtual ModelCapabilities ModelFeatures() const</code></summary>

```cpp
auto result = device.ModelFeatures();
```

</details>

<details><summary><code>virtual bool ReserveFrameResources(std::uint32_t draws, std::uint64_t constantBytes)</code></summary>

Reserve the validated frame's draw count and constant bytes before submission. Backends grow each frame slot only after its previous GPU work completes; a later smaller preparation must not invalidate an already prepared larger frame.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `draws` | `std::uint32_t` | - |
| `constantBytes` | `std::uint64_t` | - |

```cpp
auto result = device.ReserveFrameResources(draws, constantBytes);
```

</details>

<details><summary><code>virtual Handle CreateModelTexture(const ModelTextureData&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ModelTextureData&` | - |

```cpp
auto result = device.CreateModelTexture(modelTextureData);
```

</details>

<details><summary><code>virtual bool EnsureModelTarget(const HistoryDesc&)</code></summary>

Idempotent for an unchanged target. Return failure before accepting submissions for an unsupported attachment description.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const HistoryDesc&` | - |

```cpp
auto result = device.EnsureModelTarget(historyDesc);
```

</details>

<details><summary><code>virtual bool EnsurePresentationTarget(const HistoryDesc&)</code></summary>

The swapchain controller owns resizing. This selects its current attachments only if their dimensions/formats match the scene contract.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const HistoryDesc&` | - |

```cpp
auto result = device.EnsurePresentationTarget(historyDesc);
```

</details>

<details><summary><code>virtual bool ReadModelTarget(RgbaImage&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `RgbaImage&` | - |

```cpp
auto result = device.ReadModelTarget(rgbaImage);
```

</details>

<details><summary><code>virtual bool CopyToFrameOutput(Handle)</code></summary>

GPU copy after explicit passes, before EndFrame. Exact RGBA8 extent; source must be initialized, stored, and declared CopySource.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = device.CopyToFrameOutput(handle);
```

</details>

<details><summary><code>virtual Handle CreateRenderTexture(const RenderTextureDesc&)</code></summary>

Explicit single-queue passes. Unsupported backends fail before recording. Begin/EndRenderPass are nested inside Begin/EndFrame, never each other.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderTextureDesc&` | - |

```cpp
auto result = device.CreateRenderTexture(renderTextureDesc);
```

</details>

<details><summary><code>virtual bool MarkTargetInitialized(Handle)</code></summary>

Mark an existing render target as containing valid contents before a frame begins. Used for imported/persistent targets shared between graphs.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = device.MarkTargetInitialized(handle);
```

</details>

<details><summary><code>virtual bool BeginRenderPass(const RenderPassDesc&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderPassDesc&` | - |

```cpp
auto result = device.BeginRenderPass(renderPassDesc);
```

</details>

<details><summary><code>virtual bool EndRenderPass()</code></summary>

```cpp
auto result = device.EndRenderPass();
```

</details>

<details><summary><code>virtual bool GenerateRenderMips(Handle)</code></summary>

Explicit operation between passes. Writing level zero invalidates lower levels until this operation completes in submission order.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = device.GenerateRenderMips(handle);
```

</details>

<details><summary><code>virtual bool ReadRenderTexture(Handle, AttachmentReadback&)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |
| `-` | `AttachmentReadback&` | - |

```cpp
auto result = device.ReadRenderTexture(handle, attachmentReadback);
```

</details>

<details><summary><code>virtual bool BindShadowTexture(Handle)</code></summary>

Built-in shadow input occupies a separate binding from material stages.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Handle` | - |

```cpp
auto result = device.BindShadowTexture(handle);
```

</details>

<details><summary><code>virtual CompletionToken SignalCompletion()</code></summary>

```cpp
auto result = device.SignalCompletion();
```

</details>

<details><summary><code>virtual CompletionState PollCompletion(CompletionToken)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `CompletionToken` | - |

```cpp
auto result = device.PollCompletion(completionToken);
```

</details>

<details><summary><code>virtual bool WaitCompletion(CompletionToken, std::uint32_t)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `CompletionToken` | - |
| `-` | `std::uint32_t` | - |

```cpp
auto result = device.WaitCompletion(completionToken, value);
```

</details>

<details><summary><code>virtual bool EndFrame() = 0</code></summary>

```cpp
auto result = device.EndFrame();
```

</details>

<details><summary><code>virtual bool Present() = 0</code></summary>

```cpp
auto result = device.Present();
```

</details>

<details><summary><code>virtual bool PrepareForReset() = 0</code></summary>

```cpp
auto result = device.PrepareForReset();
```

</details>

<details><summary><code>virtual bool RestoreAfterReset() = 0</code></summary>

```cpp
auto result = device.RestoreAfterReset();
```

</details>

---

<a id="type-rhi-devicestate"></a>

### DeviceState <sub>枚举</sub>

设备适配器状态：`Unknown`、`Ready`、`ResetPending` 或 `Removed`。`Ready` 描述适配器 reset 协议，不是原生 GPU 健康检查。

> Reports implemented adapter behavior, not all capabilities of its native API. Ready describes the adapter reset protocol; it is not a native GPU health probe.

```cpp
enum class DeviceState
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:345`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L345)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Unknown` | `0` | - |
| `Ready` | `1` | - |
| `ResetPending` | `2` | - |
| `Removed` | `3` | - |

---

<a id="type-rhi-devicestatus"></a>

### DeviceStatus <sub>结构体</sub>

设备身份与 epoch 快照，用于判断句柄、纹理和提交是否仍属于当前设备。

```cpp
struct DeviceStatus
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:351`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L351)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `identity` | `std::uint64_t` | `0` | - |
| `epoch` | `std::uint64_t` | `0` | - |
| `state` | `DeviceState` | `DeviceState::Unknown` | - |

---

<a id="type-rhi-offscreenbackenddevice"></a>

### OffscreenBackendDevice <sub>结构体</sub>

离屏后端创建产物：只有 `device`，没有 `swapchain`；失败时用 `reason`、`adapter`、`nativeError` 诊断。

```cpp
struct OffscreenBackendDevice
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp:39`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp#L39)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `device` | `std::unique_ptr<Device>` | - | - |
| `reason` | `std::string` | - | - |
| `adapter` | `std::string` | - | - |
| `nativeError` | `std::int64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-rhi-rastercapabilities"></a>

### RasterCapabilities <sub>结构体</sub>

光栅能力，目前只有 `wireframe`。后端只有在真正实现线框光栅时才报告 `true`。

```cpp
struct RasterCapabilities
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:106`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L106)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `wireframe` | `bool` | `false` | - |

---

<a id="type-rhi-rendertargetlimits"></a>

### RenderTargetLimits <sub>结构体</sub>

渲染目标宽高上限；`0` 表示未知或不支持，不代表可用显存。

```cpp
struct RenderTargetLimits
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:326`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L326)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `width` | `unsigned` | `0` | Zero means unknown/unsupported. Limits do not promise available memory. |
| `height` | `unsigned` | `0` | - |

---

<a id="type-rhi-resourcelifecyclecapabilities"></a>

### ResourceLifecycleCapabilities <sub>结构体</sub>

设备 reset/replacement 后的资源保留策略：静态 buffer、Rgba8 纹理、动态 buffer 以及原生 reset 的所有权。

```cpp
struct ResourceLifecycleCapabilities
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:355`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L355)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `resetProtocol` | `bool` | `false` | - |
| `retainsStaticBuffers` | `bool` | `false` | - |
| `retainsTextures` | `bool` | `false` | Existing Rgba8 textures only; this does not promise render-target retention. |
| `invalidatesDynamicBuffers` | `bool` | `false` | - |
| `ownsNativeReset` | `bool` | `false` | DX9 wrapper borrows the native device; the application performs Reset. |

---

<a id="type-rhi-shadercapabilities"></a>

### ShaderCapabilities <sub>结构体</sub>

通用着色器能力：HLSL/SPIR-V、常量/纹理/采样器槽位、常量对齐、每帧常量上限和颜色附件数。

```cpp
struct ShaderCapabilities
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:331`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L331)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `programs` | `bool` | `false` | - |
| `hlsl` | `bool` | `false` | - |
| `spirv` | `bool` | `false` | - |
| `constantSlots` | `unsigned` | `0` | First graphics profile: one color attachment, four shared register slots of each kind, VS/PS constants and PS-only Texture2D sampling. |
| `textureSlots` | `unsigned` | `0` | - |
| `samplerSlots` | `unsigned` | `0` | - |
| `maxConstantBytes` | `unsigned` | `0` | - |
| `constantAlignment` | `unsigned` | `16` | - |
| `legacyDrawConstantBytes` | `unsigned` | `0` | - |
| `maxFrameConstantBytes` | `std::uint64_t` | `0` | Zero means no fixed per-frame upload arena. Includes legacy and generic draws; frame preparation must reject overflow before GPU submission. |
| `maxColorAttachments` | `unsigned` | `1` | - |

---

## 自由函数

#### `BackendAvailable`

查询当前进程能否创建某后端，不实际创建设备。

```cpp
bool BackendAvailable(Backend)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Backend` | - |

返回：`bool`

```cpp
auto result = BackendAvailable(backend);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp:36`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp#L36)

---

#### `CreateBackendDevice`

按 `SwapchainDesc` + `BackendOptions` 创建窗口后端的 device+swapchain 组合。

```cpp
BackendDevice CreateBackendDevice(const SwapchainDesc&, const BackendOptions&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const SwapchainDesc&` | - |
| `-` | `const BackendOptions&` | - |

返回：`BackendDevice`

```cpp
auto result = CreateBackendDevice(swapchainDesc, backendOptions);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp:38`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp#L38)

---

#### `CreateNullDevice`

创建 Null 后端设备，用于帧校验、契约测试和不需要 GPU 的工具。

```cpp
std::unique_ptr<Device> CreateNullDevice()
```

返回：`std::unique_ptr<Device>`

```cpp
auto result = CreateNullDevice();
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:701`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L701)

---

#### `CreateNullDevice`

创建 Null 后端设备，用于帧校验、契约测试和不需要 GPU 的工具。

```cpp
std::unique_ptr<Device> CreateNullDevice()
```

返回：`std::unique_ptr<Device>`

```cpp
auto result = CreateNullDevice();
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp:35`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp#L35)

---

#### `CreateOffscreenBackendDevice`

创建无窗口、无交换链的离屏设备。

```cpp
OffscreenBackendDevice CreateOffscreenBackendDevice(std::uint32_t width, std::uint32_t height, const BackendOptions&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `-` | `const BackendOptions&` | - |

返回：`OffscreenBackendDevice`

```cpp
auto result = CreateOffscreenBackendDevice(width, height, backendOptions);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp:45`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp#L45)

---

#### `DefaultBackend`

返回当前平台的默认后端。

```cpp
Backend DefaultBackend()
```

返回：`Backend`

```cpp
auto result = DefaultBackend();
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp:37`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp#L37)

---

#### `IsCurrentSubmission`

判断提交身份是否属于当前 Ready 设备（identity 与 epoch 都匹配）。

```cpp
inline bool IsCurrentSubmission(DeviceStatus status, SubmissionIdentity submission)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `status` | `DeviceStatus` | - |
| `submission` | `SubmissionIdentity` | - |

返回：`bool`

```cpp
auto result = IsCurrentSubmission(status, submission);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi.hpp:367`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi.hpp#L367)

---

#### `ReadBackendPresentation`

显式验收工具：从指定后端的当前呈现读取 RGBA 图像；普通绘制路径不使用。

```cpp
bool ReadBackendPresentation(Backend, Device&, RgbaImage&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `Backend` | - |
| `-` | `Device&` | - |
| `-` | `RgbaImage&` | - |

返回：`bool`

```cpp
auto result = ReadBackendPresentation(backend, device, rgbaImage);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp:48`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp#L48)

---

## 常量

### `GraphicsTextureSlots`

```cpp
inline constexpr unsigned GraphicsTextureSlots = 16
```

第一代图形管线的纹理槽位上限（16）。
