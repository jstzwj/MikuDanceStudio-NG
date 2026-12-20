# wiki

RHI 开发参考站点及其生成产物。

## 边界（强制）

- `data/`、`reference/`、`github-wiki/` 都是生成物，禁止手改；改头文件或注解后重新生成。
- 新增公开渲染类型必须同步 `tools/annotations.json`，否则 `--require-annotations` 会失败。

## 新增代码放哪

- 生成器 → `tools/`；站点静态资源 → `assets/`。

## 改完必须验证

- `python3 tools/gen_rhi_docs.py --check --strict --require-annotations`

## 已知坑

- `reference/` 与 `github-wiki/` 由同一份数据生成两份产物，改一处就要一起重新生成；
  GitHub Wiki 用 `tools/publish_github_wiki.sh` 发布。
