# Ray-MMD 逐 Pass 视觉回归

## 运行

使用已有的便携编辑器构建目录，以下 PowerShell 命令从仓库根目录执行。

```powershell
$build = "out/build/win64-qt"
cmake --build $build --config Release --target ray_stage1_passes_test ray_stage2_passes_test ray_stage3_passes_test ray_raster_subpasses_test ray_hybrid_pass_visual_test
$env:MDS_RAY_VISUAL_DIR = "$PWD/out/evidence/ray-pass-visual"
ctest --test-dir $build -C Release -L visual --output-on-failure
ctest --test-dir $build -C Release -R '^ray_stage[123]_dx9_oracle$' --output-on-failure
```

设置 `MDS_RAY_VISUAL_DIR` 时，每个图像比较都会导出 `_expected`、`_actual` 与八倍绝对差 `_diff_x8`。左半图为 RGB，右半图为灰度 Alpha。图像显示时截断至 [0,1]，浮点数值比较保留符号和 HDR 范围。便携编辑器构建输出 PNG，缺少场景库的独立构建输出 PPM。未设置目录时，图像比较失败会在测试构建目录的 `ray-visual/` 留下差异图。

## 判读

- `ray_stage1_passes`、`ray_stage2_passes`、`ray_stage3_passes` 对固定场景的 26 个输出做 Vulkan 回归。`ray_raster_subpasses` 另外捕获 36 个中间输出，包括级联阴影、透明层、SSSS、SSR、景深、曝光、Bloom 与 SMAA。皮肤模板通过一次 stencil == 1 的全屏绘制读出，逐像素对照皮肤深度标记。
- 光栅基准位于 `code/tests/data/reference/ray/`，来自本机 TITAN Xp 的 Vulkan 输出。每个条目记录名称、原始宽高及最多 8×6 个分块的 RGBA 均值，分块前逐通道应用 `x / (1 + abs(x))`。RMSE 上限为 0.012，峰值误差上限为参考峰值的一半，限制在 [0.003, 0.065]。分块会降低细小局部差异的灵敏度，可查看 `_full` 原尺寸输出。
- `ray_stage*_dx9_oracle` 单独比较 `out/evidence/ray-dx9-oracle/*.bin` 的原尺寸像素，沿用各项原有 RMSE 门限。缺少整个目录时 CTest 显示 Skipped，目录内缺失文件、字节数错误、非有限值或误差超限会失败。
- `ray_hybrid_pass_visual_*` 使用 32×32 合成场景、ComputeBVH 和独立的 GPU 调度。分别检查刚体和变形运动矢量、阴影与 AO、SSR 命中与 PT 补全、Surfel 分配和回收、追踪与采样。三条 SVGF 链逐像素检查初始矩、历史重投影和深度拒绝，五轮 à-trous 各自以上一轮读回为 CPU 参考的输入。
- Surfel 追踪用半平面视因子与采样容差检查辐照度。采样参考按现有着色器的邻域哈希桶访问次数加权。原点附近对称网格可能重复命中同一桶，调整该行为时需同步复核采样参考。

## 更新光栅基准

在上面的环境中，使用独立的候选目录运行四个光栅测试的 `--capture` 模式。逐项审核原尺寸截图和差异后，将确认过的对应文本文件复制到基准目录。DX9 原版数据由独立的原版采集流程提供。

```powershell
$env:MDS_RAY_VISUAL_DIR = "$PWD/out/evidence/ray-pass-visual/candidate"
foreach ($test in "ray_stage1_passes", "ray_stage2_passes", "ray_stage3_passes", "ray_raster_subpasses") {
    & "$build/production/Release/${test}_test.exe" --capture
    if ($LASTEXITCODE -ne 0) { throw "$test failed" }
}
```
