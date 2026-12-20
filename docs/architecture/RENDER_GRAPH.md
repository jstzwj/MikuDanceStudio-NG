# 公共 RenderGraph 与现代渲染扩展

> 状态：Phase 1–3 已实现并有测试；Phase 4 的 compute/异步队列/原生 Pass 合并受当前 RHI 后端契约限制，见第 8 节。
>
> 相关文档：[渲染封装层设计](RENDERING_API_ENCAPSULATION.md)、[RHI 设计总览](RHI_DESIGN_OVERVIEW.md)、[Unity 渲染上层 API 参考](UNITY_RENDERING_API_REFERENCE.md)。

## 1. 分层

```text
应用 / 编辑器 / 插件
        │  AddPass / ReadTexture / UseColorBuffer / SetRenderFunc
        ▼
graphics::RenderGraph          // 公共作者层（本文件）
        │  图级 culling / lifetime / handle resolve / 声明顺序
        ▼
graphics::CommandBuffer        // 公共录制层
        │  每 Pass 录制 SetRenderTargets + 用户命令
        ▼
detail::FrameCompiler          // 内部：CommandBuffer -> rhi::RenderFrame
        ▼
rhi::CompileRenderGraph        // 内部：IR 优化器（store trim / cull / 可选 merge）
        ▼
rhi::SceneRenderer             // 内部：Prepare / Submit / Collect
        ▼
DX11 / DX12 / Vulkan / Metal / Null
```

公共头只依赖标准库和 `graphics/` 下的公共类型；`RenderFrame`、`Device`、`SceneRenderer` 不出现在应用层。

## 2. 基本用法

```cpp
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"

graphics::RenderGraph graph;
std::string reason;
if (!graph.Begin(reason))
    return false;

const auto color = graph.ImportTexture(sceneColor);
const auto depth = graph.ImportTexture(sceneDepth);

auto scene = graph.AddPass("Scene");
scene.UseColorBuffer(color, 0, graphics::LoadOp::Clear,
                     graphics::StoreOp::Store, {0.08f, 0.08f, 0.1f, 1.0f});
scene.UseDepthBuffer(depth);
scene.SetRenderFunc([&](graphics::RenderGraphContext& ctx) {
    for (const auto& draw : draws)
        ctx.Commands().DrawMesh(draw.mesh, draw.world, draw.material);
});

graph.SetFinalOutput(color);
if (!graph.End(reason))
    return false;

graphics::CommandBuffer commands;
graphics::RenderTextureHandle finalTarget;
if (!graph.Compile(commands, finalTarget, reason))
    return false;
if (!host.SubmitCommandBuffer(commands, &fence, reason))
    return false;
```

`RenderGraph::Execute(fence, reason)` 是 `Compile + Submit` 的便捷形式；它要求当前没有打开的 `GraphicsHost` 帧。

## 3. 资源与 Pass 语义

### 3.1 资源句柄

| 方法 | 所有权 | 用途 |
| --- | --- | --- |
| `ImportTexture(RenderTextureHandle)` | 调用方 | 已存在的场景颜色/深度/历史目标 |
| `CreateTexture(RenderTextureDesc)` | 图 | 图拥有的临时目标 |
| `RenderGraphPassBuilder::CreateTransientTexture` | 图 | Pass 内声明的临时目标 |

`RenderGraphTextureHandle` 只在 `Begin` 与 `Compile` 之间有效；`RenderGraphContext::Resolve` / `ResolveSampled` 只在 render function 执行期间有效。

### 3.2 Pass

- `UseColorBuffer(handle, index, load, store, clear)`：颜色附件，最多 4 个。
- `UseDepthBuffer(handle, load, store, clearDepth, clearStencil)`：深度附件。
- `ReadTexture(handle)`：声明只读依赖；不需要作为附件。
- `WriteTexture(handle)`：无附件的写，例如 `Blit` 的目标。
- `GenerateMips(handle)`：独占 Pass 的 mip 生成操作。
- `SetRenderFunc`：在 `Compile` 时执行；被 culling 的 Pass 不会执行。
- `AllowPassCulling(false)`：有外部副作用的 Pass 必须关闭剔除。

### 3.3 默认策略

| 选项 | 默认 | 行为 |
| --- | --- | --- |
| `allowPassCulling` | true | 从 final output / imported 写 / `AllowPassCulling(false)` 反向裁剪 |
| `mergeAdjacentPasses` | false | 显式打开 IR 合并；单独打开时默认仍受 `nativePassBatching` 的同一条件约束 |
| `nativePassBatching` | true | 合并相邻兼容 Pass 以减少 Vulkan `VkRendering` 的 native pass 边界（不是平台 subpass） |
| `trimIntermediateStores` | true | 中间 Store 改 Discard |
| `samples` | 1 | 2/4/8 时在 lowering 前做 `ApplyFrameMultisampling` |
| `aliasTransientTextures` | false | 生命周期不重叠、同描述且 `samples == 1` 的 transient 复用同一临时目标 |

实际合并条件是 `mergePasses = (mergeAdjacentPasses || nativePassBatching) && allMergeable`，
因此默认配置下合并是**打开**的（逐 Pass 仍受 `allowMerge` 约束，见第 6 节），
`mergeAdjacentPasses` 只是把这条开关显式写出来，并不代表默认关闭。

Pass 的执行顺序就是声明顺序；公共图不复用内部 IR 的 `reorder`，避免打乱用户声明的副作用。

## 4. 自定义着色器程序

```cpp
graphics::ProgramDesc program;
program.name = "my_effect";
program.vertex.stage = graphics::ShaderStage::Vertex;
program.vertex.entry = "vs_main";
program.vertex.hlsl = vsSource;
program.pixel.stage = graphics::ShaderStage::Pixel;
program.pixel.entry = "ps_main";
program.pixel.hlsl = psSource;
// Vulkan/Metal 需要 SPIR-V；可同时提供 HLSL 与 SPIR-V。
program.vertex.spirv = vsSpirv;
program.pixel.spirv = psSpirv;
program.inputs = {{"POSITION", 0, 0, 0, graphics::ShaderVertexFormat::Float3},
                  {"NORMAL", 0, 1, 12, graphics::ShaderVertexFormat::Float3},
                  {"TEXCOORD", 0, 2, 24, graphics::ShaderVertexFormat::Float2}};
program.bindings = {{graphics::ShaderBindingKind::Constants, 0, 2, 16,
                     {{"tint", graphics::ShaderValueType::Float4, 0}}},
                    {graphics::ShaderBindingKind::Texture, 0, 2, 0, {}},
                    {graphics::ShaderBindingKind::Sampler, 0, 2, 0, {}}};
program.colorOutputs = {4};

const auto programHandle = graphics::Graphics::CreateProgram(program, reason);
graphics::MaterialDesc material;
material.kind = graphics::MaterialKind::Program;
material.programHandle = programHandle;
material.raster.depthTest = material.raster.depthWrite = false;
material.raster.alphaBlend = false;
const auto materialHandle = graphics::Graphics::CreateMaterial(material, reason);
```

render function 中通过已有的 `CommandBuffer` 状态 API 绑定：

```cpp
ctx.Commands().SetConstantBuffer(0, graphics::ByteView{&constants, sizeof constants});
ctx.Commands().SetTexture(0, ctx.ResolveSampled(input));   // RenderTarget 采样
ctx.Commands().DrawMesh(fullscreenTriangle, graphics::Matrix4x4{}, materialHandle);
```

- `SetPipeline` 可以设置后续 `DrawMesh` 的默认 material；`DrawMesh` 自带 material 时以参数为准。
- `SetTexture` 同时支持不可变 `TextureHandle` 和 `RenderTextureHandle`；后者会自动进入当前 Pass 的 `sampled` 声明。
- `ProgramDesc` 的 constant/texture/sampler 绑定都必须满足，缺失会在 lowering 时以 `missing_shader_constant` / `missing_shader_texture` 失败，不产生半帧。

## 5. MRT、MSAA 与资源别名

- **MRT**：`UseColorBuffer` 支持 0..3 连续槽位；自定义 program 的 `colorOutputs` 数量与附件数量一致时，lowering 生成多颜色附件 draw。`VertexLayout` 仍按 mesh 决定。
- **MSAA**：`RenderGraphOptions.samples` 在 lowering 前调用 `rhi::ApplyFrameMultisampling`；resolve 目标通过公共 `RenderTargetBinding.resolve` 保留到最终 frame，`finalColor` 自动选 resolve 后的单采样目标。
- **别名**：`aliasTransientTextures=true` 且 `samples == 1` 时，同描述、生命周期不重叠、首次使用为 `Clear` 的 transient 目标复用同一临时句柄（MSAA 帧不做别名）；`Stats().transientTextures` 是实际临时分配数，`aliasedTextures` 是复用数。
- 跨帧 GPU 资源池化没有放进公共图；`SceneRenderer` 的 pending 帧与 `CompletionToken` 仍决定资源回收时机。

## 5.1 Compute Pass（v1）

公共层已经提供同步 compute 路径：

```cpp
const auto values = graphics::Graphics::CreateBuffer(
    {graphics::BufferUsage::Structured, 64 * sizeof(std::uint32_t)}, initial, reason);
const auto params = graphics::Graphics::CreateBuffer(
    {graphics::BufferUsage::Constant, sizeof(Params)}, &paramsData, reason);

graphics::ComputeProgramDesc compute;
compute.name = "fill";
compute.spirv = spirv; // Vulkan；DX11/12 可用 hlsl
compute.bindings = {{graphics::ShaderBindingKind::StorageBuffer, 0, 4, 0, {}},
                    {graphics::ShaderBindingKind::Constants, 2, 4, sizeof(Params), {}}};
const auto program = graphics::Graphics::CreateComputeProgram(compute, reason);

graphics::ComputeBufferBinding bindings[] = {{0, values}, {2, params}};
graphics::Graphics::DispatchCompute(program, bindings, 2, 1, 64, 1);
graphics::Graphics::WriteBuffer(params, {&paramsData, sizeof paramsData}, reason);
graphics::Graphics::ReadBuffer(values, output, bytes, reason);
```

采样 immutable 纹理：

```cpp
const auto texture = graphics::Graphics::CreateTexture(
    {64, 1, graphics::GraphicsFormat::Rgba8Unorm, graphics::TextureMipPolicy::SingleLevel},
    pixels, reason);

graphics::ComputeProgramDesc sample;
sample.name = "sample";
sample.spirv = spirv;
sample.bindings = {
    {graphics::ShaderBindingKind::StorageBuffer, 0, 4, 0, {}},
    {graphics::ShaderBindingKind::Texture,       1, 4, 0, {}},
    {graphics::ShaderBindingKind::Sampler,       2, 4, 0, {}},
};
const auto sampleProgram = graphics::Graphics::CreateComputeProgram(sample, reason);
graphics::ComputeBindings sampleBindings;
sampleBindings.buffers.push_back({0, output});
sampleBindings.textures.push_back({1, texture});
sampleBindings.samplers.push_back({2, true, true}); // linear, clamp
graphics::Graphics::DispatchCompute(sampleProgram, sampleBindings, 1, 1, 1);
```

图内：

```cpp
auto computePass = graph.AddPass("fill");
computePass.DispatchCompute(program, &binding, 1, 64, 1, 1);
```

v1 服务范围：多个 storage buffer、constant buffer、immutable RGBA8 纹理采样与 sampler、storage texture/UAV 写入与 `ReadComputeTexture`、`WriteBuffer` 更新（采样纹理当前上传 base level，尺寸上限 4096；dispatch 与纹理上传要求没有活动 `BeginFrame`）；同步 compute dispatch 在 render 命令编译完成后、帧提交前执行并等待；buffer/texture/sampler 由调用方提供；`ReadBuffer` 从 host-visible buffer 回读。storage texture 目前是独立 compute 资源，不能直接作为 RenderGraph 最终颜色附件；native subpass、DX11/DX12/Metal compute 仍未实现，详见 [Phase 4 现代执行设计](PHASE4_MODERN_EXECUTION.md)。

### 光线追踪（Ray Query）

Vulkan 后端的 `VK_KHR_acceleration_structure` / `VK_KHR_ray_query` 已接入图内 compute 派发：
`RenderGraph::ImportAccelerationStructure` + `PassBuilder::DispatchRayQuery` 可绑定 TLAS 并派发
inline ray query（`Stats().rayTracingPasses` 计数）；设备不支持时 `Compile` 以
`ray_query_not_supported` 失败。用户层 `mikudancestudio_ray_scene_passes` 提供
`RayTracedScenePass` / `RayTracedShadowMaskPass` 两个示例 pass。完整能力、约束与缺口见
[RenderGraph 光线追踪能力盘点](../ray/RENDER_GRAPH_RAYTRACING.md)。

### Class-based passes

`RenderGraph` now supports both the fluent builder and class-based passes:

```cpp
class ClearClassPass : public RenderGraphPass {
public:
    explicit ClearClassPass(RenderGraphTextureHandle target) : target_(target) {}
    void Setup(RenderGraphPassBuilder& builder) override {
        builder.UseColorBuffer(target_, 0, LoadOp::Clear, StoreOp::Store, {0, 1, 0, 1});
    }
    void Execute(RenderGraphContext&) override {}
private:
    RenderGraphTextureHandle target_;
};

graph.AddPass<ClearClassPass>("class_clear", target);
```

`Setup` runs immediately after `AddPass` so graph resource declarations are
visible to the compiler; `Execute` is stored as the pass render function and
runs during `Compile`. Attachments and render-pass begin/end remain graph-owned.

### SceneRenderGraph

`SceneRenderGraph` is the first scene-level class-pass graph:

```cpp
SceneRenderGraph graph;
graph.BeginScene(colorDesc, depthDesc, reason);

SceneDrawList draws;
draws.Add({mesh, material, transform, true});
graph.SetDrawList(&draws);
graph.CollectPasses({0, 0, 0, 1}); // Clear color

graph.End(reason);
graph.Compile(commands, finalTarget, reason);
```

`CollectPasses` emits either:

```text
ConfigureSceneRTPass
SceneOpaque      (DrawSceneObjectPass opaque=true)
SceneTransparent (DrawSceneObjectPass opaque=false)
```

for a public `SceneDrawList`, or one `SceneFrameCommandPass` per target-boundary
group of a compiled `SceneFrame` for the MMD bridge. The full-scene bridge keeps
Setup/Execute in the class-pass path; its A/B mean diff against direct
`SceneFrame` submission is 0.055.

When the compiled frame embeds MMD's self-shadow pass, the bridge declares each
pass-sampled target (for example the self-shadow map) through an internal
`SampleTarget` command. `CompileSceneCommands` no longer skips sampled targets
for `embedsSelfShadow` frames: it records them on the owning pass without
binding texture slot 0, and `FrameCompiler` adds them to the pass `sampled`
list. `SceneFrameAccess::Make` also restores frame-entry targets removed by the
optimizer. The full-scene bridge therefore validates and submits the embedded
self-shadow graph (4 passes) instead of failing with
`undeclared_shadow_target`.

`SceneRenderGraph` remains a convenience wrapper for the full-scene replay.
For an explicit shadow/main split, compose a plain `RenderGraph` with
user-level passes instead of adding a fixed branch to the system layer:

```cpp
RenderGraph graph;
graph.Begin(reason);
const auto finalTarget = graph.ImportSceneFrame(frame, reason);
const auto shadow = graph.ImportTexture(RenderTextureHandle{3});
const auto depth = graph.ImportTexture(RenderTextureHandle{4});

graph.AddPass<ShadowGraphPass>("ShadowGraphPass", frame, shadow, depth);
// The application owns the scene-pass layout; self-shadow is pass 0 and the
// remaining scene/overlay groups are main passes.
for (std::size_t i = 1; i < scenePassCount; ++i)
    graph.AddPass<MainGraphPass>("MainGraphPass", frame, i, finalTarget, shadow);

graph.SetFinalOutput(finalTarget);
graph.End(reason);
```

`ShadowGraphPass` and `MainGraphPass` are user-layer implementations under
`code/src/render/scene_passes/`, not part of `mikudancestudio_graphics`. They inherit
`RenderGraphPass`; `AddPass<...>` calls live in the application/tool. The system
`render_graph.cpp` contains no knowledge of either pass. The original
`BeginSceneFrame` full-scene path remains the fallback for frames without an
embedded self-shadow pass.

### Layer boundary: system graph vs user passes

`RenderGraph` / `SceneRenderGraph` are the **system layer**. They provide pass
scheduling, transient/persistent resources, imports, barriers and compilation;
they do not know application pass names, scene-pass order, shadow attachment
ids or a fixed shadow/main pipeline.

`ShadowGraphPass` and `MainGraphPass` are **user-layer** implementations. They
inherit `RenderGraphPass`, live under `code/src/render/scene_passes/`, and are
compiled by the application/tool, not by `mikudancestudio_graphics`. The user
layer owns:

- scene-pass layout and ordinal pass selection;
- target ids and `ImportSceneFrame` / `ImportTexture` calls;
- `AddPass<...>` order and pass names;
- explicit `ReadTexture(shadow)` dependencies and `SetFinalOutput`.

The system `render_graph.cpp` must not include user passes or hardcode
`AddPass<ShadowGraphPass>` / `AddPass<MainGraphPass>`. `SceneRenderGraph::
BeginSceneFrame` remains the full-scene compatibility bridge for frames without
a native scene render list; new scene-specific compositions are built by the
caller from a plain `RenderGraph`.

`ConfigureSceneRTPass` owns the color/depth attachment declarations;
`DrawSceneObjectPass` only records mesh/material draws in `Execute`.

### Depth-only MMD shadow

`SceneRenderSettings::depthOnlySelfShadow` switches the MMD self-shadow producer
from the legacy R32Float color map to a depth-only target:

```text
self_shadow:
  depth = DepthStencil target with Sampled
  color = none

main:
  ReadTexture(shadowDepth)
```

Vulkan uses `VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL` for the sampled
depth target. D3D11 creates the depth target as `R24G8_TYPELESS`, binds it as a
D24 DSV and samples it through an `R24_UNORM_X8_TYPELESS` SRV; its depth-only
pixel shader writes `SV_Depth`. `GraphicsScene::Build` defaults to the
depth-only external target when the effective self-shadow mode is enabled and
the active backend reports depth sampling; otherwise it falls back to R32.
`BuildLegacy` retains the old R32Float A-side. The D3D11 depth path builds
and passes the portable RHI/GPU suites on Windows x64 and arm64 CI.

### ShadowGraph → MainGraph 共享目标

```cpp
// ShadowGraph：图拥有持久 shadow target
RenderGraph shadowGraph;
shadowGraph.SetSceneNamespace(sharedScene);
shadowGraph.Begin(reason);
const auto shadow = shadowGraph.CreatePersistentTexture(shadowDesc);
auto shadowPass = shadowGraph.AddPass("shadow");
shadowPass.UseColorBuffer(shadow, 0, LoadOp::Clear, StoreOp::Store, Color{1, 1, 1, 1});
shadowGraph.SetFinalOutput(shadow);
shadowGraph.End(reason);

CommandBuffer shadowCommands;
RenderTextureHandle shadowFinal;
shadowGraph.Compile(shadowCommands, shadowFinal, reason);
host.SubmitCommandBuffer(shadowCommands, &shadowFence, reason);
shadowFence.Wait(5000);

const auto exported = shadowGraph.ExportTexture(shadow);

// MainGraph：导入同一个 target
RenderGraph mainGraph;
mainGraph.SetSceneNamespace(sharedScene);
mainGraph.Begin(reason);
const auto shared = mainGraph.ImportTexture(exported);
auto mainPass = mainGraph.AddPass("main");
mainPass.UseColorBuffer(shared, 0, LoadOp::Load, StoreOp::Store);
mainGraph.SetFinalOutput(shared);
mainGraph.End(reason);
```

已验证：持久 target 创建、Export/Import、MainGraph 采样该 target 并输出正确像素。
`RenderGraphSequence` 可显式按 Shadow→Main 顺序编译、提交并逐图等待：

```cpp
RenderGraphSequence sequence(sharedScene);
// Add 顺序可以反过来；scheduler 会从 Import/Produce 目标推导依赖。
sequence.Add(mainGraph, reason);
sequence.Add(shadowGraph, reason);
sequence.Execute(host, 5000, &fence, reason);
```

`RenderGraphSequence` 会从 `ProducedTextures()` / `ImportedTextures()` 推导 producer → consumer 边并做稳定拓扑排序。
当前每个图仍然逐图 CPU 等待；跨图 barrier 合并、连续提交仍是下一阶段工作。

### MMD ShadowGraph → 完整场景

`GraphicsScene::BuildWithShadowGraph` 生成 shadow-only frame 与完整场景 frame，
两者共享同一个 `SceneRenderer` namespace。`SceneFrame::AttachShadowFrame` 后，
`GraphicsHost::SubmitFrame` 会先提交 shadow producer、等待，再提交主场景：

```cpp
SceneFrame mainFrame, shadowFrame;
scene->BuildWithShadowGraph(mainFrame, shadowFrame, reason);
mainFrame.AttachShadowFrame(std::move(shadowFrame));
host->SubmitFrame(mainFrame, &fence, reason);
```

当场景的有效 self-shadow 模式启用时，`GraphicsScene::Build` 走同样路径；
关闭自阴影或编辑器暂停帧则回退到 legacy 嵌入路径。`BuildLegacy` 保留用于
逐字节 A/B。验证入口是 `graphics_shadow_graph`：

- ShadowGraph R32Float 1024×1024，真实 MMD caster；
- MainGraph 采样 mean diff 0.002；
- 完整场景 legacy vs ShadowGraph mean diff 0.391。

图内 buffer 句柄（导入或图拥有）：

```cpp
// 导入：生命周期由调用方保证。
const auto graphBuffer = graph.ImportBuffer(buffer);
// 图拥有：CreateBuffer 立即分配，图析构时销毁。
const auto owned = graph.CreateBuffer(
    {graphics::BufferUsage::Structured, 256}, initialBytes);
const auto resolved = graph.ResolveBuffer(owned);

// 导入 storage texture/UAV 作为图 compute 资源。
const auto graphStorage = graph.ImportComputeTexture(storageTexture);
graphics::RenderGraphComputeBindings bindings;
bindings.buffers.push_back({0, graph.ImportBuffer(output)});
bindings.graphStorageTextures.push_back({1, graphStorage});
// 采样纹理：
bindings.graphTextures.push_back({2, graph.ImportTexture(sampledTexture)});
graphics::RenderGraphComputeBindings bindings;
bindings.buffers.push_back({0, graphBuffer});

auto pass = graph.AddPass("fill");
pass.DispatchComputeAsync(program, bindings, 1, 1, 1);
```

图内异步 compute：

```cpp
auto pass = graph.AddPass("fill");
pass.DispatchComputeAsync(program, bindings, 1, 1, 1);

// Compile 后取 fence，消费结果前等待。
for (const auto& fence : graph.ComputeFences())
    fence.fence.Wait(5000);
```

异步 compute（有第二队列时）：

```cpp
graphics::ComputeFence fence;
const auto result = graphics::Graphics::DispatchComputeAsync(
    program, bindings, 1, 1, 1, fence);
if (result) {
    // 图形队列可在此期间继续提交其他工作。
    fence.Wait(5000);
    graphics::Graphics::ReadBuffer(output, values, bytes, reason);
}
```

需要让 compute 等待某个图形 fence 时：

```cpp
graphics::GraphicsFence graphicsFence;
host.SubmitCommandBuffer(commands, &graphicsFence, reason);
graphics::ComputeFence computeFence;
graphics::Graphics::DispatchComputeAsync(
    program, bindings, 1, 1, 1, &graphicsFence, computeFence);
computeFence.Wait(5000);
```

Vulkan 通过 timeline semaphore 的 wait 完成跨队列依赖。`Graphics::ExecuteCommandBufferAsync` 在默认图形队列上做非阻塞提交；`ComputeQueueType::Background/Urgent` 仍返回 `async_compute_queue_not_supported`。非阻塞提交后可用 `Graphics::WaitForPending(timeout, reason)` / `GraphicsHost::WaitForPending` 等待本轮所有提交完成，或使用带 `GraphicsFence&` 的 `ExecuteCommandBufferAsync` 重载直接获得完成 fence。

当图形命令要消费异步 compute 的 buffer/texture 输出时，可用 host 侧依赖助手：

```cpp
graphics::ComputeFence computeFence;
graphics::Graphics::DispatchComputeAsync(program, bindings, 1, 1, 1, computeFence);
graphics::GraphicsFence graphicsFence;
host.SubmitCommandBuffer(commands, &graphicsFence, &computeFence, reason);
```

这是 **GPU 队列依赖**：图形提交等待 compute timeline semaphore，不阻塞 CPU；`ComputeFence::Wait` 仍然是 CPU 等待。

`SystemInfo::Current().features.asyncCompute` 为 false 时，`DispatchComputeAsync` 明确返回
`async_compute_not_supported`，不会伪装成异步。

## 6. 校验与失败语义

- `Compile` 前校验图结构、final output、句柄归属和 Pass 工作内容。
- `Compile` 内先经过 `detail::CompileFrame`，再经过 `rhi::CompileRenderGraph`，最后 `detail::CompileSceneCommands`；失败时输出 `CommandBuffer` 不变。
- 公共图的 `RenderGraphStats` 提供 `declaredPasses`、`compiledPasses`、`culledPasses`、`transientTextures`、`aliasedTextures`，以及内部帧图编译器的 `dependencyEdges`、`mergedPasses`、`trimmedStores`、`maxLiveTargets` 诊断。
- 任何被 culling 的 Pass 的 render function 都不会执行；需要副作用的 Pass 必须 `AllowPassCulling(false)`。
- `graph.AddBarrier("name", texture)` / `AddDepthBarrier` / `PassBuilder::MarkBarrier()` 插入显式执行边界：Load+Store 附件；后端 layout barrier 仍按资源使用推导。Vulkan 上 color/depth barrier 均经过提交与像素验证（depth 使用 `Depth32FloatStencil8`）。
- 合并是全局开关而不是逐边界开关：任一 Pass 的 `allowMerge == false`（包含任何带 render func 的 Pass、任何 barrier Pass）都会让整帧的 `mergePasses` 为 false，而不是只禁止跨过该 Pass 合并；`Stats().barriers` 与 `allMergeable` 统计的是所有声明过的 Pass，包含之后被 culling 掉的 Pass。
- 含 `SetRenderFunc` 的 Pass 默认 `AllowMerge(false)`；确认无副作用后可显式 `AllowMerge(true)`，`nativePassBatching` 才会跨过它合并。

## 7. 测试

```bash
./build/production/graphics_render_graph_test
./build/production/graphics_shader_program_test
./build/production/graphics_compute_test
./build/production/graphics_null_smoke_test
./build/production/rhi_compute_contract_test
ctest --test-dir build -R "graphics_render_graph|graphics_shader_program|graphics_compute|rhi_compute_contract"
```

- `graphics_render_graph_test`：clear/culling/transient/final output/错误路径/`Execute`，以及 Vulkan 上的别名、MSAA、自定义 program 全屏效果。
- `graphics_shader_program_test`：内部 lowering 的 sampled target、常量、MRT，以及 Vulkan 上 `Graphics::CreateProgram` + 自定义 shader 的像素验证。
- `graphics_compute_test`：Vulkan 多 storage buffer + constant buffer + `WriteBuffer` 重派发 + `ReadBuffer`，以及 RenderGraph compute pass。
- `graphics_null_smoke_test`：公共 `GraphicsHost(Null)` 上的 RenderGraph clear、资源创建、同步/异步 compute 契约。
- `rhi_compute_contract_test`：Null 的 compute 命令/资源/回读契约。

## 8. Phase 4 状态

当前 RHI `Device` 已增加 compute program / storage buffer / dispatch / buffer/texture readback，Vulkan 与 Null 已实现；公共 `Graphics::CreateBuffer`、`CreateComputeProgram`、`DispatchCompute`、`DispatchComputeAsync`、`ReadBuffer` 与图内同步 compute pass 可用。Vulkan 有第二队列时异步 compute + `ComputeFence` 可用；`Graphics::ExecuteCommandBufferAsync` 现在在默认图形队列上做非阻塞提交（`Background/Urgent` 队列仍未实现），native subpass 尚未实现。详细计划见 [Phase 4 现代执行设计](PHASE4_MODERN_EXECUTION.md)。公共 RenderGraph 的剩余边界：

- 单队列执行：图保证 Pass 声明顺序；barrier 由各后端根据资源状态推导。
- `mergeAdjacentPasses` / `nativePassBatching` 可以把相邻兼容 Pass 合并为更少的 `FramePass`，从而减少 Vulkan `VkRendering` 的 native pass 边界；这仍不是平台 subpass。
- 资源别名目前是同一帧内的临时句柄复用；跨帧池化仍由 `SceneRenderer` 的帧/回收机制负责。

后续需要扩展 native pass 元数据，再在公共图暴露 native subpass；异步 compute 能力已通过 `SystemInfoSnapshot` / `GraphicsFeatures.asyncCompute` 报告，不支持时不会静默假装支持。
## 编辑器窗口性能采样

在 PowerShell 中设置 `MDS_FRAME_TIMINGS` 为 CSV 输出路径，再启动编辑器。编辑器启动时会覆盖该文件，关闭时写完剩余记录。

```powershell
$env:MDS_FRAME_TIMINGS = "$env:TEMP\mds-frame-times.csv"
.\MikuDanceStudioNG.exe
```

每条记录对应一次由编辑器定时器驱动、成功呈现的帧。`path` 是实际使用的渲染路径。`fps_limit` 来自项目设置，`screen_hz` 来自当前窗口所在的屏幕。按 `playing` 区分静止与播放，跳过启动、切换模式和窗口大小变化时的样本。取连续样本的 `1000 / 平均 present_interval_ms` 可得到这段时间的窗口呈现速率。

### 渲染路径状态与 Ray-MMD 回退

`Viewport::CurrentPathState()`（`code/src/frontend_qt/viewport.hpp`）是“实际生效渲染路径”的唯一读取口，最近一次成功准备的帧写入：

- `requested`：`ray::ResolveSceneRenderPath` 解析后的请求（含 `MDS_RENDER_PATH` 覆盖）；
- `active`：该帧实际使用的路径；`ActivePath()` / `RayPathActive()` 与它同源；
- `prepared`：是否已准备过帧；为 `false` 时读数方应回落到 `requested`；
- `fallbackReason`：`active != requested` 时的稳定原因码。

Ray-MMD 的可用性判定与原因码集中在 `ray::RayDefaultUnavailableReason`（`code/include/mikudancestudio/ray_scene_frame.hpp`），视口预览（`viewport.cpp`）与导出（`code/src/render/export_job.cpp`）共用同一策略，因此同一帧在预览与导出中选择相同的渲染器。原因码按固定顺序取首个命中：`wireframe`、`mme-effects`、`transparent-models`、`background-video`、`background-picture`、`ray-pipeline-unsupported`、`scene-materials-unsupported`（最后一项来自 `SupportsRayDefault`：模型材质的 additive 混合或材质 tint morph）。

约定：UI 的菜单/渲染面板选中态显示 `requested`，HUD 与“当前渲染路径”读数显示 `active` 并在回退时附上原因；`editor.json` 持久化的是用户选择（`requested`），不是回退后的 `active`。不要直接从 `EditorSession::DisplayOptions().renderPath` 推断实际路径，也不要让导出或用例各自复制一遍可用性条件。相关测试：`ray_support_policy_test`、`qt_viewport_path_state_test`。

所有耗时均为 CPU 端的实际经过时间，单位为毫秒。`scene_update_ms` 包含轨道求值、模型姿势和物理更新。`pose_ms` 与 `physics_ms` 是其中的子项，后者包括刚体同步、Bullet 步进与回读。`frame_build_ms` 覆盖视口帧构建，`prepare_ms`、`submit_ms`、`present_ms`、`collect_ms` 分别记录渲染准备、提交、Present 调用和资源回收。后端可能在提交期间等待交换链图像。`tick_ms` 包含一次编辑器更新及同步绘制，`timer_interval_ms` 则包含相邻回调之间的时间。

`schedule_hit` 为 1 表示这次 Ray 构帧复用了 RHI 调度计划。计划按当前帧的附件描述、读写关系和编译选项匹配，按声明序号比较跨帧目标。动画绘制数据和资源版本取自当前帧。启用 pass 合并或中间存储裁剪的图通过完整编译器处理。
