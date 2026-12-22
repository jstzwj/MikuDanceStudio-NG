# tools

从仓库根目录运行这些辅助程序。构建与发布自动化在 [`scripts`](../scripts)，
受维护的回归测试在 [`tests`](../tests) 并经 CTest 运行。

## 目录（按生命周期）

| 目录 | 内容 | 谁在调用 |
|---|---|---|
| [`build/`](build/) | 构建期必需脚本与仓库内容生成器（`embed_*`、`fetch_*`、`gen_*`、`generate_*`） | `code/cmake/` 与 CI |
| [`release/`](release/) | 打包、发布契约、符号处理 | 发布流程 |
| [`capture/`](capture/) | 驱动应用或 harness 并记录产物（`run_*`、`observe_*`、`qualify_*`、`pageheap`） | 人工 |
| [`analyze/`](analyze/) | 读取产物做比较、拟合、校验（`analyze_*`、`compare_*`、`fit_*`、`check_*`、`audit_*`） | 人工 |
| [`programs/`](programs/) | 编译成 target 的 C++ 工具（渲染器、探针、基准） | `code/cmake/` |
| [`archive/`](archive/) | 保留的一次性实验，结论已归档 | 无人 |

新增工具的判断顺序：先看"谁在调用"（CMake/CI → `build/` 或 `programs/`；人工 → `capture/` 或
`analyze/`），再按动作选文件名前缀。规则见 [`AGENTS.md`](AGENTS.md)。

## 常用工具

| 工具 | 用途 |
|---|---|
| [`build/gen_rt_examples.py`](build/gen_rt_examples.py) | 生成 `res/examples/` 下的光追示例场景：`.x`、`.pmm`、`.rtscene`、`.ray.txt` 与 checker 贴图。是这批示例的唯一真源。 |
| [`build/embed_hlsl.py`](build/embed_hlsl.py) / [`build/embed_spirv.py`](build/embed_spirv.py) | 把 HLSL/SPIR-V 编译产物嵌入 C++ 头，由 CMake 在构建期调用。 |
| [`build/fetch_dxc.py`](build/fetch_dxc.py) | 获取固定版本的 DXC；离线环境需预置，不能作为 configure 的硬依赖。 |
| [`release/package_editor.py`](release/package_editor.py) | 生成桌面发布包（`out/dist`）。 |
| [`release/release_contract.py`](release/release_contract.py) | 校验发布包内容与版本契约。 |
| [`capture/pageheap.ps1`](capture/pageheap.ps1) | 用 `-ExeName` 与 `-Enable 1` 为可执行文件开启 PageHeap；`-Enable 0` 删除其 IFEO 注册表项。需管理员 PowerShell。 |
| [`analyze/aim_cornell_mainlight.py`](analyze/aim_cornell_mainlight.py) | 复制 `res/examples/RayTracing/03_cornell_box.pmm` 为 `03_cornell_box_mainlight.pmm`，把两条 MMD 光照记录改成主光示例使用的暖色右前方方向；参数可覆盖方向与颜色。 |
| [`analyze/mdiff.py`](analyze/mdiff.py) | 比较已有骨骼 dump JSON，按模型名字节与骨数匹配。接受两个 dump 路径、`-v` 与 `--model=<name>`。 |
| [`archive/strcheck2.py`](archive/strcheck2.py) | 审计原版 MMD v9.32 x64 `.rdata` 字符串在 `src`、`include` 的覆盖；默认报告写到 `out/audits/strcheck2_result.json`。 |
| [`programs/accessory_load_bench.cpp`](programs/accessory_load_bench.cpp) | `.x` 附件加载基准（`mds_accessory_bench`）：计时文件读取、MSZIP 解压与 `AccessoryResource::Parse`，并打印导入顶点/索引/子集/材质的哈希，便于证明优化后逐字节不变。 |
| [`programs/editor_open_bench.cpp`](programs/editor_open_bench.cpp) | 编辑器打开场景的基准（`mds_open_bench [--repeat N] <scene.pmm>`）：不含窗口与 GPU 设备的 PMM/模型/附件导入。 |
| [`programs/rt_preview_ab.cpp`](programs/rt_preview_ab.cpp) | 编辑器预览 A/B harness：用 CPU 参考与 RayPT 预览路径（`TraceSceneFrame`）分别渲染 `.pmm`，打印区域均值/MAD 并写 PNG，也通过 `--camera-reuse` 验证相机复用。`MDS_PREVIEW_AB_CHECK=1` 转为通过/失败判定，`MDS_PREVIEW_AB_ADVANCES` 等待渐进预览收敛。 |
| [`programs/raypt_cornell.cpp`](programs/raypt_cornell.cpp) | 只用 `RayPTSceneResources` + `RayTracedPathTracePass` 渲染 Cornell box，带 Lavapipe 的探测/重试；`MDS_RAYPT_DEVICE` 选后端，`MDS_RAYPT_TRAVERSAL=query|bvh` 强制遍历方式。 |

字符串审计使用启发式子串匹配，且总是成功退出，需要人工看报告；骨骼比较只汇总数值差异。
这两者都不构成与原程序的完整行为等价证明。

已退役的 `wave*` 重构脚本、临时检查、旧的崩溃/内存抓取脚本、DLL 时代的 MME 探针和入库的
审计输出都已移出；历史副本见 Git。当前 MME 资源校验通过 CTest 的 `embedded_mme_resources`
针对内嵌可执行文件；光线效果测试使用可选的 `MIKUDANCESTUDIO_RAY_TEST_EFFECT` CMake 设置。
