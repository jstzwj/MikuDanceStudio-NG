# GitHub Actions 失败核查

初次核查：2026-11-05，基线 `af2576c`。最新补充：2026-11-18。

## P6.2 隐藏视频与 P6.3 流式音频（2026-11-18）

| 运行 | 实际结果 | 原因和处理 |
|---|---|---|
| [44246943981](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/44246943981) | Windows DX11／DX12、Linux Vulkan、macOS Metal 各 5/5 及便携包通过 | 隐藏冻结帧、模式 3、重开、PNG／视频、MME、资源丢失及恢复已组合验证；本机另有原版 DX9 隐藏读回 |
| [44250934776](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/44250934776) | 三平台流式音频 3/3；Windows／macOS 媒体与包通过，Linux 在原生音频 EOF 失败 | 新工作流漏用了 P4 既有的 `rate=48000 channels=2 norewinds=1` 静音设备配置，默认两秒回卷不在已资格范围；不改时钟阈值 |
| [44253285680](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/44253285680) | 三平台流式 3/3、四后端媒体各 5/5 及便携包全部通过 | 复核又发现 Qt 32 位字节时长溢出，修正三个适配器与 WASAPI 时钟后才重跑三平台；Linux 原生静音实际执行 120 秒，macOS 三秒，Windows CI 无音频设备仍为不可用，本机另有 120 秒实际设备通过 |

实现提交均带 `[skip ci]`，只手动运行定向工作流。Linux 单平台补验在排队时被取消，
因为后续 64 位时钟修复涉及三个平台，改为上表最终一次三平台验证；没有把取消或设备
不可用当作测试通过。具体范围、内存指标、实际源码与首次失败见
[P6 记录](../platforms/CROSS_PLATFORM_P6.md) 和[本批证据](../evidence/p63-streamed-44253285680.json)。

## P5.5 定向闭环验证（2026-11-08）

本批新增手动的 `MME editor closure` 工作流，按平台选择，只构建生产编辑器与相关
文档事务、Qt MME、既有渲染回归，然后检查原生呈现和重定位便携包。所有实现提交
均使用 `[skip ci]`；本机先验证，不重复触发已通过的平台。

| 运行 | 实际结果 | 原因和处理 |
|---|---|---|
| [42464263228](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/42464263228) | Linux Vulkan、macOS Metal 的 3/3 离屏门禁、原生呈现和便携包检查通过；Windows 在配置前失败 | 官方 DXC 下载返回 HTTP 504，没有执行 Windows 测试 |
| [42464567124](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/42464567124) | 只补跑 Windows，仍在下载阶段失败 | 旧缓存属于 tag 作用域，main 不可见，未命中后再次遇到 CDN 504；不能把其他平台成功或缓存命中设想当作 Windows 通过 |
| [42464965236](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/42464965236) | Windows 已完成 DXC 下载与 SHA256 校验，配置失败 | 新任务启用了 Vulkan，却漏装 `spirv-val`。修正为任务实际要验证的 DX11／DX12 切片，并让桌面 Qt 的 DXC 配置独立于 Vulkan；本地另有 Windows Vulkan 实测 |
| [42465441542](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/42465441542) | Windows 全部通过 | DX11／DX12 WARP 各 3/3；从不显示的原生窗口提交／缩放／设备和 Surface 重建／错误画面／重载恢复；随包原始 FX、include、DXC、15 语言、保存重开和导出全部通过 |

下载修复保留同一固定版本及 SHA256：官方发行 URL 失败后最多再尝试两次固定公开
asset API，校验不匹配立即失败，不无限重试、不下载未固定版本。四个下载契约测试
和实际 Windows 归档校验通过。Windows 使用独立缓存键，避免污染其他工具包。

`e58c0ef` 的本机独立纯 D3D 配置也完成生产编辑器构建及离屏／隐藏呈现，不依赖
Vulkan 校验工具。Linux／macOS 沿用首次通过的生产构建，不因 Windows 基础设施修复
重复运行。各平台实际提交及完整通过范围见
[P5.5 证据](../evidence/p55-editor-42465441542.json)。三平台发布截图按既有视觉政策复看，
Windows 的抗锯齿边缘差异有完整像素统计和截图，不写成逐像素一致；严格复制、重复
和首个导出帧的门禁不变。本次不运行其他无关全量工作流，也不发布 Release。

## 近期反复失败的原因

| 工作流／记录 | 实际结果 | 原因与处理 |
|---|---|---|
| Portable rendering：[41993955253](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41993955253) | Linux、macOS Vulkan 和原生 Metal 均只在通用着色器预算测试失败；编译及其余渲染测试通过 | `2d98e3e` 将固定帧常量空间改为按需增长，上限为 32 MiB；测试仍把 40 次 64 KiB 绘制当作溢出。合法帧不再被拒绝，旧断言失败。现改为根据后端公布的上限、对齐和常量占用检查边界及边界外一帧 |
| Portable rendering：[41992189986](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41992189986) | 同样三个渲染任务失败，DXC 工具任务通过 | 工作流没有 Markdown 路径过滤，后续 README 提交继续重复触发未修复的门禁，并非 README 改坏渲染器 |
| Portable editor：[41972392409](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41972392409) | Windows 真实客户区外拖选专项失败 | 当时 18 个实际拖选案例存在差异；Unicode 编辑及传统 CJK 绘制检查通过。该历史失败保留，后续 [41975627370](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41975627370) 已补验通过 |
| Portable editor：[41976890117](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41976890117) | Linux／macOS 定向显示态补验通过 | 修复独立截图复看发现的父窗口裁切；详见 [P4 显示态资格](../platforms/P4_SHOWN_UI_QUALIFICATION.md) |
| Portable editor：[41982511296](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41982511296)、[41992189990](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41992189990) | Qt 翻译迁移后的 Windows、Linux、macOS 编辑器任务全部通过 | 最新编辑器工作流与持续失败的渲染工作流应分开判断，不能把 Actions 列表的历史红灯当作当前所有任务都失败 |

较早的原生 IME、焦点、多行输入、字形及整帧失败的修复与适用范围保留在
[P4 当前验收表](../platforms/P4_ACCEPTANCE_STATUS.md)及其链接的历史证据中。此次只核对上述
运行的具体任务和失败步骤，没有把所有历史运行重新执行一遍。

## 本轮修复与验证

- 通用着色器测试根据 `maxFrameConstantBytes` 计算可容纳的最大绘制数量，验证
  界内准备成功，下一次绘制按预算原因拒绝且不发生上传；拒绝后原有准备帧仍可提交。
- 将既有 1,024 次绘制的动态扩容、交替大小场景、GPU 帧槽轮转和精确输出测试
  纳入 Vulkan 与原生 Metal 的定期渲染任务。
- Portable rendering／formats 的 push 和 pull request 排除纯 Markdown／文档变更；
  editor 的 pull request 与已有 push 规则保持一致。代码和文档混合修改仍触发检查。
- rendering／formats 对同一 ref 的自动任务取消被新提交取代的旧运行；手动运行
  使用独立并发组，不被后续自动提交取消。保留手动完整检查入口。

本地已复现旧通用着色器测试的 Vulkan 失败。修复后五项定向 CTest 全部通过：
着色器契约、帧预算、DX11／DX12／Vulkan 通用着色器；另直接通过 Vulkan 和
DX12 WARP 的 1,024 次绘制测试，以及 DX12 WARP 通用着色器测试。
`actionlint`、clang-format 和差异空白检查通过。

远端 [41996325208](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41996325208)
在 `4d1f343` 上全部通过：Linux 软件 Vulkan 12/12、macOS MoltenVK 15/15、
原生 Metal 10/10，均无跳过。Linux X11／Wayland 呈现、场景及性能专项也通过。
Metal 任务启用了 API 验证；其设备为 Apple Paravirtual device，不扩大为实体 GPU 验收。
原本持续失败的三个任务已在同一轮修复验证中恢复。
本轮没有修改运行时绘制算法、放宽图像阈值或跳过失败测试。

同一提交的其余三个工作流也全部通过：

- [Portable editor 41996325186](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41996325186)：
  Windows 93/93、Linux 81/81、macOS 76/76 项常规 P4 测试，均无跳过；
  三平台呈现、音频时钟、发布包重定位及 15 种语言检查通过。
- [Portable formats 41996325090](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41996325090)：
  Linux、macOS、Windows x64／Win32 四组基础运行时构建及重复测试通过。
- [Bullet build regressions 41996325360](https://github.com/jstzwj/MikuDanceStudio-NG/actions/runs/41996325360)：
  x86／x64、Debug／Release 与两版 CMake 的八组构建回归通过。

这是一次代码推送触发的验证，没有额外手动 dispatch 或重跑。编辑器的这些常规门禁
不替代先前记录的实际原生 IME、显示态专项，也不包含尚未执行的真实跨屏测试。

本地报告、远端运行和下载报告的哈希见[版本化记录](../evidence/ci-budget-2026-11-05.json)。

## P4 仍需什么

本次重新查询仓库 runner 清单，仍为 `total_count=0`。用户也确认暂时没有独立双屏环境。
真实混合 DPI 跨屏测试程序已编译，但不能在当前环境取得运行证据。继续保留
**P4／C1 未验收**；不将 CI 绿灯或模拟缩放当作真实跨屏实测。
执行条件和命令见 [真实混合 DPI 验收](../platforms/P4_PHYSICAL_DPI.md)。

以上是本次 CI 结束时的结论。随后用户同意将真实跨屏项目延后，按调整范围放行
P4 并进入 P5；当前阶段决定见 [P4 验收表](../platforms/P4_ACCEPTANCE_STATUS.md)。本轮版本化
CI 证据保留运行当时的状态，不把阶段决定改写成已经执行了跨屏测试。
