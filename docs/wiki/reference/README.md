# RHI 参考索引

> 由 `docs/wiki/tools/gen_rhi_docs.py` 自动生成。

| 页面 | 内容 |
| --- | --- |
| [设备与能力](device.md) | 后端选择、设备抽象、能力查询、完成令牌和资源生命周期。应用代码通常不直接持有 Device，而是通过 SceneRenderer 或 ScenePreviewController 使用它。 |
| [资源描述](resources.md) | 句柄、缓冲区、纹理、采样器和显式历史状态。所有描述都是值语义，创建后由设备返回带 generation 的弱句柄。 |
| [光栅与绘制](raster.md) | 固定管线和模型批次共用的光栅、深度、混合、模板、视口与绘制描述。 |
| [帧图与渲染通道](frame.md) | RenderFrame 是不可变 CPU 帧快照：目标、资源版本和有序 Pass 都写成数据，交给 SceneRenderer 校验并提交。 |
| [材质与模型管线](material.md) | MMD 模型/配饰的材质级输入、toon/sphere 级联、采样策略、阴影与后处理状态。 |
| [着色器程序](shader.md) | 通用着色器程序描述、反射布局、资源绑定和验证入口；MME/FX9 由上层前端生成本组中的描述。 |
| [场景提交与预览](scene.md) | 场景层：Prepare/Submit/Collect、窗口预览控制器，以及屏幕纹理历史等场景级产物。 |
| [窗口表面与交换链](surface.md) | 宿主窗口租约、交换链描述、表面健康状态和重建结果。平台窗口类型只在本组出现，不进入场景层。 |
| [资产、图像与字节](assets.md) | 内置资产、PNG/BMP/TGA 解码、mip 准备、RGBA 图像、共享快照字节和 half-float 转换。 |
| [平台后端](backend.md) | D3D9 / D3D11 / D3D12 / Vulkan / Metal 的工厂、统计、诊断读取和后端专属辅助类型。 |
| [应用层图形接口](graphics.md) | CommandBuffer / Graphics / SystemInfo / CommandBufferPool：应用层录制、调度、能力查询与命令缓冲区复用；RHI 类型不进入这一层。 |
| [交互预览内部实现](preview_internal.md) | 应用内部的同设备预览接线，不属于公开 API；设备、借用上下文及帧租约有严格的线程和生命周期约束。 |
| [诊断与回放](diagnostics.md) | 仅在 MIKUDANCESTUDIO_DIAG 或 CPU 渲染移植路径中启用的历史审计、DX9 快照和真实批次捕获。普通渲染不得依赖本组。 |

交互式站点：`docs/wiki/index.html`（可直接打开，或在仓库根目录运行 `python3 -m http.server 8080` 后访问 `/docs/wiki/`）。
