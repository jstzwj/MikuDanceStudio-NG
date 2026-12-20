# 资产、图像与字节

内置资产、PNG/BMP/TGA 解码、mip 准备、RGBA 图像、共享快照字节和 half-float 转换。

头文件：`code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_image.hpp`, `code/src/render/rhi/include/mikudancestudio/rhi_snapshot_bytes.hpp`

## 类型

| 类型 | 种类 | 说明 |
| --- | --- | --- |
| [`AssetId`](#type-rhi-assetid) | 枚举 | 内置资产标识：HUD 精灵、toon00–10、配饰辅助、轴网格和场景字体 |
| [`AssetSource`](#type-rhi-assetsource) | 类 | 资产字节读取抽象：`Read` 返回 `false` 表示不存在或读取失败 |
| [`AtlasAsset`](#type-rhi-atlasasset) | 结构体 | 一张 RGBA 图集资产及其内容 revision |
| [`AtlasTextureCache`](#type-rhi-atlastexturecache) | 类 | 按 `AssetId` 缓存 GPU 图集纹理，支持 `Rebind`/`Invalidate`，并统计上传/命中 |
| [`CallbackAssetSource`](#type-rhi-callbackassetsource) | 类 | 用回调读取内置资产的 `AssetSource` 实现 |
| [`FileAssetSource`](#type-rhi-fileassetsource) | 类 | 从目录读取内置资产文件的 `AssetSource` 实现 |
| [`MipPreparationPolicy`](#type-rhi-mippreparationpolicy) | 枚举 | mip 准备策略：单级、盒式线性、DX9 自动线性或模型文件线性 |
| [`PreparedMipChain`](#type-rhi-preparedmipchain) | 结构体 | 已准备的 mip 链：策略、源/提供者/结果 revision 和各级 RGBA 图像 |
| [`RgbaImage`](#type-rhi-rgbaimage) | 结构体 | 紧密 RGBA8 CPU 图像：宽、高和 `SnapshotBytes` 像素 |
| [`SnapshotBytes`](#type-rhi-snapshotbytes) | 类 | 值语义、可 seal 共享的 CPU 字节缓冲；seal 后提供指纹和索引上界缓存 |
| [`TexturePreparer`](#type-rhi-texturepreparer) | 类 | 可选后端纹理准备服务：缩放到显式尺寸，或按策略生成 mip；失败会清空输出 |

<a id="type-rhi-assetid"></a>

### AssetId <sub>枚举</sub>

内置资产标识：HUD 精灵、toon00–10、配饰辅助、轴网格和场景字体。

```cpp
enum class AssetId : std::uint16_t
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp:9`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp#L9)

继承/实现：`std`, `::`, `uint16_t`

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `HudSprites` | `0x66` | - |
| `Toon00` | `0x67` | - |
| `Toon01` | `104` | - |
| `Toon02` | `105` | - |
| `Toon03` | `106` | - |
| `Toon04` | `107` | - |
| `Toon05` | `108` | - |
| `Toon06` | `109` | - |
| `Toon07` | `110` | - |
| `Toon08` | `111` | - |
| `Toon09` | `112` | - |
| `Toon10` | `113` | - |
| `AccessoryHelper` | `0x72` | - |
| `AxisMesh` | `0x73` | - |
| `SceneFont` | `0x100` | - |

---

<a id="type-rhi-assetsource"></a>

### AssetSource <sub>类</sub>

资产字节读取抽象：`Read` 返回 `false` 表示不存在或读取失败。

```cpp
class AssetSource
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp:27`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp#L27)

**方法**

<details><summary><code>virtual ~AssetSource() = default</code></summary>

</details>

<details><summary><code>virtual bool Read(AssetId id, std::vector<std::uint8_t>& bytes) const = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `id` | `AssetId` | - |
| `bytes` | `std::vector<std::uint8_t>&` | - |

```cpp
auto result = assetSource.Read(id, bytes);
```

</details>

---

<a id="type-rhi-atlasasset"></a>

### AtlasAsset <sub>结构体</sub>

一张 RGBA 图集资产及其内容 revision。

```cpp
struct AtlasAsset
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp:52`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp#L52)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `image` | `RgbaImage` | - | - |
| `revision` | `std::uint64_t` | `0` | - |

---

<a id="type-rhi-atlastexturecache"></a>

### AtlasTextureCache <sub>类</sub>

按 `AssetId` 缓存 GPU 图集纹理，支持 `Rebind`/`Invalidate`，并统计上传/命中。

```cpp
class AtlasTextureCache
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp:58`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp#L58)

**方法**

<details><summary><code>explicit AtlasTextureCache(Device& device)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `Device&` | - |

```cpp
AtlasTextureCache instance(device);
```

</details>

<details><summary><code>~AtlasTextureCache()</code></summary>

</details>

<details><summary><code>AtlasTextureCache(const AtlasTextureCache&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const AtlasTextureCache&` | - |

```cpp
AtlasTextureCache instance(atlasTextureCache);
```

</details>

<details><summary><code>AtlasTextureCache& operator=(const AtlasTextureCache&) = delete</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const AtlasTextureCache&` | - |

</details>

<details><summary><code>Handle Get(AssetId id, const AtlasAsset& atlas)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `id` | `AssetId` | - |
| `atlas` | `const AtlasAsset&` | - |

```cpp
auto result = atlasTextureCache.Get(id, atlas);
```

</details>

<details><summary><code>bool Rebind(Device& device)</code></summary>

Call while the old device is alive; caller retains decoded CPU assets.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `device` | `Device&` | - |

```cpp
auto result = atlasTextureCache.Rebind(device);
```

</details>

<details><summary><code>void Invalidate()</code></summary>

```cpp
atlasTextureCache.Invalidate();
```

</details>

<details><summary><code>std::uint64_t Uploads() const</code></summary>

```cpp
auto result = atlasTextureCache.Uploads();
```

</details>

<details><summary><code>std::uint64_t Hits() const</code></summary>

```cpp
auto result = atlasTextureCache.Hits();
```

</details>

---

<a id="type-rhi-callbackassetsource"></a>

### CallbackAssetSource <sub>类</sub>

用回调读取内置资产的 `AssetSource` 实现。

```cpp
class CallbackAssetSource final : public AssetSource
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp:42`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp#L42)

继承/实现：`public`, `AssetSource`

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `Reader` | `std::function<bool(AssetId, std::vector<std::uint8_t>&)>` | `std::function<bool(AssetId, std::vector<std::uint8_t>&)>` | - |

**方法**

<details><summary><code>explicit CallbackAssetSource(Reader reader)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `reader` | `Reader` | - |

```cpp
CallbackAssetSource instance(reader);
```

</details>

<details><summary><code>bool Read(AssetId id, std::vector<std::uint8_t>& bytes) const override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `id` | `AssetId` | - |
| `bytes` | `std::vector<std::uint8_t>&` | - |

```cpp
auto result = callbackAssetSource.Read(id, bytes);
```

</details>

---

<a id="type-rhi-fileassetsource"></a>

### FileAssetSource <sub>类</sub>

从目录读取内置资产文件的 `AssetSource` 实现。

```cpp
class FileAssetSource final : public AssetSource
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp:33`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp#L33)

继承/实现：`public`, `AssetSource`

**方法**

<details><summary><code>explicit FileAssetSource(std::filesystem::path directory)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `directory` | `std::filesystem::path` | - |

```cpp
FileAssetSource instance(directory);
```

</details>

<details><summary><code>bool Read(AssetId id, std::vector<std::uint8_t>& bytes) const override</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `id` | `AssetId` | - |
| `bytes` | `std::vector<std::uint8_t>&` | - |

```cpp
auto result = fileAssetSource.Read(id, bytes);
```

</details>

---

<a id="type-rhi-mippreparationpolicy"></a>

### MipPreparationPolicy <sub>枚举</sub>

mip 准备策略：单级、盒式线性、DX9 自动线性或模型文件线性。不同策略不可互相替代。

> Explicit levels are immutable CPU upload data, even when an optional backend service prepared them. Native generation is a distinct compatibility recipe, never an alias for the portable box filter or a captured scene texture.

```cpp
enum class MipPreparationPolicy
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:17`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L17)

| 枚举值 | 值 | 说明 |
| --- | --- | --- |
| `SingleLevel` | `0` | - |
| `BoxLinear` | `1` | - |
| `Dx9AutoLinear` | `2` | - |
| `ModelLinear` | `3` | Portable RGBA8 model-file mips, measured against original MMD on TITAN Xp. |

---

<a id="type-rhi-preparedmipchain"></a>

### PreparedMipChain <sub>结构体</sub>

已准备的 mip 链：策略、源/提供者/结果 revision 和各级 RGBA 图像。

```cpp
struct PreparedMipChain
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:24`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L24)

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `policy` | `MipPreparationPolicy` | `MipPreparationPolicy::SingleLevel` | - |
| `sourceRevision` | `std::uint64_t` | `0` | - |
| `providerRevision` | `std::uint64_t` | `0` | - |
| `revision` | `std::uint64_t` | `0` | - |
| `levels` | `std::vector<RgbaImage>` | - | - |

---

<a id="type-rhi-rgbaimage"></a>

### RgbaImage <sub>结构体</sub>

紧密 RGBA8 CPU 图像：宽、高和 `SnapshotBytes` 像素。

```cpp
struct RgbaImage
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:9`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L9)

**解码纹理并读取首像素**

```cpp
using namespace mikudancestudio::rhi;

RgbaImage image;
if (!DecodeTextureRgba(bytes.data(), bytes.size(), image))
    return false;
if (image.width && image.height) {
    const auto r = image.pixels[0], g = image.pixels[1];
    const auto b = image.pixels[2], a = image.pixels[3];
}
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `width` | `std::uint32_t` | `0` | - |
| `height` | `std::uint32_t` | `0` | - |
| `pixels` | `SnapshotBytes` | - | - |

---

<a id="type-rhi-snapshotbytes"></a>

### SnapshotBytes <sub>类</sub>

值语义、可 seal 共享的 CPU 字节缓冲；seal 后提供指纹和索引上界缓存。写引用会分离共享存储并取消 seal。

> Value-semantic CPU bytes. Seal publishes immutable storage that snapshots can share. Any writable reference detaches and disables sharing; copying an unsealed buffer is a deep copy, including when a caller retained data(). Seal invalidates previously obtained writable references, like reallocation.

```cpp
class SnapshotBytes
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_snapshot_bytes.hpp:18`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_snapshot_bytes.hpp#L18)

**构造、seal 并共享**

```cpp
using namespace mikudancestudio::rhi;

SnapshotBytes bytes;
bytes.resize(1024);
bytes[0] = 0x80;
bytes.Seal();

const auto fingerprint = bytes.Fingerprint();
const auto shared = bytes; // 共享不可变存储
const bool same = shared == bytes;
```

| 成员 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `value_type` | `Vector::value_type` | `Vector::value_type` | - |
| `iterator` | `Vector::iterator` | `Vector::iterator` | - |
| `const_iterator` | `Vector::const_iterator` | `Vector::const_iterator` | - |

**方法**

<details><summary><code>SnapshotBytes() = default</code></summary>

```cpp
SnapshotBytes instance();
```

</details>

<details><summary><code>SnapshotBytes(const SnapshotBytes& b) : storage(b.storage)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `b` | `const SnapshotBytes&` | - |

```cpp
SnapshotBytes instance(b);
```

</details>

<details><summary><code>SnapshotBytes(SnapshotBytes&&) noexcept = default</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `SnapshotBytes&&` | - |

```cpp
SnapshotBytes instance(snapshotBytes);
```

</details>

<details><summary><code>SnapshotBytes(Vector b) : storage(std::make_shared<Storage>(std::move(b), false))</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `b` | `Vector` | - |

```cpp
SnapshotBytes instance(b);
```

</details>

<details><summary><code>SnapshotBytes(std::initializer_list<value_type> b) : SnapshotBytes(Vector(b))</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `b` | `std::initializer_list<value_type>` | - |

```cpp
SnapshotBytes instance(b);
```

</details>

<details><summary><code>static SnapshotBytes CopySealed(const void* data, std::size_t size)</code></summary>

Directly publish one owned copy. No mutable alias into this allocation has ever escaped, so Seal's defensive second copy is unnecessary.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `data` | `const void*` | - |
| `size` | `std::size_t` | - |

```cpp
auto result = SnapshotBytes::CopySealed(data, size);
```

</details>

<details><summary><code>explicit SnapshotBytes(std::size_t n, value_type value = 0) : SnapshotBytes(Vector(n, value))</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `n` | `std::size_t` | - |
| `value` | `value_type` | `0` |

```cpp
SnapshotBytes instance(n, value);
```

</details>

<details><summary><code>template <class Iter, std::enable_if_t<!std::is_integral_v<Iter>, int> = 0> SnapshotBytes(Iter first, Iter last) : SnapshotBytes(Vector(first, last))</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `first` | `Iter` | - |
| `last` | `Iter` | - |

```cpp
SnapshotBytes instance(first, last);
```

</details>

<details><summary><code>SnapshotBytes& operator=(const SnapshotBytes& b)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `b` | `const SnapshotBytes&` | - |

</details>

<details><summary><code>SnapshotBytes& operator=(SnapshotBytes&&) noexcept = default</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `SnapshotBytes&&` | - |

</details>

<details><summary><code>SnapshotBytes& operator=(Vector b)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `b` | `Vector` | - |

</details>

<details><summary><code>SnapshotBytes& operator=(std::initializer_list<value_type> b)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `b` | `std::initializer_list<value_type>` | - |

</details>

<details><summary><code>void Seal()</code></summary>

```cpp
snapshotBytes.Seal();
```

</details>

<details><summary><code>bool Sealed() const</code></summary>

```cpp
auto result = snapshotBytes.Sealed();
```

</details>

<details><summary><code>std::uint64_t Fingerprint() const</code></summary>

```cpp
auto result = snapshotBytes.Fingerprint();
```

</details>

<details><summary><code>bool IndicesFit(std::size_t first, std::size_t count, unsigned step, std::uint32_t vertices) const</code></summary>

Bounds are cached only on sealed bytes, never on an externally writable buffer. The maximum remains reusable for a different vertex count.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `first` | `std::size_t` | - |
| `count` | `std::size_t` | - |
| `step` | `unsigned` | - |
| `vertices` | `std::uint32_t` | - |

```cpp
auto result = snapshotBytes.IndicesFit(first, count, step, vertices);
```

</details>

<details><summary><code>std::size_t size() const</code></summary>

```cpp
auto result = snapshotBytes.size();
```

</details>

<details><summary><code>std::size_t capacity() const</code></summary>

```cpp
auto result = snapshotBytes.capacity();
```

</details>

<details><summary><code>bool empty() const</code></summary>

```cpp
auto result = snapshotBytes.empty();
```

</details>

<details><summary><code>const value_type* data() const</code></summary>

```cpp
auto result = snapshotBytes.data();
```

</details>

<details><summary><code>value_type* data()</code></summary>

```cpp
auto result = snapshotBytes.data();
```

</details>

<details><summary><code>const value_type& operator[](std::size_t n) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `n` | `std::size_t` | - |

</details>

<details><summary><code>value_type& operator[](std::size_t n)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `n` | `std::size_t` | - |

</details>

<details><summary><code>const value_type& at(std::size_t n) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `n` | `std::size_t` | - |

```cpp
auto result = snapshotBytes.at(n);
```

</details>

<details><summary><code>value_type& at(std::size_t n)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `n` | `std::size_t` | - |

```cpp
auto result = snapshotBytes.at(n);
```

</details>

<details><summary><code>const value_type& front() const</code></summary>

```cpp
auto result = snapshotBytes.front();
```

</details>

<details><summary><code>value_type& front()</code></summary>

```cpp
auto result = snapshotBytes.front();
```

</details>

<details><summary><code>const value_type& back() const</code></summary>

```cpp
auto result = snapshotBytes.back();
```

</details>

<details><summary><code>value_type& back()</code></summary>

```cpp
auto result = snapshotBytes.back();
```

</details>

<details><summary><code>const_iterator begin() const</code></summary>

```cpp
auto result = snapshotBytes.begin();
```

</details>

<details><summary><code>const_iterator end() const</code></summary>

```cpp
auto result = snapshotBytes.end();
```

</details>

<details><summary><code>const_iterator cbegin() const</code></summary>

```cpp
auto result = snapshotBytes.cbegin();
```

</details>

<details><summary><code>const_iterator cend() const</code></summary>

```cpp
auto result = snapshotBytes.cend();
```

</details>

<details><summary><code>iterator begin()</code></summary>

```cpp
auto result = snapshotBytes.begin();
```

</details>

<details><summary><code>iterator end()</code></summary>

```cpp
auto result = snapshotBytes.end();
```

</details>

<details><summary><code>void clear()</code></summary>

```cpp
snapshotBytes.clear();
```

</details>

<details><summary><code>void resize(std::size_t n, value_type v = 0)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `n` | `std::size_t` | - |
| `v` | `value_type` | `0` |

```cpp
snapshotBytes.resize(n, v);
```

</details>

<details><summary><code>void reserve(std::size_t n)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `n` | `std::size_t` | - |

```cpp
snapshotBytes.reserve(n);
```

</details>

<details><summary><code>void push_back(value_type v)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `v` | `value_type` | - |

```cpp
snapshotBytes.push_back(v);
```

</details>

<details><summary><code>void pop_back()</code></summary>

```cpp
snapshotBytes.pop_back();
```

</details>

<details><summary><code>void assign(std::size_t n, value_type v)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `n` | `std::size_t` | - |
| `v` | `value_type` | - |

```cpp
snapshotBytes.assign(n, v);
```

</details>

<details><summary><code>template <class Iter, std::enable_if_t<!std::is_integral_v<Iter>, int> = 0> void assign(Iter first, Iter last)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `first` | `Iter` | - |
| `last` | `Iter` | - |

```cpp
snapshotBytes.assign(first, last);
```

</details>

<details><summary><code>template <class Iter> iterator insert(const_iterator pos, Iter first, Iter last)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `pos` | `const_iterator` | - |
| `first` | `Iter` | - |
| `last` | `Iter` | - |

```cpp
auto result = snapshotBytes.insert(pos, first, last);
```

</details>

<details><summary><code>iterator insert(const_iterator pos, value_type value)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `pos` | `const_iterator` | - |
| `value` | `value_type` | - |

```cpp
auto result = snapshotBytes.insert(pos, value);
```

</details>

<details><summary><code>iterator insert(const_iterator pos, std::initializer_list<value_type> values)</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `pos` | `const_iterator` | - |
| `values` | `std::initializer_list<value_type>` | - |

```cpp
auto result = snapshotBytes.insert(pos, values);
```

</details>

<details><summary><code>void swap(SnapshotBytes& b) noexcept</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `b` | `SnapshotBytes&` | - |

```cpp
snapshotBytes.swap(b);
```

</details>

<details><summary><code>operator const Vector&() const</code></summary>

</details>

<details><summary><code>operator Vector&()</code></summary>

</details>

---

<a id="type-rhi-texturepreparer"></a>

### TexturePreparer <sub>类</sub>

可选后端纹理准备服务：缩放到显式尺寸，或按策略生成 mip；失败会清空输出。

> Optional backend service. Raw decode and explicit target size remain owned by the caller. Failure clears output; it never authorizes a parity gate.

```cpp
class TexturePreparer
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:35`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L35)

**方法**

<details><summary><code>virtual ~TexturePreparer() = default</code></summary>

</details>

<details><summary><code>virtual bool Prepare(const RgbaImage& source, std::uint32_t width, std::uint32_t height, RgbaImage& prepared) = 0</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `const RgbaImage&` | - |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `prepared` | `RgbaImage&` | - |

```cpp
auto result = texturePreparer.Prepare(source, width, height, prepared);
```

</details>

<details><summary><code>virtual bool SupportsMipPolicy(MipPreparationPolicy) const</code></summary>

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `MipPreparationPolicy` | - |

```cpp
auto result = texturePreparer.SupportsMipPolicy(mipPreparationPolicy);
```

</details>

<details><summary><code>virtual bool PrepareMips(const RgbaImage&, MipPreparationPolicy, PreparedMipChain& output, bool sceneActive = false)</code></summary>

Backend receives only CPU source bytes. sceneActive describes submission scope for state restoration; output owns every level and no native handle.

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RgbaImage&` | - |
| `-` | `MipPreparationPolicy` | - |
| `output` | `PreparedMipChain&` | - |
| `sceneActive` | `bool` | `false` |

```cpp
auto result = texturePreparer.PrepareMips(rgbaImage, mipPreparationPolicy, output, sceneActive);
```

</details>

---

## 自由函数

#### `DecodePngRgba`

在可移植边界解码 PNG 为紧密 RGBA8。

```cpp
bool DecodePngRgba(const void* bytes, std::size_t length, RgbaImage& image)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `bytes` | `const void*` | - |
| `length` | `std::size_t` | - |
| `image` | `RgbaImage&` | - |

返回：`bool`

```cpp
auto result = DecodePngRgba(bytes, length, image);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:51`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L51)

---

#### `DecodeTextureRgba`

按内容（PNG/BMP/TGA，含 RLE）解码纹理为 RGBA8，不依赖文件扩展名。

```cpp
bool DecodeTextureRgba(const void* bytes, std::size_t length, RgbaImage& image)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `bytes` | `const void*` | - |
| `length` | `std::size_t` | - |
| `image` | `RgbaImage&` | - |

返回：`bool`

```cpp
auto result = DecodeTextureRgba(bytes, length, image);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:53`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L53)

---

#### `FloatToHalf`

float32 → IEEE binary16（就近偶数舍入），仅用于回读转换。

```cpp
inline std::uint16_t FloatToHalf(float value)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `value` | `float` | - |

返回：`std::uint16_t`

```cpp
auto result = FloatToHalf(value);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_float.hpp:7`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_float.hpp#L7)

---

#### `HalfToFloat`

IEEE binary16 → float32。

```cpp
inline float HalfToFloat(std::uint16_t h)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `h` | `std::uint16_t` | - |

返回：`float`

```cpp
auto result = HalfToFloat(h);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_float.hpp:34`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_float.hpp#L34)

---

#### `ImageRevision`

计算图像内容 revision，用于缓存失效判断。

```cpp
std::uint64_t ImageRevision(const RgbaImage& image)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `image` | `const RgbaImage&` | - |

返回：`std::uint64_t`

```cpp
auto result = ImageRevision(image);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:54`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L54)

---

#### `LoadAtlas`

从 `AssetSource` 载入并解码图集资产。

```cpp
bool LoadAtlas(const AssetSource& source, AssetId id, AtlasAsset& atlas)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `const AssetSource&` | - |
| `id` | `AssetId` | - |
| `atlas` | `AtlasAsset&` | - |

返回：`bool`

```cpp
auto result = LoadAtlas(source, id, atlas);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp:56`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_assets.hpp#L56)

---

#### `NextPowerOfTwoTextureSize`

在给定上限内求下一个 2 的幂尺寸。

```cpp
bool NextPowerOfTwoTextureSize(std::uint32_t source, std::uint32_t limit, std::uint32_t& target)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `std::uint32_t` | - |
| `limit` | `std::uint32_t` | - |
| `target` | `std::uint32_t&` | - |

返回：`bool`

```cpp
auto result = NextPowerOfTwoTextureSize(source, limit, target);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:65`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L65)

---

#### `PrepareBackgroundImage`

把背景图准备为固定的 1024 方形图像；原始尺寸仍用于摆放。

```cpp
bool PrepareBackgroundImage(const RgbaImage& source, RgbaImage& prepared)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `const RgbaImage&` | - |
| `prepared` | `RgbaImage&` | - |

返回：`bool`

```cpp
auto result = PrepareBackgroundImage(source, prepared);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:64`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L64)

---

#### `PreparePortableMipChain`

按策略准备可移植 mip 链。

```cpp
bool PreparePortableMipChain(const RgbaImage&, MipPreparationPolicy, PreparedMipChain&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RgbaImage&` | - |
| `-` | `MipPreparationPolicy` | - |
| `-` | `PreparedMipChain&` | - |

返回：`bool`

```cpp
auto result = PreparePortableMipChain(rgbaImage, mipPreparationPolicy, preparedMipChain);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:29`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L29)

---

#### `PrepareTriangleDitherWrap`

复现 DX9 x64 三角形抖动 + wrap 的材质准备策略（含最多 2 倍放大）。

```cpp
bool PrepareTriangleDitherWrap(const RgbaImage& source, std::uint32_t width, std::uint32_t height, RgbaImage& prepared)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `source` | `const RgbaImage&` | - |
| `width` | `std::uint32_t` | - |
| `height` | `std::uint32_t` | - |
| `prepared` | `RgbaImage&` | - |

返回：`bool`

```cpp
auto result = PrepareTriangleDitherWrap(source, width, height, prepared);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:60`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L60)

---

#### `SealPreparedMipChain`

用后端提供的各级图像封装并校验 mip 链。

```cpp
bool SealPreparedMipChain(const RgbaImage&, MipPreparationPolicy, std::uint64_t providerRevision, std::vector<RgbaImage>, PreparedMipChain&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RgbaImage&` | - |
| `-` | `MipPreparationPolicy` | - |
| `providerRevision` | `std::uint64_t` | - |
| `-` | `std::vector<RgbaImage>` | - |
| `-` | `PreparedMipChain&` | - |

返回：`bool`

```cpp
auto result = SealPreparedMipChain(rgbaImage, mipPreparationPolicy, providerRevision, rgbaImage2, preparedMipChain);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:30`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L30)

---

#### `ValidatePreparedMipChain`

校验 mip 链与源图像/策略是否一致。

```cpp
bool ValidatePreparedMipChain(const RgbaImage&, const PreparedMipChain&)
```

| 参数 | 类型 | 默认值 |
| --- | --- | --- |
| `-` | `const RgbaImage&` | - |
| `-` | `const PreparedMipChain&` | - |

返回：`bool`

```cpp
auto result = ValidatePreparedMipChain(rgbaImage, preparedMipChain);
```

来源：[`code/src/render/rhi/include/mikudancestudio/rhi_image.hpp:32`](https://github.com/jstzwj/MikuDanceStudio-NG/blob/main/code/src/render/rhi/include/mikudancestudio/rhi_image.hpp#L32)

---
