# Unity 2021.3 渲染上层 API 参考：CommandBuffer / Graphics / SystemInfo / CommandBufferPool

> 目的：为 MikuDanceStudio 的 Graphics 封装层提供**语义基线**。
> 版本：Unity 2021.3 LTS Scripting API；`CommandBufferPool` 取自 Core RP Library 12.1.15。
> 本文以 **URP/SRP** 为主；Built-in 的 `CameraEvent`/`LightEvent` 只作废弃背景；`Graphics` 的立即接口保留作对照。
> 本文是行为参考，不是 Unity 兼容承诺；不复刻 Unity 内部实现，也不复制其代码。
> 官方来源见文末。

## 0. 四个对象的分工

| 对象 | 角色 | 关键问题 |
| --- | --- | --- |
| `CommandBuffer` | **录制**：把渲染命令按顺序写进一个 CPU 对象 | 记录什么、何时执行、执行几次、谁能改 |
| `Graphics` | **执行**：立即提交命令缓冲区，或直接画（URP 主路径用 context 调度） | 何时执行、是否阻塞、是否呈现、能否异步 |
| `SystemInfo` | **查询**：设备/格式/上限能力 | 查询是否稳定、是否每帧可用、未知值怎么表达 |
| `CommandBufferPool` | **复用**：避免每帧新建命令缓冲区 | 何时可复用、调度后是否安全 |

```text
CommandBufferPool.Get()
        │
        ▼
   CommandBuffer ── 录制命令 ──▶ Graphics.ExecuteCommandBuffer()
        ▲                                  │
        │                                  ▼
        └──────── Release() ◀──── GPU / FrameCompiler
```

`SystemInfo` 是旁路：在录制前后回答"这个格式/采样数/上限能不能用"，不参与命令流。

---

## 1. CommandBuffer

### 1.1 定位

Unity 的定义是"要执行的图形命令列表"：设置渲染目标、绘制网格、Blit、Dispatch 等。它可以：

- 在 SRP/URP 中通过 `ScriptableRenderContext.ExecuteCommandBuffer` **调度**，在 `Submit` 时执行（本项目主路径）；
- 通过 `Graphics.ExecuteCommandBuffer` **立即执行**（工具/立即模式）；
- 通过 `Graphics.ExecuteCommandBufferAsync` 在异步计算队列执行。

官方文档明确：**命令缓冲区可以被创建一次、执行多次**。

### 1.2 生命周期与基本成员

| 成员/操作 | 语义 |
| --- | --- |
| `new CommandBuffer()` | 创建空缓冲区 |
| `name` | 缓冲区名称；命名缓冲区通常会带 profiling marker |
| `sizeInBytes` | 当前缓冲区大小（只读，近似原生存储） |
| `Clear()` | 移除全部已记录命令，变回空缓冲区 |
| 执行 | 由 `Graphics` 立即触发，或由 SRP 上下文调度到 `Submit` |
| 复用 | `Clear()` 后可重新录制；也可在资源仍有效时重复执行 |
| 释放 | 缓冲区由 Unity 管理；官方文档没有要求手动释放，实际项目通常交给池/GC |

**注意**：`Clear()` 只清命令，不改变外部资源，也不重置"当前渲染目标"这类执行期状态；执行期的目标保存/恢复由命令本身决定。

### 1.3 三条执行路径

本项目只参考 **SRP/URP** 路径，不采用 Built-in Render Pipeline 的 `CameraEvent` / `LightEvent` 调度。后者是旧管线的扩展点，URP 的等价模型是"渲染 Pass 列表 + 上下文调度 + Submit"。

| 路径 | 入口 | 适用场景 | 执行时机 |
| --- | --- | --- | --- |
| 立即 | `Graphics.ExecuteCommandBuffer` | 工具、立即模式、少量手动渲染 | 调用点，按命令顺序 |
| SRP 调度（主路径） | `ScriptableRenderContext.ExecuteCommandBuffer` | URP/HDRP 的 Pass | `ScriptableRenderContext.Submit` |
| 异步 | `Graphics.ExecuteCommandBufferAsync` | 异步计算 | 选定 compute 队列 |

SRP 的关键语义（官方文档）：

- `ExecuteCommandBuffer` **只是把命令缓冲区注册到上下文的内部命令列表**；真正执行发生在 `Submit`。
- 如果后续的 `DrawRenderers`/`DrawShadows` 依赖命令缓冲区里设置的状态（例如视图矩阵），必须先 `ExecuteCommandBuffer`，再调用这些绘制方法。
- 官方示例在 `ExecuteCommandBuffer` 之后立即 `Clear()` 缓冲区，说明上下文已经持有命令快照；CPU 侧可以继续复用该缓冲区。

### 1.4 录制语义

1. **有序**：命令按记录顺序执行；没有自动重排、自动屏障或自动状态排序。
2. **CPU 侧**：录制只写命令；真正执行发生在提交时。
3. **目标保存/恢复**：执行 `SetRenderTarget` 不需要手动保存当前目标；命令缓冲区执行结束后，Unity 会恢复执行前的外部渲染目标。
4. **显式 load/store**：`SetRenderTarget` 的 `RenderBufferLoadAction` / `RenderBufferStoreAction` 决定是否保留旧内容、是否写回；颜色和深度可以分别指定。
5. **MRT**：`SetRenderTarget` 支持颜色数组；`SystemInfo.supportedRenderTargetCount` 给出上限。
6. **子资源**：可以指定 mip、cubemap face、3D/array slice。
7. **颜色空间**：线性空间下要注意 `GL.sRGBWrite` 与目标 sRGB 状态；Unity 文档明确提醒"当前状态可能不是你以为的状态"。

### 1.5 命令族

Unity 2021.3 的 `CommandBuffer` 方法很多，按职责可分为：

| 族 | 代表方法 | 说明 |
| --- | --- | --- |
| 渲染目标/Pass | `SetRenderTarget`、`ClearRenderTarget`、`SetViewport`、`EnableScissorRect`、`SetWireframe` | 建立渲染目标与视口；load/store 在这里表达 |
| 绘制 | `DrawMesh`、`DrawMeshInstanced`、`DrawMeshInstancedIndirect`、`DrawProcedural`、`DrawRenderer`、`DrawRendererList` | 记录绘制；不是立即画 |
| 计算 | `DispatchCompute`、`SetCompute*Param`、`SetComputeConstantBufferParam` | 计算着色器与参数 |
| 光追 | `BuildRayTracingAccelerationStructure`、`DispatchRays`、`SetRayTracing*` | 仅部分平台/管线 |
| 拷贝/解析 | `Blit`、`CopyTexture`、`ConvertTexture`、`CopyBuffer`、`CopyCounterValue`、`GenerateMips`、`ResolveAntiAliasedSurface` | GPU 拷贝、格式转换、mip 生成 |
| 临时目标 | `GetTemporaryRT`、`GetTemporaryRTArray`、`ReleaseTemporaryRT` | 池化临时纹理；执行结束未释放会被清理 |
| 全局状态 | `SetGlobalTexture`、`SetGlobalVector/Matrix/Float/Int/Color/Buffer`、`Enable/DisableKeyword` | 全局着色器属性与关键字 |
| 相机矩阵 | `SetViewMatrix`、`SetProjectionMatrix`、`SetViewProjectionMatrices`、late-latch | 手动相机矩阵/立体 |
| 性能标记 | `BeginSample`、`EndSample` | Profiler 区间 |
| 同步 | `CreateGraphicsFence`、`CreateAsyncGraphicsFence`、`WaitOnGraphicsFence`、`WaitOnAsyncGraphicsFence` | GPU 队列同步 |
| 异步回读 | `RequestAsyncReadback*`、`WaitAllAsyncReadbackRequests` | GPU→CPU 异步读回 |
| 插件 | `IssuePluginEvent`、`IssuePluginEventAndData`、`IssuePluginCustomBlit` | 原生插件回调 |
| 缓冲区数据 | `SetBufferData`、`SetBufferCounterValue`、`SetBufferCounterValue` | 上传/重置 buffer |
| 杂项 | `Clear`、`SetExecutionFlags`、`SetInstanceMultiplier`、`SetInvertCulling` | 生命周期与执行提示 |

这些族的共同点：**它们只写命令，不做同步、不做资源生命周期管理、不做能力检查**（部分错误在执行期才暴露）。

### 1.6 关键命令的细节

#### `SetRenderTarget`

- 目标可以是 `RenderTexture`、`GetTemporaryRT` 创建的临时纹理，或内置临时目标（`BuiltinRenderTextureType`）。
- 单目标、颜色数组（MRT）、深度、mip/face/slice 都有重载。
- 多目标重载默认把 mip/face/slice 设为 0/Unknown/0；单目标重载沿用 `RenderTargetIdentifier` 里的值。
- **执行结束会恢复外部渲染目标**，不需要手动保存。
- 文档明确：`RenderTargetIdentifier.Clear` 不支持；用 `ClearRenderTarget` 代替；支持 clear load action 的 API 会把它优化掉。
- 线性空间下，目标 sRGB 状态需要自己保证。

#### `ClearRenderTarget`

在"当前渲染目标"上清颜色/深度/模板。它不是一个独立 Pass，仍依附于最近一次 `SetRenderTarget`。

#### `DrawMesh`

参数包括 mesh、矩阵、材质、submesh、shader pass、`MaterialPropertyBlock`。记录时不会立即绘制；执行时使用当时的材质/属性。

`DrawMeshInstanced` 的文档特别说明：

- 若 `Material.enableInstancing == false`，不会在记录时抛异常，而是执行时记录错误并跳过该次绘制；
- 若平台不支持实例化，记录/执行会抛 `InvalidOperationException`。

这说明 Unity 的错误策略是**部分提前、部分执行期**；本项目的设计会选择更严格的全流校验。

#### `Blit`

`CommandBuffer.Blit` 与 `Graphics.Blit` 语义相同：

1. 把当前渲染目标设为 `dest`；
2. 把 `source` 传给材质的 `_MainTex`；
3. 用材质着色器画一个全屏面。

注意事项：

- `Blit` 会改变 `RenderTexture.active`；之后还要用旧目标就要自己保存。
- **不要 src == dst**，行为未定义；需要双缓冲。
- 线性空间下要先设置 `GL.sRGBWrite`。
- 文档建议：如果目标旧内容不需要保留，显式 `SetRenderTarget` 设置 load/store，再把 `Blit` 的 dest 设为 `CurrentActive`，可以避免不必要的 load。

#### `GetTemporaryRT` / `ReleaseTemporaryRT`

- `GetTemporaryRT(nameID, ...)` 创建临时 RT，并把它设为全局着色器属性。
- 用 `ReleaseTemporaryRT(nameID)` 释放。
- **执行结束（相机渲染或 `Graphics.ExecuteCommandBuffer`）时，未显式释放的临时纹理会自动移除**。
- 临时 RT 可以 `SetRenderTarget` 或 `Blit`；执行结束会恢复外部目标。

这是"作用域临时资源"的雏形：编译器可以据此做生命周期分析和别名。

#### `CopyTexture`

- GPU 侧拷贝；若两者 `isReadable == true`，还会做 CPU 侧拷贝。
- 源/目标区域要求格式、尺寸、MSAA 一致（或兼容格式）。
- 压缩格式对区域拷贝有额外限制（块对齐）。
- 深度-only RT 必须整张拷贝。
- 是否支持某种组合取决于 `SystemInfo.copyTextureSupport`。

#### `GenerateMips`

- RT 必须有 mipmap，且关闭自动生成。
- **D3D9 上手动生成 mip 是 no-op**；这是"能力差异必须查询"的典型例子。

#### `DispatchCompute`

记录一次 compute kernel dispatch，工作组数可直接给或从 buffer 间接读取。

#### `CreateGraphicsFence` / `WaitOnGraphicsFence`

- Fence 在"此前的 Blit/Clear/Draw/Dispatch/拷贝"之后穿过；`stage` 可选择顶点/像素阶段之后。
- 不支持 fence 的平台：fence 无功能，`WaitOnAsyncGraphicsFence` 等变成 no-op；用 `SystemInfo.supportsGraphicsFence` 判断。

### 1.7 异步执行

`Graphics.ExecuteCommandBufferAsync(buffer, queueType)` 把整个缓冲区放到异步计算队列。官方文档要求**缓冲区里的所有命令都必须是异步队列允许的类型**，否则会记录错误并在编辑器显示。

允许的命令（2021.3 文档列出的完整集合）：

```text
BeginSample, CopyCounterValue, CopyTexture, CreateGraphicsFence,
DisableShaderKeyword, DispatchCompute, EnableShaderKeyword, EndSample,
GetTemporaryRT, GetTemporaryRTArray, IssuePluginEvent, ReleaseTemporaryRT,
SetComputeBufferData, SetComputeBufferParam, SetComputeFloatParam,
SetComputeFloatParams, SetComputeIntParam, SetComputeIntParams,
SetComputeMatrixArrayParam, SetComputeMatrixParam, SetComputeTextureParam,
SetComputeVectorParam, SetComputeVectorArrayParam, SetGlobalBuffer,
SetGlobalColor, SetGlobalFloat, SetGlobalFloatArray, SetGlobalInt,
SetGlobalMatrix, SetGlobalMatrixArray, SetGlobalTexture, SetGlobalVector,
SetGlobalVectorArray, WaitOnGraphicsFence
```

保证：

- 同一缓冲区的命令在同一队列执行；
- 平台不支持异步计算队列时，回退到图形队列；
- 能力用 `SystemInfo.supportsAsyncCompute` 查询。

### 1.8 错误、线程与性能

**错误**：Unity 的做法分三类——

- 记录期能发现的：抛异常或立即报错（例如平台不支持实例化）；
- 执行期才发现的：记录错误并跳过该命令（例如材质未开启实例化）；
- 平台相关的：静默 no-op 或近似（例如 D3D9 的 `GenerateMips`、不支持 fence 的平台）。

**线程**：2021.3 官方文档没有承诺 `CommandBuffer` 的线程安全。稳妥假设是"单线程录制、单线程执行"；本项目会把它写成显式规则。

**性能**：

- 录制本身有 CPU 与内存成本；`sizeInBytes` 可用于预算。
- 每帧新建缓冲区会增加 GC/原生分配；这正是 `CommandBufferPool` 存在的原因。
- 命令顺序不会被自动优化；状态切换、重复绑定、重复目标切换都由录制者负责。

### 1.9 URP/SRP 的调度模型（本项目主参考）

URP 把一帧拆成"渲染器 + Pass 列表"：

| 对象 | 职责 | 与本项目的关系 |
| --- | --- | --- |
| `ScriptableRenderer` | 描述一帧的渲染策略、Pass 列表、Renderer Feature | 对应未来的 `FrameCompiler`/`RenderGraph` 的帧级调度 |
| `ScriptableRenderPass` | 一个逻辑 Pass：配置目标、执行绘制、清理资源 | 对应 `CommandBuffer` 的一段录制 + 编译后的 `FramePass` |
| `ScriptableRenderContext` | 注册命令/绘制、最终 `Submit` | 对应 `Graphics` 的帧作用域与 `Submit` |
| `CommandBufferPool` | 每个 Pass 取/还命令缓冲区 | 对应本项目的 `CommandBufferPool` |

URP Pass 的典型代码骨架（示意）：

```csharp
public override void Execute(ScriptableRenderContext context, ref RenderingData data)
{
    var cmd = CommandBufferPool.Get("MyPass");
    try
    {
        cmd.Clear();
        // record: draw / blit / set state ...
        context.ExecuteCommandBuffer(cmd);   // 调度，不立即执行
    }
    finally
    {
        CommandBufferPool.Release(cmd);      // 上下文已持有快照
    }
}
// context.Submit() 由渲染器/管线在帧末统一调用
```

URP Pass 的典型生命周期：

```text
Configure(cmd, cameraDesc)        // 配置目标/清屏；用 ConfigureTarget/ConfigureClear
OnCameraSetup(cmd, ref data)      // 相机相关设置
Execute(context, ref data)        // 录制命令，context.ExecuteCommandBuffer(cmd)
OnCameraCleanup(cmd)              // 释放临时资源
```

几个来自 URP 文档的硬约束：

- `ScriptableRenderPass.Configure` 负责目标与清屏；文档明确说 **不要直接调用 `CommandBuffer.SetRenderTarget`**，而应使用 `ConfigureTarget` / `ConfigureClear`。
- `Execute` 里通过 `ScriptableRenderContext` 发起绘制；命令在 `Submit` 时执行。
- 每个 Pass 通常 `CommandBufferPool.Get()` → 录制 → `context.ExecuteCommandBuffer(cmd)` → `CommandBufferPool.Release(cmd)`；因为 `ExecuteCommandBuffer` 已持有快照，`Release` 可以在调度后立即发生。
- URP 12.1（Unity 2021.3）**没有** RenderGraph；RenderGraph 是后续版本才进入 URP 的。本项目要在自己的编译器里实现"先录制、后建图"的能力，而不是复刻某个 Unity 版本的内部实现。

这个模型直接决定了本项目的取舍：

1. 主路径是**帧内调度 + 帧末 Submit**，不是每条命令立即提交。
2. `CommandBuffer` 是 Pass 的录制载体；Pass 的目标配置应通过结构化的 `RenderTargetBinding` 表达，而不是散落的隐式状态。
3. 只有拿到整帧的命令流，编译器才能做 Pass 合并、临时资源别名和屏障规划。
4. `Graphics.ExecuteCommandBuffer` 的立即语义保留给工具/诊断，不作为主路径。

### 1.10 对封装层的启示

**采用**：

- 有序命令列表、显式 `SetRenderTarget`/load-store、临时 RT、fence、异步队列。
- "执行多次"的语义；SRP 调度会复制命令快照，之后可 `Clear`/回池。
- `Clear()` 后复用的模式。

**改变**：

- 本项目在 `Execute` 前做**全流校验**，不支持的命令明确失败，而不是执行期跳过。
- 不暴露 `RenderTexture.active` 这类隐式全局状态；目标必须显式或由宿主帧作用域提供。
- 能力查询与命令执行使用同一个设备上下文快照，避免"查询的是 A 设备、执行的是 B 设备"。

---

## 2. Graphics

### 2.1 定位

`UnityEngine.Graphics` 是"对绘制函数的原始接口"，静态类。两层含义：

1. **立即绘制**：`DrawMeshNow`、`DrawProceduralNow`、`SetRenderTarget`、`Blit`、`CopyTexture` 等；
2. **执行命令缓冲区**：`ExecuteCommandBuffer`、`ExecuteCommandBufferAsync`。

它不是相机系统，也不是 SRP；它不决定"什么时候渲染相机"，只提供"现在画什么"的入口。

在 URP 中，Pass 通常不直接用 `Graphics.ExecuteCommandBuffer`，而是用 `ScriptableRenderContext.ExecuteCommandBuffer` 调度、在 `Submit` 执行；`Graphics.ExecuteCommandBuffer` 更适合工具/立即模式。

### 2.2 `ExecuteCommandBuffer`

```csharp
public static void ExecuteCommandBuffer(CommandBuffer buffer);
```

官方描述：**执行命令缓冲区；缓冲区里的所有命令会立即执行。**

> URP 主路径不直接用它：URP Pass 通过 `ScriptableRenderContext.ExecuteCommandBuffer` 调度，在 `Submit` 执行。本项目为了整帧建图，把同名 API 定义为"调度"；立即语义放在 `ExecuteCommandBufferImmediate`。详见[封装层设计](RENDERING_API_ENCAPSULATION.md)。

语义要点：

- "立即"指在调用点按顺序执行，不是等 GPU 完成；CPU 返回后 GPU 可能仍在跑。
- 它不会自动 Present；画到哪个目标由命令里的 `SetRenderTarget` 或当前活动目标决定。
- 它可以被多次调用；每次都会重新执行缓冲区里的命令。
- 它与 `ScriptableRenderContext.ExecuteCommandBuffer` 的区别是：前者在调用点立即执行，后者只注册到上下文、在 `Submit` 执行。

### 2.3 `ExecuteCommandBufferAsync`

```csharp
public static void ExecuteCommandBufferAsync(CommandBuffer buffer, ComputeQueueType queueType);
```

- 整个缓冲区在异步计算队列执行；
- 只允许异步安全的命令（见 1.7）；
- 同一缓冲区保证同一队列；
- 平台不支持异步队列时回退图形队列；
- 非法命令会被报告；不要依赖"部分执行"或静默降级。

### 2.4 立即绘制 API

| API | 语义 | 注意 |
| --- | --- | --- |
| `DrawMeshNow` | 立即画一个 mesh，使用当前 `Material.SetPass` 的着色器 | 不做逐像素光照、不投射/接收实时阴影；不是"排队到帧末" |
| `DrawProceduralNow` | 立即画程序化几何 | 同上，依赖当前状态 |
| `SetRenderTarget` | 设置当前渲染目标 | 与 `RenderTexture.active` 等价；支持 MRT/mip/face/slice |
| `Blit` | 全屏拷贝/材质 Blit | 会改 `RenderTexture.active`；src==dest 未定义 |
| `CopyTexture` | GPU 拷贝 | 规则同 `CommandBuffer.CopyTexture` |
| `DrawTexture` | 屏幕坐标画纹理 | 面向 GUI/简单叠加 |
| `RenderMesh*` / `RenderPrimitives*` | 带参数的即时/延迟绘制 | 2021.3 有多个重载 |

**`DrawMeshNow` vs `CommandBuffer.DrawMesh`**：

- `DrawMeshNow` 是立即执行，必须已经设置好材质 pass、目标、视口；
- `CommandBuffer.DrawMesh` 是记录，执行时才使用材质/目标；
- 两者都不做完整光照/阴影集成；完整集成要用 `Graphics.DrawMesh` 或渲染管线。

### 2.5 只读状态

`Graphics.activeColorBuffer`、`activeDepthBuffer`、`activeColorGamut`、`activeTier`、`preserveFramebufferAlpha` 等是查询/只读状态。它们反映"当前活动目标/平台"，不是命令。

### 2.6 对封装层的启示

**采用**：

- `Graphics` 作为唯一执行入口；
- 帧内调度 + `Submit`（URP 主路径）；
- 立即版本保留给工具/诊断；
- 异步版本 + 允许命令集合。

**改变**：

- 不使用 Camera/Light 事件，也不实现 Built-in 事件枚举；由应用/宿主显式调度。
- `ExecuteCommandBuffer` 返回调度结果；`Submit` 返回 fence，调用者可查询完成。
- 没有隐式 `RenderTexture.active`；目标必须显式或由帧作用域提供。

---

## 3. SystemInfo

### 3.1 定位

`UnityEngine.SystemInfo` 是静态能力查询类：回答"底层平台/硬件支持什么"，例如：

- 支持哪些 RenderTexture 格式；
- 最大纹理尺寸、MRT 数量、常量缓冲对齐；
- 是否支持 compute、instancing、async compute、fence；
- 图形 API 类型、设备名、显存、着色器级别；
- 平台约定（UV 原点、反向 Z、load/store action 是否生效）。

它不是渲染命令，也不分配资源；它是"决策输入"。

### 3.2 属性分类

Unity 2021.3 的 `SystemInfo` 属性很多，按用途分组：

| 类别 | 代表属性 | 用途 |
| --- | --- | --- |
| 设备/OS | `deviceType`、`deviceName`、`deviceModel`、`operatingSystem`、`operatingSystemFamily`、`processorCount`、`processorFrequency`、`processorType`、`systemMemorySize` | 平台识别、诊断、降级策略 |
| 图形 API/设备 | `graphicsDeviceType`、`graphicsDeviceName`、`graphicsDeviceVendor`、`graphicsDeviceVendorID`、`graphicsDeviceID`、`graphicsDeviceVersion`、`graphicsMemorySize`、`graphicsShaderLevel`、`graphicsMultiThreaded`、`renderingThreadingMode` | 后端识别、能力基线、报告 |
| 尺寸/数量上限 | `maxTextureSize`、`maxCubemapSize`、`maxTexture3DSize`、`maxTextureArraySlices`、`maxGraphicsBufferSize`、`maxComputeWorkGroupSize*`、`maxComputeBufferInputs*`、`supportedRenderTargetCount`、`supportedRandomWriteTargetCount`、`constantBufferOffsetAlignment`、`maxAnisotropyLevel` | 分配前校验、效果可用性 |
| 图形特性 | `supportsComputeShaders`、`supportsInstancing`、`supportsAsyncCompute`、`supportsAsyncGPUReadback`、`supportsGeometryShaders`、`supportsTessellationShaders`、`supportsShadows`、`supportsMultisampledTextures`、`supportsMultisampleAutoResolve`、`supportsMultisampleResolveDepth`、`supports2DArrayTextures`、`supports3DTextures`、`supports3DRenderTextures`、`supportsCubemapArrayTextures`、`supportsSparseTextures`、`supportsSetConstantBuffer`、`supportsSeparatedRenderTargetsBlend`、`supportsStoreAndResolveAction`、`supportsGraphicsFence`、`supportsRayTracing`、`supportsMotionVectors`、`supportsMultiview`、`supportsConservativeRaster` | 功能开关、效果降级 |
| 格式/采样 | `copyTextureSupport`、`npotSupport`、`hdrDisplaySupportFlags`、`GetRenderTextureSupportedMSAASampleCount` | 格式与采样数决策 |
| 约定/行为 | `usesLoadStoreActions`、`usesReversedZBuffer`、`graphicsUVStartsAtTop`、`hasMipMaxLevel`、`hasHiddenSurfaceRemovalOnGPU`、`hasDynamicUniformArrayIndexingInFragmentShaders`、`supportsRawShadowDepthSampling`、`supportsTextureWrapMirrorOnce`、`supportsMipStreaming` | 坐标系/深度/采样约定 |
| 非图形 | `batteryLevel`、`batteryStatus`、`supportsAudio`、`supportsVibration`、`supportsAccelerometer`、`supportsGyroscope`、`supportsLocationService` | 本项目不纳入 Graphics `SystemInfo` |

### 3.3 方法

| 方法 | 语义 |
| --- | --- |
| `GetGraphicsFormat(DefaultFormat)` | 默认格式 → 平台 `GraphicsFormat` |
| `GetCompatibleFormat(GraphicsFormat, FormatUsage)` | 给定用途下最接近的可用格式 |
| `IsFormatSupported(GraphicsFormat, FormatUsage)` | 格式 + 用途是否支持 |
| `SupportsRenderTextureFormat(RenderTextureFormat)` | RT 格式是否支持 |
| `SupportsTextureFormat(TextureFormat)` | 纹理格式是否支持 |
| `SupportsBlendingOnRenderTextureFormat` | RT 格式是否可混合 |
| `SupportsRandomWriteOnRenderTextureFormat` | RT 是否可 UAV |
| `GetRenderTextureSupportedMSAASampleCount(RenderTextureDescriptor)` | 该 RT 描述下支持的 MSAA 采样数 |
| `SupportsVertexAttributeFormat` | 顶点属性格式/维度是否支持 |

### 3.4 语义与陷阱

1. **设备/平台级，不是逐帧状态**：这些值在设备生命周期内基本稳定；不应每帧/每 draw 查询。
2. **保守值**：`SystemInfo` 报告的是"可用能力"，可能比硬件理论能力保守；不能用它反推 API 上限。
3. **未知值**：字符串属性用 `SystemInfo.unsupportedIdentifier` 表示不支持；数值/布尔要有明确的"未知"约定。
4. **格式 × 用途**：同一格式在 render/sample/blend/readback 下支持不同；必须按用途查询。
5. **MSAA**：`supportsMultisampledTextures` 只是总开关；具体采样数要按格式/描述查询。
6. **上限不是内存保证**：`maxTextureSize` 等是维度/数量上限，不代表当前显存一定够。
7. **设备替换**：`SystemInfo` 没有"设备代际"参数；在可替换设备/多设备场景里，静态值可能过期（这是 Unity 全局 API 的局限）。
8. **平台差异**：`usesReversedZBuffer`、`graphicsUVStartsAtTop`、`usesLoadStoreActions` 等直接影响 shader/几何约定，必须显式转给渲染代码。

### 3.5 对封装层的启示

**采用**：

- 能力查询分类、格式 × 用途查询、保守值、未知值显式化；
- `GetRenderTextureSupportedMSAASampleCount` 这类"按描述查询"的接口。

**改变**：

- 本项目的 `SystemInfo` 绑定到 **GraphicsContext/设备快照**，而不是全局静态；
- 设备替换时递增代际并刷新，查询结果带 `epoch`；
- 只报告 RHI **已实现**的行为，不用 API 理论能力填充。

---

## 4. CommandBufferPool

### 4.1 定位

`CommandBufferPool` 属于 SRP Core（12.1.15），命名空间 `UnityEngine.Rendering`，程序集 `Unity.RenderPipelines.Core.Runtime`。它不是内置渲染管线的核心类，而是 URP/HDRP 用来复用命令缓冲区的工具。

API 很小：

```csharp
public static class CommandBufferPool
{
    public static CommandBuffer Get();
    public static CommandBuffer Get(string name);
    public static void Release(CommandBuffer buffer);
}
```

- `Get(name)`：取一个缓冲区并命名；命名缓冲区通常会隐式加 profiling marker。
- `Release(buffer)`：归还缓冲区。

### 4.2 使用模式

```csharp
var cmd = CommandBufferPool.Get("PostProcess");
try
{
    cmd.Clear();
    // record...
    context.ExecuteCommandBuffer(cmd);
}
finally
{
    CommandBufferPool.Release(cmd);
}
```

要点：

- **池化的是容器，不是 GPU 状态**；每次复用前应 `Clear()`。
- SRP 的标准模式是 `context.ExecuteCommandBuffer(cmd)` 后立即 `Release`：上下文已经持有命令快照；不要在 `Release` 后继续录制/使用该缓冲区。
- 不要 `Release` 后继续使用；不要重复 `Release`。
- 官方文档没有承诺 `Release` 会清空命令；安全做法是 `Get` 后显式 `Clear()`。

### 4.3 对封装层的启示

**采用**：

- 池化命令缓冲区，避免每帧分配；
- 命名用于 profiling。

**改变**：

- 本项目的池是 **调度快照感知**：`ExecuteCommandBuffer` 复制命令后即可 `Release`；池复用的是 CPU 容器，GPU 资源回收才用 fence。
- 池按线程/上下文隔离，避免跨设备复用。
- 提供 `PoolStats`（get/release/reuse/wait/bytes）用于 A/B 与回归。

---

## 5. Unity 与本项目目标 API 的对照

| 维度 | Unity 2021.3 | 本项目目标 | 原因 |
| --- | --- | --- | --- |
| 设备模型 | 全局当前设备，`SystemInfo` 静态 | 显式 `GraphicsContext`，`SystemInfo` 快照 | 多设备/设备替换/测试隔离 |
| 命令录制 | `CommandBuffer` 有序列表 | 同左 + 全流校验 | 失败原子化，避免半帧 |
| 执行 | 立即（`Graphics`）或调度（SRP context） | 帧内调度 + Submit 为主，立即版给工具 | 整帧可见，才能建图/优化 |
| 目标 | `RenderTexture.active` 隐式 + 命令内设置 | 显式目标或宿主帧作用域 | 去掉隐式全局状态 |
| 异步 | `ExecuteCommandBufferAsync` + 白名单 | 同左（后续里程碑） | 与 Unity 对齐 |
| 能力查询 | `SystemInfo` 静态属性 | `SystemInfoSnapshot` + 代际 | 设备替换不串味 |
| 池 | SRP `CommandBufferPool` | 调度快照池 | CPU 容器复用，不占 GPU fence |
| 错误 | 记录/执行期混合，部分跳过 | 执行前校验，明确失败 | 可回归、可回退 |
| 资源 | `Mesh`/`Material`/`RenderTexture` 对象 | 不透明句柄 + CPU 描述 | 不暴露 RHI/原生句柄 |
| 优化 | 录制者手动优化 | RenderGraph 编译器优化 | 自动合并/别名/屏障 |

---

## 6. 官方来源

- [CommandBuffer](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.CommandBuffer.html)
- [CommandBuffer.SetRenderTarget](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.CommandBuffer.SetRenderTarget.html)
- [CommandBuffer.Blit](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.CommandBuffer.Blit.html)
- [CommandBuffer.GetTemporaryRT](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.CommandBuffer.GetTemporaryRT.html)
- [CommandBuffer.ReleaseTemporaryRT](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.CommandBuffer.ReleaseTemporaryRT.html)
- [CommandBuffer.CopyTexture](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.CommandBuffer.CopyTexture.html)
- [CommandBuffer.GenerateMips](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.CommandBuffer.GenerateMips.html)
- [CommandBuffer.DispatchCompute](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.CommandBuffer.DispatchCompute.html)
- [CommandBuffer.CreateGraphicsFence](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.CommandBuffer.CreateGraphicsFence.html)
- [CommandBuffer.Clear](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.CommandBuffer.Clear.html)
- [Graphics](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Graphics.html)
- [Graphics.ExecuteCommandBuffer](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Graphics.ExecuteCommandBuffer.html)
- [Graphics.ExecuteCommandBufferAsync](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Graphics.ExecuteCommandBufferAsync.html)
- [Graphics.DrawMeshNow](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Graphics.DrawMeshNow.html)
- [Graphics.SetRenderTarget](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Graphics.SetRenderTarget.html)
- [SystemInfo](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/SystemInfo.html)
- [Command buffers manual](https://docs.unity3d.com/2021.3/Documentation/Manual/GraphicsCommandBuffers.html)
- [CommandBufferPool (Core RP 12.1.15)](https://docs.unity3d.com/Packages/com.unity.render-pipelines.core@12.1/api/UnityEngine.Rendering.CommandBufferPool.html)
- [ScriptableRenderContext.ExecuteCommandBuffer](https://docs.unity3d.com/2021.3/Documentation/ScriptReference/Rendering.ScriptableRenderContext.ExecuteCommandBuffer.html)
- [ScriptableRenderer (URP 12.1)](https://docs.unity3d.com/Packages/com.unity.render-pipelines.universal@12.1/api/UnityEngine.Rendering.Universal.ScriptableRenderer.html)
- [ScriptableRenderPass (URP 12.1)](https://docs.unity3d.com/Packages/com.unity.render-pipelines.universal@12.1/api/UnityEngine.Rendering.Universal.ScriptableRenderPass.html)

> 访问日期：2026-12-03。Unity 版本迭代可能改变具体 API；实施时以目标 Unity 版本与官方文档为准。
