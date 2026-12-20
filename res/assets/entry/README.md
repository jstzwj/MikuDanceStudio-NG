# 进入页主视觉运行时资产槽位（entry hero slot）

本目录是 After-Dark 进入页主视觉（左侧人物）的**唯一运行时槽位**。Qt 前端按以下顺序
加载第一个存在的文件，缺图时隐藏人物、保留绘制背景与光幕，布局不重排：

1. `entry/character.png`
2. `entry/character.webp`
3. `entry/character.jpg`

加载实现：`code/src/frontend_qt/velvet_mode.cpp`（`EnableVelvetUi` 中探测上述路径并调用
`VelvetShell::SetHeroImage`）；绘制：`code/src/frontend_qt/velvet/velvet_widgets.cpp`
（`StartScreen::PaintHero` 以固定 4:5 取景框 + 等比 cover 裁切、锚点顶部居中绘制，
禁止拉伸）。

## 当前版本

| 项 | 值 |
|---|---|
| 版本 | `riko-refine-v2-20261220`（星音 莉可 · 过渡资产，非最终插画） |
| 运行时文件 | `character.png` — 3200×4000 RGBA PNG（4:5，透明底，sRGB），3,821,164 B |
| SHA-256 | `2bb574895e04b45fa93f77ce931b5ec8da469d54c9a077fa97eca8a8baaf747a` |
| 来源 | `docs/design/brand/ip/riko/refine-v2/concept-v2.svg` 的 `hero-root` 人物层 + `inner-top` 内搭补丁 |
| 导出规格 | `docs/design/brand/ip/riko/entry-hero/EXPORT_SPEC.md`（§1–§5；概念设计师 2026-12-20） |
| 编辑源稿 | `docs/design/brand/ip/riko/entry-hero/character.svg`（1600×2000 viewBox，透明底） |
| 旧稿归档 | `versions/riko-refine-v2-20261220.png`（与当前运行时文件同字节）；`docs/design/brand/ip/riko/refine-v2/` 原稿保留不删 |
| 机器可读元数据 | `character.meta.json` |

> 说明：本资产为用户已认可「星音 莉可」进入页人物资产的**当前过渡版**；ChatGPT美工重画的
> refine-v3（大特写）评审通过后按下方流程替换，不改变布局/槽位/代码。最终人物设定与评审
> 流程见 `docs/design/brand/ip/riko/CHARACTER_SPEC.md`、`REFINE_V3_REVIEW.md`、
> `GPT_REFINE_HANDOFF.md`。

## 取景与裁切参数（Qt 槽位）

| 档位 | hero 取景框 | 说明 |
|---|---|---|
| 桌面/横屏宽 `> 900`（16:9 / 18:9 / 21:9 / 1024×576 及以上） | 显示高 `108vh`、宽 `= 0.8 × 高`（4:5），`left -3vw`、`top -4vh` | 眼线稳定在视口约 44%，星环发饰/星贴纸/双手/星胸针保留在画面内；`PaintScrim` 在宽屏先于 hero 绘制，右侧文案列对比度由 `ENTRY_SPEC.md` scrim 保证，人物保持全彩 |
| 窄屏 `≤900`（Qt 最小窗 1024×576 时不触发） | `top 66px`、`left -20vw`、宽 `82vw`、1:1 取景框（头部特写） | 文案右对齐避让；scrim 叠在 hero 上保证文字可读 |
| 缺图/损坏 | 不绘制人物 | 背景光/幕布/scrim/文案/按钮与命中几何完全不变 |

取景框是**固定槽位**：替换 `character.png` 时**不需要改代码或布局**；新资产按其画幅在同一
4:5 框内 cover 裁切（锚点顶部居中）。若新资产取景类型变化（如上半身而非头部特写），按
`docs/design/entry/ui/ENTRY_SPEC.md` §3.2 调整 `ComputeEntryLayout` 中的
`kHeroAspect`/`108vh`/`left/top` 并同步设计规格与评审图。

## 替换流程（后续 refine-v3）

1. 概念设计师/图形管道按 `ENTRY_SPEC.md` §3.2 交付透明底 PNG（长边 ≥2000，4K 建议
   ≥3200）与审阅图；评审通过（`REFINE_V3_REVIEW.md`）。
2. **保留当前版本**：把 `character.png` 复制到 `versions/<新版本名>-<YYYYMMDD>.png`（当前
   已归档 `riko-refine-v2-20261220.png`），更新 `character.meta.json` 的 `version`、
   `sha256`、`dimensions`、`source`、`archived` 与 `replaced` 记录。
3. 用新资产覆盖 `res/assets/entry/character.png`（保持文件名与 4:5 兼容；若画幅不同仍由
   槽位 cover 裁切）。
4. 重新构建/复制资产（`MikuDanceStudioNG` 的 POST_BUILD 会把 `res/assets` 复制到
   `out/dist/assets`），运行：
   - `ctest --test-dir out/build -R "velvet|qt_velvet_mode|velvet_ui_capture" --output-on-failure`
   - 真机启动 `out/dist/MikuDanceStudioNG.exe --ui=velvet --assets res/assets`，截图复核
     眼/鼻/口/下巴/标志发饰/手势/星胸针未被裁切、人物未被压黑、右列文字对比度达标；
   - 更新 `out/evidence/` 截图与 `res/assets/entry/README.md` / `character.meta.json`。
5. 旧版本归档文件与 `docs/design/` 源稿保留不删；历史版本可随时回退覆盖 `character.png`。

## 注意

- 人物 SVG（`character.svg`、`docs/design/entry/ui/assets/mio-hero.svg`）**不进运行时**；
  运行时只加载本目录的光栅文件。测试中仅 `velvet_ui_capture_test` 在缺运行时资产时回退加载
  概念 SVG 用于离线截图。
- 进入页整页无 18+/年龄/成人向标识由 `StartScreen::VisibleTexts()` 门禁与测试保证；本资产
  为无文字透明人物层。
