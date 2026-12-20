# code/src/io

文件格式编解码（PMD / PMX / VMD / VPD / PMM / VSQ / WAV）以及场景会话与资源。

## 边界（强制）

- 不得依赖 Win32 或 D3D9 类型；该目录必须能在 `MIKUDANCESTUDIO_FORMATS_ONLY` 下单独构建。
- 二进制布局与数值行为以 x64 参考版本为准，不得"顺手修正"字段、顺序或舍入。

## 新增代码放哪

- 新格式 → `<format>_format.cpp` 与 `code/include/mikudancestudio/<format>_format.hpp`；
  读写拆成 `_load` / `_save`，兼容分支单独成文件。

## 改完必须验证

- `python code/scripts/format_sources.py --check --staged`
- 构建 `mikudancestudio_formats` 与对应的 `*_format_test`

## 已知坑

- 未定义字节、Shift-JIS 编码和越界字段都是兼容性边界，改动需要新的证据与 oracle。
