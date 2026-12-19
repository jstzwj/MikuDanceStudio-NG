# tools

构建期脚本、发布打包、采集观测、一次性分析和需要编译的基准。

## 边界（强制）

- 构建期脚本（`embed_*`、`fetch_*`、`gen_*`）影响 CI 与发布，必须保持可复现；
  新增网络下载会成为 configure 的硬依赖，需先讨论。
- 一次性脚本必须在文件头写明用途、结论与对应文档；结论已过期的脚本应当删除。

## 新增代码放哪

- 构建期 → `embed_*` / `fetch_*` / `gen_*`；发布 → `package_*` / `release_*`；
  采集观测 → `run_*` / `observe_*`；分析 → `analyze_*` / `fit_*` / `probe_*`；基准 → `*_bench.cpp`。

## 改完必须验证

- 涉及构建的脚本：跑一次离线 configure 与对应 target。
- 涉及发布的脚本：跑 `python tools/release_contract.py`。

## 已知坑

- 本机无外网，`fetch_*` 不能作为 configure 的必需步骤（见 `docs/process/REORGANIZATION_PLAN.md` §12）。
