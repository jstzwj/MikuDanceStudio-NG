# Ray-MMD 逐 Pass 视觉回归

## 运行

使用已有的便携编辑器构建目录，以下 PowerShell 命令从仓库根目录执行。

```powershell
$build = "out/build/win64-qt"
cmake --build $build --config Release --target ray_stage1_passes_test ray_stage2_passes_test ray_stage3_passes_test ray_raster_subpasses_test ray_hybrid_pass_visual_test rt_raypt_test
$env:MDS_RAY_VISUAL_DIR = "$PWD/out/evidence/ray-pass-visual"
ctest --test-dir $build -C Release -L visual --output-on-failure
ctest --test-dir $build -C Release -R '^ray_stage[123]_dx9_oracle$' --output-on-failure
```

设置 `MDS_RAY_VISUAL_DIR` 时，每个图像比较都会导出 `_expected`、`_actual` 与八倍绝对差 `_diff_x8`。左半图为 RGB，右半图为灰度 Alpha。图像显示时截断至 [0,1]，浮点数值比较保留符号和 HDR 范围。便携编辑器构建输出 PNG，缺少场景库的独立构建输出 PPM。未设置目录时，图像比较失败会在测试构建目录的 `ray-visual/` 留下差异图。

## 判读

- `ray_stage1_passes`、`ray_stage2_passes`、`ray_stage3_passes` 对固定场景的 26 个输出做 Vulkan 回归。`ray_raster_subpasses` 另外捕获 36 个中间输出，包括级联阴影、透明层、SSSS、SSR、景深、曝光、Bloom 与 SMAA。皮肤模板通过一次 stencil == 1 的全屏绘制读出，逐像素对照皮肤深度标记。
- 光栅基准位于 `code/tests/data/reference/ray/`，来自本机 TITAN Xp 的 Vulkan 输出。每个条目记录名称、原始宽高及最多 8×6 个分块的 RGBA 均值，分块前逐通道应用 `x / (1 + abs(x))`。RMSE 上限为 0.012，峰值误差上限为参考峰值的一半，限制在 [0.003, 0.065]。分块会降低细小局部差异的灵敏度，可查看 `_full` 原尺寸输出。
- `ray_stage*_dx9_oracle` 单独比较 `out/evidence/ray-dx9-oracle/*.bin` 的原尺寸像素，沿用各项原有 RMSE 门限。缺少整个目录时 CTest 显示 Skipped，目录内缺失文件、字节数错误、非有限值或误差超限会失败。
- `rt_raypt` 以 Cornell Box 的 512 spp CPU 路径追踪为参考，对照 32 spp GPU 输出。查看 `reference/cornell` 的 RGB 误差图和线性亮度相关系数。这个误差门限只用于固定测试场景。真实 PMM 另用同一帧、分辨率、灯光和曝光对照，屏幕附件在实时路径使用上一帧，在单帧参考图中以相机射线近似回显。
- `ray_hybrid_pass_visual_*` 使用 32×32 合成场景、ComputeBVH 和独立的 GPU 调度。分别检查刚体和变形运动矢量、阴影与 AO、SSR 命中与 PT 补全、Surfel 分配和回收、追踪与采样。三条 SVGF 链逐像素检查初始矩、历史重投影和深度拒绝，五轮 à-trous 各自以上一轮读回为 CPU 参考的输入。
- Surfel 追踪用半平面视因子与采样容差检查辐照度。CPU 参考逐个累加有效 Surfel，每个只计权一次。冲突用例在同一哈希桶中放入来自不同网格的 Surfel，再加入另一种颜色的对照样本，检查 GPU 结果是否因重复访问同一桶而偏色。
- 动画用例连续变形六帧，让遮挡边缘每帧向右移动两像素并越过初始 BVH 包围盒。`moving_shadow_0` 到 `moving_shadow_5` 逐像素检查原始阴影。时域滤波后，固定区域误差上限为 0.001，移动区域除边缘两列外允许 0.081 的误差，对应 3×3 邻域裁剪的 0.08 余量和半精度舍入。
- 在这个固定接收平面上，阴影与 AO、GI、反射三条 SVGF 链每帧都须有过半像素累积完整历史。Surfel 分两帧轮转更新，六帧后检查累积权重。相同三角形数量下交换索引、改变不透明度或更换图集，都应重置采样序列。

## 实际场景计时

先检查视口提交的首个 Pass 是否为 `ray_hybrid_rt`。PMX 按材质和贴图绑定判断兼容性，乘算全 1、加算全 0 或未绑定贴图的染色通道可以直接通过。球面贴图的乘算和加算模式支持染色变形。基础贴图和 Toon 的 RGB 同步染色且 Alpha 保持中性时，Ray 将颜色变换合并到基础贴图。独立染色、修改这两个通道的 Alpha、附加 UV 球面贴图的非中性染色，以及需要两次绘制的加算模型材质，仍会触发 `scene-materials-unsupported`。判定覆盖整段动作，包括变形权重为零的帧。

本机可将 `MDS_TEST_MODEL` 设为待验证的 PMX 绝对路径，构建 `ray_default_scene_test` 后运行 `ctest --test-dir $build -C Release -R '^ray_default_scene$' --output-on-failure`。测试要求实际进入 Hybrid RT，并将四张 640×480 RGBA8 图像写入 `out/evidence/ui-launch/ray-model/`。清除该变量后，默认用例使用 Sour Miku 及其专用的 DX9 参考图。

设置 `MDS_HYBRID_PROFILE=1` 后，在同一进程连续播放开启 Hybrid RT 的场景，查看标准错误中的 `[hybrid-profile]`。用 `MDS_HYBRID_BACKEND` 选择 `vulkan`、`d3d11` 或 `d3d12`，可用 `MDS_RT_DISABLE_RAY_QUERY=1` 固定 ComputeBVH。核对日志里的遍历模式、半分辨率开关和 Surfel 分时参数。

在 Windows 上可用带大屏附件且已开启捕获的 PMM 测试双帧队列。将 `$project` 设为场景绝对路径，在已配置 Qt 运行环境的 PowerShell 中运行以下命令。测试提交 12 帧，核对队列深度、实际使用的渲染路径和最后一帧，再缩放到奇数尺寸并倒回第 0 帧。

```powershell
cmake --build $build --config Release --target qt_mme_present_test
$env:MDS_HYBRID_PROFILE = "1"
& "$build/Release/qt_mme_present_test.exe" --hybrid $project "$PWD/res/assets"
& "$build/Release/qt_mme_present_test.exe" --reference $project "$PWD/res/assets"
```

`--reference` 用 GPU 路径追踪预览同一场景，并在细化期间调整窗口尺寸、切换帧。支持直接在设备上呈现的配置应输出 `resident=1 readbacks=0`。用 `elapsed_ms` 判断图像何时就绪，`initial_ms` 包含首次提交或替换任务的开销，`peak_ms` 只统计之后的事件处理与轮询。

连续、拓扑和材质兼容的姿势应让 `historyFrame` 逐帧递增。切换场景、倒播、跨帧跳转或改变分辨率后，从 1 重新计数。该计数表示已提交的采样帧数，每个像素的有效历史仍受遮挡和深度拒绝影响。

连续的同步计算 Pass 按依赖顺序批量提交。`[compute-batch]` 给出调度次数和 CPU 端整批耗时 `wallMs`。开启全部光追效果、三轮空间滤波时，Vulkan 分两批提交 12 和 5 个调度。支持时间戳的 Vulkan 队列还会输出 `[compute-pass]` 的 Pass 名与 `gpuUs`（微秒），可分别对照阴影与 AO、Surfel 追踪、反射补全、三路 SVGF 时域及各轮空间滤波。D3D11 和 D3D12 仅报告批次耗时。

比较同一动作与相机下预热后的帧耗时，例如连续播放 24 帧，取后 20 帧的中位数。`geom` 包含几何构建或更新及上传，`exec` 包含图执行和同步等待，`read` 记录最终图像传输调用耗时，`retire` 包含本轮回收上帧资源的时间。`total` 统计渲染桥接的 CPU 耗时。编辑器的动画求值、最终回放与窗口呈现需另行计时。

在 Windows Vulkan 视口上，两个设备支持外部内存且物理适配器匹配时，`transfer=gpu` 表示通过显存快照传递最终图像。其他路径采用 `transfer=cpu` 回读。检查同段动作的 `created` 与 `reused` 相邻帧增量即可得到每帧新建和复用的目标数。`idleMiB` 为临时目标池的空闲容量估算，混合渲染宿主的上限为 128 MiB。`uploads` 和 `replayHits` 分别统计累计上传和直接复用的资源数量。`replayMiB` 估算静态纹理与几何的空闲缓存大小，预算为 96 MiB。

`deferred=1` 表示快照复制已提交，消费端使用前检查完成信号。连续帧可先在 CPU 上准备下一帧网格，复用资源前等待上帧完成，等待时间记入 `previousWait`。`exec`、`read` 和 `total` 均不含返回后仍在执行的 GPU 工作。与同步路径比较时，单帧计时需覆盖快照就绪，连续播放计时需在末尾排空视口队列。

## 采样预设

在编辑器的 Hybrid RT 菜单启用光追后，可以选择均衡或性能。再次点击当前选项会恢复配置文件的采样参数，并保留手动选择的效果开关。也可在 `.ray.txt` 或 `mds_rt_render --ray-set` 中使用 `hybrid_quality=balanced` 或 `hybrid_quality=performance`，后写的单项参数优先。

| 预设 | 光追分辨率 | 阴影 / AO / 反射样本 | 每个 Surfel 的光线数 | 轮转帧数 | SVGF 滤波轮数 |
| --- | --- | --- | --- | --- | --- |
| 均衡 | 半分辨率 | 1 / 1 / 1 | 4 | 4 | 2 |
| 性能 | 半分辨率 | 1 / 1 / 1 | 2 | 8 | 1 |

## 更新光栅基准

在上面的环境中，使用独立的候选目录运行四个光栅测试的 `--capture` 模式。逐项审核原尺寸截图和差异后，将确认过的对应文本文件复制到基准目录。DX9 原版数据由独立的原版采集流程提供。

```powershell
$env:MDS_RAY_VISUAL_DIR = "$PWD/out/evidence/ray-pass-visual/candidate"
foreach ($test in "ray_stage1_passes", "ray_stage2_passes", "ray_stage3_passes", "ray_raster_subpasses") {
    & "$build/production/Release/${test}_test.exe" --capture
    if ($LASTEXITCODE -ne 0) { throw "$test failed" }
}
```
