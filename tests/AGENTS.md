# tests

单元、集成、GPU 与 oracle 测试，以及它们共用的 fixture。

## 边界（强制）

- 测试可以依赖实现头，但只能做只读断言：不得为了通过而修改被测行为。
- 新测试必须在 `cmake/*.cmake` 注册（`add_executable` + `add_test`），否则 CI 不会执行。

## 新增代码放哪

- 测试 → `<module>_<behaviour>_test.cpp`；共用夹具 → `<subject>_fixture.hpp` 或
  `<subject>_oracle.hpp`；Python 驱动 → `test_<name>.py`；数据 → `tests/data/`。

## 改完必须验证

- 构建对应 target 并运行 `ctest -R <name>`。

## 已知坑

- fixture 头按裸文件名互相 include：移动测试时必须同时改 `#include` 与 `cmake/` 里的注册路径，
  否则会出现"文件在、target 找不到"的静默遗漏。
