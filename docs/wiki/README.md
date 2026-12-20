# MikuDanceStudio NG · RHI 开发者参考

这是本项目的 **RHI（渲染硬件接口）公开 API 开发者文档**，同时提供两种形态：

- 一个零依赖的交互式网站（本目录）：左侧按模块列出所有类型，右侧展示声明、成员、函数、参数、调用示例和源码位置；
- 一套由同一份数据生成的 Markdown 参考页，便于在 GitHub 仓库和项目 Wiki 中直接阅读。

![RHI 开发者参考首页](assets/preview-home.png)

线上版本：<https://github.com/jstzwj/MikuDanceStudio-NG/wiki>

> **维护规则（强制）**
>
> 以后所有在 `include/mikudancestudio/rhi*.hpp` 中新增的渲染相关类型，都必须陆续完善本 wiki：
> 在 `docs/wiki/tools/annotations.json` 补充中文摘要与调用示例，运行
> `python3 docs/wiki/tools/gen_rhi_docs.py`，并用
> `python3 docs/wiki/tools/gen_rhi_docs.py --check --strict --require-annotations` 验证生成结果。
> 头文件始终是契约的唯一事实来源；本 wiki 是它的可读说明。

## 快速开始

网站不依赖 Node、CDN 或构建步骤。数据通过 `data/rhi-api.js` 直接加载，因此也可以双击 `index.html` 离线打开。

推荐从仓库根目录启动静态服务器：

```sh
# 仓库根目录
python3 -m http.server 8080
# 浏览器打开 http://localhost:8080/docs/wiki/
```

也可以只服务本目录：

```sh
python3 -m http.server 8080 --directory docs/wiki
# 浏览器打开 http://localhost:8080/
```

直接打开 `docs/wiki/index.html` 同样可用；只是浏览器对 `file://` 的安全策略因浏览器而异。

## 目录结构

| 路径 | 内容 | 是否手写 |
| --- | --- | --- |
| `index.html` | 单页应用外壳（侧栏、搜索、主题、内容区） | 是 |
| `assets/style.css` | 站点样式与明暗主题 | 是 |
| `assets/app.js` | 路由、搜索、渲染和交互 | 是 |
| `assets/preview-*.png` | 文档截图 | 是 |
| `data/rhi-api.js` | 站点读取的完整 API 数据（`window.RHI_API`） | 否，生成 |
| `data/rhi-api.json` | 同一份数据的 JSON，便于外部工具 | 否，生成 |
| `data/rhi-api.hash` | 生成内容摘要，供 `--check` 比较 | 否，生成 |
| `reference/` | 仓库内阅读的 Markdown API 参考 | 否，生成 |
| `github-wiki/` | 推送到 GitHub Wiki 的 Markdown 页面 | 否，生成 |
| `tools/rhi_parser.py` | 轻量 C++ 声明解析器 | 是 |
| `tools/gen_rhi_docs.py` | 生成器：分组、合并注解、输出所有产物 | 是 |
| `tools/annotations.json` | 中文摘要、调用示例、注意事项、相关类型 | 是 |
| `tools/publish_github_wiki.sh` | 把 `github-wiki/` 推送到项目 Wiki 的辅助脚本 | 是 |

## 收录范围

生成器扫描：

- `include/mikudancestudio/rhi*.hpp`（全部公开 RHI 头文件）；
- `include/mikudancestudio/vulkan_surface.hpp`（Vulkan 表面源）；
- `include/mikudancestudio/screen_capture.hpp`（RHI 屏幕纹理使用的捕获类型）。

当前收录 **308 个公开类型、4 个嵌套类型、1466 个成员、387 个枚举值、154 个自由函数和 2 个常量**，分布在 12 个模块中。

有意不包括：

- `mikudancestudio::rhi::detail` 命名空间中的实现细节；
- `src/render/rhi/rhi_*.hpp` 的内部结构（`DxgiFormat`、常量缓冲构造等）；
- 头文件中的前向声明和类中 `private`/`protected` 成员。

这些内容面向后端实现者，不是应用层契约。若将来其中某项成为公开契约，应先把声明移入 `include/mikudancestudio`，再按下面的流程补充文档。

## 网站怎么读

- **左侧**：12 个模块。点击模块名展开/收起类型列表；每组底部的 `FN 函数与常量` 打开该模块的自由函数页。
- **右侧**：当前类型的摘要、声明、枚举值、成员变量、函数与方法、嵌套类型、相关类型和源码位置。函数行可展开查看参数表和调用形式。
- **搜索**：顶部搜索框支持类型、成员、函数和常量；`/` 或 `Ctrl/Cmd + K` 聚焦。回车打开第一条结果，方向键选择。
- **URL**：可直接分享，例如 `#/type/rhi::Device`、`#/fn/rhi::ValidateRenderFrame`、`#/group/frame`。搜索结果会定位到具体成员并自动展开。
- **主题**：右上角切换明暗主题，选择会保存在浏览器本地。

`data/rhi-api.js` 中的每条记录都包含 `header` 和 `line`，类型页的“源码”链接会跳到 GitHub 上的对应行。

## 新增渲染类型的流程

1. **在头文件中声明类型**。例如 `include/mikudancestudio/rhi_frame_passes.hpp`。
2. **在 `tools/gen_rhi_docs.py` 中登记模块**（仅当新增了头文件或需要跨头文件分组时）：
   - `HEADER_ORDER`：加入头文件名，决定解析顺序；
   - `HEADER_GROUP`：映射到模块 id；
   - 若加入的是 `rhi.hpp` 中的核心类型，还需要在 `RHI_TYPE_GROUPS` 或 `RHI_NAME_OVERRIDES` 中指定它属于哪个模块。
3. **补充中文摘要和调用示例**到 `tools/annotations.json`：
   - `types.<key>.summary`：一到两句话说明“它是什么、什么时候用”；
   - `types.<key>.examples`：1–2 个最小可读示例；
   - `types.<key>.notes`：容易踩的边界或失败语义；
   - `types.<key>.seeAlso`：指向相关类型 key（如 `rhi::Handle`）；
   - `functions.<key>.summary`：自由函数说明。
4. **重新生成**：

   ```sh
   python3 docs/wiki/tools/gen_rhi_docs.py
   ```

5. **验证并提交**：

   ```sh
   python3 docs/wiki/tools/gen_rhi_docs.py --check --strict --require-annotations
   ```

   - `--check`：生成文件过期时失败；
   - `--strict`：某个公开声明既没有手写摘要、也没有头文件注释时失败；
   - `--require-annotations`：公开类型、自由函数或常量没有在 `annotations.json` 中写中文摘要时失败。

   三项都通过后再提交 `docs/wiki/` 下的生成产物。CI 使用同一条命令。

> 类型 key 的格式是相对 `mikudancestudio` 的限定名：`rhi::Device`、`rhi::TextureDesc::Mips`、
> `render::ScreenCaptureKind`。`include/mikudancestudio` 之外的命名空间函数（例如
> `RunIndependentRhiPreview`）使用裸函数名。

### 注解文件格式

`tools/annotations.json` 是普通 JSON，支持两种示例：

```json
{
  "types": {
    "rhi::TextureDesc": {
      "summary": "纹理创建描述：宽高、格式和 mip 策略。",
      "examples": [
        {
          "title": "创建并上传 RGBA8 纹理",
          "code": "TextureDesc desc;\ndesc.width = 256;\n// ..."
        }
      ],
      "notes": ["多采样纹理不能直接采样。"],
      "seeAlso": ["rhi::TexturePixels", "rhi::Handle"]
    }
  },
  "functions": {
    "rhi::ValidateRenderFrame": {
      "summary": "完整校验帧图，只读，不修改输入。"
    }
  }
}
```

成员级覆盖使用 `types.<key>.members`，可选：

```json
{
  "CreateBuffer": "创建缓冲区；失败返回空句柄。",
  "Draw#2": "第二个 Draw 重载的说明。"
}
```

`#2` 表示同名重载的第二个，按头文件中的出现顺序计数。没有手写说明时，生成器会回退到头文件中紧邻声明的注释。

枚举值的说明使用 `types.<key>.values`，按枚举值名字覆盖（同样在没有手写说明时回退到头文件注释）：

```json
{
  "Keep": "保留当前模板值，不写入（默认值）。",
  "Zero": "把模板值写为 0。"
}
```

## 生成器

```sh
# 重新生成全部产物（data/、reference/、github-wiki/）
python3 docs/wiki/tools/gen_rhi_docs.py

# 只检查，不写文件；过期时退出码非 0
python3 docs/wiki/tools/gen_rhi_docs.py --check

# 在 --check 的基础上，要求每个公开声明都有说明
python3 docs/wiki/tools/gen_rhi_docs.py --strict

# 还要求每个公开类型/函数/常量都有手写中文摘要
python3 docs/wiki/tools/gen_rhi_docs.py --check --strict --require-annotations
```

### CI 门禁

`.github/workflows/rhi-reference.yml` 会在以下路径变化时运行同一条检查：

- `include/mikudancestudio/rhi*.hpp`
- `include/mikudancestudio/vulkan_surface.hpp`
- `include/mikudancestudio/screen_capture.hpp`
- `docs/wiki/**`

生成物过期、缺少说明或新增公开条目没有手写摘要时，PR 会直接失败。

生成器只依赖 Python 3 标准库，不需要编译器、Clang、Node 或平台 SDK。它的解析器是一个针对本项目头文件风格的轻量解析器：

- 支持 `enum class`、`struct`、`class`、`using`、`constexpr`、模板函数、运算符重载和嵌套类型；
- 提取前置 `//` 注释和少数行尾注释；
- 对 `#ifdef … #else` 两个分支去重，保留第一个（通常是真实实现，而不是内联回退）；
- 不展开宏，不计算 ABI，不做重载决议。

因此，**生成结果适合做 API 导航，不替代编译器的错误检查**。若解析器遇到新模式，优先在 `rhi_parser.py` 中扩展，并至少在 `--check` 中确认没有漏项。

### 模块划分

| 模块 id | 标题 | 主要内容 |
| --- | --- | --- |
| `device` | 设备与能力 | `Device`、能力查询、完成令牌、后端创建 |
| `resources` | 资源描述 | 句柄、buffer、纹理、采样器、显式历史 |
| `raster` | 光栅与绘制 | 固定管线、光栅状态、绘制描述 |
| `frame` | 帧图与渲染通道 | `RenderFrame`、`FramePass`、原生 Pass |
| `material` | 材质与模型管线 | `ModelPipeline`、toon/sphere、阴影、后处理 |
| `shader` | 着色器程序 | 程序描述、反射、绑定、常量缓冲 |
| `scene` | 场景提交与预览 | `SceneRenderer`、`ScenePreviewController`、屏幕纹理 |
| `surface` | 窗口表面与交换链 | 租约、交换链、表面健康 |
| `assets` | 资产、图像与字节 | 资产、解码、mip、`SnapshotBytes` |
| `backend` | 平台后端 | D3D9/11/12、Vulkan、Metal 工厂与诊断 |
| `diagnostics` | 诊断与回放 | 历史审计、DX9 快照、真实批次捕获 |

## 公共 RenderGraph 类式 Pass

自渲染图类式接口落地后，`graphics/render_graph.hpp` 也纳入 `graphics` 模块，重点页面：

- [`RenderGraph`](reference/graphics.md#rendergraph)：图生命周期、导入/持久目标、`AddPass`、`Compile`；
- [`RenderGraphPass`](reference/graphics.md#rendergraphpass)：`Setup` 声明资源、`Execute` 只记录绘制/拷贝；
- [`SceneRenderGraph`](reference/graphics.md#scenerendergraph)：`BeginScene` / `BeginSceneFrame`、`CollectPasses`；
- [`SceneFramePass`](reference/graphics.md#sceneframepass) 与 `SceneFrameCommandPass`：完整 MMD `SceneFrame` 的迁移桥。

```cpp
class ClearPass : public RenderGraphPass {
public:
    explicit ClearPass(RenderGraphTextureHandle target) : target_(target) {}
    void Setup(RenderGraphPassBuilder& builder) override {
        builder.UseColorBuffer(target_, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 1, 0, 1});
    }
    void Execute(RenderGraphContext&) override {}
private:
    RenderGraphTextureHandle target_;
};

graph.AddPass<ClearPass>("class_clear", target);
```

`Setup` 会在 `AddPass` 时立即执行；`Execute` 不应调用 `SetRenderTarget` 或
`BeginRenderPass`，附件绑定由 Graph 负责。完整 MMD 场景当前通过
`SceneFrameCommandPass` 按 target 边界拆分重放，A/B 与直接 `SceneFrame`
提交的平均像素差为 `0.055`，不是逐字节等价。

## GitHub Wiki

`github-wiki/` 是由同一份数据生成的 Wiki 页面：

- `Home.md`：概览、快速开始、模块索引；
- `device.md` … `diagnostics.md`：各模块的完整 API；
- `_Sidebar.md` / `_Footer.md`：Wiki 导航与页脚。

推送到项目的 Wiki 仓库（推荐使用内置脚本）：

```sh
GITHUB_TOKEN=你的令牌 bash docs/wiki/tools/publish_github_wiki.sh
```

脚本会克隆 Wiki、覆盖 `github-wiki/*.md`、提交并推送；不会把令牌写入仓库。
也可以手动执行：

```sh
git clone https://github.com/jstzwj/MikuDanceStudio-NG.wiki.git /tmp/mds-wiki
cp docs/wiki/github-wiki/*.md /tmp/mds-wiki/
cd /tmp/mds-wiki
git add .
git commit -m "docs(wiki): publish RHI developer reference"
git push
```

> GitHub 只在**已经存在至少一个 Wiki 页面**后才创建 `.wiki.git` 仓库。
> 如果仓库从未创建过 Wiki 页面，请先在
> <https://github.com/jstzwj/MikuDanceStudio-NG/wiki> 点击一次
> “Create the first page”（内容可先留空或写标题），再执行上面的推送。
> 这是 GitHub 的产品限制，不是本项目的脚本问题。

Wiki 页面使用 GitHub 的标题锚点；仓库内的 `reference/` 页面保留 `.md` 链接，直接用 Git 托管查看。

## 设计参考与边界

版式参考了常见的开发者文档阅读习惯（左侧类型/模块导航，右侧签名、成员表与用法），但所有样式、代码与数据均由本项目维护，没有复制 Unity 或 Unreal 文档的代码与文本。

- 类型契约、失败原因和兼容边界以头文件与 `docs/RHI_*.md` 为准；
- 中文摘要和示例是导航性说明，若与头文件冲突，以头文件为准；
- 本目录的站点与生成物使用项目 MIT License。

## 相关文档

- [RHI 架构](../architecture/RHI_ARCHITECTURE.md)
- [RHI 功能支持](../rhi/RHI_FEATURE_SUPPORT.md)
- [架构总览](../architecture/ARCHITECTURE.md)
- [文档索引](../README.md)
- [项目 README](../../README.md)
