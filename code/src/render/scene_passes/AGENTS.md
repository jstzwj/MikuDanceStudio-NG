# code/src/render/scene_passes

用户层的场景 pass 实现（Shadow / Main / 光追等），通过继承公开的 `RenderGraphPass` 组成一帧。

## 边界（强制）

- 不加入 `mikudancestudio_graphics` 的源列表；由应用或工具自行编译并链接。
- 只依赖公开头（`code/include/mikudancestudio/graphics/render_graph.hpp` 等），不 include 系统层私有头。

## 新增代码放哪

- 新 pass → 本目录；光追相关 → `ray/` 子目录。

## 改完必须验证

- 构建链接该 pass 的应用/工具 target，并用 A-B 对照确认像素稳定。

## 已知坑

- scene pass 布局、target id、`ImportSceneFrame`/`ImportTexture`、`AddPass` 顺序、
  `ReadTexture` 依赖和 `SetFinalOutput` 全部由本层负责，系统层不会代劳。
