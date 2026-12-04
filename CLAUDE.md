# MikuDanceStudio

MikuMikuDance v9.32 的行为级移植（C++ / Win32 / DirectX 9），准备开源。

## 提交规范（强制）

- **禁止**在 commit message 中添加 `Co-Authored-By: Claude`（或任何 AI 署名/尾注）。
  历史上的此类尾注已全部移除；未来的提交同样不得添加。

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

## 本机视觉回归（必读）

- 在本机运行、截图或评审编辑器视觉结果（视口、相机、模型加载、合成、窗口呈现）
  之前，先读 [`docs/LOCAL_VISUAL_REGRESSION.md`](docs/LOCAL_VISUAL_REGRESSION.md)。
- 该文档固定的流程与坑：Xwayland `:0` + DRI3 + RADV 的硬件截图；用
  `EditorSession` 生成可打开的 PMM；相机键 `parentModel=-1`、负 `distance`；
  “Operation failed” 未映射对话框、全白视口和 `xwd -root` 失败的判读。
- `graphics_api_window` 的 WSI 挂起（如有）是独立测试问题，不能据此宣称编辑器
  窗口无法验证；视觉证据放 `out/evidence/ui-launch/`，不要覆盖仓库根目录的用户截图。
