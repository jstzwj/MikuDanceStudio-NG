# tools

构建期脚本、发布打包、采集观测、分析和需要编译的工具程序。按**生命周期**分目录，
不按文件前缀：

| 目录 | 内容 | 谁在调用 |
|---|---|---|
| `build/` | 构建期必需脚本与仓库内容生成器（`embed_*`、`fetch_*`、`gen_*`、`generate_*`） | `code/cmake/` 与 CI |
| `release/` | 打包、发布契约、符号处理 | 发布流程 |
| `capture/` | 驱动应用或 harness 并记录产物（`run_*`、`observe_*`、`qualify_*`、`pageheap`） | 人工 |
| `analyze/` | 读取产物做比较、拟合、校验（`analyze_*`、`compare_*`、`fit_*`、`check_*`、`audit_*`） | 人工 |
| `programs/` | 编译成 target 的 C++ 工具（渲染器、探针、基准） | `code/cmake/` |
| `archive/` | 保留的一次性实验，结论已归档 | 无人 |

## 边界（强制）

- `build/` 下的脚本影响 CI 与发布，必须保持可复现；
  新增网络下载会成为 configure 的硬依赖，需先讨论。
- 进 `archive/` 的脚本必须在文件头写明用途、结论与对应文档；结论过期的直接删除。

## 新增代码放哪

- 先判断"谁在调用"：CMake/CI 调用 → `build/` 或 `programs/`；人工跑 → `capture/` 或 `analyze/`。
- 保留文件名前缀（`run_`/`analyze_`/`gen_`…），目录说明生命周期、前缀说明动作。

## 改完必须验证

- 涉及构建的脚本：跑一次离线 configure 与对应 target。
- 涉及发布的脚本：跑 `python code/tools/release/release_contract.py`。

## 已知坑

- 本机无外网，`build/fetch_*` 不能作为 configure 的必需步骤（见 `docs/process/REORGANIZATION_PLAN.md` §12）。
- `code/tools/` 与 `code/src/cli/` 不是一回事：后者只放 CLI 入口的 C++ 源，不放脚本。
