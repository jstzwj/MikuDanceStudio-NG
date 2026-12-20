# out/

构建、打包与验证产物的唯一落盘区。契约以本文件为准，设计与清理流程见
[产物规则与清理方案](../docs/process/OUT_ARTIFACTS.md)。

`out/` 整棵树不入库，只有本文件和 [README.md](README.md) 例外。

## 白名单（只有这些可以直接存在）

| 条目 | 用途 | 生命周期 |
|---|---|---|
| `build/` | 唯一的 CMake 构建目录；额外配置放 `build/<preset>/` | 随删随建 |
| `dist/` | `cmake --build out/build --config Release --target dist` 的输出 | 随删随建 |
| `qt/` | 固定 Qt 6.8.3 SDK | **禁删**（本机离线，重下不了） |
| `code/tools/` | 离线工具链（ffmpeg 源、ninja、spirv-val、cmake、jdk17） | **禁删**（缺它离线 configure 卡死） |
| `dxc-dist/` | DXC 编译器运行时 | **禁删** |
| `editor-fonts/` | 打包用 CJK 字体 | **禁删** |
| `shader-cache/` | 路径追踪 kernel 缓存 | 谨慎删，重编译耗时长 |
| `refs/` | 光追示例参考资产 | **禁删** |
| `releases/` | 打包归档 | 按版本清理 |
| `bullet/` | conan/Bullet 构建位 | 随删随建 |
| `evidence/` | 必须留存的视觉/CI 证据，放 `evidence/<task>/` | 长期 |
| `scratch/` | **唯一的临时区**，放 `scratch/<task>/` | 任务结束即删 |
| `android-test-ime/` | Android 测试 IME APK，被 `code/tests/scripts/test_android_distribution.py` 引用 | 保留 |

根目录的普通文件只允许 `AGENTS.md` 和 `README.md`；出现其它任何文件或目录即违规。

## 临时产物：租赁 + 到期

- 开工时建 `out/scratch/<YYYYMMDD>-<任务或分支>-<slug>/`，探针脚本、截图、日志、
  临时构建全部放进去。
- 收工前删掉自己的目录：`python code/scripts/clean_out.py --apply --task <目录名>`。
- 默认 TTL 14 天；超龄目录会被 `code/scripts/check_out_layout.py` 点名，
  `--stale 7d` 可批量清。
- 要长期保留的产物移到 `out/evidence/<task>/`，并在 PR 说明；`evidence/` 不是垃圾桶。
- 预算：单任务 2 GB、`scratch/` 合计 5 GB、`out/` 合计 25 GB；超预算先清再干活。

## 边界（强制）

- 禁止第二棵构建树：`build-*`、`*-build`、`*-check`、`verify-*` 一律不许；
  换配置用 `out/build/<preset>/`。
- 禁止在根目录散落脚本、截图、日志（2026-12-20 从这里清出 737 个文件）。
- 禁止把 git clone/worktree 放进 `out/`；确有需要只能 `git worktree remove` 卸载，
  不能 `rm -rf`。
- 禁止删除上表标"禁删"的目录；不确定就先问。
- 删除前自检：`git worktree list`、`git ls-files out`、`python code/scripts/check_out_layout.py`。

## 改完必须验证

```sh
python code/scripts/clean_out.py --apply --task <你的任务目录>   # 删自己的垃圾
python code/scripts/check_out_layout.py --strict                 # 必须 PASS
git status --short                                          # out/ 下不应有未跟踪垃圾
```
