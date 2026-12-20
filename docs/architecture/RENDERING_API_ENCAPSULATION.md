# 渲染封装层设计：CommandBuffer / Graphics / SystemInfo / CommandBufferPool

> 状态：**设计冻结稿（M0）**。本文只定义公共语义、内部边界与迁移路线；具体实现从 M1 开始。
> 参考基线：[Unity 2021.3 URP/Core RP 渲染上层 API 参考](UNITY_RENDERING_API_REFERENCE.md)。
> 只对齐 URP/SRP；Built-in Render Pipeline 的 `CameraEvent`/`LightEvent` 明确废弃。
> 现有 RHI：[RHI 设计总览](RHI_DESIGN_OVERVIEW.md)、[RHI 接口契约](../rhi/RHI_INTERFACE_CONTRACT.md)。

## 0. 结论

新增一层**唯一的应用层渲染 API**：

```text
CommandBuffer      录制“要画什么、读写谁、什么顺序”
Graphics           调度 + Submit（URP 式）/ 创建资源 / 立即版给工具
SystemInfo         查询当前设备快照的能力与上限
CommandBufferPool  复用命令缓冲区
        │
        ▼
FrameCompiler / RenderGraph     把本帧命令快照编译成 Pass 图，未来做合并/别名/屏障
        │
        ▼
内部 RHI（SceneRenderer / Device / Swapchain / 后端）  应用层不可见
```

目标不是“再包一层薄壳”，而是**把应用层与 RHI 的接触面收窄成四个对象**：

- 应用代码只看见命令、资源句柄、能力快照，看不见 `Device`、`Swapchain`、`Handle`、`CompletionToken`。
- 所有渲染必须经过 `CommandBuffer` 录制、`Graphics` 调度/提交；不再允许生产者直接构造 `RenderFrame` 或调用 `SceneRenderer`。
- `SystemInfo` 只报告 RHI **已实现**的能力，不用 API 理论能力填充。
- 编译器保留完整读写依赖，才有资格在未来做 pass 合并、临时资源别名、load/store 消除与自动屏障。

---

## 1. 现状与问题

当前调用链（简化）：

```text
Win32/Qt 宿主
  └─ SceneFrameProducer / EditorSceneProducer / RuntimeCpuSceneProducer / MME 前端
      └─ RenderFrame（targets / passes / draws）
          └─ ScenePreviewController（设备/交换链/呈现）
              └─ SceneRenderer（版本缓存、Prepare/Submit/Collect）
                  └─ Device（DX11/DX12/Vulkan/Metal/Null）
```

它已经能做到“换后端、失败回退、像素对照”，但应用层的接触面仍然太宽：

1. **RHI 类型泄漏**：生产者直接构造 `RenderFrame`、`ModelReplayDraw`、`ModelPipeline`；导出/CLI/测试可以直接拿 `Device`。
2. **没有统一命令语言**：每个生产者各自决定 pass 划分、目标、draw 顺序；新增一个效果往往要改 producer，而不是只录一条命令。
3. **优化空间被锁死**：应用层直接指定目标和 draw，编译器无法安全地重排、合并、别名；一旦有人依赖“当前绑定”，自动优化就不可能。
4. **能力查询分散**：`Features()`、`FormatFeatures()`、`ModelFeatures()`、`ShaderFeatures()` 散落在各层，没有稳定的 `SystemInfo` 快照。
5. **命令缓冲区没有池化**：每帧构造/销毁 CPU 命令对象，缺少“调度快照 + 复用”策略。
6. **权限没有编译期约束**：应用目标仍然可以 include `rhi.hpp`，靠代码审查而不是构建系统保证边界。

这不是“抽象不够优雅”，而是**未来 render graph 的前置条件不成立**：图编译器需要知道每条命令读写什么，而当前应用层可以绕过这个信息直接碰资源。

---

## 2. 目标与非目标

### 2.1 目标

1. **单一入口**：应用层渲染代码只通过 `Graphics` / `CommandBuffer` / `SystemInfo` / `CommandBufferPool` 表达。
2. **RHI 不可见**：公共头文件不出现 `Device`、`Swapchain`、`rhi::Handle`、`CompletionToken` 或后端枚举。
3. **可编译成图**：命令携带资源读写与目标 load/store，编译器能构建依赖图并验证。
4. **失败原子化**：`Submit` 先对整帧全流校验，再提交；失败不产生半帧。
5. **可回归迁移**：旧 `RenderFrame`/`SceneRenderer` 路径保留为内部实现，逐绘制族 A/B，默认行为不变。
6. **为自动优化留口**：pass 合并、临时资源别名、load/store 消除、自动屏障由编译器做，应用层不感知。

### 2.2 非目标（本里程碑不做）

- 不复刻 Unity 的全部 API（RayTracing、Plugin、Shader keyword 体系）。
- **不实现 Built-in Render Pipeline 的 `CameraEvent` / `LightEvent` 调度**；只对齐 URP/SRP 的"帧内调度 + Submit"模型。
- 不实现 compute/异步计算的完整路径；只保留接口位与白名单。
- 不替换 MME 的 DX9 执行；可移植 MME 继续走现有 lowering。
- 不做多渲染线程；`GraphicsContext` 仍是单所有者/渲染线程。
- 不承诺与 Unity 源码/行为逐项兼容；只对齐核心语义。
- 不删除旧路径；M7 之前两者共存，由开关选择。

### 2.3 明确废弃（不迁移）

| 废弃项 | 原因 | 本项目替代 |
| --- | --- | --- |
| `CameraEvent` / `LightEvent` | Built-in Render Pipeline 专用，URP 不用 | 宿主帧作用域 + `FramePass` 列表 |
| `Camera.AddCommandBuffer` / `Light.AddCommandBuffer` | 同上；事件顺序不是稳定契约 | `Graphics.ExecuteCommandBuffer` 调度 + `Submit` |
| 隐式 `RenderTexture.active` | 全局状态阻碍整帧建图 | 显式 `RenderTargetBinding` / 帧默认目标 |
| 全局 shader keyword（M1） | 状态与 Pass 耦合，难做图优化 | 材质/管线常量；M3 再评估 |
| Built-in 的 Pass 顺序表 | 与 URP 的 Renderer/Pass 模型不同 | 由 `FrameCompiler` 推断/验证 |

URP 的 `ScriptableRenderer` / `ScriptableRenderPass` / `ScriptableRenderContext` 是唯一参考；Built-in 的事件调度只作为历史背景，不进入实现计划。


---

## 3. 目标分层与权限边界

![图 1 · 渲染封装层与权限边界](../images/rendering-api-layers.png)

### 3.1 公共层（应用可见）

```text
code/include/mikudancestudio/graphics.hpp
code/include/mikudancestudio/graphics/
  types.hpp              // 枚举、描述、视口、颜色、格式
  resources.hpp          // Mesh/Texture/RenderTexture/Material/GraphicsBuffer 句柄
  command_buffer.hpp     // CommandBuffer
  graphics.hpp           // Graphics
  system_info.hpp        // SystemInfo / SystemInfoSnapshot
  command_buffer_pool.hpp// CommandBufferPool
```

公共层**只包含标准库**，不包含任何 `rhi*.hpp` 或原生 API 头。所有资源都是不透明句柄：

```cpp
namespace mikudancestudio::graphics {
// 不透明句柄：只暴露 value，不带 device/native 指针。
struct MeshHandle          { std::uint64_t value = 0; };
struct TextureHandle       { std::uint64_t value = 0; };
struct RenderTextureHandle { std::uint64_t value = 0; };
struct MaterialHandle      { std::uint64_t value = 0; };
struct GraphicsBufferHandle{ std::uint64_t value = 0; };
}
```

有效性统一用 `handle.value != 0`；句柄的 owner/generation 由内部资源表校验。

句柄不携带 `device`/`epoch`/`generation`；这些由 `GraphicsContext` 内部的资源表校验。应用层无法从值的位模式推断或伪造有效资源。

### 3.2 编译层（应用不可见）

```text
code/src/render/graphics/
  graphics_context.cpp        // 设备/交换链/SceneRenderer 的所有权
  frame_compiler.cpp          // CommandBuffer -> RenderFrame / 图
  frame_executor.cpp          // SceneRenderer::Prepare/Submit/Collect
  resource_registry.cpp       // 公共句柄 <-> 内部资源版本
  capability_snapshot.cpp     // SystemInfo 快照
  command_buffer_pool.cpp     // 命令快照池（调度后即可复用）
```

### 3.3 内部 RHI 层（应用不可见）

- `SceneRenderer`、`Device`、`Swapchain`、`RenderFrame`、`ModelReplayStream` 全部保留，但只在 `code/src/render` 内部可见。
- 后端（DX11/DX12/Vulkan/Metal/Null）不感知 Graphics 层；它们只实现 `Device` 契约。
- 现有 `ScenePreviewController` 最终退化为宿主内部的 `GraphicsHost`，或者被 `GraphicsContext` 吸收。

### 3.4 宿主层（仅宿主可见）

宿主要创建窗口/交换链、处理 resize、Present、设备替换。这部分不能完全隐藏给普通应用代码，但可以用单独的**宿主头文件**限制：

```text
code/include/mikudancestudio/graphics_host.hpp   // 只给 Win32/Qt/独立宿主/测试
```

宿主 API（M3 已落地的离屏子集）：

```cpp
class GraphicsHost {
public:
    static std::unique_ptr<GraphicsHost> CreateOffscreen(
        std::uint32_t width, std::uint32_t height,
        GraphicsDeviceType deviceType, std::string& reason);
    bool BeginFrame(std::string& reason);
    bool EndFrame(std::string& reason);   // 有未提交命令时调用 Graphics.Submit
    bool ReadTarget(RenderTextureHandle, RenderTargetReadback&, std::string& reason);
    GraphicsDeviceType DeviceType() const;
    SystemInfoSnapshot Info() const;
};
```

M3 只提供离屏宿主；窗口/交换链、resize、Present 仍在宿主层实现，M4 再补。普通应用/编辑器绘制代码不 include 这个头。

`EndFrame` 会提交尚未 Submit 的命令；如果应用已经显式 `Graphics.Submit`，`EndFrame` 只是关闭帧，不重复提交。`Present` 保持独立，避免“提交即呈现”的隐式耦合。

### 3.5 与 URP 的对应关系

本项目只对齐 URP/SRP，不实现 Built-in 管线的 `CameraEvent`/`LightEvent`。

| URP 概念 | 本项目对应 | 说明 |
| --- | --- | --- |
| `ScriptableRenderer` | `FrameCompiler` + 帧作用域 | 一帧的策略、Pass 列表、优化 |
| `ScriptableRenderPass` | `CommandBuffer` 的一段 + 编译后的 `FramePass` | 目标配置用 `RenderTargetBinding`，绘制用命令 |
| `ScriptableRenderContext` | `Graphics` 的帧作用域 + `Submit` | 先调度、后统一提交 |
| `CommandBufferPool` | `CommandBufferPool` | 每个 Pass 取/还命令缓冲区 |
| `ScriptableRendererFeature` | 后续的 FrameFeature 注册表 | M1 不实现 |

URP 文档建议 Pass 通过 `ConfigureTarget`/`ConfigureClear` 配置目标，而不是直接 `CommandBuffer.SetRenderTarget`。本项目的 `CommandBuffer` 是更底层的录制接口，保留 `SetRenderTarget`/`RenderTargetBinding`；未来在 `RenderPassBuilder` 或 FrameFeature 层提供 URP 风格的 `ConfigureTarget` 包装，不把这条约束强加给所有调用者。

普通应用/编辑器绘制代码不 include 这个头。`EndFrame` 只负责 Submit，`Present` 单独调用，避免"提交即呈现"的隐式耦合。



---

## 4. 权限模型

权限不是靠注释，而是靠**构建系统 + 类型系统 + 测试**三层保证。

| 层 | 手段 | 结果 |
| --- | --- | --- |
| CMake | `mikudancestudio_graphics` 只把 `code/include/mikudancestudio/graphics*` 暴露为 PUBLIC；`mikudancestudio_rhi` 作为 PRIVATE 依赖 | 应用目标拿不到 RHI 头路径 |
| 头文件 | 公共头不 include `rhi*.hpp`；只使用自有枚举/描述/句柄 | 应用代码无法命名 `Device` |
| 类型 | 句柄是不透明 `uint64_t`；没有 `nativeHandle()`/`device()` | 应用代码无法拿到原生指针 |
| 链接 | 应用只链接 `mikudancestudio_graphics`，不链接后端库 | 即使强行声明符号也链接不到 |
| 测试 | `graphics_api_permission`：公共目标编译一个 include `rhi.hpp` 的源文件，必须失败；另扫描 app 源文件 | CI 阻断回退 |
| 运行时 | 资源表校验句柄 owner/context；跨 context/设备句柄拒绝 | 误用在提交前失败 |
| 诊断 | `GraphicsStats`/`GraphicsCapture` 只读回 RGBA/统计，不返回设备 | 测试可观测，不破边界 |

**唯一逃生舱**：`mikudancestudio_graphics_diagnostics` 内部目标，仅供本仓库的测试/诊断工具；产品应用不链接。它允许读回、统计、故障注入，但**不允许**应用业务代码使用。

> 过渡期说明：M1–M6 期间 RHI 头仍在 `code/include/mikudancestudio/`，CMake 的 include 路径无法物理隔离；此阶段用 `PERM-002/004`（负向编译 + 源码扫描）兜底。M7 把 `rhi*.hpp` 移到 `code/src/render/rhi/include/` 后，才由构建系统强制。

---

## 5. 公共 API 规格

### 5.0 公共类型（示意）

项目是 C++17，公共头不依赖 C++20；下面的 `ByteView`、`Matrix4x4` 都是自有类型，不是 `std::span`。

```cpp
enum class GraphicsDeviceType { Unknown, Null, Direct3D9, Direct3D11, Direct3D12, Vulkan, Metal };
enum class GraphicsFormat { Rgba8Unorm, Rgba8Srgb, R8Unorm, R32Float, Rgba16Float,
                            Depth24Stencil8, Depth32FloatStencil8 };
enum class FormatUsage { Render, Sample, Blend, Readback };
enum class LoadOp { Load, Clear, Discard };
enum class StoreOp { Store, Discard };
enum class ComputeQueueType { Default, Background, Urgent };
enum class GraphicsFenceType { GraphicsQueueSynchronisation, AsyncQueueSynchronisation };
enum class SynchronisationStage { VertexProcessing, PixelProcessing };
using TemporaryTextureId = std::uint32_t;

struct RenderTargetBinding {
    RenderTextureHandle texture;
    LoadOp load = LoadOp::Clear;
    StoreOp store = StoreOp::Store;
    Color clear{0, 0, 0, 1};
    float clearDepth = 1;
    std::uint8_t clearStencil = 0;
};
struct GraphicsResult {
    bool success = false;
    std::string reason;
    explicit operator bool() const { return success; }
};

struct ByteView { const void* data = nullptr; std::size_t size = 0; };
struct Color { float r = 0, g = 0, b = 0, a = 1; };
struct Viewport { std::uint32_t x = 0, y = 0, width = 0, height = 0;
                  float minDepth = 0, maxDepth = 1; };
struct Matrix4x4 { float m[16]{}; };   // 行主序、行向量

struct FormatSupport {
    bool known = false;
    bool render = false, sample = false, blend = false, readback = false;
    std::uint32_t sampleCounts = 1;    // 1|2|4|8 位掩码
};
struct DeviceLimits {
    std::uint32_t maxTextureSize = 0, maxRenderTargetSize = 0, maxColorAttachments = 0;
    std::uint32_t constantBufferAlignment = 16;
    std::uint64_t maxConstantBufferBytes = 0, maxFrameConstantBytes = 0;
};
struct GraphicsFeatures {
    bool compute = false, instancing = false, asyncCompute = false;
    bool multisampledTextures = false, wireframe = false;
    bool offscreen = false, presentation = false, history = false;
    bool copyTexture = false, graphicsFence = false;
};
struct GraphicsStats {
    std::uint64_t executions = 0, compiledFrames = 0, validationFailures = 0;
    std::uint64_t commandsRecorded = 0, compiledPasses = 0;
    std::size_t poolBytes = 0;
};
struct PoolStats {
    std::uint64_t gets = 0, releases = 0, reuses = 0, allocations = 0;
    std::size_t bytes = 0;
};
```

`MeshDesc`/`TextureDesc`/`RenderTextureDesc`/`MaterialDesc`/`BufferDesc` 是 RHI 对应描述的**公共镜像**（宽高、格式、访问位、mip、采样数、顶点布局、混合/深度状态），只保留应用层需要的字段，不引用 RHI 类型。字段在 M1 头文件中冻结。

### 5.1 资源

M1/M2 只需要五类资源：

| 资源 | 创建 | 描述 | 内部映射 |
| --- | --- | --- | --- |
| `Mesh` | `Graphics.CreateMesh(MeshDesc)` | 顶点/索引字节、顶点布局、索引格式 | `ModelReplayResource`（Vertices/Indices） |
| `Texture` | `Graphics.CreateTexture(TextureDesc, bytes)` | RGBA8、mip 策略、sRGB | `ModelReplayResource`（Texture） |
| `RenderTexture` | `Graphics.CreateRenderTexture(RenderTextureDesc)` | 尺寸、格式、访问位、mip、采样数、history | `FrameTarget` |
| `Material` | `Graphics.CreateMaterial(MaterialDesc)` | `ModelPipeline` 或 `ShaderProgram` + 绑定 | `ModelReplayDraw.pipeline/shader` |
| `GraphicsBuffer` | `Graphics.CreateBuffer(BufferDesc, bytes)` | 常量/结构化缓冲（M4 起） | `rhi::BufferDesc` |

句柄生命周期：

- `Create*` 成功返回句柄；失败返回空 + `reason`。
- `Destroy(handle)` 立即使句柄失效；GPU 资源按 `CompletionToken` 延迟回收。
- 设备替换后，旧句柄全部失效；CPU 描述保留在注册表中，可重建。
- 句柄不能跨 `GraphicsContext` 使用。

### 5.2 CommandBuffer

#### 语义

- **有序**：命令按记录顺序执行；编译器只能在证明等价时重排。
- **CPU 侧**：录制不触碰 GPU；可以在任意线程录制（但同一缓冲区同一时刻只能有一个写者）。
- **调度即快照**：`Graphics.ExecuteCommandBuffer(cmd)` 把当前命令复制进当前帧的命令流；调度后可以安全 `Clear()` 或回池（与 URP `ScriptableRenderContext.ExecuteCommandBuffer` 的行为一致）。
- **可调度多次**：同一缓冲区可以被调度多次；每次调度都是一份独立快照，执行多次就画多次。
- **执行前校验**：`Graphics.Submit()` 先校验整帧命令流，失败不提交。
- **`Clear()`**：清空命令；不影响已经调度的快照。
- **`name` / `sizeInBytes`**：诊断与预算。
- **资源生命周期不延长**：调度复制命令与常量字节，但不延长 `Mesh`/`Texture`/`RenderTarget` 句柄的生命周期；资源必须至少存活到 `Submit` 完成。

#### 首批命令（M2）

```cpp
class CommandBuffer {
public:
    // 目标与 Pass
    void SetRenderTarget(RenderTextureHandle color,
                         RenderTextureHandle depth = {},
                         LoadOp colorLoad = LoadOp::Clear,
                         StoreOp colorStore = StoreOp::Store,
                         LoadOp depthLoad = LoadOp::Clear,
                         StoreOp depthStore = StoreOp::Store,
                         Color clear = {0,0,0,1},
                         float clearDepth = 1,
                         std::uint8_t clearStencil = 0);
    void SetRenderTargets(const RenderTargetBinding* colors, std::size_t colorCount,
                          const RenderTargetBinding* depth = nullptr);
    void ClearRenderTarget(bool color, bool depth, bool stencil,
                           Color clear, float clearDepth, std::uint8_t clearStencil);

    // 视口/管线/绑定
    void SetViewport(Viewport);
    void SetPipeline(MaterialHandle, int pass = -1);
    void SetTexture(std::uint32_t slot, TextureHandle);
    void SetConstantBuffer(std::uint32_t slot, ByteView);

    // 绘制
    void DrawMesh(MeshHandle, const Matrix4x4& world,
                  MaterialHandle, std::uint32_t submesh = 0, int pass = -1);
    

    // 拷贝/后处理
    void Blit(TextureHandle source, RenderTextureHandle destination, MaterialHandle = {});
    void CopyTexture(TextureHandle source, RenderTextureHandle destination); // RGBA8 exact copy
    void GenerateMips(RenderTextureHandle);

    // 临时资源（Unity 风格）；返回的句柄在 Release 前有效
    RenderTextureHandle GetTemporaryRT(const RenderTextureDesc&);
    void ReleaseTemporaryRT(RenderTextureHandle);

    // 全局状态（M3+）
    void SetGlobalTexture(std::uint32_t name, TextureHandle);
    void SetGlobalFloat(std::uint32_t name, float);
    void SetGlobalVector(std::uint32_t name, float x, float y, float z, float w);

    // 诊断/同步
    void BeginSample(const char* name);
    void EndSample();
    GraphicsFence CreateGraphicsFence(GraphicsFenceType, SynchronisationStage);
    void WaitOnGraphicsFence(GraphicsFence);

    void Clear();
    std::size_t SizeInBytes() const;
    bool Validate(std::string& reason) const;
};
```

**M2 不支持的命令**必须在录制时明确失败（`unsupported_command`），不能静默 no-op。M3/M4 再逐族加入。

#### 资源引用

命令内部只存 `ResourceRef{kind, handle, generation}`；不存原生指针。编译器在 `Compile` 时把公共句柄解析成内部 `ReplayResourceKey`/`FrameTarget`，失败即整条命令流失败。

#### 与 Unity 的差异

| 点 | Unity | 本项目 |
| --- | --- | --- |
| 目标 | 隐式 `RenderTexture.active` + 命令内设置 | 必须显式；或由宿主帧作用域提供默认目标 |
| 错误 | 记录期/执行期混合，部分跳过 | 执行前全流校验，失败原子化 |
| 线程 | 文档未承诺 | 显式单写者；执行在渲染线程 |
| 可调度次数 | 可以多次 | 可以多次；调度即快照，之后 Clear/Release 安全 |
| Async | 白名单 + 回退图形队列 | M4 起对齐；M2 返回 `not_implemented` |

### 5.3 Graphics

```cpp
class Graphics {
public:
    // 执行（URP 式：调度到当前帧，Submit 时统一提交）
    static GraphicsResult ExecuteCommandBuffer(CommandBuffer&);          // schedule / snapshot
    static GraphicsResult Submit(GraphicsFence* = nullptr);               // compile + submit frame
    static GraphicsResult ExecuteCommandBufferImmediate(CommandBuffer&,
                                                        GraphicsFence* = nullptr); // tools
    static GraphicsResult ExecuteCommandBufferAsync(CommandBuffer&, ComputeQueueType); // M4+

    // 资源
    static MeshHandle CreateMesh(const MeshDesc&, std::string& reason);
    static TextureHandle CreateTexture(const TextureDesc&, ByteView, std::string&);
    static RenderTextureHandle CreateRenderTexture(const RenderTextureDesc&, std::string&);
    static MaterialHandle CreateMaterial(const MaterialDesc&, std::string&);
    static GraphicsBufferHandle CreateBuffer(const BufferDesc&, ByteView, std::string&);
    static void Destroy(MeshHandle);
    static void Destroy(TextureHandle);
    static void Destroy(RenderTextureHandle);
    static void Destroy(MaterialHandle);
    static void Destroy(GraphicsBufferHandle);

    // 查询
    static const SystemInfoSnapshot& Info();
    static GraphicsStats Stats();
};
```

`ExecuteCommandBuffer` / `Submit` 语义：

1. 宿主先用 `GraphicsHost::BeginFrame()` 打开帧；`ExecuteCommandBuffer` 只接受已打开的帧，否则 `frame_not_begun`。
2. `ExecuteCommandBuffer` **调度**当前缓冲区快照，不产生 GPU 提交；可以在一帧内调用多次。
3. `Graphics.Submit`（由 `GraphicsHost::EndFrame` 或应用显式调用）对**整帧命令流**做校验 → 编译 → `SceneRenderer::Prepare/Submit`；M3 内部等待完成，M4 再接真正的 `GraphicsFence`。
4. **不 Present**；Present 由宿主在 Submit 之后调用。
5. `Submit` 不阻塞 GPU；需要确定性时可 `GraphicsFence::Wait`（测试/导出）。
6. `ExecuteCommandBufferImmediate` 是工具/诊断路径：立即编译+提交单个缓冲区，不等同于主路径；它不参与整帧建图。
7. 帧已提交后再次 `ExecuteCommandBuffer`，必须重新 `BeginFrame`；否则 `frame_not_begun`。

> 命名差异：Unity 的 `Graphics.ExecuteCommandBuffer` 是**立即执行**；本项目采用 URP 的**调度 + Submit** 语义，同名 API 表示"调度"。立即版命名为 `ExecuteCommandBufferImmediate`，避免歧义。

`GraphicsFence` 是公共不透明值：

```cpp
struct GraphicsFence {
    std::uint64_t value = 0;
    bool IsValid() const;
    bool IsComplete() const;
    bool Wait(std::uint32_t timeoutMs);
};
```

### 5.4 SystemInfo

```cpp
struct SystemInfoSnapshot {
    std::uint64_t epoch = 0;
    GraphicsDeviceType deviceType = GraphicsDeviceType::Unknown;
    std::string deviceName, adapterName, apiVersion;
    DeviceLimits limits;
    GraphicsFeatures features;
    std::uint32_t maxDrawsPerFrame = 0;

    bool usesReversedZBuffer = false;
    bool usesLoadStoreActions = true;
    bool graphicsUvStartsAtTop = true;

    FormatSupport QueryFormat(GraphicsFormat, FormatUsage) const;
    std::uint32_t QueryMsaaSamples(GraphicsFormat) const;
    bool SupportsMsaa(GraphicsFormat, std::uint32_t samples) const;
};

class SystemInfo {
public:
    static const SystemInfoSnapshot& Current();
    static bool Refresh(std::string& reason);   // 设备替换/上下文重建后调用
};
```

映射原则：**只报告 RHI 已实现的行为**。

| SystemInfo 字段 | 来源 | 备注 |
| --- | --- | --- |
| `deviceType` | `Backend` | 自有枚举 |
| `deviceName` / `adapterName` | `BackendDevice.adapter` / 宿主 | 仅诊断 |
| `limits.maxRenderTargetSize` | `ValidRenderTextureDesc` 的 4096 上限 | 不是 GPU 上限 |
| `limits.maxTextureSize` | `TargetLimits` / 纹理校验 | 0 = 未知 |
| `limits.maxColorAttachments` | `ShaderFeatures.maxColorAttachments` | 当前 4 |
| `limits.constantBufferAlignment` | `ShaderFeatures.constantAlignment` | 当前 16 |
| `limits.maxConstantBufferBytes` | `ShaderFeatures.maxConstantBytes` | |
| `limits.maxFrameConstantBytes` | `ShaderFeatures.maxFrameConstantBytes` | 0 = 无帧竞技场 |
| `maxDrawsPerFrame` | `ModelFeatures.maxDraws` | |
| `features.compute` | `Capabilities.compute` | 多数后端 false |
| `features.instancing` | 未实现 | 固定 false |
| `features.asyncCompute` | 未实现（M4 起） | 固定 false |
| `features.multisampledTextures` | `FormatFeatures(Rgba8).sampleCounts > 1` | |
| `features.wireframe` | `RasterFeatures.wireframe` | |
| `features.presentation` / `offscreen` | `ModelFeatures` | |
| `features.history` | `HistoryFeatures` | 仅诊断 |
| `QueryFormat` | `FormatFeatures` | 按 render/sample/blend/readback 分别填 |
| `QueryMsaaSamples` | `FormatFeatures.sampleCounts` | 位掩码转数量 |
| `usesReversedZBuffer` | 当前约定 | false（D3D [0,1]） |
| `usesLoadStoreActions` | 显式 Pass | true |
| `graphicsUvStartsAtTop` | 当前约定 | true（D3D 顶部原点；M1 固化） |
| `features.copyTexture` | `Capabilities.copyTexture` | 支持精确 RGBA8 纹理→RenderTarget 拷贝的后端为 true |
| `features.graphicsFence` | `CompletionToken` 可用性 | M4 前 false |

**未知值约定**：

- 数值上限为 0 表示未知/未实现；
- 布尔能力为 false；
- 字符串为空；
- `FormatSupport` 带 `known` 标志，避免把"未知"当成"支持"。
- 快照带 `epoch`；设备替换后旧快照失效。

### 5.5 CommandBufferPool

```cpp
class CommandBufferPool {
public:
    static CommandBuffer* Get(const char* name = nullptr);
    static bool Release(CommandBuffer*);
    static PoolStats Stats();
};
```

规则：

- `Get` 返回的缓冲区一定是空闲且已 `Clear` 的。
- `Release` 后缓冲区不可再用；重复释放是错误。
- **调度即快照**：`ExecuteCommandBuffer` 之后即可 `Release`，不需要等 GPU fence；池复用的是 CPU 容器，不是 GPU 资源。
- 池按上下文/渲染线程隔离；跨 context 释放失败。
- 池有上限（默认按帧 draw 预算估算）；超过上限返回 `nullptr` + 计数，而不是无限增长。
- `PoolStats`：`gets`、`releases`、`reuses`、`allocations`、`bytes`。

### 5.6 错误模型

```cpp
struct GraphicsResult {
    bool success = false;
    std::string reason;
    explicit operator bool() const { return success; }
};
```

- 录制期错误：立即返回失败，命令不入流（或标记流为 invalid）。
- 提交期错误：`Submit` 返回失败，**不产生任何 GPU 提交**；编译/校验全部在提交前完成。
- 设备丢失/移除：返回 `device_lost`/`device_removed`；资源保留 CPU 描述，重建后重试。
- 帧状态错误：无活动帧 → `frame_not_begun`；没有待提交命令的 Submit → `empty_frame`。
- 不支持的能力：返回具体 `reason`（如 `unsupported_format`、`unsupported_command`、`draw_budget_exceeded`），不做静默降级。

---

## 6. 内部架构

![图 2 · CommandBuffer 生命周期](../images/rendering-api-commandbuffer.png)

### 6.1 录制 IR

```cpp
enum class CommandType { SetRenderTargets, Clear, SetViewport, SetPipeline,
                         SetTexture, SetConstants, DrawMesh, Blit, CopyTexture,
                         GenerateMips, GetTempRT, ReleaseTempRT, SetGlobal,
                         BeginSample, EndSample, Fence, WaitFence };

struct Command {
    CommandType type;
    std::uint32_t flags;
    std::array<ResourceRef, 4> resources;   // targets/bindings
    std::array<LoadOp, 4> colorLoad;
    std::array<StoreOp, 4> colorStore;
    LoadOp depthLoad; StoreOp depthStore;
    ClearValue clear;
    Viewport viewport;
    MaterialRef pipeline;
    DrawParams draw;
    BlitParams blit;
    CopyParams copy;
    TempRef temp;
    std::uint64_t fence;
};
```

- 录制只追加，不解析。
- `sizeInBytes` 按 `sizeof(Command)` + 字符串/常量块计算。
- 每个 `ResourceRef` 带 `generation`，执行/编译时校验。
- `Graphics.ExecuteCommandBuffer` 把命令**复制**成 `CommandBufferSnapshot`，按调度顺序追加到 `FrameCommandStream`；之后的 `Clear`/回池不影响快照。

### 6.2 FrameCompiler

```cpp
struct CompileOptions {
    bool optimize = false;          // M6 才打开
    bool allowPassMerge = false;
    bool allowTransientAliasing = false;
    bool debugDump = false;
};

struct CompiledFrame {
    rhi::RenderFrame frame;         // 先复用现有 IR
    std::map<ResourceRef, rhi::ReplayResourceKey> resources;
    std::map<TempRef, std::uint64_t> targets;
    CompileStats stats;
    std::uint64_t hash;
};

struct FrameCommandStream {
    std::vector<CommandBufferSnapshot> buffers;   // 按调度顺序
};

CompiledFrame Compile(const FrameCommandStream&, const CompileContext&, CompileOptions);
```

阶段：

1. **Validate**：句柄、类型、格式、尺寸、采样数、MRT 数量、draw/常量预算。
2. **Resolve**：公共句柄 → 内部资源 key/target id；临时 RT → target id。
3. **Timeline**：为每个命令标注读/写资源与版本。
4. **InferPasses**：按目标切换、Blit/Copy/Mips/Compute 边界切分。
5. **Graph**：构建 RAW/WAR/WAW 依赖；校验 feedback、未初始化读取、临时资源生命周期。
6. **Optimize**（M6）：死代码、pass 合并、load/store 消除、别名、屏障规划。
7. **Emit**：生成 `RenderFrame`（targets/resources/passes/finalColor）。
8. **ValidateRenderFrame**：复用现有共享校验器。
9. **Hash/Stats**：用于缓存与 A/B。

M2 的 `Compile` 是**恒等编译**：每条 `SetRenderTarget` 开一个 Pass，每条 `DrawMesh` 进一个 `ModelReplayDraw`，不做合并/别名；先保证语义一致。

### 6.3 Executor

```cpp
class FrameExecutor {
    rhi::SceneRenderer renderer;
public:
    GraphicsResult Execute(const CompiledFrame&, FrameOutput, GraphicsFence*);
};
```

- 复用 `SceneRenderer::Prepare/Submit/Collect`。
- `FrameOutput::Presentation` 只由宿主路径使用；`Submit` 的结果默认 `Offscreen` 或显式目标。
- `CompletionToken` 包装成公共 `GraphicsFence`。
- 失败时仍 `EndFrame` 收尾，但不推进 history，不 Present。

### 6.4 ResourceRegistry

- 公共句柄 → `ResourceRecord{kind, cpuDesc, revision, gpuKey, lastUse}`。
- `Mesh`/`Texture` 的 CPU 字节保留，用于设备替换后重传。
- `RenderTexture` 的 `FrameTarget` 由编译器按生命周期分配；公共句柄只是稳定标识。
- 资源销毁：立即失效句柄；GPU 资源进入退休队列，按 fence 回收。

### 6.5 Capability cache

- `GraphicsContext` 创建时查询一次，生成 `SystemInfoSnapshot`。
- 设备替换/`Graphics.Initialize` 后 `epoch+1`，刷新快照。
- 编译器只读快照，不直接问 `Device`。

### 6.6 Pool 与提交

- 池槽位 = `CommandBuffer` 容器 + 统计；调度时把命令/常量块复制进帧的命令流，因此池不需要等 GPU fence。
- `CommandBufferPool.Release` 可以在 `ExecuteCommandBuffer` 之后立即调用；重复释放仍是错误。
- GPU 资源（缓冲、纹理、RenderTexture）的回收才使用 `CompletionToken`；命令缓冲区与 GPU 资源是两套生命周期。
- 池满时返回失败并记录 `pool_exhausted`；不做无界分配。

---

## 7. 与现有 RHI 的映射

| 新 API | 现有结构 | 说明 |
| --- | --- | --- |
| `SetRenderTarget` / `SetRenderTargets` | `FramePass.colors` / `FramePass.color` / `depthStencil` | 目标切换即 Pass 边界；load/store 映射 `AttachmentLoad/Store` |
| `ClearRenderTarget` | `FrameAttachment.load = Clear` + clear 值 | 单独 clear-only Pass 也可 |
| `SetViewport` | `ModelPipeline::viewport` | 每个 draw 的视口 |
| `SetPipeline` / `Material` | `ModelPipeline` 或 `ReplayShader` | 内置材质 vs 通用程序 |
| `DrawMesh` | `ModelReplayDraw` | 顶点/索引 key、first/count、pipeline |
| `Blit` | 全屏 `ModelReplayDraw` + `PostProcessState` | 复用 `AppendPostProcess` 的等价路径 |
| `CopyTexture` | `FramePass.copy` / `FrameCopy` | 精确 RGBA8 第 0 层、同尺寸、单采样；目标为颜色 RenderTarget |
| `GenerateMips` | `FramePass.generateMips` | 独立操作 |
| `GetTemporaryRT` / `ReleaseTemporaryRT` | `FrameTarget` + 生命周期 | 编译器决定分配/别名 |
| `SetGlobal*` | 常量/纹理绑定 | M3 前烘焙进 draw |
| `GraphicsFence` | `CompletionToken` | 公共层不暴露 token |
| `Graphics.Submit`（`ExecuteCommandBuffer` 的整帧快照） | `SceneRenderer::Prepare/Submit/Collect` | 恒等编译先走通 |
| `SystemInfo` | `Features` / `FormatFeatures` / `ModelFeatures` / `ShaderFeatures` | 只读快照 |
| `CommandBufferPool` | `PreparedModelFrame` / `retired` 生命周期 | 池化命令对象，不池化 GPU 资源 |

**保留的现有不变量**：

- 全帧校验先于上传/分配。
- `CompletionToken` 决定资源回收。
- `RenderPassState` 继续做最终 Pass 校验。
- 设备 identity/epoch、句柄 generation、提交身份继续生效（只是被内部化）。

---

## 8. Render Graph 路线

![图 3 · RenderGraph 编译管线](../images/rendering-api-rendergraph.png)

### 8.1 为什么 CommandBuffer 本身不够

`CommandBuffer` 是**线性录制**：它知道顺序，但不知道"这条命令读什么、写什么、能否合并"。如果应用层直接设置目标、绑定资源，编译器只能被动照做。要自动优化，必须让录制携带**结构化用途**：

- 目标：颜色/深度、load/store、尺寸/格式/采样数；
- 读：顶点、索引、纹理、常量、上一 Pass 输出；
- 写：颜色/深度、mip、buffer；
- 生命周期：临时资源的创建/释放；
- 同步：fence/barrier 约束。

### 8.2 编译阶段

```text
CommandBuffer（线性）
  → Validate（句柄/格式/预算）
  → Resolve（公共句柄 → 内部资源）
  → Usage/Timeline（每条命令的读/写版本）
  → Pass Inference（目标切换/拷贝/计算边界）
  → Dependency Graph（RAW/WAR/WAW）
  → Optimize（可选）
       ├─ 死代码消除
       ├─ Pass 合并
       ├─ load/store 消除
       ├─ 临时资源别名
       └─ 屏障规划
  → Emit RenderFrame（现有 IR）
  → ValidateRenderFrame（共享校验）
  → SceneRenderer::Prepare/Submit
```

### 8.3 自动优化的边界

| 优化 | 前提 | 风险 | 验收 |
| --- | --- | --- | --- |
| Pass 合并 | 同目标、无中间依赖、load/store 兼容 | 改变混合/深度顺序 | 像素逐字节 |
| load/store 消除 | 前一次写覆盖全附件，或后续无人读 | 未初始化读取 | Pass 校验 + 像素 |
| 临时资源别名 | 生命周期不重叠、格式/尺寸兼容 | 悬空引用 | 资源表 + 像素 |
| 死代码消除 | 无外部副作用、非 finalColor | 误删 history/readback | 统计 + 像素 |
| 屏障规划 | 依赖图完整 | 数据竞争/过度同步 | 硬件验证层 + 像素 |

优化由 `FrameGraphOptions` 分项开关，可以逐项关闭做 A/B。当前命令编译路径默认启用
重排、合并、空 Pass 删除和中间 Store 裁剪；`preserveExternalTargets` 默认开启，
因此外部 `ReadTarget` 仍能看到所有声明目标。

> 2026-12-05：公共 `graphics::RenderGraph` 已落地（对象 / 资源句柄 / RenderFunc），
> 并把自定义 Program、RenderTarget 采样、常量、MRT、MSAA 与 transient 别名接到同一条
> lowering 链路。详见 [公共 RenderGraph](RENDER_GRAPH.md)。Phase 4 已增加
> `BufferUsage::Structured`、compute program/dispatch/storage buffer、采样纹理、storage
> texture/UAV 与同步回读，Vulkan 真实执行、Null 契约验证；图内 compute pass 在 render
> 前同步执行。Vulkan 有第二队列时已提供异步 compute + `ComputeFence`；图形命令缓冲的
> 异步提交与 native subpass 仍未实现，详见 [Phase 4 现代执行设计](PHASE4_MODERN_EXECUTION.md)。

### 8.4 不变量

1. 应用层永远看不到 `Device`/`Swapchain`/`RenderFrame`。
2. 编译器的输入只有命令、资源描述、能力快照。
3. 任何优化都必须通过 `ValidateRenderFrame` 与像素 A/B。
4. 优化开关、统计、dump 是内部诊断，不进入公共 API 的语义。
5. 不支持的能力/命令在执行前失败，不进入"部分执行"。

---

## 9. 迁移与里程碑

详细测试与 A/B 见 [渲染封装层测试与 A/B 计划](RENDERING_API_TEST_PLAN.md)。这里只列阶段与退出条件。

| 阶段 | 内容 | 退出条件 | 回滚 |
| --- | --- | --- | --- |
| M0 | 本文 + Unity 参考 + 测试计划 | 评审通过；API 语义冻结 | 无代码 |
| M1 | 公共头、句柄、CommandBuffer 录制、Pool、SystemInfo（Null） | 契约测试全绿；公共头无 RHI | 删除新目标 |
| M2 | 恒等编译器 + Executor（Null/DX11 离屏） | 简单场景像素一致；A/B 通过 | 关闭开关 |
| M3 | 编辑器试点：后处理/覆盖层单族 | 同帧 A/B 零差异；默认不变 | 开关回退 |
| M4 | 资源/帧作用域/fence；完整模型场景 | 生成场景 + 真实 PMM A/B | 开关回退 |
| M5 | DX12/Vulkan/Metal + 真实素材 | 各后端验收；性能记录 | 按后端禁用 |
| M6 | RenderGraph 优化器 | 像素一致；性能不退化 | 优化开关 |
| M7 | 权限锁：RHI 头私有、应用只链 Graphics | 编译失败测试 + 全量回归 | 恢复旧目标 |

### 9.1 实施顺序（可执行清单）

**M1（契约，无渲染）**

1. 新增 `code/include/mikudancestudio/graphics/` 与 `graphics.hpp`；公共头只依赖标准库。
2. 定义枚举、描述、句柄、`GraphicsResult`、`SystemInfoSnapshot`。
3. 实现 `CommandBuffer` 录制器（命令变体 + `Validate`），先支持 target/clear/draw/blit/mips/temp。
4. 实现 `CommandBufferPool`（CPU 容器复用 + 统计）。
5. 添加 Null `GraphicsContext`：`Info` 返回保守快照；`Submit` 返回 `not_implemented`。
6. 建立 `mikudancestudio_graphics` 目标；跑 PERM/CB/POOL/SI 测试。

**M2（恒等编译 + 提交，离屏）**

1. 增加 `CommandBufferSnapshot` / `FrameCommandStream`；`ExecuteCommandBuffer` 复制快照。
2. 写恒等 `FrameCompiler`：命令 → `RenderFrame`（targets/passes/draws/finalColor）。
3. 写 `ResourceRegistry`：Mesh/Texture/RenderTexture 句柄 → `ReplayResourceKey`/`FrameTarget`。
4. 写 `FrameExecutor`：`SceneRenderer::Prepare/Submit/Collect` + `CompletionToken` → `GraphicsFence`。
5. `GraphicsHost::BeginFrame` / `Graphics.Submit` / `GraphicsHost::EndFrame` 接通；M3 已跑 Vulkan 离屏，DX11 在 Windows 复核。
6. 通过 GAPI-GPU-001..004 与 AB-001。

**M3（编辑器试点）**

1. 选择一个低风险族（建议全屏后处理或 HUD 覆盖层），不改模型/阴影。
2. 生产者改为录制 `CommandBuffer`，不再直接构造 `RenderFrame`。
3. 加 `MDS_GRAPHICS_API` 开关，默认关闭；失败走现有路径。
4. 同帧双目标 A/B（baseline vs candidate），逐字节比较。
5. 通过 AB-002..003 后再扩大。

**M4–M7**：按第 9 节表格推进；M4 先补资源/帧作用域/fence，M5 再扩后端，M6 才开优化，M7 最后搬头文件锁权限。

### 9.2 M1 落地状态（2026-12-04）

已落地：

- 公共头：`code/include/mikudancestudio/graphics.hpp` 与 `graphics/{types,command_buffer,graphics,system_info,command_buffer_pool}.hpp`，只含标准库。
- 录制器：目标/清屏/视口/管线/纹理/常量/Draw/Blit/Copy/Mips/临时 RT/全局状态/Sample/Fence 的录制与全流校验。
- 池：`CommandBufferPool` Get/Release/Stats；调度快照后可立即回池。
- 能力：`SystemInfo`/`SystemInfoSnapshot` 公共类型；内部 `BuildSystemInfoSnapshot(const rhi::Device&)` 已能从 Null 设备映射能力、格式、MSAA 与 epoch。
- 诊断：`Graphics` 在未初始化上下文时返回 `graphics_not_initialized`；`Submit`/立即版/异步仍是占位。
- 测试：`graphics_api_contract`、`graphics_api_internal`、`graphics_api_permission` 全部通过；wiki 生成与严格注解检查通过。

M1 的已知偏差（M2 前不改）：

- 句柄是普通 `{ uint64_t value; }`，有效性用 `value != 0`；owner/generation 校验在资源表中完成。
- `GetTemporaryRT` 直接返回 `RenderTextureHandle`，不再使用独立 `TemporaryTextureId` 参数。
- `CommandBufferPool::Release` 返回 `bool`，便于双释放诊断。
- `Graphics` 还没有上下文/帧作用域；`ExecuteCommandBuffer` 只做校验并返回未初始化。

M2 入口（已由 M3 接上公共路径）：`FrameCommandStream`/快照、恒等 `FrameCompiler`、`FrameExecutor`、`GraphicsHost` 的 `BeginFrame`/`Submit`。

### 9.3 M2 落地状态（2026-12-04）

已完成（内部链路，尚未接入编辑器）：

- `CommandBufferAccess::Capture`：按调度快照复制命令、常量字节与 sample 名；回池后不影响已调度帧。
- `FrameCommandStream` + `FrameCompiler`：目标/清屏/临时 RT/RGBA8 全屏 Blit/Mips/精确 RGBA8 `CopyTexture` 编译为现有 `rhi::RenderFrame`；DrawMesh、自定义 Blit 材质仍明确返回 `not_implemented`，不产生半帧。
- `ResourceRegistry`：公共 `RenderTextureDesc` → RHI 描述，重复句柄/非法描述在创建时拒绝。
- `GraphicsContext`（内部）：Vulkan 离屏设备 + `SceneRenderer`，`Submit` 走 `Prepare → Submit → WaitCompletion → Collect`。
- GPU 验证：Vulkan 64×64 清屏红色与 A→B 全屏 Copy，回读像素通过。

测试：`graphics_api_frame`（CPU 编译/校验）与 `graphics_api_gpu`（Vulkan 离屏，缺少设备时 CTest skip 77）。

M2 已知边界：

- `Graphics` 公共静态入口仍只做 M1 校验；上下文创建/宿主帧作用域在 M3 暴露。
- `DrawMesh` 尚未编译，模型三角形/贴图四边形要到 M3–M4。
- 还没有与旧路径的 A/B；A/B 从 M3 的编辑器后处理试点开始。

M2 已知边界已由 M3 部分关闭：公共 `Graphics` 已接上上下文；`DrawMesh` 仍未编译；A/B 先覆盖清屏/Copy。

### 9.4 M3 落地状态（2026-12-04）

已完成：

- 公共 `GraphicsHost`（`code/include/mikudancestudio/graphics_host.hpp`）：`CreateOffscreen`、`BeginFrame`、`EndFrame`、`ReadTarget`、`Info`；不暴露 Device/Swapchain。
- `Graphics` 静态入口接上内部 runtime：`ExecuteCommandBuffer` 只接受已打开帧，`Submit` 走 `FrameCompiler + GraphicsContext`，`CreateRenderTexture`/`Destroy` 接资源表。
- 新增 `RenderTargetReadback` 公共回读类型。
- A/B：同一 Vulkan 离屏场景分别走“公共 Graphics 路径”和“直接 RHI SceneRenderer”，清屏 + A→B Copy 的 RGBA8 回读字节完全一致。
- 测试：`graphics_api_host`、`graphics_api_ab` 通过；CTest 7/7。

M3 仍是“离屏 + clear/copy”范围（M4a 已补基础 DrawMesh）：

- 编辑器 `MDS_GRAPHICS_API` 试点、同帧 UI/后处理切换尚未开始；需要窗口/交换链宿主和编辑器适配。
- `GraphicsFence` 仍是占位，Submit 内部等待完成；真正的 fence/双缓冲在 M4。

### 9.5 M4a 落地状态（2026-12-04）

已完成：

- 公共 `Graphics::CreateMesh/CreateTexture/CreateMaterial` 接资源表，`Destroy` 对应移除。
- `FrameCompiler` 新增基础 `DrawMesh`：`PositionColor`/`PositionNormalUv` 顶点、可选索引、可选 0 号贴图、`MaterialDesc` 光栅状态 → `ModelReplayDraw`。
- 空世界矩阵按单位矩阵处理；深度测试/写入需要当前 Pass 有深度附件，否则显式失败。
- 新增 `graphics_api_draw`：Vulkan 64×64 红三角 + 绿色 1×1 贴图四边形，公共 API 创建 Mesh/Texture/Material、录制 DrawMesh、回读中心像素通过。

M4a 边界：

- 只支持内置模型材质；`MaterialKind::Program`/非零 program 仍报 `program_material_not_implemented`。
- 贴图管线只接 0 号槽、单级 RGBA8；PMX 多材质/蒙皮/骨骼/PMM 场景尚未接入。
- 还没有 DrawMesh 的 A/B；下一轮做贴图四边形与 `miku.pmx` 静态帧 A/B。
- 窗口/交换链/Present 未接；`GraphicsFence` 仍是占位。

### 9.6 M4b 真实素材就绪（2026-12-04）

已完成：

- `graphics_api_model` 用 `~/Public/mmd_resource/sour-miku/miku/miku.pmx`：
  - `format::ReadModelDocument` → `SceneRuntime::LoadModel`；
  - `SceneFrameProducer::Load/Build` 生成 `128×128`、2 个 Pass、36 个 draw；
  - Vulkan 离屏 `SceneRenderer` 执行 + 回读，检查非空 alpha。
- CTest 通过（本机 1.37s）；模型缺失或资源目录缺失时 skip 77。
- 这证明 PMX 场景生产与 RHI 执行链路可用，为下一步公共 Graphics 模型桥和 VMD 动作测试提供基线。

M4b 仍未完成：

- 模型帧走的是现有 `SceneFrameProducer → SceneRenderer`，不是公共 `CommandBuffer`；公共 API 的模型桥/`ImportRenderFrame` 尚未实现。
- 还没有 VMD 动作；相机 VMD 与模型动作接入后才有逐帧 A/B。
- 公共 DrawMesh 的模型路径仍只覆盖自建网格，不覆盖 PMX 多材质/骨骼/蒙皮。

### 9.7 M5a 完成令牌（2026-12-04）

已完成：

- `GraphicsContext::Submit` 改为非阻塞：`Prepare → Submit` 后保留 `PreparedModelFrame` 和 `CompletionToken`，立即返回。
- `Graphics::Submit(GraphicsFence*)` 返回真实 fence（`CompletionToken.value`）；`IsComplete` 轮询，`Wait` 等待并 `Collect`。
- `GraphicsHost::ReadTarget` 先等待 pending token、收集，再回读；`BeginFrame` 在上一帧 pending 时返回 `frame_already_pending`。
- `graphics_api_host` 增加 `Submit(&fence)`、`fence.Wait`、`fence.IsComplete` 断言；9/9 CTest 通过。

M5a 边界：

- 只支持单 pending 帧；没有多帧 fence ring/背压，也没有 present 的 fence 关联。
- `PreparedModelFrame` 在 `WaitAndCollect` 前由 context 持有，防止提前释放。
- 模型帧仍走现有 `SceneFrameProducer → SceneRenderer`；公共 CommandBuffer 模型桥未接。

### 9.8 M5b 窗口宿主（2026-12-04）

已实现：

- `GraphicsHost::CreateForWindow(GraphicsWindowDesc, ...)`：Win32/Cocoa/XCB/Wayland/Android 窗口描述，内部构建 `SwapchainDesc`/`WindowSurfaceSource`。
- `GraphicsContext` 增加窗口模式：`FrameOutput::Presentation`、`Swapchain::Rebuild`、`Device::Present`、`ReadBackendPresentation`。
- `GraphicsHost::Resize`、`Present`、`ReadPresentation`；`EndFrame` 仍只提交，Present 显式调用。
- 窗口模式下 `ReadTarget` 返回 `window_surface_target_readback_unsupported`，回读走 `ReadPresentation`。
- 新增 `graphics_api_window`（X11/XCB）：创建 64×64 窗口，清屏红/绿、resize 到 96×80、Present + 回读。

验证状态：

- 代码与测试在 Linux 构建通过；
- 当前会话没有可用显示，`graphics_api_window` 以 77 skip；本机其他 9 个 CTest 通过。
- 窗口/Present 需要 Windows/X11/Wayland 硬件环境复测后才能宣称通过。

M5b 边界：

- 没有 present fence、多帧在飞、设备替换/窗口恢复的完整状态机。
- `GraphicsWindowDesc` 的 lease/health 目前由宿主实现合成 Ready，真实窗口生命周期仍由调用方保证。
- 编辑器 `MDS_GRAPHICS_API` 试点尚未接入。

### 9.9 M5c 场景帧公共桥（2026-12-04）

已完成：

- 新增公共不透明 `SceneFrame`：只暴露 move/Empty，不暴露 `RenderFrame`/RHI 类型。
- `GraphicsHost::SubmitFrame(const SceneFrame&, GraphicsFence*, reason)`：场景层生产、宿主提交；异步 token 与 `GraphicsFence` 复用。
- 内部 `SceneFrameAccess::Make(RenderFrame)` 作为迁移期适配器（M7 前删除或收敛）。
- 新增 `graphics_api_model_ab`：`miku.pmx` 的同一帧分别走“直接 RHI”和“公共 SceneFrame → GraphicsHost”，回读 65,536 字节完全一致。

验证：

- `graphics_api_model` / `graphics_api_model_ab` 均通过；
- 全部 11 个 graphics CTest：10 通过、1 个窗口测试 skip；
- 真实模型帧：2 Pass / 36 draw。

M5c 边界：

- `SceneFrame` 目前只能由内部 `SceneFrameAccess` 构造；公共应用/编辑器还不能从 PMX/PMM 直接生成，需要场景层在 M6 接入。
- `SceneFrame` 走的是已编译好的 `RenderFrame`，不经过公共 `CommandBuffer`，所以不是最终应用层路径；它是迁移期的安全桥。
- 窗口模式下 `SubmitFrame` 已走 `FrameOutput::Presentation`，但窗口测试仍受无显示环境限制。

### 9.10 M6a 公共场景入口（2026-12-04）

已完成：

- 新增 `GraphicsScene` / `GraphicsSceneDesc`（`code/include/mikudancestudio/graphics_scene.hpp`）：加载单个 PMX + 内置资产目录，产出 `SceneFrame`。
- 公共路径完整为：`GraphicsScene::Load → Build(SceneFrame) → GraphicsHost::SubmitFrame → GraphicsFence → ReadTarget`，应用不接触 `SceneRuntime`/`SceneFrameProducer`/`RenderFrame`。
- 内部场景实现仍复用 `SceneRuntime`/`SceneFrameProducer`，作为迁移适配；`SceneFrameAccess` 仍是内部构造点。
- 新增 `graphics_api_scene`：真实 `miku.pmx` 128×128，公共 API 构建/提交/回读 65,536 字节通过。

验证：全部 12 个 graphics CTest，11 通过、1 个窗口测试 skip。

M6a 边界：

- 只支持单模型静态帧；没有 VMD/PMM 动作、相机轨道、物理或场景编辑。
- `GraphicsScene` 是场景层便捷入口，不适合作为最终通用场景 API；多模型/多 Pass 仍由上层场景生产者决定。
- 仍未走公共 `CommandBuffer` 编译模型帧，`SceneFrame` 是已编译帧桥。
- 窗口路径仍受当前无显示环境限制。

### 9.11 M6b DrawMesh 字节级 A/B（2026-12-04）

已完成：

- 新增 `graphics_api_draw_ab`：同一红三角分别走“公共 CommandBuffer → FrameCompiler → GraphicsHost”和“手写 RenderFrame → SceneRenderer”。
- 两条路径的 64×64 RGBA8 回读 **16,384 字节完全一致**，覆盖 Mesh 资源、PositionColor 管线、清屏、DrawMesh 编译和提交。
- 这验证了 `FrameCompiler` 的基础绘制映射，而不只是像素“看起来对”。

验证：13 个 graphics CTest，12 通过、1 个窗口测试 skip。

M6b 边界：

- 只覆盖无贴图、无深度、无索引的单三角形；多材质/贴图/深度组合仍待测。
- 模型帧仍走 `SceneFrame` 桥；公共 CommandBuffer 的 PMX 编译路径未实现。
- VMD/PMM 动作尚未接入；相机 VMD 需要 PMM session。

### 9.12 M6c 贴图/索引/深度 A/B（2026-12-04）

已完成：

- 新增 `graphics_api_advanced_ab`：64×64 颜色 + Depth32FloatStencil8 深度附件，PositionNormalUv 顶点、uint16 索引、2×2 贴图。
- 公共路径与手写 RenderFrame 的 RGBA8 回读 **16,384 字节完全一致**。
- 覆盖索引资源、0 号贴图、Stage Base/Modulate、Point/Clamp 采样、深度测试/写入、深度清屏和 Pass 深度附件。
- 期间确认 D24S8 在 Vulkan 上不可用；测试改用 D32FS8，公共格式映射到 `TextureFormat::DepthStencil`。

验证：14 个 graphics CTest，13 通过、1 个窗口测试 skip。

M6c 边界：

- 仍是单 Pass、单贴图、单材质；多材质/多 Pass/透明排序未覆盖。
- 贴图仅单级 RGBA8；mip、sRGB、sphere/toon 级联未接。
- 模型帧仍走 `SceneFrame` 桥；VMD/PMM 动作未接。

### 9.13 M6d 多 Draw / 透明 / 第二 Pass A/B（2026-12-04）

已完成：

- 新增 `graphics_api_multipass_ab`：同一颜色目标先画不透明红三角，再画半透明绿三角，然后 Blit 到第二个目标。
- 公共路径与手写 RenderFrame 的第二个目标回读 **16,384 字节完全一致**。
- 覆盖：一个 Pass 内两个 Draw/两个材质、透明混合（默认 SourceAlpha/InvSourceAlpha）、深度附件、Pass 结束后全屏 Copy、最终目标切换。
- 确认 `CommandBuffer` 顺序、`FrameCompiler` Pass 拆分与 `SceneRenderer` 执行顺序一致。

验证：15 个 graphics CTest，14 通过、1 个窗口测试 skip。

M6d 边界：

- 透明排序仍是录制顺序，不做几何排序；同一 Pass 混合顺序由应用负责。
- 颜色/深度附件组合只覆盖单颜色 + 单深度；MRT 未测。
- 贴图仍单级 RGBA8；mip/sRGB/多材质级联未接。
- 模型帧仍走 `SceneFrame` 桥；VMD/PMM 动作未接。

### 9.14 M6e MRT 边界（2026-12-04）

已完成：

- 新增 `graphics_api_mrt_ab`：两个 RGBA8 颜色附件 + Depth32FloatStencil8，公共 `SetRenderTargets` 清屏与手写 RenderFrame 回读 **各 16,384 字节一致**。
- 明确 MRT Draw 的边界：当前 legacy `ModelReplayDraw` 只支持单颜色目标，`FrameCompiler` 在 Draw 时返回 `mrt_draw_not_supported`，不把失败留到 `ValidateRenderFrame`。
- MRT 附件/清屏可用；MRT 绘制需要未来的多目标 shader 契约。

验证：16 个 graphics CTest，15 通过、1 个窗口测试 skip。

M6e 边界：

- MRT 只有 clear/attachment 路径，没有多目标写入。
- 透明排序仍是录制顺序。
- 贴图仍单级 RGBA8；mip/sRGB/级联未接。
- 模型帧仍走 `SceneFrame` 桥；VMD/PMM 动作未接。

### 9.15 M6f sRGB 采样纹理（2026-12-04）

已完成：

- `Graphics::CreateTexture` 接受 `GraphicsFormat::Rgba8Srgb`；资源表保留 `srgb` 标记。
- `FrameCompiler` 设置 `ModelTextureData.srgb` 与 `MaterialShaderInputs.srgbSample[0]`，采样阶段按 sRGB 读取。
- 新增 `graphics_api_srgb_ab`：2×2 sRGB 纹理、PositionNormalUv 索引三角形；公共路径与手写帧 64×64 RGBA8 回读 **16,384 字节一致**。
- 渲染目标仍只支持线性 RGBA8；sRGB render target 尚不支持。

验证：17 个 graphics CTest，16 通过、1 个窗口测试 skip。

M6f 边界：

- mip 仍只有单级；`GenerateLinear` 只设置标记，未做 mip 采样 A/B。
- sRGB 只覆盖采样纹理，不覆盖 render target/backbuffer。
- sphere/toon 级联、多材质仍走 legacy 场景路径；公共 DrawMesh 只接 Base 贴图。

### 9.16 M6g mip 链与采样（2026-12-04）

已完成：

- `TextureDesc::mips = GenerateLinear` 现在在 CPU 生成 box-filter mip 链，存入资源表；`FrameCompiler` 把每一级写入 `ModelTextureData.levels`，不再依赖后端 `generateMips`。
- 生成 mip 时采样器 `mip = Linear`；单级纹理仍为 Point。
- 新增 `graphics_api_mip_ab`：4×4 纹理生成 2×2、1×1 mip；公共路径与手写多级纹理帧 64×64 RGBA8 回读 **16,384 字节一致**。
- 期间发现后端 `generateMips=true` 会报 `unsupported_texture_contract`，因此明确改为 CPU 生成。

验证：18 个 graphics CTest，17 通过、1 个窗口测试 skip。

M6g 边界：

- box filter 在存储值上平均，sRGB 纹理的 mip 没有做线性空间转换。
- 只支持 2 的幂/非 2 的幂向下取整的单层 2D mip；数组/立方体/各向异性未接。
- sRGB render target/backbuffer 仍未支持。

### 9.17 M6h sRGB mip 线性空间（2026-12-04）

已完成：

- sRGB 纹理生成 mip 时先解码到线性空间（精确 sRGB transfer），box 平均后再编码回 sRGB；alpha 仍按原始字节平均。
- `graphics_api_internal` 增加 2×2 黑白 sRGB 纹理单元测试：1×1 mip 的红通道约 188，而不是线性平均的 127，证明没有在编码空间直接平均。
- 单级/线性纹理路径不变；mip 采样仍为 Linear。

验证：18 个 graphics CTest，17 通过、1 个窗口测试 skip。

M6h 边界：

- 只处理 RGB 三通道；alpha 不做线性化。
- 8-bit 量化误差存在；没有更高精度中间缓冲。
- sRGB render target/backbuffer 仍未支持。

### 9.18 M6i 相机 VMD 轨道（2026-12-04）

已完成：

- `GraphicsSceneDesc` 增加可选 `cameraMotionPath`；`GraphicsScene::Seek(frame)` 按 VMD 相机键线性插值 eye/target/distance/fov，并应用为独立相机覆盖，不需要 PMM session。
- 零/越界 FOV 键回退到 45°，避免整帧失败。
- 新增 `graphics_api_camera`：`miku.pmx` + `一騎當千Camera.vmd`，分别渲染第 0/60 帧，回读 65,536 字节且两帧不同。
- 这也验证了相机覆盖能绕过 `SceneRuntime` 的 PMM-only 限制。

验证：19 个 graphics CTest，18 通过、1 个窗口测试 skip。

M6i 边界：

- 相机插值只用线性近似，未实现 VMD 贝塞尔插值；结果不作为最终相机兼容性基准。
- 不支持相机父骨骼/PMM 相机基准；这些仍走 PMM session 路径。
- 只接相机轨道，不接模型骨骼/表情动作；VMD 模型动作需要模型 VMD 或 PMM。
- 没有相机轨道的模型场景仍走默认相机。

### 9.19 M6j VMD 相机 Bezier 插值（2026-12-04）

已完成：

- `GraphicsScene` 相机轨道从线性插值升级为 VMD 四段 Bezier 曲线逐通道求值：
  - position 使用通道 0–2；
  - rotation 使用通道 3；
  - distance 使用通道 4；
  - FOV 使用通道 5。
- 曲线退化（x1==x2 且 y1==y2）时回退线性；零/越界 FOV 继续回退 45°。
- `graphics_api_camera` 仍通过：`miku.pmx` + `一騎當千Camera.vmd`，第 0/60 帧回读 65,536 字节且不同。

验证：19 个 graphics CTest，18 通过、1 个窗口测试 skip。

M6j 边界：

- 这是独立的 Bezier 求值，不复用 PMM 的 linked-key evaluator；数值等价性尚未逐通道对照。
- 不支持相机父骨骼/PMM 相机基准；这些仍走 PMM session。
- 模型骨骼/表情动作未接；仍是相机轨道。
- 窗口 Present 未在本机验证。

### 9.20 M6k 公共 API 错误路径加固（2026-12-04）

已完成：

- 新增 `graphics_api_errors`，覆盖：
  - `GraphicsScene` 缺失模型/资产；
  - 第二个 `GraphicsHost` 创建返回 `graphics_host_already_active`；
  - `EndFrame`、`Submit`、`ExecuteCommandBuffer` 的帧外调用；
  - 重复 `BeginFrame`、未开始帧的 `EndFrame`；
  - `SubmitFrame` 在帧进行中；
  - 离屏 `Present`/`Resize` 返回 `window_mode_required`；
  - 无效 `RenderTextureDesc`、未知目标回读、无效 fence；
  - host 销毁后的 `Graphics::CreateRenderTexture` 返回 `graphics_not_initialized`。
- 所有错误返回都有明确 reason，不让失败静默变成空帧。

验证：20 个 graphics CTest，19 通过、1 个窗口测试 skip。

M6k 边界：

- 错误字符串是当前契约，后续若改文案需要同步测试/文档。
- 没有覆盖设备丢失、swapchain 重建失败、多线程竞争。
- 窗口模式错误路径仍受无显示环境限制。

### 9.21 M6l 相机求值与 PMM 数值对照（2026-12-04）

已完成：

- 暴露内部 `EvaluateVmdCamera`，新增 `graphics_api_camera_math`：
  - 从真实 VMD 取两段相机键（本机为 frame 0..136，采样 68）；
  - 用 `DecodeVmdSceneKey` 构造 PMM linked track；
  - 与 `EvaluatePmmCameraTrack(Seek)` 逐通道比较 position/rotation/distance/fov。
- 发现并修复一个真实 bug：`right->fov - left->fov` 是无符号相减，25−30 下溢后导致 FOV 回退 45°；改为先转 float 再相减。
- 修复后逐通道误差在 1e-3 相对容差内。

验证：21 个 graphics CTest，20 通过、1 个窗口测试 skip。

M6l 边界：

- 只对照一个 VMD 的一对键和 Seek 模式；Playback 模式、父骨骼、跨多段键未覆盖。
- 数值对照是测试级，不改变生产相机契约。
- 窗口 Present 未在本机验证。

### 9.22 M6m 全键对相机数值对照（2026-12-04）

已完成：

- `graphics_api_camera_math` 从单对键扩到 `一騎當千Camera.vmd` 的全部连续键对：
  - 本机 269 个相机键；
  - 117 个可用键对全部与 PMM `EvaluatePmmCameraTrack(Seek)` 逐通道一致。
- 又发现并修复一个真实 bug：Bezier 的“恒等曲线”判定写成了 `x1==x2 && y1==y2`，会把 `0,0,127,127` 这类有效曲线误当线性；正确条件是 `x1==y1 && x2==y2`。
- 修复后全键对通过，位置/旋转/距离/FOV 均在 1e-3 相对容差内。

验证：21 个 graphics CTest，20 通过、1 个窗口测试 skip。

M6m 边界：

- 仍只对照 Seek 模式；Playback 模式、相机父骨骼、跨多段链未覆盖。
- 数值对照是测试级，不改变生产相机契约。
- 窗口 Present 未在本机验证。

### 9.23 M6n Playback 相机模式对照（2026-12-04）

已完成：

- `EvaluateVmdCamera` 内部增加 `PmmCameraInterpolation` 参数；`graphics_api_camera` 仍使用 Seek，测试可对照 Playback。
- `graphics_api_camera_math` 对 269 个相机键、117 个可用键对分别执行 Seek/Playback 两种模式：
  - 共 **234 次逐通道对照**全部通过。
- Playback 的“相邻帧保持左键”语义已实现；没有发现新的插值差异。

验证：21 个 graphics CTest，20 通过、1 个窗口测试 skip。

M6n 边界：

- 仍不覆盖相机父骨骼、跨多段链和 VMD 相机以外的时间轴。
- Playback 只在数值对照级使用；公共 `GraphicsScene::Seek` 仍固定 Seek 语义。
- 窗口 Present 未在本机验证。

### 9.24 M6o 模型 VMD 骨骼动作（2026-12-04）

已完成：

- `GraphicsSceneDesc` 增加可选 `modelMotionPath`；`GraphicsScene` 读取 VMD、`MotionClip::Create` 绑定到模型 0，`Seek(frame)` 调用 `SceneRuntime::Seek`。
- 新增 `graphics_api_motion`：用 `miku.pmx` 生成覆盖 331 根骨骼的合成 VMD，Seek 0/30 两帧经公共 `GraphicsHost` 提交/回读，两帧 65,536 字节不同。
- 发现 PMX 骨骼名是 UTF-16LE，而 VMD 名字是 CP932；测试用 `DecodeUtf16Le` + `EncodeCp932` 正确转换，否则 `MotionClip` 报 `invalid-vmd-name-encoding`。
- `GraphicsScene::Seek` 现在同时推进模型动作与相机覆盖。

验证：22 个 graphics CTest，21 通过、1 个窗口测试 skip。

M6o 边界：

- 合成 VMD 只测平移骨骼，不覆盖旋转、IK、物理、表情。
- 未接 PMM 时间轴/多模型/相机父骨骼。
- 模型帧仍走 `SceneFrame` 桥，不经过公共 CommandBuffer 编译。
- 窗口 Present 未在本机验证。

### 9.25 M6p 旋转与表情动作（2026-12-04）

已完成：

- 新增 `graphics_api_motion_extra`，分别用合成 VMD 覆盖：
  - 331 根骨骼同时旋转；
  - 153 个表情全部置 1。
- 两条路径都通过公共 `GraphicsScene → GraphicsHost` 提交，Seek 0/30 两帧回读不同。
- 测试使用独立 `GraphicsHost` 执行两条用例；同一 host 连续加载两个独立 `GraphicsScene` 会因 scene 1 的资源版本复用报 `retired_resource_version`，这是当前单场景宿主的边界。

验证：23 个 graphics CTest，22 通过、1 个窗口测试 skip。

M6p 边界：

- 旋转/表情是合成全覆盖测试，不是逐骨骼/逐表情的真实动作兼容性验证。
- IK、物理、材质动画、PMM 时间轴未接。
- 单 host 只支持一个活动场景帧资源命名空间；多 `GraphicsScene` 复用需要 scene id/资源命名空间设计。
- 窗口 Present 未在本机验证。

### 9.26 M6q 多场景 scene id（2026-12-04）

已完成：

- `GraphicsScene` 分配独立 scene id；`SceneFrame::SceneId()` 携带该 id。
- `GraphicsContext::SubmitFrame`/`ReadTarget` 接收 scene id，`GraphicsHost` 记录 lastScene。
- 新增 `graphics_api_multiscene`：同一 host 连续提交场景 A、场景 B、再场景 A；96×96 回读 36,864 字节均成功，不再出现 `retired_resource_version`。
- 这关闭了 M6p 记录的“单 host 只能一个活动场景”限制；资源版本现在按 scene 隔离。

验证：24 个 graphics CTest，23 通过、1 个窗口测试 skip。

M6q 边界：

- 命令缓冲区路径仍固定 scene 1；scene id 目前主要服务 `SceneFrame` 导入。
- 没有 scene 生命周期/卸载 API；`GraphicsScene` 析构后 scene id 不复用。
- 多场景窗口 Present/帧调度未接；窗口 Present 未在本机验证。

### 9.27 M6r 场景卸载（2026-12-04）

已完成：

- 公共 `GraphicsHost::UnloadScene(scene, reason)`；内部等待 pending、Collect，再调用 `SceneRenderer::Unload`。
- 重复卸载返回 `scene_not_loaded`；卸载最后场景后 `ReadTarget` 返回 `read_target_failed`。
- `graphics_api_multiscene` 增加 A→B→A 后的卸载/重复卸载/卸载后回读断言。
- `GraphicsScene` 析构仍不自动卸载；宿主需显式调用 `UnloadScene(scene->SceneId())`。

验证：24 个 graphics CTest，23 通过、1 个窗口测试 skip。

M6r 边界：

- 没有 scene id 回收/复用；卸载后再次提交同一 scene 会重新 Prepare，而不是恢复旧缓存。
- 卸载与 `GraphicsScene` 对象生命周期未绑定；应用可能忘记显式卸载。
- 窗口 Present/多场景窗口帧调度未接。

### 9.28 M6s 自动场景生命周期（2026-12-04）

已完成：

- `GraphicsScene` 析构时，若存在活动 runtime，自动调用 `GraphicsContext::UnloadScene(scene)` 并把匹配的 `lastScene` 清零。
- 显式 `UnloadScene` 后再析构是幂等的；不产生二次错误。
- 新增 `graphics_api_scene_lifetime`：提交/回读后销毁 `GraphicsScene`，再次回读失败、再次卸载返回 `scene_not_loaded`，验证 RAII 生效。

验证：25 个 graphics CTest，24 通过、1 个窗口测试 skip。

M6s 边界：

- 析构只清理当前活动宿主；scene 晚于 host 销毁时无法卸载，但也不会崩溃。
- scene id 仍不复用；重新加载会得到新 id。
- 未接多场景窗口 Present/帧调度。

### 9.29 M6t 场景帧范围（2026-12-04）

已完成：

- `GraphicsScene` 增加 `FrameCount()` / `CurrentFrame()`：
  - 相机 VMD 的最后一帧；
  - 模型 VMD 骨骼/表情轨道的最大帧；
  - 两者取最大并 +1。
- `Seek` 在 `FrameCount()>0` 时越界返回 `graphics_scene_frame_out_of_range`。
- `graphics_api_camera` 增加 FrameCount、CurrentFrame、越界 Seek 断言。
- 无相机/模型 VMD 的场景 FrameCount 为 0，仍允许 Seek（由 runtime 决定）。

验证：25 个 graphics CTest，24 通过、1 个窗口测试 skip。

M6t 边界：

- FrameCount 只由 VMD 轨道决定，不含 PMM 时间轴/场景帧上限。
- 越界检查是公共层快速失败，不是相机/模型求值器的完整范围校验。
- 多场景窗口 Present/帧调度未接。

### 9.30 M6u PMM 场景时间轴（2026-12-04）

已完成：

- `GraphicsSceneDesc.scenePath` 可选 PMM；`GraphicsScene::Load` 用 `SceneSession::Load` + resolver，把调用方 `modelPath` 的模型字节按 PMM 槽位注入，再 `SceneRuntime::Load`。
- `FrameCount()` 读取 PMM `timeline.lastRegisteredFrame`；`Seek` 走真实 PMM 相机/骨骼时间轴。
- 新增 `graphics_api_pmm`：用 `code/tests/scripts/cpu_import_fixture.py` 生成 `v2.pmm` + `triangle.pmx`，经公共 `GraphicsScene → GraphicsHost` 提交/回读，128×128 得到 65,536 字节。
- 为 PMM 测试复制 `toon*.png` 与 `accessory_helper.png` 到临时资产目录，避免污染仓库资源。

验证：26 个 graphics CTest，25 通过、1 个窗口测试 skip。

M6u 边界：

- PMM 的多模型槽位目前都注入同一个 `modelPath`；真正多模型需要 `GraphicsSceneDesc` 的按槽模型映射。
- PMM 测试使用生成的 `triangle.pmx`，不是 `miku.pmx`；PMM 的模型名必须与文件一致，防止错误重定向。
- PMM 相机/动作只验证加载与首帧渲染，未做逐帧 A/B。
- 多场景窗口 Present/帧调度未接。

### 9.31 M6v PMM 按槽模型映射（2026-12-04）

已完成：

- `GraphicsSceneDesc.modelPaths`：索引 N-1 对应 PMM 槽 N；缺失槽回退 `modelPath`。
- `GraphicsScene::Load` 预解析各槽模型，resolver 按槽注入；`sources.models` 也按槽记录路径。
- 新增 `graphics_api_pmm_multi`：Python fixture 生成双模型 `multi.pmm`，两个槽都注入 `triangle.pmx`，经公共宿主提交/回读 65,536 字节。

验证：27 个 graphics CTest，26 通过、1 个窗口测试 skip。

M6v 边界：

- 按槽映射仍是位置数组，不是显式 slot 描述；PMM 槽号必须从 1 连续递增。
- 多槽测试两个槽使用同一模型，未验证不同模型/不同动作。
- PMM 相机/动作仍只验证加载与首帧渲染。
- 多场景窗口 Present/帧调度未接。

### 9.32 M6w 显式 PMM 模型槽（2026-12-04）

已完成：

- 新增公共 `GraphicsModelSlot { slot, path }` 和 `GraphicsSceneDesc.modelSlots`。
- 显式槽优先于 `modelPaths` 位置映射；重复槽返回 `graphics_scene_model_slot_duplicate`。
- `graphics_api_pmm_multi` 改用显式槽 `{1, triangle}, {2, triangle}`，仍通过 65,536 字节回读。
- 新类型已登记 wiki 注解。

验证：27 个 graphics CTest，26 通过、1 个窗口测试 skip。

M6w 边界：

- 两个槽仍使用同一模型文件；不同模型/不同动作未验证。
- 槽号必须匹配 PMM 实际 slot，不做重排。
- PMM 相机/动作仍只验证加载与首帧渲染。

### 9.33 M6x 不同模型的双槽 A/B（2026-12-04）

已完成：

- `graphics_api_pmm_multi` 的两个显式槽改为不同模型：槽 1 `triangle.pmx`、槽 2 `outline.pmx`。
- 同一测试额外渲染单槽 `single.pmm`，断言双槽帧与单槽帧都非空、尺寸相同但字节不同；证明槽 2 确实参与渲染。
- 双槽帧仍为 65,536 字节。

验证：27 个 graphics CTest，26 通过、1 个窗口测试 skip。

M6x 边界：

- 两个模型共享同一套 PMM 骨骼/动作，未验证不同动作。
- `outline.pmx` 与 `triangle.pmx` 骨架/名字同源，不是任意第三方模型。
- PMM 相机/动作仍只验证首帧。

### 9.34 M6y 按槽 VMD 动作边界（2026-12-04）

已完成：

- 新增公共 `GraphicsModelMotion { slot, path }` 和 `GraphicsSceneDesc.modelMotions`。
- 独立模型场景可按槽绑定 VMD 动作；PMM 场景由 `SceneSession` 拥有动作轨道，公共层明确拒绝并返回：
  `graphics_scene_pmm_motion_not_supported`，避免静默忽略。
- `graphics_api_pmm` 增加该拒绝路径断言。

验证：27 个 graphics CTest，26 通过、1 个窗口测试 skip。

M6y 边界：

- PMM 按槽 VMD 覆盖在 9.37 通过 session 级轨道替换实现。
- 独立模型场景目前只有单模型；`modelMotions` 的多槽能力还没有真实用例。
- 未验证不同动作的逐帧 A/B。

### 9.35 M6z PMM 轨道帧范围与逐帧 A/B（2026-12-04）

已完成：

- `FrameCount()` 不再只看 PMM `lastRegisteredFrame`，而是扫描：
  - camera/light/gravity/self-shadow 轨道；
  - 每个模型的骨骼/表情/显示轨道；
  - 每条 accessory 轨道。
- `graphics_api_pmm` 的 fixture PMM 因此得到 `FrameCount=11`，并验证：
  - frame 0 与 frame 10 均成功构建/提交；
  - 两帧都是 65,536 字节且字节不同。
- 这关闭了 M6u 的“PMM 只验证首帧”限制，PMM 轨道至少完成一次逐帧 A/B。

验证：27 个 graphics CTest，26 通过、1 个窗口测试 skip。

M6z 边界：

- A/B 只覆盖生成 fixture 的 frame 0/10，不是完整 PMM 兼容性矩阵。
- `FrameCount` 是轨道最大帧，不包含 PMM 播放限制/裁剪区间。
- PMM 按槽 VMD 覆盖仍未实现；`modelMotions` 对 PMM 显式拒绝。

### 9.36 M6aa IK 目标动作（2026-12-04）

已完成：

- 从 `miku.pmx` 识别出 18 根 IK 骨骼，生成只含 IK 目标位移的合成 VMD。
- `graphics_api_ik` 通过公共 `GraphicsScene → GraphicsHost`：
  - Seek 0/30；
  - 两帧各回读 65,536 字节；
  - 字节不同。
- IK 路径至少完成一次真实 PMX 的端到端渲染验证。

验证：28 个 graphics CTest，27 通过、1 个窗口测试 skip。

M6aa 边界：

- 只做 IK 目标平移，没有逐帧检查 IK 链角度/末端误差。
- 不能完全区分 FK 目标位移与 IK 解算贡献；需要关节角断言才能隔离。
- 物理、材质动画、PMM 按槽 VMD 仍未接。

### 9.37 M6ab PMM 按槽 VMD 轨道替换（2026-12-04）

已完成：

- PMM 分支中，先按槽构建 `ModelResource` 和 `MotionClip`；
- 把骨骼/表情/显示轨道转成 `PmmKeyTrack`；
- 在 `SceneRuntime::Load` 前调用 `SceneSession::ReplaceRuntimeModelTracks(slot, ...)`，让 PMM 自己的求值器消费 VMD 动作。
- `graphics_api_pmm` 增加槽 1 VMD：frame 0/10 两帧 65,536 字节且不同。
- `graphics_scene_pmm_motion_not_supported` 拒绝路径随之移除。

验证：28 个 graphics CTest，27 通过、1 个窗口测试 skip。

M6ab 边界：

- 只验证一个槽的 VMD；多槽同时替换未做逐帧 A/B。
- 轨道转换只处理骨骼/表情/显示，不处理 IK 开关、物理或相机轨道。
- PMM 文件自身的动作与 VMD 覆盖的优先级由替换后的 session 决定。

### 9.38 M6ac 双槽 VMD 同时替换（2026-12-04）

已完成：

- `graphics_api_pmm_multi` 给槽 1/2 同时绑定不同位移的 VMD：
  - 槽 1 +3；
  - 槽 2 −3。
- 断言：
  - 动作场景 frame 0/10 都成功；
  - 两帧 65,536 字节且不同；
  - 动作场景 frame 10 与无 VMD 的多槽 frame 10 不同。
- 证明两个槽的 session 轨道替换同时生效。

验证：28 个 graphics CTest，27 通过、1 个窗口测试 skip。

M6ac 边界：

- VMD 只动 `triangle.pmx`/`outline.pmx` 的 `B` 骨骼平移；未覆盖多骨骼、表情、IK、相机。
- 只做 frame 0/10 两点 A/B。
- PMM 自身轨道与替换轨道的冲突语义仍未逐项定义。

### 9.39 M6ad PMM 相机 VMD 轨道（2026-12-04）

已完成：

- PMM 分支把 `cameraMotionPath` 的相机键转成 `PmmKeyTrack<PmmCameraKey>`，并在 `SceneRuntime::Load` 前调用 `SceneSession::ReplaceRuntimeCameraTrack`。
- 非 PMM 场景仍走独立相机覆盖，不改变原有行为。
- `graphics_api_pmm` 增加可选相机子用例：加载 PMM + `一騎當千Camera.vmd`，断言 `FrameCount` 超出 PMM 自身范围，并成功构建/回读 frame 0。
- CTest 已把该相机路径写入 `MDS_TEST_CAMERA`，本机实际覆盖。

验证：28 个 graphics CTest，27 通过、1 个窗口测试 skip。

M6ad 边界：

- PMM 相机 frame 0/60 A/B 已在 9.40 覆盖。
- 多槽场景的相机轨道仍是单条 session camera track。
- PMM 相机父骨骼/相机基准未覆盖。

### 9.40 M6ae PMM 相机逐帧 A/B（2026-12-04）

已完成：

- `graphics_api_pmm` 相机子用例增加 Seek 60，比较 frame 0/60；
- 两帧均 65,536 字节且不同；
- 与 PMM 骨骼 frame 0/10 A/B 一起覆盖模型与相机两条时间轴。

验证：28 个 graphics CTest，27 通过、1 个窗口测试 skip。

M6ae 边界：

- 只验证用户相机 VMD 的 frame 0/60；不是完整相机轨道兼容性矩阵。
- 多槽相机仍是单条 session camera track。
- 窗口 Present 未在本机验证。

### 9.41 M6af 场景物理模式（2026-12-04）

已完成：

- 公共 `GraphicsScene::SetPhysicsMode(mode, reason)` 委托 `SceneRuntime::SetPhysicsMode`。
- 新增 `graphics_api_physics`：用 `sdef-physics-v2.pmm` + 双 `articulated.pmx`：
  - 物理关闭出 frame 0；
  - 切到物理开启后 Seek 10 再出帧；
  - 两帧回读正常，128×128 为 65,536 字节。
- 证明公共场景层可以在 PMM 会话内切换物理模式并继续渲染。

验证：29 个 graphics CTest，28 通过、1 个窗口测试 skip。

M6af 边界：

- 只验证模式切换与出帧，不断言刚体轨迹/碰撞结果。
- 物理时间步/子步未通过公共 API 暴露。
- 多场景窗口 Present/帧调度未接。

### 9.42 M6ag 物理同帧 A/B（2026-12-04）

已完成：

- `graphics_api_physics` 在同一 frame 10 分别关闭/开启物理并渲染：
  - 物理开启帧与关闭帧都是 65,536 字节；
  - 字节不同。
- 这证明物理模式实际影响输出，而不只是切换了一个状态位。

验证：29 个 graphics CTest，28 通过、1 个窗口测试 skip。

M6ag 边界：

- 只验证 frame 10 同帧差异，不断言刚体轨迹/碰撞位置。
- 物理时间步/子步仍未通过公共 API 暴露。
- 使用生成 fixture，不是实际用户 PMM。

### 9.43 M6ah 物理骨骼轨迹断言（2026-12-04）

已完成：

- 测试通过内部只读 `detail::GraphicsSceneRuntime` 访问场景 runtime，不新增公共渲染 API。
- `graphics_api_physics` 在 frame 10 物理开/关后比较槽 1 的骨骼世界位置：
  - 像素帧不同；
  - 至少一根骨骼位置差异超过 1e-5。
- 物理验证从“像素不同”提升到“骨骼轨迹不同”。

验证：29 个 graphics CTest，28 通过、1 个窗口测试 skip。

M6ah 边界：

- 只检查槽 1 骨骼位置，不含刚体碰撞接触/约束误差。
- 内部 accessor 仅测试使用，不属于应用层 API。
- 生成 fixture 不是实际用户 PMM。

### 9.44 M6ai 材质 Morph 动画（2026-12-04）

已完成：

- 从 `miku.pmx` 识别出 21 个材质 Morph（PMX morph type 8）。
- 新增 `graphics_api_material`：只驱动这些材质 Morph，Seek 0/30 两帧经公共宿主回读：
  - 两帧都是 65,536 字节；
  - 字节不同。
- 材质/颜色动画路径至少完成一次真实模型的端到端验证。

验证：30 个 graphics CTest，29 通过、1 个窗口测试 skip。

M6ai 边界：

- 只覆盖材质 Morph，不覆盖贴图替换/UV 动画/自定义 shader 参数。
- 只比较两帧差异，不断言具体颜色数值。
- 相机父骨骼、窗口 Present 仍未接。

### 9.45 M6aj 旧单模型动作入口统一到 PMM（2026-12-04）

已完成：

- `modelMotionPath` 对 PMM 也生效：在 session 载入后替换槽 1 的骨骼/表情/显示轨道，不再走独立 `BindMotion`。
- 独立模型场景仍走 `BindMotion`，行为不变。
- `graphics_api_pmm` 增加 legacy 路径子用例：PMM + `modelMotionPath`，Seek 0/10 两帧 65,536 字节且不同。
- 新的按槽 `modelMotions` 与旧的单模型 `modelMotionPath` 现在在 PMM 上语义一致。

验证：30 个 graphics CTest，29 通过、1 个窗口测试 skip。

M6aj 边界：

- 旧入口只映射 PMM 槽 1；多槽仍用 `modelMotions`。
- 只验证骨骼轨道，未验证旧入口的表情/显示轨道。
- 相机父骨骼、窗口 Present 仍未接。

### 9.46 M6ak 旧入口 Morph 轨道（2026-12-04）

已完成：

- `graphics_api_pmm` 的 legacy `modelMotionPath` 子用例增加只含 Morph `F` 的 VMD。
- PMM 槽 1 的 morph track 经 `ApplyPmmMotion` 替换后：
  - Seek 0/10；
  - 两帧 65,536 字节且不同。
- 旧入口的 Morph 轨道不再只是“转换了但未验证”。

验证：30 个 graphics CTest，29 通过、1 个窗口测试 skip。

M6ak 边界：

- 只验证一个 Morph（`F`），不是完整表情矩阵。
- 显示轨道（可见性/IK 开关）仍未验证。
- 相机父骨骼、窗口 Present 仍未接。

### 9.47 M6al PMM 显示轨道（2026-12-04）

已完成：

- `graphics_api_pmm` 的 legacy 子用例增加 VMD IK/显示键：
  - frame 0 模型可见；
  - frame 10 模型隐藏。
- PMM 槽 1 的 display track 经 `ApplyPmmMotion` 替换后，两帧 65,536 字节且不同。
- 显示轨道不再只是随骨骼/表情一起转换而未验证。

验证：30 个 graphics CTest，29 通过、1 个窗口测试 skip。

M6al 边界：

- 只验证模型可见性，不验证逐 IK 链 enabled 位。
- 只做 frame 0/10 两点。
- 相机父骨骼、窗口 Present 仍未接。

### 9.48 M6am IK enabled 开关（2026-12-04）

已完成：

- 新增 `graphics_api_ik_toggle`：对 `articulated.pmx` 的 IK 链 `I` 注入 VMD IK 键：
  - frame 0 disabled；
  - frame 10 enabled。
- 两帧 65,536 字节且不同。
- 同时修正 `FrameCount` 只统计骨骼/表情、漏掉 display 键的问题；显示键现在也参与帧范围。

验证：31 个 graphics CTest，30 通过、1 个窗口测试 skip。

M6am 边界：

- 只验证独立模型的 IK enabled 开关；PMM session 的逐链替换仍未完成。
- 只做 frame 0/10 两点。
- 相机父骨骼、窗口 Present 仍未接。

### 9.49 M6an 宿主创建参数校验（2026-12-04）

已完成：

- `GraphicsHost::CreateForWindow` 在进入 RHI 前快速拒绝：
  - 空 handle，或 Xcb/Wayland 空 display → `window_surface_invalid`；
  - 零宽/高 → `invalid_target_size`。
- `GraphicsHost::CreateOffscreen` 零宽/高 → `invalid_target_size`。
- `graphics_api_errors` 增加这些失败路径断言，避免无显示环境下把参数错误伪装成后端错误。

验证：31 个 graphics CTest，30 通过、1 个窗口测试 skip。

M6an 边界：

- 只校验参数，不创建真实窗口 surface/swapchain。
- Win32/Cocoa/Android 的 display 语义未在本机验证。
- 真实 Present/fence 仍未验证。

### 9.50 M6ao PMM 轨道去重与显示轨道保留（2026-12-04）

已完成：

- `MakePmmTrack` 合并同帧键：`MotionClip` 默认 frame 0 键与 VMD frame 0 键不再产生重复帧，避免 `PmmTrackChains` 拒绝。
- 对有刚体或 IK 链的 PMM 模型，保留 session 原始 display track；不把只含可见性/IK 的简化 display 覆盖到需要 rigidStates/完整 ikEnabled 的模型上。
- 修复了 PMM + `articulated` 模型动作替换时报 `graphics_scene_pmm_motion_invalid` 的问题；三角模型仍使用 VMD display。
- 已有 `graphics_api_pmm`（triangle 显示/动作）、`graphics_api_ik_toggle`（独立 articulated IK）继续通过。

验证：31 个 graphics CTest，30 通过、1 个窗口测试 skip。

M6ao 边界：

- PMM 有刚体/IK 的模型仍使用原始 display，PMM 内 VMD 可见性/IK 链覆盖未实现。
- 去重规则假定同帧后出现的 VMD 键覆盖默认键。
- 真实窗口 Present 仍未验证。

### 9.51 M6ap PMM display 合并（2026-12-04）

已完成：

- `MergeDisplayTrack` 以 PMM 原始 display 键为基底，只覆盖 VMD 的：
  - `frame`；
  - `visible`；
  - `ikEnabled`。
- rigidStates/选择器等原始状态保留，避免 articulated 模型因缺失 rigid 状态被拒绝。
- `graphics_api_ik_toggle` 现在依次运行：
  - 独立 `articulated.pmx`；
  - PMM `sdef-physics-v2.pmm` + `articulated.pmx`。
- 两种路径都通过：frame 0/10 各 65,536 字节且不同。

验证：31 个 graphics CTest，30 通过、1 个窗口测试 skip。

M6ap 边界：

- display 合并只覆盖 visible/ikEnabled；VMD 的 rigid/选择器状态未动画化。
- 只验证一个 IK 链 `I`。
- 真实窗口 Present 仍未验证。

### 9.52 M6aq 多 IK 链开关（2026-12-04）

已完成：

- `graphics_api_ik_multi` 对 `miku.pmx` 的 18 条 IK 链同时注入 VMD IK 键：
  - frame 0 全部 disabled；
  - frame 10 全部 enabled。
- 同时移动 IK 目标骨骼；比较：
  - frame 0/10 不同；
  - 同一 frame 10 下 IK 开启/关闭帧不同。
- 多链 display 替换与目标位移的端到端路径通过。

验证：32 个 graphics CTest，31 通过、1 个窗口测试 skip。

M6aq 边界：

- 18 条链一起切换，未逐链验证。
- 目标骨骼也做 FK 位移；同帧 on/off 差异证明 IK 开关有贡献，但未分离每条链。
- 真实窗口 Present 仍未验证。

### 9.53 M6ar 显式 SceneFrame 回读（2026-12-04）

已完成：

- `GraphicsHost::ReadTarget(const SceneFrame&, ...)` 使用 `frame.SceneId()` 选择场景命名空间，不再依赖 `lastScene`。
- `graphics_api_multiscene` 在最后提交场景 B 后，直接回读场景 A 的最终目标；字节与 A 首次回读一致。
- 多场景回读不再需要“先提交目标场景”的隐式顺序。

验证：32 个 graphics CTest，31 通过、1 个窗口测试 skip。

M6ar 边界：

- 回读仍会等待当前最后一个 pending，不会并行收集多个 in-flight 帧。
- 目标句柄本身不携带 scene id，旧 `ReadTarget(handle)` 仍依赖 lastScene。
- 真实窗口 Present 仍未验证。

### 9.54 M6as 多帧 in-flight（2026-12-04）

已完成：

- `GraphicsContext` 从单个 pending 改为 pending 帧列表；`GraphicsHost::SubmitFrame` 允许连续提交不同场景帧。
- `WaitAndCollect` 等待所有 pending token 后统一 `Collect`。
- `graphics_api_multiscene` 增加：
  - 连续提交 A/B（无 fence）；
  - 显式回读 A/B 均成功；
  - 继续验证 scene id 隔离。
- 多场景帧不再需要“提交一帧就立刻回读”才能提交下一帧。

验证：32 个 graphics CTest，31 通过、1 个窗口测试 skip。

M6as 边界：

- `GraphicsFence` 仍只跟踪最后提交帧；前一个 fence 的 `Wait` 在后续提交后会报 `fence_not_pending`。
- 同一 scene 的多个 in-flight 帧未验证；资源版本命名空间仍按 scene 隔离。
- 窗口 Present/swapchain 仍单帧语义。

### 9.55 M6at 每帧 fence 队列（2026-12-04）

已完成：

- `GraphicsRuntime` 维护 `token → CompletionToken` 的 pending fence 表。
- 连续提交 A/B 后：
  - A 的 fence `Wait` 成功；
  - B 的 fence `Wait` 成功；
- 不再出现“前一个 fence 在后续提交后报 fence_not_pending”。

验证：32 个 graphics CTest，31 通过、1 个窗口测试 skip。

M6at 边界：

- 等待任一 fence 仍会等待并收集全部 pending，不是按帧独立收集。
- `IsFenceComplete` 对已收集后的 token 只按 lastCompleted 判断。
- 同一 scene 的多个 in-flight 帧未验证。

### 9.56 M6au 同场景双帧 in-flight（2026-12-04）

已完成：

- 新增 `graphics_api_inflight`：同一 `GraphicsScene` 构建 frame 0/10 两个 `SceneFrame`，连续提交并各自等待 fence，再显式回读两帧。
- 两帧提交、收集、回读均成功；同一 scene 的两个 in-flight 帧不会触发 `retired_resource_version`。
- 这关闭了 M6at 的“同 scene 多 in-flight 未验证”边界。

验证：33 个 graphics CTest，32 通过、1 个窗口测试 skip。

M6au 边界：

- 两帧姿势相同，只验证提交/回读成功，不做像素差异断言。
- 只验证两个 in-flight 帧；更多帧/资源版本压力未测。
- 窗口 Present 仍未验证。

### 9.57 M6av 同场景 in-flight 的资源别名边界（2026-12-04）

探测结果：

- 同场景 frame 0/60 带不同相机连续提交后，显式回读两帧得到**相同字节**。
- 原因不是相机未生效，而是同一 scene 资源命名空间/最终目标被后一帧复用；前帧的 prepared 资源已退役。
- 因此同场景多 in-flight 只能保证提交/收集成功，不能保证各自回读历史像素。

验证：33 个 graphics CTest，32 通过、1 个窗口测试 skip。

M6av 边界：

- 需要 per-frame 资源命名空间（scene id + frame serial）才能保留同场景多帧历史输出。
- 当前测试已恢复为提交/回读成功断言，不伪装像素差异。
- 多场景（不同 scene id）in-flight 仍可区分输出。

### 9.58 M6aw 同场景并发显式拒绝（2026-12-04）

已完成：

- `GraphicsContext` 记录每个 pending 帧的 scene id；同一 scene 已有 pending 时，第二次提交返回 `scene_frame_already_pending`（9.61 起由 per-frame render scene 取代）。
- 不再允许同场景并发提交后静默覆盖最终目标。
- `graphics_api_inflight` 改为：
  - 首次提交成功；
  - 同场景第二次提交被拒绝；
  - 等待/回读第一帧后，再提交第二帧成功。
- 不同 scene 的 A/B 并发仍由 `graphics_api_multiscene` 覆盖。

验证：33 个 graphics CTest，32 通过、1 个窗口测试 skip。

M6aw 边界：

- 若要同场景真正并发并保留历史像素，仍需要 per-frame 资源命名空间。
- 拒绝发生在提交阶段，不是异步错误。
- 窗口 Present 仍未验证。

### 9.59 M6ax PMM FPS 上限入口（2026-12-04）

已完成：

- 新增 `GraphicsScene::SetFpsLimit`，明确语义是 PMM FPS 上限（30/60/1000），不是帧范围。
- PMM 场景设置 60 成功；45 返回 `scene_fps_limit_invalid`。
- 独立模型场景返回 `scene_fps_limit_requires_pmm`。
- 之前误命名为 `SetFrameLimit` 的尝试已移除，避免把 FPS 当帧范围。

验证：33 个 graphics CTest，32 通过、1 个窗口测试 skip。

M6ax 边界：

- 只暴露 FPS 上限，不暴露播放区间/循环设置。
- 独立模型场景没有 session FPS 概念。
- 窗口 Present 仍未验证。

### 9.61 M6az per-frame 资源命名空间（2026-12-04）

已完成：

- `SceneFrame` 现在同时携带：
  - 逻辑 `SceneId`（`GraphicsScene` 生命周期/卸载）；
  - 内部 `renderScene`（每次 `Build` 唯一，用作 SceneRenderer 资源命名空间）。
- `GraphicsHost::SubmitFrame`/`ReadTarget(SceneFrame)` 使用 renderScene；`GraphicsRuntime` 维护 logical→render scene 集合。
- `GraphicsHost::UnloadScene(logical)` 卸载该逻辑场景的全部帧资源；`GraphicsScene` 析构同样按组卸载。
- `graphics_api_inflight` 恢复为同场景两帧并发提交，并断言不同相机下两帧回读不同。
- 同场景静默别名问题关闭。

验证：33 个 graphics CTest，32 通过、1 个窗口测试 skip。

M6az 边界：

- 每帧独立资源命名空间会增加 SceneRenderer 资源/内存；当前靠逻辑场景卸载回收。
- render scene id 只用于内部，不暴露为公共 API。
- 同场景更多帧的资源压力未测；窗口 Present 仍未验证。

### 9.62 M6ba 同场景四帧与组卸载（2026-12-04）

已完成：

- `graphics_api_inflight` 扩到同场景 4 帧（0/20/40/60）：
  - 4 个 `SceneFrame` 并发提交；
  - 4 个 fence 完成；
  - 相机存在时相邻帧回读字节均不同；
  - `UnloadScene(logical)` 后回读返回 `read_target_failed`。
- per-frame render scene 的资源回收通过逻辑 scene 组卸载验证。

验证：33 个 graphics CTest，32 通过、1 个窗口测试 skip。

M6ba 边界：

- 4 帧规模不代表长期运行的内存稳定性。
- 每个未卸载帧保留独立 SceneRenderer 资源。
- 窗口 Present 仍未验证。

### 9.63 M6bb 单帧显式释放（2026-12-04）

已完成：

- 新增 `GraphicsHost::ReleaseFrame(frame)`：
  - 等待 pending；
  - 卸载该帧的 render scene；
  - 从逻辑 scene 的帧集合移除；
  - 不影响同逻辑场景的其他帧。
- `graphics_api_inflight` 释放第 2–4 帧后，回读第 2 帧返回 `read_target_failed`；随后组卸载剩余帧成功。

验证：33 个 graphics CTest，32 通过、1 个窗口测试 skip。

M6bb 边界：

- 释放后该帧资源不可再回读；没有隐式引用计数。
- 应用仍需在帧不再使用时显式调用。
- 窗口 Present 仍未验证。

### 9.64 M6bc SceneFrame 析构自动释放（2026-12-04）

已完成：

- `SceneFrame` 析构时，若存在活动 runtime，自动卸载自己的 render scene，并从逻辑 scene 帧集合移除。
- `ReleaseFrame` 后析构幂等；再次卸载失败被忽略。
- 新增 `graphics_api_frame_lifetime`：提交/回读后销毁唯一帧，旧目标回读返回 `read_target_failed`。
- 长序列不再必须显式 `ReleaseFrame` 才能回收单帧资源。

验证：34 个 graphics CTest，33 通过、1 个窗口测试 skip。

M6bc 边界：

- 析构只清理当前活动宿主；帧晚于 host 销毁时无法卸载，但不会崩溃。
- `SceneFrame` 仍不可拷贝，没有共享引用计数。
- 窗口 Present 仍未验证。

### 9.65 M6bd 长序列帧生命周期（2026-12-04）

已完成：

- 新增 `graphics_api_stress`：同一场景连续 12 帧：
  - Seek；
  - Build；
  - Submit；
  - fence Wait；
  - ReadTarget；
  - `SceneFrame` 析构自动释放。
- 12 帧全部成功；没有资源版本/卸载错误。

验证：35 个 graphics CTest，34 通过、1 个窗口测试 skip。

M6bd 边界：

- 12 帧不是长期运行/内存泄漏证明。
- 没有 RSS/句柄统计；只验证生命周期无错误。
- 窗口 Present 仍未验证。

### 9.66 M6be 帧资源登记泄漏检查（2026-12-04）

已完成：

- `graphics_api_stress` 在 12 帧全部析构后检查内部 runtime 的 `sceneFrames`：
  - 必须为空；
  - 没有逻辑 scene→render scene 登记残留。
- 这补上了“生命周期无错误”之外的资源登记泄漏断言。

验证：35 个 graphics CTest，34 通过、1 个窗口测试 skip。

M6be 边界：

- 只检查 CPU 侧登记表，不检查 GPU 显存/RSS/句柄。
- 未覆盖异常路径下的登记清理。
- 窗口 Present 仍未验证。

### 9.67 M6bg 压力测试 RSS 观测（2026-12-04）

已完成：

- `graphics_api_stress` 在 12 帧前后读取 `/proc/self/statm`。
- 本机 12 帧后 RSS 增长 **12,808 KiB**；断言增长小于 128 MiB。
- 非 Linux/无 `/proc` 时自动跳过 RSS 断言。

验证：35 个 graphics CTest，34 通过、1 个窗口测试 skip。

M6bg 边界：

- RSS 是粗粒度观测，未覆盖 GPU 显存/句柄。
- 128 MiB 阈值只能抓明显泄漏，不能证明无泄漏。
- 窗口 Present 仍未验证。

### 9.68 M6bi Host 带 pending 销毁（2026-12-04）

已完成：

- 新增 `graphics_api_teardown`：
  - 提交一帧但**不等待**；
  - 直接销毁 `GraphicsHost`；
  - 随后创建新 host 并读取 `SystemInfo`。
- 带 pending 的 host 销毁不崩溃，新 host 能正常初始化。

验证：36 个 graphics CTest，35 通过、1 个窗口测试 skip。

M6bi 边界：

- 只验证不崩溃/可重启，不断言旧帧资源立即回收。
- 没有 GPU 显存/句柄泄漏断言。
- 窗口 Present 仍未验证。

### 9.69 M6bj 帧诊断计数（2026-12-04）

已完成：

- 新增公共诊断：
  - `GraphicsHost::LiveFrameCount()`：已提交未释放的 render scene 数；
  - `GraphicsHost::PendingFrameCount()`：已提交未收集的帧数。
- `graphics_api_inflight` 断言 4 帧提交后 Live/Pending 均为 4，释放后 Live=1，组卸载后 Live=0。
- `graphics_api_stress` 断言收尾 Live/Pending 均为 0。

验证：36 个 graphics CTest，35 通过、1 个窗口测试 skip。

M6bj 边界：

- 计数只反映宿主登记，不代表 GPU 显存/句柄。
- 未收集帧的计数会包含已完成但未 Collect 的 token。
- 窗口 Present 仍未验证。

### 9.71 M6bl 手动相机（2026-12-04）

已完成：

- 新增公共 `GraphicsCamera` 与 `GraphicsScene::SetCamera`：
  - position/rotation/distance/fov/perspective；
  - 影响后续 `Build`；
  - 已加载相机 VMD 在后续 `Seek` 时仍覆盖手动相机。
- `graphics_api_camera_manual`：默认相机与手动相机帧各 36,864 字节且不同；非法 fov 返回 `graphics_camera_invalid`。

验证：37 个 graphics CTest，36 通过、1 个窗口测试 skip。

M6bl 边界：

- 手动相机没有插值/目标跟踪；VMD 仍优先。
- 只验证单帧差异，未验证多帧手动相机动画。
- 窗口 Present 仍未验证。

### 9.73 M6bn 手动相机关键帧（2026-12-04）

已完成：

- 新增 `GraphicsScene::SetCameraKey(frame, camera)`：
  - 手动相机关键帧；
  - `Seek` 时按帧线性插值 position/rotation/distance/fov；
  - 相机 VMD 仍优先。
- `FrameCount` 纳入手动相机最大帧。
- 新增 `graphics_api_camera_keys`：frame 0/30 两帧 36,864 字节且不同；非法相机键返回 `graphics_camera_invalid`。

验证：38 个 graphics CTest，37 通过、1 个窗口测试 skip。

M6bn 边界：

- 线性插值，不是 VMD/Bezier 相机插值。
- 只验证两个关键帧。
- 窗口 Present 仍未验证。

### 9.74 M6bo 相机关键帧中点（2026-12-04）

已完成：

- `graphics_api_camera_keys` 增加 frame 15 中点：
  - frame 0/15/30 三帧两两不同；
  - 三帧均 36,864 字节。
- 证明手动相机关键帧不是只在端点跳变，中间帧按线性插值生效。

验证：38 个 graphics CTest，37 通过、1 个窗口测试 skip。

M6bo 边界：

- 仍只验证线性插值，不含 Bezier/缓动。
- 只验证一个相机通道组合。
- 窗口 Present 仍未验证。

### 9.75 M6bp 固定相机清除关键帧（2026-12-04）

已完成：

- `SetCamera` 现在清除已有手动相机关键帧，固定相机不会再被旧 key 在后续 `Seek` 覆盖。
- `graphics_api_camera_keys` 增加：
  - `SetCamera(a)` 后 frame 0/30 输出相同；
  - 与关键帧 b 在 frame 30 的输出不同。
- 手动相机固定/关键帧语义明确。

验证：38 个 graphics CTest，37 通过、1 个窗口测试 skip。

M6bp 边界：

- 固定相机清除 key 后不可恢复，除非重新设置。
- 相机 VMD 仍优先于手动相机。
- 窗口 Present 仍未验证。

### 9.76 M6bq 手动相机 Bezier 曲线（2026-12-04）

已完成：

- `GraphicsCamera` 增加 `interpolation`（x1,x2,y1,y2，全 0 为线性）。
- 手动相机关键帧插值使用逐通道 `Ease`。
- `graphics_api_camera_keys` 在 frame 15 比较：
  - 线性关键帧；
  - 带 `{0,0,127,127}` 曲线的关键帧；
  - 两帧字节不同。

验证：38 个 graphics CTest，37 通过、1 个窗口测试 skip。

M6bq 边界：

- 所有通道共用同一条手动相机曲线；VMD 是逐通道独立曲线。
- 只验证一个曲线形状。
- 窗口 Present 仍未验证。

### 9.77 M6br 逐通道手动相机曲线（2026-12-04）

已完成：

- `GraphicsCamera.interpolation` 改为 6 条通道：
  - position xyz；
  - rotation；
  - distance；
  - fov。
- 手动相机 Seek 按通道分别 `Ease`。
- `graphics_api_camera_keys` 在 position 通道应用 `{0,0,127,127}`，frame 15 与线性帧不同。

验证：38 个 graphics CTest，37 通过、1 个窗口测试 skip。

M6br 边界：

- 只验证 position 通道；rotation/distance/fov 曲线未单独断言。
- 曲线形状仍单一。
- 窗口 Present 仍未验证。

### 9.78 M6bs fov 通道曲线（2026-12-04）

已完成：

- `graphics_api_camera_keys` 增加 fov 曲线用例：
  - b.fov=90；
  - frame 15 线性 fov 与 `{0,0,127,127}` 曲线 fov；
  - 两帧字节不同。
- position 与 fov 两条通道现在都有曲线断言。

验证：38 个 graphics CTest，37 通过、1 个窗口测试 skip。

M6bs 边界：

- rotation/distance 通道曲线仍未单独断言。
- 窗口 Present 仍未验证。

### 9.79 M6bu distance 通道曲线（2026-12-04）

已完成：

- `graphics_api_camera_keys` 增加 distance 曲线用例：
  - b.distance=-90；
  - frame 15 线性与 `{0,0,127,127}` 曲线；
  - 两帧字节不同。
- position/fov/distance 三条通道都有曲线断言。

验证：38 个 graphics CTest，37 通过、1 个窗口测试 skip。

M6bu 边界：

- rotation 通道曲线仍未单独断言。
- 窗口 Present 仍未验证。

### 9.80 M6bw rotation 通道曲线（2026-12-04）

已完成：

- `graphics_api_camera_keys` 增加 rotation 曲线用例：
  - b.rotation={0,0.6,0}；
  - frame 15 线性与 `{0,0,127,127}` 曲线；
  - 两帧字节不同。
- 手动相机的 position/fov/distance/rotation 四条通道现在都有曲线断言。

验证：38 个 graphics CTest，37 通过、1 个窗口测试 skip。

M6bw 边界：

- 只验证单轴 rotation 曲线。
- 窗口 Present 仍未验证。

### 9.82 M6by 相机关键帧删除（2026-12-04）

已完成：

- 新增 `GraphicsScene::RemoveCameraKey(frame)`。
- 删除不存在的 key 返回 `camera_key_not_found`。
- `graphics_api_camera_keys` 删除 frame 30 后，Seek 30 回退到剩余 key，输出不再等于原 key30 帧。

PMM v1 探测：

- `bound-v1` 因 accessory source 未接入公共场景层加载失败；
- `ik-v1` 在 Build 阶段返回 `v1_camera_parent_requires_explicit_import`；
- v1 路径未纳入通过用例，保留为后续兼容项。

验证：38 个 graphics CTest，37 通过、1 个窗口测试 skip。

M6by 边界：

- 删除 key 后相机设置状态不自动重算，直到下一次 Seek。
- PMM v1 camera parent import 仍未实现。
- 窗口 Present 仍未验证。

### 9.83 M6bz PMM accessory 资源（2026-12-04）

已完成：

- PMM 分支把 session accessory 路径转成 `SceneRenderSources.accessories`；
- 读取 accessory 文件，`AccessoryResource::Parse` 后 `SceneRuntime::AttachAccessory`；
- 新增 `graphics_api_pmm_accessory`：`bound-v2.pmm` + `articulated.pmd` + `bound.x`，128×128 回读 65,536 字节。
- `accessory_source_missing` 不再阻断带 accessory 的 PMM 场景。

验证：39 个 graphics CTest，38 通过、1 个窗口测试 skip。

M6bz 边界：

- 只验证 accessory 静态加载/渲染，未验证 accessory 动画轨道。
- 路径相对 PMM 文件目录解析；跨目录资源未覆盖。
- PMM v1 camera parent import 仍未实现。

### 9.84 M6ca Accessory 动画（2026-12-04）

已完成：

- `graphics_api_pmm_accessory` 扩到 frame 0/10：
  - fixture accessory 在 frame 10 有姿态键；
  - 两帧 65,536 字节且不同。
- accessory 的加载、姿态求值与渲染路径完成逐帧验证。

验证：39 个 graphics CTest，38 通过、1 个窗口测试 skip。

M6ca 边界：

- 只验证 fixture 的平移/姿态键，不覆盖材质/透明度动画。
- PMM v1 camera parent import 仍未实现。
- 窗口 Present 仍未验证。

### 9.85 M6cb PMM v1 基础场景（2026-12-04）

已完成：

- `SceneFrameProducer` 对 PMM v1 的默认 `parentModel=0` 做归一化：
  - 没有 `v1CameraParents` 表时视为无父骨骼；
  - 不再误报 `v1_camera_parent_requires_explicit_import`。
- 新增 `graphics_api_pmm_v1`：`ik-v1.pmm` + `articulated.pmd` 经公共场景层渲染，128×128 回读 65,536 字节。
- 显式 v1 相机父表仍走专用 import 路径，不被静默跳过。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cb 边界：

- 只覆盖无显式相机父表的 v1 场景。
- v1 camera parent import 本身仍未实现。
- 窗口 Present 仍未验证。

### 9.87 M6cd PMM v1 camera parent import（2026-12-04）

已完成：

- `SceneSession::ConvertV1CameraParents` 把 v1 侧表转换到 camera key 的 `parentModel/parentBone`，再清空侧表。
- `GraphicsScene` 在 PMM v1 载入后、runtime 载入前执行转换。
- `SceneFrameProducer` 只在 v1 侧表仍非空时拒绝，不再误伤已转换场景。
- `graphics_api_pmm_v1` 改用 `bound-v1.pmm`（含相机父表 + accessory），128×128 回读 65,536 字节。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cd 边界：

- 只验证 `bound-v1` 首帧；未做相机父骨骼逐帧 A/B。
- v1 侧表转换是 session 内修改，没有独立公共 import API。
- 窗口 Present 仍未验证。

### 9.88 M6ce PMM v1 逐帧 A/B（2026-12-04）

已完成：

- `graphics_api_pmm_v1` 扩到 frame 0/10：
  - 相机父表 + accessory 场景；
  - 两帧 65,536 字节且不同。
- v1 相机父骨骼路径不再只验证静态首帧。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6ce 边界：

- 差异同时包含模型/accessory/相机父骨骼，未单独归因。
- v1 侧表转换仍是 session 内修改。
- 窗口 Present 仍未验证。

### 9.89 M6cf v1 相机父骨骼独立断言（2026-12-04）

已完成：

- `graphics_api_pmm_v1` 读取 runtime session 的 `Pose().camera.parentModel/parentBone`；
- 断言 parentModel ≥ 0；
- 比较父骨骼 frame 0/10 世界位置，差值 > 1e-5。
- 相机父骨骼不再只是“画面有差异”的间接证据。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cf 边界：

- 只验证父骨骼自身移动，未验证相机矩阵最终朝向/位置。
- 只覆盖 `bound-v1` 一个绑定。
- 窗口 Present 仍未验证。

### 9.90 M6cg 相机 VMD 优先级（2026-12-04）

已完成：

- `graphics_api_camera` 在相机 VMD 场景中：
  - 设置手动 key；
  - 设置固定相机；
  - 再 Seek 0/60。
- 回读与纯 VMD 帧字节一致，证明相机 VMD 仍优先。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cg 边界：

- 只验证相机 VMD 对 position 的影响，未逐字段比较。
- 窗口 Present 仍未验证。

### 9.91 M6ch 帧级错误路径（2026-12-04）

已完成：

- `GraphicsHost` 空 `SceneFrame`：
  - `ReadTarget(frame)` → `empty_scene_frame`；
  - `ReleaseFrame(frame)` → `empty_scene_frame`。
- 未知逻辑 scene 卸载 → `scene_not_loaded`。
- 错误路径进入 `graphics_api_errors`。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6ch 边界：

- 只覆盖空帧/未知 scene，未覆盖设备丢失等异步错误。
- 窗口 Present 仍未验证。

### 9.92 M6ci v1 相机最终矩阵（2026-12-04）

已完成：

- `graphics_api_pmm_v1` 调用 `SceneViewInputs` 取得最终 CPU world 变换；
- 比较 frame 0/10 的 16 个矩阵元素，至少一个差值 > 1e-5。
- 相机父骨骼不再只验证骨骼位置，还验证最终相机矩阵变化。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6ci 边界：

- 只验证 world 变换变化，未逐元素对照预期朝向。
- 只覆盖 `bound-v1`。
- 窗口 Present 仍未验证。

### 9.93 M6cj 场景输入错误路径（2026-12-04）

已完成：

- `graphics_api_errors` 增加：
  - 缺失 PMM → `graphics_scene_pmm_open_failed`；
  - 非法 PMM → `graphics_scene_pmm_parse_failed`；
  - 缺失相机 VMD → `graphics_scene_camera_open_failed`；
  - 缺失模型 VMD → `graphics_scene_motion_open_failed`。
- CTest 环境补 `MDS_TEST_MODEL`/`MDS_TEST_ASSETS`。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cj 边界：

- 未覆盖 PMM v1 布局错误、accessory 缺失等更深错误。
- 窗口 Present 仍未验证。

### 9.94 M6ck PMM 相机字段断言（2026-12-04）

已完成：

- `graphics_api_pmm` 相机子用例读取 `session->Pose().camera`；
- 与 `EvaluateVmdCamera` 的 frame 0/60 期望逐字段比较：
  - position；
  - rotation；
  - distance；
  - fov。
- 容差 1e-3；像素 A/B 之外增加字段级验证。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6ck 边界：

- 只比较 0/60 两个相机帧。
- perspective/parent 字段未断言。
- 窗口 Present 仍未验证。

### 9.95 M6cl 相机 perspective 字段（2026-12-04）

已完成：

- PMM 相机 frame 0/60 字段断言增加 `perspective`。
- position/rotation/distance/fov/perspective 现在都参与对照。
- parentModel/parentBone 留作后续。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cl 边界：

- 只比较 0/60 两个帧。
- parent 字段仍未断言。
- 窗口 Present 仍未验证。

### 9.96 M6cn Accessory 缺失错误（2026-12-04）

已完成：

- `graphics_api_pmm_accessory` 在首个场景加载后删除 `bound.x`；
- 再次 `GraphicsScene::Load` 返回 `accessory_source_missing`。
- accessory 路径缺失不再表现为渲染阶段空帧。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cn 边界：

- 只覆盖文件缺失，不覆盖文件内容非法。
- 窗口 Present 仍未验证。

### 9.97 M6co Accessory 内容非法（2026-12-04）

已完成：

- `graphics_api_pmm_accessory` 在缺失用例后写入非 X accessory 内容；
- `GraphicsScene::Load` 返回非空解析错误，且不是 `accessory_source_missing`。
- accessory 文件缺失/内容非法现在都有明确失败路径。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6co 边界：

- 只断言 reason 非空，不固定具体解析文案。
- 窗口 Present 仍未验证。

### 9.98 M6cp v1 相机父字段对照（2026-12-04）

已完成：

- `graphics_api_pmm_v1` 将 `Pose().camera.parentModel/parentBone` 与转换后的 camera key 对照；
- 两者完全一致；
- 不再只验证 parentModel ≥ 0。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cp 边界：

- 只对照 frame 0 的 dense key。
- 窗口 Present 仍未验证。

### 9.99 M6cq v1 sparse camera key 父字段（2026-12-04）

已完成：

- `graphics_api_pmm_v1` 遍历 `cameraKeys.sparse`：
  - Seek 到每个 key 帧；
  - 对比 `Pose().camera.parentModel/parentBone` 与 key 值；
  - 全部一致。
- 再 Seek 0 继续既有父骨骼/矩阵/像素验证。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cq 边界：

- fixture 的 sparse key 数量有限。
- 窗口 Present 仍未验证。

### 9.100 M6cr PMM v1 帧范围边界（2026-12-04）

已完成：

- `graphics_api_pmm_v1` 增加 `Seek(FrameCount())`：
  - 返回 `graphics_scene_frame_out_of_range`；
  - 不改变已加载状态；
- 再 Seek 10 继续正常渲染。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cr 边界：

- 只验证 v1 的 FrameCount 边界。
- 窗口 Present 仍未验证。

### 9.101 M6cs 单相机 key 边界（2026-12-04）

已完成：

- 新增 `graphics_api_camera_key_single`：
  - 只设置 frame 10 一个 camera key；
  - `FrameCount()==11`；
  - Seek(11) 返回 `graphics_scene_frame_out_of_range`；
  - Seek 0/10 都能正常出帧。
- 单 key 场景的边界行为固定；像素一致性不作为断言（不同帧仍有运行时状态差异）。

验证：41 个 graphics CTest，40 通过、1 个窗口测试 skip。

M6cs 边界：

- 未断言单 key 前后像素相同。
- 窗口 Present 仍未验证。

### 9.102 M6ct 当前相机读取（2026-12-04）

已完成：

- 新增 `GraphicsScene::CurrentCamera(GraphicsCamera&)`：
  - 返回当前帧有效手动/相机覆盖字段；
  - 无相机覆盖时返回 false。
- `graphics_api_camera_key_single` 用该 API 验证 frame 0/10 都等于单 key 相机字段。
- 单 key 夹取不再只能靠像素间接推断。

验证：41 个 graphics CTest，40 通过、1 个窗口测试 skip。

M6ct 边界：

- 只返回手动/覆盖相机，不返回 session 默认相机。
- 窗口 Present 仍未验证。

### 9.103 M6cu 默认 session 相机读取（2026-12-04）

已完成：

- `CurrentCamera` 在无手动/覆盖相机时回退到 `Session()->Pose().camera`。
- `graphics_api_pmm_v1` 对照 `CurrentCamera` 与 `Pose().camera` 的 position/rotation/distance/fov/perspective，容差 1e-4。
- 相机 getter 不再只服务手动相机。

验证：41 个 graphics CTest，40 通过、1 个窗口测试 skip。

M6cu 边界：

- parentModel/parentBone 未加入 `GraphicsCamera`。
- 一次全量运行出现 `graphics_api_model_ab` 瞬时失败，单独重跑与全量重跑均通过；两个 Vulkan device 并发 A/B 仍有偶发风险。
- 窗口 Present 仍未验证。

### 9.104 M6cv Model A/B 设备串行化（2026-12-04）

已完成：

- `graphics_api_model_ab` 不再同时持有公共 host 与 native Vulkan device：
  - 先 native 渲染/回读；
  - 销毁 native device；
  - 再创建公共 host 渲染/回读；
  - 最后比较字节。
- 全量 graphics 套件连续运行两次均通过，双 device 并发 A/B 偶发风险下降。

验证：41 个 graphics CTest，40 通过、1 个窗口测试 skip。

M6cv 边界：

- 串行化减少并发，不证明所有 A/B 测试都稳定。
- 窗口 Present 仍未验证。

### 9.105 M6cw 双场景交替压力（2026-12-04）

已完成：

- 新增 `graphics_api_multiscene_stress`：
  - 两个 GraphicsScene 轮流 Seek/Build/Submit/Read；
  - 每场景 6 帧；
  - 帧对象每轮析构自动释放。
- 收尾断言 LiveFrameCount/PendingFrameCount 为 0，runtime sceneFrames 为空。

验证：42 个 graphics CTest，41 通过、1 个窗口测试 skip。

M6cw 边界：

- 12 帧总量仍不是长期/显存压力测试。
- 窗口 Present 仍未验证。

### 9.106 M6cx 双场景内存统计（2026-12-04）

已完成：

- `graphics_api_multiscene_stress` 收尾读取 `MemoryStats`；
- 断言 `peakAllocatedBytes > 0`；
- 本机双场景 12 帧 peak 92,443 KiB。
- 交替场景与单场景压力共用同一 Vulkan 分配统计路径。

验证：42 个 graphics CTest，41 通过、1 个窗口测试 skip。

M6cx 边界：

- 只读峰值，未按场景/资源归因。
- 窗口 Present 仍未验证。

### 9.107 M6cy 双场景不同相机（2026-12-04）

已完成：

- `graphics_api_multiscene_stress` 两个场景分别设置不同手动相机：
  - A position x=0；
  - B position x=-10；
  - key 0/50，支持 6 个采样帧。
- 每帧断言两场景回读字节不同，证明 scene 资源/输出没有串扰。

验证：42 个 graphics CTest，41 通过、1 个窗口测试 skip。

M6cy 边界：

- 只验证同一模型不同相机，不是不同模型内容。
- 窗口 Present 仍未验证。

### 9.108 M6cz Graphics 统计计数（2026-12-04）

已完成：

- `graphics_api_inflight` 在 4 帧提交前后读取 `Graphics::Stats()`；
- 断言 `executions` 至少增加 4。
- 公共统计与宿主帧提交路径一致。

验证：42 个 graphics CTest，41 通过、1 个窗口测试 skip。

M6cz 边界：

- 只验证 executions，不验证 compiledPasses/commandsRecorded。
- 窗口 Present 仍未验证。

### 9.109 M6da compiledPasses 统计（2026-12-04）

已完成：

- `GraphicsHost::SubmitFrame` 累计 `stats.compiledPasses += frame.passes.size()`；
- `graphics_api_inflight` 断言 4 帧后 `compiledPasses` 至少增加 4。
- 模型帧路径的 pass 统计与 command buffer 路径不再割裂。

验证：42 个 graphics CTest，41 通过、1 个窗口测试 skip。

M6da 边界：

- commandsRecorded 仍只统计 command buffer。
- 窗口 Present 仍未验证。

### 9.110 M6db 相机父字段读取（2026-12-04）

已完成：

- `GraphicsCamera` 增加 `parentModel/parentBone`；
- `CurrentCamera` 从 session/manual 相机回填这两个字段；
- `SetCamera`/`SetCameraKey` 对显式 parent >= 0 返回 `graphics_camera_parent_not_supported`。
- `graphics_api_pmm_v1` 对照 CurrentCamera 的 parent 字段与 `Pose().camera`。

验证：42 个 graphics CTest，41 通过、1 个窗口测试 skip。

M6db 边界：

- 父字段目前只读，不能通过公共 API 设置/编辑。
- 窗口 Present 仍未验证。

### 9.111 M6dc 相机父覆盖拒绝（2026-12-04）

已完成：

- `SetCamera` 与 `SetCameraKey` 统一走 `ValidateCamera`；
- 显式 `parentModel/parentBone` 在 9.112 起改为支持，不再拒绝。

验证：42 个 graphics CTest，41 通过、1 个窗口测试 skip。

M6dc 边界：

- 相机父骨骼编辑仍未实现。
- 窗口 Present 仍未验证。

### 9.112 M6dd 手动相机父骨骼（2026-12-04）

已完成：

- `GraphicsCamera.parentModel/parentBone` 可由 `SetCamera`/`SetCameraKey` 设置。
- `SceneFrameProducer::Camera` 覆盖路径：
  - `DocumentBoneIndex` + `BoneAttachment` 取父骨骼变换；
  - 平移作为相机 focus；
  - 父骨骼旋转与相机 rotation 组合为最终 world。
- `graphics_api_camera_manual` 设置 parent 0/0 后：
  - `CurrentCamera` 回读 parent 字段；
  - 场景继续出帧。
- 手动相机父骨骼编辑不再是只读。

验证：42 个 graphics CTest，41 通过、1 个窗口测试 skip。

M6dd 边界：

- 只验证父骨骼相机可设置/出帧，未做父骨骼运动逐帧断言。
- 窗口 Present 仍未验证。

### 9.113 M6de 手动父相机逐帧（2026-12-04）

已完成：

- 新增 `graphics_api_camera_parent`：
  - 父骨骼合成动作 frame 0/30；
  - 手动相机 parentModel/parentBone = 0/0；
  - 两帧 36,864 字节且不同。
- 手动相机父骨骼路径完成逐帧验证。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6de 边界：

- 差异同时包含父骨骼带动模型与相机，未完全隔离。
- 窗口 Present 仍未验证。

### 9.114 M6df 父相机差异隔离（2026-12-04）

已完成：

- `graphics_api_camera_parent` 额外加载一个相同模型动作、但相机 **无父骨骼** 的场景；
- 比较父相机场与普通相机场的 frame 0/30：
  - 两帧均字节不同；
- 模型动作相同，差异归因到相机父骨骼路径。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6df 边界：

- 仍受同一模型动作影响，未做纯静态模型+仅动父骨骼。
- 窗口 Present 仍未验证。

### 9.115 M6dg commandsRecorded 统计（2026-12-04）

已完成：

- `graphics_api_errors` 在执行有效 CommandBuffer 后读取 `Graphics::Stats()`；
- 断言 `commandsRecorded` 增加。
- command buffer 路径的记录统计与 frame 路径的 pass 统计均有断言。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dg 边界：

- 未验证 commandsRecorded 的精确命令数。
- 窗口 Present 仍未验证。

### 9.116 M6dh 相机 key 删除后的帧范围（2026-12-04）

已完成：

- `RemoveCameraKey` 删除最高 key 后重算 `FrameCount`：
  - 从 31 回退到 1；
  - 删除后 Seek 30 返回越界。
- `SetCamera` 清除所有手动 key 后 `FrameCount` 回到基础值 0；
  - 0 表示无手动范围约束；
  - Seek 30 仍允许，由 runtime 决定。
- 修复了“删除 key 但 FrameCount 不回收”的 bug。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dh 边界：

- FrameCount=0 的“无约束”语义需要调用方理解。
- 窗口 Present 仍未验证。

### 9.117 M6di HasFrameRange（2026-12-04）

已完成：

- 新增 `GraphicsScene::HasFrameRange()`：
  - `FrameCount()==0` 时 false；
  - 有 VMD/手动 key 范围时 true。
- `graphics_api_camera_keys` 在关键帧存在时断言 true，固定相机清除后断言 false。
- “0 = 无约束”不再只靠注释解释。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6di 边界：

- HasFrameRange 只描述公共已知范围，不包含 PMM 播放裁剪。
- 窗口 Present 仍未验证。

### 9.118 M6dj PMM 播放裁剪范围（2026-12-04）

已完成：

- 新增 `GraphicsScene::PlaybackRange(start,end)`：
  - 读取 PMM `timeline.playStartFrame/playStopFrame`；
  - 独立模型或非法区间返回 false。
- `graphics_api_pmm` 增加范围有效性断言。
- HasFrameRange 之外，公共层可读取 PMM 播放裁剪。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dj 边界：

- 只读，不支持设置播放裁剪。
- 窗口 Present 仍未验证。

### 9.119 M6dk 设置播放裁剪（2026-12-04）

已完成：

- 新增 `GraphicsScene::SetPlaybackRange(start,end)`：
  - 写入 PMM timeline 的 playStart/playStop；
  - `start > end` 返回 `playback_range_invalid`；
  - 读回 `PlaybackRange` 一致。
- `SceneRuntime` 增加可变 `Session()` 重载，支持场景内时间轴编辑。
- `graphics_api_pmm` 覆盖 2/5 设置与 6/5 非法设置。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dk 边界：

- 设置只影响 PMM timeline 字段，尚未改变播放器/Sek 行为。
- 窗口 Present 仍未验证。

### 9.120 M6dl 播放裁剪约束 Seek（2026-12-04）

已完成：

- `SetPlaybackRange` 成功后设置 `playbackRangeSet`；
- `Seek` 在显式裁剪生效时拒绝区间外帧：
  - 设置 2/5 后 Seek 1/6 返回 `graphics_scene_frame_out_of_range`；
  - Seek 2/5 允许。
- 未显式设置裁剪的 PMM 场景不受 timeline 默认值影响。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dl 边界：

- 裁剪只在 Seek 层生效，未接入 Playback 自动推进。
- 窗口 Present 仍未验证。

### 9.121 M6dm Advance 自动推进（2026-12-04）

已完成：

- 新增 `GraphicsScene::Advance()`：
  - 有显式播放裁剪时推进到 `end` 为止；
  - 到末尾返回 `playback_end_reached`；
  - 无裁剪时遵守 `FrameCount` 上界。
- `graphics_api_pmm` 覆盖 2→3→4→5，再推进返回 `playback_end_reached` 且停在 5。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dm 边界：

- 只支持单帧推进，不含定时器/循环模式。
- 窗口 Present 仍未验证。

### 9.122 M6dn 播放循环（2026-12-04）

已完成：

- 新增 `SetPlaybackLoop(bool)` / `PlaybackLoop()`；
- `Advance` 到显式裁剪末尾时：
  - loop=true 回 Seek start；
  - loop=false 返回 `playback_end_reached`。
- `graphics_api_pmm` 覆盖 5→2 回绕。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dn 边界：

- 只做单步循环，不含定时器/帧率调度。
- 窗口 Present 仍未验证。

### 9.123 M6do 无裁剪 Advance 上界（2026-12-04）

已完成：

- `graphics_api_camera_key_single` 在单 key 场景末尾调用 Advance；
- 返回 `graphics_scene_frame_out_of_range`；
- loop 未开启时不回绕。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6do 边界：

- 只覆盖单 key 的 FrameCount 上界。
- 窗口 Present 仍未验证。

### 9.124 M6dp 无裁剪循环（2026-12-04）

已完成：

- `Advance` 在无显式播放裁剪、到 FrameCount 末尾时：
  - loop=true 回绕 Seek 0；
  - loop=false 返回 `graphics_scene_frame_out_of_range`。
- `graphics_api_camera_key_single` 覆盖末尾 10→0 回绕。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dp 边界：

- 回绕固定到 0，不支持非零起始帧。
- 窗口 Present 仍未验证。

### 9.125 M6dq 回绕后构建（2026-12-04）

已完成：

- `graphics_api_camera_key_single` 在 loop 回绕到 0 后继续：
  - Build；
  - Submit/Read。
- 回绕后的帧仍能正常出图（36,864 字节）。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dq 边界：

- 只验证回绕当前位置，不验证长时间循环序列。
- 窗口 Present 仍未验证。

### 9.126 M6dr 长时间循环序列（2026-12-04）

已完成：

- `graphics_api_camera_key_single` loop=true 连续 20 次：
  - Advance；
  - 当前帧保持在 0..10；
  - Build 成功。
- 循环不再只验证一次回绕。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dr 边界：

- 20 次仍是短序列，未覆盖数小时播放。
- 窗口 Present 仍未验证。

### 9.127 M6ds AdvanceTime（2026-12-04）

已完成：

- 新增 `GraphicsScene::AdvanceTime(seconds)`：
  - 用 PMM `view.fpsLimit` 换算整数帧；
  - 非 PMM 默认 60；
  - 负数/NaN 返回 `playback_time_invalid`；
  - 不足一帧返回 `playback_time_too_short`。
- `graphics_api_pmm` 设置 30 FPS 后 `AdvanceTime(2/30)` 推进 2 帧（2→4）。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ds 边界：

- 不保留亚帧余数，调用方需自行累计。
- 窗口 Present 仍未验证。

### 9.128 M6dt 亚帧余数累计（2026-12-04）

已完成：

- `AdvanceTime` 保留 `playbackAccumulator`：
  - 两次 `0.5/30` 秒第一次返回 `playback_time_too_short`，第二次推进 1 帧；
- 不足一帧的时间不再丢失。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dt 边界：

- 外部 Seek 不清空余数；调用方需注意混合 Seek/AdvanceTime 的累计。
- 窗口 Present 仍未验证。

### 9.129 M6du ResetPlaybackClock（2026-12-04）

已完成：

- 新增 `ResetPlaybackClock()`：
  - 清空 AdvanceTime 保留的亚帧余数；
  - 适合在显式 Seek 后调用。
- `graphics_api_pmm` 在余数累计后 reset，再半帧返回 `playback_time_too_short`。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6du 边界：

- Seek 不会自动 reset，仍需调用方显式处理。
- 窗口 Present 仍未验证。

### 9.130 M6dv Seek 重置播放余数（2026-12-04）

已完成：

- `Seek` 拆为公共入口与 `SeekInternal`：
  - 公共 Seek 清空亚帧余数；
  - Advance 内部 Seek 不清空，保证循环/多帧推进不受影响。
- `graphics_api_pmm` 在余数累计后 Seek 2，再半帧仍返回 `playback_time_too_short`。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dv 边界：

- 外部直接调用 Advance 不会清空余数。
- 窗口 Present 仍未验证。

### 9.131 M6dw 播放裁剪错误语义（2026-12-04）

已完成：

- 独立模型场景调用 `SetPlaybackRange` 返回 `graphics_scene_pmm_required`；
- 不再复用 `graphics_scene_not_loaded`。
- `graphics_api_camera_key_single` 增加该错误断言。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dw 边界：

- 只修正错误文案，不提供独立模型时间轴。
- 窗口 Present 仍未验证。

### 9.132 M6dx 独立模型播放裁剪（2026-12-04）

已完成：

- `SetPlaybackRange` 在无 PMM session 时写入场景本地区间；
- `PlaybackRange`/`Seek`/`Advance` 对独立模型同样生效；
- `graphics_api_camera_key_single`：
  - 末尾设置 2/5；
  - Seek 2、Advance 到 3。
- 独立模型不再返回 `graphics_scene_pmm_required`。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dx 边界：

- 本地区间不写入 PMM timeline，也不跨场景共享。
- 窗口 Present 仍未验证。

### 9.133 M6dy 裁剪变更清空时钟（2026-12-04）

已完成：

- `SetPlaybackRange` 成功后清空 `playbackAccumulator`；
- 新范围不会继承旧范围的亚帧余数；
- `graphics_api_camera_key_single` 设置 2/5 后半帧返回 `playback_time_too_short`。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dy 边界：

- 只清空时钟，不重置当前帧。
- 窗口 Present 仍未验证。

### 9.134 M6dz 裁剪变更夹取当前帧（2026-12-04）

已完成：

- `SetPlaybackRange` 成功后当前帧若在新范围外：
  - 小于 start → Seek start；
  - 大于 end → Seek end。
- `graphics_api_camera_key_single` 当前帧 0 设置 2/5 后自动变为 2。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6dz 边界：

- 夹取只发生在设置范围时，不持续强制。
- 窗口 Present 仍未验证。

### 9.135 M6ea 公共头权限检查加强（2026-12-04）

已完成：

- `graphics_api_permission` 新增禁止 token：
  - `mikudancestudio/scene_runtime`
  - `mikudancestudio/scene_frame_producer`
  - `mikudancestudio/graphics_runtime`
- 公共 Graphics 头继续不暴露内部 runtime/producer 路径。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ea 边界：

- 仍是头文件文本检查，不是编译隔离。
- 窗口 Present 仍未验证。

### 9.136 M6eb AdvanceTime 跨末尾循环（2026-12-04）

已完成：

- 播放裁剪 2/5、loop=true；
- 从 4 开始 `AdvanceTime(3/30)`：
  - 4→5；
  - 5→2 回绕；
  - 2→3；
- 最终帧 3。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6eb 边界：

- 只验证一次跨末尾，不验证长时间跨多次循环。
- 窗口 Present 仍未验证。

### 9.137 M6ec 多次循环推进（2026-12-04）

已完成：

- 裁剪 2/5、loop=true；
- 从 2 开始 `AdvanceTime(10/30)`：
  - 区间长度 4、推进 10 帧；
  - 最终落在 4。
- 跨多次循环的位置由取模关系验证。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ec 边界：

- 只推进帧号，不逐帧 Build/渲染。
- 窗口 Present 仍未验证。

### 9.138 M6ed 多次循环逐帧构建（2026-12-04）

已完成：

- 多次循环后继续 8 次 Advance + Build；
- 每次 Build 成功，跨循环不破坏帧生成。
- 循环验证从帧号扩展到场景帧构建。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ed 边界：

- 只 Build，不 Submit/Read 每次循环帧。
- 窗口 Present 仍未验证。

### 9.139 M6ee 循环帧 Submit/Read（2026-12-04）

已完成：

- 多次循环后的 8 次 Advance/Build 扩展为：
  - SubmitFrame；
  - fence Wait；
  - ReadTarget；
  - 回读非空。
- 循环帧完成端到端 GPU 路径。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ee 边界：

- 只 8 帧，未做长循环 GPU 压力。
- 窗口 Present 仍未验证。

### 9.140 M6ef 24 帧循环 GPU 压力（2026-12-04）

已完成：

- 循环帧从 8 扩到 24；
- 每帧 Advance/Build/Submit/fence/Read；
- 循环前后 LiveFrameCount/PendingFrameCount 不增加；
- 长循环不泄漏帧登记。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ef 边界：

- 24 帧仍非长时压力；未断言显存峰值。
- 窗口 Present 仍未验证。

### 9.141 M6eg 循环显存统计（2026-12-04）

已完成：

- 24 帧循环后读取 `MemoryStats`；
- 断言 `peakAllocatedBytes > 0`；
- 断言 `allocatedBytes <= peakAllocatedBytes`。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6eg 边界：

- 只读峰值，不按帧归因。
- 窗口 Present 仍未验证。

### 9.142 M6eh 编译级权限探针（2026-12-04）

已完成：

- `graphics_api_permission` 增加两次编译探针：
  - 公共 `graphics.hpp` 仅用 `code/include/` 编译成功；
  - 内部 `graphics_runtime.hpp` 仅用 `code/include/` 编译失败。
- 权限检查从文本 token 扩展到编译器可达性。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6eh 边界：

- 只探测 `graphics_runtime.hpp`，未覆盖所有内部头。
- 窗口 Present 仍未验证。

### 9.143 M6ei 内部头探针扩展（2026-12-04）

已完成：

- `graphics_api_permission` 逐个编译探针：
  - `graphics_runtime.hpp`
  - `graphics_context.hpp`
  - `frame_compiler.hpp`
  - `scene_frame_internal.hpp`
  - `resource_registry.hpp`
- 五个内部头仅用公共 `code/include/` 均无法编译。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ei 边界：

- 探针覆盖内部 graphics 头，不含 RHI 头。
- 窗口 Present 仍未验证。

### 9.144 M6ej 清除相机覆盖（2026-12-04）

已完成：

- 新增 `GraphicsScene::ClearCameraOverride()`：
  - 清空手动 cameraKey；
  - 清空 fixed/manual settings.camera；
  - FrameCount 回到基础值。
- `graphics_api_camera_manual` 在父相机后调用 clear：
  - `CurrentCamera` 返回 false（独立模型无 session 相机）。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ej 边界：

- 只恢复默认/session 相机，不重置当前帧。
- 窗口 Present 仍未验证。

### 9.145 M6ek 清除后恢复 session 相机（2026-12-04）

已完成：

- `graphics_api_pmm_v1` 在 PMM 场景：
  - 设置手动相机；
  - `ClearCameraOverride`；
  - `CurrentCamera` 回到 `Pose().camera` 的 position/parent 字段。
- 清除覆盖不是空相机，而是 session 回退。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ek 边界：

- 只比较 position/parent，未比较全部字段。
- 窗口 Present 仍未验证。

### 9.146 M6el 清除后全字段恢复（2026-12-04）

已完成：

- `graphics_api_pmm_v1` 清除手动相机后对照 session 相机的：
  - position；
  - rotation；
  - distance；
  - fov；
  - perspective；
  - parentModel/parentBone。
- 全部字段一致。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6el 边界：

- 只覆盖一个 PMM 场景。
- 窗口 Present 仍未验证。

### 9.147 M6em 公共 include 目录断言（2026-12-04）

已完成：

- CMake 配置阶段检查：
  - `mikudancestudio_graphics` 的 INTERFACE_INCLUDE_DIRECTORIES；
  - `mikudancestudio_graphics_scene` 的 INTERFACE_INCLUDE_DIRECTORIES；
  - 任一包含 `/src/` 即配置失败。
- 公共目标不再可能通过接口 include 泄漏内部源码目录。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6em 边界：

- 只检查 include 目录，不检查链接接口。
- 窗口 Present 仍未验证。

### 9.148 M6en 清除播放裁剪（2026-12-04）

已完成：

- 新增 `ClearPlaybackRange()`：
  - 关闭 `playbackRangeSet`；
  - 清除本地区间标记；
  - 清空亚帧余数。
- `graphics_api_camera_key_single` 清除 2/5 后 Seek 0 恢复允许。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6en 边界：

- 只影响显式裁剪，不重置当前帧。
- 窗口 Present 仍未验证。

### 9.149 M6eo 清除后查询语义（2026-12-04）

已完成：

- `ClearPlaybackRange` 后 `PlaybackRange` 返回 false；
- `Seek` 恢复由 FrameCount 约束；
- `graphics_api_camera_key_single` 增加查询断言。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6eo 边界：

- 只覆盖独立模型本地区间。
- 窗口 Present 仍未验证。

### 9.150 M6ep PMM 清除播放裁剪（2026-12-04）

已完成：

- `graphics_api_pmm` 在裁剪 2/5、循环/AdvanceTime/24 帧压力后：
  - `ClearPlaybackRange`；
  - Seek 0 成功，当前帧回到 0。
- PMM timeline 字段保留，但布局裁剪强制关闭。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ep 边界：

- `PlaybackRange` 仍可读 timeline 值；clear 只关闭强制约束。
- 窗口 Present 仍未验证。

### 9.151 M6eq 清除后 timeline 一致（2026-12-04）

已完成：

- `ClearPlaybackRange` 对 PMM 调用 `SceneSession::ClearPlaybackRange`：
  - playStart/playStop 置 -1；
  - `PlaybackRange` 返回 false。
- 不再出现“约束已关闭但查询仍返回旧区间”的不一致。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6eq 边界：

- 清除会改写 PMM timeline 字段。
- 窗口 Present 仍未验证。

### 9.152 M6er 清除后重新设置裁剪（2026-12-04）

已完成：

- `graphics_api_pmm` 在 clear 后重新 `SetPlaybackRange(0,5)`；
- `PlaybackRange` 返回 0/5；
- 清除不是单向不可恢复状态。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6er 边界：

- 只验证重新设置，不验证保存到 PMM 文件。
- 窗口 Present 仍未验证。

### 9.153 M6es SaveScene 持久化（2026-12-04）

已完成：

- 新增 `GraphicsScene::SaveScene(path)`：
  - 调用 `SceneSession::Save`；
  - 文件打开/写入失败返回 `graphics_scene_save_*`。
- `graphics_api_pmm`：
  - 设置裁剪 0/5；
  - SaveScene 到临时 PMM；
  - 重新 Load；
  - `PlaybackRange` 仍为 0/5。
- 播放裁剪首次完成保存/重载闭环。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6es 边界：

- 只验证 timeline 字段，不验证完整 PMM 二进制等价。
- 窗口 Present 仍未验证。

### 9.154 M6et 保存确定性（2026-12-04）

已完成：

- `graphics_api_pmm` 连续 SaveScene 两次；
- 两个文件字节完全一致且非空。
- 保存路径至少是确定性的，不随调用产生不同编码。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6et 边界：

- 确定性不等于与原始 PMM 二进制等价。
- 窗口 Present 仍未验证。

### 9.155 M6eu 独立模型保存错误（2026-12-04）

已完成：

- 独立模型调用 `SaveScene` 返回 `graphics_scene_pmm_required`；
- 不再尝试写非 PMM 场景。
- `graphics_api_camera_key_single` 增加该断言。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6eu 边界：

- 只覆盖独立模型。
- 窗口 Present 仍未验证。

### 9.156 M6ev 保存打开失败（2026-12-04）

已完成：

- `SaveScene("/missing/dir/scene.pmm")` 返回 `graphics_scene_save_open_failed`；
- 有效路径继续保存成功。
- 打开失败与序列化失败 reason 分离。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ev 边界：

- 只验证目录不存在，不覆盖权限/磁盘满。
- 窗口 Present 仍未验证。

### 9.157 M6ew 保存写入失败（2026-12-04）

已完成：

- 在 Linux 上使用 `/dev/full`：
  - `SaveScene` 返回 `graphics_scene_save_failed`；
  - 与打开失败 reason 分离。
- 保存失败路径覆盖打开失败与写入失败两类。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ew 边界：

- `/dev/full` 仅 Linux；其他平台跳过。
- 窗口 Present 仍未验证。

### 9.158 M6ex 保存后首帧等价（2026-12-04）

已完成：

- `graphics_api_pmm` 重载保存后的 PMM；
- Seek 0、Build、Submit/Read；
- 回读字节与原场景 frame 0 完全一致（65,536 字节）。
- 保存/重载不仅 timeline 一致，首帧渲染也一致。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ex 边界：

- 只比较首帧，不覆盖全部帧。
- 窗口 Present 仍未验证。

### 9.159 M6ey 保存后全帧等价与 flush 修复（2026-12-04）

已完成：

- 保存/重载后比较 frame 0..5：
  - 每一帧原始/重载回读字节一致。
- 修复 SaveScene 未检查 flush/close 的问题：
  - `/dev/full` 现在正确返回 `graphics_scene_save_failed`；
  - 不再把缓冲写入失败当成功。
- `graphics_api_pmm` 编译补齐 `<fstream>`。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ey 边界：

- 比较 0..5 六帧，不是完整时间轴。
- 窗口 Present 仍未验证。

### 9.160 M6ez 保存后完整时间轴等价（2026-12-04）

已完成：

- 清除保存场景/原场景播放裁剪；
- 比较 frame 6..10；
- 结合 0..5，保存/重载覆盖 0..10 全部模型帧。
- 每帧原始/重载回读字节一致。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ez 边界：

- 0..10 是 fixture 的模型帧范围，不是任意 PMM。
- 窗口 Present 仍未验证。

### 9.161 M6fa PMM v1 保存边界（2026-12-04）

探测结果：

- `bound-v1.pmm` 场景 `SaveScene` 返回 `graphics_scene_save_failed`；
- 未把 v1 保存纳入通过用例；
- 当前保存能力以 v2 fixture 为准。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6fa 边界：

- PMM v1 保存未实现/未兼容。
- 窗口 Present 仍未验证。

### 9.162 M6fb v1 保存明确错误（2026-12-04）

已完成：

- `SaveScene` 检测 PMM v1：
  - 返回 `graphics_scene_save_unsupported_v1`；
  - 不再尝试写文件。
- `graphics_api_pmm_v1` 增加该错误断言。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6fb 边界：

- v1 保存仍未实现。
- 窗口 Present 仍未验证。

### 9.163 M6fc 保存 PMM 的资源解析边界（2026-12-04）

探测结果：

- 保存后的 PMM 在 `scenePath` 指向临时文件、`modelPath` 留空时：
  - `GraphicsScene::Load` 返回 `graphics_scene_assets_missing`。
- 当前公共场景加载仍要求显式 `modelPath`/资源目录；保存文件本身未做到自包含。
- 该探测未纳入通过用例。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6fc 边界：

- 保存 PMM 的自包含资源解析未实现。
- 窗口 Present 仍未验证。

### 9.164 M6fd PMM 自包含资源解析（2026-12-04）

已完成：

- `GraphicsScene::Load` 在 `modelPath` 为空且 `scenePath` 为 PMM 时：
  - 允许 self-contained 模式；
  - `SceneSession` 的模型槽按 PMM 内路径解析；
  - 相对路径依次尝试 PMM 目录、assets 目录。
- `graphics_api_pmm` self-contained 加载成功并可渲染非空帧。

差异说明：

- self-contained 模型的像素与显式 `modelPath` fallback 路径不同，原因是模型来源不同；未做像素等价断言。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6fd 边界：

- 非 ASCII 模型路径未转码。
- 窗口 Present 仍未验证。

### 9.165 M6fe PMM 路径转码（2026-12-04）

已完成：

- self-contained 模型槽解析前调用 `text::DecodeCp932`；
- 解码失败时回退原始字节；
- CP932 模型文件名可映射到 UTF-8 文件系统路径。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6fe 边界：

- 未加入非 ASCII 模型文件 fixture，转码路径只有代码覆盖。
- 窗口 Present 仍未验证。

### 9.166 M6ff 非 ASCII fixture 探测（2026-12-04）

探测结果：

- 生成 `unicode-v2.pmm`，模型路径为 CP932 `モデル.pmd`；
- 复制 `articulated.pmd` 为同名 Unicode 文件；
- `GraphicsScene::Load` 返回 `pmm-model-name-mismatch`。
- 原因：PMM 校验模型槽名称/路径与模型文件内部名，简单改名不满足。

结论：

- 该 fixture/测试未纳入套件；
- CP932 路径转码仍只有代码覆盖，没有端到端 fixture。

验证：43 个 graphics CTest，42 通过、1 个窗口测试 skip。

M6ff 边界：

- 非 ASCII 模型路径端到端验证缺失。
- 窗口 Present 仍未验证。

### 9.167 M6fg 非 ASCII fixture 落地（2026-12-04）

已完成：

- 生成内部名匹配的 `モデル.pmx`（PMX header name = `モデル`）；
- 生成 `unicode-v2.pmm`，模型路径为 CP932 `モデル.pmx`；
- 新增 `graphics_api_pmm_unicode`：
  - 无 `modelPath` 自包含加载；
  - CP932 路径解码；
  - 96×96 回读 36,864 字节。
- 9.166 的名称不匹配边界被该 fixture 解决。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fg 边界：

- 只覆盖 CP932 模型文件名，不覆盖纹理/accessory 非 ASCII 路径。
- 窗口 Present 仍未验证。

### 9.168 M6fh 非 ASCII 纹理路径（2026-12-04）

已完成：

- `モデル.pmx` 的材质纹理改为 `テクスチャ.bmp`；
- fixture 复制 `checker.bmp` 为 Unicode 文件名；
- `graphics_api_pmm_unicode` 仍通过，96×96 回读 36,864 字节。
- 非 ASCII 覆盖从模型文件名扩到纹理文件名。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fh 边界：

- accessory 非 ASCII 路径仍未覆盖。
- 窗口 Present 仍未验证。

### 9.169 M6fi 非 ASCII accessory 路径（2026-12-04）

已完成：

- 生成 `unicode-accessory-v2.pmm`，accessory 路径 CP932 `アクセサリ.x`；
- PMM accessory 路径增加 `text::DecodeCp932`；
- `graphics_api_pmm_unicode` 额外加载/渲染该场景，通过。
- 非 ASCII 覆盖：模型名、纹理名、accessory 名。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fi 边界：

- 只覆盖 CP932 文本路径，不覆盖其他编码。
- 窗口 Present 仍未验证。

### 9.170 M6fj Unicode accessory 动画（2026-12-04）

已完成：

- `graphics_api_pmm_unicode` accessory 场景扩到 frame 0/10；
- 两帧回读不同；
- 非 ASCII accessory 的加载、姿态求值、渲染路径通过。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fj 边界：

- 只验证 fixture 的平移/姿态键。
- 窗口 Present 仍未验证。

### 9.171 M6fk Unicode 保存路径（2026-12-04）

已完成：

- `graphics_api_pmm_unicode` 将场景保存为 `保存.pmm`；
- 重新 Load 成功；
- Unicode 文件系统路径的 Save/Load 均可用。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fk 边界：

- 只验证路径，不验证文件内容差异。
- 窗口 Present 仍未验证。

### 9.172 M6fl Unicode 保存内容等价探测（2026-12-04）

探测结果：

- `保存.pmm` 重载后可以渲染非空帧；
- 首帧像素与原场景不一致（reason 为空，纯字节差异）。
- 当前测试只断言“可渲染”，未做 Unicode 保存内容等价。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fl 边界：

- Unicode 保存后的内容等价比对仍缺失。
- 窗口 Present 仍未验证。

### 9.173 M6fm Unicode 保存差异定位（2026-12-04）

探测结果：

- 用显式 `modelPath=モデル.pmx` 重载 `保存.pmm`；
- 首帧仍与原场景不同；
- 差异不是自包含模型解析路径导致，而是保存内容本身。

当前测试继续只断言非空渲染，不做像素等价。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fm 边界：

- Unicode 保存内容差异原因未定位。
- 窗口 Present 仍未验证。

### 9.174 M6fn Unicode 保存确定性（2026-12-04）

已完成：

- `保存.pmm` 与 `保存2.pmm` 两次 SaveScene；
- 两个 Unicode 路径文件字节一致且非空。
- Unicode 保存确定，但与原场景像素差异仍未解释。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fn 边界：

- 确定性不等于原场景等价。
- 窗口 Present 仍未验证。

### 9.175 M6fo AdvanceTime 非法输入（2026-12-04）

已完成：

- `AdvanceTime(-1)` 返回 `playback_time_invalid`；
- `AdvanceTime(NaN)` 返回 `playback_time_invalid`；
- 非法输入不改变当前帧。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fo 边界：

- 未覆盖无穷大。
- 窗口 Present 仍未验证。

### 9.176 M6fp AdvanceTime 无穷大（2026-12-04）

已完成：

- `AdvanceTime(+∞)` 返回 `playback_time_invalid`；
- 与负数/NaN 共用 `std::isfinite` 校验。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fp 边界：

- 未覆盖极大有限值。
- 窗口 Present 仍未验证。

### 9.177 M6fq AdvanceTime 上限（2026-12-04）

已完成：

- `AdvanceTime` 换算帧数 > 1,000,000 时返回 `playback_time_too_long`；
- 不再尝试循环极大次数。
- `graphics_api_pmm` 用 `1e12` 秒验证。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fq 边界：

- 上限是固定常量，不可配置。
- 窗口 Present 仍未验证。

### 9.178 M6fr 可配置推进上限（2026-12-04）

已完成：

- 新增 `SetAdvanceFrameLimit` / `AdvanceFrameLimit`；
- 默认 1,000,000；
- `graphics_api_pmm` 设 2 后 `AdvanceTime(3/30)` 返回 `playback_time_too_long`；
- 上限恢复后继续。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fr 边界：

- 上限 0 被忽略，不提供“无上限”选项。
- 窗口 Present 仍未验证。

### 9.179 M6fs 上限 0 语义（2026-12-04）

已完成：

- 上限 2 时调用 `SetAdvanceFrameLimit(0)`；
- `AdvanceFrameLimit` 仍为 2；
- 0 不表示无上限。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fs 边界：

- 无上限模式未提供。
- 窗口 Present 仍未验证。

### 9.180 M6ft 默认推进上限（2026-12-04）

已完成：

- `GraphicsScene` 新建后 `AdvanceFrameLimit()` 为 1,000,000；
- `graphics_api_camera_key_single` 增加默认值断言。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6ft 边界：

- 默认值未暴露为常量。
- 窗口 Present 仍未验证。

### 9.181 M6fu 默认上限常量（2026-12-04）

已完成：

- 新增 `GraphicsScene::kDefaultAdvanceFrameLimit = 1000000`；
- `Impl` 默认值引用该常量；
- 测试改为断言常量而非字面量。

验证：44 个 graphics CTest，43 通过、1 个窗口测试 skip。

M6fu 边界：

- 常量不随配置变化。
- 窗口 Present 仍未验证。

### 9.182 M6fv CommandBuffer 快照语义（2026-12-04）

已完成：

- 新增 `graphics_api_command_snapshot`：
  - Execute 一个红色 clear；
  - 立即 `CommandBuffer::Clear()`；
  - Submit/Wait/EndFrame；
  - 目标回读仍为红色。
- Execute 后清空记录器不会撤销已调度快照。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6fv 边界：

- 只验证 clear，不覆盖 draw/资源句柄快照。
- 窗口 Present 仍未验证。

### 9.183 M6fw 稳定性复测（2026-12-04）

已完成：

- 连续两轮完整 graphics 套件；
- 两轮均 44 通过、1 个窗口测试 skip；
- 近期相机/播放/保存/权限改动未引入偶发失败。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip（两轮一致）。

M6fw 边界：

- 两轮不是长时间 soak；GPU 并发 A/B 仍有理论风险。
- 窗口 Present 仍未验证。

### 9.184 M6fx 双场景 24 帧压力（2026-12-04）

已完成：

- `graphics_api_multiscene_stress` 每场景从 6 帧扩到 12 帧（共 24 帧）；
- 相机 key 扩到 110 以覆盖采样；
- 帧登记清零，peak 92,443 KiB；
- 压力后无额外泄漏。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6fx 边界：

- 24 帧仍短；不是小时级 soak。
- 窗口 Present 仍未验证。

### 9.185 M6fy 自包含与显式模型路径等价（2026-12-04）

已完成：

- 同一个 Unicode PMM：
  - 自包含加载；
  - 显式 `modelPath=モデル.pmx` 加载；
- 两者 frame 0 回读字节一致。
- 保存后的像素差异不是自包含模型解析引入。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6fy 边界：

- 只比较首帧。
- 窗口 Present 仍未验证。

### 9.186 M6fz 保存差异缩小到相机/帧范围（2026-12-04）

已完成：

- Unicode 原始/保存场景对照：
  - `CurrentCamera` position/rotation/distance/fov 一致；
  - `FrameCount` 一致。
- 保存差异不在相机或帧范围。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6fz 边界：

- 差异可能来自材质/纹理/背景等状态。
- 窗口 Present 仍未验证。

### 9.187 M6ga 保存路径空格（2026-12-04）

已完成：

- Unicode 保存路径改为 `保存 场景.pmm`；
- SaveScene 与重新 Load 均成功；
- 文件名空格不影响保存/加载。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6ga 边界：

- 只覆盖空格，不覆盖其他特殊字符。
- 窗口 Present 仍未验证。

### 9.188 M6gb 特殊字符保存路径（2026-12-04）

已完成：

- 保存路径 `保存 (1) [a,b].pmm`；
- SaveScene 与 Load 均成功；
- 括号、方括号、逗号不影响路径处理。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gb 边界：

- 只覆盖常见特殊字符。
- 窗口 Present 仍未验证。

### 9.189 M6gc HasCameraOverride（2026-12-04）

已完成：

- 新增 `GraphicsScene::HasCameraOverride()`：
  - 手动/覆盖相机存在时 true；
  - cameraKeys 存在时 true；
  - ClearCameraOverride 后 false。
- `graphics_api_camera_manual` 增加 true/false 断言。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gc 边界：

- 不区分 fixed 与 key 覆盖。
- 窗口 Present 仍未验证。

### 9.190 M6gd 相机覆盖类型（2026-12-04）

已完成：

- 新增 `HasFixedCamera()` / `HasCameraKeys()`；
- fixed 相机：`HasFixedCamera=true`、`HasCameraKeys=false`；
- key 相机：反之；
- 两个测试分别覆盖。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gd 边界：

- 两种覆盖同时存在时以 key 为准。
- 窗口 Present 仍未验证。

### 9.191 M6ge fixed + key 共存（2026-12-04）

已完成：

- 设置 fixed 相机后再设置 key；
- `HasFixedCamera=false`、`HasCameraKeys=true`；
- 两种覆盖同时存在时 key 优先，查询状态一致。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6ge 边界：

- 未验证 fixed 相机在 key 删除后的恢复行为。
- 窗口 Present 仍未验证。

### 9.192 M6gf key 删除后 fixed 恢复（2026-12-04）

已完成：

- fixed 相机后加 key；
- 删除该 key 后：
  - `HasFixedCamera=true`；
  - `HasCameraKeys=false`；
- fixed 相机仍保留并可回退。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gf 边界：

- 只验证状态查询，未重新出帧。
- 窗口 Present 仍未验证。

### 9.193 M6gg fixed 恢复后出帧（2026-12-04）

已完成：

- 删除 key 后 fixed 相机恢复；
- Seek 0、Build、Render；
- 回读与固定相机帧字节一致。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gg 边界：

- 只比较一帧。
- 窗口 Present 仍未验证。

### 9.194 M6gh fixed 恢复多帧（2026-12-04）

已完成：

- fixed 恢复后比较 frame 0/10/20/30；
- 四帧均与固定相机帧字节一致。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gh 边界：

- 只覆盖 4 个采样帧。
- 窗口 Present 仍未验证。

### 9.195 M6gi fixed 恢复全帧（2026-12-04）

已完成：

- fixed 恢复后逐帧比较 0..30；
- 每一帧都与固定相机帧字节一致。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gi 边界：

- 30 帧为测试上限，不是任意长度。
- 窗口 Present 仍未验证。

### 9.196 M6gj ClearCameraKeys（2026-12-04）

已完成：

- 新增 `ClearCameraKeys()`：
  - 只清 cameraKeys；
  - 保留 fixed 相机；
  - FrameCount 回到基础值。
- `graphics_api_camera_keys` 用该 API 恢复 fixed 相机。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gj 边界：

- 无 keys 时返回 false。
- 窗口 Present 仍未验证。

### 9.197 M6gk ClearCameraKeys 无 key（2026-12-04）

已完成：

- 首次 `ClearCameraKeys` 返回 true；
- 再次调用返回 false；
- fixed 相机状态不受影响。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gk 边界：

- 只验证返回值。
- 窗口 Present 仍未验证。

### 9.198 M6gl 空保存路径（2026-12-04）

已完成：

- `SaveScene("")` 返回 `graphics_scene_save_open_failed`；
- 与缺失目录一致；
- 不会写文件。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gl 边界：

- 未区分空路径与目录不存在 reason。
- 窗口 Present 仍未验证。

### 9.199 M6gm 空路径独立 reason（2026-12-04）

已完成：

- `SaveScene("")` 返回 `graphics_scene_save_empty_path`；
- 缺失目录仍返回 `graphics_scene_save_open_failed`；
- 两类路径错误分离。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gm 边界：

- 未区分目录不存在/权限拒绝。
- 窗口 Present 仍未验证。

### 9.200 M6gn 目录保存路径（2026-12-04）

已完成：

- `SaveScene("/tmp")` 返回 `graphics_scene_save_open_failed`；
- 目录路径与缺失目录共用打开失败 reason。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gn 边界：

- 未区分 EISDIR/EACCES/ENOENT。
- 窗口 Present 仍未验证。

### 9.201 M6go 保存路径错误细分（2026-12-04）

已完成：

- `SaveScene` 按 `errno` 返回：
  - ENOENT → `graphics_scene_save_path_not_found`；
  - EISDIR → `graphics_scene_save_is_directory`；
  - EACCES/EPERM → `graphics_scene_save_permission_denied`；
  - 其他 → `graphics_scene_save_open_failed`。
- `graphics_api_pmm` 覆盖不存在/目录两类。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6go 边界：

- 权限拒绝未在 root/容器环境稳定复现。
- 窗口 Present 仍未验证。

### 9.202 M6gp 只读/权限拒绝（2026-12-04）

已完成：

- 新增 EROFS → `graphics_scene_save_read_only`；
- `/sys` 保存测试接受 permission_denied 或 read_only；
- 权限拒绝与只读文件系统不再落到通用 open_failed。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gp 边界：

- `/sys` 在不同容器可能不存在，测试条件跳过。
- 窗口 Present 仍未验证。

### 9.203 M6gq Unicode 保存差异归因（2026-12-04）

诊断结果：

- 原始 `unicode-v2.pmm` 与 `SaveScene` 输出字节完全一致（1795 字节，`cmp` 无差异）；
- 但重载首帧在**已渲染过 accessory 场景之后**与原帧不同；
- 差异不是保存内容，而是同一 host 上的场景顺序/渲染状态相关。

结论：

- 保存内容无损；
- 当前测试仍只断言重载可渲染非空；
- 场景顺序影响的确定性需要单独排查。

验证：45 个 graphics CTest，44 通过、1 个窗口测试 skip。

M6gq 边界：

- host 内多场景渲染顺序影响输出，未修复。
- 窗口 Present 仍未验证。

### 9.204 M6gr 场景顺序 A-B-A（2026-12-04）

已完成：

- 新增 `graphics_api_scene_order`：
  - 两个同模型场景；
  - 渲染 A→B→A；
  - 两次 A 帧字节一致。
- 简单模型下 host 内场景顺序复现稳定，无跨场景串扰。

验证：46 个 graphics CTest，45 通过、1 个窗口测试 skip。

M6gr 边界：

- 未复现 accessory 场景后的 Unicode 差异。
- 窗口 Present 仍未验证。

### 9.205 M6gs accessory 顺序影响定位（2026-12-04）

诊断结果：

- accessory 场景渲染后再渲染原场景 frame 0；
- 原场景首帧与之前一致，没有顺序影响。
- 差异只出现在“在 accessory 场景之后 **Load** 保存场景”的路径；
- 说明问题更可能在加载/资源注册状态，而不是 host 的渲染顺序。

当前测试保留检测打印；未修复。

验证：46 个 graphics CTest，45 通过、1 个窗口测试 skip。

M6gs 边界：

- 加载期多场景资源状态仍未定位。
- 窗口 Present 仍未验证。

### 9.206 M6gt 渲染后再加载（2026-12-04）

已完成：

- 新增 `graphics_api_load_order`：
  - 加载 A/B；
  - 渲染 A、B；
  - 再加载 C；
  - C 首帧与 A 一致。
- 简单模型下“渲染后加载”不改变输出。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6gt 边界：

- 未复现 accessory 场景后的 Unicode 差异。
- 窗口 Present 仍未验证。

### 9.207 M6gu Unicode 早期保存无损（2026-12-04）

已完成：

- 在加载 accessory 场景之前：
  - SaveScene(`early.pmm`)；
  - 重新 Load；
  - 首帧回读与原场景一致。
- 保存内容本身无损；后期差异由 accessory 场景加载状态引入。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6gu 边界：

- accessory 加载状态如何影响后续场景仍未修复。
- 窗口 Present 仍未验证。

### 9.208 M6gv accessory 后原场景稳定（2026-12-04）

已完成：

- `graphics_api_pmm_unicode` 在 accessory 场景渲染后重新渲染原场景 frame 0；
- 若字节变化则测试失败；
- 当前通过，原场景内容不受 accessory 渲染影响。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6gv 边界：

- 只覆盖原场景重渲染，不覆盖 accessory 之后 Load 新场景。
- 窗口 Present 仍未验证。

### 9.209 M6gw 播放裁剪终点夹取（2026-12-04）

已完成：

- `SetPlaybackRange(0,100)` 在 FrameCount=11 时夹到 0..10；
- `PlaybackRange` 读回 0/10；
- 避免设置超出已知模型帧范围。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6gw 边界：

- 只夹 end，不夹 start；start 超界仍非法。
- 窗口 Present 仍未验证。

### 9.210 M6gx 起点超出帧范围（2026-12-04）

已完成：

- FrameCount=11 时设置 `SetPlaybackRange(20,25)`；
- end 夹到 10 后 start>end；
- 返回 `playback_range_invalid`。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6gx 边界：

- 只覆盖 start 超界，不覆盖 start 在范围内但 end 超界（已夹取）。
- 窗口 Present 仍未验证。

### 9.211 M6gy 单帧播放裁剪（2026-12-04）

已完成：

- `SetPlaybackRange(5,5)` 合法；
- `PlaybackRange` 返回 5/5；
- Seek 5 成功，Seek 4 越界。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6gy 边界：

- 单帧区间下 Advance 未单独验证。
- 窗口 Present 仍未验证。

### 9.212 M6gz 单帧 Advance（2026-12-04）

已完成：

- 5/5 区间 Seek 5：
  - loop=false Advance → `playback_end_reached`；
  - loop=true Advance 留在 5。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6gz 边界：

- loop=true 单帧区间只验证原地停留。
- 窗口 Present 仍未验证。

### 9.213 M6ha Unicode 播放范围一致（2026-12-04）

已完成：

- Unicode 原始/保存场景：
  - `FrameCount` 一致；
  - `PlaybackRange` 返回值与 start/end 一致。
- 保存/重载的 timeline 外层状态一致。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6ha 边界：

- 只比较状态，不比较像素。
- 窗口 Present 仍未验证。

### 9.214 M6hb 播放循环不持久化（2026-12-04）

已完成：

- 保存前设置 `SetPlaybackLoop(true)`；
- SaveScene/Load 后 `PlaybackLoop()` 为 false；
- loop 是场景运行时状态，不写入 PMM。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6hb 边界：

- 未提供持久化循环的配置。
- 窗口 Present 仍未验证。

### 9.215 M6hc 播放循环持久化（2026-12-04）

已完成：

- `SetPlaybackLoop` 同步写入 `session.timeline.playbackLoop`；
- PMM 加载时读取该字段；
- SaveScene/Load 后 loop 保持 true；
- 9.214 的“不持久化”行为被本里程碑替换。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6hc 边界：

- 只验证 loop 布尔值；循环起点仍依赖播放裁剪。
- 窗口 Present 仍未验证。

### 9.216 M6hd loop + 裁剪持久化边界（2026-12-04）

探测：

- loop 与裁剪 0/5 一起保存；
- 重载后 `PlaybackLoop=true`、`PlaybackRange=0/5`；
- 但加载期没有把裁剪恢复为强制约束，`Advance` 仍按 FrameCount 推进。
- 若加载期无条件强制 PMM 默认裁剪，会破坏既有 PMM 0..10 采样测试，因此未启用。

结论：

- loop 持久化已落地；
- 裁剪值持久化，但加载后需显式 `SetPlaybackRange` 才恢复强制推进。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6hd 边界：

- 加载期裁剪强制执行策略未定。
- 窗口 Present 仍未验证。

### 9.217 M6he 加载期裁剪恢复（2026-12-04）

已完成：

- `GraphicsSceneDesc` 增加 `enforcePlaybackRange`；
- 为 true 时加载后读取 PMM timeline，恢复 `playbackRangeSet`；
- `graphics_api_pmm` 保存场景以该选项加载：
  - Seek 6 返回越界；
  - loop=true 时 5→0 回绕。
- 默认 false，避免改变既有 PMM 0..10 采样行为。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6he 边界：

- 只对显式选项生效。
- 窗口 Present 仍未验证。

### 9.218 M6hg enforce 后稳定性复测（2026-12-04）

已完成：

- `enforcePlaybackRange` 加入后连续两轮完整套件；
- 两轮均 46 通过、1 个窗口测试 skip。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip（两轮一致）。

M6hg 边界：

- 两轮不是长时间 soak。
- 窗口 Present 仍未验证。

### 9.219 M6hh enforce 对原始 PMM（2026-12-04）

已完成：

- 原始 `v2.pmm` 以 `enforcePlaybackRange=true` 加载；
- `PlaybackRange` 有效；
- Seek start 成功。
- 选项不依赖 SaveScene 产物。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6hh 边界：

- 只验证 start 可 Seek，不验证 end 边界。
- 窗口 Present 仍未验证。

### 9.220 M6hi enforce end 边界（2026-12-04）

已完成：

- enforce 场景 Seek end 成功；
- Seek end+1 返回 `graphics_scene_frame_out_of_range`；
- 上下界都受显式裁剪约束。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6hi 边界：

- 只覆盖 start/end 两个边界。
- 窗口 Present 仍未验证。

### 9.221 M6hj v1 enforce（2026-12-04）

已完成：

- `bound-v1.pmm` 以 `enforcePlaybackRange=true` 加载；
- PlaybackRange 有效；
- Seek start/end 成功，end+1 越界。
- v1/v2 共用同一 enforce 路径。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6hj 边界：

- 只覆盖一个 v1 fixture。
- 窗口 Present 仍未验证。

### 9.222 M6hk enforce 后清除（2026-12-04）

已完成：

- enforce 场景 `ClearPlaybackRange`；
- `PlaybackRange` 返回 false；
- Seek 0 恢复成功。
- 强制裁剪可被运行时关闭。

验证：47 个 graphics CTest，46 通过、1 个窗口测试 skip。

M6hk 边界：

- 只验证 Seek 0，不验证区间外帧。
- 窗口 Present 仍未验证。

### 9.223 M7 stage 1 command transport（2026-12-04）

已完成：

- 新增 `GraphicsScene::BuildCommandBuffer`：
  - 复用 SceneFrameProducer 产出 native frame；
  - 通过内部 `CommandBufferAccess` 作为编译场景载荷挂到公共 `CommandBuffer`。
- `Graphics::ExecuteCommandBuffer` 识别编译场景载荷；
- `Graphics::Submit` 通过 RHI `SubmitFrame` 调度，不使用 `GraphicsHost::SubmitFrame`；
- `GraphicsHost::SubmitFrame` 也已切到“SceneFrame → CommandBuffer 载荷 → ExecuteCommandBuffer → Submit”；
- 新增 `GraphicsHost::SubmitCommandBuffer` 封装 Begin/Execute/Submit/EndFrame；
- 新增 `graphics_api_scene_command_ab`：
  - 旧 `SceneFrame → GraphicsHost::SubmitFrame`；
  - 新 `BuildCommandBuffer → SubmitCommandBuffer`；
  - frame 0..10 全帧 36,864 字节逐字节一致。
- 新增 `graphics_api_scene_order` / `graphics_api_load_order` 等顺序回归。

验证：48 个 graphics CTest，47 通过、1 个窗口测试 skip。

M7 stage 1 边界：

- 这是传输桥，不是最终 command 语义：模型 draw 尚未拆成公共 DrawMesh/纹理/材质命令；
- 编译场景载荷仍是 native RenderFrame；
- 下一阶段必须把模型 draw 编译为真正的 CommandBuffer 命令，再删除载荷桥。

A/B 扩展：

- 新增 `graphics_api_pmm_command_ab`：
  - `bound-v2.pmm` + accessory；
  - 旧路径 vs `BuildCommandBuffer → SubmitCommandBuffer`；
  - frame 0..10 全帧字节一致。
- 新增 `graphics_api_pmm_v1_command_ab`：
  - `bound-v1.pmm` 相机父表；
  - frame 0..10 全帧字节一致。
- 新增 `graphics_api_pmm_unicode_command_ab`：
  - Unicode 自包含模型；
  - frame 0..10 全帧字节一致。
- 新增 `graphics_api_multiscene_command_ab`：
  - 两个场景不同相机；
  - 每场景 frame 0/10/20/30 新旧路径字节一致。
- 现已覆盖直出模型、PMM v1/v2、accessory、Unicode、多场景。

验证：52 个 graphics CTest，51 通过、1 个窗口测试 skip。

### 9.224 M7 物理权限迁移（2026-12-04）

已完成：

- `rhi*.hpp`、`vulkan_surface.hpp`、`screen_capture.hpp`、`render_snapshot.hpp` 共 36 个头文件移入：
  `code/src/render/rhi/include/mikudancestudio/`。
- 根 CMake 与 `code/cmake/portable-editor` 增加私有 include；
- 公共 Graphics 目标的 `INTERFACE_INCLUDE_DIRECTORIES` 仍只有 `code/include/`；
- `graphics_api_permission` 的编译探针通过：
  - 公共 `graphics.hpp` 仅用 `code/include/` 可编译；
  - 内部 `graphics_runtime.hpp` 等不可达；
  - `rhi.hpp` / `rhi_scene_renderer.hpp` / `rhi_frame_passes.hpp` 不可达。
- `gen_rhi_docs.py` 改为从私有路径提取 RHI 文档，生成/严格检查通过。

验证：52 个 graphics CTest，51 通过、1 个窗口测试 skip。

M7 边界：

- RHI 头的私有路径通过目录属性暴露给内部目标，不是安装/导出隔离；
- 旧的非 Graphics 公共头如果直接 include RHI，已随迁移变为内部头；
- 下一阶段仍需把模型 draw 真正编译为 CommandBuffer 命令，而不是 native payload。

### 9.225 M7 stage 2 SceneFrame slim（2026-12-04）

已完成：

- `SceneFrame` 不再保存 native `rhi::RenderFrame`；
- 只保留：
  - `CommandBuffer` 载荷；
  - final target；
  - pass count；
  - logical/render scene id。
- `GraphicsHost::SubmitFrame` 不再调用 `SceneFrameAccess::Get`；
- 删除 `SceneFrameAccess::Get` 这个 native frame 暴露桥；
- `graphics_api_model_ab` 与 `graphics_api_scene_command_ab` 继续通过；
- 新路径 `SubmitCommandBuffer` 后 `compiledPasses` 增加。

验证：52 个 graphics CTest，51 通过、1 个窗口测试 skip。

剩余：

- `CommandBuffer` 载荷内部仍是 native RenderFrame；
- 模型 draw 尚未拆成公共命令；
- 窗口 Present 未完成；render graph 编译器已在后续批次落地（见 9.233）。

### 9.226 M7 stage 3 真正的命令编译（2026-12-04）

`BuildCommandBuffer` 不再把 native RenderFrame 挂到 CommandBuffer；现在执行：

```text
native RenderFrame
  → CompileSceneCommands
  → FrameCommandStream + 本地 ResourceRegistry
  → CommandBuffer
  → FrameCompiler
  → native RenderFrame
```

具体：

- 每个 scene target 以 native id 注册到本地 registry；
- 每个模型 draw 生成 program 记录：
  - 保存完整 `rhi::ModelReplayDraw`；
  - 保存该帧资源快照；
- 生成 `MaterialKind::Program` 材质；
- 记录 `SetRenderTargets` / `SetPipeline` / `DrawMesh` / `GenerateMips`；
- `FrameCompiler::ApplyDraw` 支持 program：
  - 从 registry 取回 draw；
  - 重新注入资源；
  - 把 `targetTextures` 自动声明到 `pass.sampled`；
- `CompileFrame` 支持 `declaredTargets`，用于 shadow/history 等未附着但被引用的 target；
- `SceneFrameAccess::Make` 也走同一路径；
- 删除 `CommandBufferAccess::AttachCompiledScene` / `CompiledSceneFrame` 的 native 输入桥。

验证：

- `graphics_api_scene_command_ab`、PMM v1/v2、Unicode、multiscene、model_ab 全部通过；
- 52 个 graphics CTest，51 通过、1 个窗口测试 skip。

剩余：

- program 仍是“整 draw 不透明记录”，还不是 mesh/texture/material 独立资源命令；
- 窗口 Present 未完成；render graph 编译器已在后续批次落地（见 9.233）。

### 9.227 M7 stage 3b 资源表共享（2026-12-04）

优化：

- `CompileSceneCommands` 每帧只创建一份共享资源表；
- 每个 program 用 `shared_ptr<const vector<ModelReplayResource>>` 指向同一份；
- 不再为每个 draw 复制整个 frame.resources；
- `FrameCompiler` 在 draw 时只读取共享表。

新增测试：

- `graphics_api_scene_compiler`：
  - 两个 program 的 `resources.get()` 必须相同；
  - `use_count >= 2`；
  - 命令流包含 target 声明。

验证：53 个 graphics CTest，52 通过、1 个窗口测试 skip。

### 9.229 M7 stage 3d accessory-after-load 回归（2026-12-05）

`graphics_api_pmm_unicode` 现在覆盖完整缺陷路径：

1. 加载 Unicode PMM；
2. 保存并重载保存场景，渲染首帧作为 baseline；
3. 加载并渲染 accessory 场景；
4. 再次加载保存场景，渲染首帧；
5. 两次首帧必须字节一致。

结果：通过。此前记录的“accessory 场景之后 Load 保存场景首帧不同”在当前命令编译路径下未复现。

边界：

- 该测试依赖 `MDS_TEST_PMM_UNICODE_ACCESSORY` fixture；
- 只覆盖 Unicode PMM + accessory；
- v1 `SaveScene` 已在 9.231 修复。

### 9.232 VMD 动画命令 A/B（2026-12-05）

新增 `graphics_api_motion_command_ab`：

- 从 `miku.pmx` 的 PMX 骨骼名生成真实 VMD 骨骼轨道（0/30 帧）；
- 同时支持 `MDS_TEST_CAMERA` 相机 VMD；
- 模型动画单独场景（无相机 VMD）：
  - 比较 frame 0 与 frame 30 的 GPU readback，必须不同；
- 相机 + 模型动画场景：
  - frame 0/10/20/30；
  - A = `GraphicsScene::Build` → `SubmitFrame`；
  - B = `BuildCommandBuffer` → `SubmitCommandBuffer`；
  - 两条路径逐字节一致；
  - 连续动画帧 readback 发生变化。

验证：54 个 graphics CTest，53 通过、1 个窗口测试 skip。

### 9.231 PMM v1 SaveScene 修复（2026-12-05）

根因：

- v1 相机 key 不存 `parentModel` / `parentBone`；
- 运行时相机 key 带默认 `parentModel=1`；
- 写回后重新解析为 0，`SameEdits` 因此判为 cameraKeys 不一致。

修复：

- `GraphicsScene::SaveScene` 不再直接拒绝 v1；
- `WritePmmSceneDocument` 的 v1 归一化只由 `SceneSession::Save` 开启：在最终 `SameEdits` 校验前，把期望相机 key 的 parent 字段归零；
- `SceneSession::Edit` 不开启归一化，所以 v1 不可表示的 parent 编辑仍被拒绝；
- v1 磁盘格式本身仍不写 parent 字段。

测试：

- `graphics_api_pmm_v1` 现在要求 `SaveScene` 成功且输出非空；
- v2 保存、Unicode 保存、命令 A/B 全部仍通过。

验证：53 个 graphics CTest，52 通过、1 个窗口测试 skip。

### 9.230 M7 stage 3e 保守 pass 合并（2026-12-05）

新增：

- `OptimizeRenderFrame` 在 dead pass 消除后执行保守合并：
  - 两个连续 pass 都只有单个 color target；
  - target 相同；
  - 前一个 store=Store；
  - 后一个 load=Load 且非 Clear；
  - 两侧都无 depth/sample/mip；
  - 合并 draw 顺序，删除后一个 pass。
- `graphics_api_scene_compiler` 增加合成合并断言：
  - 3 个 draw 合并进 1 个 pass；
  - dead pass 同时删除。

验证：53 个 graphics CTest，52 通过、1 个窗口测试 skip。

### 9.228 M7 stage 3c dead pass 消除（2026-12-04）

新增：

- `OptimizeRenderFrame`：
  - 删除无 color/depth attachment；
  - 无 draw；
  - 无 sampled；
  - 无 `generateMips` 的 pass。
- `BuildCommandBuffer`、`SceneFrameAccess::Make` 在命令化前执行该优化；
- `graphics_api_scene_compiler` 追加合成 dead pass 断言。

验证：53 个 graphics CTest，52 通过、1 个窗口测试 skip。

### 9.86 M6cc 相机 perspective 模式（2026-12-04）

已完成：

- `graphics_api_camera_manual` 增加 perspective=1 用例：
  - 同一相机参数；
  - perspective=0 与 1 两帧 36,864 字节且不同。
- 手动相机的 perspective 字段不再只是存储未验证。

验证：40 个 graphics CTest，39 通过、1 个窗口测试 skip。

M6cc 边界：

- 只验证两种 perspective 值。
- v1 camera parent import 仍未实现。
- 窗口 Present 仍未验证。

### 9.81 M6bx 多轴 rotation 曲线（2026-12-04）

已完成：

- `graphics_api_camera_keys` 增加 rotation `{0.4,0.6,0.2}` 三轴曲线用例。
- frame 15 线性帧与 `{0,0,127,127}` 曲线帧字节不同。
- 多轴 rotation 插值/曲线路径通过。

验证：38 个 graphics CTest，37 通过、1 个窗口测试 skip。

M6bx 边界：

- 只验证一个三轴组合。
- 窗口 Present 仍未验证。

### 9.70 M6bk 文件描述符泄漏观测（2026-12-04）

已完成：

- `graphics_api_stress` 在 12 帧前后统计 `/proc/self/fd`。
- 本机结果：**121 → 121**；断言增长不超过 8。
- 非 Linux 环境自动跳过。

验证：36 个 graphics CTest，35 通过、1 个窗口测试 skip。

M6bk 边界：

- 只统计 fd，不覆盖 GPU 显存/Vulkan 对象句柄。
- 12 帧不足以暴露慢速泄漏。
- 窗口 Present 仍未验证。

### 9.72 M6bm 后端内存统计（2026-12-04）

已完成：

- 新增公共 `GraphicsMemoryStats { allocatedBytes, peakAllocatedBytes }` 与 `GraphicsHost::MemoryStats()`。
- Vulkan 路径读取 backend-owned `VkDeviceMemory` 统计；非 Vulkan 返回零。
- `graphics_api_stress` 断言峰值分配 > 0；本机 12 帧结果：
  - current 6,276 KiB；
  - peak 92,443 KiB。

验证：37 个 graphics CTest，36 通过、1 个窗口测试 skip。

M6bm 边界：

- 排除 driver-private 分配与 swapchain 图像，不是总 VRAM。
- 只读快照，不能按资源归因。
- 窗口 Present 仍未验证。

### 9.60 M6ay 物理地面开关（2026-12-04）

已完成：

- 新增 `GraphicsScene::SetPhysicsFloor(bool)`，委托 runtime 的碰撞地面开关。
- `graphics_api_physics` 在物理关闭/开启路径中分别切换地面关/开，并继续出帧。
- 地面碰撞开关与视觉地板可见性明确分离。

验证：33 个 graphics CTest，32 通过、1 个窗口测试 skip。

M6ay 边界：

- 只验证切换成功与继续渲染，不对地面碰撞轨迹做单独断言。
- 视觉地板仍由 PMM appearance 控制。
- 窗口 Present 仍未验证。


### 9.233 M6 帧图编译器（2026-12-05）

已完成：

- 新增公共 `rhi_render_graph.hpp` / `CompileRenderGraph`：
  - 从附件、`sampled`、`load == Load`、`generateMips` 推导 RAW/WAR/WAW 依赖；
  - 确定性拓扑调度，只重排无依赖 Pass，优先把同一目标组的写入拉近；
  - 相邻 Pass 合并（颜色/深度、Store→Load、无 resolve/sample/mips）；
  - 中间 Store 裁剪；最后一次 Store、`finalColor`、history 始终保留；
  - 空 Pass 删除；可选 `preserveExternalTargets=false` 做不可达裁剪；
  - 目标生命周期、最大同时存活数、别名候选统计；
  - 输入和输出都经过 `ValidateRenderFrame`，失败保持原帧不变。
- `OptimizeRenderFrame` 改为走图编译器；对尚未构造完整帧的单元测试保留轻量回退。
- `rhi_render_graph_test` 覆盖依赖边、重排、合并、Store 裁剪、外部目标裁剪和失败回滚。
- 真实动作验证：下载并接入 `恋_woman(S).vmd`（13,565 个骨骼键、2,964 帧）；
  `graphics_api_motion_command_ab` 在 0/988/1976/2964 帧 A/B 逐字节一致，
  model-only 帧 0 与末帧字节不同。
- 同时修复真实 VMD 的兼容问题：15 字节定长字段可能截断 CP932 多字节名称，
  `MotionName` 现在只丢弃末尾悬空 lead byte，中间非法序列仍拒绝。

验证：

- 54 个 graphics CTest：53 通过、1 个窗口测试 skip；
- 41 个 rhi CTest：34 通过、7 个依赖调试层的测试 skip；
- `graphics_api_motion_command_ab` 真实 VMD 512×512 输出 A/B max diff 0。

M6 边界：

- 图编译器只做单队列、同一 `RenderFrame` 内的调度；没有 compute/跨队列。
- 生命周期和别名候选是诊断数据，尚未把两个目标身份重写成同一原生分配。
- 原生 barrier 仍由后端根据 Pass 资源状态推导；图编译器保证调度后声明完整。
- 窗口 Present 仍是独立环境问题。

### 9.234 M6 纹理拷贝（2026-12-05）

已完成：

- `rhi::FrameCopy` 与 `FramePass.copy`：独立于 attachment/draw 的精确拷贝 Pass；
- `Device::CopyTexture` 与 `Capabilities.copyTexture`：
  - D3D11：`CopySubresourceRegion`；
  - D3D12：`CopyTextureRegion` + copy source/dest barrier；
  - Vulkan：`vkCmdCopyImage` + transfer/color-attachment barrier；
  - Metal：`MTLBlitCommandEncoder`；
  - Null：字节级契约实现；
  - D3D9 不实现，能力为 false。
- `SceneRenderer` 在 `Prepare` 预检 copy 能力，`Submit` 在 render pass 之间执行拷贝；
- 公共 `CommandBuffer::CopyTexture` 已从 `copy_texture_not_implemented` 接通；
- `FrameGraph` 把 copy 目标视为写，保留 copy 源资源，不把 copy 与 draw Pass 合并；
- 拷贝后通过 `RenderPassState::MarkInitialized` 标记目标，后续 `Load`/采样/`finalColor` 可正常使用；
- `graphics_api_copy_texture`（Vulkan 真实回读）与 `rhi_copy_texture`（Null）覆盖字节一致；
- `graphics_api_frame` 覆盖 CommandBuffer → FrameCompiler → RenderFrame 的 copy 编译。

约定：

- 源：不可变 RGBA8、非 sRGB、第 0 层；
- 目标：RGBA8、单采样、1 个 mip、颜色附件，尺寸与源第 0 层一致；
- 不做格式转换、缩放、MSAA resolve 或 mip 链拷贝；
- copy 源纹理必须是 `RenderFrame.resources` 中的不可变纹理，不能是 RenderTarget。

**迁移原则**：

- 旧 `RenderFrame` 路径保留到 M7；新 API 先并行，不替换默认。
- 每个阶段只迁一个绘制族或一个后端，A/B 通过再扩大。
- 失败回退沿用现有编辑器策略（同帧 DX9/旧路径），不新增隐式降级。
- 迁移期间允许内部 `ImportRenderFrame` 适配器，但必须在 M7 前删除。

---

## 10. 风险与开放问题

| 风险 | 说明 | 缓解 |
| --- | --- | --- |
| 语义漂移 | Unity 的隐式活动目标/错误策略与本设计不同 | 文档明确差异；A/B 以本项目基线为准 |
| 调度与 Present | `ExecuteCommandBuffer` 只调度；Submit/Present 由宿主固定 | 帧作用域 + Submit + Present；测试断言帧数 |
| 资源生命周期 | 命令快照可多次调度，但 GPU 资源可能在途 | 命令快照与 GPU 资源分离；资源用 fence |
| 图优化正确性 | 合并/Store 裁剪可能改变像素 | 分项开关；逐字节 A/B；输出重新校验 |
| MME/DX9 | 可移植 MME 依赖现有 lowering；DX9 旧路径不在 RHI | MME 继续走旧路径；新 API 只接可移植子集 |
| 性能开销 | 录制/编译/句柄查表增加 CPU | 池化、缓存编译结果、统计门槛 |
| 权限迁移 | 大量现有代码 include RHI | 分阶段迁移；内部诊断目标；CI 扫描 |
| 线程 | 单渲染线程，录制者可能多线程 | 单写者规则；跨线程提交只允许复制后的缓冲区 |
| API 膨胀 | 一次接太多 Unity 命令 | 按命令族分批；不支持明确失败 |

**开放问题（M1 前需定稿）**：

1. 默认目标：`BeginFrame` 的 `defaultTarget` 是否足够？还是每条命令都必须显式目标？本文倾向"显式优先，帧作用域兜底"。
2. `RenderFrame` 是否扩展为通用 `CopyPass`，还是用全屏 shader 模拟 `CopyTexture`？
   - 已定：使用独立 `FramePass.copy` / `FrameCopy`，只支持 RGBA8 精确拷贝；格式转换仍不在 RHI 内做。
3. 全局常量/纹理是编译期烘焙进 draw，还是新增 frame-global 绑定？
4. `GraphicsFence` 是否暴露 `Wait`（会阻塞渲染线程）？本文倾向只给测试/导出用，业务层不暴露。
5. Submit 失败时，已调度的帧命令流是丢弃还是保留供诊断？本文倾向"默认丢弃 + debug dump 保留一份"。
6. 多 context（编辑器视口 + 导出）如何共享资源？本文倾向默认隔离，显式共享需要单独接口。

---

## 11. 源码与文档索引

| 文件 | 作用 |
| --- | --- |
| [`docs/architecture/UNITY_RENDERING_API_REFERENCE.md`](UNITY_RENDERING_API_REFERENCE.md) | Unity 四对象语义参考 |
| [`docs/architecture/RENDERING_API_TEST_PLAN.md`](RENDERING_API_TEST_PLAN.md) | 单元测试、A/B、CI 与验收 |
| [`code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp) | 现有帧/资源生命周期 |
| [`code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp) | 现有 Pass 图 IR |
| [`code/src/render/rhi/rhi_frame_passes.cpp`](../../code/src/render/rhi/rhi_frame_passes.cpp) | 帧图校验、MSAA 变换 |
| [`code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_render_graph.hpp) | 帧图依赖、调度、优化 API |
| [`code/src/render/rhi/rhi_render_graph.cpp`](../../code/src/render/rhi/rhi_render_graph.cpp) | 帧图编译器实现 |
| [`code/src/render/rhi/include/mikudancestudio/rhi_scene_preview.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_scene_preview.hpp) | 现有控制器（未来宿主内部化） |
| [`code/src/render/frame_scene.cpp`](../../code/src/render/frame_scene.cpp) | 现有帧选择与回退 |
| [`code/src/render/scene_frame_producer.cpp`](../../code/src/render/scene_frame_producer.cpp) | 现有编辑/导出帧生产 |
| [`docs/architecture/RHI_DESIGN_OVERVIEW.md`](RHI_DESIGN_OVERVIEW.md) | 现有 RHI 分层与不变量 |
