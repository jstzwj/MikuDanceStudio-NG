# out/ 产物规则与清理方案

`out/` 是构建、打包与验证产物的落盘区。它不参与构建输入，却长期扮演了
"唯一被 gitignore 的公共桶"：2026-12-20 清理前达到 **43.70 GB / 141,605 项 /
63 个顶层目录 / 737 个根目录散落文件**。本文件定义契约、机制与清理流程；
agent 的执行规则在 [out/AGENTS.md](../../out/AGENTS.md)。

## 问题从哪来

1. **只有一个公共桶**：`.gitignore` 里一行 `out/`，谁都可以往里写，也没有人负责收。
2. **每轮验证新建一棵构建树**：`build-s1`（25.84 GB）、`build-s3`、
   `build-rt-tablet-clean`、`verify-baseline`、`verify-clean`、`_clone2/3/4`……
   同一件事做了十几遍，而不是复用 `out/build`。
3. **探针脚本直接落在根目录**：`patch_*.py`、`doc_round*.py`、`g3_*.png`、
   `watercolor-*.png`，跑完就没人管。

## 设计原则

1. 白名单代替自由发挥：放错位置就是错，不是风格问题。
2. 临时产物必须有主、有到期时间（租赁模型），不能靠自觉。
3. 清理必须发生在任务结束前，而且是一条命令的事。
4. 能机器判定的就不写进劝告：契约必须可执行。

## 目录契约

| 条目 | 归属 | 可删除性 |
|---|---|---|
| `build/` `dist/` `bullet/` `releases/` | 构建与打包 | 可重建，随时可删 |
| `qt/` `code/tools/` `dxc-dist/` `editor-fonts/` `refs/` | 离线依赖 | **删了补不回来**，禁止删除 |
| `shader-cache/` | 构建缓存 | 可删，重建耗时长 |
| `evidence/` | 视觉/CI 证据 | 长期保留，按任务归档 |
| `scratch/` | 临时产物 | 任务结束即删 |
| `android-test-ime/` | 测试输入 | 保留 |

根目录只允许 `AGENTS.md` 与 `README.md` 两个文件：它们随仓库入库，
用来让干净检出也带着规则。

## 临时产物租赁模型

- 命名：`out/scratch/<YYYYMMDD>-<任务或分支>-<slug>/`。
- 所有权：创建者负责删除；跨会话交接时在 PR/提交说明里写明。
- TTL：默认 14 天（`--ttl-days` 可调），超龄由检查器点名。
- 升格：需要长期保留的产物移到 `out/evidence/<task>/`。
- 预算：单任务 2 GB、`scratch/` 合计 5 GB、`out/` 合计 25 GB。

## 三级防线

| 层 | 载体 | 作用 |
|---|---|---|
| 文档 | `out/AGENTS.md`、本文件、根 `AGENTS.md` 指针 | 进入 `out/` 的 agent 先读到规则 |
| 机制 | `code/scripts/check_out_layout.py` | 违规即非零退出；已接入 `code/scripts/run_layout_checks.sh` |
| 工具 | `code/scripts/clean_out.py` | 一条命令完成自删，默认 dry-run，带硬保护 |

### 为什么不能只靠 CI

`out/` 不参与构建，GitHub 的 runner 每次都是干净检出，垃圾不会跨作业累积。
检查器的价值在**本机**和**agent 收工前**：把它当完成定义的一部分跑，而不是等
CI 报警。CI 侧仍保留这项检查，用来防止有人把 `out/` 下的产物提交进仓库。

## 接入点

- `bash code/scripts/run_layout_checks.sh`（`structure.yml` 已调用）会执行
  `check_out_layout.py`；干净检出只有两个规则文件，必然通过。
- agent 完成定义：

  ```sh
  python code/scripts/clean_out.py --apply --task <任务目录>
  python code/scripts/check_out_layout.py --strict
  ```

- 新增白名单条目要同时改三处：`code/scripts/check_out_layout.py`、`out/AGENTS.md`、
  本文件；一个 PR 完成，禁止只改一处。

## 迁移记录（2026-12-20）

清理前 43.70 GB / 141,605 项；删除 51 个临时目录（约 35.9 GB）与根目录 737 个
散落文件（177.7 MB），保留 11 个白名单目录加 `android-test-ime/`，清理后
7.59 GB / 54,910 项。`out/worktrees/desktop-vulkan-resident-preview` 用
`git worktree remove` 卸载，分支保留。

## 验收标准

1. 干净检出（只有 `out/AGENTS.md`、`out/README.md`）时检查器通过；
2. 手工造 `out/junk.png`、`out/build-x/` 后检查器退出 1 并给出改法；
3. `clean_out.py --task` 能删掉指定任务，且拒绝白名单目录与已注册 worktree；
4. `bash code/scripts/run_layout_checks.sh` 全绿。
