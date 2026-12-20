# 材质与模型管线

MMD 模型/配饰的材质级输入、toon/sphere 级联、采样策略、阴影与后处理状态。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi_material_sampling.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`BuiltinShadowMode`](#type-rhi-builtinshadowmode) | 枚举 | 内置阴影阶段：`None`、`Depth`、`Material` 或 `Outline` |
| [`BuiltinShadowState`](#type-rhi-builtinshadowstate) | 结构体 | 内置阴影绘制状态：模式、含世界变换的矩阵、颜色、光照、纹理/球面乘加和配饰光照 |
| [`MaterialColorSource`](#type-rhi-materialcolorsource) | 枚举 | 材质颜色参数来源：光照漫反射、上一级结果或纹理 |
| [`MaterialCombine`](#type-rhi-materialcombine) | 枚举 | 材质级联组合：禁用、选择纹理、调制或相加 |
| [`MaterialCoordinates`](#type-rhi-materialcoordinates) | 枚举 | 材质纹理坐标来源：网格 UV0、UV1 或相机法线 |
| [`MaterialResourceStatus`](#type-rhi-materialresourcestatus) | 枚举 | 材质纹理加载状态：路径为空（Absent）、已就绪（Ready）或引用存在但加载失败（Missing） |
| [`MaterialSamplingPolicy`](#type-rhi-materialsamplingpolicy) | 枚举 | 材质采样策略：`Native` 使用驱动各向异性；`PortableTrilinear` 固定双线性 texel + 三线性 mip，并关闭各向异性 |
| [`MaterialShaderInputs`](#type-rhi-materialshaderinputs) | 结构体 | DX9 兼容材质着色输入：矩阵、8 盏灯、材质/顶点颜色来源、三级纹理级联、采样器、纹理变换和 alpha test |
| [`MaterialTextureAsset`](#type-rhi-materialtextureasset) | 结构体 | 材质纹理 CPU 资产：逻辑身份、原始/预处理内容、来源、路径、mip 策略和显式 mip 链 |
| [`MaterialTextureCache`](#type-rhi-materialtexturecache) | 类 | 按材质资产身份缓存 GPU 纹理；支持 `Rebind`/`Invalidate`，并统计上传与命中 |
| [`MaterialTextureInput`](#type-rhi-materialtextureinput) | 结构体 | 材质级联中的单个阶段：角色、坐标、颜色/alpha 组合及参数来源 |
| [`MaterialTextureLayout`](#type-rhi-materialtexturelayout) | 结构体 | 三级材质纹理级联和球面操作模式 |
| [`MaterialTextureRole`](#type-rhi-materialtexturerole) | 枚举 | 材质纹理角色：`None`、`Toon`、`Base` 或 `Sphere` |
| [`MissingToonPolicy`](#type-rhi-missingtoonpolicy) | 枚举 | 缺失 toon 的处理：不绑定，或回退默认 toon |
| [`ModelBlendOp`](#type-rhi-modelblendop) | 枚举 | 颜色/alpha 混合运算：加、减、反向减、`Min`、`Max` |
| [`ModelCompatibility`](#type-rhi-modelcompatibility) | 枚举 | 模型数学兼容模式：`Default` 或 `Dx9Measured` |
| [`ModelCompatibilityResult`](#type-rhi-modelcompatibilityresult) | 枚举 | 模型兼容检查结果：支持、需要 shader double 或模式非法 |
| [`ModelOptions`](#type-rhi-modeloptions) | 结构体 | 模型管线创建选项：兼容模式和三个 DX9 诊断开关（alpha12、texture FMA、specular FMA） |
| [`ModelPipeline`](#type-rhi-modelpipeline) | 结构体 | 单批模型绘制的完整状态：顶点布局、材质输入、光栅、视口、混合、模板、拓扑、阴影和后处理 |
| [`ModelStencilOp`](#type-rhi-modelstencilop) | 枚举 | 模型模板操作：`Keep`、`Zero`、`Replace`、加减饱和/环绕和 `Invert` |
| [`ModelSupport`](#type-rhi-modelsupport) | 结构体 | 设备报告的模型支持：shader double、所选兼容模式、各诊断开关和请求结果 |
| [`ModelTextureData`](#type-rhi-modeltexturedata) | 结构体 | 模型纹理上传数据：显式 RGBA 级别、sRGB 与生成 mip 标记 |
| [`ModelViewport`](#type-rhi-modelviewport) | 结构体 | 模型绘制视口：目标像素中的左上原点、整数覆盖和深度范围 |
| [`PostProcessMode`](#type-rhi-postprocessmode) | 枚举 | 后处理模式：`None`、`Copy`、`ColorTransform` 或 `LegacyScreenCapture` |
| [`PostProcessState`](#type-rhi-postprocessstate) | 结构体 | 后处理参数：模式、乘加颜色、归一化 UV 矩形和线性采样标记 |
| [`SphereOperation`](#type-rhi-sphereoperation) | 枚举 | 球面贴图操作：禁用、乘、加或减纹理 |
| [`TextureOrigin`](#type-rhi-textureorigin) | 枚举 | 纹理来源：缺失、模型文件、共享文件或内置资产 |
| [`ToonKind`](#type-rhi-toonkind) | 枚举 | Toon 纹理来源：默认、共享 `toon01`–`toon10` 或模型文件 |
| [`ToonRequest`](#type-rhi-toonrequest) | 结构体 | Toon 纹理解析请求：类型、共享槽位、模型目录、路径和缺失策略 |
| [`ToonTextureResolver`](#type-rhi-toontextureresolver) | 类 | 按共享目录优先、内置资产兜底的 toon 解析器 |

<a id="type-rhi-builtinshadowmode"></a>

### BuiltinShadowMode <sub>枚举</sub>

内置阴影阶段：`None`、`Depth`、`Material` 或 `Outline`。

```cpp
enum class BuiltinShadowMode
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:82`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L82)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `None` | `0` | - |
| `Depth` | `1` | - |
| `Material` | `2` | - |
| `Outline` | `3` | - |

---

<a id="type-rhi-builtinshadowstate"></a>

### BuiltinShadowState <sub>结构体</sub>

内置阴影绘制状态：模式、含世界变换的矩阵、颜色、光照、纹理/球面乘加和配饰光照。

```cpp
struct BuiltinShadowState
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:88`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L88)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `mode` | `BuiltinShadowMode` | `BuiltinShadowMode::None` | - |
| `lightViewProjection` | `std::array<float, 16>` | `{}` | Matrices include the object's world transform. No backend rebuilds them. |
| `worldViewProjection` | `std::array<float, 16>` | `{}` | - |
| `rotation` | `std::array<float, 16>` | `{}` | - |
| `color` | `std::array<float, 4>` | `{}` | - |
| `toonColor` | `std::array<float, 4>` | `{1, 1, 1, 1}` | - |
| `specular` | `std::array<float, 4>` | `{}` | - |
| `lightDirection` | `std::array<float, 4>` | `{}` | - |
| `eye` | `std::array<float, 4>` | `{}` | - |
| `perspective` | `bool` | `false` | - |
| `transparent` | `bool` | `false` | - |
| `receive` | `bool` | `true` | - |
| `textureMultiply` | `std::array<float, 4>` | `{1, 1, 1, 1}` | - |
| `textureAdd` | `std::array<float, 4>` | `{}` | - |
| `sphereMultiply` | `std::array<float, 4>` | `{1, 1, 1, 1}` | - |
| `sphereAdd` | `std::array<float, 4>` | `{}` | - |
| `accessory` | `bool` | `false` | FX9 accessory lighting uses rotation/scale without translation, and interpolates diffuse light per vertex. Model/toon shading is separate. |
| `lightingWorld` | `std::array<float, 16>` | `{}` | - |
| `diffuse` | `std::array<float, 4>` | `{}` | - |

---

<a id="type-rhi-materialcolorsource"></a>

### MaterialColorSource <sub>枚举</sub>

材质颜色参数来源：光照漫反射、上一级结果或纹理。

```cpp
enum class MaterialColorSource
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:84`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L84)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `LitDiffuse` | `0` | - |
| `Previous` | `1` | - |
| `Texture` | `2` | - |

---

<a id="type-rhi-materialcombine"></a>

### MaterialCombine <sub>枚举</sub>

材质级联组合：禁用、选择纹理、调制或相加。

```cpp
enum class MaterialCombine
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:72`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L72)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Disabled` | `0` | - |
| `SelectTexture` | `1` | - |
| `Modulate` | `2` | - |
| `Add` | `3` | - |

---

<a id="type-rhi-materialcoordinates"></a>

### MaterialCoordinates <sub>枚举</sub>

材质纹理坐标来源：网格 UV0、UV1 或相机法线。

```cpp
enum class MaterialCoordinates
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:67`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L67)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `MeshUv0` | `0` | - |
| `MeshUv1` | `1` | - |
| `CameraNormal` | `2` | - |

---

<a id="type-rhi-materialresourcestatus"></a>

### MaterialResourceStatus <sub>枚举</sub>

材质纹理加载状态：路径为空（Absent）、已就绪（Ready）或引用存在但加载失败（Missing）。

> Base/Sphere share file identity and content even when used in different slots. An empty reference is Absent; a referenced but unavailable file is Missing.

```cpp
enum class MaterialResourceStatus
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:52`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L52)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Absent` | `0` | - |
| `Ready` | `1` | - |
| `Missing` | `2` | - |

---

<a id="type-rhi-materialsamplingpolicy"></a>

### MaterialSamplingPolicy <sub>枚举</sub>

材质采样策略：`Native` 使用驱动各向异性；`PortableTrilinear` 固定双线性 texel + 三线性 mip，并关闭各向异性。

> Driver-native anisotropy has no cross-API kernel/LOD guarantee. The portable profile explicitly chooses bilinear texels and linear mip interpolation. Neither profile changes mip contents, addressing, gamma or alpha-test/blend state.

```cpp
enum class MaterialSamplingPolicy
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_sampling.hpp:7`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_sampling.hpp#L7)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Native` | `0` | - |
| `PortableTrilinear` | `1` | - |

---

<a id="type-rhi-materialshaderinputs"></a>

### MaterialShaderInputs <sub>结构体</sub>

DX9 兼容材质着色输入：矩阵、8 盏灯、材质/顶点颜色来源、三级纹理级联、采样器、纹理变换和 alpha test。

```cpp
struct MaterialShaderInputs
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:109`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L109)

**配置基础材质输入**

```cpp
using namespace mikudancestudio::rhi;

MaterialShaderInputs inputs;
inputs.world = world;
inputs.view = view;
inputs.projection = projection;
BuildShaderNormalMatrix(inputs.world, inputs.view, inputs.normalView);
inputs.nativeDiffuse = materialDiffuse;

auto& base = inputs.layout.stages[0];
base.role = MaterialTextureRole::Base;
base.coordinates = MaterialCoordinates::MeshUv0;
base.color = MaterialCombine::Modulate;
base.colorArg2 = MaterialColorSource::LitDiffuse;
inputs.samplers[0].min = inputs.samplers[0].mag = SamplerFilter::Linear;
inputs.lighting = inputs.normalizeNormals = true;
if (!ValidateMaterialShaderInputs(inputs))
    return false;
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `world` | `std::array<float, 16>` | `{}` | Left-handed world/view, row-major row-vector matrices. Projection uses D3D clip depth [0,w]; backend conversion is explicit, never implicit. |
| `view` | `std::array<float, 16>` | `{}` | - |
| `projection` | `std::array<float, 16>` | `{}` | - |
| `normalView` | `std::array<float, 16>` | `{}` | Inverse transpose of world*view's linear part, for row-vector normals. |
| `nativeDiffuse` | `std::array<float, 4>` | `{}` | - |
| `materialAmbient` | `std::array<float, 4>` | `{}` | - |
| `materialSpecular` | `std::array<float, 4>` | `{}` | - |
| `emissive` | `std::array<float, 4>` | `{}` | - |
| `lights` | `std::array<DirectionalLight, 8>` | `{}` | - |
| `globalAmbient` | `std::array<float, 4>` | `{}` | - |
| `normalizeNormals` | `bool` | `false` | - |
| `specularEnabled` | `bool` | `false` | - |
| `localViewer` | `bool` | `false` | - |
| `colorVertex` | `bool` | `false` | - |
| `materialSources` | `std::array<std::uint8_t, 4>` | `{}` | Material/vertex source selections: Material, Color1, Color2. |
| `layout` | `MaterialTextureLayout` | - | - |
| `samplers` | `std::array<SamplerDesc, 3>` | `{}` | - |
| `textureTransforms` | `std::array<std::array<float, 16>, 3>` | `{}` | Row-major matrices, row-vector multiplication, before API clip conversion. |
| `diffuse` | `std::array<float, 4>` | `{}` | - |
| `ambient` | `std::array<float, 3>` | `{}` | - |
| `specular` | `std::array<float, 3>` | `{}` | - |
| `shininess` | `float` | `0` | - |
| `lighting` | `bool` | `false` | - |
| `srgbSample` | `bool` | `{}` | - |
| `alphaTest` | `bool` | `false` | - |
| `alphaTestFixed12` | `bool` | `false` | Measured DX9 screen-quad policy: truncate alpha to 12 fractional bits before byte conversion. Other material paths retain their byte policy. |
| `alphaCompare` | `DepthComparison` | `DepthComparison::Always` | - |
| `alphaReference` | `std::uint8_t` | `0` | - |

**嵌套类型**：`DirectionalLight`

---

<a id="type-rhi-materialtextureasset"></a>

### MaterialTextureAsset <sub>结构体</sub>

材质纹理 CPU 资产：逻辑身份、原始/预处理内容、来源、路径、mip 策略和显式 mip 链。

```cpp
struct MaterialTextureAsset
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:29`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L29)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `identity` | `std::string` | - | logical identity; revision is decoded content, not timestamp |
| `content` | `AtlasAsset` | - | logical identity; revision is decoded content, not timestamp |
| `prepared` | `AtlasAsset` | - | The prepared upload can have a different extent from the original file. |
| `usePrepared` | `bool` | `false` | - |
| `origin` | `TextureOrigin` | `TextureOrigin::Missing` | - |
| `sourcePath` | `std::filesystem::path` | - | - |
| `fallback` | `bool` | `false` | - |
| `mips` | `TextureDesc::Mips` | `TextureDesc::Mips::SingleLevel` | - |
| `mipChain` | `std::optional<PreparedMipChain>` | - | Explicit prepared levels are separate from original decode and from backend-owned GenerateLinear. SceneRenderer owns their GPU residency. |

---

<a id="type-rhi-materialtexturecache"></a>

### MaterialTextureCache <sub>类</sub>

按材质资产身份缓存 GPU 纹理；支持 `Rebind`/`Invalidate`，并统计上传与命中。

```cpp
class MaterialTextureCache
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:171`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L171)

**缓存并获取材质纹理**

```cpp
using namespace mikudancestudio::rhi;

MaterialTextureCache cache(device);
Handle base = cache.Get(asset);
if (!base)
    return false;
// 设备替换后：先确保旧设备仍存活，再重绑缓存
cache.Rebind(newDevice);
```

**方法**

<details><summary><code>explicit MaterialTextureCache(Device& device) : device_(&device)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `Device&` | - |

```cpp
MaterialTextureCache instance(device);
```

</details>

<details><summary><code>~MaterialTextureCache()</code></summary>

</details>

<details><summary><code>MaterialTextureCache(const MaterialTextureCache&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const MaterialTextureCache&` | - |

```cpp
MaterialTextureCache instance(materialTextureCache);
```

</details>

<details><summary><code>MaterialTextureCache& operator=(const MaterialTextureCache&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const MaterialTextureCache&` | - |

</details>

<details><summary><code>Handle Get(const MaterialTextureAsset& asset)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `asset` | `const MaterialTextureAsset&` | - |

```cpp
auto result = materialTextureCache.Get(asset);
```

</details>

<details><summary><code>bool Rebind(Device& device)</code></summary>

Call while the old device is alive; caller retains decoded CPU assets.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `Device&` | - |

```cpp
auto result = materialTextureCache.Rebind(device);
```

</details>

<details><summary><code>void Invalidate()</code></summary>

```cpp
materialTextureCache.Invalidate();
```

</details>

<details><summary><code>std::uint64_t Uploads() const</code></summary>

```cpp
auto result = materialTextureCache.Uploads();
```

</details>

<details><summary><code>std::uint64_t Hits() const</code></summary>

```cpp
auto result = materialTextureCache.Hits();
```

</details>

---

<a id="type-rhi-materialtextureinput"></a>

### MaterialTextureInput <sub>结构体</sub>

材质级联中的单个阶段：角色、坐标、颜色/alpha 组合及参数来源。

```cpp
struct MaterialTextureInput
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:89`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L89)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `role` | `MaterialTextureRole` | `MaterialTextureRole::None` | - |
| `coordinates` | `MaterialCoordinates` | `MaterialCoordinates::MeshUv0` | - |
| `color` | `MaterialCombine` | `MaterialCombine::Disabled` | - |
| `colorArg1` | `MaterialColorSource` | `MaterialColorSource::Texture` | - |
| `colorArg2` | `MaterialColorSource` | `MaterialColorSource::Previous` | - |
| `alpha` | `MaterialCombine` | `MaterialCombine::Modulate` | - |
| `alphaArg1` | `MaterialColorSource` | `MaterialColorSource::Texture` | - |
| `alphaArg2` | `MaterialColorSource` | `MaterialColorSource::Previous` | - |

---

<a id="type-rhi-materialtexturelayout"></a>

### MaterialTextureLayout <sub>结构体</sub>

三级材质纹理级联和球面操作模式。

```cpp
struct MaterialTextureLayout
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:99`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L99)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `stages` | `std::array<MaterialTextureInput, 3>` | `{}` | Logical DX9-compatible cascade order, not hardware sampler registers. |
| `sphere` | `SphereOperation` | `SphereOperation::Disabled` | - |

---

<a id="type-rhi-materialtexturerole"></a>

### MaterialTextureRole <sub>枚举</sub>

材质纹理角色：`None`、`Toon`、`Base` 或 `Sphere`。

```cpp
enum class MaterialTextureRole
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:61`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L61)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `None` | `0` | - |
| `Toon` | `1` | - |
| `Base` | `2` | - |
| `Sphere` | `3` | - |

---

<a id="type-rhi-missingtoonpolicy"></a>

### MissingToonPolicy <sub>枚举</sub>

缺失 toon 的处理：不绑定，或回退默认 toon。

```cpp
enum class MissingToonPolicy
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L12)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Unbound` | `0` | - |
| `Default` | `1` | - |

---

<a id="type-rhi-modelblendop"></a>

### ModelBlendOp <sub>枚举</sub>

颜色/alpha 混合运算：加、减、反向减、`Min`、`Max`。

```cpp
enum class ModelBlendOp
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:75`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L75)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Add` | `1` | - |
| `Subtract` | `2` | - |
| `ReverseSubtract` | `3` | - |
| `Min` | `4` | - |
| `Max` | `5` | - |

---

<a id="type-rhi-modelcompatibility"></a>

### ModelCompatibility <sub>枚举</sub>

模型数学兼容模式：`Default` 或 `Dx9Measured`。

> Arithmetic policy is independent of API selection. Unsupported policies must fail explicitly rather than silently changing the image contract.

```cpp
enum class ModelCompatibility
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:8`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L8)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Default` | `0` | - |
| `Dx9Measured` | `1` | - |

---

<a id="type-rhi-modelcompatibilityresult"></a>

### ModelCompatibilityResult <sub>枚举</sub>

模型兼容检查结果：支持、需要 shader double 或模式非法。

```cpp
enum class ModelCompatibilityResult
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:12`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L12)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Supported` | `0` | - |
| `ShaderDoublesRequired` | `1` | - |
| `InvalidMode` | `2` | - |

---

<a id="type-rhi-modeloptions"></a>

### ModelOptions <sub>结构体</sub>

模型管线创建选项：兼容模式和三个 DX9 诊断开关（alpha12、texture FMA、specular FMA）。诊断开关要求 `Dx9Measured`。

```cpp
struct ModelOptions
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:24`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L24)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `compatibility` | `ModelCompatibility` | `ModelCompatibility::Default` | - |
| `diagnosticAlpha12` | `bool` | `false` | Diagnostic only: truncate Alpha to 12 fractional bits before its byte comparison. Never quantize the output color; requires Dx9Measured. This candidate is not a portable or universal DX9 conversion guarantee. |
| `diagnosticTextureFma` | `bool` | `false` | Diagnostic only: camera-normal texture coordinates use ordered fused multiply-add steps, each rounded to float32. Requires Dx9Measured; mesh UVs, scene inputs and the default shading contract are unchanged. |
| `diagnosticSpecularFma` | `bool` | `false` | Diagnostic only: prepared float32 world-view matrix, ordered fused camera dot products and local-viewer half-vector formation. Requires Dx9Measured; fixed-viewer shading and scene inputs are unchanged. |

---

<a id="type-rhi-modelpipeline"></a>

### ModelPipeline <sub>结构体</sub>

单批模型绘制的完整状态：顶点布局、材质输入、光栅、视口、混合、模板、拓扑、阴影和后处理。

```cpp
struct ModelPipeline
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:141`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L141)

**配置一次模型绘制**

```cpp
using namespace mikudancestudio::rhi;

ModelPipeline pipeline;
pipeline.vertexLayout = VertexLayout::PositionNormalUv;
pipeline.shader.world = world;
pipeline.shader.view = view;
pipeline.shader.projection = projection;
BuildShaderNormalMatrix(world, view, pipeline.shader.normalView);

pipeline.shader.layout.stages[0].role = MaterialTextureRole::Base;
pipeline.shader.layout.stages[0].color = MaterialCombine::Modulate;
pipeline.shader.layout.stages[0].colorArg2 = MaterialColorSource::LitDiffuse;

pipeline.raster.depthTest = pipeline.raster.depthWrite = true;
pipeline.raster.cull = BatchCull::CounterClockwise;
pipeline.topology = PrimitiveTopology::TriangleList;
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `vertexLayout` | `VertexLayout` | `VertexLayout::PositionNormalUv` | PositionColor: float3 + RGBA8 (16 bytes), no normal or UV attributes. PositionNormalUv: float3 + float3 + float2 (32 bytes). |
| `shader` | `MaterialShaderInputs` | - | - |
| `raster` | `BatchRasterState` | - | - |
| `viewport` | `std::optional<ModelViewport>` | - | Absent means full current target, depth [0,1]. Never inherit prior draw. |
| `separateAlpha` | `bool` | `false` | - |
| `sourceAlpha` | `BlendFactor` | `BlendFactor::One` | - |
| `destinationAlpha` | `BlendFactor` | `BlendFactor::Zero` | - |
| `colorOperation` | `ModelBlendOp` | `ModelBlendOp::Add` | - |
| `alphaOperation` | `ModelBlendOp` | `ModelBlendOp::Add` | - |
| `stencil` | `bool` | `false` | - |
| `stencilReadMask` | `std::uint8_t` | `255` | - |
| `stencilWriteMask` | `std::uint8_t` | `255` | - |
| `colorWriteMask` | `std::uint8_t` | `15` | - |
| `stencilReference` | `std::uint32_t` | `0` | - |
| `stencilCompare` | `DepthComparison` | `DepthComparison::Always` | - |
| `stencilFail` | `ModelStencilOp` | `ModelStencilOp::Keep` | - |
| `stencilDepthFail` | `ModelStencilOp` | `ModelStencilOp::Keep` | - |
| `stencilPass` | `ModelStencilOp` | `ModelStencilOp::Keep` | - |
| `topology` | `PrimitiveTopology` | `PrimitiveTopology::TriangleList` | - |
| `shadow` | `BuiltinShadowState` | - | - |
| `postProcess` | `PostProcessState` | - | - |

---

<a id="type-rhi-modelstencilop"></a>

### ModelStencilOp <sub>枚举</sub>

模型模板操作：`Keep`、`Zero`、`Replace`、加减饱和/环绕和 `Invert`。

> Portable single-batch contract. Color/alpha blending, depth, stencil and color writes are explicit; fog, clipping planes, bias, MME and history are absent.

```cpp
enum class ModelStencilOp
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:65`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L65)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Keep` | `1` | - |
| `Zero` | `2` | - |
| `Replace` | `3` | - |
| `IncrementClamp` | `4` | - |
| `DecrementClamp` | `5` | - |
| `Invert` | `6` | - |
| `IncrementWrap` | `7` | - |
| `DecrementWrap` | `8` | - |

---

<a id="type-rhi-modelsupport"></a>

### ModelSupport <sub>结构体</sub>

设备报告的模型支持：shader double、所选兼容模式、各诊断开关和请求结果。

```cpp
struct ModelSupport
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:39`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L39)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `shaderDoubles` | `bool` | `false` | - |
| `selected` | `ModelCompatibility` | `ModelCompatibility::Default` | - |
| `diagnosticAlpha12` | `bool` | `false` | - |
| `diagnosticTextureFma` | `bool` | `false` | - |
| `requestedSupport` | `ModelCompatibilityResult` | `ModelCompatibilityResult::InvalidMode` | - |
| `diagnosticSpecularFma` | `bool` | `false` | - |

---

<a id="type-rhi-modeltexturedata"></a>

### ModelTextureData <sub>结构体</sub>

模型纹理上传数据：显式 RGBA 级别、sRGB 与生成 mip 标记。

```cpp
struct ModelTextureData
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:197`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L197)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `levels` | `std::vector<RgbaImage>` | - | - |
| `srgb` | `bool` | `false` | - |
| `generateMips` | `bool` | `false` | - |

---

<a id="type-rhi-modelviewport"></a>

### ModelViewport <sub>结构体</sub>

模型绘制视口：目标像素中的左上原点、整数覆盖和深度范围。反向、空或越界视口会被拒绝。

> Top-left origin in target pixels, integer coverage, clip Z [0,w] mapped linearly to [minDepth,maxDepth]. Reversed, empty and out-of-target views fail.

```cpp
struct ModelViewport
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:49`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L49)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `x` | `std::uint32_t` | `0` | - |
| `y` | `std::uint32_t` | `0` | - |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `minDepth` | `float` | `0` | - |
| `maxDepth` | `float` | `1` | - |

---

<a id="type-rhi-postprocessmode"></a>

### PostProcessMode <sub>枚举</sub>

后处理模式：`None`、`Copy`、`ColorTransform` 或 `LegacyScreenCapture`。

```cpp
enum class PostProcessMode
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:128`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L128)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `None` | `0` | - |
| `Copy` | `1` | - |
| `ColorTransform` | `2` | - |
| `LegacyScreenCapture` | `3` | - |

---

<a id="type-rhi-postprocessstate"></a>

### PostProcessState <sub>结构体</sub>

后处理参数：模式、乘加颜色、归一化 UV 矩形和线性采样标记。

```cpp
struct PostProcessState
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:134`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L134)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `mode` | `PostProcessMode` | `PostProcessMode::None` | - |
| `multiply` | `std::array<float, 4>` | `{1, 1, 1, 1}` | - |
| `add` | `std::array<float, 4>` | `{}` | - |
| `uvRect` | `std::array<float, 4>` | `{1, 1, 0, 0}` | Normalized source rectangle, scale XY then bias XY; top-left origin. |
| `linear` | `bool` | `false` | - |

---

<a id="type-rhi-sphereoperation"></a>

### SphereOperation <sub>枚举</sub>

球面贴图操作：禁用、乘、加或减纹理。

```cpp
enum class SphereOperation
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:78`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L78)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Disabled` | `0` | - |
| `Multiply` | `1` | - |
| `Add` | `2` | - |
| `SubTexture` | `3` | - |

---

<a id="type-rhi-textureorigin"></a>

### TextureOrigin <sub>枚举</sub>

纹理来源：缺失、模型文件、共享文件或内置资产。

```cpp
enum class TextureOrigin
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:16`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L16)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Missing` | `0` | - |
| `ModelFile` | `1` | - |
| `SharedFile` | `2` | - |
| `Builtin` | `3` | - |

---

<a id="type-rhi-toonkind"></a>

### ToonKind <sub>枚举</sub>

Toon 纹理来源：默认、共享 `toon01`–`toon10` 或模型文件。

```cpp
enum class ToonKind
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:7`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L7)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `Default` | `0` | - |
| `Shared` | `1` | - |
| `ModelFile` | `2` | - |

---

<a id="type-rhi-toonrequest"></a>

### ToonRequest <sub>结构体</sub>

Toon 纹理解析请求：类型、共享槽位、模型目录、路径和缺失策略。

```cpp
struct ToonRequest
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:22`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L22)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `kind` | `ToonKind` | `ToonKind::Default` | - |
| `sharedSlot` | `unsigned` | `0` | 1..10, matching toon01.bmp .. toon10.bmp |
| `modelDirectory` | `std::filesystem::path` | - | 1..10, matching toon01.bmp .. toon10.bmp |
| `path` | `std::filesystem::path` | - | decoded by the model-format/platform boundary |
| `missing` | `MissingToonPolicy` | `MissingToonPolicy::Unbound` | decoded by the model-format/platform boundary |

---

<a id="type-rhi-toontextureresolver"></a>

### ToonTextureResolver <sub>类</sub>

按共享目录优先、内置资产兜底的 toon 解析器。

> Shared files take precedence over builtin bytes. Default slot uses builtin bytes only. Missing PMD private Toon stays unbound; PMX can request default.

```cpp
class ToonTextureResolver
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:162`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L162)

**解析共享 toon01**

```cpp
using namespace mikudancestudio::rhi;

ToonTextureResolver resolver(sharedToonDirectory, builtinAssets);
ToonRequest request;
request.kind = ToonKind::Shared;
request.sharedSlot = 1;

MaterialTextureAsset toon;
if (!resolver.Load(request, toon))
    return false;
```

**方法**

<details><summary><code>ToonTextureResolver(std::filesystem::path sharedDirectory, const AssetSource& builtin)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `sharedDirectory` | `std::filesystem::path` | - |
| `builtin` | `const AssetSource&` | - |

```cpp
ToonTextureResolver instance(sharedDirectory, builtin);
```

</details>

<details><summary><code>bool Load(const ToonRequest& request, MaterialTextureAsset& asset) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `request` | `const ToonRequest&` | - |
| `asset` | `MaterialTextureAsset&` | - |

```cpp
auto result = toonTextureResolver.Load(request, asset);
```

</details>

---

## 嵌套类型

<a id="type-rhi-materialshaderinputs-directionallight"></a>

### MaterialShaderInputs::DirectionalLight <sub>结构体</sub>

材质着色输入中的一盏方向光：启用标记、方向、漫反射/环境/高光颜色。

```cpp
struct DirectionalLight
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:116`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L116)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `enabled` | `bool` | `false` | - |
| `direction` | `std::array<float, 3>` | `{}` | - |
| `diffuse` | `std::array<float, 4>` | `{}` | - |
| `ambient` | `std::array<float, 4>` | `{}` | - |
| `specular` | `std::array<float, 4>` | `{}` | - |

---

## 自由函数

#### `ApplyMaterialSampling`

应用材质采样策略；`PortableTrilinear` 会把各向异性过滤降为线性并关闭各向异性。

```cpp
inline bool ApplyMaterialSampling(ModelPipeline& pipeline, MaterialSamplingPolicy policy)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `pipeline` | `ModelPipeline&` | - |
| `policy` | `MaterialSamplingPolicy` | - |

返回：`bool`

```cpp
auto result = ApplyMaterialSampling(pipeline, policy);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_sampling.hpp:11`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_sampling.hpp#L11)

---

#### `ApplyMaterialSampling`

应用材质采样策略；`PortableTrilinear` 会把各向异性过滤降为线性并关闭各向异性。

```cpp
inline bool ApplyMaterialSampling(RenderFrame& frame, MaterialSamplingPolicy policy)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `frame` | `RenderFrame&` | - |
| `policy` | `MaterialSamplingPolicy` | - |

返回：`bool`

```cpp
auto result = ApplyMaterialSampling(frame, policy);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_sampling.hpp:25`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_sampling.hpp#L25)

---

#### `BuildMaterialTextureLayout`

由 PMD/PMX 的基础/球面引用构建材质级联布局。

```cpp
bool BuildMaterialTextureLayout(bool pmd, const std::filesystem::path& base, const std::filesystem::path& sphere, unsigned sphereMode, MaterialTextureLayout& layout)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `pmd` | `bool` | - |
| `base` | `const std::filesystem::path&` | - |
| `sphere` | `const std::filesystem::path&` | - |
| `sphereMode` | `unsigned` | - |
| `layout` | `MaterialTextureLayout&` | - |

返回：`bool`

```cpp
auto result = BuildMaterialTextureLayout(pmd, base, sphere, sphereMode, layout);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:106`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L106)

---

#### `BuildShaderNormalMatrix`

由 world/view 构造法线矩阵（世界×视图线性的逆转置）。

```cpp
bool BuildShaderNormalMatrix(const std::array<float, 16>& world, const std::array<float, 16>& view, std::array<float, 16>& normal)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `world` | `const std::array<float, 16>&` | - |
| `view` | `const std::array<float, 16>&` | - |
| `normal` | `std::array<float, 16>&` | - |

返回：`bool`

```cpp
auto result = BuildShaderNormalMatrix(world, view, normal);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:148`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L148)

---

#### `BuiltinShadowVertexLayout`

返回内置阴影模式所需的顶点布局。

```cpp
inline VertexLayout BuiltinShadowVertexLayout(BuiltinShadowMode mode)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `mode` | `BuiltinShadowMode` | - |

返回：`VertexLayout`

```cpp
auto result = BuiltinShadowVertexLayout(mode);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:120`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L120)

---

#### `CheckModelCompatibility`

检查兼容模式是否需要 shader double。

```cpp
constexpr ModelCompatibilityResult CheckModelCompatibility(ModelCompatibility mode, bool shaderDoubles)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `mode` | `ModelCompatibility` | - |
| `shaderDoubles` | `bool` | - |

返回：`ModelCompatibilityResult`

```cpp
auto result = CheckModelCompatibility(mode, shaderDoubles);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:17`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L17)

---

#### `ContainsModelViewport`

判断内层视口是否完全包含在外层视口内。

```cpp
inline bool ContainsModelViewport(const ModelViewport& outer, const ModelViewport& inner)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `outer` | `const ModelViewport&` | - |
| `inner` | `const ModelViewport&` | - |

返回：`bool`

```cpp
auto result = ContainsModelViewport(outer, inner);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:58`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L58)

---

#### `EvaluateMaterialTextureCascade`

在已采样 RGBA 上执行材质纹理级联组合。

```cpp
bool EvaluateMaterialTextureCascade(const MaterialTextureLayout& layout, const std::array<float, 4>& litDiffuse, const std::array<std::array<float, 4>, 3>& samples, std::array<float, 4>& output)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `layout` | `const MaterialTextureLayout&` | - |
| `litDiffuse` | `const std::array<float, 4>&` | - |
| `samples` | `const std::array<std::array<float, 4>, 3>&` | - |
| `output` | `std::array<float, 4>&` | - |

返回：`bool`

```cpp
auto result = EvaluateMaterialTextureCascade(layout, litDiffuse, samples, output);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:152`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L152)

---

#### `LoadMaterialTexture`

按模型目录与引用加载材质纹理，并区分 Absent/Ready/Missing。

```cpp
MaterialResourceStatus LoadMaterialTexture(const std::filesystem::path& modelDirectory, const std::filesystem::path& reference, MaterialTextureAsset& asset)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `modelDirectory` | `const std::filesystem::path&` | - |
| `reference` | `const std::filesystem::path&` | - |
| `asset` | `MaterialTextureAsset&` | - |

返回：`MaterialResourceStatus`

```cpp
auto result = LoadMaterialTexture(modelDirectory, reference, asset);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:57`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L57)

---

#### `MaterialAlphaTest`

执行材质 alpha test 比较。

```cpp
bool MaterialAlphaTest(float alpha, bool enabled, DepthComparison comparison, std::uint8_t reference, bool fixed12 = false)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `alpha` | `float` | - |
| `enabled` | `bool` | - |
| `comparison` | `DepthComparison` | - |
| `reference` | `std::uint8_t` | - |
| `fixed12` | `bool` | `false` |

返回：`bool`

```cpp
auto result = MaterialAlphaTest(alpha, enabled, comparison, reference, fixed12);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:156`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L156)

---

#### `ModelPrimitiveArity`

返回图元拓扑对应的顶点数（三角形 3、线段 2）。

```cpp
inline unsigned ModelPrimitiveArity(PrimitiveTopology topology)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `topology` | `PrimitiveTopology` | - |

返回：`unsigned`

```cpp
auto result = ModelPrimitiveArity(topology);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:187`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L187)

---

#### `ModelVertexStride`

返回顶点布局的字节步长。

```cpp
inline unsigned ModelVertexStride(VertexLayout layout)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `layout` | `VertexLayout` | - |

返回：`unsigned`

```cpp
auto result = ModelVertexStride(layout);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:192`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L192)

---

#### `PrepareMaterialMipChain`

按策略准备材质 mip 链，可选用后端 `TexturePreparer`。

```cpp
bool PrepareMaterialMipChain(MaterialTextureAsset&, MipPreparationPolicy, TexturePreparer* backend = nullptr, bool sceneActive = false)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `MaterialTextureAsset&` | - |
| `-` | `MipPreparationPolicy` | - |
| `backend` | `TexturePreparer*` | `nullptr` |
| `sceneActive` | `bool` | `false` |

返回：`bool`

```cpp
auto result = PrepareMaterialMipChain(materialTextureAsset, mipPreparationPolicy, backend, sceneActive);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:43`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L43)

---

#### `PrepareModelFileTexture`

准备模型文件纹理，先建立 D3DX_DEFAULT 的 level 0 再生成 mip。

```cpp
bool PrepareModelFileTexture(MaterialTextureAsset&, MipPreparationPolicy = MipPreparationPolicy::ModelLinear, TexturePreparer* backend = nullptr, bool sceneActive = false)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `MaterialTextureAsset&` | - |
| `-` | `MipPreparationPolicy` | `MipPreparationPolicy::ModelLinear` |
| `backend` | `TexturePreparer*` | `nullptr` |
| `sceneActive` | `bool` | `false` |

返回：`bool`

```cpp
auto result = PrepareModelFileTexture(materialTextureAsset, mipPreparationPolicy, backend, sceneActive);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:47`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L47)

---

#### `TransformShaderVector`

用行主序矩阵变换 float4。

```cpp
std::array<float, 4> TransformShaderVector(const std::array<float, 4>& vector, const std::array<float, 16>& matrix)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `vector` | `const std::array<float, 4>&` | - |
| `matrix` | `const std::array<float, 16>&` | - |

返回：`std::array<float, 4>`

```cpp
auto result = TransformShaderVector(vector, matrix);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:158`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L158)

---

#### `ValidateMaterialShaderInputs`

校验材质着色输入（矩阵、级联布局、采样器等）。

```cpp
bool ValidateMaterialShaderInputs(const MaterialShaderInputs& inputs)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `inputs` | `const MaterialShaderInputs&` | - |

返回：`bool`

```cpp
auto result = ValidateMaterialShaderInputs(inputs);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp:147`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_material_textures.hpp#L147)

---

#### `ValidBuiltinShadowState`

校验内置阴影状态（模式、有限浮点、非负高光指数）。

```cpp
inline bool ValidBuiltinShadowState(const BuiltinShadowState& s)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `s` | `const BuiltinShadowState&` | - |

返回：`bool`

```cpp
auto result = ValidBuiltinShadowState(s);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:102`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L102)

---

#### `ValidBuiltinShadowVertexLayout`

校验内置阴影模式与顶点布局是否匹配。

```cpp
inline bool ValidBuiltinShadowVertexLayout(BuiltinShadowMode mode, VertexLayout layout)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `mode` | `BuiltinShadowMode` | - |
| `layout` | `VertexLayout` | - |

返回：`bool`

```cpp
auto result = ValidBuiltinShadowVertexLayout(mode, layout);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:124`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L124)

---

#### `ValidModelViewport`

校验视口是否在目标范围内且深度合法。

```cpp
inline bool ValidModelViewport(const ModelViewport& v, std::uint32_t width, std::uint32_t height)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `v` | `const ModelViewport&` | - |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |

返回：`bool`

```cpp
auto result = ValidModelViewport(v, width, height);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:53`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L53)

---

#### `ValidPostProcess`

校验后处理状态与模型管线的组合约束。

```cpp
inline bool ValidPostProcess(const ModelPipeline& p)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `p` | `const ModelPipeline&` | - |

返回：`bool`

```cpp
auto result = ValidPostProcess(p);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp:162`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_model_pipeline.hpp#L162)

---
