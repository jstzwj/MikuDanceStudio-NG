# MikuDanceStudio NG · RHI 开发者参考

> 本页由 `docs/wiki/tools/gen_rhi_docs.py` 从 RHI 头文件自动生成，请勿手工编辑。新增或修改类型后重新运行生成器。

这是 MikuDanceStudio NG 的 RHI（渲染硬件接口）公开 API 参考。站点按模块列出所有公开类型、成员、函数和典型调用方式；数据由 `include/mikudancestudio/rhi*.hpp` 自动提取，并由维护者补充中文摘要与调用示例。

当前收录 **333** 个公开类型（另有 7 个嵌套类型）、**1628** 个成员、**393** 个枚举值、**157** 个自由函数。

## 快速开始

```cpp
using namespace mikudancestudio::rhi;

// frame 是上一步构造好的 RenderFrame
BackendOptions options;
options.backend = DefaultBackend();
auto native = CreateOffscreenBackendDevice(1280, 720, options);
if (!native)
    return 1; // native.reason 给出原因

SceneRenderer renderer(*native.device);
PreparedModelFrame prepared;
auto preparedResult = renderer.Prepare(1, frame, prepared);
if (!preparedResult)
    return 1; // preparedResult.reason

CompletionToken token;
auto submitResult = renderer.Submit(prepared, token);
if (!submitResult)
    return 1; // submitResult.reason

renderer.Collect();
renderer.Unload(1);
```

## 设计原则

1. 数据与设备解耦：CPU 只生产不可变快照（`id + version`），GPU 资源只是缓存。
2. 显式帧图：一帧由有序 Pass 组成，附件访问、`load/store`、采样依赖全部写成数据。
3. 失败原子化：先校验、后变更；不支持就在准备阶段返回明确原因，绝不画半帧。
4. 身份与完成令牌：`device identity + epoch + handle generation + completion token` 回答“这是谁的数据、还能不能用、何时能释放”。

## 模块

| 模块 | 内容 | 类型 |
| --- | --- | --- |
| [设备与能力](device.md) | Device & capabilities | 15 |
| [资源描述](resources.md) | Resource descriptions | 28 |
| [光栅与绘制](raster.md) | Raster state & draws | 14 |
| [帧图与渲染通道](frame.md) | Frame graph & passes | 22 |
| [材质与模型管线](material.md) | Materials & model pipeline | 30 |
| [着色器程序](shader.md) | Shader programs | 28 |
| [场景提交与预览](scene.md) | Scene submission & preview | 22 |
| [窗口表面与交换链](surface.md) | Surfaces & swapchain | 15 |
| [资产、图像与字节](assets.md) | Assets, images & bytes | 11 |
| [平台后端](backend.md) | Platform backends | 25 |
| [应用层图形接口](graphics.md) | Graphics API | 117 |
| [交互预览内部实现](preview_internal.md) | Interactive preview internals | 2 |
| [诊断与回放](diagnostics.md) | Diagnostics & replay | 4 |

## 阅读建议

1. 先读 `rhi::Device` 和 `rhi::RenderFrame`，理解“设备契约 + 帧快照”两个边界。
1. 再看 `rhi::SceneRenderer`：`Prepare → Submit → Collect` 是普通渲染的主路径。
1. 需要窗口时读 `rhi::ScenePreviewController`、`rhi::Swapchain` 和 `rhi::WindowSurfaceSource`。
1. 需要自定义绘制或 MME 时读 `rhi::ShaderPipeline`、`rhi::ModelPipeline` 和 `rhi::MaterialShaderInputs`。
1. 需要移植对照时读“诊断与回放”，但生产路径不得依赖本组。

## 文档约定

- 所有描述类型都是值语义；修改描述后需要重新 Prepare 或重新创建资源。
- `rhi::Handle` 是弱句柄：`generation` 与 `device` 都非零才有效，不能只检查 index。
- 失败先于变更：`Prepare`、`Validate*` 和 `Begin*` 对不支持的组合必须在提交前返回原因。
- 帧内目标使用 `uint64_t` 身份，不能使用名称或原生句柄。
- 平台窗口类型只出现在“窗口表面与交换链”，不进入场景层。
- 矩阵为行主序、行向量乘法；投影使用 D3D 深度区间 `[0,1]`，后端负责显式转换。
- 本 wiki 以公开头文件为主；显式列入“交互预览内部实现”的类型不属于公开 API，`detail` 命名空间不生成类型或函数条目。

## 维护

```sh
python3 docs/wiki/tools/gen_rhi_docs.py
python3 docs/wiki/tools/gen_rhi_docs.py --check
```

所有渲染相关新增类型都必须在本 wiki 中登记，并补充中文摘要与调用示例。
