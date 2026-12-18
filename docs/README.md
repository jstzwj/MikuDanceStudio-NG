# 文档索引

项目介绍与故事：[English](../README.md) · [简体中文](../README.zh-CN.md) · [日本語](../README.ja.md)。

构建步骤见项目 [README](../README.md#building-from-source)，版本、打包与发布流程见 [RELEASES](RELEASES.md)。

## 当前维护文档

| 文档 | 内容 |
|---|---|
| [本机视觉回归必读](LOCAL_VISUAL_REGRESSION.md) | 本机 Xwayland/RADV 截图、模型场景、相机键与判读（改视口/相机前必读） |
| [跨平台计划](../cross_platform_plan.md) | NG 独立维护路线、P0–P3 验收和后续阶段 |
| [P3 验收](CROSS_PLATFORM_P3.md) | 三平台渲染／呈现、恢复、性能预算及硬件测量边界 |
| [P4 验收](P4_ACCEPTANCE_STATUS.md) | 基础编辑器阶段验收范围和延后补验的真实混合 DPI |
| [P5 实施计划](CROSS_PLATFORM_P5.md) | 无 D3DX 的 MME 前端、实例／语义／脚本、四后端及 Qt 接入 |
| [CI 失败核查](CI_STATUS.md) | 近期 Actions 红灯原因、历史修复与当前验证结果 |
| [架构](ARCHITECTURE.md) | 子系统、模块边界与有意保留的兼容偏差 |
| [踩坑与排障](PITFALLS.md) | 可复用的环境、渲染、媒体和 FX9/Ray 踩坑结论 |
| [源码结构检查](SOURCE_STRUCTURE.md) | Qt 窗口职责拆分、超过 2,000 行的自有源码及后续边界 |
| [Qt 主界面对齐](QT_UI_ALIGNMENT.md) | 截图差异修正、场景状态区别和隐藏窗口验证范围 |
| [Qt 发布包](DISTRIBUTION.md) | `out/build` 构建、`out/dist` 运行目录及三平台运行库 |
| [可移植内核](M1_PORTABLE_CORE.md) | 格式文档、场景会话和 Windows 适配边界 |
| [RHI 架构](RHI_ARCHITECTURE.md) | 资源生命周期、CPU 场景输入及 DX9／DX11／DX12 预览 |
| [RHI 设计总览](RHI_DESIGN_OVERVIEW.md) | 图文梳理分层、帧模型、资源与 Pass 契约、后端差异及设计取舍 |
| [Unity 渲染上层 API 参考](UNITY_RENDERING_API_REFERENCE.md) | CommandBuffer / Graphics / SystemInfo / CommandBufferPool 的 URP 语义与陷阱 |
| [渲染封装层设计](RENDERING_API_ENCAPSULATION.md) | 应用只经四个对象、RHI 内部化、RenderGraph 路线与迁移里程碑 |
| [公共 RenderGraph](RENDER_GRAPH.md) | RenderGraph 对象/资源句柄/RenderFunc、自定义 Program、MRT/MSAA/别名及 Phase 4 边界 |
| [RenderGraph 光线追踪能力盘点](RENDER_GRAPH_RAYTRACING.md) | AS 导入/RT dispatch 的系统层 API、用户层 RT pass、后端契约、配置、验证与集成缺口 |
| [Phase 4 现代执行设计](PHASE4_MODERN_EXECUTION.md) | compute/storage buffer/异步队列/barrier/native pass 的 RHI 契约与实施顺序 |
| [RHI 计算后端补齐计划](RHI_COMPUTE_BACKFILL_PLAN.md) | D3D11/D3D12/Metal compute 与 D3D12 光追的补齐阶段、验收、设计与风险 |
| [方案 3 与 CPU 参考光追对齐计划](SCHEME3_CPU_PARITY_PLAN.md) | CPU/方案 3 差异清单、分阶段对齐路线、验收矩阵与风险 |
| [方案 3 对齐验收报告](SCHEME3_CPU_PARITY_REPORT.md) | 30 项门禁结果、13 项已修缺陷、2 个已知缺口、负结果与剩余工作 |
| [方案 3 对齐后续任务](SCHEME3_CPU_PARITY_NEXT_STEPS.md) | 接手清单：提交基线、两个缺口的验证步骤、采样/光谱的前置实验与排期 |
| [渲染封装层测试与 A/B](RENDERING_API_TEST_PLAN.md) | 契约测试、GPU 集成、A/B 矩阵、CI 与验收标准 |
| [RHI 功能支持](RHI_FEATURE_SUPPORT.md) | 多通道附件与资源依赖契约、后端支持及离屏验收 |
| [Linux Vulkan 黑屏排查](LINUX_VULKAN_BLACK_VIEWPORT.md) | Xvfb／沙箱下的设备可见性、DRI3 呈现、硬件与软件截图模式 |
| [移植与验证状态](PORTING_STATUS.md) | 最近验证结果和仍未覆盖的行为 |
| [x64 兼容性基准](X64_RECONSTRUCTION.md) | 参考版本、数值兼容要求与验证记录 |
| [源码格式](FORMATTING.md) | clang-format、VS Code formatter 和批量格式检查命令 |
| [诊断工具](../tools/README.md) | 保留的手动审计、数据对比和 PageHeap 工具及其适用范围 |

维护规则集中在上述文档中，最新验证结果更新到移植状态。历史调查、重构过程和对齐台账可通过 Git 历史查阅；复用旧结论前须重新核对架构、参考版本和实际输入。
