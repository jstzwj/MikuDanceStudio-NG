# MikuDanceStudio

MikuMikuDance v9.32 的行为级移植（C++ / Win32 / DirectX 9），准备开源。

## 目录地图

新增文件前先看 [新代码放哪](docs/process/WHERE_TO_PUT_CODE.md)。

顶层按用途分四个容器：`code/`（构建与测试的全部输入）、`docs/`（文档、RHI 参考站
`docs/wiki/`、界面原型 docs/design）、`res/`（程序运行时加载的资源）、`out/`（构建产物，未入库）。
根目录只留项目元信息文件。

| 目录 | 职责 | 动之前必须知道 |
|---|---|---|
| `code/src/render/rhi/` | 跨后端设备/资源/命令抽象 | 公开头在 `code/src/render/rhi/include/mikudancestudio/`，只对内部 target 可见，不得经 target interface 泄漏 |
| `code/src/render/graphics/` | RenderGraph 系统层与 scene 帧生产 | 系统层不得硬编码场景专用 pass |
| `code/src/render/scene_passes/` | 用户层 pass 实现 | 不加入 `mikudancestudio_graphics` 源列表 |
| `code/src/render/{mme,rt,vulkan}/` | MME 语义与调度 / 光追 / Vulkan 后端 | 见各目录既有实现，勿新建并行目录 |
| `code/src/io/` | 文件格式编解码 | 二进制布局有 x64 证据门禁，不得"顺手修正" |
| `code/src/model/` `code/src/physics/` | 模型运行时、变形、材质 / Bullet 桥接 | 不修改 vendor 的 Bullet 源码 |
| `code/src/editor/` | 编辑器命令、会话、撤销 | 渲染资源不进 undo/document 状态 |
| `code/src/frontend_qt/` `code/src/window/` | Qt 前端 / Win32 原版行为恢复 | `code/src/window/` 改动需对照原版 oracle |
| `code/src/app/` `code/src/main/` `code/src/media/` `code/src/cli/` | 装配、入口、媒体/音频、CLI 入口 | — |
| `code/include/mikudancestudio/` | 公共头（不含 RHI 头） | RHI 头在 `code/src/render/rhi/include/`，两个根共用 `mikudancestudio/` 前缀 |
| `code/tests/` | 单元/集成/GPU/oracle 测试与 fixture | 约 615 个文件同目录，按 `<module>_*` 前缀检索 |
| `code/tools/` | 按生命周期分 `build/ release/ capture/ analyze/ programs/ archive/` | 与 `code/scripts/`（仓库自检）不是一类；见 `code/tools/AGENTS.md` |
| `code/cmake/` | 构建模块与入口项目 | 桌面入口是 `code/cmake/portable-editor`，不是根 `CMakeLists.txt` |
| `docs/` | 文档 | 索引 `docs/README.md` 由 `code/scripts/gen_docs_index.py` 生成 |
| `docs/wiki/` | RHI 开发参考（生成物） | 改头文件后重新生成，不得手改产物 |
| `res/assets/` `res/effects/` `res/translations/` `res/licenses/` | 运行资源、MME 示例效果、翻译、许可证 | 原顶层的 assets/effects、translations、licenses 已并入 |
| `res/examples/` | 示例场景作者源 | 编辑器运行时副本在 `res/assets/examples/`，两者都要保留 |
| `code/third_party/` `code/recipes/` `code/profiles/` `code/requirements/` | vendor 源码、Bullet 配方、conan profile、pip 清单 | — |

界面原型与设计稿放在 docs/design（UI 并行工作流产出，未入库，不参与构建；原型与渲染截图在
docs/design/<feature>/）。

## out/ 产物规则（强制）

`out/` 是构建、打包与验证产物的落盘区，规则见 [out/AGENTS.md](out/AGENTS.md)，
设计与清理流程见 [产物规则与清理方案](docs/process/OUT_ARTIFACTS.md)。三条底线：

- 除白名单目录外不得在 `out/` 下创建任何东西；临时产物只放 `out/scratch/<任务名>/`；
- 收工前必须删掉自己的临时目录，禁止把一次性脚本、截图、日志扔在 `out/` 根目录；
- 禁止 `out/build-*` 之类的第二棵构建树，也不许把 git clone/worktree 放进 `out/`。

```sh
python code/scripts/clean_out.py --apply --task <任务名>   # 删自己的临时目录
python code/scripts/check_out_layout.py --strict            # 必须通过
```

## 提交规范（强制）

- **禁止**在 commit message 中添加 `Co-Authored-By: Claude`（或任何 AI 署名/尾注）。
  历史上的此类尾注已全部移除；未来的提交同样不得添加。
- 提交 C/C++ 改动前用 `python code/scripts/format_sources.py --check --staged` 检查暂存内容。
  工具安装和 Git 钩子的启用方式见 [源码格式](docs/process/FORMATTING.md)。

## 文档维护（强制）

- 新增或修改 `code/src/render/rhi/include/mikudancestudio/rhi*.hpp` 中的公开渲染类型时，必须同步更新
  `docs/wiki/tools/annotations.json`，运行 `python3 docs/wiki/tools/gen_rhi_docs.py`，并保证
  `python3 docs/wiki/tools/gen_rhi_docs.py --check --strict --require-annotations` 通过。
- 新增其他渲染相关头文件时，在 `docs/wiki/tools/gen_rhi_docs.py` 的 `HEADER_ORDER` 与
  `HEADER_GROUP` 中登记。
- 新增类型必须在 `annotations.json` 中补充中文摘要；调用示例、注意事项和相关类型按需补充。
  摘要由 `--require-annotations` 强制检查。
- 生成的 `docs/wiki/data/`、`docs/wiki/reference/`、`docs/wiki/github-wiki/` 与
  `docs/wiki/tools/annotations.json` 必须一起提交；GitHub Wiki 用
  `docs/wiki/tools/publish_github_wiki.sh` 重新发布。

## RenderGraph 分层约束（强制）

- **系统层**是 `graphics::RenderGraph` / `SceneRenderGraph` 及其资源导入、barrier、pass 调度；
  不得硬编码应用/场景专用的 pass 类型或顺序。
- `AddPass<ShadowGraphPass>` / `AddPass<MainGraphPass>` 等调用属于用户层，
  只能出现在应用、工具或 `code/src/render/scene_passes/` 的调用方；`render_graph.cpp`
  不得 include 用户 pass，也不得新增 `BeginSceneFrameSplit` 一类固定管线入口。
- **用户层**通过继承公开的 `RenderGraphPass` 实现 pass，只依赖
  `code/include/mikudancestudio/graphics/render_graph.hpp` 等公开头文件；由用户层负责
  scene pass 布局、target id、`ImportSceneFrame` / `ImportTexture`、`AddPass` 顺序、
  `ReadTexture` 依赖和 `SetFinalOutput`。
- `code/src/render/scene_passes/` 是用户层实现，不加入 `mikudancestudio_graphics`
  的 `CMakeLists.txt` 源列表；应用/工具自行编译并链接。
- `SceneRenderGraph::BeginSceneFrame` 是保留的 full-scene 兼容桥接，仅用于
  没有原生 scene render list 的帧；新的场景专用 pass 组合不得再向系统层加固定分支。
- 调整分层后必须验证像素结果稳定（existing sequence 的 SHA-256 / A-B 对照），
  并保证系统层单独构建不依赖用户 pass。

## 本机视觉回归（必读）

- 在本机运行、截图或评审编辑器视觉结果（视口、相机、模型加载、合成、窗口呈现）
  之前，先读 [`docs/process/LOCAL_VISUAL_REGRESSION.md`](docs/process/LOCAL_VISUAL_REGRESSION.md)。
- 该文档固定的流程与坑：Xwayland `:0` + DRI3 + RADV 的硬件截图；用
  `EditorSession` 生成可打开的 PMM；相机键 `parentModel=-1`、负 `distance`；
  “Operation failed” 未映射对话框、全白视口和 `xwd -root` 失败的判读。
- `graphics_api_window` 的 WSI 挂起（如有）是独立测试问题，不能据此宣称编辑器
  窗口无法验证；视觉证据放 `out/evidence/ui-launch/`，不要覆盖仓库根目录的用户截图。
