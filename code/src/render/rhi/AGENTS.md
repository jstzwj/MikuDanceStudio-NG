# code/src/render/rhi

跨后端的设备、资源、命令与 Pass 抽象。公开头在 `code/src/render/rhi/include/mikudancestudio/`。

## 边界（强制）

- 这些头只对内部 target 可见：不得经任何 target 的 `INTERFACE` 把该 include 目录泄漏给
  Graphics/编辑器消费者（见 `docs/X64_RECONSTRUCTION.md` 与 M7 隔离说明）。
- 不得反向依赖 `code/src/render/graphics/`、`code/src/render/scene_passes/`、`code/src/frontend_qt/`。
- 与 `code/include/mikudancestudio/` 共用 `mikudancestudio/` 前缀：新增类型时先确认自己属于哪一层。

## 新增代码放哪

- 新后端 → 与既有后端文件并列；跨后端共用 → 本目录；只服务某个 pass → 交给调用方。

## 改完必须验证

- `python docs/wiki/tools/gen_rhi_docs.py --check --strict --require-annotations`
- 构建 `mikudancestudio_rhi` 与 `rhi_*_test`

## 已知坑

- D3D9 的 MSAA history 走 `rhi_d3d9_msaa_history`，不要在 device 层加分支。
