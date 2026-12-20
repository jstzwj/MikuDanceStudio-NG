# 新代码放哪（决策表）

新增文件前先查这张表；表里没有的情况，选一个职责最接近的目录并在 PR 里说明理由。
本表随目录结构调整同步更新。顶层按用途分四个容器：`code/`（构建输入）、`docs/`（文档与设计）、
`res/`（运行资源）、`out/`（构建产物，未入库）；下表给的是容器内的精确落点。

## 源码

| 我要新增 | 放哪 |
|---|---|
| 一个文件格式的读写（PMD/PMX/VMD/VPD/PMM/VSQ/WAV 等） | `code/src/io/<format>_format.cpp` |
| 一个公共数据类型 | `code/include/mikudancestudio/<name>.hpp` |
| 一个 RHI 公开类型（设备/资源/命令/Pass） | `code/src/render/rhi/include/mikudancestudio/rhi_<name>.hpp`，并更新 `docs/wiki/tools/annotations.json` |
| 一个渲染后端 | `code/src/render/vulkan/`、`code/src/render/rhi/rhi_<api>.cpp` 旁边的既有后端文件（不要新建并行目录） |
| 一个 RenderGraph 系统层能力（资源导入、barrier、pass 调度） | `code/src/render/graphics/render_graph.cpp` 或同目录 |
| 一个场景专用 pass（用户层） | `code/src/render/scene_passes/`（不得进入 `mikudancestudio_graphics` 源列表） |
| 一个 MME 语义、调度或脚本项 | `code/src/render/mme/` |
| 一个光线追踪 pass 或 CPU 路径追踪实现 | `code/src/render/rt/` |
| 一个模型运行时能力（变形、材质、骨骼） | `code/src/model/` |
| 一个物理世界操作 | `code/src/physics/` |
| 一个编辑器命令、会话状态或撤销项 | `code/src/editor/` |
| 一个 Qt 面板、对话框或控制器 | `code/src/frontend_qt/` |
| 一个 Win32 原版行为恢复（对照 MMD v9.32） | `code/src/window/` |
| 一个应用装配或启动顺序项 | `code/src/app/`、`code/src/main/` |
| 一个媒体加载/解码 | `code/src/media/` |
| 一个 CLI 子命令 | `code/src/cli/`（该目录只放可执行入口，不放脚本） |
| 一个着色器 | `code/src/render/shaders/`；需要嵌入时在 `code/cmake/*Shaders.cmake` 登记 |

## 第三方代码

按**接入方式**二选一，而不是按是否修改过划分：

| 我要新增 | 放哪 |
|---|---|
| 需要独立版本、独立校验/构建/打包，经 Conan 等包管理器或独立 target 消费的第三方库 | `code/recipes/<name>/` |
| 随主项目 target 直接编译、可以与宿主一起改造的第三方源码 | `code/third_party/<name>/` |

- `recipes/<name>/` 回答“这个库怎么构建”：保留可校验的上游源码（如 `bullet-src/`）、
  `upstream.json`、许可证和独立的 CMake/Conan 定义；上游源码树保持原样，兼容适配和构建改动放在源码树外。
- `third_party/<name>/` 是“已经长在本项目里的第三方代码”：直接列入主构建，允许裁剪和内嵌，
  但必须用 README 记录来源、已做的改动和许可证。

## 测试

| 我要新增 | 放哪 |
|---|---|
| 一个单元测试 | `code/tests/`（新测试按被测模块命名：`<module>_<behaviour>_test.cpp`） |
| 一个测试 fixture / oracle 头 | `code/tests/`，命名 `<subject>_fixture.hpp` 或 `<subject>_oracle.hpp` |
| 一个需要 GPU 的集成测试 | `code/tests/`，并在 `code/cmake/PortableGraphicsTests.cmake` 或 `code/cmake/Win32LegacyTests.cmake` 注册 |
| 一个测试用 Python 脚本 | `code/tests/`（与测试同名，`test_<name>.py`） |
| 测试数据 | `code/tests/data/` |

## 工具与脚本

先区分两个顶层目录：`code/scripts/` 是**仓库自身**的维护脚本（格式化、边界检查、资源生成、
发布编排），`code/tools/` 是**面向产物**的诊断与工具程序（跑应用、比数据、编译基准）。

| 我要新增 | 放哪 |
|---|---|
| 构建期脚本或仓库内容生成器（着色器嵌入、SDK 获取、示例生成） | `code/tools/build/` |
| 发布打包与发布契约脚本 | `code/tools/release/`（编排入口仍是 `code/scripts/release.py`） |
| 驱动应用/harness 并记录产物的脚本 | `code/tools/capture/`（`run_*`、`observe_*`、`qualify_*`） |
| 一次性分析、比较、拟合、校验脚本 | `code/tools/analyze/`（`analyze_*`、`compare_*`、`fit_*`、`check_*`） |
| 需要编译的 C++ 工具或基准 | `code/tools/programs/`，并在 `code/cmake/` 注册 target |
| 结论已归档、不再维护的实验 | `code/tools/archive/`，文件头写明用途与结论 |
| 格式化、目录边界、构建路径、文档链接等仓库自检 | `code/scripts/`，命名 `check_*.py` 或 `gen_*.py` |

## 文档与资源

| 我要新增 | 放哪 |
|---|---|
| 架构或设计文档 | `docs/architecture/` |
| RHI 契约、测量或后端文档 | `docs/rhi/`（文件名以 `RHI_` 开头） |
| MME / 光追专题 | `docs/mme/`、`docs/ray/` |
| 平台移植与验收 | `docs/platforms/` |
| 移植台账、踩坑、审计 | `docs/porting/` |
| 流程文档（格式、发布、目录结构） | `docs/process/` |
| 版本说明 | `docs/releases/vX.Y.Z.md` |
| CI 证据 | `docs/evidence/` 或 `out/evidence/`（不要放 `docs/` 根） |
| 图示 | `docs/images/` |
| 可打开的示例场景（作者源） | `res/examples/`；编辑器运行时副本在 `res/assets/examples/` |
| 运行资源（字体、贴图、图标） | `res/assets/` |
| 示例效果（`.fx`） | `res/effects/<类别>/` |

改完文档后运行 `python code/scripts/gen_docs_index.py` 更新 `docs/README.md` 索引。
