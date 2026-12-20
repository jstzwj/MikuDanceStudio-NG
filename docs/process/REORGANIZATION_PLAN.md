# 仓库整理方案（v1，待执行）

本文档是 MikuDanceStudio-NG 的目录结构与文档整理最终方案。它**尚未执行**：仓库当前状态
（`git status` 干净，2635 个跟踪文件）是本文所有测量的基线。

- 基线提交：`7de639db`
- 测量时间：2026-12-19
- 执行方式：分 6 波（W0–W5）推进，每波一个独立提交，每波可 configure、可回滚
- 本文档自身在 W1 中会移动到 `docs/process/REORGANIZATION_PLAN.md`

---

## 1. 摘要

问题不在"某个目录名起坏了"，而在**目录是按开发过程长出来的，没有按职责分过一次层**。三类根因：

1. **扁平桶**：`code/tests/` 615 个文件、`docs/` 168 个、`code/tools/` 118 个、`code/include/mikudancestudio/` 184 个，全部平铺在一层。
2. **语义重叠**：两个 `code/tools/`、两个 `code/exports/`、两个同前缀的公共头文件根、9 个 CMake 入口项目。
3. **生成物与源码混居**：`res/gen_*.res`、`res/translations/messages.hpp`、`wiki/{data,reference,github-wiki}` 全部入库。

方案：**先分层、后改名；按生命周期分类而非按文件前缀分类；文档只写在有真实规则的 8 个目录，
其余用一张目录地图覆盖**。W0–W3 解决 80% 的实际困扰，W4 收尾 `code/src/` 分层，W5 明确不建议做。

---

## 2. 现状基线（实测）

| 指标 | 数值 |
|---|---:|
| 跟踪文件总数 | 2,635 |
| `.cpp` / `.hpp` / `.h` | 949 / 455 / 223 |
| `.md` | 230 |
| `.py` | 179 |
| 目录数（排除 `out`、`.git`、`third_party`、`__pycache__`） | 150 |
| `code/tests/` 直接文件 | 615（419 个 `*_test.cpp`、128 个 fixture `.hpp`、47 个 `.py`、15 个辅助 `.cpp`、6 个其他） |
| `docs/` 直接文件 | 168 |
| `code/tools/` 直接文件 | 118（45 个 `analyze_*.py`、5 个 `*_bench.cpp`、其余混杂） |
| `code/include/mikudancestudio/` 直接文件 | 184 |
| `code/src/render/` 直接文件 | 72（已有 7 个子目录） |
| `code/src/frontend_qt/` / `code/src/window/` | 86 / 62 |
| CMake `add_executable` 总数 | 371 |
| CMake 中对 `code/tests/` 的路径引用 | 556 |
| CMake 中对 `code/tools/` 的路径引用 | 37 |
| `code/tests/` 内裸 `#include "xxx_fixture.hpp"` 形式引用 | 577 |
| 仓库内 markdown 相对 `.md` 链接 | 481（394 个同目录裸文件名、64 个含子路径、23 个 `../`） |
| 既有 README（非 vendor） | 16 个，`code/src/` 下 **0 个** |
| 工作区 `out/` | 58 个子目录、71,290 个文件、41 GB |
| 工作区陈旧 `__pycache__` | 4 处、22 个 `.pyc` |

> 注：`design/pad/prototype/`（HTML 原型 + `renders/` 截图）于本次测量之后出现，属于并行的
> 设计工作流，不计入上述基线与文件计数。方案把它视为**已有的顶层 `design/` 目录**并保留，
> 只规定其定位（见 §6.2），不做移动。

---

## 3. 问题清单

### P0 — 根目录成了垃圾场

根目录 48 个条目（22 个目录 + 26 个文件），其中 13 个文件属于项目元信息，另外 13 个是
编译产物、孤立文档或放错位置的脚本。

| 内容 | 情况 | 处置 |
|---|---|---|
| 8 个 `*.obj`（`accessory_load_bench.obj`、`fc_probe.obj`、`number_fuzz.obj`…） | 编译产物，被 `.gitignore` 忽略但留在工作区 | W0 直接删 |
| `SVGF.md`（20 KB） | 正经渲染技术文档，**全仓库 0 处引用** | W1 → `docs/architecture/svgf.md`（与其余文档一起动，链接一次性重写） |
| `build-android.bat` | 一次性辅助脚本，文档/CI 均未引用 | W0 → `code/tools/build/` |
| `requirements-{build,format,android-tests}.txt` | 三个单行文件 | W0 → `code/requirements/`，同步 4 处引用 |
| `CLAUDE.md`（内容仅 `AGENTS.md` 一行） | agent 兼容垫片 | **保留**，不是垃圾 |

### P1 — 巨型扁平目录

| 目录 | 直接文件 | 症状 |
|---|---:|---|
| `code/tests/` | 615 | 找"RHI 的测试"只能在 615 个名字里肉眼 grep 前缀 |
| `docs/` | 168 | 60+ 篇 `RHI_*`、10 篇 `P4_*`、7 篇 `CROSS_PLATFORM_P*`、多篇 `*_AUDIT_2026-11-0X` 混排 |
| `code/tools/` | 118 | 四类生命周期不同的东西同层（见 P4） |
| `code/include/mikudancestudio/` | 184 | 文件前缀在承担本该由目录承担的职责 |
| `code/src/render/` | 72 | 外面已有 7 个子目录，根上仍有 72 个文件 |
| `code/src/frontend_qt/`、`code/src/window/` | 86、62 | 无子目录 |

### P2 — 语义重叠、边界自相矛盾

1. **两个 `code/tools/`**：`/tools`（脚本 + 基准）与 `code/src/cli/`（7 个 CLI 入口 `.cpp`）。
2. **两个 `code/exports/`**：`/exports`（仅 `.def` + README 白名单）与 `code/src/exports/effect_api.cpp`。
3. **双公共头文件根，且共用同一 include 前缀**：
   - `code/include/mikudancestudio/`：184 个，写 `<mikudancestudio/xxx.hpp>`
   - `code/src/render/rhi/include/mikudancestudio/`：37 个，写 `<mikudancestudio/rhi_xxx.hpp>`

   二者在 CMake 中并列 `include_directories`。使用者无法从 include 路径判断哪一部分是稳定公开 API。
   **附带事实：`AGENTS.md` 写「新增或修改 `code/include/mikudancestudio/rhi*.hpp`」，该目录下 `rhi*` 实际为 0 个文件。**

4. **垃圾桶目录**：`code/src/features/`（2 文件）、`code/src/platform/`（2）、`code/src/media/`（3）、`code/src/math/`（5）——"不知道放哪"的落点。
5. **9 个 CMake 入口**：根 `CMakeLists.txt`（831 行）+ `code/cmake/{portable-editor, portable-render, portable-mme, portable-mme-render, portable-baseline, cpu-simulation-tests, native-video-oracle, qt-wayland-pointer-tests}/CMakeLists.txt`，各自重复声明 include 路径（`code/cmake/portable-editor` 里的 M7 注释与根文件逐字相同）。**真正的桌面构建入口是 `code/cmake/portable-editor`**（`out/build/CMakeCache.txt` 的 `CMAKE_HOME_DIRECTORY` 指向它）。

### P3 — 生成物与重复资产入库

| 项 | 说明 |
|---|---|
| `res/gen_resources.res`、`res/gen_resources_x64.res`、`res/gen_menus_listing.txt` | 生成物入库 |
| `res/translations/messages.hpp` | 生成物入库 |
| `wiki/data/` + `wiki/reference/` + `wiki/github-wiki/` | 生成物入库，且 `reference/` 与 `github-wiki/` 是同一批 15 个页面的两份副本 |
| `Example/RayTracing/` 与 `res/assets/examples/sphere_grid/` | 4 个同名文件 MD5 完全一致（`.pmm`、`.rtscene`、`checker.png`、`checker_light.png`）。**经核查两者都必须保留**，见 §12.1 |
| `docs/evidence/` | 71 个 CI 产物 JSON/PNG，与"给人读的文档"平级 |
| 4 处 `__pycache__` / 22 个 `.pyc` | 被忽略但未清理 |

### P4 — `code/tools/` 内部生命周期混杂

同层共存四类东西：构建期必需（`embed_hlsl.py`、`embed_spirv.py`、`fetch_dxc.py`、`setup_qt.py`）、
发布流程（`package_android.py`、`package_editor.py`、`release_contract.py`）、
一次性逆向测量（45 个 `analyze_*.py`、`fit_*.py`、`generate_*_fixture.py`）、
需编译的基准（5 个 `*_bench.cpp`）。

### P5 — 文档已经腐烂（这是最有说服力的证据）

| 位置 | 腐烂方式 |
|---|---|
| `AGENTS.md` 第 12 行 | 指向的 `code/include/mikudancestudio/rhi*.hpp` 不存在（0 个文件） |
| `docs/process/SOURCE_STRUCTURE.md` 的 ">2000 行" 表 | 9 条记录里 **8 条行数已漂移**，1 条文件已不存在（`code/src/render/rhi/rhi_vulkan.cpp`，实际已拆为 `code/src/render/vulkan/vulkan_*.cpp` 6 个文件） |
| `docs/README.md` | `../cross_platform_plan.md` 是死链（正确路径为同目录 `cross_platform_plan.md`） |

> 结论：本仓库的毛病不是"文档太少"，而是**已存在的文档没人校验**。因此本方案的核心约束是
> ——**新增文档必须可校验，否则不加**。加强前 8 个目录的说明，不加 150 个 README。

### P6 — 工作区（非 git）失控

`out/` 下 58 个子目录 / 41 GB / 71,290 个文件，其中 `trash`、`tmp`、`scratch`、`leaf-new-1`、
`tree-legacy-1..4`、`sanmiguel-legacy-alpha2`、`svgf-test-check` 等为一次性实验残留。

---

## 4. 整理原则

1. **先分层，后改名。** 结构比名字重要一个数量级。
2. **按生命周期分类，不按文件前缀分类。** 一次性脚本 ≠ 构建期脚本 ≠ 要编译的基准 ≠ 给人读的文档。
3. **只做"归位"，不做"重新切分领域模型"。** 本次整理不新造领域目录：`scene_runtime.cpp` 留在
   `code/src/model/`、`pmm_scene_*.cpp` 留在 `code/src/io/`。否则整理会退化成架构重写，风险不可控。
4. **每波用 `git mv`（保历史），同波内改完该波的全部引用。** 不允许"移动完了清单还是旧路径"的中间态。
5. **唯一例外：`code/tests/` 必须一次动完。** 它被 556 处 CMake 路径 + 577 处裸 include 引用，拆一半不可构建。
6. **文档不写"这里有哪些文件"。** 文件清单会腐烂；只写"边界 / 验证 / 新代码放哪"。

---

## 5. 目标结构

```
MikuDanceStudio-NG/
├─ CMakeLists.txt               根：project + option + 子系统 add_subdirectory，降到 ~200 行
├─ code/cmake/                       构建模块（保留），入口项目用 presets 收敛
├─ code/requirements/                ← build.txt / format.txt / android-tests.txt
├─ docs/
│  ├─ README.md                 唯一索引
│  ├─ process/                  FORMATTING, RELEASES, DISTRIBUTION, CI_STATUS, SOURCE_STRUCTURE, LOCAL_VISUAL_REGRESSION
│  ├─ architecture/             ARCHITECTURE, M1_PORTABLE_CORE, RENDER_GRAPH*, RHI_ARCHITECTURE, RHI_DESIGN_OVERVIEW, UNITY_RENDERING_API_REFERENCE, svgf.md
│  ├─ rhi/                      RHI_*.md（60+ 篇契约与测量）
│  ├─ porting/                  PORTING_STATUS, X64_RECONSTRUCTION, PITFALLS, UPSTREAM_SYNC_*, *_AUDIT_*, USER_FEEDBACK_AUDIT_*
│  ├─ platforms/                CROSS_PLATFORM_P0..P6, ANDROID_UI, METAL_BACKEND, LINUX_VULKAN_BLACK_VIEWPORT
│  ├─ design/                   RAY_TRACING_PATH_TRACER, MME_*
│  ├─ releases/                 已有
│  ├─ evidence/                 已有（71 个 CI 产物）
│  └─ images/                   已有
├─ code/include/mikudancestudio/     184 个公共头（本次不动；见 W5）
├─ code/src/
│  ├─ core/                     ← features/ + platform/ + math/
│  ├─ io/  model/  physics/  editor/  app/  media/  code/exports/  mmdxshow/  main/
│  ├─ render/
│  │  ├─ rhi/                   render 根的 rhi_*.cpp 下沉（+ 已有 rhi/include）
│  │  ├─ backends/              ← 从 render 根下沉的 d3d9/d3d11/d3d12 后端实现
│  │  ├─ mme/  rt/  graphics/  scene_passes/  shaders/  vulkan/   （已存在，保持）
│  ├─ frontend_qt/              保留原名（理由见下）
│  ├─ window/                   保留原名（理由见下）
│  └─ cli/                      ← code/src/cli/ 的 7 个 CLI 入口
├─ code/tests/
│  ├─ unit/{io,model,scene,physics,editor,frontend_qt,render,rhi,graphics,mme,rt}/
│  ├─ integration/  gpu/  oracle/
│  ├─ fixtures/                 128 个 *_fixture.hpp / *_oracle.hpp
│  ├─ support/                  测试基座（native_surface_host, rhi_test_platform, scene_fixture…）
│  ├─ code/scripts/                  47 个 .py
│  └─ data/{shaders,reference,android_ime,p4_composite}/
├─ code/tools/
│  ├─ build/                    embed_hlsl, embed_spirv, fetch_dxc, fetch_editor_fonts, setup_qt, build_android.bat
│  ├─ release/                  package_android, package_editor, release_contract, release_symbols, cleanup_exports.ps1
│  ├─ capture/                  run_*, observe_*
│  ├─ analyze/                  45 个 analyze_*.py
│  ├─ bench/                    5 个 *_bench.cpp
│  └─ archive/                  fit_*, generate_*, probe_*, inspect_*（一次性；或删除）
├─ res/examples/                    ← Example/（W0 已改名）；编辑器的运行时示例仍由 res/assets/examples/ 提供
├─ res/effects/  res/  res/translations/  wiki/  res/licenses/  code/profiles/  code/recipes/   保持
└─ .github/  .githooks/  .vscode/   保持
```

### 两个"故意不改"的决定

| 决定 | 理由 |
|---|---|
| **不把 `code/src/frontend_qt` → `code/src/frontends/qt`、`code/src/window` → `code/src/frontends/win32`** | 换目录名对读者收益接近 0，代价是 148 个文件的 diff + CMake 改动。语义在 L1 目录地图里写清楚即可（见 §6.2）。W4 的可选子项，默认不做。 |
| **不新造 `code/src/scene/`** | 场景代码实际分布在 `code/src/app`、`code/src/io`、`code/src/model`、`code/src/physics`、`code/src/editor`，搬迁会切断既有分层。整理不越界到架构重写。 |

---

## 6. 文档规划（回答"每个目录要不要 README"）

### 6.1 实测结论：README 不进入 agent 的默认视野

仓库现有 16 个 README（`docs/`、`code/exports/`、`res/`、`code/tools/`、`res/translations/`、`wiki/`、
`res/effects/*`、`Example/RayTracing/` 等），`code/src/` 下为 0 个。而在一次实际会话中，
**只有根 `AGENTS.md` 与 `CLAUDE.md` 被自动加载**，16 个 README 一个都没有被读取。

因此：

- `README.md` = "想到才读"的文件，需要被指路；
- `AGENTS.md` = 自动加载，看一次就生效；
- **子目录 `AGENTS.md` 确实会被自动加载**：W1 中新增 `code/src/render/rhi/AGENTS.md` 后，宿主立即
  以「Additional instructions from: src\render\rhi\AGENTS.md」把它注入了上下文。实验结论：
  L2 用 `AGENTS.md` 作为载体是正确选择，`README.md` 不会被自动读到。

**载体选择规则：**

| 读者 | 载体 |
|---|---|
| agent（主要贡献者） | `AGENTS.md` |
| 人类贡献者（GitHub 目录浏览） | `README.md` |

开源后两者都需要时，**只维护 `AGENTS.md` 一份**，需要 GitHub 呈现的目录放一个
2 行的 `README.md` 指针（`见 AGENTS.md`），避免双份漂移。

### 6.2 L1：根 `AGENTS.md` 中的目录地图（唯一保证被读到的位置）

约 30 行，一屏读完。格式：

| 目录 | 职责（一句话） | 改这里之前必须知道 |
|---|---|---|
| `code/src/render/rhi/` | 跨后端设备/资源/命令抽象 | 公开头只对内部 target 可见，禁止泄漏给 Graphics 消费者；改 `rhi*.hpp` 必须更新 wiki 注解 |
| `code/src/render/graphics/` | RenderGraph 系统层与 scene 帧生产 | 系统层不得硬编码场景专用 pass |
| `code/src/render/scene_passes/` | 用户层 pass 实现 | 不进 `mikudancestudio_graphics` 源列表；应用/工具自行链接 |
| `code/src/render/mme/` | MME 效果前端与调度 | — |
| `code/src/render/rt/` | CPU 路径追踪与光追 pass | — |
| `code/src/io/` | 文件格式编解码（PMD/PMX/VMD/VPD/PMM/VSQ/WAV） | 二进制布局有 x64 证据门禁，不得"顺便修正" |
| `code/src/model/` | 模型运行时、变形、材质、场景运行时 | — |
| `code/src/physics/` | Bullet 桥接与场景物理 | 不得修改 vendor 的 Bullet 源码 |
| `code/src/editor/` | 编辑器命令/会话/撤销 | 渲染资源不进 undo/document 状态 |
| `code/src/frontend_qt/` | Qt 前端（跨平台主界面） | 只适配共享 editor 状态 |
| `code/src/window/` | Win32 前端（MMD v9.32 原版行为） | 恢复性代码，改动需对照原版 oracle |
| `code/src/app/` `code/src/main/` `code/src/media/` `code/src/mmdxshow/` `code/src/exports/` | 应用装配 / 入口 / 媒体 / MMDxShow 协议 / 导出 API | — |
| `code/include/mikudancestudio/` | 184 个公共头 | 不是唯一公共根，RHI 头在 `code/src/render/rhi/include/` |
| `code/tests/` | 单元/集成/GPU/oracle 测试 + fixture | 见 `code/tests/AGENTS.md` |
| `code/tools/` | 构建期脚本 / 发布 / 采集 / 分析 / 基准 | 见 `code/tools/AGENTS.md` |
| `code/cmake/` | 构建模块与入口项目 | 桌面入口是 `code/cmake/portable-editor`，不是根 `CMakeLists.txt` |
| `docs/` | 文档（索引见 `docs/README.md`） | — |
| `design/` | 界面原型与设计产物（HTML/CSS/截图，可丢弃，非构建输入） | 不参与构建；渲染截图放 `design/<feature>/prototype/renders/` |
| `wiki/` | RHI 开发参考（**生成的**） | 改头文件后必须重新生成，不得手改产物 |
| `res/effects/` `res/` `res/translations/` `code/recipes/` `code/profiles/` `res/licenses/` | 运行资源 / 资源模板 / 翻译 / vendor 配方 | — |
| `res/examples/` | 示例场景的**作者源**（`code/tools/build/gen_rt_examples.py` 的输出目标） | `res/assets/examples/` 是编辑器"示例场景"菜单的**运行时副本**，两者不是重复，见 §12.1 |

### 6.3 L2：只给 8 个有真实边界规则的目录写 `AGENTS.md`

`code/src/render/rhi/`、`code/src/render/graphics/`、`code/src/render/scene_passes/`、`code/src/io/`、
`code/tests/`、`code/tools/`、`code/cmake/`、`wiki/`。

**入选项：** 存在"不写在文档里，读者就只能读 CMake 反推"的规则。
**不入选：** `code/src/app/`、`code/src/media/`、`code/src/math/`、`code/src/core/` 等名字自解释的目录 —— 由 L1 一行覆盖。

每个文件 **≤ 15 行**，固定四段，**不列文件名**：

```markdown
# <目录路径>

一句话定位。

## 边界（强制）
- 允许依赖：…
- 禁止依赖：…

## 新增代码放哪
- 新 X → 子目录 Y；只服务 Z 的 → 放 Z 旁边。

## 改完必须验证
- <命令 1>
- <命令 2>

## 已知坑
- <一条历史结论，或"无">
```

### 6.4 L3 `docs/WHERE_TO_PUT_CODE.md`（新增，优先级最高的单篇文档）

这是本次沟通成本的大头：需要回答的是"**新东西该放哪**"，而不是"这里现在有什么"。

| 我要新增… | 放哪 |
|---|---|
| 一个文件格式的读写 | `code/src/io/<format>_format.cpp` + `code/include/mikudancestudio/<format>_format.hpp` |
| 一个公共数据类型 | `code/include/mikudancestudio/`（RHI 相关 → `code/src/render/rhi/include/mikudancestudio/`） |
| 一个渲染后端 | `code/src/render/backends/<api>/` |
| 一个 RenderGraph pass（场景专用） | `code/src/render/scene_passes/` |
| 一个编辑器命令 | `code/src/editor/` |
| 一个 Qt 面板/对话框 | `code/src/frontend_qt/` |
| 一个 MME 语义/调度项 | `code/src/render/mme/` |
| 一个 CLI 子命令 | `code/src/cli/` |
| 一个测试 | `code/tests/unit/<组>/`，fixture → `code/tests/fixtures/`，脚本 → `code/tests/scripts/` |
| 一个构建期脚本 | `code/tools/build/` |
| 一个一次性分析脚本 | `code/tools/archive/`，并在文件头注明用途与结论链接 |
| 一份设计文档 | `docs/<分类>/`，并登记到 `docs/README.md` |
| 一份 CI 证据 | `docs/evidence/` 或 `out/evidence/`（不新增到 `docs/` 根） |

### 6.5 文档校验（把"腐烂"变成 CI 失败）

已实现（W1），与既有 `code/scripts/check_rhi_boundary.py` 同风格：

1. L1 地图里登记的目录必须存在；
2. L2 名单里的 8 个目录必须有 `AGENTS.md`，且包含 `## 边界`、`## 改完必须验证` 两节；
3. `AGENTS.md` 中出现的**仓库内路径**必须真实存在（当场抓到了 `docs/LOCAL_VISUAL_REGRESSION.md`
   这处漏改的链接文字）；
4. 所有 markdown 相对链接必须可解析：`code/scripts/check_md_links.py`，当前覆盖 **1,135 条**相对链接；
   已知指向仓库外部的链接以 `code/scripts/md_link_allowlist.txt` 显式登记（仅 3 条，属 `code/third_party/`）；
5. 生成表格不得过期：`code/scripts/gen_docs_index.py --check`、`code/scripts/source_size_report.py --check`。 

待办：第 5 条里的 wiki 生成物一致性（`wiki/data`、`wiki/reference`、`wiki/github-wiki`）尚未接入，
因为是否继续把生成物提交入库仍需决策（§10 第 1 项）。

---

## 7. 分波执行计划

> 前置动作（W0 第一步）：用 `C:\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`
> 跑一次**基线 configure**（`-S code/cmake/portable-editor`）并记录结果，作为后续每一波的对照。
> 本机有 MSVC 14.44 与 CMake 3.31.6，但 PATH 中没有；Conan/Bullet/Qt 依赖需先确认可复现。

### W0 — 清扫（零风险）

| 动作 | 详情 |
|---|---|
| 删工作区垃圾 | 8 个根 `*.obj`、22 个 `*.pyc`、4 处 `__pycache__` |
| `out/` 归一 | **已延后**（见 §12.1）：并行工作流正在使用 `out/`，且删除不可逆，留待用户确认 |
| 归位 | `build-android.bat` → `code/tools/build/build-android.bat`；`requirements-*.txt` → `code/requirements/{build,format,android-tests}.txt`；`SVGF.md` → W1 |
| 目录改名 | `Example/` → `res/examples/`（大小写敏感需经临时名两步 `git mv`） |
| 实验 | 验证子目录 `AGENTS.md` 是否自动加载（决定 L2 载体） |
| 复核 `.gitignore` | 已覆盖 `*.obj`、`*.pyc`、`out/`；确认无需新增规则（本波只清理工作区，不改忽略规则） |

需同步引用：`requirements` 4 处（`.github/workflows/android.yml`×2、`portable-editor.yml`、`code/scripts/format_sources.py`、`docs/{DISTRIBUTION,FORMATTING}.md`）；
实际同步了 19 个文件（`git grep` 全量核对，详见 §12.2）——除 4 篇文档外，还包括
`code/cmake/QtEditor.cmake`、`code/cmake/portable-editor/CMakeLists.txt`（4 处 `add_test` 用它作场景输入）、
`code/src/render/scene_passes/ray/ray_config.cpp`（注释）、`code/tests/unit/rt/ray_support_policy_test.cpp`、
`code/tests/scripts/test_android_distribution.py`（用 `adb push res/examples/RayTracing`）。

验证：`git status` 干净 + 基线 configure 结果不变。

### W1 — 文档分层（低风险，不碰构建）

**已完成**，实际动作见 §12.5。与原计划的差异：

- 实际分成 **7 个主题组**（architecture / rhi / mme / ray / platforms / porting / process），
  比计划的 8 组少了 `design/`：MME 与光追各自独立成组，`svgf.md` 归入 `ray/`（它是光追降噪器，
  不是通用架构文档）。
- `docs/rhi/` 收到 106 篇，是最大的组；用 `docs/README.md` 的生成索引做导航，不再多分一层目录。
- 相对链接实际有 **1,135 条**（原统计的 481 只有 `.md` 目标），另有 **25 个非 markdown 文件**
  引用 `docs/*.md`（CMake 的 `file(COPY)`、`install(FILES)`、源码注释、脚本 docstring）。

验证：`check_md_links.py`、`check_dir_docs.py`、`check_build_paths.py`、离线 configure 全部通过。

### W2 — 脚本与工具（低-中风险）

| 动作 | 详情 |
|---|---|
| `code/tools/` 分 6 组 | `build/ release/ capture/ analyze/ bench/ archive/` |
| `code/scripts/` 保持 | 21 个脚本职责已清晰（格式/发布/生成），仅补 README |
| 文档 | `code/tools/AGENTS.md`（L2 之一）说明每组生命周期与"一次性脚本必须进 archive 并写明结论" |

需同步引用：37 处 CMake 对 `code/tools/` 的引用 + 脚本文档间的交叉链接。

验证：configure + 构建 `mds_open_bench`、`mds_accessory_bench`、`mds_rt_render` 等工具目标。

### W3 — `code/tests/` 重组（中-高风险，**必须一次到位**）

**已完成**，实际结果见 §12.6。与原计划的差异：

- 分组收敛为 **13 个 `unit/<subsystem>/`**（没有 `unit/render/*` 二级层次）：io 33、model 37、
  scene 15、simulation 6、physics 10、editor 70、frontend_qt 47、rhi 53、graphics 74、mme 43、
  rt 19、app 11、math 1。
- `fixtures/` 与 `support/` 合并为单一 **`code/tests/support/`**（150 个）：夹具、oracle、harness
  `.cpp`、`.mm`、`.in` 模板全在一处，靠 CMake 的 include 目录解析裸 `#include`，
  因此 `#include` 一行都不用改。
- 没有 `integration/` `gpu/` `oracle/` 三个跨模块目录：这类测试按被测子系统归入 `unit/*/`，
  再用 CTest 的 `LABELS` 区分，避免"一个测试两处归属"。
- `code/tests/{shaders,reference,android_ime}` 并入 `code/tests/data/`。

下面是原始计划（保留作为决策记录）：

| 组 | 前缀及数量 |
|---|---|
| `unit/render/graphics/` | `graphics_*` 63 |
| `unit/render/rhi/` | `rhi_*` 52 |
| `unit/render/mme/` | `mme_*` 41 |
| `unit/render/rt/` | `ray_*` 12、`rt_*` 7、`render_*` 2 |
| `unit/editor/` | `editor_*` 51、`undo_*`、`app_*` |
| `unit/frontend_qt/` | `qt_*` 47、`ui_*` |
| `unit/io/` | `pmm_*` 18、`vmd_*` 4、`wave_*` 3、`pmd_*` 2、`pmx_*` 2、`text_*` 2 |
| `unit/model/` | `model_*` 25、`accessory_*` 6、`bone_*` 4 |
| `unit/scene/` | `scene_*` 10、`runtime_*` 5、`native_*` 4 |
| `unit/physics/` | `physics_*` 8、`bullet_*` 2、`cpu_*` 6 |
| `integration/` `gpu/` `oracle/` | 其余无前缀/跨模块测试按性质归入 |
| `fixtures/` | 128 个 `*_fixture.hpp` / `*_oracle.hpp` |
| `support/` | `native_surface_host.*`、`rhi_test_platform.hpp`、`scene_fixture.hpp`、`physics_tolerance.hpp` 等基座 |
| `code/scripts/` | 47 个 `.py` |
| `data/` | 现有 `shaders/`、`reference/`、`android_ime/`、`p4_composite/` |

| 动作 | 详情 |
|---|---|
| 移动 + `git mv` | 615 个文件 |
| 改 include | 577 处裸 `#include "xxx_fixture.hpp"` → `#include "code/tests/fixtures/xxx_fixture.hpp"`（或按组 `target_include_directories`，二选一，**全仓库统一**） |
| 改构建清单 | 556 处 CMake 路径；顺带收敛 `code/cmake/PortableGraphicsTests.cmake`（90 KB）与 `code/cmake/Win32LegacyTests.cmake`（78 KB）的手写长表 → 按组循环注册 |
| 文档 | `code/tests/AGENTS.md`（L2 之一）：四组职责、fixture 与 oracle 的区别、新增测试的落点 |

验证：configure + 构建全部 `*_test` 目标 + `ctest`。

> 实操补充：`ctest` 全量需要 GPU/外部素材，本机只做了 configure 级验证（见 §12.6）。

### W4 — `code/src/` 归位（高风险）

| 动作 | 详情 |
|---|---|
| `code/src/render/` 根 72 个文件下沉 | `rhi_*.cpp` → `render/rhi/`；`d3d*_*.cpp` → `render/backends/`；其余按现有子目录归位 |
| 合并垃圾桶 | `code/src/features/` + `code/src/platform/` + `code/src/math/` → `code/src/core/` |
| `code/src/cli/` → `code/src/cli/` | 7 个 CLI 入口，与 `/tools` 彻底分离 |
| 保留原名 | `code/src/frontend_qt/`、`code/src/window/` 不动（见 §5） |
| 文档 | L2 的 `render/rhi`、`render/graphics`、`render/scene_passes` 三份 + L1 目录地图更新为目标态 |

需同步：`*_library` 源列表、各入口项目里的路径、`wiki/tools/gen_rhi_docs.py` 的 `HEADER_ORDER` / `HEADER_GROUP`、`code/scripts/check_rhi_boundary.py` 的扫描路径。

验证：configure + 全量构建 + `ctest` + `python wiki/tools/gen_rhi_docs.py --check --strict --require-annotations`。

### W5 — 收敛双公共头根（**建议不做**）

把 `code/src/render/rhi/include/mikudancestudio/`（37 个）并入 `code/include/mikudancestudio/rhi/`。

**不建议现在做**，三条理由：

1. 它是唯一改变**对外契约**的一波，会破坏所有 `#include "mikudancestudio/rhi_xxx.hpp"`；
2. 与 `AGENTS.md` 的 M7 私有头隔离规则直接冲突，需要先重新定义"公开 API 到哪一层"；
3. wiki 注解体系（`wiki/tools/annotations.json` + `HEADER_ORDER`）需要整体重排。

如果要做，应作为独立的技术决策，而不是"整理仓库"的一部分。

---

## 8. 必须同步修改的强制约束

`AGENTS.md` 里的这些规则会被本次整理直接影响，**每波都要同步更新，否则文档与实际脱节**：

| 规则 | 受影响的波次 | 需要的动作 |
|---|---|---|
| 「新增/修改 `code/include/mikudancestudio/rhi*.hpp` 必须更新 `wiki/tools/annotations.json`」 | W5（若做）；现在就该修正路径 | 改为 `code/src/render/rhi/include/mikudancestudio/` |
| 「新增渲染头文件在 `gen_rhi_docs.py` 的 `HEADER_ORDER`、`HEADER_GROUP` 登记」 | W4 | 随 `code/src/render` 移动更新路径 |
| 「`code/src/render/scene_passes/` 不加入 `mikudancestudio_graphics` 源列表」 | W4 | 路径不变，但需复核 CMake |
| 「提交前 `python code/scripts/format_sources.py --check --staged`」 | W0（脚本路径不动） | 无 |
| 「本地视觉回归前读 `docs/process/LOCAL_VISUAL_REGRESSION.md`」 | W1 | 链接改 `docs/process/…` |
| 「生成的 `wiki/data`、`wiki/reference`、`wiki/github-wiki`、`annotations.json` 必须一起提交」 | W1 | **这条与"生成物不入库"相反，需你决策**（见 §10） |

---

## 9. 验收标准（Definition of Done）

整理完成的判据，全部可机器检查：

1. `git status` 干净；每个波次一个提交，且 `git log --stat` 中重命名被识别为 rename（`git mv` 保历史）。
2. 基线 configure + 全量构建 + `ctest` 通过（与 W0 记录的基线对照，测试数不减少）。
3. `python code/scripts/format_sources.py --check --staged` 通过。
4. `python wiki/tools/gen_rhi_docs.py --check --strict --require-annotations` 通过。
5. `python code/scripts/check_md_links.py` 通过（481 条链接全可解析）。
6. `python code/scripts/check_dir_docs.py` 通过（L1 目录存在、8 个 L2 文件齐全、文中路径真实）。
7. 根目录文件 ≤ 13 个且全部为元信息（无 `*.obj`、无孤立 `.md`、无单行 `requirements-*.txt`）；
   `code/tests/` 直接文件 ≤ 20 个；`docs/` 直接文件 ≤ 5 个（只剩 `README.md` 与分组目录）。
8. `AGENTS.md` 中出现的所有仓库内路径经存在性校验全部通过。
9. `out/` 只剩 `build/ dist/ evidence/` 三个目录（**待用户确认后执行**，见 §12.1）。

---

## 10. 待决策（执行前需要你确认）

| # | 问题 | 选项 | 建议 |
|---|---|---|---|
| 1 | `AGENTS.md` 要求"生成的 wiki 产物必须一起提交"，与"生成物不入库"冲突 | (a) 维持现状入库 (b) 改为 CI 生成、不入库 | 先维持 (a)，只把 `wiki/reference/` 与 `wiki/github-wiki/` 的重复收敛为一份 |
| 2 | 节奏 | (a) 分 6 波（每波可构建可回滚）(b) 一次性大改 | **(a)** |
| 3 | 范围 | (a) 做到 W3 为止 (b) 含 W4 (c) 含 W5 | **(b)**；W5 单独立项 |
| 4 | `code/tests/` 的 include 策略 | (a) 补全路径 `code/tests/fixtures/x.hpp` (b) 每组 `target_include_directories` 保持裸名 | **(a)**，显式优于隐式 |
| 5 | ~~`Example/` 与 `res/assets/examples/` 保留哪个~~ | **已解决：两个都保留**——职责不同（作者源 vs 编辑器运行时副本），见 §12.1 | 后续可用构建期复制消除手工同步，见 §12.3 |

---

## 11. 明确不做的事

- 不为 150 个目录各写一个 README（见 §6.1：实测 16 个既有 README 未被自动读取）。
- 不重命名 `code/src/frontend_qt/`、`code/src/window/`（收益接近 0，diff 148 个文件）。
- 不新造领域目录（如 `code/src/scene/`），不重切模块边界。
- 不移动、不改写 `design/` 下正在进行的原型与渲染产物（并行工作流，任何人任何波次都不动）。
- 不在本次整理中修改任何渲染/物理/格式的**行为**：所有波次只允许出现路径、构建清单、文档链接的改动。
  任何"顺手修正"都会破坏 `docs/porting/X64_RECONSTRUCTION.md` 的像素/数值对照基线。

---

## 12. 执行记录

### 12.1 执行中发现的问题与偏离（需知晓）

| # | 原计划 | 实际情况 | 处理 |
|---|---|---|---|
| 1 | W0 把 `Example/` 与 `res/assets/examples/` 去重 | **不能去重**。`code/src/frontend_qt/editor_files.cpp:154` 在"打开示例场景"菜单里读 `<assets>/examples/sphere_grid/01_sphere_grid.pmm`，而 `res/assets` 是测试与打包的资产根（`MDS_TEST_ASSETS`、`-–assets`）。`res/examples/` 是 `code/tools/build/gen_rt_examples.py` 的作者源，`res/assets/examples/` 是运行时副本，两者职责不同 | 两个都保留；只在文档里写明关系（§5、§6.2）。后续可用构建期复制替代手工同步（§12.3） |
| 2 | W0 清理 `out/` 的 55 个一次性目录（41 GB） | 同一条工作树里有**并行工作流**正在写 `out/`（`out/review` 11:33、`out/worktrees` 11:37），且删除不可逆 | **延后**，等用户确认。本波不删任何 `out/` 内容 |
| 3 | W0 把 `SVGF.md` 移到 `docs/architecture/` | `docs/` 的完整分层在 W1，先建目录再移动会产生两次提交 | 并入 W1 一次做完 |
| 4 | 用 `cmake` configure 作为每波验证门槛 | 全新 configure 会卡在 `FetchContent_MakeAvailable(mds_media_headers)` 下载 `ffmpeg-7.1.1.tar.xz`（**本机无外网，卡死 10 分钟**） | 用 `-DFETCHCONTENT_SOURCE_DIR_MDS_MEDIA_HEADERS=out/tools/ffmpeg-7.1.1 -DFETCHCONTENT_FULLY_DISCONNECTED=ON` 离线 configure，**30 秒完成**；固定命令见 §12.4 |

### 12.2 W0 变更清单

| 类别 | 内容 |
|---|---|
| 删除 | 根目录 8 个 `*.obj`（`accessory_load_bench`、`accessory_resource`、`fc_probe`、`fc_repro`、`number_fuzz`、`number_parity`、`token_bench`、`x_decompress`）；4 处 `__pycache__`（22 个 `.pyc`） |
| 移动 | `requirements-{build,format,android-tests}.txt` → `code/requirements/{build,format,android-tests}.txt`；`build-android.bat` → `code/tools/build/build-android.bat`；`Example/` → `res/examples/`（经临时名两步改名，规避 Windows 大小写不敏感） |
| 引用同步 | 19 个文件：`.github/workflows/{android,portable-editor}.yml`、`code/cmake/QtEditor.cmake`、`code/cmake/portable-editor/CMakeLists.txt`、`docs/{DISTRIBUTION,FORMATTING,RAY_TRACING_PATH_TRACER,RHI_COMPUTE_BACKFILL_PLAN,SCHEME3_SHARC}.md`、`docs/releases/{v0.0.3,v0.0.4}.md`、`res/examples/RayTracing/README.md`、`code/scripts/format_sources.py`、`code/src/render/scene_passes/ray/ray_config.cpp`、`code/tests/{ray_support_policy_test.cpp,test_android_distribution.py}`、`code/tools/{aim_cornell_mainlight.py,gen_rt_examples.py,gen_sanmiguel_example.py}` |
| 结果 | 根目录条目从 48 降到 35（23 目录 + 12 元信息文件）；`git grep 'Example/'`、`git grep 'requirements-*\.txt'` 均为空 |

### 12.3 新增待办

- `res/assets/examples/sphere_grid/` 目前是手工副本，与 `res/examples/RayTracing/` 的 4 个同名文件必须保持一致。
  建议后续在 configure 阶段用 `file(COPY)` 从 `res/examples/RayTracing/` 生成，或加一条 CI 校验比对 MD5。
  （W1 已在 `res/README.md` 写明两者的职责与必须同步的 4 个文件。）
- `out/` 清理（55 个一次性目录、41 GB）等用户确认；清理前需确认没有并行构建在使用。
- wiki 生成物一致性校验（`gen_rhi_docs.py --check`）尚未接入 `check_dir_docs.py`；等 §10 第 1 项决策后再加。

### 12.4 本机验证命令（每波复用）

```powershell
# 1) 静态：CMake 里每一个字面路径都必须存在
python code/scripts/check_build_paths.py --root .

# 2) 离线 configure（无外网；30 秒）
#    等价脚本：out/_reorg/configure.ps1
cmd /c '"C:\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul && ^
  D:\MikuDanceStudio-NG\out\tools\cmake-3.31.6-windows-x86_64\bin\cmake.exe ^
  -S code/cmake/portable-editor -B out/verify-baseline -G Ninja ^
  -DCMAKE_MAKE_PROGRAM=D:/MikuDanceStudio-NG/out/tools/ninja/ninja.exe ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_PREFIX_PATH=D:/MikuDanceStudio-NG/out/qt/6.8.3/msvc2022_64 ^
  -DMDS_DXC=D:/MikuDanceStudio-NG/out/dxc-dist/dxc.exe ^
  -DMDS_DXC_RUNTIME_DIR=D:/MikuDanceStudio-NG/out/dxc-dist ^
  -DMDS_SPIRV_VAL=D:/MikuDanceStudio-NG/out/tools/spirv-val.exe ^
  -DMDS_VULKAN_INCLUDE=D:/MikuDanceStudio-NG/out/tools/KhronosGroup-Vulkan-Headers-6802bb4/include ^
  -DFETCHCONTENT_SOURCE_DIR_MDS_MEDIA_HEADERS=D:/MikuDanceStudio-NG/out/tools/ffmpeg-7.1.1 ^
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON'
```

W0 完成后：静态路径检查 415 条全部解析，离线 configure 通过（3.4 秒增量）。

### 12.5 W1 变更清单（文档分层）

| 类别 | 内容 |
|---|---|
| 移动 | `docs/*.md` 169 个文件 → 7 个主题组：`rhi/` 106、`platforms/` 23、`architecture/` 12、`porting/` 8、`process/` 8、`ray/` 7、`mme/` 5；根 `SVGF.md` → `docs/ray/svgf.md` |
| 链接重写 | `out/_reorg/rewrite_links.py`：保留 435 条、按移动表重写 477 条、按唯一文件名兜底 4 条（含修好 `docs/README.md` 的 `../cross_platform_plan.md` 死链）；剩余 39 条人工处理（见下） |
| 修腐烂 | 5 处指向已不存在的 `rhi_vulkan.cpp` → `code/src/render/vulkan/vulkan_device.cpp`；7 处 `RHI_REVIEW` 里的错误头路径 → `code/src/render/rhi/include/...`；`AGENTS.md` 的 `rhi*.hpp` 路径；`SOURCE_STRUCTURE.md` 的行数表改为生成 |
| 非 md 引用 | 25 个文件（CMake `file(COPY)` / `install(FILES)`、源码注释、脚本 docstring、2 个 SVG）里的 `docs/X.md` → `docs/<group>/X.md` |
| 新增文档 | `docs/process/WHERE_TO_PUT_CODE.md`（L3 判定表）；`AGENTS.md` 增加「目录地图」（L1）；8 个 L2 `AGENTS.md`：`code/src/render/{rhi,graphics,scene_passes}`、`code/src/io`、`tests`、`tools`、`cmake`、`wiki` |
| 新增脚本 | `code/scripts/check_build_paths.py`（CMake 字面路径）、`code/scripts/check_md_links.py` + `md_link_allowlist.txt`、`code/scripts/check_dir_docs.py`（目录地图 / L2 章节 / 路径存在性）、`code/scripts/gen_docs_index.py`、`code/scripts/source_size_report.py` |
| 文档 | `docs/README.md` 上半部分保留人工精选表，下半部分改为生成索引（229 行，177 条链接） |
| 结果 | `check_md_links` 1,135 条链接全解析；`check_dir_docs` 无问题；`check_build_paths` 415 条全解析；离线 configure 3.3 秒通过 |

### 12.6 W2 / W3 变更清单（tools 与 tests 重组）

| 类别 | W2（tools） | W3（tests） |
|---|---|---|
| 移动 | 117 个文件 → `code/tools/{build 21,release 5,capture 13,analyze 70,programs 8,archive 1}` | 616 个文件 → `code/tests/unit/<13 组>` 419、`code/tests/support` 150、`code/tests/scripts` 47；`code/tests/{shaders,reference,android_ime}` → `code/tests/data/` |
| 引用同步 | 66 个文件（CMake、7 个 workflow、脚本、60+ 文档） | 66 个文件（CMake、workflow、文档） |
| include 策略 | — | 新增 `include_directories(.../tests/support)`（根 + 6 个入口项目），`#include` 一行未改 |
| 结构修正 | `code/tools/README.md` 从 UTF-16LE 转 UTF-8 | `check_build_paths` 现在会校验所有 `CMakeLists.txt`（此前因后缀过滤把 9 个入口项目全部跳过） |

**W2/W3 暴露出的、只有运行才会发现的 bug（已全部修复）：**

| # | 问题 | 发现方式 | 修复 |
|---|---|---|---|
| 1 | `code/cmake/portable-editor` 与 7 个入口项目用 `${MDS_SOURCE}/tools/x.cpp` 拼路径，文本替换因正则前瞻把 `/tools/` 当成已处理而漏改 | configure 报 `No SOURCES given to target: rt_parity_ab_rgb` | 重新扫描并允许 `/` 前缀；`check_build_paths` 增加 `${VAR}/...` 解析 |
| 2 | `check_build_paths.py` 的 `cmake_files()` 先按后缀过滤再判断文件名，导致**所有 `CMakeLists.txt`（含 831 行的根文件）从未被扫描** | 故意破坏一条路径做负向测试时未报警 | 修正过滤顺序，覆盖 44 个文件 / 1,614 条路径 |
| 3 | `cpu-simulation-tests` 与 `MmeTests` 用 `foreach` 变量拼源路径，移动后路径失效且静态检查看不到 | configure 报 `No SOURCES` | 改为字面路径；在 `code/cmake/AGENTS.md`、`code/tests/AGENTS.md` 写明禁令 |
| 4 | **30 个脚本**用 `Path(__file__).resolve().parents[1]` 定位仓库根，被移动深一层后指向 `code/tools/` 或 `code/tests/` | 静态扫描 `parents[N]` | 统一改为 `parents[2]`（`strcheck2.py` 的 `dirname` 链同样加一层） |
| 5 | **35 处跨目录 import**（原先 `code/tools/` 是平铺的，脚本之间 `import` 兄弟模块；分组后彼此不在同一目录） | `--help` 冒烟测试报 `ModuleNotFoundError` | 每个受影响脚本插入显式 `sys.path` 引导块，写明它依赖的兄弟目录 |
| 6 | `code/tools/build/build_android_test_ime.py` 的 `parents[1]` 在 W2 后已指向 `code/tools/`（W2 提交里是坏的） | 同 #4 的扫描 | 随 #4 一起修好，并在 W3 提交中记录 |

验证：离线 configure 通过；`check_build_paths` 1,614 条全解析；`check_md_links` 1,160 条全解析；
`py_compile` 181 个 Python 文件无语法错误；30 个改写过的脚本 `--help` 冒烟通过
（`qualify_ray_scene.py` 仅因本机缺 Pillow 失败，与本次改动无关）。

### 12.7 W4 变更清单（src 归位）——**范围已收窄，需要你确认后续**

| 动作 | 内容 |
|---|---|
| `code/src/render/rhi_*` → `code/src/render/rhi/` | 32 个文件（`rhi_*.cpp`、私有 `rhi_*.hpp`、`rhi_metal.mm`）。渲染根从 72 个文件降到 40 个 |
| `code/src/tools/` → `code/src/cli/` | 7 个 CLI 入口，彻底消除两个 `code/tools/` 的重名 |
| `code/src/platform/vulkan_surface.cpp` → `code/src/render/vulkan/` | 它是 Vulkan WSI 实现，不属于通用平台层 |
| 引用同步 | 28 个文件（CMake 源清单、文档、测试、脚本） |
| 附带 | 6 个测试夹具被重新格式化：它们引用了被移动的私有头，必须改 include；本身不符合 `.clang-format`，而 `--check --staged` 会拒绝被触碰的文件 |

**为什么没有把渲染根剩下的 40 个文件也搬走：**

剩下的文件**没有无歧义的归属**。`frame_scene.cpp`、`scene_frame*.cpp`、`scene_passes.cpp` 与
`code/src/render/graphics/`（RenderGraph 系统层）职责交叉；`model_*.cpp`、`editor_*.cpp`、
`overlay_*.cpp`、`stereo_nvapi.cpp` 等按 `code/src/AGENTS.md` 的 RenderGraph 分层约束，属于
"用户层/应用层"实现，搬到哪里取决于**先决定 pass 与 feature 的边界**。那是架构决策，
不是目录整理；强行搬会制造新的、更难理解的中间层。

同样保留的还有：

- `code/src/features/`（`audio_pose_helpers.cpp`、`dialog_helpers.cpp`）：760/609 行，名字叫 features/dialog
  但内容是骨骼物理、四元数、历史平均等混合逻辑，**先要拆函数，而不是拆目录**。
- `code/src/platform/tool_process.cpp`：跨平台子进程封装，`platform/` 对它是准确的名字。
- `code/src/math/`：`cpu_math.cpp` 是独立 target，且 `code/src/math/mmd_compat/` 是独立子项目，
  合并进 `core/` 反而割裂。

**建议的后续（需要你拍板，不属于本次整理）：**

1. 先按 `code/src/AGENTS.md` 的分层约定，把渲染根的文件归类为"系统层/用户层/应用层"三张清单；
2. 再据此把用户层实现搬进 `code/src/render/scene_passes/` 或应用层的既有目录；
3. `code/src/features/` 的两个文件先做函数级拆分，再决定各自去留。

---

## 13. 最终状态（对照 §9 验收标准）

| # | 验收项 | 结果 |
|---|---|---|
| 1 | `git status` 干净；每波一个提交，重命名被识别为 rename | 5 个提交（W0–W4），`design/` 是并行工作流，未触碰 |
| 2 | 基线 configure + 全量构建 + `ctest` | **configure 通过**（3.4 秒，44 个 cmake 文件 / 1,619 条路径）；全量构建与 `ctest` 需要 GPU、DX9/DX11 设备与外部素材，本机未执行 |
| 3 | `format_sources.py --check --staged` | 通过（纯重命名已被排除，见 §12.6） |
| 4 | `gen_rhi_docs.py --check --strict` | 未执行（本次未改公开 RHI 头）；`check_rhi_boundary.py` 通过 |
| 5 | markdown 相对链接全部可解析 | 通过，1,160 条 |
| 6 | `check_dir_docs.py` | 通过（目录地图 17 行 / 8 个 L2 文件 / 路径存在性 / 索引新鲜度） |
| 7 | 根目录 ≤ 13 个文件；`code/tests/` ≤ 20；`docs/` ≤ 5 | 根目录 **13 个文件**（全部为元信息）；`code/tests/` **1 个**（`AGENTS.md`）；`docs/` **1 个**（`README.md`） |
| 8 | `AGENTS.md` 中的仓库内路径全部存在 | 通过 |
| 9 | `out/` 只剩 `build/dist/evidence` | **未执行**：并行工作流仍在使用 `out/`，等你确认 |

整理后的规模：跟踪文件 2,651 个；根目录 36 个条目（23 目录 + 13 文件）；
`code/tests/` 615 个文件分到 17 个目录；`code/tools/` 118 个文件分到 6 个目录；
`docs/` 170 篇分到 7 个主题目录；`code/src/render` 根从 72 个文件降到 40 个。
