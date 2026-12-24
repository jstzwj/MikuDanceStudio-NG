# 应用层图形接口

CommandBuffer / Graphics / SystemInfo / CommandBufferPool：应用层录制、调度、能力查询与命令缓冲区复用；RHI 类型不进入这一层。

头文件：`code/include/mikudancestudio/graphics/command_buffer.hpp`, `code/include/mikudancestudio/graphics/command_buffer_pool.hpp`, `code/include/mikudancestudio/graphics/graphics.hpp`, `code/include/mikudancestudio/graphics/program.hpp`, `code/include/mikudancestudio/graphics/render_graph.hpp`, `code/include/mikudancestudio/graphics/system_info.hpp`, `code/include/mikudancestudio/graphics/types.hpp`, `code/include/mikudancestudio/graphics_frame_compiler.hpp`, `code/include/mikudancestudio/graphics_host.hpp`, `code/include/mikudancestudio/graphics_scene.hpp`, `code/include/mikudancestudio/ray_pt_preview_denoise.hpp`, `code/include/mikudancestudio/ray_pt_preview_svgf.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`AccelerationStructureHandle`](#type-graphics-accelerationstructurehandle) | 结构体 | 公共光线追踪加速结构句柄（BLAS 或 TLAS），由 Graphics::CreateBottomLevelAS / CreateTopLevelAS 创建并通过 Graphics::Destroy 释放 |
| [`AccelerationStructureInstance`](#type-graphics-accelerationstructureinstance) | 结构体 | 应用层 TLAS 实例描述：引用 BLAS 句柄、3×4 仿射变换、customIndex、掩码与 forceOpaque |
| [`AccelerationStructureTriangleGeometry`](#type-graphics-accelerationstructuretrianglegeometry) | 结构体 | 应用层 BLAS 三角形几何描述：float3 顶点位置指针、顶点数与步幅、可选 uint32 索引及不透明标记 |
| [`BlendFactor`](#type-graphics-blendfactor) | 枚举 | 混合因子；与 RHI 的 BatchRasterState 对应 |
| [`BufferDesc`](#type-graphics-bufferdesc) | 结构体 | 通用缓冲描述，包含用途、字节数、动态更新、结构化元素步长以及优先使用设备本地显存的提示 |
| [`BufferUsage`](#type-graphics-bufferusage) | 枚举 | GraphicsBuffer 的用途：顶点、索引、常量或结构化缓冲 |
| [`ByteView`](#type-graphics-byteview) | 结构体 | 只读字节视图；命令与资源创建会复制所需字节，不持有调用方内存 |
| [`Color`](#type-graphics-color) | 结构体 | 线性 RGBA 颜色值，用于清屏与历史初始化 |
| [`CommandBuffer`](#type-graphics-commandbuffer) | 类 | 有序 CPU 命令流：录制目标、视口、管线、绘制、Blit、临时 RT 与 Fence；不直接触碰 GPU |
| [`CommandBufferPool`](#type-graphics-commandbufferpool) | 类 | 命令缓冲区容器池：Get 返回已清空缓冲区；调度复制命令后即可 Release |
| [`CompareOp`](#type-graphics-compareop) | 枚举 | 深度/模板比较函数；不包含设备相关行为 |
| [`ComputeAccelerationStructureBinding`](#type-graphics-computeaccelerationstructurebinding) | 结构体 | 公共计算/RayQuery 绑定表中的加速结构槽位映射，将 AccelerationStructureHandle 绑定到着色器指定槽位 |
| [`ComputeBindings`](#type-graphics-computebindings) | 结构体 | 公共计算绑定集合：buffer、采样纹理、storage texture 和 sampler 列表 |
| [`ComputeBufferBinding`](#type-graphics-computebufferbinding) | 结构体 | 公共计算 buffer 绑定：槽位与 `GraphicsBufferHandle` |
| [`ComputeFence`](#type-graphics-computefence) | 结构体 | 公共异步 compute fence：IsValid/IsComplete/Wait，映射到后端 compute 完成令牌 |
| [`ComputeProgramDesc`](#type-graphics-computeprogramdesc) | 结构体 | 公共计算程序描述：名称、入口、HLSL/SPIR-V/DXBC/DXIL 以及常量、storage buffer、采样纹理、storage texture、sampler 与加速结构绑定 |
| [`ComputeProgramHandle`](#type-graphics-computeprogramhandle) | 结构体 | 公共计算程序句柄；由 `Graphics::CreateComputeProgram` 创建 |
| [`ComputeQueueType`](#type-graphics-computequeuetype) | 枚举 | 异步计算队列偏好；M4 前 API 保留但返回 not_implemented |
| [`ComputeSamplerBinding`](#type-graphics-computesamplerbinding) | 结构体 | 公共计算采样器绑定：槽位、线性/最近点过滤和 clamp/wrap 寻址 |
| [`ComputeStorageTextureBinding`](#type-graphics-computestoragetexturebinding) | 结构体 | 公共 compute storage texture 绑定：槽位与 `ComputeTextureHandle` |
| [`ComputeTextureBinding`](#type-graphics-computetexturebinding) | 结构体 | 公共计算纹理绑定：槽位与 `TextureHandle` |
| [`ComputeTextureDesc`](#type-graphics-computetexturedesc) | 结构体 | 公共 compute storage texture 描述：宽高和格式（当前仅 Rgba8Unorm） |
| [`ComputeTextureHandle`](#type-graphics-computetexturehandle) | 结构体 | 公共 compute storage texture 句柄；由 `Graphics::CreateComputeTexture` 创建 |
| [`ConfigureSceneRTPass`](#type-graphics-configurescenertpass) | 类 | 声明并清空 SceneRenderGraph 的 color/depth 附件 |
| [`CullMode`](#type-graphics-cullmode) | 枚举 | 三角形剔除模式：不剔除、顺时针或逆时针 |
| [`DeviceLimits`](#type-graphics-devicelimits) | 结构体 | 设备维度/数量上限与常量缓冲约束；0 表示未知或未实现，不保证显存充足 |
| [`DrawSceneObjectPass`](#type-graphics-drawsceneobjectpass) | 类 | 按 opaque/transparent 队列记录 SceneDrawList 中的 mesh/material 绘制；附件由 SceneRTPass 声明 |
| [`FormatSupport`](#type-graphics-formatsupport) | 结构体 | 某格式在查询用途下的能力；known=false 表示未知，不等于支持 |
| [`FormatUsage`](#type-graphics-formatusage) | 枚举 | 格式能力查询的用途维度：渲染、采样、混合或回读 |
| [`Graphics`](#type-graphics-graphics) | 类 | 应用层执行入口：帧作用域内调度 CommandBuffer，Submit 编译并执行；创建 RenderTexture/Mesh/Texture/Material |
| [`GraphicsBufferHandle`](#type-graphics-graphicsbufferhandle) | 结构体 | 不透明通用缓冲句柄；由 Graphics::CreateBuffer 返回 |
| [`GraphicsCamera`](#type-graphics-graphicscamera) | 结构体 | 手动相机参数：position/rotation/distance/fov/perspective、逐通道 Bezier interpolation，以及可选的 parentModel/parentBone（通过模型骨骼 attachment 组合相机世界变换） |
| [`GraphicsDeviceType`](#type-graphics-graphicsdevicetype) | 枚举 | 应用层可见的后端类别，用于诊断与能力查询；不携带原生设备或句柄 |
| [`GraphicsFeatures`](#type-graphics-graphicsfeatures) | 结构体 | 当前图形上下文的特性开关；`copyTexture` 只在后端实现精确纹理拷贝时为 true，不报告 API 理论能力 |
| [`GraphicsFence`](#type-graphics-graphicsfence) | 结构体 | 公共不透明完成令牌：Submit 成功后返回；IsComplete 轮询、Wait 等待并收集当前帧，ReadTarget 也会等待 |
| [`GraphicsFenceType`](#type-graphics-graphicsfencetype) | 枚举 | GraphicsFence 的同步类型：图形队列或异步队列 |
| [`GraphicsFormat`](#type-graphics-graphicsformat) | 枚举 | 公共纹理/渲染目标格式；由 Graphics 层映射到 RHI 内部格式，sRGB 与线性 UNORM 分开表达 |
| [`GraphicsHost`](#type-graphics-graphicshost) | 类 | 宿主生命周期边界：离屏或窗口上下文、帧提交/回读/释放、LiveFrameCount/PendingFrameCount/MemoryStats，并支持同进程多宿主并存与线程局部上下文绑定；普通应用不接触 Device/Swapchain |
| [`GraphicsMemoryStats`](#type-graphics-graphicsmemorystats) | 结构体 | 宿主的渲染目标创建、回放资源上传、复用累计次数与空闲池估算字节数 |
| [`GraphicsModelMotion`](#type-graphics-graphicsmodelmotion) | 结构体 | 按模型槽的 VMD 动作描述：slot 为槽号，path 为动作文件；独立模型走 MotionClip，PMM 场景通过 session 轨道替换 |
| [`GraphicsModelSlot`](#type-graphics-graphicsmodelslot) | 结构体 | PMM 显式模型槽：slot 为 PMM 槽号，path 为该槽模型文件；优先于按位置排列的 modelPaths |
| [`GraphicsResult`](#type-graphics-graphicsresult) | 结构体 | 执行/创建结果：success 加可读 reason；失败不产生半帧 |
| [`GraphicsScene`](#type-graphics-graphicsscene) | 类 | 公共场景封装：加载 PMX/PMM、播放/相机、Build（self-shadow 有效时走 depth-only ShadowGraph，否则 legacy）、BuildLegacy、BuildWithShadowGraph、BuildCommandBuffer 和 BuildShadowFrame |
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
| [`OfflineRenderGraphCompiler`](#type-graphics-offlinerendergraphcompiler) | 类 | 系统层离线 RenderGraph 编译器：允许上层场景桥接在不依赖 GraphicsHost 单例的前提下，通过零拷贝导入外部几何/纹理并直接将用户层 RenderGraph 编译为可验证的 rhi::RenderFrame |
| [`PoolStats`](#type-graphics-poolstats) | 结构体 | CommandBufferPool 统计：获取、释放、复用、分配次数与池字节 |
| [`ProgramDesc`](#type-graphics-programdesc) | 结构体 | 公共图形程序描述：名称、VS/PS 模块、绑定、顶点输入和颜色输出数量 |
| [`ProgramHandle`](#type-graphics-programhandle) | 结构体 | 公共图形程序句柄；由 `Graphics::CreateProgram` 创建，销毁后不可再用 |
| [`RasterState`](#type-graphics-rasterstate) | 结构体 | 公共光栅状态：深度测试/写入、比较函数、混合因子、剔除、线框，以及模板测试与颜色写入掩码；与 RHI 的 BatchRasterState 对应 |
| [`RayPTPreviewDenoiseGraphHandles`](#type-ray-rayptpreviewdenoisegraphhandles) | 结构体 | 路径追踪预览降噪节点的图内资源句柄：曝光和权重参数缓冲区以及独立的 RGBA8 输出 |
| [`RayPTPreviewDenoisePass`](#type-ray-rayptpreviewdenoisepass) | 类 | 路径追踪预览的用户层计算节点：读取线性 RGBA16F 纹理，在显示空间进行 3×3 双边降噪，保留原线性累积 |
| [`RayPTPreviewDenoiseResources`](#type-ray-rayptpreviewdenoiseresources) | 类 | 管理路径追踪预览降噪程序、参数缓冲区和独立的 RGBA8 输出纹理 |
| [`RayPTPreviewScalePass`](#type-ray-rayptpreviewscalepass) | 类 | 用户层最近邻缩放节点，将 RGBA8 纹理的四个通道复制至调用方持有的独立 RGBA8 纹理；等尺寸时为逐像素复制 |
| [`RayPTPreviewScaleResources`](#type-ray-rayptpreviewscaleresources) | 类 | 管理可复用的 RGBA8 最近邻缩放计算程序，不持有输入或输出纹理 |
| [`RayPTPreviewSvgfResources`](#type-ray-rayptpreviewsvgfresources) | 类 | 管理同设备的预览重投影历史、亮度矩及方差引导空间滤波的计算资源 |
| [`RayPTPreviewSvgfSettings`](#type-ray-rayptpreviewsvgfsettings) | 结构体 | 交互预览 SVGF 参数：历史长度上限、相对深度误差、法线点积阈值和时域混合的最小新帧权重 |
| [`RenderGraph`](#type-graphics-rendergraph) | 类 | 公共 RenderGraph 对象：Begin/End、导入/创建/持久导出纹理、graph buffer、共享 Scene namespace、AddPass、SetFinalOutput、Compile/Execute 和统计 |
| [`RenderGraphAccelerationStructureBinding`](#type-graphics-rendergraphaccelerationstructurebinding) | 结构体 | RenderGraph 计算/RayQuery Pass 的加速结构绑定项，将图内加速结构句柄映射到指定着色器绑定槽位 |
| [`RenderGraphAccelerationStructureHandle`](#type-graphics-rendergraphaccelerationstructurehandle) | 结构体 | RenderGraph 图内加速结构句柄，仅在所属 RenderGraph 的 Begin/End 期间有效，通过 ImportAccelerationStructure 导入外部 TLAS 获得 |
| [`RenderGraphBufferBinding`](#type-graphics-rendergraphbufferbinding) | 结构体 | RenderGraph compute buffer 绑定：槽位与图 buffer 句柄 |
| [`RenderGraphBufferHandle`](#type-graphics-rendergraphbufferhandle) | 结构体 | 公共 RenderGraph buffer 句柄；通过 `ImportBuffer` 导入，仅在图生命周期内有效 |
| [`RenderGraphComputeBindings`](#type-graphics-rendergraphcomputebindings) | 结构体 | RenderGraph compute 绑定集合：图 buffer、采样纹理、图内 RenderTarget SRV、只读/可写 storage texture、sampler 与加速结构 |
| [`RenderGraphComputeFence`](#type-graphics-rendergraphcomputefence) | 结构体 | RenderGraph 异步 compute Pass 的完成 fence：Pass 名称与 `ComputeFence` |
| [`RenderGraphComputeTextureBinding`](#type-graphics-rendergraphcomputetexturebinding) | 结构体 | RenderGraph compute storage texture 绑定：槽位与通过 `ImportComputeTexture` 导入的 texture 句柄 |
| [`RenderGraphContext`](#type-graphics-rendergraphcontext) | 类 | 公共 RenderGraph 回调上下文：命令缓冲、RenderTarget 解析和采样视图 |
| [`RenderGraphOptions`](#type-graphics-rendergraphoptions) | 结构体 | 公共 RenderGraph 选项：Pass 裁剪、相邻/native Pass 合并、Store 裁剪、MSAA、transient 别名和 owned buffer 回收 |
| [`RenderGraphPass`](#type-graphics-rendergraphpass) | 类 | 类式 RenderGraph Pass 基类：Setup 声明资源和读写，Execute 只记录绘制/拷贝命令；附件与 render pass 生命周期由图持有 |
| [`RenderGraphPassBuilder`](#type-graphics-rendergraphpassbuilder) | 类 | 公共 RenderGraph Pass 构建器：声明颜色/深度附件、读取、写入和录制回调，以及同步 compute dispatch |
| [`RenderGraphRenderTextureBinding`](#type-graphics-rendergraphrendertexturebinding) | 结构体 | RenderGraph compute 读取光栅 RenderTarget 的绑定：槽位与图内 RenderGraphTextureHandle（零读回作为 Texture2D SRV） |
| [`RenderGraphSampledTextureBinding`](#type-graphics-rendergraphsampledtexturebinding) | 结构体 | RenderGraph compute 采样纹理绑定：槽位与通过 `ImportTexture(TextureHandle)` 导入的采样纹理 |
| [`RenderGraphSequence`](#type-graphics-rendergraphsequence) | 类 | 多图调度器：从各图 Produced/Imported 纹理推导依赖，稳定拓扑排序后编译、提交并等待每个 RenderGraph |
| [`RenderGraphStats`](#type-graphics-rendergraphstats) | 结构体 | 公共 RenderGraph 统计：声明/编译/裁剪 Pass、native 批次、barrier、异步 compute、导入/transient/reused buffer、持久/导入纹理和别名诊断 |
| [`RenderGraphTextureHandle`](#type-graphics-rendergraphtexturehandle) | 结构体 | 公共 RenderGraph 纹理句柄；只在 Begin/Compile 生命周期内有效 |
| [`RenderTargetBinding`](#type-graphics-rendertargetbinding) | 结构体 | 单个颜色或深度附件：纹理句柄、load/store、清屏值 |
| [`RenderTargetReadback`](#type-graphics-rendertargetreadback) | 结构体 | 公共渲染目标回读结果：尺寸、公共格式与紧密排列的 RGBA8/深度字节；仅用于验证、导出和 A/B，不作为每帧业务读回路径 |
| [`RenderTextureDesc`](#type-graphics-rendertexturedesc) | 结构体 | 渲染目标描述：尺寸、格式、访问位、mip/层/采样数与可选跨帧历史 |
| [`RenderTextureHandle`](#type-graphics-rendertexturehandle) | 结构体 | 不透明渲染目标句柄；由 Graphics::CreateRenderTexture 或 CommandBuffer::GetTemporaryRT 返回 |
| [`SamplerAddressMode`](#type-graphics-sampleraddressmode) | 枚举 | 公共着色器采样器寻址模式：Clamp（边界钳制）或 Wrap（平铺重复） |
| [`SamplerFilterMode`](#type-graphics-samplerfiltermode) | 枚举 | 公共着色器采样器过滤模式：Point（最近邻）或 Linear（双线性） |
| [`SceneDrawItem`](#type-graphics-scenedrawitem) | 结构体 | 场景绘制项：public mesh/material、世界变换和 opaque 队列标记 |
| [`SceneDrawList`](#type-graphics-scenedrawlist) | 类 | SceneRenderGraph 的绘制列表；由 DrawSceneObjectPass 按 opaque/transparent 消费 |
| [`SceneFrame`](#type-graphics-sceneframe) | 类 | 不透明场景帧：由场景层生产、宿主内部导入 Graphics；携带 scene id，支持同一宿主隔离多个 GraphicsScene 的资源版本 |
| [`SceneFrameCommandPass`](#type-graphics-sceneframecommandpass) | 类 | 按 SceneFrame 编译流中的 target 边界拆分的类式 Graph Pass；每个分组以 SetTargets 开始，保留 depth/color 附件 |
| [`SceneFramePass`](#type-graphics-sceneframepass) | 类 | 完整 SceneFrame 的类式 Graph Pass bridge：Setup 声明最终目标，Compile 时合并已编译的 SceneFrame command stream |
| [`SceneRenderGraph`](#type-graphics-scenerendergraph) | 类 | Scene 级类式 RenderGraph：BeginScene 创建 color/depth 并收集 Configure/Opaque/Transparent，或 BeginSceneFrame 将完整 SceneFrame 作为类 Pass 重放 |
| [`SceneRenderTargets`](#type-graphics-scenerendertargets) | 结构体 | SceneRenderGraph 的 color/depth 图内目标句柄 |
| [`ShaderBinding`](#type-graphics-shaderbinding) | 结构体 | 公共着色器绑定声明：种类、槽位、阶段掩码、字节数、可选的反射变量名（D3D11 按名对齐原生寄存器）、成员、sRGB、采样器过滤/寻址状态与只读 storage buffer 提示 |
| [`ShaderBindingKind`](#type-graphics-shaderbindingkind) | 枚举 | 公共着色器绑定种类：Constants、Texture、Sampler、StorageBuffer、StorageTexture |
| [`ShaderConstantMember`](#type-graphics-shaderconstantmember) | 结构体 | 公共常量成员反射：名称、类型、偏移、数组数量和步长 |
| [`ShaderModule`](#type-graphics-shadermodule) | 结构体 | 公共着色器模块：阶段、入口、HLSL 源码、SPIR-V 字节和旧版 HLSL 标记 |
| [`ShaderStage`](#type-graphics-shaderstage) | 枚举 | 公共着色器阶段：Vertex、Pixel、Compute |
| [`ShaderValueType`](#type-graphics-shadervaluetype) | 枚举 | 公共着色器常量成员类型（float/int/uint/bool 及其向量/矩阵） |
| [`ShaderVertexFormat`](#type-graphics-shadervertexformat) | 枚举 | 公共顶点输入格式 |
| [`ShaderVertexInput`](#type-graphics-shadervertexinput) | 结构体 | 公共顶点输入声明：语义、格式、槽位和偏移 |
| [`StencilOp`](#type-graphics-stencilop) | 枚举 | 模板操作：在模板测试失败、深度测试失败或两者都通过时，决定如何改写模板缓冲中的当前值 |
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

<a id="type-graphics-accelerationstructurehandle"></a>

### AccelerationStructureHandle <sub>结构体</sub>

公共光线追踪加速结构句柄（BLAS 或 TLAS），由 Graphics::CreateBottomLevelAS / CreateTopLevelAS 创建并通过 Graphics::Destroy 释放。

```cpp
struct AccelerationStructureHandle
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:218`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L218)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-accelerationstructureinstance"></a>

### AccelerationStructureInstance <sub>结构体</sub>

应用层 TLAS 实例描述：引用 BLAS 句柄、3×4 仿射变换、customIndex、掩码与 forceOpaque。

```cpp
struct AccelerationStructureInstance
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:230`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L230)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `blas` | `AccelerationStructureHandle` | `{}` | - |
| `transform` | `float` | `{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}` | - |
| `customIndex` | `std::uint32_t` | `0` | - |
| `mask` | `std::uint8_t` | `0xFF` | - |
| `forceOpaque` | `bool` | `true` | - |

---

<a id="type-graphics-accelerationstructuretrianglegeometry"></a>

### AccelerationStructureTriangleGeometry <sub>结构体</sub>

应用层 BLAS 三角形几何描述：float3 顶点位置指针、顶点数与步幅、可选 uint32 索引及不透明标记。

```cpp
struct AccelerationStructureTriangleGeometry
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:222`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L222)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `positions` | `const float*` | `nullptr` | - |
| `vertexCount` | `std::uint32_t` | `0` | - |
| `vertexStride` | `std::uint32_t` | `12` | - |
| `indices` | `const std::uint32_t*` | `nullptr` | - |
| `indexCount` | `std::uint32_t` | `0` | - |
| `opaque` | `bool` | `true` | - |

---

<a id="type-graphics-blendfactor"></a>

### BlendFactor <sub>枚举</sub>

混合因子；与 RHI 的 BatchRasterState 对应。

```cpp
enum class BlendFactor
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:88`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L88)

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

通用缓冲描述，包含用途、字节数、动态更新、结构化元素步长以及优先使用设备本地显存的提示。

```cpp
struct BufferDesc
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:272`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L272)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `usage` | `BufferUsage` | `BufferUsage::Constant` | - |
| `size` | `std::size_t` | `0` | - |
| `dynamic` | `bool` | `false` | - |
| `stride` | `std::uint32_t` | `0` | Element stride for BufferUsage::Structured. Nonzero declares a structured buffer to the backend; zero keeps a raw byte view. |
| `preferDeviceLocal` | `bool` | `false` | - |

---

<a id="type-graphics-bufferusage"></a>

### BufferUsage <sub>枚举</sub>

GraphicsBuffer 的用途：顶点、索引、常量或结构化缓冲。

```cpp
enum class BufferUsage
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:60`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L60)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:137`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L137)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:142`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L142)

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

来源：[`code/include/mikudancestudio/graphics/command_buffer.hpp:14`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/command_buffer.hpp#L14)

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

<details><summary><code>void SetTexture(std::uint32_t slot, RenderTextureHandle texture)</code></summary>

Bind a render target as a sampled texture. Requires a later pass to declare the target in its sampled set.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `slot` | `std::uint32_t` | - |
| `texture` | `RenderTextureHandle` | - |

```cpp
commandBuffer.SetTexture(slot, texture);
```

</details>

<details><summary><code>void SetTexture(std::uint32_t slot, ComputeTextureHandle texture)</code></summary>

Bind a same-device compute storage texture (Rgba8, Rgba16Float or R32Float) as a sampled pixel-shader texture without CPU readback or copy.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `slot` | `std::uint32_t` | - |
| `texture` | `ComputeTextureHandle` | - |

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

来源：[`code/include/mikudancestudio/graphics/command_buffer_pool.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/command_buffer_pool.hpp#L8)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:66`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L66)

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

<a id="type-graphics-computeaccelerationstructurebinding"></a>

### ComputeAccelerationStructureBinding <sub>结构体</sub>

公共计算/RayQuery 绑定表中的加速结构槽位映射，将 AccelerationStructureHandle 绑定到着色器指定槽位。

```cpp
struct ComputeAccelerationStructureBinding
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:136`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L136)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint32_t` | `0` | - |
| `accelerationStructure` | `AccelerationStructureHandle` | `{}` | - |

---

<a id="type-graphics-computebindings"></a>

### ComputeBindings <sub>结构体</sub>

公共计算绑定集合：buffer、采样纹理、storage texture 和 sampler 列表。

```cpp
struct ComputeBindings
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:140`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L140)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `buffers` | `std::vector<ComputeBufferBinding>` | - | - |
| `textures` | `std::vector<ComputeTextureBinding>` | - | - |
| `storageTextures` | `std::vector<ComputeStorageTextureBinding>` | - | - |
| `samplers` | `std::vector<ComputeSamplerBinding>` | - | - |
| `accelerationStructures` | `std::vector<ComputeAccelerationStructureBinding>` | - | - |

---

<a id="type-graphics-computebufferbinding"></a>

### ComputeBufferBinding <sub>结构体</sub>

公共计算 buffer 绑定：槽位与 `GraphicsBufferHandle`。

```cpp
struct ComputeBufferBinding
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:119`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L119)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint32_t` | `0` | - |
| `buffer` | `GraphicsBufferHandle` | `{}` | - |

---

<a id="type-graphics-computefence"></a>

### ComputeFence <sub>结构体</sub>

公共异步 compute fence：IsValid/IsComplete/Wait，映射到后端 compute 完成令牌。

```cpp
struct ComputeFence
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:349`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L349)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |
| `runtimeId` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>bool IsValid() const</code></summary>

```cpp
auto result = computeFence.IsValid();
```

</details>

<details><summary><code>bool IsComplete() const</code></summary>

```cpp
auto result = computeFence.IsComplete();
```

</details>

<details><summary><code>bool Wait(std::uint32_t timeoutMs) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `timeoutMs` | `std::uint32_t` | - |

```cpp
auto result = computeFence.Wait(timeoutMs);
```

</details>

---

<a id="type-graphics-computeprogramdesc"></a>

### ComputeProgramDesc <sub>结构体</sub>

公共计算程序描述：名称、入口、HLSL/SPIR-V/DXBC/DXIL 以及常量、storage buffer、采样纹理、storage texture、sampler 与加速结构绑定。

```cpp
struct ComputeProgramDesc
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:104`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L104)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `name` | `std::string` | - | - |
| `entry` | `std::string` | `"main"` | - |
| `hlsl` | `std::string` | - | - |
| `spirv` | `std::vector<std::uint8_t>` | - | - |
| `dxbc` | `std::vector<std::uint8_t>` | - | Precompiled DXBC container for the D3D backends; ignored by Vulkan. |
| `dxil` | `std::vector<std::uint8_t>` | - | Precompiled DXIL container (D3D12 cs_6_x, needed for inline ray query). |
| `bindings` | `std::vector<ShaderBinding>` | - | Constants, StorageBuffer, Texture, StorageTexture and Sampler bindings. Sampled textures use ComputeTextureBinding; storage textures use ComputeStorageTextureBinding; sampler state uses ComputeSamplerBinding. |

---

<a id="type-graphics-computeprogramhandle"></a>

### ComputeProgramHandle <sub>结构体</sub>

公共计算程序句柄；由 `Graphics::CreateComputeProgram` 创建。

```cpp
struct ComputeProgramHandle
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:210`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L210)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-computequeuetype"></a>

### ComputeQueueType <sub>枚举</sub>

异步计算队列偏好；M4 前 API 保留但返回 not_implemented。

```cpp
enum class ComputeQueueType
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:110`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L110)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Default` | `0` | - |
| `Background` | `1` | - |
| `Urgent` | `2` | - |

---

<a id="type-graphics-computesamplerbinding"></a>

### ComputeSamplerBinding <sub>结构体</sub>

公共计算采样器绑定：槽位、线性/最近点过滤和 clamp/wrap 寻址。

```cpp
struct ComputeSamplerBinding
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:131`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L131)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint32_t` | `0` | - |
| `linear` | `bool` | `true` | - |
| `clamp` | `bool` | `true` | - |

---

<a id="type-graphics-computestoragetexturebinding"></a>

### ComputeStorageTextureBinding <sub>结构体</sub>

公共 compute storage texture 绑定：槽位与 `ComputeTextureHandle`。

```cpp
struct ComputeStorageTextureBinding
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:127`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L127)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint32_t` | `0` | - |
| `texture` | `ComputeTextureHandle` | `{}` | - |

---

<a id="type-graphics-computetexturebinding"></a>

### ComputeTextureBinding <sub>结构体</sub>

公共计算纹理绑定：槽位与 `TextureHandle`。

```cpp
struct ComputeTextureBinding
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:123`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L123)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint32_t` | `0` | - |
| `texture` | `TextureHandle` | `{}` | - |

---

<a id="type-graphics-computetexturedesc"></a>

### ComputeTextureDesc <sub>结构体</sub>

公共 compute storage texture 描述：宽高和格式（当前仅 Rgba8Unorm）。

```cpp
struct ComputeTextureDesc
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:239`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L239)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `format` | `GraphicsFormat` | `GraphicsFormat::Rgba8Unorm` | Compute storage textures currently support Rgba8Unorm only. |

---

<a id="type-graphics-computetexturehandle"></a>

### ComputeTextureHandle <sub>结构体</sub>

公共 compute storage texture 句柄；由 `Graphics::CreateComputeTexture` 创建。

```cpp
struct ComputeTextureHandle
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:214`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L214)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-configurescenertpass"></a>

### ConfigureSceneRTPass <sub>类</sub>

声明并清空 SceneRenderGraph 的 color/depth 附件。

```cpp
class ConfigureSceneRTPass : public RenderGraphPass
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:400`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L400)

继承/实现：`public`, `RenderGraphPass`

**方法**

<details><summary><code>ConfigureSceneRTPass(SceneRenderTargets targets, Color clear) : targets_(targets), clear_(clear)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `targets` | `SceneRenderTargets` | - |
| `clear` | `Color` | - |

```cpp
ConfigureSceneRTPass instance(targets, clear);
```

</details>

<details><summary><code>void Setup(RenderGraphPassBuilder& builder) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `builder` | `RenderGraphPassBuilder&` | - |

```cpp
configureSceneRTPass.Setup(builder);
```

</details>

<details><summary><code>void Execute(RenderGraphContext&) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `RenderGraphContext&` | - |

```cpp
configureSceneRTPass.Execute(renderGraphContext);
```

</details>

---

<a id="type-graphics-cullmode"></a>

### CullMode <sub>枚举</sub>

三角形剔除模式：不剔除、顺时针或逆时针。

```cpp
enum class CullMode
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:101`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L101)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:301`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L301)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `maxTextureSize` | `std::uint32_t` | `0` | - |
| `maxRenderTargetSize` | `std::uint32_t` | `0` | - |
| `maxColorAttachments` | `std::uint32_t` | `0` | - |
| `constantBufferAlignment` | `std::uint32_t` | `16` | - |
| `maxConstantBufferBytes` | `std::uint64_t` | `0` | - |
| `maxFrameConstantBytes` | `std::uint64_t` | `0` | - |

---

<a id="type-graphics-drawsceneobjectpass"></a>

### DrawSceneObjectPass <sub>类</sub>

按 opaque/transparent 队列记录 SceneDrawList 中的 mesh/material 绘制；附件由 SceneRTPass 声明。

```cpp
class DrawSceneObjectPass : public RenderGraphPass
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:412`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L412)

继承/实现：`public`, `RenderGraphPass`

**Opaque / transparent 两个类式 Pass**

```cpp
auto opaque = graph.AddPass<DrawSceneObjectPass>(
    "SceneOpaque", targets, &draws, true);
auto transparent = graph.AddPass<DrawSceneObjectPass>(
    "SceneTransparent", targets, &draws, false);
```

**注意**

- SceneDrawItem::opaque 决定由哪个 Pass 消费；Execute 只调用 DrawMesh。
- 深度附件由 Setup 声明，opaque 和 transparent Pass 共用同一个 depth target。
- 当前只消费 public MeshHandle/MaterialHandle，不直接消费 MMD ModelReplayDraw。

**方法**

<details><summary><code>DrawSceneObjectPass(SceneRenderTargets targets, const SceneDrawList* draws, bool opaque) : targets_(targets), draws_(draws), opaque_(opaque)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `targets` | `SceneRenderTargets` | - |
| `draws` | `const SceneDrawList*` | - |
| `opaque` | `bool` | - |

```cpp
DrawSceneObjectPass instance(targets, draws, opaque);
```

</details>

<details><summary><code>void Setup(RenderGraphPassBuilder& builder) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `builder` | `RenderGraphPassBuilder&` | - |

```cpp
drawSceneObjectPass.Setup(builder);
```

</details>

<details><summary><code>void Execute(RenderGraphContext& context) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `context` | `RenderGraphContext&` | - |

```cpp
drawSceneObjectPass.Execute(context);
```

</details>

**相关类型**：`graphics::SceneDrawList`、`graphics::SceneDrawItem`、`graphics::SceneRenderGraph`

---

<a id="type-graphics-formatsupport"></a>

### FormatSupport <sub>结构体</sub>

某格式在查询用途下的能力；known=false 表示未知，不等于支持。

```cpp
struct FormatSupport
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:294`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L294)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:33`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L33)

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

来源：[`code/include/mikudancestudio/graphics/graphics.hpp:10`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/graphics.hpp#L10)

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

<details><summary><code>static GraphicsResult ExecuteCommandBufferAsync(CommandBuffer& buffer, ComputeQueueType queueType, GraphicsFence& completion)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `buffer` | `CommandBuffer&` | - |
| `queueType` | `ComputeQueueType` | - |
| `completion` | `GraphicsFence&` | - |

```cpp
auto result = Graphics::ExecuteCommandBufferAsync(buffer, queueType, completion);
```

</details>

<details><summary><code>static bool WaitForPending(std::uint32_t timeoutMs, std::string& reason)</code></summary>

Wait for all submissions issued through this runtime.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `timeoutMs` | `std::uint32_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::WaitForPending(timeoutMs, reason);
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

<details><summary><code>static ProgramHandle CreateProgram(const ProgramDesc& description, std::string& reason)</code></summary>

Creates an immutable generic shader program. The backend compiles or reflects it immediately; failure leaves no program registered.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const ProgramDesc&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::CreateProgram(description, reason);
```

</details>

<details><summary><code>static ComputeProgramHandle CreateComputeProgram(const ComputeProgramDesc& description, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const ComputeProgramDesc&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::CreateComputeProgram(description, reason);
```

</details>

<details><summary><code>static ComputeTextureHandle CreateComputeTexture(const ComputeTextureDesc& description, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const ComputeTextureDesc&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::CreateComputeTexture(description, reason);
```

</details>

<details><summary><code>static AccelerationStructureHandle CreateBottomLevelAS(const AccelerationStructureTriangleGeometry* geometries, std::size_t count, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `geometries` | `const AccelerationStructureTriangleGeometry*` | - |
| `count` | `std::size_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::CreateBottomLevelAS(geometries, count, reason);
```

</details>

<details><summary><code>static AccelerationStructureHandle CreateTopLevelAS(const AccelerationStructureInstance* instances, std::size_t count, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `instances` | `const AccelerationStructureInstance*` | - |
| `count` | `std::size_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::CreateTopLevelAS(instances, count, reason);
```

</details>

<details><summary><code>static bool ReadComputeTexture(ComputeTextureHandle texture, void* output, std::size_t rowPitch, std::size_t bytes, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `ComputeTextureHandle` | - |
| `output` | `void*` | - |
| `rowPitch` | `std::size_t` | - |
| `bytes` | `std::size_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::ReadComputeTexture(texture, output, rowPitch, bytes, reason);
```

</details>

<details><summary><code>static void Destroy(ComputeTextureHandle texture)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `ComputeTextureHandle` | - |

```cpp
Graphics::Destroy(texture);
```

</details>

<details><summary><code>static void Destroy(AccelerationStructureHandle handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `handle` | `AccelerationStructureHandle` | - |

```cpp
Graphics::Destroy(handle);
```

</details>

<details><summary><code>static GraphicsResult DispatchCompute(ComputeProgramHandle program, const ComputeBufferBinding* bindings, std::uint32_t bindingCount, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const ComputeBufferBinding*` | - |
| `bindingCount` | `std::uint32_t` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |

```cpp
auto result = Graphics::DispatchCompute(program, bindings, bindingCount, groupsX, groupsY, groupsZ);
```

</details>

<details><summary><code>static GraphicsResult DispatchCompute(ComputeProgramHandle program, const ComputeBindings& bindings, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const ComputeBindings&` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |

```cpp
auto result = Graphics::DispatchCompute(program, bindings, groupsX, groupsY, groupsZ);
```

</details>

<details><summary><code>static GraphicsResult DispatchComputeAsync(ComputeProgramHandle program, const ComputeBindings& bindings, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ, ComputeFence& fence)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const ComputeBindings&` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |
| `fence` | `ComputeFence&` | - |

```cpp
auto result = Graphics::DispatchComputeAsync(program, bindings, groupsX, groupsY, groupsZ, fence);
```

</details>

<details><summary><code>static GraphicsResult DispatchComputeAsync(ComputeProgramHandle program, const ComputeBindings& bindings, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ, const GraphicsFence* waitFor, ComputeFence& fence)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const ComputeBindings&` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |
| `waitFor` | `const GraphicsFence*` | - |
| `fence` | `ComputeFence&` | - |

```cpp
auto result = Graphics::DispatchComputeAsync(program, bindings, groupsX, groupsY, groupsZ, waitFor, fence);
```

</details>

<details><summary><code>static GraphicsResult DispatchComputeAsync(ComputeProgramHandle program, const ComputeBindings& bindings, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ, const ComputeFence* waitFor, ComputeFence& fence)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const ComputeBindings&` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |
| `waitFor` | `const ComputeFence*` | - |
| `fence` | `ComputeFence&` | - |

```cpp
auto result = Graphics::DispatchComputeAsync(program, bindings, groupsX, groupsY, groupsZ, waitFor, fence);
```

</details>

<details><summary><code>static bool WriteBuffer(GraphicsBufferHandle buffer, ByteView bytes, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `buffer` | `GraphicsBufferHandle` | - |
| `bytes` | `ByteView` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::WriteBuffer(buffer, bytes, reason);
```

</details>

<details><summary><code>static bool ReadBuffer(GraphicsBufferHandle buffer, void* output, std::size_t bytes, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `buffer` | `GraphicsBufferHandle` | - |
| `output` | `void*` | - |
| `bytes` | `std::size_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = Graphics::ReadBuffer(buffer, output, bytes, reason);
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

<details><summary><code>static void Destroy(ProgramHandle handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `handle` | `ProgramHandle` | - |

```cpp
Graphics::Destroy(handle);
```

</details>

<details><summary><code>static void Destroy(ComputeProgramHandle handle)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `handle` | `ComputeProgramHandle` | - |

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:202`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L202)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-graphicscamera"></a>

### GraphicsCamera <sub>结构体</sub>

手动相机参数：position/rotation/distance/fov/perspective、逐通道 Bezier interpolation，以及可选的 parentModel/parentBone（通过模型骨骼 attachment 组合相机世界变换）。

```cpp
struct GraphicsCamera
```

来源：[`code/include/mikudancestudio/graphics_scene.hpp:29`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_scene.hpp#L29)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:10`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L10)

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

当前图形上下文的特性开关；`copyTexture` 只在后端实现精确纹理拷贝时为 true，不报告 API 理论能力。

```cpp
struct GraphicsFeatures
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:307`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L307)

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
| `rayQuery` | `bool` | `false` | - |
| `softwareDevice` | `bool` | `false` | - |
| `shaderInt64Atomics` | `bool` | `false` | 实际设备已启用 64 位整数着色器运算及存储缓冲区 64 位整数原子操作。 |
| `shaderFloat16Storage` | `bool` | `false` | 实际设备已启用原生 16 位浮点着色器运算及 16 位存储缓冲区访问。 |

**相关类型**：`graphics::SystemInfo`、`rhi::Capabilities`

---

<a id="type-graphics-graphicsfence"></a>

### GraphicsFence <sub>结构体</sub>

公共不透明完成令牌：Submit 成功后返回；IsComplete 轮询、Wait 等待并收集当前帧，ReadTarget 也会等待。业务层不应在渲染线程长期阻塞等待。

```cpp
struct GraphicsFence
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:341`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L341)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |
| `runtimeId` | `std::uint64_t` | `0` | - |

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:115`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L115)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:19`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L19)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Rgba8Unorm` | `0` | - |
| `Rgba8Srgb` | `1` | - |
| `R8Unorm` | `2` | - |
| `R32Float` | `3` | - |
| `Rgba16Float` | `4` | - |
| `Depth24Stencil8` | `5` | - |
| `Depth32FloatStencil8` | `6` | - |
| `Rg8Unorm` | `7` | 双通道 8 位格式（D3D9 `A8L8` / DXGI `R8G8_UNORM`），用于 SMAA 的边沿图等两通道目标（`EdgeEdge` / `EdgeEdgeMap`）。 |
| `R16Float` | `8` | 单通道半浮点格式（`R16F`），用于曝光/对焦等单通道反馈目标（`EyeLumMap` / `AutoFocalMap`）。 |

---

<a id="type-graphics-graphicshost"></a>

### GraphicsHost <sub>类</sub>

宿主生命周期边界：离屏或窗口上下文、帧提交/回读/释放、LiveFrameCount/PendingFrameCount/MemoryStats，并支持同进程多宿主并存与线程局部上下文绑定；普通应用不接触 Device/Swapchain。

```cpp
class GraphicsHost
```

来源：[`code/include/mikudancestudio/graphics_host.hpp:71`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_host.hpp#L71)

**注意**

- 单渲染场景调用 UnloadScene 时可传入需要跨帧保留的目标，下一帧继续使用相同的场景编号。
- 离屏宿主可通过 SetTargetPoolBudget 设定空闲渲染目标的复用预算。设为零会停止缓存并退役已有空闲目标。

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

<details><summary><code>static std::unique_ptr<GraphicsHost> CreateOffscreenSoftware(std::uint32_t width, std::uint32_t height, GraphicsDeviceType deviceType, std::string& reason)</code></summary>

Explicitly select the backend's CPU/software Vulkan driver (e.g. Mesa Lavapipe) for deterministic software rasterization and VK_KHR_ray_query ray tracing.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `deviceType` | `GraphicsDeviceType` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = GraphicsHost::CreateOffscreenSoftware(width, height, deviceType, reason);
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

<details><summary><code>bool SubmitCommandBuffer(CommandBuffer& commands, GraphicsFence* fence, const ComputeFence* waitForCompute, std::string& reason)</code></summary>

Add a GPU dependency from the graphics submission to an outstanding asynchronous compute fence. The graphics queue waits on the compute timeline semaphore; no CPU wait is performed.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `commands` | `CommandBuffer&` | - |
| `fence` | `GraphicsFence*` | - |
| `waitForCompute` | `const ComputeFence*` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.SubmitCommandBuffer(commands, fence, waitForCompute, reason);
```

</details>

<details><summary><code>bool WaitForPending(std::uint32_t timeoutMs, std::string& reason)</code></summary>

Wait for all submissions started by this host/runtime (including non-blocking ExecuteCommandBufferAsync work) to complete.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `timeoutMs` | `std::uint32_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.WaitForPending(timeoutMs, reason);
```

</details>

<details><summary><code>bool UnloadScene(std::uint64_t scene, std::string& reason, RenderTextureHandle keepTarget = {}, RenderTextureHandle keepTarget2 = {})</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `scene` | `std::uint64_t` | - |
| `reason` | `std::string&` | - |
| `keepTarget` | `RenderTextureHandle` | `{}` |
| `keepTarget2` | `RenderTextureHandle` | `{}` |

```cpp
auto result = graphicsHost.UnloadScene(scene, reason, keepTarget, keepTarget2);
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

<details><summary><code>void SetTargetPoolBudget(std::size_t bytes)</code></summary>

Recycle completed frame-local targets up to this estimated idle byte budget. Disabled by default. Shrinking the budget retires excess images.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `bytes` | `std::size_t` | - |

```cpp
graphicsHost.SetTargetPoolBudget(bytes);
```

</details>

<details><summary><code>void SetReplayPoolBudget(std::size_t bytes)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `bytes` | `std::size_t` | - |

```cpp
graphicsHost.SetReplayPoolBudget(bytes);
```

</details>

<details><summary><code>void SetComputeProfiling(bool enabled)</code></summary>

Request per-dispatch GPU timestamps for synchronous render graph compute runs.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `enabled` | `bool` | - |

```cpp
graphicsHost.SetComputeProfiling(enabled);
```

</details>

<details><summary><code>GraphicsMemoryStats MemoryStats() const</code></summary>

Target cache counters plus backend memory totals where available.

```cpp
auto result = graphicsHost.MemoryStats();
```

</details>

<details><summary><code>bool RegisterTarget(RenderTextureHandle target, const RenderTextureDesc& description, std::string& reason)</code></summary>

Register a target produced by an external/SceneFrame path so a RenderGraph can import and sample it. The target id must match the renderer's scene namespace and inverted extent.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `target` | `RenderTextureHandle` | - |
| `description` | `const RenderTextureDesc&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.RegisterTarget(target, description, reason);
```

</details>

<details><summary><code>bool RegisterFrameTargets(const SceneFrame& frame, std::string& reason)</code></summary>

Register every target of a compiled SceneFrame so a RenderGraph can import and replay it.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsHost.RegisterFrameTargets(frame, reason);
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

<details><summary><code>void MakeCurrent()</code></summary>

```cpp
graphicsHost.MakeCurrent();
```

</details>

<details><summary><code>static void ClearCurrent()</code></summary>

```cpp
GraphicsHost::ClearCurrent();
```

</details>

<details><summary><code>bool IsCurrent() const</code></summary>

```cpp
auto result = graphicsHost.IsCurrent();
```

</details>

<details><summary><code>BindScope Bind()</code></summary>

```cpp
auto result = graphicsHost.Bind();
```

</details>

**嵌套类型**：`BindScope`

---

<a id="type-graphics-graphicsmemorystats"></a>

### GraphicsMemoryStats <sub>结构体</sub>

宿主的渲染目标创建、回放资源上传、复用累计次数与空闲池估算字节数。Vulkan 另提供后端持有的设备内存当前值 allocatedBytes 和峰值 peakAllocatedBytes。

> Host-only lifetime owner. Applications record through CommandBuffer/Graphics; device and swapchain details stay inside the implementation.

```cpp
struct GraphicsMemoryStats
```

来源：[`code/include/mikudancestudio/graphics_host.hpp:64`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_host.hpp#L64)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `allocatedBytes` | `std::uint64_t` | `0` | - |
| `peakAllocatedBytes` | `std::uint64_t` | `0` | - |
| `targetCreations` | `std::uint64_t` | `0` | - |
| `targetReuses` | `std::uint64_t` | `0` | - |
| `pooledTargetBytes` | `std::uint64_t` | `0` | - |
| `replayUploads` | `std::uint64_t` | `0` | - |
| `replayReuses` | `std::uint64_t` | `0` | - |
| `pooledReplayBytes` | `std::uint64_t` | `0` | - |

---

<a id="type-graphics-graphicsmodelmotion"></a>

### GraphicsModelMotion <sub>结构体</sub>

按模型槽的 VMD 动作描述：slot 为槽号，path 为动作文件；独立模型走 MotionClip，PMM 场景通过 session 轨道替换。

```cpp
struct GraphicsModelMotion
```

来源：[`code/include/mikudancestudio/graphics_scene.hpp:24`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_scene.hpp#L24)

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

来源：[`code/include/mikudancestudio/graphics_scene.hpp:19`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_scene.hpp#L19)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:318`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L318)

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

公共场景封装：加载 PMX/PMM、播放/相机、Build（self-shadow 有效时走 depth-only ShadowGraph，否则 legacy）、BuildLegacy、BuildWithShadowGraph、BuildCommandBuffer 和 BuildShadowFrame。

> Scene-layer convenience above Graphics: loads one PMX model and produces immutable SceneFrames. It owns CPU scene state, never a Device or Swapchain.

```cpp
class GraphicsScene
```

来源：[`code/include/mikudancestudio/graphics_scene.hpp:67`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_scene.hpp#L67)

**构建 Legacy 与 ShadowGraph 两个 A/B 帧**

```cpp
SceneFrame legacy, mainFrame, shadowFrame;
scene->BuildLegacy(legacy, reason);
scene->BuildWithShadowGraph(mainFrame, shadowFrame, reason, true);
mainFrame.AttachShadowFrame(std::move(shadowFrame));
host->SubmitFrame(mainFrame, &fence, reason);
```

**注意**

- BuildWithShadowGraph 默认 depthOnly=true；显式传 false 可生成旧 R32Float shadow map。
- 主/阴影帧共享 SceneRenderer namespace，AttachShadowFrame 后 SubmitFrame 会自动先提交 producer。
- Vulkan/Null 本机验证通过；D3D11 depth-only 已在 Windows x64/arm64 CI 构建并通过 RHI/GPU 测试；D3D12/Metal 尚未实现 depth-only，能力检测会回退 R32。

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

<details><summary><code>bool BuildLegacy(SceneFrame& frame, std::string& reason) const</code></summary>

Legacy path retained for A/B and compatibility: shadow cast is embedded in the full scene frame instead of produced by ShadowGraph.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `SceneFrame&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.BuildLegacy(frame, reason);
```

</details>

<details><summary><code>bool BuildShadowFrame(SceneFrame& frame, RenderTextureHandle& shadowTarget, std::string& reason) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `SceneFrame&` | - |
| `shadowTarget` | `RenderTextureHandle&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = graphicsScene.BuildShadowFrame(frame, shadowTarget, reason);
```

</details>

<details><summary><code>bool BuildWithShadowGraph(SceneFrame& mainFrame, SceneFrame& shadowFrame, std::string& reason, bool forceShadow = false, bool depthOnly = true) const</code></summary>

Build a shadow-only ShadowGraph frame and the full scene frame using that shadow target. Both frames share a SceneRenderer namespace and must be submitted in shadow -> main order.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `mainFrame` | `SceneFrame&` | - |
| `shadowFrame` | `SceneFrame&` | - |
| `reason` | `std::string&` | - |
| `forceShadow` | `bool` | `false` |
| `depthOnly` | `bool` | `true` |

```cpp
auto result = graphicsScene.BuildWithShadowGraph(mainFrame, shadowFrame, reason, forceShadow, depthOnly);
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

**相关类型**：`graphics::GraphicsSceneDesc`、`graphics::SceneFrame`

---

<a id="type-graphics-graphicsscenedesc"></a>

### GraphicsSceneDesc <sub>结构体</sub>

场景加载描述：scenePath/modelPath/modelPaths/modelSlots、cameraMotionPath/modelMotionPath、assetsDirectory、尺寸与 enforcePlaybackRange（加载时恢复 PMM 裁剪为强制约束）。

```cpp
struct GraphicsSceneDesc
```

来源：[`code/include/mikudancestudio/graphics_scene.hpp:44`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_scene.hpp#L44)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:324`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L324)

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

来源：[`code/include/mikudancestudio/graphics_host.hpp:54`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_host.hpp#L54)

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

来源：[`code/include/mikudancestudio/graphics_host.hpp:46`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_host.hpp#L46)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:56`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L56)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:39`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L39)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:262`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L262)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `kind` | `MaterialKind` | `MaterialKind::BuiltinModel` | - |
| `raster` | `RasterState` | - | - |
| `program` | `std::uint32_t` | `0` | Legacy scene-program id. Applications should use programHandle below; this value remains for internal compiled-scene transport. |
| `programHandle` | `ProgramHandle` | `{}` | Public custom shader program. Nonzero selects the generic shader path. |

---

<a id="type-graphics-materialhandle"></a>

### MaterialHandle <sub>结构体</sub>

不透明材质句柄；由 Graphics::CreateMaterial 返回。

```cpp
struct MaterialHandle
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:198`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L198)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-materialkind"></a>

### MaterialKind <sub>枚举</sub>

材质种类：内置模型材质或未来注册的通用着色器程序。

```cpp
enum class MaterialKind
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:106`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L106)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:152`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L152)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:255`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L255)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:186`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L186)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-offlinerendergraphcompiler"></a>

### OfflineRenderGraphCompiler <sub>类</sub>

系统层离线 RenderGraph 编译器：允许上层场景桥接在不依赖 GraphicsHost 单例的前提下，通过零拷贝导入外部几何/纹理并直接将用户层 RenderGraph 编译为可验证的 rhi::RenderFrame。

> System-layer offline RenderGraph -> rhi::RenderFrame compiler. Allows host/editor scene bridges to execute user-layer RenderGraphPass pipelines directly through graphics::RenderGraph without duplicating pass orchestration and without requiring an active GraphicsHost singleton.

```cpp
class OfflineRenderGraphCompiler
```

来源：[`code/include/mikudancestudio/graphics_frame_compiler.hpp:16`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_frame_compiler.hpp#L16)

**注意**

- 通过 Activate() RAII 作用域临时绑定离线 GraphicsRuntime，离开作用域自动恢复原运行时。
- ImportExternalMesh / ImportExternalTexture 保留源 ReplayResourceKey 版本，复用 GPU 缓冲与纹理缓存。
- CompileToRenderFrame 将图的最终输出与主深度重映射到调用方指定的目标 ID，便于编辑器叠加层合成。

**方法**

<details><summary><code>OfflineRenderGraphCompiler()</code></summary>

```cpp
OfflineRenderGraphCompiler instance();
```

</details>

<details><summary><code>~OfflineRenderGraphCompiler()</code></summary>

</details>

<details><summary><code>OfflineRenderGraphCompiler(const OfflineRenderGraphCompiler&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const OfflineRenderGraphCompiler&` | - |

```cpp
OfflineRenderGraphCompiler instance(offlineRenderGraphCompiler);
```

</details>

<details><summary><code>OfflineRenderGraphCompiler& operator=(const OfflineRenderGraphCompiler&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const OfflineRenderGraphCompiler&` | - |

</details>

<details><summary><code>Scope Activate()</code></summary>

```cpp
auto result = offlineRenderGraphCompiler.Activate();
```

</details>

<details><summary><code>MeshHandle ImportExternalMesh(const rhi::ModelReplayDraw& draw, std::shared_ptr<const rhi::ModelReplayResource> vertices, std::shared_ptr<const rhi::ModelReplayResource> indices, std::string& reason)</code></summary>

Zero-copy external geometry & texture registration from an existing rhi::RenderFrame (preserves original ReplayResourceKey versions for GPU buffer/texture cache hits). Must be called inside an Activate() scope.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `draw` | `const rhi::ModelReplayDraw&` | - |
| `vertices` | `std::shared_ptr<const rhi::ModelReplayResource>` | - |
| `indices` | `std::shared_ptr<const rhi::ModelReplayResource>` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = offlineRenderGraphCompiler.ImportExternalMesh(draw, vertices, indices, reason);
```

</details>

<details><summary><code>TextureHandle ImportExternalTexture(std::shared_ptr<const rhi::ModelReplayResource> texture, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `std::shared_ptr<const rhi::ModelReplayResource>` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = offlineRenderGraphCompiler.ImportExternalTexture(texture, reason);
```

</details>

<details><summary><code>bool CompileToRenderFrame(RenderGraph& graph, RenderTextureHandle mainDepthHandle, std::uint64_t finalTargetId, std::uint64_t depthTargetId, rhi::RenderFrame& outFrame, std::string& reason)</code></summary>

Compile a recorded RenderGraph into a validated rhi::RenderFrame. Remaps the graph's final output target to `finalTargetId` and (if non-zero) `mainDepthHandle` to `depthTargetId` so external overlays can composite cleanly over the compiled frame. Must be called inside an Activate() scope.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `graph` | `RenderGraph&` | - |
| `mainDepthHandle` | `RenderTextureHandle` | - |
| `finalTargetId` | `std::uint64_t` | - |
| `depthTargetId` | `std::uint64_t` | - |
| `outFrame` | `rhi::RenderFrame&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = offlineRenderGraphCompiler.CompileToRenderFrame(graph, mainDepthHandle, finalTargetId, depthTargetId, outFrame, reason);
```

</details>

**嵌套类型**：`Scope`

**相关类型**：`graphics::RenderGraph`、`graphics::RenderGraphPass`、`graphics::GraphicsHost`

---

<a id="type-graphics-poolstats"></a>

### PoolStats <sub>结构体</sub>

CommandBufferPool 统计：获取、释放、复用、分配次数与池字节。

```cpp
struct PoolStats
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:330`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L330)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `gets` | `std::uint64_t` | `0` | - |
| `releases` | `std::uint64_t` | `0` | - |
| `reuses` | `std::uint64_t` | `0` | - |
| `allocations` | `std::uint64_t` | `0` | - |
| `bytes` | `std::size_t` | `0` | - |

---

<a id="type-graphics-programdesc"></a>

### ProgramDesc <sub>结构体</sub>

公共图形程序描述：名称、VS/PS 模块、绑定、顶点输入和颜色输出数量。

```cpp
struct ProgramDesc
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:94`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L94)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `name` | `std::string` | - | - |
| `vertex` | `ShaderModule` | `{ShaderStage::Vertex, "main", {}, {}}` | - |
| `pixel` | `ShaderModule` | `{ShaderStage::Pixel, "main", {}, {}}` | - |
| `bindings` | `std::vector<ShaderBinding>` | - | - |
| `inputs` | `std::vector<ShaderVertexInput>` | - | - |
| `colorOutputs` | `std::vector<std::uint32_t>` | `{4}` | Number of float components written to each SV_TargetN output. |

---

<a id="type-graphics-programhandle"></a>

### ProgramHandle <sub>结构体</sub>

公共图形程序句柄；由 `Graphics::CreateProgram` 创建，销毁后不可再用。

```cpp
struct ProgramHandle
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:206`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L206)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-rasterstate"></a>

### RasterState <sub>结构体</sub>

公共光栅状态：深度测试/写入、比较函数、混合因子、剔除、线框，以及模板测试与颜色写入掩码；与 RHI 的 BatchRasterState 对应。

```cpp
struct RasterState
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:167`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L167)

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
| `stencilEnable` | `bool` | `false` | 是否开启模板测试，默认关闭；Ray-MMD 的 SSSS 链会打开它并同时把颜色写入关掉。 |
| `stencilCompare` | `CompareOp` | `CompareOp::Always` | 模板比较函数：把 `stencilRef & stencilReadMask` 与当前模板值比较，默认 `Always`（总是通过）。 |
| `stencilFail` | `StencilOp` | `StencilOp::Keep` | 模板测试失败时对模板缓冲的操作，默认 `Keep`。 |
| `stencilDepthFail` | `StencilOp` | `StencilOp::Keep` | 模板测试通过、但深度测试失败时的模板操作，默认 `Keep`。 |
| `stencilPass` | `StencilOp` | `StencilOp::Keep` | 模板测试与深度测试都通过时的模板操作，默认 `Keep`。 |
| `stencilRef` | `std::uint8_t` | `0` | 模板参考值：参与比较，也在 `Replace` 时被写入；默认 0。 |
| `stencilReadMask` | `std::uint8_t` | `0xFF` | 读取模板值时与参考值一起参与比较的 8 位掩码，默认 `0xFF`（比较全部位）。 |
| `stencilWriteMask` | `std::uint8_t` | `0` | 允许写回模板缓冲的 8 位掩码，默认 0，即不写模板。 |
| `colorWriteMask` | `std::uint8_t` | `0xF` | 颜色写入掩码：bit i 对应 SV_Target i，0 表示只写深度/模板；默认 `0xF`。 |

---

<a id="type-ray-rayptpreviewdenoisegraphhandles"></a>

### RayPTPreviewDenoiseGraphHandles <sub>结构体</sub>

路径追踪预览降噪节点的图内资源句柄：曝光和权重参数缓冲区以及独立的 RGBA8 输出。

```cpp
struct RayPTPreviewDenoiseGraphHandles
```

来源：[`code/include/mikudancestudio/ray_pt_preview_denoise.hpp:13`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/ray_pt_preview_denoise.hpp#L13)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `params` | `graphics::RenderGraphBufferHandle` | `{}` | - |
| `output` | `graphics::ComputeTextureHandle` | `{}` | - |

---

<a id="type-ray-rayptpreviewdenoisepass"></a>

### RayPTPreviewDenoisePass <sub>类</sub>

路径追踪预览的用户层计算节点：读取线性 RGBA16F 纹理，在显示空间进行 3×3 双边降噪，保留原线性累积。

> Reads the imported Rgba16Float film at the denoiser's full output extent. Must be added after the path trace (and before any consumer of its result).

```cpp
class RayPTPreviewDenoisePass final : public graphics::RenderGraphPass
```

来源：[`code/include/mikudancestudio/ray_pt_preview_denoise.hpp:52`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/ray_pt_preview_denoise.hpp#L52)

继承/实现：`public`, `graphics`, `::`, `RenderGraphPass`

**方法**

<details><summary><code>RayPTPreviewDenoisePass(const RayPTPreviewDenoiseResources& resources, graphics::ComputeTextureHandle linear, RayPTPreviewDenoiseGraphHandles handles)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `resources` | `const RayPTPreviewDenoiseResources&` | - |
| `linear` | `graphics::ComputeTextureHandle` | - |
| `handles` | `RayPTPreviewDenoiseGraphHandles` | - |

```cpp
RayPTPreviewDenoisePass instance(resources, linear, handles);
```

</details>

<details><summary><code>void Setup(graphics::RenderGraphPassBuilder& builder) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `builder` | `graphics::RenderGraphPassBuilder&` | - |

```cpp
rayPTPreviewDenoisePass.Setup(builder);
```

</details>

<details><summary><code>void Execute(graphics::RenderGraphContext&) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `graphics::RenderGraphContext&` | - |

```cpp
rayPTPreviewDenoisePass.Execute(renderGraphContext);
```

</details>

---

<a id="type-ray-rayptpreviewdenoiseresources"></a>

### RayPTPreviewDenoiseResources <sub>类</sub>

管理路径追踪预览降噪程序、参数缓冲区和独立的 RGBA8 输出纹理。在资源所属的 GraphicsHost 处于绑定状态时创建、更新和释放。

> Owns a display-referred RGBA8 result, separate from the path tracer's film. Build, update and release with the owning GraphicsHost bound.

```cpp
class RayPTPreviewDenoiseResources
```

来源：[`code/include/mikudancestudio/ray_pt_preview_denoise.hpp:20`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/ray_pt_preview_denoise.hpp#L20)

**方法**

<details><summary><code>RayPTPreviewDenoiseResources() = default</code></summary>

```cpp
RayPTPreviewDenoiseResources instance();
```

</details>

<details><summary><code>~RayPTPreviewDenoiseResources()</code></summary>

</details>

<details><summary><code>RayPTPreviewDenoiseResources(const RayPTPreviewDenoiseResources&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RayPTPreviewDenoiseResources&` | - |

```cpp
RayPTPreviewDenoiseResources instance(rayPTPreviewDenoiseResources);
```

</details>

<details><summary><code>RayPTPreviewDenoiseResources& operator=(const RayPTPreviewDenoiseResources&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RayPTPreviewDenoiseResources&` | - |

</details>

<details><summary><code>bool Build(std::uint32_t width, std::uint32_t height, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = rayPTPreviewDenoiseResources.Build(width, height, reason);
```

</details>

<details><summary><code>bool UpdateParams(float exposure, float tolerance, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `exposure` | `float` | - |
| `tolerance` | `float` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = rayPTPreviewDenoiseResources.UpdateParams(exposure, tolerance, reason);
```

</details>

<details><summary><code>void Release()</code></summary>

```cpp
rayPTPreviewDenoiseResources.Release();
```

</details>

<details><summary><code>bool Valid() const</code></summary>

```cpp
auto result = rayPTPreviewDenoiseResources.Valid();
```

</details>

<details><summary><code>graphics::ComputeTextureHandle OutputTexture() const</code></summary>

```cpp
auto result = rayPTPreviewDenoiseResources.OutputTexture();
```

</details>

<details><summary><code>bool ReadOutputRgba(std::vector<std::uint8_t>& rgba, std::string& reason) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `rgba` | `std::vector<std::uint8_t>&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = rayPTPreviewDenoiseResources.ReadOutputRgba(rgba, reason);
```

</details>

---

<a id="type-ray-rayptpreviewscalepass"></a>

### RayPTPreviewScalePass <sub>类</sub>

用户层最近邻缩放节点，将 RGBA8 纹理的四个通道复制至调用方持有的独立 RGBA8 纹理；等尺寸时为逐像素复制。

> Copies/scales all four channels to a distinct, caller-owned RGBA8 texture. Both textures must be imported; width and height are the destination extent.

```cpp
class RayPTPreviewScalePass final : public graphics::RenderGraphPass
```

来源：[`code/include/mikudancestudio/ray_pt_preview_denoise.hpp:85`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/ray_pt_preview_denoise.hpp#L85)

继承/实现：`public`, `graphics`, `::`, `RenderGraphPass`

**方法**

<details><summary><code>RayPTPreviewScalePass(const RayPTPreviewScaleResources& resources, graphics::ComputeTextureHandle input, graphics::ComputeTextureHandle output, std::uint32_t width, std::uint32_t height)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `resources` | `const RayPTPreviewScaleResources&` | - |
| `input` | `graphics::ComputeTextureHandle` | - |
| `output` | `graphics::ComputeTextureHandle` | - |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |

```cpp
RayPTPreviewScalePass instance(resources, input, output, width, height);
```

</details>

<details><summary><code>void Setup(graphics::RenderGraphPassBuilder& builder) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `builder` | `graphics::RenderGraphPassBuilder&` | - |

```cpp
rayPTPreviewScalePass.Setup(builder);
```

</details>

<details><summary><code>void Execute(graphics::RenderGraphContext&) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `graphics::RenderGraphContext&` | - |

```cpp
rayPTPreviewScalePass.Execute(renderGraphContext);
```

</details>

---

<a id="type-ray-rayptpreviewscaleresources"></a>

### RayPTPreviewScaleResources <sub>类</sub>

管理可复用的 RGBA8 最近邻缩放计算程序，不持有输入或输出纹理。

> Owns only the reusable RGBA8 nearest-neighbor scale program.

```cpp
class RayPTPreviewScaleResources
```

来源：[`code/include/mikudancestudio/ray_pt_preview_denoise.hpp:67`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/ray_pt_preview_denoise.hpp#L67)

**方法**

<details><summary><code>RayPTPreviewScaleResources() = default</code></summary>

```cpp
RayPTPreviewScaleResources instance();
```

</details>

<details><summary><code>~RayPTPreviewScaleResources()</code></summary>

</details>

<details><summary><code>RayPTPreviewScaleResources(const RayPTPreviewScaleResources&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RayPTPreviewScaleResources&` | - |

```cpp
RayPTPreviewScaleResources instance(rayPTPreviewScaleResources);
```

</details>

<details><summary><code>RayPTPreviewScaleResources& operator=(const RayPTPreviewScaleResources&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RayPTPreviewScaleResources&` | - |

</details>

<details><summary><code>bool Build(std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `std::string&` | - |

```cpp
auto result = rayPTPreviewScaleResources.Build(reason);
```

</details>

<details><summary><code>void Release()</code></summary>

```cpp
rayPTPreviewScaleResources.Release();
```

</details>

<details><summary><code>bool Valid() const</code></summary>

```cpp
auto result = rayPTPreviewScaleResources.Valid();
```

</details>

---

<a id="type-ray-rayptpreviewsvgfresources"></a>

### RayPTPreviewSvgfResources <sub>类</sub>

管理同设备的预览重投影历史、亮度矩及方差引导空间滤波的计算资源。只处理显示，不写回路径追踪累积。

> Bound to the current GraphicsHost. Reuse at one extent, invalidate when scene content changes, and release with the owning host bound (like RayPTGpuResources).

```cpp
class RayPTPreviewSvgfResources
```

来源：[`code/include/mikudancestudio/ray_pt_preview_svgf.hpp:16`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/ray_pt_preview_svgf.hpp#L16)

**注意**

- 仅在图执行成功且帧未被取消时提交历史；场景、设备和尺寸不兼容时使历史失效。

**方法**

<details><summary><code>RayPTPreviewSvgfResources() = default</code></summary>

```cpp
RayPTPreviewSvgfResources instance();
```

</details>

<details><summary><code>~RayPTPreviewSvgfResources()</code></summary>

</details>

<details><summary><code>RayPTPreviewSvgfResources(const RayPTPreviewSvgfResources&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RayPTPreviewSvgfResources&` | - |

```cpp
RayPTPreviewSvgfResources instance(rayPTPreviewSvgfResources);
```

</details>

<details><summary><code>RayPTPreviewSvgfResources& operator=(const RayPTPreviewSvgfResources&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RayPTPreviewSvgfResources&` | - |

</details>

<details><summary><code>bool Build(std::uint32_t width, std::uint32_t height, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = rayPTPreviewSvgfResources.Build(width, height, reason);
```

</details>

<details><summary><code>bool UpdateParams(const RayPTCamera& camera, float exposure, std::string& reason, bool allowHistory = true, std::uint32_t filmSamples = 1, const RayPTPreviewSvgfSettings& settings = {})</code></summary>

filmSamples is the total spp already represented by the linear film. With allowHistory=false the raw film mean seeds new history without blending twice.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `camera` | `const RayPTCamera&` | - |
| `exposure` | `float` | - |
| `reason` | `std::string&` | - |
| `allowHistory` | `bool` | `true` |
| `filmSamples` | `std::uint32_t` | `1` |
| `settings` | `const RayPTPreviewSvgfSettings&` | `{}` |

```cpp
auto result = rayPTPreviewSvgfResources.UpdateParams(camera, exposure, reason, allowHistory, filmSamples, settings);
```

</details>

<details><summary><code>void CommitFrame()</code></summary>

Only after the enqueued graph has completed successfully on the GPU.

```cpp
rayPTPreviewSvgfResources.CommitFrame();
```

</details>

<details><summary><code>void InvalidateHistory()</code></summary>

```cpp
rayPTPreviewSvgfResources.InvalidateHistory();
```

</details>

<details><summary><code>void Release()</code></summary>

```cpp
rayPTPreviewSvgfResources.Release();
```

</details>

<details><summary><code>bool Valid() const</code></summary>

```cpp
auto result = rayPTPreviewSvgfResources.Valid();
```

</details>

<details><summary><code>graphics::ComputeTextureHandle OutputTexture() const</code></summary>

```cpp
auto result = rayPTPreviewSvgfResources.OutputTexture();
```

</details>

<details><summary><code>bool ReadOutputRgba(std::vector<std::uint8_t>& rgba, std::string& reason) const</code></summary>

The caller must wait for the produced frame before reading (commit may follow readback).

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `rgba` | `std::vector<std::uint8_t>&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = rayPTPreviewSvgfResources.ReadOutputRgba(rgba, reason);
```

</details>

<details><summary><code>bool ReadHistoryLength(std::vector<float>& length, std::string& reason) const</code></summary>

Explicit diagnostic readback of the last committed frame (row-major; 0 for invalid guides).

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `length` | `std::vector<float>&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = rayPTPreviewSvgfResources.ReadHistoryLength(length, reason);
```

</details>

---

<a id="type-ray-rayptpreviewsvgfsettings"></a>

### RayPTPreviewSvgfSettings <sub>结构体</sub>

交互预览 SVGF 参数：历史长度上限、相对深度误差、法线点积阈值和时域混合的最小新帧权重。

```cpp
struct RayPTPreviewSvgfSettings
```

来源：[`code/include/mikudancestudio/ray_pt_preview_svgf.hpp:7`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/ray_pt_preview_svgf.hpp#L7)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `historyMax` | `std::uint32_t` | `16` | - |
| `depthRel` | `float` | `0.05f` | - |
| `normalDot` | `float` | `0.9f` | - |
| `alphaMin` | `float` | `0.05f` | - |

---

<a id="type-graphics-rendergraph"></a>

### RenderGraph <sub>类</sub>

公共 RenderGraph 对象：Begin/End、导入/创建/持久导出纹理、graph buffer、共享 Scene namespace、AddPass、SetFinalOutput、Compile/Execute 和统计。

> A graph is built from imported/graph-owned render textures and ordered passes. Compile lowers the graph through the existing Graphics command compiler into one command buffer; Execute is the convenience compile+submit path. The graph never owns a Device or a SceneRenderer.

```cpp
class RenderGraph
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:253`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L253)

**编译并提交一个类式 Pass 图**

```cpp
RenderGraph graph;
if (!graph.Begin(reason))
    return false;

auto target = graph.CreatePersistentTexture(desc);
graph.AddPass<ClearPass>("clear", target);
graph.SetFinalOutput(target);

if (!graph.End(reason))
    return false;

CommandBuffer commands;
RenderTextureHandle finalTarget;
if (!graph.Compile(commands, finalTarget, reason))
    return false;
host.SubmitCommandBuffer(commands, &fence, reason);
```

**注意**

- Graph 每帧重建；Begin 后创建的 handle 只在当前图生命周期内有效。
- 导入纹理由调用方持有，必须保持到提交完成；持久纹理由图析构时释放。
- AddPass<T> 和 AddPass(name) 共用同一套 lowering、culling 和 barrier 规划。

**方法**

<details><summary><code>explicit RenderGraph(const RenderGraphOptions& options = {})</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `options` | `const RenderGraphOptions&` | `{}` |

```cpp
RenderGraph instance(options);
```

</details>

<details><summary><code>explicit RenderGraph(GraphicsHost& host, const RenderGraphOptions& options = {})</code></summary>

Explicitly bind this graph to a specific GraphicsHost instead of the calling thread's ambient active runtime.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `host` | `GraphicsHost&` | - |
| `options` | `const RenderGraphOptions&` | `{}` |

```cpp
RenderGraph instance(host, options);
```

</details>

<details><summary><code>~RenderGraph()</code></summary>

</details>

<details><summary><code>RenderGraph(RenderGraph&&) noexcept</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `RenderGraph&&` | - |

```cpp
RenderGraph instance(renderGraph);
```

</details>

<details><summary><code>RenderGraph& operator=(RenderGraph&&) noexcept</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `RenderGraph&&` | - |

</details>

<details><summary><code>RenderGraph(const RenderGraph&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderGraph&` | - |

```cpp
RenderGraph instance(renderGraph);
```

</details>

<details><summary><code>RenderGraph& operator=(const RenderGraph&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderGraph&` | - |

</details>

<details><summary><code>bool Begin(std::string& reason)</code></summary>

A graph is rebuilt every frame. Begin resets all handles and passes.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `std::string&` | - |

```cpp
auto result = renderGraph.Begin(reason);
```

</details>

<details><summary><code>bool End(std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `std::string&` | - |

```cpp
auto result = renderGraph.End(reason);
```

</details>

<details><summary><code>void SetSceneNamespace(std::uint64_t scene)</code></summary>

Use one SceneRenderer namespace across graphs that share exported persistent targets. Default: each Compile allocates a new namespace.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `scene` | `std::uint64_t` | - |

```cpp
renderGraph.SetSceneNamespace(scene);
```

</details>

<details><summary><code>RenderGraphTextureHandle ImportTexture(RenderTextureHandle texture)</code></summary>

Imported textures are owned by the caller and must stay alive until the submitted frame completes. The graph does not destroy them.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderTextureHandle` | - |

```cpp
auto result = renderGraph.ImportTexture(texture);
```

</details>

<details><summary><code>RenderGraphTextureHandle ImportSceneFrame(const SceneFrame& frame, std::string& reason)</code></summary>

Register all targets of a compiled SceneFrame and import its final target. Used by SceneRenderGraph's full-scene bridge.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = renderGraph.ImportSceneFrame(frame, reason);
```

</details>

<details><summary><code>TextureHandle ImportTexture(TextureHandle texture)</code></summary>

Keep sampled textures alive through compute and interleaved raster execution.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `TextureHandle` | - |

```cpp
auto result = renderGraph.ImportTexture(texture);
```

</details>

<details><summary><code>RenderGraphBufferHandle ImportBuffer(GraphicsBufferHandle buffer)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `buffer` | `GraphicsBufferHandle` | - |

```cpp
auto result = renderGraph.ImportBuffer(buffer);
```

</details>

<details><summary><code>ComputeTextureHandle ImportComputeTexture(ComputeTextureHandle texture)</code></summary>

Import an existing compute (sampled or storage) texture. Ownership stays with the caller; only a graph-local handle is created.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `ComputeTextureHandle` | - |

```cpp
auto result = renderGraph.ImportComputeTexture(texture);
```

</details>

<details><summary><code>RenderGraphAccelerationStructureHandle ImportAccelerationStructure(AccelerationStructureHandle accelerationStructure)</code></summary>

Import an existing acceleration structure (TLAS) for ray-query passes.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `accelerationStructure` | `AccelerationStructureHandle` | - |

```cpp
auto result = renderGraph.ImportAccelerationStructure(accelerationStructure);
```

</details>

<details><summary><code>AccelerationStructureHandle ResolveAccelerationStructure(RenderGraphAccelerationStructureHandle accelerationStructure) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `accelerationStructure` | `RenderGraphAccelerationStructureHandle` | - |

```cpp
auto result = renderGraph.ResolveAccelerationStructure(accelerationStructure);
```

</details>

<details><summary><code>RenderGraphBufferHandle CreateBuffer(const BufferDesc& description, ByteView initial = {})</code></summary>

Graph-owned transient buffer. Allocated immediately and destroyed with the graph; the caller must keep the graph alive until submitted work completes.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const BufferDesc&` | - |
| `initial` | `ByteView` | `{}` |

```cpp
auto result = renderGraph.CreateBuffer(description, initial);
```

</details>

<details><summary><code>GraphicsBufferHandle ResolveBuffer(RenderGraphBufferHandle buffer) const</code></summary>

Resolve an imported/transient graph buffer to its public handle. Valid after ImportBuffer/CreateBuffer.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `buffer` | `RenderGraphBufferHandle` | - |

```cpp
auto result = renderGraph.ResolveBuffer(buffer);
```

</details>

<details><summary><code>RenderGraphTextureHandle CreateTexture(const RenderTextureDesc& description)</code></summary>

Graph-owned transient texture.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const RenderTextureDesc&` | - |

```cpp
auto result = renderGraph.CreateTexture(description);
```

</details>

<details><summary><code>RenderGraphTextureHandle CreatePersistentTexture(const RenderTextureDesc& description)</code></summary>

Graph-owned persistent texture. Allocated immediately so it can be exported and imported into another RenderGraph; destroyed with this graph after submitted work completes.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const RenderTextureDesc&` | - |

```cpp
auto result = renderGraph.CreatePersistentTexture(description);
```

</details>

<details><summary><code>RenderTextureHandle ExportTexture(RenderGraphTextureHandle texture) const</code></summary>

Export an imported/persistent graph texture as a public handle. Returns an invalid handle for transients that are not allocated until Compile.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderGraphTextureHandle` | - |

```cpp
auto result = renderGraph.ExportTexture(texture);
```

</details>

<details><summary><code>std::vector<RenderTextureHandle> ProducedTextures() const</code></summary>

Persistent/owned targets produced by this graph, and public targets imported into it. RenderGraphSequence uses these to infer producer -> consumer edges between graphs.

```cpp
auto result = renderGraph.ProducedTextures();
```

</details>

<details><summary><code>std::vector<RenderTextureHandle> ImportedTextures() const</code></summary>

```cpp
auto result = renderGraph.ImportedTextures();
```

</details>

<details><summary><code>RenderGraphPassBuilder AddPass(std::string name)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `std::string` | - |

```cpp
auto result = renderGraph.AddPass(name);
```

</details>

<details><summary><code>template <class Pass, class... Args> RenderGraphPassBuilder AddPass(std::string name, Args&&... args)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `std::string` | - |
| `args` | `Args&&...` | - |

```cpp
auto result = renderGraph.AddPass(name, args);
```

</details>

<details><summary><code>RenderGraphPassBuilder AddBarrier(std::string name, RenderGraphTextureHandle texture)</code></summary>

Convenience barrier pass: Load+Store the texture and mark it as a merge boundary.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `std::string` | - |
| `texture` | `RenderGraphTextureHandle` | - |

```cpp
auto result = renderGraph.AddBarrier(name, texture);
```

</details>

<details><summary><code>RenderGraphPassBuilder AddDepthBarrier(std::string name, RenderGraphTextureHandle texture)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `std::string` | - |
| `texture` | `RenderGraphTextureHandle` | - |

```cpp
auto result = renderGraph.AddDepthBarrier(name, texture);
```

</details>

<details><summary><code>void SetFinalOutput(RenderGraphTextureHandle texture)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderGraphTextureHandle` | - |

```cpp
renderGraph.SetFinalOutput(texture);
```

</details>

<details><summary><code>bool Compile(CommandBuffer& commands, RenderTextureHandle& finalTarget, std::string& reason)</code></summary>

Lower the graph into commands. The output command buffer can be handed to GraphicsHost::SubmitCommandBuffer or Graphics::ExecuteCommandBuffer.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `commands` | `CommandBuffer&` | - |
| `finalTarget` | `RenderTextureHandle&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = renderGraph.Compile(commands, finalTarget, reason);
```

</details>

<details><summary><code>GraphicsResult Execute(GraphicsFence* fence = nullptr, std::string* reason = nullptr)</code></summary>

Compile and submit without an active GraphicsHost::BeginFrame. Returns frame_in_progress if a frame is already open.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `fence` | `GraphicsFence*` | `nullptr` |
| `reason` | `std::string*` | `nullptr` |

```cpp
auto result = renderGraph.Execute(fence, reason);
```

</details>

<details><summary><code>RenderGraphStats Stats() const</code></summary>

```cpp
auto result = renderGraph.Stats();
```

</details>

<details><summary><code>const std::vector<RenderGraphComputeFence>& ComputeFences() const</code></summary>

```cpp
auto result = renderGraph.ComputeFences();
```

</details>

<details><summary><code>const RenderGraphOptions& Options() const</code></summary>

```cpp
auto result = renderGraph.Options();
```

</details>

**相关类型**：`graphics::RenderGraphPass`、`graphics::RenderGraphSequence`、`graphics::RenderGraphOptions`

---

<a id="type-graphics-rendergraphaccelerationstructurebinding"></a>

### RenderGraphAccelerationStructureBinding <sub>结构体</sub>

RenderGraph 计算/RayQuery Pass 的加速结构绑定项，将图内加速结构句柄映射到指定着色器绑定槽位。

```cpp
struct RenderGraphAccelerationStructureBinding
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:40`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L40)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint32_t` | `0` | - |
| `accelerationStructure` | `RenderGraphAccelerationStructureHandle` | `{}` | - |

---

<a id="type-graphics-rendergraphaccelerationstructurehandle"></a>

### RenderGraphAccelerationStructureHandle <sub>结构体</sub>

RenderGraph 图内加速结构句柄，仅在所属 RenderGraph 的 Begin/End 期间有效，通过 ImportAccelerationStructure 导入外部 TLAS 获得。

```cpp
struct RenderGraphAccelerationStructureHandle
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:30`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L30)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-rendergraphbufferbinding"></a>

### RenderGraphBufferBinding <sub>结构体</sub>

RenderGraph compute buffer 绑定：槽位与图 buffer 句柄。

```cpp
struct RenderGraphBufferBinding
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:35`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L35)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint32_t` | `0` | - |
| `buffer` | `RenderGraphBufferHandle` | `{}` | - |

---

<a id="type-graphics-rendergraphbufferhandle"></a>

### RenderGraphBufferHandle <sub>结构体</sub>

公共 RenderGraph buffer 句柄；通过 `ImportBuffer` 导入，仅在图生命周期内有效。

```cpp
struct RenderGraphBufferHandle
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L25)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-rendergraphcomputebindings"></a>

### RenderGraphComputeBindings <sub>结构体</sub>

RenderGraph compute 绑定集合：图 buffer、采样纹理、图内 RenderTarget SRV、只读/可写 storage texture、sampler 与加速结构。

```cpp
struct RenderGraphComputeBindings
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:60`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L60)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `buffers` | `std::vector<RenderGraphBufferBinding>` | - | - |
| `textures` | `std::vector<ComputeTextureBinding>` | - | - |
| `storageTextures` | `std::vector<ComputeStorageTextureBinding>` | - | - |
| `graphStorageTextures` | `std::vector<RenderGraphComputeTextureBinding>` | - | - |
| `graphTextures` | `std::vector<RenderGraphSampledTextureBinding>` | - | - |
| `graphRenderTextures` | `std::vector<RenderGraphRenderTextureBinding>` | - | Graph render targets (e.g. G-Buffer color attachments) read by this compute pass as Texture2D SRVs without CPU readback. |
| `graphSampledComputeTextures` | `std::vector<RenderGraphComputeTextureBinding>` | - | Same-device compute textures bound as read-only Texture2D SRVs. |
| `samplers` | `std::vector<ComputeSamplerBinding>` | - | - |
| `accelerationStructures` | `std::vector<RenderGraphAccelerationStructureBinding>` | - | - |

---

<a id="type-graphics-rendergraphcomputefence"></a>

### RenderGraphComputeFence <sub>结构体</sub>

RenderGraph 异步 compute Pass 的完成 fence：Pass 名称与 `ComputeFence`。

```cpp
struct RenderGraphComputeFence
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:98`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L98)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `name` | `std::string` | - | - |
| `fence` | `ComputeFence` | - | - |

---

<a id="type-graphics-rendergraphcomputetexturebinding"></a>

### RenderGraphComputeTextureBinding <sub>结构体</sub>

RenderGraph compute storage texture 绑定：槽位与通过 `ImportComputeTexture` 导入的 texture 句柄。

```cpp
struct RenderGraphComputeTextureBinding
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:45`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L45)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint32_t` | `0` | - |
| `texture` | `ComputeTextureHandle` | `{}` | - |

---

<a id="type-graphics-rendergraphcontext"></a>

### RenderGraphContext <sub>类</sub>

公共 RenderGraph 回调上下文：命令缓冲、RenderTarget 解析和采样视图。

> Execution context handed to a pass render function. Commands are recorded into the frame's command stream; graph resources resolve only during this call. The context is invalid after the render function returns.

```cpp
class RenderGraphContext
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:131`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L131)

**方法**

<details><summary><code>CommandBuffer& Commands() const</code></summary>

```cpp
auto result = renderGraphContext.Commands();
```

</details>

<details><summary><code>RenderTextureHandle Resolve(RenderGraphTextureHandle texture) const</code></summary>

Resolve a graph texture for use as a color/depth attachment or blit destination. Returns an invalid handle for unknown/imported failures.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderGraphTextureHandle` | - |

```cpp
auto result = renderGraphContext.Resolve(texture);
```

</details>

<details><summary><code>RenderTextureHandle ResolveSampled(RenderGraphTextureHandle texture) const</code></summary>

Resolve a graph texture for sampled reads through the render-target texture binding path. The handle is valid only while the render function is executing.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderGraphTextureHandle` | - |

```cpp
auto result = renderGraphContext.ResolveSampled(texture);
```

</details>

<details><summary><code>void AppendSceneFrame(const SceneFrame& frame)</code></summary>

Replay an already-compiled SceneFrame inside this pass. Used while the MMD draw-list bridge is migrated to native graph draws.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |

```cpp
renderGraphContext.AppendSceneFrame(frame);
```

</details>

---

<a id="type-graphics-rendergraphoptions"></a>

### RenderGraphOptions <sub>结构体</sub>

公共 RenderGraph 选项：Pass 裁剪、相邻/native Pass 合并、Store 裁剪、MSAA、transient 别名和 owned buffer 回收。

```cpp
struct RenderGraphOptions
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:75`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L75)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `allowPassCulling` | `bool` | `true` | Remove passes whose outputs cannot reach the final output. Passes that write imported textures or opt out with AllowPassCulling(false) are roots. |
| `mergeAdjacentPasses` | `bool` | `false` | Merge adjacent passes with compatible attachments. Off by default: render funcs are opaque and may contain side effects. |
| `nativePassBatching` | `bool` | `true` | Reduce platform native-render-pass boundaries (Vulkan VkRendering batches) by merging compatible adjacent passes. This is not a Vulkan subpass; it batches dynamic-rendering passes into fewer attachments switches. |
| `trimIntermediateStores` | `bool` | `true` | Turn an intermediate Store into Discard when no later pass reads it. |
| `samples` | `std::uint32_t` | `1` | Multisample the compiled frame and resolve back to single-sample targets. |
| `aliasTransientTextures` | `bool` | `false` | Reuse one temporary allocation for graph textures with disjoint lifetimes and identical descriptions. Diagnostic until enabled. |
| `recycleOwnedBuffers` | `bool` | `false` | Recycle graph-owned buffers at the next Begin. The caller must ensure previous GPU work completed (for example GraphicsHost::WaitForPending). |

---

<a id="type-graphics-rendergraphpass"></a>

### RenderGraphPass <sub>类</sub>

类式 RenderGraph Pass 基类：Setup 声明资源和读写，Execute 只记录绘制/拷贝命令；附件与 render pass 生命周期由图持有。

> Class-based authoring layer. Setup declares resources/dependencies on the pass builder; Execute records only draw/copy work. The graph owns attachment begin/end and barrier scheduling.

```cpp
class RenderGraphPass
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:160`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L160)

**用类式 Pass 清空目标**

```cpp
class ClearPass : public RenderGraphPass {
public:
    explicit ClearPass(RenderGraphTextureHandle target) : target_(target) {}
    void Setup(RenderGraphPassBuilder& builder) override {
        builder.UseColorBuffer(target_, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 1, 0, 1});
    }
    void Execute(RenderGraphContext&) override {}
private:
    RenderGraphTextureHandle target_;
};

graph.AddPass<ClearPass>("class_clear", target);
```

**在类式 Pass 中读取上一步结果**

```cpp
class EffectPass : public RenderGraphPass {
public:
    EffectPass(RenderGraphTextureHandle source, RenderGraphTextureHandle target)
        : source_(source), target_(target) {}

    void Setup(RenderGraphPassBuilder& builder) override {
        builder.ReadTexture(source_);
        builder.UseColorBuffer(target_, 0, LoadOp::Clear, StoreOp::Store);
    }

    void Execute(RenderGraphContext& ctx) override {
        ctx.Commands().SetTexture(0, ctx.ResolveSampled(source_));
        ctx.Commands().DrawMesh(mesh_, Matrix4x4{}, material_);
    }
private:
    RenderGraphTextureHandle source_, target_;
    MeshHandle mesh_;
    MaterialHandle material_;
};
```

**注意**

- AddPass<T> 会立即调用 Setup，再把 Execute 作为 render function 保存到 Compile 阶段。
- Execute 中不要调用 SetRenderTarget 或 BeginRenderPass；附件由 UseColorBuffer/UseDepthBuffer 声明，Graph 负责绑定。
- RenderGraphPassBuilder 只在 Setup 调用期间有效，不能保存到 Pass 对象中。

**方法**

<details><summary><code>virtual ~RenderGraphPass() = default</code></summary>

</details>

<details><summary><code>virtual void Setup(RenderGraphPassBuilder& builder) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `builder` | `RenderGraphPassBuilder&` | - |

```cpp
renderGraphPass.Setup(builder);
```

</details>

<details><summary><code>virtual void Execute(RenderGraphContext& context) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `context` | `RenderGraphContext&` | - |

```cpp
renderGraphPass.Execute(context);
```

</details>

**相关类型**：`graphics::RenderGraph`、`graphics::RenderGraphPassBuilder`、`graphics::RenderGraphContext`

---

<a id="type-graphics-rendergraphpassbuilder"></a>

### RenderGraphPassBuilder <sub>类</sub>

公共 RenderGraph Pass 构建器：声明颜色/深度附件、读取、写入和录制回调，以及同步 compute dispatch。

> Fluent pass description. The builder borrows the graph; do not keep it past the graph's End/Compile call.

```cpp
class RenderGraphPassBuilder
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:169`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L169)

**方法**

<details><summary><code>RenderGraphPassBuilder() = default</code></summary>

```cpp
RenderGraphPassBuilder instance();
```

</details>

<details><summary><code>RenderGraphTextureHandle ReadTexture(RenderGraphTextureHandle texture)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderGraphTextureHandle` | - |

```cpp
auto result = renderGraphPassBuilder.ReadTexture(texture);
```

</details>

<details><summary><code>RenderGraphTextureHandle WriteTexture(RenderGraphTextureHandle texture)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderGraphTextureHandle` | - |

```cpp
auto result = renderGraphPassBuilder.WriteTexture(texture);
```

</details>

<details><summary><code>RenderGraphTextureHandle UseColorBuffer(RenderGraphTextureHandle texture, std::uint32_t index = 0, LoadOp load = LoadOp::Clear, StoreOp store = StoreOp::Store, Color clear = {0, 0, 0, 1}, float clearDepth = 1, std::uint8_t clearStencil = 0)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderGraphTextureHandle` | - |
| `index` | `std::uint32_t` | `0` |
| `load` | `LoadOp` | `LoadOp::Clear` |
| `store` | `StoreOp` | `StoreOp::Store` |
| `clear` | `Color` | `{0, 0, 0, 1}` |
| `clearDepth` | `float` | `1` |
| `clearStencil` | `std::uint8_t` | `0` |

```cpp
auto result = renderGraphPassBuilder.UseColorBuffer(texture, index, load, store, clear, clearDepth, clearStencil);
```

</details>

<details><summary><code>RenderGraphTextureHandle UseDepthBuffer(RenderGraphTextureHandle texture, LoadOp load = LoadOp::Clear, StoreOp store = StoreOp::Store, float clearDepth = 1, std::uint8_t clearStencil = 0)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderGraphTextureHandle` | - |
| `load` | `LoadOp` | `LoadOp::Clear` |
| `store` | `StoreOp` | `StoreOp::Store` |
| `clearDepth` | `float` | `1` |
| `clearStencil` | `std::uint8_t` | `0` |

```cpp
auto result = renderGraphPassBuilder.UseDepthBuffer(texture, load, store, clearDepth, clearStencil);
```

</details>

<details><summary><code>RenderGraphTextureHandle CreateTransientTexture(const RenderTextureDesc& description)</code></summary>

Graph-owned render target. Its lifetime is derived from the passes that reference it; transient textures are allocated as temporary render targets during Compile.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `description` | `const RenderTextureDesc&` | - |

```cpp
auto result = renderGraphPassBuilder.CreateTransientTexture(description);
```

</details>

<details><summary><code>void GenerateMips(RenderGraphTextureHandle texture)</code></summary>

Independent mip-chain operation. When set, the pass must not have color or depth attachments, sampled reads, or a render function.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `texture` | `RenderGraphTextureHandle` | - |

```cpp
renderGraphPassBuilder.GenerateMips(texture);
```

</details>

<details><summary><code>void DispatchCompute(ComputeProgramHandle program, const ComputeBufferBinding* bindings, std::uint32_t bindingCount, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ)</code></summary>

Synchronous compute dispatch. In the first graph-compute contract all compute passes execute, in declaration order, after the render commands are compiled and before the frame is submitted. Buffers are external GraphicsBufferHandles; the graph does not own them. A compute pass cannot have color/depth attachments or a render function.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const ComputeBufferBinding*` | - |
| `bindingCount` | `std::uint32_t` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |

```cpp
renderGraphPassBuilder.DispatchCompute(program, bindings, bindingCount, groupsX, groupsY, groupsZ);
```

</details>

<details><summary><code>void DispatchCompute(ComputeProgramHandle program, const ComputeBindings& bindings, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const ComputeBindings&` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |

```cpp
renderGraphPassBuilder.DispatchCompute(program, bindings, groupsX, groupsY, groupsZ);
```

</details>

<details><summary><code>void DispatchCompute(ComputeProgramHandle program, const RenderGraphComputeBindings& bindings, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const RenderGraphComputeBindings&` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |

```cpp
renderGraphPassBuilder.DispatchCompute(program, bindings, groupsX, groupsY, groupsZ);
```

</details>

<details><summary><code>void DispatchComputeAsync(ComputeProgramHandle program, const ComputeBindings& bindings, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ)</code></summary>

Queue this compute pass on the async compute queue. The caller receives ComputeFence objects after Compile and must wait before consuming results from graphics work.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const ComputeBindings&` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |

```cpp
renderGraphPassBuilder.DispatchComputeAsync(program, bindings, groupsX, groupsY, groupsZ);
```

</details>

<details><summary><code>void DispatchComputeAsync(ComputeProgramHandle program, const RenderGraphComputeBindings& bindings, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const RenderGraphComputeBindings&` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |

```cpp
renderGraphPassBuilder.DispatchComputeAsync(program, bindings, groupsX, groupsY, groupsZ);
```

</details>

<details><summary><code>void DispatchRayQuery(ComputeProgramHandle program, const ComputeBindings& bindings, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ)</code></summary>

Inline ray-tracing dispatch (VK_KHR_ray_query on Lavapipe or RT-capable GPUs). Validates rayQuery capability and tracks the pass in RenderGraphStats::rayTracingPasses.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const ComputeBindings&` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |

```cpp
renderGraphPassBuilder.DispatchRayQuery(program, bindings, groupsX, groupsY, groupsZ);
```

</details>

<details><summary><code>void DispatchRayQuery(ComputeProgramHandle program, const RenderGraphComputeBindings& bindings, std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `program` | `ComputeProgramHandle` | - |
| `bindings` | `const RenderGraphComputeBindings&` | - |
| `groupsX` | `std::uint32_t` | - |
| `groupsY` | `std::uint32_t` | - |
| `groupsZ` | `std::uint32_t` | - |

```cpp
renderGraphPassBuilder.DispatchRayQuery(program, bindings, groupsX, groupsY, groupsZ);
```

</details>

<details><summary><code>bool HasComputeWork() const</code></summary>

```cpp
auto result = renderGraphPassBuilder.HasComputeWork();
```

</details>

<details><summary><code>void MarkBarrier()</code></summary>

Marks this pass as an explicit execution barrier: it keeps Load/Store attachments and prevents adjacent-pass merging across it. Backend layout barriers are still derived from resource use.

```cpp
renderGraphPassBuilder.MarkBarrier();
```

</details>

<details><summary><code>void AllowMerge(bool allow)</code></summary>

Allow native-pass batching across this pass. Passes with a render func default to false because render funcs are opaque.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `allow` | `bool` | - |

```cpp
renderGraphPassBuilder.AllowMerge(allow);
```

</details>

<details><summary><code>void SetRenderFunc(RenderGraphRenderFunc function)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `function` | `RenderGraphRenderFunc` | - |

```cpp
renderGraphPassBuilder.SetRenderFunc(function);
```

</details>

<details><summary><code>void UseSceneFrame(const SceneFrame& frame, RenderGraphTextureHandle finalTarget)</code></summary>

Mark this pass as a replay of a compiled SceneFrame. The pass writes the final graph texture; the frame's own target attachments are replayed.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |
| `finalTarget` | `RenderGraphTextureHandle` | - |

```cpp
renderGraphPassBuilder.UseSceneFrame(frame, finalTarget);
```

</details>

<details><summary><code>void UseSceneFramePass(const SceneFrame& frame, std::size_t scenePass, RenderGraphTextureHandle finalTarget)</code></summary>

Replay one optimized SceneFrame pass (self_shadow/main/post_process).

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |
| `scenePass` | `std::size_t` | - |
| `finalTarget` | `RenderGraphTextureHandle` | - |

```cpp
renderGraphPassBuilder.UseSceneFramePass(frame, scenePass, finalTarget);
```

</details>

<details><summary><code>void AllowPassCulling(bool allow)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `allow` | `bool` | - |

```cpp
renderGraphPassBuilder.AllowPassCulling(allow);
```

</details>

<details><summary><code>void SetName(std::string name)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `std::string` | - |

```cpp
renderGraphPassBuilder.SetName(name);
```

</details>

---

<a id="type-graphics-rendergraphrendertexturebinding"></a>

### RenderGraphRenderTextureBinding <sub>结构体</sub>

RenderGraph compute 读取光栅 RenderTarget 的绑定：槽位与图内 RenderGraphTextureHandle（零读回作为 Texture2D SRV）。

```cpp
struct RenderGraphRenderTextureBinding
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:55`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L55)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint32_t` | `0` | - |
| `texture` | `RenderGraphTextureHandle` | `{}` | - |

---

<a id="type-graphics-rendergraphsampledtexturebinding"></a>

### RenderGraphSampledTextureBinding <sub>结构体</sub>

RenderGraph compute 采样纹理绑定：槽位与通过 `ImportTexture(TextureHandle)` 导入的采样纹理。

```cpp
struct RenderGraphSampledTextureBinding
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:50`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L50)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `std::uint32_t` | `0` | - |
| `texture` | `TextureHandle` | `{}` | - |

---

<a id="type-graphics-rendergraphsequence"></a>

### RenderGraphSequence <sub>类</sub>

多图调度器：从各图 Produced/Imported 纹理推导依赖，稳定拓扑排序后编译、提交并等待每个 RenderGraph。

> Minimal multi-graph scheduler. Graphs are compiled and submitted in Add order; every graph completes before the next begins. This is the explicit ShadowGraph -> MainGraph scheduling contract until cross-graph dependency analysis is available. Added graphs remain owned by the caller.

```cpp
class RenderGraphSequence
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:449`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L449)

**方法**

<details><summary><code>explicit RenderGraphSequence(std::uint64_t sceneNamespace = 0)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `sceneNamespace` | `std::uint64_t` | `0` |

```cpp
RenderGraphSequence instance(sceneNamespace);
```

</details>

<details><summary><code>~RenderGraphSequence()</code></summary>

</details>

<details><summary><code>RenderGraphSequence(const RenderGraphSequence&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderGraphSequence&` | - |

```cpp
RenderGraphSequence instance(renderGraphSequence);
```

</details>

<details><summary><code>RenderGraphSequence& operator=(const RenderGraphSequence&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RenderGraphSequence&` | - |

</details>

<details><summary><code>bool Add(RenderGraph& graph, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `graph` | `RenderGraph&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = renderGraphSequence.Add(graph, reason);
```

</details>

<details><summary><code>bool Execute(GraphicsHost& host, std::uint32_t timeoutMs, GraphicsFence* finalFence, std::string& reason)</code></summary>

Compile and submit every graph in Add order. Each submission is waited for before the next graph is compiled/submitted.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `host` | `GraphicsHost&` | - |
| `timeoutMs` | `std::uint32_t` | - |
| `finalFence` | `GraphicsFence*` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = renderGraphSequence.Execute(host, timeoutMs, finalFence, reason);
```

</details>

<details><summary><code>std::size_t Size() const</code></summary>

```cpp
auto result = renderGraphSequence.Size();
```

</details>

<details><summary><code>void Clear()</code></summary>

```cpp
renderGraphSequence.Clear();
```

</details>

---

<a id="type-graphics-rendergraphstats"></a>

### RenderGraphStats <sub>结构体</sub>

公共 RenderGraph 统计：声明/编译/裁剪 Pass、native 批次、barrier、异步 compute、导入/transient/reused buffer、持久/导入纹理和别名诊断。

```cpp
struct RenderGraphStats
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:103`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L103)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `declaredPasses` | `std::uint32_t` | `0` | - |
| `compiledPasses` | `std::uint32_t` | `0` | - |
| `culledPasses` | `std::uint32_t` | `0` | - |
| `transientTextures` | `std::uint32_t` | `0` | - |
| `aliasCandidates` | `std::uint32_t` | `0` | - |
| `aliasedTextures` | `std::uint32_t` | `0` | - |
| `colorAttachments` | `std::uint32_t` | `0` | - |
| `drawCalls` | `std::uint32_t` | `0` | - |
| `computePasses` | `std::uint32_t` | `0` | - |
| `nativePassBatches` | `std::uint32_t` | `0` | Backend render-pass boundaries in the compiled frame: the passes the renderer opens as one native render pass (Vulkan vkCmdBeginRendering / D3D11 OMSetRenderTargets). Copy and mip-generation passes run outside a render pass and are excluded, so this can be lower than compiledPasses. |
| `barriers` | `std::uint32_t` | `0` | - |
| `asyncComputePasses` | `std::uint32_t` | `0` | - |
| `importedBuffers` | `std::uint32_t` | `0` | - |
| `transientBuffers` | `std::uint32_t` | `0` | - |
| `reusedBuffers` | `std::uint32_t` | `0` | - |
| `importedComputeTextures` | `std::uint32_t` | `0` | - |
| `importedSampledTextures` | `std::uint32_t` | `0` | - |
| `persistentTextures` | `std::uint32_t` | `0` | - |
| `rayTracingPasses` | `std::uint32_t` | `0` | - |
| `importedAccelerationStructures` | `std::uint32_t` | `0` | - |
| `dependencyEdges` | `std::uint32_t` | `0` | Diagnostics from the internal frame-graph compiler. They describe the dependency/barrier planning work already performed by the backend. |
| `mergedPasses` | `std::uint32_t` | `0` | - |
| `trimmedStores` | `std::uint32_t` | `0` | - |
| `maxLiveTargets` | `std::uint32_t` | `0` | - |
| `reusedFrameSchedule` | `bool` | `false` | - |

---

<a id="type-graphics-rendergraphtexturehandle"></a>

### RenderGraphTextureHandle <sub>结构体</sub>

公共 RenderGraph 纹理句柄；只在 Begin/Compile 生命周期内有效。

> Graph-local texture identity. Handles are only valid between Begin and End (or Compile) of the owning RenderGraph and never expose render-texture IDs to the caller.

```cpp
struct RenderGraphTextureHandle
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:20`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L20)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-rendertargetbinding"></a>

### RenderTargetBinding <sub>结构体</sub>

单个颜色或深度附件：纹理句柄、load/store、清屏值。

```cpp
struct RenderTargetBinding
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:282`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L282)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `texture` | `RenderTextureHandle` | - | - |
| `load` | `LoadOp` | `LoadOp::Clear` | - |
| `store` | `StoreOp` | `StoreOp::Store` | - |
| `clear` | `Color` | `{0, 0, 0, 1}` | - |
| `clearDepth` | `float` | `1` | - |
| `clearStencil` | `std::uint8_t` | `0` | - |
| `resolve` | `RenderTextureHandle` | `{}` | Optional single-sample resolve destination, used by multisampled graph transport. Zero means no resolve. |

---

<a id="type-graphics-rendertargetreadback"></a>

### RenderTargetReadback <sub>结构体</sub>

公共渲染目标回读结果：尺寸、公共格式与紧密排列的 RGBA8/深度字节；仅用于验证、导出和 A/B，不作为每帧业务读回路径。

```cpp
struct RenderTargetReadback
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:335`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L335)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:245`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L245)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:194`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L194)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-sampleraddressmode"></a>

### SamplerAddressMode <sub>枚举</sub>

公共着色器采样器寻址模式：Clamp（边界钳制）或 Wrap（平铺重复）。

> Texture coordinate addressing mode for public generic shader sampler bindings.

```cpp
enum class SamplerAddressMode
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:46`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L46)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Clamp` | `0` | - |
| `Wrap` | `1` | - |

---

<a id="type-graphics-samplerfiltermode"></a>

### SamplerFilterMode <sub>枚举</sub>

公共着色器采样器过滤模式：Point（最近邻）或 Linear（双线性）。

> Texture sampling filter mode for public generic shader sampler bindings.

```cpp
enum class SamplerFilterMode
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:41`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L41)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Point` | `0` | - |
| `Linear` | `1` | - |

---

<a id="type-graphics-scenedrawitem"></a>

### SceneDrawItem <sub>结构体</sub>

场景绘制项：public mesh/material、世界变换和 opaque 队列标记。

```cpp
struct SceneDrawItem
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:357`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L357)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `mesh` | `MeshHandle` | - | - |
| `material` | `MaterialHandle` | - | - |
| `transform` | `Matrix4x4` | - | - |
| `opaque` | `bool` | `true` | - |

---

<a id="type-graphics-scenedrawlist"></a>

### SceneDrawList <sub>类</sub>

SceneRenderGraph 的绘制列表；由 DrawSceneObjectPass 按 opaque/transparent 消费。

```cpp
class SceneDrawList
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:364`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L364)

**填充场景绘制列表**

```cpp
SceneDrawList draws;
draws.Add({mesh, material, Matrix4x4{}, true});
draws.Add({blendMesh, blendMaterial, Matrix4x4{}, false});
```

**注意**

- 列表不拥有 mesh/material，调用方必须保证它们活到提交完成。
- opaque=true 进入 SceneOpaque，false 进入 SceneTransparent。

**方法**

<details><summary><code>void Clear()</code></summary>

```cpp
sceneDrawList.Clear();
```

</details>

<details><summary><code>void Add(SceneDrawItem item)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `item` | `SceneDrawItem` | - |

```cpp
sceneDrawList.Add(item);
```

</details>

<details><summary><code>const std::vector<SceneDrawItem>& Items() const</code></summary>

```cpp
auto result = sceneDrawList.Items();
```

</details>

**相关类型**：`graphics::SceneDrawItem`、`graphics::DrawSceneObjectPass`

---

<a id="type-graphics-sceneframe"></a>

### SceneFrame <sub>类</sub>

不透明场景帧：由场景层生产、宿主内部导入 Graphics；携带 scene id，支持同一宿主隔离多个 GraphicsScene 的资源版本。

> Immutable scene snapshot produced by the scene layer and imported into the Graphics host. Applications never inspect or construct RHI frames directly.

```cpp
class SceneFrame
```

来源：[`code/include/mikudancestudio/graphics_host.hpp:19`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_host.hpp#L19)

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

<details><summary><code>std::uint64_t RenderSceneId() const</code></summary>

Renderer scene namespace needed when a RenderGraph samples a target produced by this frame.

```cpp
auto result = sceneFrame.RenderSceneId();
```

</details>

<details><summary><code>std::uint64_t SceneId() const</code></summary>

Scene namespace used by the host; distinct per GraphicsScene.

```cpp
auto result = sceneFrame.SceneId();
```

</details>

<details><summary><code>const SceneFrame* ShadowFrame() const</code></summary>

Optional shadow-only producer frame submitted before this frame.

```cpp
auto result = sceneFrame.ShadowFrame();
```

</details>

<details><summary><code>void AttachShadowFrame(SceneFrame shadowFrame)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `shadowFrame` | `SceneFrame` | - |

```cpp
sceneFrame.AttachShadowFrame(shadowFrame);
```

</details>

---

<a id="type-graphics-sceneframecommandpass"></a>

### SceneFrameCommandPass <sub>类</sub>

按 SceneFrame 编译流中的 target 边界拆分的类式 Graph Pass；每个分组以 SetTargets 开始，保留 depth/color 附件。

```cpp
class SceneFrameCommandPass : public RenderGraphPass
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:386`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L386)

继承/实现：`public`, `RenderGraphPass`

**注意**

- SceneFrame 编译流按 SetTargets 边界拆分；每个分组保留自己的 color/depth 附件。
- SceneRenderGraph 的 BeginSceneFrame 路径会为每个分组创建一个类 Pass。
- 分组是 command stream 重放，不是对象级 draw list。

**方法**

<details><summary><code>SceneFrameCommandPass(const SceneFrame& frame, std::size_t scenePass, RenderGraphTextureHandle finalTarget) : frame_(frame), scenePass_(scenePass), finalTarget_(finalTarget)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |
| `scenePass` | `std::size_t` | - |
| `finalTarget` | `RenderGraphTextureHandle` | - |

```cpp
SceneFrameCommandPass instance(frame, scenePass, finalTarget);
```

</details>

<details><summary><code>void Setup(RenderGraphPassBuilder& builder) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `builder` | `RenderGraphPassBuilder&` | - |

```cpp
sceneFrameCommandPass.Setup(builder);
```

</details>

<details><summary><code>void Execute(RenderGraphContext&) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `RenderGraphContext&` | - |

```cpp
sceneFrameCommandPass.Execute(renderGraphContext);
```

</details>

**相关类型**：`graphics::SceneFramePass`、`graphics::SceneRenderGraph`

---

<a id="type-graphics-sceneframepass"></a>

### SceneFramePass <sub>类</sub>

完整 SceneFrame 的类式 Graph Pass bridge：Setup 声明最终目标，Compile 时合并已编译的 SceneFrame command stream。

```cpp
class SceneFramePass : public RenderGraphPass
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:374`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L374)

继承/实现：`public`, `RenderGraphPass`

**完整 SceneFrame 作为一个 Pass**

```cpp
graph.AddPass<SceneFramePass>("FullScene", frame, finalTarget);
```

**注意**

- Bridge Pass：Compile 时合并 SceneFrame 已编译 command stream 和 registry。
- 用于迁移期；MMD 原生 draw list 迁移完成后应替换为 DrawSceneObjectPass。

**方法**

<details><summary><code>SceneFramePass(const SceneFrame& frame, RenderGraphTextureHandle finalTarget) : frame_(frame), finalTarget_(finalTarget)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |
| `finalTarget` | `RenderGraphTextureHandle` | - |

```cpp
SceneFramePass instance(frame, finalTarget);
```

</details>

<details><summary><code>void Setup(RenderGraphPassBuilder& builder) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `builder` | `RenderGraphPassBuilder&` | - |

```cpp
sceneFramePass.Setup(builder);
```

</details>

<details><summary><code>void Execute(RenderGraphContext& context) override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `context` | `RenderGraphContext&` | - |

```cpp
sceneFramePass.Execute(context);
```

</details>

**相关类型**：`graphics::SceneRenderGraph`、`graphics::SceneFrameCommandPass`

---

<a id="type-graphics-scenerendergraph"></a>

### SceneRenderGraph <sub>类</sub>

Scene 级类式 RenderGraph：BeginScene 创建 color/depth 并收集 Configure/Opaque/Transparent，或 BeginSceneFrame 将完整 SceneFrame 作为类 Pass 重放。

> Scene-level class-pass graph. BeginScene owns the color/depth targets; CollectPasses adds the screenshot-style pass sequence.

```cpp
class SceneRenderGraph : public RenderGraph
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:427`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L427)

继承/实现：`public`, `RenderGraph`

**标准场景图（public draw list）**

```cpp
SceneRenderGraph graph;
if (!graph.BeginScene(colorDesc, depthDesc, reason))
    return false;

SceneDrawList draws;
draws.Add({mesh, material, Matrix4x4{}, true});
graph.SetDrawList(&draws);
graph.CollectPasses({0, 0, 0, 1});
if (!graph.End(reason))
    return false;
```

**完整 MMD SceneFrame 桥接**

```cpp
SceneRenderGraph graph;
if (!graph.BeginSceneFrame(fullMainFrame, reason))
    return false;
graph.CollectPasses();
if (!graph.End(reason))
    return false;
```

**注意**

- BeginScene 创建的 color/depth 是 Graph 持久目标，Targets() 在 CollectPasses 前后都可读取。
- BeginSceneFrame 当前是迁移桥：按 SceneFrame target 边界拆成 SceneFrameCommandPass，重放已编译 command stream，不是原生 DrawRenderers。
- 完整场景 bridge 与直接 SceneFrame 提交做过 A/B；存在极小像素差，不应当作逐字节等价。

**方法**

<details><summary><code>explicit SceneRenderGraph(const RenderGraphOptions& options = {})</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `options` | `const RenderGraphOptions&` | `{}` |

```cpp
SceneRenderGraph instance(options);
```

</details>

<details><summary><code>bool BeginScene(const RenderTextureDesc& color, const RenderTextureDesc& depth, std::string& reason)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `color` | `const RenderTextureDesc&` | - |
| `depth` | `const RenderTextureDesc&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = sceneRenderGraph.BeginScene(color, depth, reason);
```

</details>

<details><summary><code>bool BeginSceneFrame(const SceneFrame& frame, std::string& reason)</code></summary>

Full-scene bridge: replay a compiled SceneFrame as a class pass. This is the migration seam until MMD exposes a native scene render list.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `const SceneFrame&` | - |
| `reason` | `std::string&` | - |

```cpp
auto result = sceneRenderGraph.BeginSceneFrame(frame, reason);
```

</details>

<details><summary><code>void SetDrawList(const SceneDrawList* draws)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `draws` | `const SceneDrawList*` | - |

```cpp
sceneRenderGraph.SetDrawList(draws);
```

</details>

<details><summary><code>void CollectPasses(Color clear = {0, 0, 0, 1})</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `clear` | `Color` | `{0, 0, 0, 1}` |

```cpp
sceneRenderGraph.CollectPasses(clear);
```

</details>

<details><summary><code>const SceneRenderTargets& Targets() const</code></summary>

```cpp
auto result = sceneRenderGraph.Targets();
```

</details>

**相关类型**：`graphics::RenderGraphPass`、`graphics::SceneFramePass`、`graphics::SceneFrameCommandPass`、`graphics::DrawSceneObjectPass`

---

<a id="type-graphics-scenerendertargets"></a>

### SceneRenderTargets <sub>结构体</sub>

SceneRenderGraph 的 color/depth 图内目标句柄。

```cpp
struct SceneRenderTargets
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:352`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L352)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `color` | `RenderGraphTextureHandle` | - | - |
| `depth` | `RenderGraphTextureHandle` | - | - |

---

<a id="type-graphics-shaderbinding"></a>

### ShaderBinding <sub>结构体</sub>

公共着色器绑定声明：种类、槽位、阶段掩码、字节数、可选的反射变量名（D3D11 按名对齐原生寄存器）、成员、sRGB、采样器过滤/寻址状态与只读 storage buffer 提示。

```cpp
struct ShaderBinding
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:59`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L59)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `kind` | `ShaderBindingKind` | `ShaderBindingKind::Constants` | - |
| `slot` | `std::uint32_t` | `0` | - |
| `stages` | `std::uint32_t` | `2` | Bit set: Vertex = 1, Pixel = 2, Compute = 4. |
| `bytes` | `std::uint32_t` | `0` | - |
| `members` | `std::vector<ShaderConstantMember>` | - | - |
| `srgb` | `bool` | `false` | - |
| `filter` | `SamplerFilterMode` | `SamplerFilterMode::Linear` | - |
| `address` | `SamplerAddressMode` | `SamplerAddressMode::Clamp` | - |
| `maxAnisotropy` | `std::uint32_t` | `1` | - |
| `readOnly` | `bool` | `false` | DXIL namespace hint: read-only StorageBuffer binds as an SRV (t#), writable as a UAV (u#). Reflection-based DXBC/HLSL paths ignore it. |
| `name` | `std::string` | - | Optional declaration name for reflection-based D3D11 binding resolution. It must match the HLSL variable/cbuffer name when set; the portable slot remains the key used by dispatch bindings and the other backends. |

---

<a id="type-graphics-shaderbindingkind"></a>

### ShaderBindingKind <sub>枚举</sub>

公共着色器绑定种类：Constants、Texture、Sampler、StorageBuffer、StorageTexture。

```cpp
enum class ShaderBindingKind
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:17`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L17)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Constants` | `0` | - |
| `Texture` | `1` | - |
| `Sampler` | `2` | - |
| `StorageBuffer` | `3` | - |
| `StorageTexture` | `4` | - |
| `AccelerationStructure` | `5` | - |

---

<a id="type-graphics-shaderconstantmember"></a>

### ShaderConstantMember <sub>结构体</sub>

公共常量成员反射：名称、类型、偏移、数组数量和步长。

```cpp
struct ShaderConstantMember
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:51`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L51)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `name` | `std::string` | - | - |
| `type` | `ShaderValueType` | `ShaderValueType::Float4` | - |
| `offset` | `unsigned` | `0` | - |
| `count` | `unsigned` | `1` | Matrices are row-major float4 rows. Arrays use a 16-byte stride. |

---

<a id="type-graphics-shadermodule"></a>

### ShaderModule <sub>结构体</sub>

公共着色器模块：阶段、入口、HLSL 源码、SPIR-V 字节和旧版 HLSL 标记。

```cpp
struct ShaderModule
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:85`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L85)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `stage` | `ShaderStage` | `ShaderStage::Vertex` | - |
| `entry` | `std::string` | `"main"` | - |
| `hlsl` | `std::string` | - | DX11/DX12/Null consume HLSL. Vulkan/Metal consume SPIR-V; supply both when the same program is intended to run on several backends. |
| `spirv` | `std::vector<std::uint8_t>` | - | - |

---

<a id="type-graphics-shaderstage"></a>

### ShaderStage <sub>枚举</sub>

公共着色器阶段：Vertex、Pixel、Compute。

> Public generic shader program description. It mirrors the portable RHI shader contract but contains only standard-library types. A program is immutable after creation; DrawMesh/Blit resolve it through MaterialDesc.

```cpp
enum class ShaderStage
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L12)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Vertex` | `0` | - |
| `Pixel` | `1` | - |
| `Compute` | `2` | - |

---

<a id="type-graphics-shadervaluetype"></a>

### ShaderValueType <sub>枚举</sub>

公共着色器常量成员类型（float/int/uint/bool 及其向量/矩阵）。

```cpp
enum class ShaderValueType
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L25)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Float` | `0` | - |
| `Float2` | `1` | - |
| `Float3` | `2` | - |
| `Float4` | `3` | - |
| `Int` | `4` | - |
| `UInt` | `5` | - |
| `Matrix4x4` | `6` | - |

---

<a id="type-graphics-shadervertexformat"></a>

### ShaderVertexFormat <sub>枚举</sub>

公共顶点输入格式。

```cpp
enum class ShaderVertexFormat
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:34`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L34)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Float2` | `0` | - |
| `Float3` | `1` | - |
| `Float4` | `2` | - |
| `Rgba8` | `3` | - |

---

<a id="type-graphics-shadervertexinput"></a>

### ShaderVertexInput <sub>结构体</sub>

公共顶点输入声明：语义、格式、槽位和偏移。

```cpp
struct ShaderVertexInput
```

来源：[`code/include/mikudancestudio/graphics/program.hpp:79`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/program.hpp#L79)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `semantic` | `std::string` | - | - |
| `semanticIndex` | `std::uint32_t` | `0` | - |
| `location` | `std::uint32_t` | `0` | - |
| `offset` | `std::uint32_t` | `0` | - |
| `format` | `ShaderVertexFormat` | `ShaderVertexFormat::Float3` | - |

---

<a id="type-graphics-stencilop"></a>

### StencilOp <sub>枚举</sub>

模板操作：在模板测试失败、深度测试失败或两者都通过时，决定如何改写模板缓冲中的当前值。分别用于 `graphics::RasterState` 的 `stencilFail` / `stencilDepthFail` / `stencilPass`；取值与 RHI 及 D3D/Vulkan 后端枚举一一对应（从 `Keep = 1` 起连续编号），转换时不需要查表。

> Stencil operation for fail / depth-fail / pass. Values match the RHI and backend enumerations (Keep = 1) so the public state maps without a table.

```cpp
enum class StencilOp
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:78`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L78)

**注意**

- 模板比较使用 `stencilRef & stencilReadMask`，写入受 `stencilWriteMask` 掩码限制；两者都是 8 位。
- `Replace` 写入的是完整的 `stencilRef`（仍受 `stencilWriteMask` 限制），常用于把通过测试的像素标记成新的模板值。

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Keep` | `1` | 保留当前模板值，不写入（默认值）。 |
| `Zero` | `2` | 把模板值写为 0。 |
| `Replace` | `3` | 用参考值 `stencilRef` 替换当前模板值。 |
| `IncrementSaturate` | `4` | 模板值加 1，达到上限 255 后保持饱和，不再增长。 |
| `DecrementSaturate` | `5` | 模板值减 1，减到 0 后保持饱和，不再下降。 |
| `Invert` | `6` | 对模板值按位取反（只在 8 位模板位内翻转）。 |
| `IncrementWrap` | `7` | 模板值加 1，超过 255 时回绕到 0。 |
| `DecrementWrap` | `8` | 模板值减 1，小于 0 时回绕到 255。 |

---

<a id="type-graphics-storeop"></a>

### StoreOp <sub>枚举</sub>

Pass 附件的存储策略：写回或丢弃本次结果。

```cpp
enum class StoreOp
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:44`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L44)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:119`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L119)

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

来源：[`code/include/mikudancestudio/graphics/system_info.hpp:32`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/system_info.hpp#L32)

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

来源：[`code/include/mikudancestudio/graphics/system_info.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/system_info.hpp#L8)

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
| `formats` | `std::array<FormatSupport, static_cast<std::size_t>(GraphicsFormat::R16Float) + 1>` | `{}` | Indexed by GraphicsFormat; filled by the context capability probe. The size is derived from the last enumerator so a new format cannot silently fall outside the probe. |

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:124`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L124)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:161`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L161)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:190`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L190)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value` | `std::uint64_t` | `0` | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-graphics-texturemippolicy"></a>

### TextureMipPolicy <sub>枚举</sub>

采样纹理的 mip 策略：单层或生成线性 mip 链。

```cpp
enum class TextureMipPolicy
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:156`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L156)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:48`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L48)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:146`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L146)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `x` | `std::uint32_t` | `0` | - |
| `y` | `std::uint32_t` | `0` | - |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `minDepth` | `float` | `0` | - |
| `maxDepth` | `float` | `1` | - |

---

## 嵌套类型

<a id="type-graphics-graphicshost-bindscope"></a>

### GraphicsHost::BindScope <sub>类</sub>

GraphicsHost 的 RAII 线程局部绑定作用域：进入时将目标宿主设为当前线程活动的 GraphicsRuntime，析构时自动恢复先前的宿主绑定，支持硬件 GPU 与 Lavapipe 软件光追等多宿主安全并存。

> RAII scope that binds this host as the calling thread's active Graphics runtime for static Graphics::* / SystemInfo::Current() calls, restoring the previous binding on exit. Multiple GraphicsHost instances may coexist in the same process (e.g. hardware RADV + software Lavapipe RT).

```cpp
class BindScope
```

来源：[`code/include/mikudancestudio/graphics_host.hpp:143`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_host.hpp#L143)

**方法**

<details><summary><code>explicit BindScope(GraphicsHost& host)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `host` | `GraphicsHost&` | - |

```cpp
BindScope instance(host);
```

</details>

<details><summary><code>~BindScope()</code></summary>

</details>

<details><summary><code>BindScope(const BindScope&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const BindScope&` | - |

```cpp
BindScope instance(bindScope);
```

</details>

<details><summary><code>BindScope& operator=(const BindScope&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const BindScope&` | - |

</details>

<details><summary><code>BindScope(BindScope&& other) noexcept</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `other` | `BindScope&&` | - |

```cpp
BindScope instance(other);
```

</details>

<details><summary><code>BindScope& operator=(BindScope&&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `BindScope&&` | - |

</details>

---

<a id="type-graphics-offlinerendergraphcompiler-scope"></a>

### OfflineRenderGraphCompiler::Scope <sub>类</sub>

OfflineRenderGraphCompiler 的 RAII 运行时激活作用域，在作用域内将离线编译器上下文绑定为当前活动的 GraphicsRuntime。

> RAII scope that binds this compiler's offline GraphicsRuntime as active for Graphics::CreateProgram/CreateMaterial/CreateMesh/RenderGraph::Compile, restoring any previous active runtime when destroyed.

```cpp
class Scope
```

来源：[`code/include/mikudancestudio/graphics_frame_compiler.hpp:26`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_frame_compiler.hpp#L26)

**方法**

<details><summary><code>explicit Scope(OfflineRenderGraphCompiler& owner)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `owner` | `OfflineRenderGraphCompiler&` | - |

```cpp
Scope instance(owner);
```

</details>

<details><summary><code>~Scope()</code></summary>

</details>

<details><summary><code>Scope(const Scope&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const Scope&` | - |

```cpp
Scope instance(scope);
```

</details>

<details><summary><code>Scope& operator=(const Scope&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const Scope&` | - |

</details>

---

## 别名

- [`RenderGraphRenderFunc`](#type-graphics-rendergraphrenderfunc) = `std::function<void(RenderGraphContext&)>`
- [`TemporaryTextureId`](#type-graphics-temporarytextureid) = `RenderTextureHandle`

<a id="type-graphics-rendergraphrenderfunc"></a>

### RenderGraphRenderFunc <sub>别名</sub>

公共 RenderGraph 录制回调：在 Pass 内通过 `RenderGraphContext` 录制命令。

```cpp
using RenderGraphRenderFunc = std::function<void(RenderGraphContext&)>;
```

来源：[`code/include/mikudancestudio/graphics/render_graph.hpp:155`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/render_graph.hpp#L155)

---

<a id="type-graphics-temporarytextureid"></a>

### TemporaryTextureId <sub>别名</sub>

临时渲染目标的句柄别名；在 ReleaseTemporaryRT 前有效。

```cpp
using TemporaryTextureId = RenderTextureHandle;
```

来源：[`code/include/mikudancestudio/graphics/types.hpp:237`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L237)

---

## 自由函数

#### `AddRayPTPreviewSvgfPasses`

向当前图添加预览的时域重投影和方差引导空间滤波，返回显示用 RGBA8 图内资源。

```cpp
graphics::ComputeTextureHandle AddRayPTPreviewSvgfPasses(graphics::RenderGraph& graph, RayPTPreviewSvgfResources& resources, graphics::ComputeTextureHandle linear, graphics::ComputeTextureHandle guidePosition, graphics::ComputeTextureHandle guideNormal)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `graph` | `graphics::RenderGraph&` | - |
| `resources` | `RayPTPreviewSvgfResources&` | - |
| `linear` | `graphics::ComputeTextureHandle` | - |
| `guidePosition` | `graphics::ComputeTextureHandle` | - |
| `guideNormal` | `graphics::ComputeTextureHandle` | - |

返回：`graphics::ComputeTextureHandle`

```cpp
auto result = AddRayPTPreviewSvgfPasses(graph, resources, linear, guidePosition, guideNormal);
```

来源：[`code/include/mikudancestudio/ray_pt_preview_svgf.hpp:63`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/ray_pt_preview_svgf.hpp#L63)

---

#### `ImportFrameMesh`

在当前绑定的 GraphicsHost 上注册一段顶点或索引绘制范围。同一模型的多个材质分段可以共享不可变的顶点与索引缓冲。

```cpp
MeshHandle ImportFrameMesh(const rhi::ModelReplayDraw& draw, std::shared_ptr<const rhi::ModelReplayResource> vertices, std::shared_ptr<const rhi::ModelReplayResource> indices, std::string& reason)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `draw` | `const rhi::ModelReplayDraw&` | - |
| `vertices` | `std::shared_ptr<const rhi::ModelReplayResource>` | - |
| `indices` | `std::shared_ptr<const rhi::ModelReplayResource>` | - |
| `reason` | `std::string&` | - |

返回：`MeshHandle`

```cpp
auto result = ImportFrameMesh(draw, vertices, indices, reason);
```

来源：[`code/include/mikudancestudio/graphics_frame_compiler.hpp:64`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_frame_compiler.hpp#L64)

---

#### `ImportRayPTPreviewDenoiseResources`

把预览降噪参数缓冲区与输出纹理导入当前 RenderGraph，保留调用方对实际资源的所有权。

```cpp
RayPTPreviewDenoiseGraphHandles ImportRayPTPreviewDenoiseResources(graphics::RenderGraph& graph, const RayPTPreviewDenoiseResources& resources)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `graph` | `graphics::RenderGraph&` | - |
| `resources` | `const RayPTPreviewDenoiseResources&` | - |

返回：`RayPTPreviewDenoiseGraphHandles`

```cpp
auto result = ImportRayPTPreviewDenoiseResources(graph, resources);
```

来源：[`code/include/mikudancestudio/ray_pt_preview_denoise.hpp:46`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/ray_pt_preview_denoise.hpp#L46)

---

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:130`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L130)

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

来源：[`code/include/mikudancestudio/graphics/types.hpp:133`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics/types.hpp#L133)

---

#### `ShareFrameTarget`

在绑定的宿主上，将最近提交的 RGBA8 目标排队复制为兼容适配器可以导入的独立显存快照。

```cpp
std::shared_ptr<const rhi::SharedRgbaBuffer> ShareFrameTarget(RenderTextureHandle target, unsigned width, unsigned height, const std::array<std::uint8_t, 16>& destinationDevice)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `target` | `RenderTextureHandle` | - |
| `width` | `unsigned` | - |
| `height` | `unsigned` | - |
| `destinationDevice` | `const std::array<std::uint8_t, 16>&` | - |

返回：`std::shared_ptr<const rhi::SharedRgbaBuffer>`

```cpp
auto result = ShareFrameTarget(target, width, height, destinationDevice);
```

来源：[`code/include/mikudancestudio/graphics_frame_compiler.hpp:71`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/include/mikudancestudio/graphics_frame_compiler.hpp#L71)

---
