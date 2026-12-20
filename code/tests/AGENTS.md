# tests

单元、集成、GPU 与 oracle 测试，以及它们共用的夹具。

| 目录 | 内容 |
|---|---|
| `unit/<subsystem>/` | `*_test.cpp`，按被测子系统分组（io/model/scene/simulation/physics/editor/frontend_qt/rhi/graphics/mme/rt/app/math） |
| `support/` | 夹具、oracle 与 harness 源：`*_fixture.hpp`、`*_oracle.hpp`、`*_native_oracle.cpp`、`.mm`、`.in` 模板 |
| `code/scripts/` | Python 驱动脚本（CTest 的 `COMMAND` 指向它们） |
| `data/` | 测试数据：`shaders/`、`reference/`、`android_ime/`、`p4_composite/` |

## 边界（强制）

- 测试只做只读断言：不得为了通过而修改被测行为。
- 新测试必须在 `code/cmake/*.cmake` 注册（`add_executable` + `add_test`），否则 CI 不会执行。
- 源路径必须字面写出，禁止用循环变量拼路径（`code/tests/${name}_test.cpp`）：这类写法
  `code/scripts/check_build_paths.py` 看不到，只能在 configure 时暴露。

## 新增代码放哪

- 测试 → `unit/<subsystem>/<module>_<behaviour>_test.cpp`
- 共用夹具 → `support/<subject>_fixture.hpp` 或 `support/<subject>_oracle.hpp`
- Python 驱动 → `code/scripts/test_<name>.py`；测试数据 → `data/`

## 改完必须验证

- 构建对应 target 并运行 `ctest -R <name>`
- `python code/scripts/check_build_paths.py --root .`

## 已知坑

- 夹具按**裸文件名**互相 include，靠 CMake 的 `code/tests/support` include 目录解析；
  移动夹具只需改 CMake 路径，不必改 `#include`。
- `code/scripts/` 下的 Python 驱动比原先深一层，`Path(__file__).resolve().parents[N]` 的层数已统一
  调整；再移动目录时必须一起检查，否则脚本会静默读错路径。
