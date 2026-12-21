# original-edit-layouts.json 参考环境与 T010-E2 合格 runner

`original-edit-layouts.json` 是 `qt_edit_content`（`qt_control_style_test --edit-text`）的冻结参考：原始 `RT_DIALOG`（`original_sha256` 校验）在 **Windows Server 2022 21H2 / windowsvista 视觉样式 / 96 DPI** 下采到的 230 个单行 EDIT 原生布局（38 个英/日模板）。2026-12-20 在 JSON 顶层补了 `environment` 元数据（`os`/`theme`/`dpi`/`font`/`runner`/`captured`/`source_evidence`），**`controls` 数组未改动**；字体未记录在参考中，同批生产校验涉及 Arial/Tahoma 与 MS PGothic。

## 为什么需要合格 runner（T010-E2）

本机 Windows 10 1909 zh-CN 125% 缩放下，`qt_edit_content` 在 Qt 内容比较前就失败：当前 `margins [1,1]` / `format [2,1,55,16]`，参考 `margins [3,3]` / `format [4,1,53,16]`（`client [57,19]`、`window [61,23]`、`style/template` 一致）。这是原生 EDIT 边距对 OS 主题/字体/DPI 的环境差异；在参考环境下复现前，不得据本机结果更新冻结参考。

## 合格 runner 复核步骤

1. runner：**GitHub-hosted `windows-2022`**（Windows Server 2022，96 DPI，隔离环境，默认 `windowsvista` 视觉样式），或明确记录的同环境机器（OS build、主题、DPI、字体、Qt 版本）。
2. 触发 `.github/workflows/portable-editor.yml`（`workflow_dispatch`）：`windows_runner=windows-2022`、`platform=windows`（默认）、`native_controls=true` 可选（额外跑 shown native EDIT 资格）。常规任务步骤 `Offscreen editor and generated export` 会运行 `ctest -L 'p4|p5'`，其中包含 `qt_edit_content`。
3. 完整结果：`p4.xml` / 日志中 `qt_edit_content` 结果；`out/build/edit-content/report.json` 记录 actual/editLayouts/4,600 Qt 编辑内容用例与 `mismatches`。
4. 对照：
   - **public 路径**：仓库内 `qt_control_style_test.exe`（链接 byte-verified RC 资源）对 `code/tests/data/reference/original-edit-layouts.json`；
   - **private/original 路径**：`qt_control_style_oracle_test` / `--isolated-*` shown 资格（原版可执行/原始资源由私有 runner/环境提供，本仓库不含原件；若 CI 无原件，该项记未验证而不是通过）。
5. 判定：参考 runner 上 `margins [3,3]` 复现且完整通过 → 保持冻结参考，本机 Win10 1909 差异归环境；若合格 runner 也不复现 → 再评估按 OS/主题/字体分档的参考矩阵，更新须附原始资源校验与 230 布局/4,600 内容用例影响。
