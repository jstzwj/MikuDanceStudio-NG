# RHI 设计总览：一份可验证的 MMD 渲染边界

> 这份文档回答三个问题：RHI 想解决什么、它用什么结构解决、代价是什么。
> 结论来自当前源码（`code/src/render/rhi/include/mikudancestudio/rhi*.hpp`、`code/src/render/rhi/rhi_*.cpp`）与 `docs/RHI_*.md`；
> 具体测量范围与例外，以各专题文档为准。

## 0. 先看结论

RHI 不是一个"通用现代渲染器"，而是为 MMD 行为级移植服务的**可验证设备边界**。它由四条设计主线构成：

1. **数据与设备解耦**：CPU 只生产不可变快照（`id + version`），GPU 资源只是缓存。
2. **显式帧图**：一帧由有序 Pass 组成，附件访问、`load/store`、采样依赖全部写成数据。
3. **失败原子化**：先校验、后变更；不支持就在准备阶段返回明确原因，绝不画半帧。
4. **身份与完成令牌**：`device identity + epoch + handle generation + completion token` 回答"这是谁的数据、还能不能用、何时能释放"。

一句话概括：**把"画什么"做成不可变数据，把"怎么画"收敛到少量显式状态，把"何时能释放"交给完成令牌。**

![图 1 · RHI 的分层](../images/rhi-layers.png)

---

## 1. 设计目标：不是抽象，而是"可验证地换后端"

MMD v9.32 是 Direct3D 9 固定功能管线与 MME（FX9 效果）的重度用户。要把它移植到 DX11/DX12/Vulkan/Metal，难点不在"把三角形画出来"，而在：

- **像素行为必须可对照**：矩阵约定、舍入、Alpha、采样、深度、混合、描边、阴影，任何一项偏差都会在成品里被看见。
- **旧路径不能先删**：DX9 渲染器是最主要的已知正确参照物，必须保留为 oracle，逐绘制族迁移、逐帧比对。
- **CPU 资产不能绑死设备**：姿态、蒙皮、物理、材质都应在 CPU 侧可重放；设备替换或跨 API 切换后仍能重传。
- **效果生态极度异构**：MME 的 FX9 状态组合近乎无穷，不能承诺"任意效果都能跑在新后端上"。

因此接口刻意做得**窄而显式**：没有"隐式当前状态"，没有让调用方手写的资源屏障，也没有"万能 DrawMesh"。每个绘制都携带完整状态，每个 Pass 都声明读写，每个失败都有 `reason`。

> 这也是 `docs/rhi/RHI_INTERFACE_CONTRACT.md` 里那句话的含义：这是设计边界，不是渲染器替换。

这套形态不是从某个现成引擎照搬的。`RHI_ARCHITECTURE.md` 明确说明：只借鉴了 Unity 2021.3 `GfxDevice` 的职责分离（场景/图形数据与平台设备分离、能力与资源生命周期显式化），没有导入其代码、类型或许可。接口的"窄"来自 MMD 的验证需求，而不是抽象能力不足。

---

## 2. 分层：从宿主到后端

图 1 的读法：

| 层 | 代表 | 职责 | 不拥有 |
| --- | --- | --- | --- |
| 宿主 / 前端 | Win32 编辑器、Qt 编辑器、测试宿主 | 窗口、输入、时钟、播放、PMM 文档 | GPU 资源、帧命令 |
| 场景生产 | `SceneFrameProducer`、`RuntimeCpuSceneProducer`、`EditorSceneProducer` | 姿态/IK/物理/蒙皮/材质 → CPU 快照 | 设备、交换链、原生 API |
| 场景层 | `RenderFrame`、`SceneRenderer`、`PreparedModelFrame` | 校验、版本缓存、上传、提交、回收 | 原生句柄、窗口生命周期 |
| 设备契约 | `Device`、`RenderPassState`、`Swapchain`、`CreateBackendDevice` | 描述、句柄、能力、帧边界 | 场景语义、动画、MME |
| 后端适配 | Null / D3D9 / D3D11 / D3D12 / Vulkan / Metal | 把契约翻译成原生调用 | 另一后端的实现细节 |

### 2.1 RHI 之上：两层通用封装 + 宿主与策略

如果把 `Device` 视为 RHI 的底边界，那么它上面有**两层通用封装**（帧生命周期、窗口与呈现生命周期），再往上是宿主适配和 Win32 的策略层：

| 层 | 代表 | 所在库 | 职责 | 典型调用者 |
| --- | --- | --- | --- | --- |
| 场景层 | `SceneRenderer`、`PreparedModelFrame` | `mikudancestudio_rhi` | 版本缓存、Prepare/Submit/Collect、延迟释放 | 控制器、导出、CLI、测试 |
| 共享控制器 | `ScenePreviewController` | `mikudancestudio_rhi` | 设备/交换链/场景生命周期、缩放、暂停、后端切换、Present | Win32 / Qt / 独立宿主 |
| 宿主适配 | `EditorViewport`（Win32）、`qt::Viewport`（Qt）、`RunIndependentRhiPreview` | core / frontend_qt / main | 窗口、菜单、设置、输入；Win32 还负责同帧回退 | 应用主循环 |
| 策略（Win32） | `RenderFrameScene`（`frame_scene.cpp`） | core | 选择 RHI 或 DX9，失败回退 | 主循环 |

```text
RenderFrameScene / 宿主窗口
  └─ EditorViewport / qt::Viewport / independent host
      └─ ScenePreviewController         ← 窗口、呈现、设备切换
          └─ SceneRenderer              ← 帧、资源版本、延迟释放
              └─ Device / Swapchain     ← RHI 契约
                  └─ DX11 / DX12 / Vulkan / Metal / Null
```

三个边界要看清：

- **`ScenePreviewController` 不是必须的。** 离屏导出、`render_cli`、Qt 导出路径和多数测试直接构造 `SceneRenderer`，不创建交换链；控制器只服务"有窗口、要 Present"的场景。
- **没有统一的 `IRenderer` 接口。** Win32 和 Qt 各自持有自己的宿主类，DX9 旧路径也不实现 RHI 接口；Win32 的 RHI/DX9 分流在 `RenderFrameScene` 与宿主里，而不是靠虚函数多态。Qt 前端没有 DX9 旧路径，失败时显示错误面。
- **`Device` 不应被应用代码直接使用。** 正常路径最低只到 `SceneRenderer`；直接调用 `Device::Draw` 的只有测试、诊断工具和后端自身。

内容生产（`SceneFrameProducer`、`EditorSceneProducer`、`RuntimeCpuSceneProducer`、MME 前端）是**旁路**：它们只产出 `RenderFrame` / `ModelReplayStream`，不封装 RHI，也不持有设备。

两条反向流同样重要：

- **能力上行**：`Features()`、`ModelFeatures()`、`FormatFeatures()`、`ShaderFeatures()` 等告诉上层"这个适配器实际实现了什么"。
- **完成上行**：`CompletionToken` 让资源释放和缓冲复用可以推迟到 GPU 真正用完。

有两个容易误解的点，先澄清：

1. **DX9 适配器不是编辑器的 DX9 路径。** 编辑器选择 DX9 时走的是原有渲染器；`rhi_d3d9.cpp` 是通过 `CreateD3D9Device` 单独构造的"借用设备"适配器，用于诊断、覆盖层对照和小批量 parity。`BackendAvailable(Backend::D3D9)` 甚至返回 false——它不在正常后端选择列表里。
2. **`PreparedModelFrame` 不是第二个设备。** 它只是 CPU 侧已解析好 `Handle` 的命令快照；真正的提交仍由唯一的 `SceneRenderer` 完成。

---

## 3. 契约层：用描述和句柄取代原生指针

核心头文件是 [`rhi.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi.hpp)。它只包含标准库头，不包含 `Windows.h`、`d3d11.h`、`vulkan.h` 或 Metal 头。原生窗口也只是一个不透明 token（`NativeWindow{system, handle}`），由后端自行解释。

### 3.1 关键类型

| 概念 | 类型 | 作用 |
| --- | --- | --- |
| 后端 | `Backend{Null, D3D9, D3D11, D3D12, Vulkan, Metal}` | 显式选择，不静默替换 |
| 资源句柄 | `Handle{index, generation, device}` | 代际校验；销毁/复用后旧句柄失效 |
| 提交身份 | `SubmissionIdentity{device, epoch}` | 拒绝跨设备、跨 reset 的旧命令 |
| 完成令牌 | `CompletionToken{device, value}` | 延迟释放、缓冲复用、帧槽等待 |
| 设备状态 | `DeviceStatus{identity, epoch, state}` | Ready / ResetPending / Removed |
| 资源描述 | `BufferDesc`、`TextureDesc`、`RenderTextureDesc` | 不可变参数，显式用途 |
| 能力 | `Capabilities`、`ModelCapabilities`、`ShaderCapabilities`、`TextureFormatCapabilities` | "已实现行为"，不是 API 理论能力 |

`Handle` 的三元组是整套生命周期的基石：

```cpp
struct Handle {
    std::uint32_t index = 0, generation = 0;
    std::uint64_t device = 0;
    explicit operator bool() const { return generation != 0 && device != 0; }
};
```

`index` 定位槽位，`generation` 区分同一槽位的不同生命周期，`device` 拒绝"另一个设备"的句柄。三者缺一，延迟销毁或缓冲池就不安全。

### 3.2 `Device` 的接口分组

`Device` 看起来很大，但可以按职责分成七组：

1. **资源**：`CreateBuffer`、`CreateTexture`、`UploadTexture`、`BindTexture`、`Upload`、`Destroy`
2. **固定/模型管线**：`SetFixedPipeline`、`SetModelPipeline`、`Draw`、`DrawIndexed`
3. **通用着色器**：`PrepareShaderPipeline`、`SetShaderPipeline`、`BindShaderResources`
4. **显式 Pass / 目标**：`CreateRenderTexture`、`BeginRenderPass`、`EndRenderPass`、`GenerateRenderMips`、`CopyToFrameOutput`
5. **帧边界**：`BeginFrame`、`EndFrame`、`Present`、`ReserveFrameResources`
6. **历史/回读**：`CaptureHistory`、`RestoreHistory`、`ReadModelTarget`、`ReadRenderTexture`
7. **生命周期**：`Status`、`PrepareForReset`、`RestoreAfterReset`、`SignalCompletion`、`PollCompletion`、`WaitCompletion`

一个细节：`Record()` 在**录制时**给 draw 盖上 `SubmissionIdentity`，而不是执行时：

```cpp
NonIndexedDraw Record(NonIndexedDraw draw) const {
    const auto status = Status();
    draw.submission = {status.identity, status.epoch};
    return draw;
}
```

这样 `Draw`/`DrawIndexed` 可以在原生边界再次校验：设备换了、reset 过了，旧命令直接拒绝，而不是"画到新设备上"。

### 3.3 呈现是独立对象

`Swapchain` 与 `WindowSurfaceSource` 不属于 `Device`。窗口尺寸、健康状态、重建原因、`Present` 时序由交换链控制器负责；`Device` 只负责帧内渲染。这样做的直接好处是：**同一套场景代码可以只做离屏渲染**（`CreateOffscreenBackendDevice` 返回空交换链），测试不需要真实窗口。

---

## 4. 帧的三段式：Prepare / Submit / Collect

图 2 是整套设计里最值得记住的一张：**三段职责刻意不重叠**。

![图 2 · 一帧的三段式](../images/rhi-frame-lifecycle.png)

### 4.1 为什么拆成三段

如果"校验、上传、分配、提交"混在一个 `RenderFrame()` 里，任何一步失败都会留下半帧：目标已清、部分资源已建、部分 draw 已提交。下一帧要么带着脏状态继续，要么整设备重建。

拆开之后：

- **Prepare** 可以失败而不产生可见影响：校验、能力、预算全部通过后才开始上传和分配；失败则回滚本次借出的 `Handle`，旧 `PreparedModelFrame` 仍可提交。
- **Submit** 不做帧内容决策：不再校验图、不分配场景资源、不上传，只按已解析的顺序调用原生接口（仍会检查帧归属、generation 与提交身份）。唯一的例外是帧槽竞技场的物理扩容：它在 `BeginFrame` 内发生，且只针对已经完成的旧帧槽——这是"预留由 Prepare 决定、分配由后端延迟执行"的分工。
- **Collect** 不与 GPU 抢时间：轮询完成令牌，完成的资源销毁或入池；未完成的继续等。

### 4.2 实际调用序列

```text
Prepare(scene, stream/frame) -> PreparedModelFrame
  ├─ ValidateRenderFrame / ValidateModelReplay     // 纯 CPU，全帧
  ├─ 能力、格式、采样数、draw 上限、常量预算
  ├─ ReserveFrameResources(draws, constantBytes)    // 先预留，再上传
  ├─ 上传缺失的 (id, version)；失败回滚
  ├─ EnsureModelTarget / EnsurePresentationTarget
  └─ 创建缺失 RenderTexture，解析 Handle，产出快照

Submit(prepared) -> CompletionToken
  ├─ BeginFrame(clear)
  ├─ [epoch 变化时初始化 history 目标]
  ├─ 每个 Pass：BeginRenderPass -> 管线/绑定 -> Draw* -> EndRenderPass
  ├─ GenerateRenderMips（独立操作）
  ├─ CopyToFrameOutput(finalColor)（仅成功路径）
  ├─ EndFrame()
  └─ SignalCompletion()

Collect()
  └─ PollCompletion -> Destroy 或 spare 池

Present()   // 交换链控制器
```

### 4.3 几条硬规则

- **Prepare 不提交，Submit 不做场景资源分配/上传。** 帧槽扩容是后端内部、发生在已完成槽上的延迟动作，不属于"场景资源准备"。
- **同一 scene 的新 `Prepare` 让旧 `PreparedModelFrame` 失效。** 通过 `scene.generation` 比较实现；旧帧再提交返回 `superseded_prepared_frame`。
- **提交前校验 `IsCurrentSubmission`。** 设备身份或 epoch 不匹配，返回 `stale_prepared_frame`。
- **失败仍要收尾。** 即使某个 Pass 失败，`Submit` 也会走到 `EndFrame` 和 `SignalCompletion`（否则设备侧会留下未关闭的帧），但不会把该帧标记为成功，也不会据此推进 history。
- **正常帧没有 CPU 回读。** 回读只由测试或导出显式请求。

---

## 5. 资源模型：CPU 是不可变版本，GPU 只是缓存

图 3 把资源的一生拆成四段：CPU 版本、GPU 条目、句柄、回收状态。

![图 3 · 资源模型](../images/rhi-resources.png)

### 5.1 CPU 侧：版本而不是对象

`ModelReplayResource` 的关键字段：

```cpp
struct ModelReplayResource {
    VertexLayout vertexLayout;
    ReplayResourceKey key;        // { id, version }
    ReplayResourceKind kind;      // Vertices / Indices / Texture
    IndexFormat indexFormat;      // 索引宽度
    SnapshotBytes bytes;          // Seal() 后只读
    ModelTextureData texture;
};
```

规则很硬：

- 同一 `id` 的 `version` 只增；发布小于当前版本的内容会被拒绝。
- 同一 `version` 的字节不可变；内容变了就必须换版本。
- 同一 `id` 的 `kind` 不可变；顶点不能变成纹理。
- 纹理只缓存，不进入动态缓冲池；目标是独立命名空间，标识"可变的渲染产物"。

`SnapshotBytes` 的 `Seal()` 让帧、Pass、材质注册表共享同一份只读字节，避免每帧深拷贝大网格。

### 5.2 GPU 侧：条目、句柄与回收状态

`SceneRenderer` 为每个 `(id, version)` 维护一个 `Entry{cpu, handle, lastUse, buffer}`。句柄的物理生命周期是：

```text
新建/上传 -> 使用中 -> 退休（等 token） -> 完成 -> 复用或销毁
```

"使用中"不等于"当前版本"：旧版本仍可能被已提交的 GPU 工作引用，所以必须先等 `CompletionToken`，不能看"CPU 已经发布了新版本"就释放旧槽。

动态缓冲池的上限是 `BufferSlots = 4`（普通单版本流：单个逻辑 id，包含当前分配；显式同时发布多个版本时，上限提高到 "active + 1" 与 4 的较大者）：

- 复用必须匹配 scene、id、用途、字节数、索引格式，且该槽的提交已完成。
- 池满时只等待该资源最早的 token（上限 5 秒），不等待整个队列。
- 尺寸变化可以淘汰已完成的旧尺寸槽。
- 纹理不参与复用；目标由独立命名空间管理，`history` 只有 `FrameTarget` 显式声明时才跨帧存在。

### 5.3 各后端如何"晚点释放"

| 后端 | 回收方式 |
| --- | --- |
| DX11 | 即时上下文 + `WRITE_DISCARD`；驱动可能自行重命名，RHI 创建计数不等于显存分配次数 |
| DX12 | 每个动态 DEFAULT 缓冲保留匹配的 UPLOAD staging；复制完成才复用；DEFAULT 与 staging 各自按 fence 回收 |
| Vulkan | 每个资源记录最后使用的 timeline 值；`Destroy` 立即失效句柄、推进 generation，原生存储等该值完成 |
| Metal | 命令缓冲状态轮询 + 帧槽等待 |
| DX9 | 动态 default-pool 资源在 reset 时失效；静态/托管资源保留 |

另有一条独立的历史契约：`HistoryDesc` 描述尺寸、采样数、每样本/解析颜色与 sample pattern，`HistoryCapabilities` 声明后端是原生、驱动扩展还是 draw replay。只有全部前置条件（起始 clear、事件完整、资源版本齐全）满足时才允许恢复；未实现的后端返回 `Unsupported`，而不是"尽量近似"。它服务于**精确的 MSAA 历史捕获/恢复**与 INTZ 诊断；`screen.bmp` 的跨帧语义走的是 `FrameTarget.history`，是另一条路径。

数字感：DX12 与 Vulkan 的帧资源从 512 draw / 2 MiB 常量起步，按已准备帧增长到 8192 draw / 32 MiB；Metal 上限 4096 draw；DX12/Vulkan/Metal 都是 3 个帧槽。DX11 不设有限帧竞技场，靠流式上传。

---

## 6. Pass 图：把"何时读、何时写"写成数据

图 4 是一帧编辑场景的简化图（省略背景、附件与覆盖层）：Pass 顺序执行，虚线表示只读采样依赖。

![图 4 · 一帧的 Pass 图](../images/rhi-pass-graph.png)

### 6.1 `RenderFrame` 的结构

```cpp
struct RenderFrame {
    HistoryIdentity source;
    std::vector<FrameTarget> targets;
    std::vector<ModelReplayResource> resources;
    std::vector<FramePass> passes;
    std::uint64_t finalColor = 0;
};
```

- `targets`：可变渲染产物，声明格式、访问位（颜色/深度/可采样/可回读）、mip、采样数。
- `resources`：不可变上传版本。
- `passes`：有序执行；每个 Pass 声明颜色/深度附件、`load/store/clear`、`sampled` 依赖，或一个独立的 `generateMips` / `copy` 操作。
- `finalColor`：可选的最终 RGBA8 产物；提交后 GPU 拷贝到输出，不做 CPU 往返。

除 `RenderFrame` 外，旧的单目标 `ModelReplayStream` 仍是受支持的兼容路径；`SceneRenderer::Prepare` 会拒绝在其中执行 shadow draw，要求改用显式 Pass。

### 6.2 共享校验器

`RenderPassState` 被 Null 与 DX11/DX12/Vulkan/Metal 的实现共用（DX9 适配器是立即执行路径，不经过显式 Pass）。它在提交前拒绝：

| 规则 | 原因 |
| --- | --- |
| 附件尺寸/采样数不一致 | 原生 API 也不允许 |
| 同一 Pass 写的同时又采样 | feedback，结果依赖执行顺序 |
| Load 尚未初始化/已被丢弃的内容 | 内容未定义 |
| Discard load 却 Store | 不能承诺全附件都已写入 |
| `sampled` 未声明或句柄过期 | 依赖必须显式 |
| copy 源不是不可变 RGBA8 纹理，或目标不是同尺寸单采样 RGBA8 颜色目标 | 只能做精确拷贝 |
| `finalColor` 未初始化或不可 `CopySource` | 输出契约 |
| 非法 MSAA resolve、重复附件、嵌套 Pass | 图结构不合法 |

失败不改变任何内容状态；Null 与支持显式 Pass 的原生后端跑**同一套规则**——这是"可验证"的关键：很多错误在无 GPU 的测试里就能被抓住。

### 6.3 从有序 Pass 列表到帧图编译器

`RenderFrame` 仍是唯一的帧 IR，但生产者在交给 `SceneRenderer` 之前可以先经过
`CompileRenderGraph`。它不是另一套后端 API，而是对同一份显式 Pass 数据做一次
**依赖分析 + 调度 + 结构性优化**：

```text
RenderFrame（有序 Pass）
  → Access / Timeline（每个 Pass 读什么、写什么）
  → RAW / WAR / WAW 依赖边
  → 拓扑调度（保持所有依赖顺序）
  → Pass 合并 / 空 Pass 删除 / 中间 Store 裁剪
  → ValidateRenderFrame
  → RenderFrame（调度后的 Pass 顺序）
```

具体规则：

| 阶段 | 规则 |
| --- | --- |
| 写入 | 颜色/深度附件、`resolve` 目标、`generateMips` 目标、copy 目标 |
| 读取 | `sampled`、`load == Load` 的附件、`generateMips` 的源 mip、copy 源纹理、`finalColor` |
| 依赖 | 同一目标的 RAW/WAR/WAW 全部成边；同 Pass 读写同一目标仍由 `attachment_feedback` 拒绝 |
| 调度 | 只在依赖允许时重排；优先把写同一组目标的独立 Pass 拉近，便于后续合并 |
| 合并 | 同附件、前一个 Store、后一个 Load、无 resolve/sample/mips 的相邻 Pass |
| Store 裁剪 | 目标在两次写之间无人读，且后一次写不 Load 时，前一次 Store 改为 Discard；最后一次 Store、`finalColor`、history 保留 |
| 死代码 | 默认只删空 Pass；`preserveExternalTargets=false` 时才从 `finalColor`/history 反向裁剪不可达 Pass |
| 生命周期 | 记录每个目标的首/末 Pass、是否被读、最大同时存活数；别名候选只做统计，尚未重写资源身份 |

为什么仍然保留顺序列表作为输入和输出：

- MMD 的帧结构接近线性：阴影 → 场景 → 后处理 → 屏幕捕获；图编译器主要消除
  “独立 Pass 插在中间导致不能合并”以及“中间 Store 白写”这类确定性的浪费。
- 依赖边来自已经写进 `RenderFrame` 的附件/采样声明，不需要把 DX12/Vulkan 的
  barrier 语义泄漏到上层；原生 barrier 仍由各后端根据 Pass 的资源状态推导。
- 调度只改变**无依赖 Pass** 的相对顺序；任何读后写、写后读、写后写顺序都不变。
  因此输出可以用同一个 `ValidateRenderFrame` 与像素 A/B 验收。
- `preserveExternalTargets` 默认开启，`ReadTarget` 仍可读取任意声明目标；关闭它
  等于调用方承诺“帧结束后只读 finalColor/history”，才允许删除不可达写入。

当前边界：单队列；没有 compute/跨队列调度；没有物理临时资源别名；没有把
mip/layer/aspect 拆成子资源。裸 barrier 规划仍由后端完成，图编译器只保证调度
后的 Pass 声明和资源生命周期一致。

---

## 7. 着色器与效果：两条管线，一条边界

图 5 把两条管线放在一起：它们共享同一套 Device/Pass 契约，但面向不同的语义与验证目标。

![图 5 · 着色器与 MME 的边界](../images/rhi-shaders-mme.png)

### 7.1 两套管线的分工

RHI 同时存在两套绘制描述，这是理解代码时最容易困惑的地方：

| | `ModelPipeline` | `ShaderPipeline` / `ShaderProgram` |
| --- | --- | --- |
| 面向 | MMD 内置模型/阴影/后处理 | 通用可编程效果 |
| 状态 | 完整显式：深度、混合、stencil、采样器、光源、材质、纹理级联 | 程序 + 顶点布局 + 光栅/附件/常量/纹理/采样器 |
| 目标 | 与 DX9 **逐像素一致** | 新能力、可扩展 |
| 典型实现 | 内置 HLSL，固定常量布局 | HLSL / SPIR-V / MSL |

`ModelPipeline` 不是"临时凑合"：它把 D3D9 固定功能状态（8 盏灯、材质色、Toon/Base/Sphere 级联、纹理变换、alpha test）**建模成数据**，再交给内置着色器执行。这样新后端不必模拟 D3D9 的隐式全局状态，同时还能保持数值对照。

### 7.2 编译路径与失败点

同一个 `ShaderProgram`（不可变 CPU 描述 + 内容 key）走三条路：

- **D3D11 / D3D12**：运行时 `D3DCompile(HLSL)`，生成 input layout 与 PSO。
- **Vulkan**：DXC 编译为 SPIR-V；固定 ABI 映射到 `set0`（`b0..b3`、`t4..t19`、`s20..s35`）。
- **Metal**：用 SPIRV-Cross 把已验证的 SPIR-V 转成 MSL，再建 `MTLRenderPipelineState`。

三条路都必须通过反射校验：声明的常量槽/纹理槽、矩阵布局（行主序）、16 字节对齐、颜色输出形状、附件格式。**校验发生在 `Prepare` 阶段**；失败返回 `reason`，不进入 `Submit`，编辑器随后整帧回退 DX9。

### 7.3 MME 的边界

MME 的原生执行仍然只在 DX9 上。RHI 接入的是**可移植子集**：

- 显式配置的效果（`material-v1`、`post-v1`、`mrt-hdr-v1` 等）经前端 lowering 成 `ShaderProgram`。
- 部分无注解 FX9 可以源导入（材质、后处理、MRT），但仍然受"支持状态集合"限制。
- 未知效果、不支持的状态、编译失败：同帧回退 DX9；失败按设备/程序缓存，换回受支持效果后恢复。

这不是"FX9 解释器"，也不承诺任意 `.fx`。原因很现实：FX9 的技术/Pass/状态组合太多，先把高频、可验证的子集接进来，比做一个"看起来什么都能跑"的黑盒更可靠。

---

## 8. 六个后端，一个契约

| 后端 | 角色 | 帧/完成 | 关键实现 | 主要边界 |
| --- | --- | --- | --- | --- |
| Null | 契约 oracle | 即时校验 | 句柄、Pass、MSAA、MRT、生命周期的无 GPU 测试 | 不画像素、不编译着色器 |
| D3D9 | 诊断/兼容适配器 | 借用原生设备，立即执行 | reset 协议、覆盖层/模型批次、MME 桥 | 不在正常后端列表；依赖调用方设备 |
| DX11 | 通用图形后端 | 即时上下文，流式上传 | 内置/通用着色器、PSO 缓存、显式 MSAA resolve | 无有限帧竞技场（frame arena）；资源由驱动重命名 |
| DX12 | 通用图形后端 | 3 帧槽 + command list/allocator/fence | descriptor heap、显式 barrier、WARP 可测 | 初始 512/2 MiB，最大 8192/32 MiB |
| Vulkan | 通用图形后端 | 3 帧槽 + timeline semaphore | dynamic rendering、Synchronization2、DXC→SPIR-V | 要求 1.3；原生各向异性差异仍记录在案 |
| Metal | 通用图形后端 | 3 帧槽 + command encoder | SPIRV-Cross→MSL、CAMetalLayer 呈现 | 仅 macOS；独立验证范围有限 |

surface 抽象覆盖 Win32、Cocoa、XCB、Wayland、Android；各平台实际呈现与离屏验收范围分别记录在 [`CROSS_PLATFORM_P3.md`](../platforms/CROSS_PLATFORM_P3.md)、[`CROSS_PLATFORM_P4.md`](../platforms/CROSS_PLATFORM_P4.md) 与 [`METAL_BACKEND.md`](../platforms/METAL_BACKEND.md)。

共同点比差异更重要：

- 同一个 `Device` 契约，没有公共实现基类，后端之间不互相 include。
- 支持显式 Pass 的实现共用 `RenderPassState`，校验规则一致。
- 同一份内置 HLSL（Vulkan 编译成 SPIR-V，Metal 再转 MSL）。
- 同一套能力查询与 `reason` 语义：不支持就明确说，不静默近似。

> 能力矩阵以 [`RHI_FEATURE_SUPPORT.md`](../rhi/RHI_FEATURE_SUPPORT.md) 与各专题文档的当前记录为准；部分表格行标注的是较早里程碑，不能反过来覆盖后续批次已验证的能力（例如显式 MSAA resolve）。

---

## 9. 设备生命周期与失败路径

图 6 左边是设备状态与身份，右边是一次绘制请求的决策链，以及失败后如何回到 DX9。

![图 6 · 设备生命周期与失败路径](../images/rhi-device-lifecycle.png)

### 9.1 identity 与 epoch

- `device identity` 在适配器创建时分配，设备替换后变成新值。
- `epoch` 在成功的 reset 协议后递增。
- `Handle.device` 必须等于当前 identity；`SubmissionIdentity.epoch` 必须等于当前 epoch。
- `PreparedModelFrame` 同时校验 scene 的 `generation` 与提交身份，任一不匹配都拒绝。

`Status()` 的 `Ready` 只表示"适配器接受在其 reset 协议下操作"，不是 GPU 健康探针；`ResetPending` 也不能被当作"设备已移除"。

### 9.2 失败分类

一次绘制请求可能在以下位置失败，全部返回可读的 `reason`：

- 创建：驱动不可用、适配器不匹配、surface 无效
- 能力：格式/采样数/绘制类型不支持
- 预算：draw 上限、常量字节超限
- 着色器：编译失败、反射不匹配
- 校验：Pass 图非法、附件 feedback、目标未初始化
- 提交/呈现：`BeginFrame`、`Draw`、`EndFrame`、`Present` 失败
- 设备：移除、表面暂时丢失

### 9.3 编辑器如何回退

回退是**应用层策略**（`frame_scene.cpp`），不是 `Device` 的隐藏行为：

1. 能力或校验不通过：隐藏 RHI 子窗口，本帧用同一份 CPU 几何走 DX9。
2. 资源准备/提交/呈现失败：同样整帧回退，不重跑动画、物理或蒙皮。
3. 回退帧的几何来自本帧已准备结果，不发布第二个 CPU 版本。
4. 用户选择的后端不被清除；条件恢复后下一帧自动回到 RHI；`Recreate device` 可手动重建。
5. 原生上传也失败时，不呈现含旧几何的帧，而是停止旧后缓冲的 Present 并继续轮询恢复。

这里刻意避免三种"看起来省事"的做法：静默换后端、半帧 RHI + 半帧 DX9、把 `ResetPending` 当 `Removed` 绕过完成令牌。

---

## 10. 和编辑器的关系

- 编辑器默认 DX9；`Renderer` 菜单可选 DX11 / DX12 / Vulkan（Qt 版在 macOS 默认 Metal）。
- 选择写入可执行文件旁的 `Data/renderer.ini`，不写进 PMM。
- 正常 RHI 帧不执行 DX9 的 Clear、BeginScene、阴影、场景、覆盖层绘制或屏幕捕获；主驱动呈现 RHI 结果。
- 每帧只准备一次、每模型只发布一次；正常帧不锁定/写入 DX9 模型顶点缓冲。
- 编辑器仍保留 DX9 设备作为兼容基座：字体、部分覆盖层准备、未支持的效果、背景/录制/立体显示等仍可能走旧路径。

这条边界是渐进的：先把"场景主体"迁到 RHI，再把覆盖层、字体、录制逐项搬走；在每一项建立像素门禁之前，旧路径就是安全网。

---

## 11. 验证方法：文档是设计的一部分

这个项目的 RHI 有一个不常见的特征：**验证与设计同等重要**。仓库里有一百多篇 `RHI_*.md`，记录每次测量的范围、例外和失败原因；`code/tests/` 下有 52 个 `rhi_*` 测试/夹具文件（该目录共 513 个文件）。

测试金字塔大致是：

1. **无 GPU 的契约测试（Null）**：句柄代际、Pass 校验、MSAA、MRT、生命周期、帧预算。
   代表：`rhi_null_test`、`rhi_render_pass_test`、`rhi_frame_passes_test`、`rhi_msaa_test`、`rhi_mrt_hdr_test`。
2. **生成场景 / 离屏 GPU 测试**：DX11、DX12、Vulkan、Metal 的 offscreen 或隐藏窗口；实际像素、重复提交、缩放、设备替换、资源回收。
   代表：`rhi_multipass_*`、`rhi_hidden_presentation_*`、`rhi_dynamic_buffer_*`、`rhi_vulkan_test`、`rhi_metal_resources_test`。
3. **真实素材的同帧 A/B**：同一帧、同一目标、同一深度，旧 DX9 路径 vs RHI 路径，逐像素/逐字节比较。
   代表：真实 PMM GUI 门禁（`rhi_real_*` CTest）、`rhi_d3d9_parity_test`、`editor_scene_*`。
4. **文档即证据**：每个结论都带验收条件、平台、时间与已知例外。

几条纪律：CTest 因设备不可用返回 77 **不算通过**；容差只在明确记录处使用；测试不弹可见窗口、不抢焦点；失败原因与"未验证"分开报告。

---

## 12. 设计取舍

### 得到了什么

- **后端可替换，CPU 资产不丢**：跨 API 切换只重建 GPU 侧；场景身份与版本保留。
- **失败可解释、可回退**：错误在 Prepare 阶段暴露，编辑器整帧回退，不产生半帧。
- **同一套规则多处执行**：Null 与原生后端共享 `RenderPassState`，降低"只在某个 API 上错"的概率。
- **延迟释放与复用**：完成令牌让资源回收不再整队列停等。
- **逐绘制状态显式**：便于与 DX9 做像素对照，也便于后端各自映射。
- **渐进迁移**：旧 DX9 路径保留为 oracle，按绘制族推进。

### 付出了什么

- **接口偏窄**：无 compute、UAV、深度采样、子资源视图、临时目标别名、异步 compute/传输队列。
- **顺序 Pass 列表**：没有通用图编译、自动屏障/别名；复杂效果需要更多显式目标。
- **两套管线**：`ModelPipeline` 与 `ShaderProgram` 并存，概念负担与维护成本实打实。
- **大量验证代码与文档**：每加一个能力，都要补 Null 契约、原生门禁、真实素材比对。
- **编辑器仍有 DX9 依赖**：字体、部分覆盖层、录制/背景/立体等尚未全部迁移。
- **单渲染线程、单队列**：`SceneRenderer` 明确限定单所有者；多线程提交尚未纳入。
- **MME 仍以 DX9 为基座**：新后端只接可移植子集，不是完整 FX9 运行时。

> 这些不是"没做完"，而是明确的风险控制：先把可验证的边界做扎实，再扩大能力面。

---

## 13. 源码地图

| 文件 | 职责 |
| --- | --- |
| [`code/src/render/rhi/include/mikudancestudio/rhi.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi.hpp) | 设备契约、句柄、描述、能力、完成令牌 |
| [`rhi_render_pass.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_render_pass.hpp) / [`rhi_render_pass.cpp`](../../code/src/render/rhi/rhi_render_pass.cpp) | Pass 声明与共享校验器 |
| [`rhi_frame_passes.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_frame_passes.hpp) / [`rhi_frame_passes.cpp`](../../code/src/render/rhi/rhi_frame_passes.cpp) | `RenderFrame`、帧图校验、MSAA 变换 |
| [`rhi_scene_renderer.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_scene_renderer.hpp) / [`rhi_scene_renderer.cpp`](../../code/src/render/rhi/rhi_scene_renderer.cpp) | 资源版本缓存、Prepare/Submit/Collect、缓冲池 |
| [`rhi_model_replay.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_model_replay.hpp) | CPU 绘制流：资源、draw、事件、校验 |
| [`rhi_model_pipeline.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp) | `ModelPipeline`、视口、混合/深度/stencil |
| [`rhi_material_textures.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp) | 材质纹理、级联、`MaterialShaderInputs` |
| [`rhi_shader.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp) / [`rhi_shader.cpp`](../../code/src/render/rhi/rhi_shader.cpp) | 通用 `ShaderProgram`、绑定、反射/校验 |
| [`rhi_backend.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_backend.hpp) / [`rhi_backend.cpp`](../../code/src/render/rhi/rhi_backend.cpp) | 后端工厂、编译期可用性、离屏设备 |
| [`rhi_swapchain.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_swapchain.hpp) / [`rhi_surface.hpp`](../../code/src/render/rhi/include/mikudancestudio/rhi_surface.hpp) | 交换链、窗口租约、呈现健康 |
| [`rhi_d3d11.cpp`](../../code/src/render/rhi/rhi_d3d11.cpp) / [`rhi_d3d12.cpp`](../../code/src/render/rhi/rhi_d3d12.cpp) | DX11 / DX12 适配器 |
| [vulkan/vulkan_device.cpp](../../code/src/render/vulkan/vulkan_device.cpp) / [`rhi_metal.mm`](../../code/src/render/rhi/rhi_metal.mm) | Vulkan / Metal 适配器 |
| [`rhi_null.cpp`](../../code/src/render/rhi/rhi_null.cpp) | 无 GPU 的契约实现（测试 oracle） |
| [`rhi_d3d9.cpp`](../../code/src/render/rhi/rhi_d3d9.cpp) | 借用设备、诊断/覆盖层兼容适配器 |
| [`scene_frame_producer.cpp`](../../code/src/render/scene_frame_producer.cpp) | 编辑/导出帧生产：阴影、场景、后处理、屏幕捕获 |
| [`runtime_cpu_scene_producer.cpp`](../../code/src/render/runtime_cpu_scene_producer.cpp) | 运行时 CPU 场景 → 单目标流/显式帧 |
| [`frame_scene.cpp`](../../code/src/render/frame_scene.cpp) | 编辑器帧选择与同帧回退 |
| [`docs/architecture/RHI_ARCHITECTURE.md`](RHI_ARCHITECTURE.md) | 迁移状态与能力里程碑 |
| [`docs/rhi/RHI_INTERFACE_CONTRACT.md`](../rhi/RHI_INTERFACE_CONTRACT.md) | 长期接口契约与验收门 |
| [`docs/rhi/RHI_FEATURE_SUPPORT.md`](../rhi/RHI_FEATURE_SUPPORT.md) | 各后端能力矩阵与 Pass 规则 |

---

## 14. 如果要继续扩展

**加一个绘制族：**

1. 在 CPU producer 里产出 `ModelReplayStream` 或 `RenderFrame`，不碰设备。
2. 先在 Null 上补契约测试（句柄、Pass、计数、失败路径）。
3. 在 DX11/DX12/Vulkan 离屏测试里跑生成场景。
4. 与 DX9 做同帧 A/B（同目标、同深度、同帧号），记录允许的差异。
5. 最后才打开编辑器开关，并保留同帧回退。

**加一个后端：**

1. 实现 `Device` + `Swapchain` + 能力查询 + 完成令牌。
2. 复用 `RenderPassState`，不要复制一套校验逻辑。
3. 先跑 Null 同构的契约测试与生成场景，再做真实素材。
4. 明确哪些能力"未实现"——返回 false 和 reason，而不是近似。

**加一个 MME profile：**

1. 先定义固定 ABI（常量、纹理、采样器、附件格式）与允许的状态子集。
2. 前端 lowering 成 `ShaderProgram` / `RenderFrame`，在 `Prepare` 阶段完成校验。
3. 为支持的 profile 建真效果门禁；不支持的效果保留同帧 DX9。
4. 把失败缓存粒度定在"设备 + 程序"，不要因一次失败就重建设备。

---

## 15. 后续：应用层封装与 RenderGraph

本文描述的是 `Device` / `SceneRenderer` 这一层。下一步要在它上面增加应用层封装：

- 录制：[`CommandBuffer`](RENDERING_API_ENCAPSULATION.md)
- 调度/提交：[`Graphics`](RENDERING_API_ENCAPSULATION.md)
- 能力查询：[`SystemInfo`](RENDERING_API_ENCAPSULATION.md)
- 复用：[`CommandBufferPool`](RENDERING_API_ENCAPSULATION.md)

目标是把 RHI 从应用代码里隐藏起来，只暴露命令、资源句柄和能力快照，为未来的 RenderGraph 编译（Pass 合并、临时资源别名、自动屏障）留出信息与权限空间。设计、里程碑与测试计划见：

- [渲染封装层设计](RENDERING_API_ENCAPSULATION.md)
- [Unity URP/Core RP API 参考](UNITY_RENDERING_API_REFERENCE.md)
- [渲染封装层测试与 A/B 计划](RENDERING_API_TEST_PLAN.md)

---

## 附：一句话记住每一层

- **场景生产**：只产出不可变 CPU 数据。
- **SceneRenderer**：把版本变成句柄，把句柄变成命令，把命令变成 token。
- **Device**：把描述翻译成原生调用，把失败翻译成 reason。
- **Swapchain**：管窗口和呈现，不管场景。
- **后端**：各自实现，不互相知道。
- **验证**：没有测量的能力，不算支持。

---

> 配图的矢量源文件与 PNG 位于同一目录（`docs/images/*.svg`），可直接编辑后用任意 SVG 渲染器导出。
