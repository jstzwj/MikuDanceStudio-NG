# Manual diagnostic tools

Run these helpers from the repository root. Build and release automation lives in
[`scripts`](../scripts); maintained regression tests live in [`tests`](../tests)
and run through CTest.

| Tool | Purpose |
|---|---|
| [`aim_cornell_mainlight.py`](aim_cornell_mainlight.py) | Copy `Example/RayTracing/03_cornell_box.pmm` to `03_cornell_box_mainlight.pmm` and patch both MMD light records to the warm front-right direction used by the main-light Cornell example. Optional arguments override the travel direction and colour. |
| [`accessory_load_bench.cpp`](accessory_load_bench.cpp) | Load benchmark for `.x` accessories (`mds_accessory_bench` takes `.x` files or directories): times file read, MSZIP inflate and `AccessoryResource::Parse`, and prints a hash of the imported vertices, indices, subsets and materials so an optimisation can prove the result is byte-for-byte unchanged. Uses the `watercolor` scene's text chunks as its natural workload. |
| [`editor_open_bench.cpp`](editor_open_bench.cpp) | Scene-open benchmark for the editor load path (`mds_open_bench [--repeat N] <scene.pmm>`), i.e. PMM import, model and accessory import without a window or GPU device. |
| [`strcheck2.py`](strcheck2.py) | Audit original MMD v9.32 x64 `.rdata` string coverage in `src` and `include`. Accepts `--exe`, `--repo`, and `--json`; the default report is `out/audits/strcheck2_result.json`. |
| [`mdiff.py`](mdiff.py) | Compare existing bone-dump JSON files, matching models by name bytes and bone count. Accepts two dump paths, `-v`, and `--model=<name>`. |
| [`pageheap.ps1`](pageheap.ps1) | Enable PageHeap for an executable using `-ExeName` and `-Enable 1`; `-Enable 0` removes its IFEO registry key. Run in an administrative PowerShell session. |

The string audit uses heuristic substring matches and always exits successfully;
inspect its report. The bone comparison summarizes numeric differences. Neither
tool establishes complete behavioral equivalence with the original program.

Completed `wave*` refactoring scripts, their temporary checks, old crash and
memory-capture scripts, the DLL-era MME probes, and checked-in audit output have
been retired. Historical copies remain available through Git history. Current
MME resource validation targets the embedded executable through CTest's
`embedded_mme_resources` test; ray effect tests use the optional
`MIKUDANCESTUDIO_RAY_TEST_EFFECT` CMake setting.
