# code/src/render/graphics

RenderGraph 系统层：资源导入、barrier、pass 调度，以及 scene 帧的生产。

## 边界（强制）

- 不得硬编码应用/场景专用的 pass 类型或顺序；`AddPass<...>` 的调用属于用户层。
- 不得 include `code/src/render/scene_passes/` 的任何头。
- 不得新增 `BeginSceneFrameSplit` 一类的固定管线入口；`BeginSceneFrame` 只是 full-scene 兼容桥接。

## 新增代码放哪

- 系统层能力 → 本目录；场景专用 pass → `code/src/render/scene_passes/`。

## 改完必须验证

- 单独构建 `mikudancestudio_graphics` 必须成功（证明系统层不依赖用户 pass）。
- 调整分层后跑既有 sequence 的 SHA-256 / A-B 对照，确认像素稳定。

## 已知坑

- pass 顺序与 target id 由用户层决定，系统层只负责校验依赖与调度。
