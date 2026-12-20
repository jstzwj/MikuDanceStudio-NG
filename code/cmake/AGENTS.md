# cmake

构建模块与被 include 的入口项目。

## 边界（强制）

- 桌面构建入口是 `code/cmake/portable-editor`；根 `CMakeLists.txt` 是被它 `add_subdirectory`
  的生产库集合，单独 configure 不等于完整产品构建。
- 源文件清单必须字面写出（禁止 `file(GLOB)` 收集源），这样移动文件时
  `code/scripts/check_build_paths.py` 才能发现断链。
- 新增入口项目要同步 `.github/workflows`，否则 CI 不会覆盖。

## 新增代码放哪

- 新目标组 → 新建 `code/cmake/<Group>.cmake` 并在入口项目 include；
  测试注册 → `PortableGraphicsTests.cmake` 或 `Win32LegacyTests.cmake`。

## 改完必须验证

- 离线 configure（`docs/process/REORGANIZATION_PLAN.md` §12.4）
- `python code/scripts/check_build_paths.py --root .`

## 已知坑

- 入口项目用 `MDS_SOURCE` 拼绝对路径；改目录名时这些拼接不会自动发现错误，只能靠上述两项检查。
