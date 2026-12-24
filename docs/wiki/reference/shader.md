# 着色器程序

通用着色器程序描述、反射布局、资源绑定和验证入口；MME/FX9 由上层前端生成本组中的描述。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi_model_shader_constants.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`BuiltinShadowConstants`](#type-rhi-builtinshadowconstants) | 结构体 | 内置阴影 HLSL 常量布局，共 448 字节 |
| [`ComputeAccelerationStructureBinding`](#type-rhi-computeaccelerationstructurebinding) | 结构体 | 计算/光追着色器的加速结构绑定项：将 TLAS 句柄绑定到指定描述符槽位（VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR） |
| [`ComputeBinding`](#type-rhi-computebinding) | 结构体 | 计算 dispatch 的 buffer 绑定：槽位与 RHI buffer 句柄 |
| [`ComputeDispatch`](#type-rhi-computedispatch) | 结构体 | 一次同步计算分派的工作组数量与绑定列表 |
| [`ComputeProgramDesc`](#type-rhi-computeprogramdesc) | 结构体 | 计算程序描述：名称、入口、HLSL/SPIR-V/DXBC/DXIL 模块以及常量、storage buffer、采样纹理、storage texture、sampler 与加速结构绑定 |
| [`ComputeSamplerBinding`](#type-rhi-computesamplerbinding) | 结构体 | 计算 dispatch 的 sampler 绑定：槽位与采样状态 |
| [`ComputeStorageTextureBinding`](#type-rhi-computestoragetexturebinding) | 结构体 | 计算 dispatch 的 storage texture/UAV 绑定：槽位与 RHI 纹理句柄 |
| [`ComputeTextureBinding`](#type-rhi-computetexturebinding) | 结构体 | 计算 dispatch 的 sampled texture 绑定：槽位与 RHI 纹理句柄 |
| [`ModelCompatibilityConstants`](#type-rhi-modelcompatibilityconstants) | 结构体 | 模型 DX9 兼容 HLSL 常量布局（b1），共 128 字节 |
| [`ModelVertexConstants`](#type-rhi-modelvertexconstants) | 结构体 | 模型顶点/像素 HLSL 常量布局（b0），共 1152 字节 |
| [`ShaderAlphaBlend`](#type-rhi-shaderalphablend) | 结构体 | 通用着色器 alpha 混合：源/目标因子和混合运算 |
| [`ShaderBinding`](#type-rhi-shaderbinding) | 结构体 | 着色器资源绑定声明：种类、槽位、阶段掩码、字节数、可按反射变量名对齐 D3D11 原生寄存器的可选名称、常量成员、sRGB，以及供预编译 DXIL 使用的只读 storage buffer 提示 |
| [`ShaderBindingKind`](#type-rhi-shaderbindingkind) | 枚举 | 着色器资源绑定种类：常量、纹理、采样器、storage buffer 或 storage texture |
| [`ShaderConstantBinding`](#type-rhi-shaderconstantbinding) | 结构体 | 运行时常量绑定：槽位和 `SnapshotBytes` |
| [`ShaderConstantMember`](#type-rhi-shaderconstantmember) | 结构体 | 常量成员反射：名称、类型、偏移、数组数量和显式 16 字节步长 |
| [`ShaderModule`](#type-rhi-shadermodule) | 结构体 | 单个着色器阶段模块：阶段、入口点、HLSL 源码、SPIR-V 字节、旧版 HLSL 标记、预编译 DXBC 容器与预编译 DXIL 容器（D3D 后端优先使用二进制，D3D12 的 inline ray query 必须用 DXIL） |
| [`ShaderPipeline`](#type-rhi-shaderpipeline) | 结构体 | 通用着色器管线状态：程序、顶点布局、拓扑、光栅、视口、颜色写掩码、附件格式、模板和混合 |
| [`ShaderProgram`](#type-rhi-shaderprogram) | 类 | 不可变 CPU 着色器程序：描述快照和程序缓存 key |
| [`ShaderProgramDesc`](#type-rhi-shaderprogramdesc) | 结构体 | 着色器程序描述：名称、VS/PS 模块、绑定、顶点输入和颜色输出分量数 |
| [`ShaderResourceBindings`](#type-rhi-shaderresourcebindings) | 结构体 | 一次绘制的通用着色器绑定集合：常量、纹理和采样器 |
| [`ShaderResult`](#type-rhi-shaderresult) | 结构体 | 着色器验证结果：`supported` + `reason`，可直接转 `bool` |
| [`ShaderSamplerBinding`](#type-rhi-shadersamplerbinding) | 结构体 | 运行时采样器绑定：槽位、采样器描述和 FX9 显式采样器标记 |
| [`ShaderStage`](#type-rhi-shaderstage) | 枚举 | 着色器阶段：顶点、像素或计算 |
| [`ShaderStencilState`](#type-rhi-shaderstencilstate) | 结构体 | 通用着色器模板状态：掩码、比较和失败/深度失败/通过操作 |
| [`ShaderTextureBinding`](#type-rhi-shadertexturebinding) | 结构体 | 运行时纹理绑定：槽位和句柄 |
| [`ShaderTextureInfo`](#type-rhi-shadertextureinfo) | 结构体 | 纹理绑定查询结果：有效、已初始化、可采样、sRGB 和格式 |
| [`ShaderValueType`](#type-rhi-shadervaluetype) | 枚举 | 常量成员值类型：float/float2/3/4、int、uint、float4x4 |
| [`ShaderVertexFormat`](#type-rhi-shadervertexformat) | 枚举 | 顶点输入格式：Float2/3/4 或 RGBA8 |
| [`ShaderVertexInput`](#type-rhi-shadervertexinput) | 结构体 | 顶点输入反射：语义、索引、location、偏移和格式 |

<a id="type-rhi-builtinshadowconstants"></a>

### BuiltinShadowConstants <sub>结构体</sub>

内置阴影 HLSL 常量布局，共 448 字节。

```cpp
struct BuiltinShadowConstants
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_shader_constants.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_shader_constants.hpp#L25)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `light` | `std::array<float, 16>` | - | - |
| `camera` | `std::array<float, 16>` | - | - |
| `rotation` | `std::array<float, 16>` | - | - |
| `color` | `std::array<float, 4>` | - | - |
| `toon` | `std::array<float, 4>` | - | - |
| `specular` | `std::array<float, 4>` | - | - |
| `direction` | `std::array<float, 4>` | - | - |
| `eye` | `std::array<float, 4>` | - | - |
| `options` | `std::array<unsigned, 4>` | - | - |
| `dimensions` | `std::array<float, 4>` | - | - |
| `textureMultiply` | `std::array<float, 4>` | - | - |
| `textureAdd` | `std::array<float, 4>` | - | - |
| `sphereMultiply` | `std::array<float, 4>` | - | - |
| `sphereAdd` | `std::array<float, 4>` | - | - |
| `lightingWorld` | `std::array<float, 16>` | - | - |
| `diffuse` | `std::array<float, 4>` | - | - |

---

<a id="type-rhi-computeaccelerationstructurebinding"></a>

### ComputeAccelerationStructureBinding <sub>结构体</sub>

计算/光追着色器的加速结构绑定项：将 TLAS 句柄绑定到指定描述符槽位（VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR）。

```cpp
struct ComputeAccelerationStructureBinding
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:114`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L114)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `unsigned` | `0` | - |
| `accelerationStructure` | `Handle` | - | - |

---

<a id="type-rhi-computebinding"></a>

### ComputeBinding <sub>结构体</sub>

计算 dispatch 的 buffer 绑定：槽位与 RHI buffer 句柄。

```cpp
struct ComputeBinding
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:98`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L98)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `unsigned` | `0` | - |
| `buffer` | `Handle` | - | - |

---

<a id="type-rhi-computedispatch"></a>

### ComputeDispatch <sub>结构体</sub>

一次同步计算分派的工作组数量与绑定列表。程序描述由调用方保留至整批提交返回。

```cpp
struct ComputeDispatch
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:118`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L118)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `program` | `const ComputeProgramDesc*` | `nullptr` | borrowed for the synchronous call |
| `groups` | `std::array<std::uint32_t, 3>` | `{}` | borrowed for the synchronous call |
| `buffers` | `std::vector<ComputeBinding>` | - | - |
| `textures` | `std::vector<ComputeTextureBinding>` | - | - |
| `storageTextures` | `std::vector<ComputeStorageTextureBinding>` | - | - |
| `samplers` | `std::vector<ComputeSamplerBinding>` | - | - |
| `accelerationStructures` | `std::vector<ComputeAccelerationStructureBinding>` | - | - |

---

<a id="type-rhi-computeprogramdesc"></a>

### ComputeProgramDesc <sub>结构体</sub>

计算程序描述：名称、入口、HLSL/SPIR-V/DXBC/DXIL 模块以及常量、storage buffer、采样纹理、storage texture、sampler 与加速结构绑定。

> Compute program contract. Constants (uniform buffers), storage buffers, sampled textures, storage textures and samplers are supported by the Vulkan compute backend.

```cpp
struct ComputeProgramDesc
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:93`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L93)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `name` | `std::string` | - | - |
| `module` | `ShaderModule` | `{ShaderStage::Compute, "main", {}, {}, false}` | - |
| `bindings` | `std::vector<ShaderBinding>` | - | - |

---

<a id="type-rhi-computesamplerbinding"></a>

### ComputeSamplerBinding <sub>结构体</sub>

计算 dispatch 的 sampler 绑定：槽位与采样状态。

```cpp
struct ComputeSamplerBinding
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:110`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L110)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `unsigned` | `0` | - |
| `sampler` | `SamplerDesc` | - | - |

---

<a id="type-rhi-computestoragetexturebinding"></a>

### ComputeStorageTextureBinding <sub>结构体</sub>

计算 dispatch 的 storage texture/UAV 绑定：槽位与 RHI 纹理句柄。

```cpp
struct ComputeStorageTextureBinding
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:106`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L106)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `unsigned` | `0` | - |
| `texture` | `Handle` | - | - |

---

<a id="type-rhi-computetexturebinding"></a>

### ComputeTextureBinding <sub>结构体</sub>

计算 dispatch 的 sampled texture 绑定：槽位与 RHI 纹理句柄。

```cpp
struct ComputeTextureBinding
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:102`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L102)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `unsigned` | `0` | - |
| `texture` | `Handle` | - | - |

---

<a id="type-rhi-modelcompatibilityconstants"></a>

### ModelCompatibilityConstants <sub>结构体</sub>

模型 DX9 兼容 HLSL 常量布局（b1），共 128 字节。

> Backend compatibility transport (b1), separate from semantic scene inputs.

```cpp
struct ModelCompatibilityConstants
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_shader_constants.hpp:21`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_shader_constants.hpp#L21)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `combined` | `std::array<float, 16>` | `{}` | - |
| `worldView` | `std::array<float, 16>` | `{}` | - |

---

<a id="type-rhi-modelvertexconstants"></a>

### ModelVertexConstants <sub>结构体</sub>

模型顶点/像素 HLSL 常量布局（b0），共 1152 字节。

> Constant-buffer transport for the optional shader probe, matching HLSL b0. The semantic scene contract remains MaterialShaderInputs.

```cpp
struct ModelVertexConstants
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_shader_constants.hpp:6`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_shader_constants.hpp#L6)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `w` | `std::array<float, 16>` | - | - |
| `v` | `std::array<float, 16>` | - | - |
| `p` | `std::array<float, 16>` | - | - |
| `n` | `std::array<float, 16>` | - | - |
| `transforms` | `std::array<std::array<float, 16>, 3>` | - | - |
| `diffuse` | `std::array<float, 4>` | - | - |
| `ambient` | `std::array<float, 4>` | - | - |
| `specular` | `std::array<float, 4>` | - | - |
| `emissive` | `std::array<float, 4>` | - | - |
| `globalAmbient` | `std::array<float, 4>` | - | - |
| `direction` | `std::array<std::array<float, 4>, 8>` | - | - |
| `lightDiffuse` | `std::array<std::array<float, 4>, 8>` | - | - |
| `lightAmbient` | `std::array<std::array<float, 4>, 8>` | - | - |
| `lightSpecular` | `std::array<std::array<float, 4>, 8>` | - | - |
| `flags` | `std::array<unsigned, 4>` | - | coordinates.w: four 2-bit material-source selections, bit 8 colorVertex. Only the PositionColor VS consumes these material-source selectors. |
| `coordinates` | `std::array<unsigned, 4>` | - | - |
| `parameters` | `std::array<float, 4>` | - | - |
| `combined` | `std::array<float, 16>` | - | Position transform is prepared once, with the native matrix product's float rounding. world/view remain independent inputs for lighting. |

---

<a id="type-rhi-shaderalphablend"></a>

### ShaderAlphaBlend <sub>结构体</sub>

通用着色器 alpha 混合：源/目标因子和混合运算。

```cpp
struct ShaderAlphaBlend
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:142`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L142)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `source` | `BlendFactor` | - | - |
| `destination` | `BlendFactor` | - | - |
| `operation` | `ModelBlendOp` | - | - |

---

<a id="type-rhi-shaderbinding"></a>

### ShaderBinding <sub>结构体</sub>

着色器资源绑定声明：种类、槽位、阶段掩码、字节数、可按反射变量名对齐 D3D11 原生寄存器的可选名称、常量成员、sRGB，以及供预编译 DXIL 使用的只读 storage buffer 提示。

```cpp
struct ShaderBinding
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:44`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L44)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `kind` | `ShaderBindingKind` | `ShaderBindingKind::Constants` | - |
| `slot` | `unsigned` | `0` | - |
| `stages` | `unsigned` | `unsigned(ShaderStage::Pixel)` | - |
| `bytes` | `unsigned` | `0` | - |
| `members` | `std::vector<ShaderConstantMember>` | - | - |
| `srgb` | `bool` | `false` | - |
| `readOnly` | `bool` | `false` | DXIL has no D3DReflect path, so a precompiled shader carries its own namespace hint: a read-only StorageBuffer binds as an SRV (t#), a writable one as a UAV (u#). Reflection-based DXBC/HLSL paths ignore it. |
| `name` | `std::string` | - | Optional declaration name for reflection-based D3D resolution. D3D11 resolves a named binding by its reflected variable/cbuffer name, so the portable slot may differ from the native t/u/b/s register (for example the photon splat at slot 13 -> u7). Vulkan ignores this field; the precompiled DXIL path has no reflection and must not use names. |

---

<a id="type-rhi-shaderbindingkind"></a>

### ShaderBindingKind <sub>枚举</sub>

着色器资源绑定种类：常量、纹理、采样器、storage buffer 或 storage texture。

```cpp
enum class ShaderBindingKind
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:13`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L13)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Constants` | `0` | - |
| `Texture` | `1` | - |
| `Sampler` | `2` | - |
| `StorageBuffer` | `3` | - |
| `StorageTexture` | `4` | - |
| `AccelerationStructure` | `5` | - |

---

<a id="type-rhi-shaderconstantbinding"></a>

### ShaderConstantBinding <sub>结构体</sub>

运行时常量绑定：槽位和 `SnapshotBytes`。

```cpp
struct ShaderConstantBinding
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:157`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L157)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `unsigned` | `0` | - |
| `bytes` | `SnapshotBytes` | - | - |

---

<a id="type-rhi-shaderconstantmember"></a>

### ShaderConstantMember <sub>结构体</sub>

常量成员反射：名称、类型、偏移、数组数量和显式 16 字节步长。

```cpp
struct ShaderConstantMember
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:36`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L36)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `name` | `std::string` | - | - |
| `type` | `ShaderValueType` | `ShaderValueType::Float4` | - |
| `offset` | `unsigned` | `0` | - |
| `count` | `unsigned` | `1` | Matrices are explicitly row-major float4 rows. Arrays use a 16-byte stride (64 bytes for float4x4); no native C++ packing is inferred. |

---

<a id="type-rhi-shadermodule"></a>

### ShaderModule <sub>结构体</sub>

单个着色器阶段模块：阶段、入口点、HLSL 源码、SPIR-V 字节、旧版 HLSL 标记、预编译 DXBC 容器与预编译 DXIL 容器（D3D 后端优先使用二进制，D3D12 的 inline ray query 必须用 DXIL）。

```cpp
struct ShaderModule
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:65`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L65)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `stage` | `ShaderStage` | `ShaderStage::Vertex` | - |
| `entry` | `std::string` | `"main"` | - |
| `hlsl` | `std::string` | - | - |
| `spirv` | `SnapshotBytes` | - | - |
| `legacyHlsl` | `bool` | `false` | FX9 expressions use the legacy component-wise conditional operators. |
| `dxbc` | `SnapshotBytes` | - | Precompiled DXBC container (D3D11 cs_5_0 and D3D12 DXBC). Preferred over `hlsl` by the D3D backends; Vulkan ignores it. Empty means "compile the HLSL source". A nonempty blob that is not a DXBC container is rejected. |
| `dxil` | `SnapshotBytes` | - | Precompiled DXIL container (D3D12 cs_6_x, required for inline ray query). Takes precedence over `dxbc` and `hlsl`; D3D11 has no DXIL path and rejects it, and Vulkan ignores it. |

---

<a id="type-rhi-shaderpipeline"></a>

### ShaderPipeline <sub>结构体</sub>

通用着色器管线状态：程序、顶点布局、拓扑、光栅、视口、颜色写掩码、附件格式、模板和混合。

```cpp
struct ShaderPipeline
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:146`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L146)

**创建并验证着色器管线**

```cpp
using namespace mikudancestudio::rhi;

ShaderProgramDesc description;
description.name = "post_process";
description.pixel.stage = ShaderStage::Pixel;
description.pixel.entry = "main";
description.pixel.hlsl = pixelHlsl;
description.bindings.push_back(
    {ShaderBindingKind::Texture, 0, unsigned(ShaderStage::Pixel)});

ShaderPipeline pipeline;
pipeline.program = std::make_shared<ShaderProgram>(description);
pipeline.vertexLayout = VertexLayout::PositionNormalUv;
pipeline.colorFormats = {TextureFormat::Rgba8};
pipeline.raster.depthTest = pipeline.raster.depthWrite = false;
pipeline.raster.cull = BatchCull::None;

auto validation = ValidateShaderPipeline(pipeline, device.ShaderFeatures());
if (!validation)
    return validation.reason;
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `program` | `std::shared_ptr<const ShaderProgram>` | - | - |
| `vertexLayout` | `VertexLayout` | `VertexLayout::PositionNormalUv` | - |
| `topology` | `PrimitiveTopology` | `PrimitiveTopology::TriangleList` | - |
| `raster` | `BatchRasterState` | - | - |
| `viewport` | `std::optional<ModelViewport>` | - | - |
| `colorWriteMask` | `std::uint8_t` | `15` | - |
| `colorFormats` | `std::vector<TextureFormat>` | `{TextureFormat::Rgba8}` | - |
| `stencil` | `std::optional<ShaderStencilState>` | - | - |
| `alphaBlend` | `std::optional<ShaderAlphaBlend>` | - | - |

---

<a id="type-rhi-shaderprogram"></a>

### ShaderProgram <sub>类</sub>

不可变 CPU 着色器程序：描述快照和程序缓存 key。设备替换时从该快照重新编译/创建，不持有原生指针。

> Immutable CPU description. Native program caches belong to each Device; replacement recompiles/recreates from this snapshot, never native pointers.

```cpp
class ShaderProgram
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:130`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L130)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `description` | `const ShaderProgramDesc` | - | - |
| `key` | `const std::string` | - | - |

**方法**

<details><summary><code>explicit ShaderProgram(ShaderProgramDesc)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `ShaderProgramDesc` | - |

```cpp
ShaderProgram instance(shaderProgramDesc);
```

</details>

---

<a id="type-rhi-shaderprogramdesc"></a>

### ShaderProgramDesc <sub>结构体</sub>

着色器程序描述：名称、VS/PS 模块、绑定、顶点输入和颜色输出分量数。

```cpp
struct ShaderProgramDesc
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:80`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L80)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `name` | `std::string` | - | - |
| `vertex` | `ShaderModule` | - | - |
| `pixel` | `ShaderModule` | `{ShaderStage::Pixel, "main", {}, {}, false}` | - |
| `bindings` | `std::vector<ShaderBinding>` | - | - |
| `inputs` | `std::vector<ShaderVertexInput>` | - | - |
| `colorOutputs` | `std::vector<unsigned>` | `{4}` | Number of float components written to each dense SV_TargetN output. |

---

<a id="type-rhi-shaderresourcebindings"></a>

### ShaderResourceBindings <sub>结构体</sub>

一次绘制的通用着色器绑定集合：常量、纹理和采样器。

```cpp
struct ShaderResourceBindings
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:171`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L171)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `constants` | `std::vector<ShaderConstantBinding>` | - | - |
| `textures` | `std::vector<ShaderTextureBinding>` | - | - |
| `samplers` | `std::vector<ShaderSamplerBinding>` | - | - |

---

<a id="type-rhi-shaderresult"></a>

### ShaderResult <sub>结构体</sub>

着色器验证结果：`supported` + `reason`，可直接转 `bool`。

```cpp
struct ShaderResult
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:176`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L176)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `supported` | `bool` | `false` | - |
| `reason` | `std::string` | - | - |

**方法**

<details><summary><code>explicit operator bool() const</code></summary>

</details>

---

<a id="type-rhi-shadersamplerbinding"></a>

### ShaderSamplerBinding <sub>结构体</sub>

运行时采样器绑定：槽位、采样器描述和 FX9 显式采样器标记。

```cpp
struct ShaderSamplerBinding
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:165`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L165)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `unsigned` | `0` | - |
| `sampler` | `SamplerDesc` | `{SamplerFilter::Linear, SamplerFilter::Linear, SamplerFilter::Linear}` | - |
| `explicitFx9` | `bool` | `false` | Set by the FX9 importer for an authored sampler_state block. |

---

<a id="type-rhi-shaderstage"></a>

### ShaderStage <sub>枚举</sub>

着色器阶段：顶点、像素或计算。

```cpp
enum class ShaderStage : unsigned
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L8)

继承/实现：`unsigned`

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Vertex` | `1` | - |
| `Pixel` | `2` | - |
| `Compute` | `4` | - |

---

<a id="type-rhi-shaderstencilstate"></a>

### ShaderStencilState <sub>结构体</sub>

通用着色器模板状态：掩码、比较和失败/深度失败/通过操作。

```cpp
struct ShaderStencilState
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:136`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L136)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `reference` | `std::uint8_t` | `0` | - |
| `readMask` | `std::uint8_t` | `255` | - |
| `writeMask` | `std::uint8_t` | `255` | - |
| `compare` | `DepthComparison` | `DepthComparison::Always` | - |
| `fail` | `ModelStencilOp` | `ModelStencilOp::Keep` | - |
| `depthFail` | `ModelStencilOp` | `ModelStencilOp::Keep` | - |
| `pass` | `ModelStencilOp` | `ModelStencilOp::Keep` | - |

---

<a id="type-rhi-shadertexturebinding"></a>

### ShaderTextureBinding <sub>结构体</sub>

运行时纹理绑定：槽位和句柄。

```cpp
struct ShaderTextureBinding
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:161`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L161)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `slot` | `unsigned` | `0` | - |
| `texture` | `Handle` | - | - |

---

<a id="type-rhi-shadertextureinfo"></a>

### ShaderTextureInfo <sub>结构体</sub>

纹理绑定查询结果：有效、已初始化、可采样、sRGB 和格式。

```cpp
struct ShaderTextureInfo
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:181`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L181)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `valid` | `bool` | `false` | - |
| `initialized` | `bool` | `false` | - |
| `sampleable` | `bool` | `false` | - |
| `srgb` | `bool` | `false` | - |
| `format` | `TextureFormat` | `TextureFormat::Rgba8` | - |

---

<a id="type-rhi-shadervaluetype"></a>

### ShaderValueType <sub>枚举</sub>

常量成员值类型：float/float2/3/4、int、uint、float4x4。

```cpp
enum class ShaderValueType
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:21`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L21)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Float` | `0` | - |
| `Float2` | `1` | - |
| `Float3` | `2` | - |
| `Float4` | `3` | - |
| `Int` | `4` | - |
| `UInt` | `5` | - |
| `Matrix4x4` | `6` | - |

---

<a id="type-rhi-shadervertexformat"></a>

### ShaderVertexFormat <sub>枚举</sub>

顶点输入格式：Float2/3/4 或 RGBA8。

```cpp
enum class ShaderVertexFormat
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:30`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L30)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Float2` | `0` | - |
| `Float3` | `1` | - |
| `Float4` | `2` | - |
| `Rgba8` | `3` | - |

---

<a id="type-rhi-shadervertexinput"></a>

### ShaderVertexInput <sub>结构体</sub>

顶点输入反射：语义、索引、location、偏移和格式。

```cpp
struct ShaderVertexInput
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:60`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L60)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `semantic` | `std::string` | - | - |
| `semanticIndex` | `unsigned` | `0` | - |
| `location` | `unsigned` | `0` | - |
| `offset` | `unsigned` | `0` | - |
| `format` | `ShaderVertexFormat` | `ShaderVertexFormat::Float3` | - |

---

## 自由函数

#### `GraphicsShaderProfile`

构造第一代图形着色器能力配置（HLSL/SPIR-V 空位）。

```cpp
ShaderCapabilities GraphicsShaderProfile(bool hlsl, bool spirv)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `hlsl` | `bool` | - |
| `spirv` | `bool` | - |

返回：`ShaderCapabilities`

```cpp
auto result = GraphicsShaderProfile(hlsl, spirv);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:185`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L185)

---

#### `PostProcessBindings`

为后处理 Pass 构造资源绑定。

```cpp
ShaderResourceBindings PostProcessBindings(const ModelPipeline&, Handle source)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ModelPipeline&` | - |
| `source` | `Handle` | - |

返回：`ShaderResourceBindings`

```cpp
auto result = PostProcessBindings(modelPipeline, source);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_builtin_programs.hpp:5`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_builtin_programs.hpp#L5)

---

#### `PostProcessPipeline`

由模型管线构造内置后处理着色器管线。

```cpp
ShaderPipeline PostProcessPipeline(const ModelPipeline&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ModelPipeline&` | - |

返回：`ShaderPipeline`

```cpp
auto result = PostProcessPipeline(modelPipeline);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_builtin_programs.hpp:6`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_builtin_programs.hpp#L6)

---

#### `PostProcessProgram`

返回内置后处理着色器程序。

```cpp
std::shared_ptr<const ShaderProgram> PostProcessProgram()
```

返回：`std::shared_ptr<const ShaderProgram>`

```cpp
auto result = PostProcessProgram();
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_builtin_programs.hpp:4`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_builtin_programs.hpp#L4)

---

#### `QueryShaderTextureSupport`

在分配前查询某纹理描述能否作为着色器纹理。

```cpp
ShaderResult QueryShaderTextureSupport(const Device&, const RenderTextureDesc&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const Device&` | - |
| `-` | `const RenderTextureDesc&` | - |

返回：`ShaderResult`

```cpp
auto result = QueryShaderTextureSupport(device, renderTextureDesc);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:195`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L195)

---

#### `ShaderConstantBytes`

计算管线每绘制常量字节数（按能力对齐后）。

```cpp
std::uint64_t ShaderConstantBytes(const ShaderPipeline&, ShaderCapabilities)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ShaderPipeline&` | - |
| `-` | `ShaderCapabilities` | - |

返回：`std::uint64_t`

```cpp
auto result = ShaderConstantBytes(shaderPipeline, shaderCapabilities);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:191`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L191)

---

#### `ShaderRasterAdapter`

把通用着色器管线转换为复用现有光栅实现的 `ModelPipeline`。

```cpp
ModelPipeline ShaderRasterAdapter(const ShaderPipeline&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ShaderPipeline&` | - |

返回：`ModelPipeline`

```cpp
auto result = ShaderRasterAdapter(shaderPipeline);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:199`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L199)

---

#### `StandardShaderInputs`

返回某顶点布局的标准顶点输入反射。

```cpp
std::vector<ShaderVertexInput> StandardShaderInputs(VertexLayout)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `VertexLayout` | - |

返回：`std::vector<ShaderVertexInput>`

```cpp
auto result = StandardShaderInputs(vertexLayout);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:196`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L196)

---

#### `ValidateShaderAttachments`

校验管线颜色附件格式与数量。

```cpp
ShaderResult ValidateShaderAttachments(const ShaderPipeline&, const std::vector<TextureFormat>&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ShaderPipeline&` | - |
| `-` | `const std::vector<TextureFormat>&` | - |

返回：`ShaderResult`

```cpp
auto result = ValidateShaderAttachments(shaderPipeline, textureFormat);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:190`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L190)

---

#### `ValidateShaderBindings`

校验运行时资源绑定与管线布局是否匹配。

```cpp
ShaderResult ValidateShaderBindings(const ShaderPipeline&, const ShaderResourceBindings&, const std::function<ShaderTextureInfo(Handle)>&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ShaderPipeline&` | - |
| `-` | `const ShaderResourceBindings&` | - |
| `-` | `const std::function<ShaderTextureInfo(Handle)>&` | - |

返回：`ShaderResult`

```cpp
auto result = ValidateShaderBindings(shaderPipeline, shaderResourceBindings, callback);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:192`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L192)

---

#### `ValidateShaderPipeline`

校验着色器管线描述与设备能力。

```cpp
ShaderResult ValidateShaderPipeline(const ShaderPipeline&, ShaderCapabilities)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ShaderPipeline&` | - |
| `-` | `ShaderCapabilities` | - |

返回：`ShaderResult`

```cpp
auto result = ValidateShaderPipeline(shaderPipeline, shaderCapabilities);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:186`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L186)

---

#### `ValidateShaderTargetSupport`

校验着色器管线与指定设备目标/附件支持。

```cpp
ShaderResult ValidateShaderTargetSupport(const Device&, const ShaderPipeline&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const Device&` | - |
| `-` | `const ShaderPipeline&` | - |

返回：`ShaderResult`

```cpp
auto result = ValidateShaderTargetSupport(device, shaderPipeline);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:189`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L189)

---

#### `ValidateSpirvProgram`

不创建设备、不调用原生 API，校验已编译 SPIR-V 程序的常量布局与 VS/PS 链接。

```cpp
ShaderResult ValidateSpirvProgram(const ShaderProgramDesc&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const ShaderProgramDesc&` | - |

返回：`ShaderResult`

```cpp
auto result = ValidateSpirvProgram(shaderProgramDesc);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp:188`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_shader.hpp#L188)

---
