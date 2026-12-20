# 诊断与回放

仅在 MIKUDANCESTUDIO_DIAG 或 CPU 渲染移植路径中启用的历史审计、DX9 快照和真实批次捕获。普通渲染不得依赖本组。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_real_batch_capture.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`D3D9ReplaySnapshot`](#type-rhi-d3d9replaysnapshot) | 结构体 | DX9 单次绘制的 CPU 快照：状态、矩阵、灯光、材质、视口、几何/纹理字节和 mip 准备结果 |
| [`D3D9ReplayState`](#type-rhi-d3d9replaystate) | 结构体 | DX9 状态块：stage、key 和 DWORD 值 |
| [`RealBatchCapture`](#type-rhi-realbatchcapture) | 结构体 | 真实批次诊断捕获头（不是便携文件格式），含版本、输入大小和 DX9 状态数组 |
| [`RealBatchTexture`](#type-rhi-realbatchtexture) | 结构体 | 诊断捕获中的纹理元数据：宽高、级别和 auto-gen 标记 |

<a id="type-rhi-d3d9replaysnapshot"></a>

### D3D9ReplaySnapshot <sub>结构体</sub>

DX9 单次绘制的 CPU 快照：状态、矩阵、灯光、材质、视口、几何/纹理字节和 mip 准备结果。

> CPU-only transport for the DX9 recorder. Numeric enums are decoded at this boundary and must never leak into the portable stream as unchecked casts.

```cpp
struct D3D9ReplaySnapshot
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp#L11)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `renderStates` | `std::vector<D3D9ReplayState>` | - | - |
| `stageStates` | `std::vector<D3D9ReplayState>` | - | - |
| `samplerStates` | `std::vector<D3D9ReplayState>` | - | - |
| `textureMatrices` | `std::array<D3DMATRIX, 8>` | `{}` | - |
| `lights` | `std::vector<Light>` | - | - |
| `scissor` | `RECT` | `{}` | - |
| `world` | `D3DMATRIX` | `{}` | - |
| `view` | `D3DMATRIX` | `{}` | - |
| `projection` | `D3DMATRIX` | `{}` | - |
| `material` | `D3DMATERIAL9` | `{}` | - |
| `viewport` | `D3DVIEWPORT9` | `{}` | - |
| `type` | `unsigned` | `0` | - |
| `minimum` | `unsigned` | `0` | - |
| `vertices` | `unsigned` | `0` | - |
| `start` | `unsigned` | `0` | - |
| `count` | `unsigned` | `0` | - |
| `offset` | `unsigned` | `0` | - |
| `stride` | `unsigned` | `0` | - |
| `fvf` | `DWORD` | `0` | - |
| `base` | `int` | `0` | - |
| `indexed` | `bool` | `false` | - |
| `accessoryMaterial` | `bool` | `false` | Supplied by the diagnostic scene walk, never inferred from a sampler slot: accessories can bind Base or Sphere at cascade stage zero. |
| `indexFormat` | `D3DFORMAT` | `D3DFMT_UNKNOWN` | - |
| `vertexBytes` | `std::vector<unsigned char>` | - | - |
| `indexBytes` | `std::vector<unsigned char>` | - | - |
| `textureBytes` | `std::array<std::vector<unsigned char>, 8>` | - | - |
| `textureInfo` | `std::array<Texture, 8>` | `{}` | - |
| `preparedMips` | `std::array<ModelTextureData, 8>` | - | Explicit RGBA snapshots of hidden native AUTOGEN levels, including top. Empty means no preparation proof; a top image alone is insufficient. |

**嵌套类型**：`Light`、`Texture`

---

<a id="type-rhi-d3d9replaystate"></a>

### D3D9ReplayState <sub>结构体</sub>

DX9 状态块：stage、key 和 DWORD 值。

```cpp
struct D3D9ReplayState
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp:5`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp#L5)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `stage` | `unsigned` | - | - |
| `key` | `unsigned` | - | - |
| `value` | `DWORD` | - | - |

---

<a id="type-rhi-realbatchcapture"></a>

### RealBatchCapture <sub>结构体</sub>

真实批次诊断捕获头（不是便携文件格式），含版本、输入大小和 DX9 状态数组。

> Diagnostic capture only, not a portable file format. Reader checks version and native input size. No original model/texture assets are committed.

```cpp
struct RealBatchCapture
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_real_batch_capture.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_real_batch_capture.hpp#L8)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `magic` | `std::uint32_t` | `0x3142444d` | - |
| `version` | `std::uint32_t` | `5` | - |
| `inputSize` | `std::uint32_t` | `sizeof(MaterialShaderInputs)` | - |
| `frame` | `std::uint32_t` | `0` | - |
| `slot` | `std::uint32_t` | `0` | - |
| `material` | `std::uint32_t` | `0` | - |
| `first` | `std::uint32_t` | `0` | - |
| `count` | `std::uint32_t` | `0` | - |
| `vertexBytes` | `std::uint32_t` | `0` | - |
| `indexBytes` | `std::uint32_t` | `0` | - |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `multisample` | `std::uint32_t` | `0` | - |
| `multisampleQuality` | `std::uint32_t` | `0` | - |
| `history` | `std::uint32_t` | `0` | - |
| `colorFormat` | `std::uint32_t` | `21` | Diagnostic native DX9 format token. |
| `vertexProcessing` | `std::uint32_t` | `0` | Diagnostic native DX9 format token. Actual GetSoftwareVertexProcessing result. |
| `render` | `std::array<std::uint32_t, 210>` | `{}` | Actual GetSoftwareVertexProcessing result. |
| `stages` | `std::array<std::array<std::uint32_t, 33>, 3>` | `{}` | - |
| `samplers` | `std::array<std::array<std::uint32_t, 14>, 3>` | `{}` | - |

---

<a id="type-rhi-realbatchtexture"></a>

### RealBatchTexture <sub>结构体</sub>

诊断捕获中的纹理元数据：宽高、级别和 auto-gen 标记。

```cpp
struct RealBatchTexture
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_real_batch_capture.hpp:20`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_real_batch_capture.hpp#L20)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `levels` | `std::uint32_t` | `0` | - |
| `autogen` | `std::uint32_t` | `0` | - |

---

## 嵌套类型

<a id="type-rhi-d3d9replaysnapshot-light"></a>

### D3D9ReplaySnapshot::Light <sub>结构体</sub>

DX9 快照中的灯光状态：索引、`D3DLIGHT9` 和启用标记。

```cpp
struct Light
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp:14`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp#L14)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `index` | `DWORD` | - | - |
| `value` | `D3DLIGHT9` | - | - |
| `enabled` | `BOOL` | - | - |

---

<a id="type-rhi-d3d9replaysnapshot-texture"></a>

### D3D9ReplaySnapshot::Texture <sub>结构体</sub>

DX9 快照中的纹理信息：存在、格式、尺寸、级别、LOD、autogen 和过滤。

```cpp
struct Texture
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp:34`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp#L34)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `present` | `bool` | `false` | - |
| `format` | `D3DFORMAT` | `D3DFMT_UNKNOWN` | - |
| `width` | `unsigned` | `0` | - |
| `height` | `unsigned` | `0` | - |
| `levels` | `unsigned` | `0` | - |
| `lod` | `unsigned` | `0` | - |
| `autogen` | `bool` | `false` | - |
| `autogenFilter` | `DWORD` | `D3DTEXF_LINEAR` | - |

---

## 自由函数

#### `AppendD3D9ReplaySnapshot`

把 DX9 快照以事务方式追加到重放流；失败不修改流。

```cpp
ModelReplayResult AppendD3D9ReplaySnapshot(ModelReplayStream&, const D3D9ReplaySnapshot&, bool allowPositionColor = false)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `ModelReplayStream&` | - |
| `-` | `const D3D9ReplaySnapshot&` | - |
| `allowPositionColor` | `bool` | `false` |

返回：`ModelReplayResult`

```cpp
auto result = AppendD3D9ReplaySnapshot(modelReplayStream, d3D9ReplaySnapshot, allowPositionColor);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp:49`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_d3d9_replay_conversion.hpp#L49)

---

#### `AuditDiagnosticHistoryDraw`

审计一次原生绘制（诊断构建）。

```cpp
void AuditDiagnosticHistoryDraw(IDirect3DDevice9* device, unsigned primitiveType, unsigned primitiveCount, bool indexed)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |
| `primitiveType` | `unsigned` | - |
| `primitiveCount` | `unsigned` | - |
| `indexed` | `bool` | - |

返回：`void`

```cpp
AuditDiagnosticHistoryDraw(device, primitiveType, primitiveCount, indexed);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp:10`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp#L10)

---

#### `BeginDiagnosticHistoryAudit`

开始诊断历史审计（诊断构建）。

```cpp
void BeginDiagnosticHistoryAudit(IDirect3DDevice9* device)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |

返回：`void`

```cpp
BeginDiagnosticHistoryAudit(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp:9`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp#L9)

---

#### `BeginHistoryReplay`

开始一次历史重放记录（诊断构建）。

```cpp
void BeginHistoryReplay(IDirect3DDevice9*, unsigned clearFlags, unsigned color, float z, unsigned stencil)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `IDirect3DDevice9*` | - |
| `clearFlags` | `unsigned` | - |
| `color` | `unsigned` | - |
| `z` | `float` | - |
| `stencil` | `unsigned` | - |

返回：`void`

```cpp
BeginHistoryReplay(data, clearFlags, color, z, stencil);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:15`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L15)

---

#### `BlockHistoryReplay`

把历史重放标记为不可用并记录原因。

```cpp
void BlockHistoryReplay(const char* reason)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reason` | `const char*` | - |

返回：`void`

```cpp
BlockHistoryReplay(reason);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:37`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L37)

---

#### `CaptureDiagnosticHistory`

捕获诊断历史数据（诊断构建）。

```cpp
rhi::HistoryResult CaptureDiagnosticHistory(IDirect3DDevice9* device, rhi::HistoryData& output)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |
| `output` | `rhi::HistoryData&` | - |

返回：`rhi::HistoryResult`

```cpp
auto result = CaptureDiagnosticHistory(device, output);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp:17`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp#L17)

---

#### `CompareHistoryReplay`

比较重放结果与原生绘制边界。

```cpp
void CompareHistoryReplay(IDirect3DDevice9*, unsigned slot, unsigned material, unsigned indices)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `IDirect3DDevice9*` | - |
| `slot` | `unsigned` | - |
| `material` | `unsigned` | - |
| `indices` | `unsigned` | - |

返回：`void`

```cpp
CompareHistoryReplay(data, slot, material, indices);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:39`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L39)

---

#### `CompleteHistoryReplay`

完成历史重放并提交对照结果。

```cpp
void CompleteHistoryReplay(IDirect3DDevice9*, unsigned material)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `IDirect3DDevice9*` | - |
| `material` | `unsigned` | - |

返回：`void`

```cpp
CompleteHistoryReplay(data, material);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:40`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L40)

---

#### `CopyCpuSceneHistoryReplay`

复制经过审计的 CPU 场景历史重放流。

```cpp
bool CopyCpuSceneHistoryReplay(rhi::ModelReplayStream&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `rhi::ModelReplayStream&` | - |

返回：`bool`

```cpp
auto result = CopyCpuSceneHistoryReplay(modelReplayStream);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:21`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L21)

---

#### `CopyPortableHistoryReplay`

复制便携历史重放流（仅完整校验前缀可用）。

```cpp
bool CopyPortableHistoryReplay(rhi::ModelReplayStream&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `rhi::ModelReplayStream&` | - |

返回：`bool`

```cpp
auto result = CopyPortableHistoryReplay(modelReplayStream);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:30`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L30)

---

#### `CopyVerifiedHistoryBoundaries`

返回初始 clear 及每个原生绘制边界的图像。

```cpp
bool CopyVerifiedHistoryBoundaries(std::vector<rhi::RgbaImage>&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `std::vector<rhi::RgbaImage>&` | - |

返回：`bool`

```cpp
auto result = CopyVerifiedHistoryBoundaries(rgbaImage);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:35`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L35)

---

#### `CopyVerifiedHistoryImage`

读取与原生边界对照通过的 RGBA 图像。

```cpp
bool CopyVerifiedHistoryImage(rhi::RgbaImage& before)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `before` | `rhi::RgbaImage&` | - |

返回：`bool`

```cpp
auto result = CopyVerifiedHistoryImage(before);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:33`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L33)

---

#### `CpuSceneFamilyRequested`

查询是否请求了 CPU 场景绘制族。

```cpp
bool CpuSceneFamilyRequested(render::SceneDrawFamily)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `render::SceneDrawFamily` | - |

返回：`bool`

```cpp
auto result = CpuSceneFamilyRequested(sceneDrawFamily);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:17`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L17)

---

#### `CpuSceneHistoryRecording`

查询 CPU 场景历史是否正在记录。

```cpp
bool CpuSceneHistoryRecording()
```

返回：`bool`

```cpp
auto result = CpuSceneHistoryRecording();
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:18`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L18)

---

#### `DiagnosticHistoryFeatures`

返回诊断设备的历史能力（诊断构建）。

```cpp
rhi::HistoryCapabilities DiagnosticHistoryFeatures(IDirect3DDevice9* device)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |

返回：`rhi::HistoryCapabilities`

```cpp
auto result = DiagnosticHistoryFeatures(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp:16`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp#L16)

---

#### `EndDiagnosticHistoryAudit`

结束诊断历史审计（诊断构建）。

```cpp
void EndDiagnosticHistoryAudit(IDirect3DDevice9* device, unsigned slot, unsigned material, unsigned indexCount)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |
| `slot` | `unsigned` | - |
| `material` | `unsigned` | - |
| `indexCount` | `unsigned` | - |

返回：`void`

```cpp
EndDiagnosticHistoryAudit(device, slot, material, indexCount);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp#L12)

---

#### `PrepareDiagnosticSceneDepth`

准备诊断场景深度（诊断构建）。

```cpp
bool PrepareDiagnosticSceneDepth(IDirect3DDevice9* device)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |

返回：`bool`

```cpp
auto result = PrepareDiagnosticSceneDepth(device);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp#L8)

---

#### `ReadDiagnosticSceneHistory`

读取诊断场景历史颜色和深度/模板（诊断构建）。

```cpp
bool ReadDiagnosticSceneHistory(IDirect3DDevice9* device, std::vector<std::uint8_t>& color, std::vector<std::uint32_t>& depthStencil)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `IDirect3DDevice9*` | - |
| `color` | `std::vector<std::uint8_t>&` | - |
| `depthStencil` | `std::vector<std::uint32_t>&` | - |

返回：`bool`

```cpp
auto result = ReadDiagnosticSceneHistory(device, color, depthStencil);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp:14`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_scene_history.hpp#L14)

---

#### `ReadVerifiedHistoryImage`

从原生设备读取已验证历史图像。

```cpp
bool ReadVerifiedHistoryImage(IDirect3DDevice9*, rhi::RgbaImage&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `IDirect3DDevice9*` | - |
| `-` | `rhi::RgbaImage&` | - |

返回：`bool`

```cpp
auto result = ReadVerifiedHistoryImage(data, rgbaImage);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:36`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L36)

---

#### `RecordHistoryDraw`

记录一次原生 DX9 绘制边界（诊断构建）。

```cpp
void RecordHistoryDraw(IDirect3DDevice9*, unsigned type, bool indexed, int base, unsigned minimum, unsigned vertices, unsigned start, unsigned count)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `IDirect3DDevice9*` | - |
| `type` | `unsigned` | - |
| `indexed` | `bool` | - |
| `base` | `int` | - |
| `minimum` | `unsigned` | - |
| `vertices` | `unsigned` | - |
| `start` | `unsigned` | - |
| `count` | `unsigned` | - |

返回：`void`

```cpp
RecordHistoryDraw(data, type, indexed, base, minimum, vertices, start, count);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:22`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L22)

---

#### `RecordHistoryMesh`

记录一次原生 DX9 mesh 绘制（诊断构建）。

```cpp
void RecordHistoryMesh(IDirect3DDevice9*, ID3DXMesh*, unsigned attribute)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `IDirect3DDevice9*` | - |
| `-` | `ID3DXMesh*` | - |
| `attribute` | `unsigned` | - |

返回：`void`

```cpp
RecordHistoryMesh(data, data2, attribute);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:24`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L24)

---

#### `ResetHistoryReplay`

重置历史重放状态。

```cpp
void ResetHistoryReplay()
```

返回：`void`

```cpp
ResetHistoryReplay();
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L25)

---

#### `RestartHistoryReplay`

开始新诊断帧，保留一次性 gate。

```cpp
void RestartHistoryReplay()
```

返回：`void`

```cpp
RestartHistoryReplay();
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:27`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L27)

---

#### `SetHistoryReplayPass`

为后续绘制设置重放 Pass 名称。

```cpp
void SetHistoryReplayPass(const char* name)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `name` | `const char*` | - |

返回：`void`

```cpp
SetHistoryReplayPass(name);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:38`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L38)

---

#### `StageCpuSceneHistoryDraw`

暂存一次 CPU 场景历史绘制。

```cpp
void StageCpuSceneHistoryDraw(render::SceneDrawReplacement)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `render::SceneDrawReplacement` | - |

返回：`void`

```cpp
StageCpuSceneHistoryDraw(sceneDrawReplacement);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:19`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L19)

---

#### `SuspendHistoryReplay`

暂停历史重放记录。

```cpp
void SuspendHistoryReplay()
```

返回：`void`

```cpp
SuspendHistoryReplay();
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp:28`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_history_replay.hpp#L28)

---
