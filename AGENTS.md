# MikuDanceStudio

MikuMikuDance v9.32 的行为级移植（C++ / Win32 / DirectX 9），准备开源。

## 提交规范（强制）

- **禁止**在 commit message 中添加 `Co-Authored-By: Claude`（或任何 AI 署名/尾注）。
  历史上的此类尾注已全部移除；未来的提交同样不得添加。
- 提交 C/C++ 改动前用 `python scripts/format_sources.py --check --staged` 检查暂存内容。
  工具安装和 Git 钩子的启用方式见 [源码格式](docs/FORMATTING.md)。

## 文档维护（强制）

- 新增或修改 `include/mikudancestudio/rhi*.hpp` 中的公开渲染类型时，必须同步更新
  `wiki/tools/annotations.json`，运行 `python3 wiki/tools/gen_rhi_docs.py`，并保证
  `python3 wiki/tools/gen_rhi_docs.py --check --strict --require-annotations` 通过。
- 新增其他渲染相关头文件时，在 `wiki/tools/gen_rhi_docs.py` 的 `HEADER_ORDER` 与
  `HEADER_GROUP` 中登记。
- 新增类型必须在 `annotations.json` 中补充中文摘要；调用示例、注意事项和相关类型按需补充。
  摘要由 `--require-annotations` 强制检查。
- 生成的 `wiki/data/`、`wiki/reference/`、`wiki/github-wiki/` 与
  `wiki/tools/annotations.json` 必须一起提交；GitHub Wiki 用
  `wiki/tools/publish_github_wiki.sh` 重新发布。

## RenderGraph 分层约束（强制）

- **系统层**是 `graphics::RenderGraph` / `SceneRenderGraph` 及其资源导入、barrier、pass 调度；
  不得硬编码应用/场景专用的 pass 类型或顺序。
- `AddPass<ShadowGraphPass>` / `AddPass<MainGraphPass>` 等调用属于用户层，
  只能出现在应用、工具或 `src/render/scene_passes/` 的调用方；`render_graph.cpp`
  不得 include 用户 pass，也不得新增 `BeginSceneFrameSplit` 一类固定管线入口。
- **用户层**通过继承公开的 `RenderGraphPass` 实现 pass，只依赖
  `include/mikudancestudio/graphics/render_graph.hpp` 等公开头文件；由用户层负责
  scene pass 布局、target id、`ImportSceneFrame` / `ImportTexture`、`AddPass` 顺序、
  `ReadTexture` 依赖和 `SetFinalOutput`。
- `src/render/scene_passes/` 是用户层实现，不加入 `mikudancestudio_graphics`
  的 `CMakeLists.txt` 源列表；应用/工具自行编译并链接。
- `SceneRenderGraph::BeginSceneFrame` 是保留的 full-scene 兼容桥接，仅用于
  没有原生 scene render list 的帧；新的场景专用 pass 组合不得再向系统层加固定分支。
- 调整分层后必须验证像素结果稳定（existing sequence 的 SHA-256 / A-B 对照），
  并保证系统层单独构建不依赖用户 pass。

## 本机视觉回归（必读）

- 在本机运行、截图或评审编辑器视觉结果（视口、相机、模型加载、合成、窗口呈现）
  之前，先读 [`docs/LOCAL_VISUAL_REGRESSION.md`](docs/LOCAL_VISUAL_REGRESSION.md)。
- 该文档固定的流程与坑：Xwayland `:0` + DRI3 + RADV 的硬件截图；用
  `EditorSession` 生成可打开的 PMM；相机键 `parentModel=-1`、负 `distance`；
  “Operation failed” 未映射对话框、全白视口和 `xwd -root` 失败的判读。
- `graphics_api_window` 的 WSI 挂起（如有）是独立测试问题，不能据此宣称编辑器
  窗口无法验证；视觉证据放 `out/evidence/ui-launch/`，不要覆盖仓库根目录的用户截图。
