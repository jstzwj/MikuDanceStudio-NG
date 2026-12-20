# out/

构建、打包与验证产物的落盘区。**整棵树不入库**（`AGENTS.md` 与 `README.md` 除外）。
agent 与协作者必须遵守的规则在 [AGENTS.md](AGENTS.md)，设计与清理流程见
[产物规则与清理方案](../docs/process/OUT_ARTIFACTS.md)。

## 这里有什么

| 目录 | 来源 | 怎么重建 |
|---|---|---|
| `build/` | `cmake -S code/cmake/portable-editor -B out/build ...` | 重新 configure + build |
| `dist/` | `cmake --build out/build --target dist` | 重新构建 target |
| `qt/` | `python code/tools/build/setup_qt.py` | **本机离线，不能重建** |
| `code/tools/` | 离线工具链（见 `docs/process/REORGANIZATION_PLAN.md` §12） | 无外网不可重建 |
| `dxc-dist/` `editor-fonts/` `refs/` | `code/tools/build/fetch_*` 与仓库脚本 | 无外网不可重建 |
| `shader-cache/` | 构建期 `fxc` 产物缓存 | 自动重建，耗时数分钟到数十分钟 |
| `releases/` | 打包归档 | 重新打包 |
| `bullet/` | conan/Bullet 构建暂存 | 重新构建 |
| `evidence/` | 视觉/CI 证据（`evidence/<task>/`） | 不可重建，按需保留 |
| `scratch/` | 任意临时产物（`scratch/<task>/`） | 不需要重建，必须自删 |
| `android-test-ime/` | 测试 IME APK | 由 Android 测试流程生成 |

## 日常命令

```sh
# 看看现在有什么、谁超龄了（不删任何东西）
python code/scripts/clean_out.py

# 删掉自己的临时目录
python code/scripts/clean_out.py --apply --task 20261220-my-probe

# 批量清掉 7 天没动的临时目录
python code/scripts/clean_out.py --apply --stale 7d

# 清理一切不在白名单里的东西（先看 dry-run，确认后再 --apply）
python code/scripts/clean_out.py --purge-unknown --loose

# 校验目录契约（违规返回非零）
python code/scripts/check_out_layout.py --strict
```

`clean_out.py` 永远不会删除白名单目录、两个规则文件、`out/` 之外的路径，
也不会删除已注册的 git worktree 或带未提交改动的 git 克隆。
