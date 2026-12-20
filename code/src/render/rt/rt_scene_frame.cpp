#include "mikudancestudio/cpu_math.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include "rt_resident_preview.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <charconv>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace mikudancestudio::render {
namespace {
// Minimal Radiance RGBE (.hdr) decoder with 2x2..8x8 box downsampling so the
// committed environment maps stay small. Only the standard RLE layout used by
// the Unity reference assets is supported.
bool LoadRadianceHdr(const std::filesystem::path& path, rt::RtEnvMap& out, std::string& reason) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        reason = "env_map_open_failed";
        return false;
    }
    std::string line;
    bool rleFormat = false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            break;
        if (line.rfind("FORMAT=", 0) == 0)
            rleFormat = line.find("32-bit_rle_rgbe") != std::string::npos;
    }
    int height = 0, width = 0;
    if (!std::getline(stream, line))
        return reason = "env_map_resolution_missing", false;
    if (std::sscanf(line.c_str(), "-Y %d +X %d", &height, &width) != 2 || width <= 0 ||
        height <= 0 || width > 32767 || height > 32767) {
        reason = "env_map_resolution_unsupported";
        return false;
    }
    const int factor = (std::max)(1, (std::max(width, height) + 1023) / 1024);
    const int outWidth = (width + factor - 1) / factor;
    const int outHeight = (height + factor - 1) / factor;
    std::vector<double> sums(std::size_t(outWidth) * std::size_t(outHeight) * 3, 0.0);
    std::vector<std::uint32_t> counts(std::size_t(outWidth) * std::size_t(outHeight), 0);
    std::vector<std::uint8_t> scanline(std::size_t(width) * 4);
    auto decodePixel = [&](const std::uint8_t* rgbe, int x, int y) {
        const float scale = rgbe[3] == 0 ? 0.f : std::ldexp(1.0f, int(rgbe[3]) - (128 + 8));
        const int bx = (std::min)(x / factor, outWidth - 1);
        const int by = (std::min)(y / factor, outHeight - 1);
        const std::size_t block = std::size_t(by) * outWidth + std::size_t(bx);
        const std::size_t offset = block * 3;
        sums[offset + 0] += double(rgbe[0]) * scale;
        sums[offset + 1] += double(rgbe[1]) * scale;
        sums[offset + 2] += double(rgbe[2]) * scale;
        ++counts[block];
    };
    for (int y = 0; y < height; ++y) {
        std::uint8_t head[4] = {};
        stream.read(reinterpret_cast<char*>(head), 4);
        if (!stream)
            return reason = "env_map_truncated", false;
        const bool newRle = head[0] == 2 && head[1] == 2 && ((head[2] << 8) | head[3]) == width;
        if (newRle) {
            for (int c = 0; c < 4; ++c) {
                int x = 0;
                while (x < width) {
                    std::uint8_t code = 0;
                    stream.read(reinterpret_cast<char*>(&code), 1);
                    const int length = code > 128 ? code - 128 : code;
                    if (!stream || !length || length > width - x)
                        return reason = "env_map_invalid_run", false;
                    if (code > 128) {
                        const int run = code - 128;
                        std::uint8_t value = 0;
                        stream.read(reinterpret_cast<char*>(&value), 1);
                        for (int k = 0; k < run && x < width; ++k)
                            scanline[std::size_t(x++) * 4 + c] = value;
                    } else {
                        for (int k = 0; k < code && x < width; ++k) {
                            std::uint8_t value = 0;
                            stream.read(reinterpret_cast<char*>(&value), 1);
                            scanline[std::size_t(x++) * 4 + c] = value;
                        }
                    }
                }
            }
            for (int x = 0; x < width; ++x)
                decodePixel(&scanline[std::size_t(x) * 4], x, y);
        } else {
            if (!rleFormat)
                return reason = "env_map_legacy_format", false;
            // Old flat format: the first pixel was already read into `head`.
            decodePixel(head, 0, y);
            for (int x = 1; x < width; ++x) {
                std::uint8_t rgbe[4] = {};
                stream.read(reinterpret_cast<char*>(rgbe), 4);
                decodePixel(rgbe, x, y);
            }
        }
    }
    if (!stream)
        return reason = "env_map_truncated", false;
    out.width = std::uint32_t(outWidth);
    out.height = std::uint32_t(outHeight);
    out.rgb.assign(std::size_t(outWidth) * std::size_t(outHeight) * 3, 0.0f);
    for (std::size_t i = 0; i < counts.size(); ++i) {
        const double inv = counts[i] ? 1.0 / double(counts[i]) : 0.0;
        out.rgb[i * 3 + 0] = float(sums[i * 3 + 0] * inv);
        out.rgb[i * 3 + 1] = float(sums[i * 3 + 1] * inv);
        out.rgb[i * 3 + 2] = float(sums[i * 3 + 2] * inv);
    }
    return true;
}

// A camera or pose change doesn't change the HDR pixels. Retain the last decoded
// image and re-read it when the source file changes. No native device is shared.
bool ReadEnvironment(const std::filesystem::path& path, rt::RtEnvMap& image, std::string& reason) {
    struct Cache {
        std::mutex mutex;
        std::filesystem::path path;
        std::filesystem::file_time_type modified{};
        uintmax_t size = 0;
        rt::RtEnvMap image;
    };
    static Cache cache;
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    if (error)
        return LoadRadianceHdr(path, image, reason);
    const auto modified = std::filesystem::last_write_time(absolute, error);
    if (error)
        return LoadRadianceHdr(path, image, reason);
    const auto size = std::filesystem::file_size(absolute, error);
    if (error)
        return LoadRadianceHdr(path, image, reason);
    {
        std::lock_guard lock(cache.mutex);
        if (cache.path == absolute && cache.modified == modified && cache.size == size) {
            image = cache.image;
            return true;
        }
    }
    if (!LoadRadianceHdr(absolute, image, reason))
        return false;
    std::lock_guard lock(cache.mutex);
    cache.image = image;
    cache.path = absolute;
    cache.modified = modified;
    cache.size = size;
    return true;
}

rt::RtMaterial ReferenceMaterial(const SceneDrawItem& item) {
    const auto& m = item.material;
    rt::RtMaterial out;
    const bool accessory = item.sceneObject >= 257;
    // AccessoryResource keeps the authored .x diffuse in ambient and scales
    // diffuse/specular RGB by 0.1 for MMD's fixed-function lights.
    const auto specular = [&](unsigned c) { return m.specular[c] * (accessory ? 10.f : 1.f); };
    for (unsigned c = 0; c < 3; ++c) {
        out.albedo[c] = std::clamp(accessory ? m.ambient[c] : m.diffuse[c], 0.f, 1.f);
        out.emission[c] = accessory ? std::max(0.f, m.emissive[c]) : 0.f;
    }
    out.opacity = std::clamp(m.diffuse[3], 0.f, 1.f);
    out.metallic = accessory ? std::clamp(specular(0), 0.f, 1.f) : 0.f;
    out.smoothness = std::clamp(m.shininess / 64.f, 0.f, 1.f);
    out.ior = accessory ? std::clamp(1.f + 1.8f * specular(2), 1.f, 2.8f) : 1.5f;
    // The reference .x convention packs IOR and absorption in specular G/B.
    // Stock stage decals and beam cards use alpha coverage with both at zero.
    // Test the authored alpha so animating a solid accessory cannot turn it into glass.
    if (accessory && !m.additive && m.diffuse[3] < .99f * m.objectOpacity &&
        (specular(1) > 0.f || specular(2) > 0.f)) {
        out.opacity = std::clamp(m.objectOpacity, 0.f, 1.f);
        out.transmission = out.smoothness = 1.f;
        out.metallic = 0;
        out.roughness = std::clamp(1.f - m.shininess / 128.f, 0.f, .35f);
        out.ior = std::clamp(1.f + 1.8f * specular(1), 1.f, 2.8f);
        out.extinction.fill(std::max(0.f, specular(2) * 20.f));
    }
    return out;
}

bool NextReferenceSetting(std::istream& stream, std::string& key, std::string& value) {
    std::string line;
    const auto trim = [](std::string& text) {
        const auto first = text.find_first_not_of(" \t");
        const auto last = text.find_last_not_of(" \t\r");
        if (first == std::string::npos || last == std::string::npos || last < first)
            text.clear();
        else
            text = text.substr(first, last - first + 1);
    };
    while (std::getline(stream, line)) {
        const auto comment = line.find('#');
        if (comment != std::string::npos)
            line.resize(comment);
        const auto eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        key = line.substr(0, eq);
        value = line.substr(eq + 1);
        trim(key);
        trim(value);
        return true;
    }
    return false;
}

std::filesystem::path ReferenceEnvPath(const std::filesystem::path& sidecar,
                                       const std::string& value) {
    std::filesystem::path path = value;
    return path.is_relative() ? sidecar.parent_path() / path : path;
}

// Keep the same HDR invalidation rule as ReadEnvironment, without decoding or
// copying the image. Include the sidecar bytes so material/lighting edits at
// the same path also force a full rebuild.
std::string ReferenceSettingsKey(const std::filesystem::path& sidecar) {
    if (sidecar.empty())
        return "default";
    std::ifstream file(sidecar, std::ios::binary);
    if (!file)
        return {};
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    std::string stamp = sidecar.u8string();
    stamp += '\0';
    stamp += std::to_string(text.size()) + ':' + text;
    std::istringstream stream(text);
    std::string key, value;
    while (NextReferenceSetting(stream, key, value)) {
        if (key != "rt_env_map")
            continue;
        const auto path = ReferenceEnvPath(sidecar, value);
        std::error_code error;
        const auto modified = std::filesystem::last_write_time(path, error);
        if (error)
            return {};
        const auto size = std::filesystem::file_size(path, error);
        if (error)
            return {};
        const auto ticks = static_cast<unsigned long long>(modified.time_since_epoch().count());
        stamp += ':' + std::to_string(ticks) + ':' + std::to_string(size);
    }
    return stamp;
}
} // namespace

bool ReadReferenceSettings(const std::filesystem::path& sidecar, bool useStillCamera,
                           rt::RtScene& scene, std::string& reason, unsigned* exportSamples,
                           bool* suppressPreviewFireflies) {
    float emissionScale = 0.0f;
    {
        std::ifstream stream(sidecar);
        std::string key, value;
        while (NextReferenceSetting(stream, key, value)) {
            auto parseVec = [](const std::string& text, rt::Float3& out) {
                float a = 0, b = 0, c = 0;
                char extra = 0;
                if (std::sscanf(text.c_str(), "%f,%f,%f%c", &a, &b, &c, &extra) != 3)
                    return false;
                out = {a, b, c};
                return true;
            };
            if (useStillCamera && key == "rt_camera_eye")
                parseVec(value, scene.camera.eye);
            else if (useStillCamera && key == "rt_camera_target")
                parseVec(value, scene.camera.target);
            else if (useStillCamera && key == "rt_camera_fov") {
                scene.camera.orthographicHalfHeight = 0;
                scene.camera.fovYRadians = float(std::atof(value.c_str())) * 3.14159265f / 180.0f;
            } else if (exportSamples && key == "rt_reference_samples") {
                unsigned n = 0;
                const auto end = value.data() + value.size();
                const auto parsed = std::from_chars(value.data(), end, n);
                if (parsed.ec != std::errc{} || parsed.ptr != end || n == 0 || n > 65536)
                    return reason = "invalid_rt_reference_samples", false;
                *exportSamples = n;
            } else if (suppressPreviewFireflies && key == "rt_preview_fireflies") {
                if (value != "raw" && value != "suppress")
                    return reason = "invalid_rt_preview_fireflies", false;
                *suppressPreviewFireflies = value == "suppress";
            } else if (useStillCamera && key == "rt_camera_up")
                parseVec(value, scene.camera.up);
            else if (key == "rt_emission_scale")
                emissionScale = float(std::atof(value.c_str()));
            else if (key == "rt_glass_ior") {
                char* end = nullptr;
                const float ior = std::strtof(value.c_str(), &end);
                if (end == value.c_str() || *end || !(ior >= 1.f && ior <= 3.f))
                    return reason = "invalid_rt_glass_ior", false;
                for (auto& material : scene.materials)
                    if (material.transmission > .5f)
                        material.ior = ior;
            } else if (key == "rt_glass_abbe") {
                char* end = nullptr;
                const float abbe = std::strtof(value.c_str(), &end);
                if (end == value.c_str() || *end || !std::isfinite(abbe) || abbe < 0.f)
                    return reason = "invalid_rt_glass_abbe", false;
                for (auto& material : scene.materials)
                    if (material.transmission > .5f)
                        material.abbeNumber = abbe;
            } else if (key == "rt_env_map") {
                const auto envPath = ReferenceEnvPath(sidecar, value);
                rt::RtEnvMap envMap;
                std::string envReason;
                if (ReadEnvironment(envPath, envMap, envReason)) {
                    scene.environments.push_back(std::move(envMap));
                    scene.sky.environmentTexture = int(scene.environments.size()) - 1;
                } else {
                    reason = "rt_env_map: " + envPath.u8string() + ": " + envReason;
                    return false;
                }
            } else if (key == "rt_env_intensity")
                scene.sky.intensity = float(std::atof(value.c_str()));
        }
        if (emissionScale > 0.0f)
            for (auto& material : scene.materials)
                material.emissionScale = emissionScale;
    }

    return true;
}

// Refresh the reference camera from the MMD view matrices and undo the orbit
// baked into the geometry and directional light.
static bool UpdateReferenceCamera(const SceneRenderList& list, rt::RtCamera& camera,
                                  cpu_math::Matrix& undoOrbit, std::string& reason) {
    cpu_math::Matrix cameraToWorld;
    if (!cpu_math::Inverse(list.camera.world, undoOrbit) ||
        !cpu_math::Inverse(cpu_math::Multiply(list.camera.world, list.camera.view),
                           cameraToWorld)) {
        reason = "invalid_reference_camera";
        return false;
    }
    camera.eye = cpu_math::TransformPoint({0, 0, 0}, cameraToWorld);
    camera.target = cpu_math::TransformPoint({0, 0, 1}, cameraToWorld);
    camera.up = cpu_math::TransformDirection({0, 1, 0}, cameraToWorld);
    const auto& projection = list.camera.projection;
    if (!std::isfinite(projection[5]) || projection[5] == 0) {
        reason = "invalid_reference_projection";
        return false;
    }
    const float halfHeight = 1.f / std::abs(projection[5]);
    if (projection[15] == 1.f)
        camera.orthographicHalfHeight = halfHeight;
    else
        camera.fovYRadians = 2.f * std::atan(halfHeight);
    reason.clear();
    return true;
}

static rt::Float3 ReferenceSunDirection(const SceneRenderList& list,
                                        const cpu_math::Matrix& undoOrbit) {
    const auto& direction = list.light.direction;
    return cpu_math::TransformDirection({-direction[0], -direction[1], -direction[2]}, undoOrbit);
}

bool BuildReferenceScene(const SceneRenderList& list, const ray::RayConfig& config,
                         rt::RtScene& out, std::string& reason) {
    rt::RtScene scene;
    // MMD folds its orbit/pivot into every object's world transform. Remove it
    // from geometry so the environment stays fixed in PMM world coordinates.
    cpu_math::Matrix undoOrbit;
    if (!UpdateReferenceCamera(list, scene.camera, undoOrbit, reason))
        return false;
    scene.sky.zenith = config.skyZenithColor;
    scene.sky.horizon = config.skyHorizonColor;
    scene.sky.ground = config.skyGroundColor;
    scene.sky.intensity = config.iblIntensity;
    scene.sky.sunIntensity = list.light.enabled ? config.sunIntensity : 0.f;
    for (int c = 0; c < 3; ++c)
        scene.sky.sunColor[c] = config.sunColor[c] * list.light.color[c];
    scene.sky.sunDirection = ReferenceSunDirection(list, undoOrbit);
    for (const auto& light : config.lights) {
        if (!light.enabled || light.type != ray::RayLightType::Spot || light.intensity <= 0.f)
            continue;
        rt::RtScene::SpotLight spot;
        if (!cpu_math::Normalize(light.worldDirection, spot.direction))
            continue;
        spot.position = light.worldPosition;
        for (int c = 0; c < 3; ++c)
            spot.intensity[c] = light.color[c] * light.intensity;
        spot.outerConeCos = std::clamp(light.outerConeCos, -1.f, 1.f);
        spot.innerConeCos = std::clamp(light.innerConeCos, spot.outerConeCos, 1.f);
        spot.range = light.range;
        spot.castShadow = light.castShadow;
        scene.spotLights.push_back(spot);
    }
    std::unordered_map<const rhi::ModelReplayResource*, int> textures;
    for (const auto& item : list.draws) {
        if (!item.indexCount || item.material.diffuse[3] <= 0)
            continue;
        if (!item.vertices || !item.indices || item.indexCount % 3) {
            reason = "invalid_reference_geometry";
            return false;
        }
        auto material = ReferenceMaterial(item);
        if (item.sceneObject > 0 && item.sceneObject < 257 && !config.materialOverrides.empty()) {
            const auto& overrides = config.materialOverrides;
            auto it = overrides.find(std::to_string(item.sceneSubset));
            if (it == overrides.end())
                it = overrides.find("*");
            if (it != overrides.end() && it->second.shadingModel == ray::RayShadingModel::Glass) {
                const auto& glass = it->second;
                material.albedo = glass.albedo.value_or(rt::Float3{1.f, 1.f, 1.f});
                material.transmission = material.smoothness = 1.f;
                material.roughness = std::clamp(1.f - glass.smoothness.value_or(1.f), 0.f, 1.f);
                material.extinction.fill(.8f);
            }
        }
        if (const auto& tex = item.material.baseTexture; tex && !tex->texture.levels.empty()) {
            auto [it, inserted] = textures.emplace(tex.get(), int(scene.textures.size()));
            if (inserted) {
                const auto& l = tex->texture.levels.front();
                scene.textures.push_back({l.width, l.height, l.pixels});
            }
            material.texture = it->second;
        }
        const auto matIndex = std::uint32_t(scene.materials.size());
        scene.materials.push_back(material);
        const auto w = cpu_math::Multiply(item.world, undoOrbit);
        cpu_math::Matrix inverse;
        const auto normalMatrix = cpu_math::Inverse(w, inverse) ? cpu_math::Transpose(inverse) : w;
        const auto stride = 32u + 16u * rhi::AdditionalVertexUvs(item.vertexLayout);
        const auto element = item.indices->indexFormat == rhi::IndexFormat::UInt32 ? 4u : 2u;
        if (std::uint64_t(item.firstIndex) + item.indexCount >
            item.indices->bytes.size() / element) {
            reason = "invalid_reference_index_range";
            return false;
        }
        for (unsigned i = 0; i < item.indexCount; i += 3) {
            rt::RtTriangle tri;
            tri.material = matIndex;
            for (unsigned k = 0; k < 3; ++k) {
                std::uint32_t idx = 0;
                const auto* index =
                    item.indices->bytes.data() + (std::size_t(item.firstIndex) + i + k) * element;
                if (element == 2) {
                    std::uint16_t small;
                    std::memcpy(&small, index, 2);
                    idx = small;
                } else
                    std::memcpy(&idx, index, 4);
                if (idx >= item.vertices->bytes.size() / stride) {
                    reason = "invalid_reference_vertex_index";
                    return false;
                }
                float vert[8];
                std::memcpy(vert, item.vertices->bytes.data() + std::size_t(idx) * stride,
                            sizeof(vert));
                tri.position[k] = cpu_math::TransformPoint({vert[0], vert[1], vert[2]}, w);
                tri.normal[k] =
                    cpu_math::TransformDirection({vert[3], vert[4], vert[5]}, normalMatrix);
                tri.uv[k] = {vert[6], vert[7]};
            }
            scene.triangles.push_back(tri);
        }
    }
    out = std::move(scene);
    reason.clear();
    return true;
}

bool CanUseDefaultReferenceSky(const SceneDisplayOptions& display,
                               const std::filesystem::path& project) {
    const char* explicitConfig = std::getenv("MDS_RAY_CONFIG");
    const char* scheme3 = std::getenv("MDS_RT_SCHEME3_PREVIEW");
    if (ray::ResolveSceneRenderPath(display) != SceneRenderPath::RayTracingGpu ||
        !display.rayConfigPath.empty() || (explicitConfig && *explicitConfig) ||
        std::getenv("MDS_SCHEME3_CLAMP") || std::getenv("MDS_SCHEME3_FORCE_CLAMP") ||
        (scheme3 && std::string_view(scheme3) == "0"))
        return false;

    // Check presence, not successful parsing: a malformed/unreadable sidecar
    // belongs to the normal path too. Cover both TraceSceneFrame's explicit
    // replacement spelling and all LoadRayConfigForScene fallback locations.
    const auto absent = [](const std::filesystem::path& path) {
        std::error_code ec;
        return !std::filesystem::exists(path, ec) && !ec;
    };
    if (!project.empty()) {
        auto replaced = project;
        auto appended = project;
        if (!absent(replaced.replace_extension(".ray.txt")) || !absent(appended += ".ray.txt") ||
            (project.has_parent_path() && !absent(project.parent_path() / "ray.txt")))
            return false;
    }
    return absent("ray.txt");
}

// Both preview paths publish viewport-sized RGBA8. Use the same nearest
// sampling as the reference film, without redoing any work on duplicated rows.
static bool ScaleReferenceFilm(std::vector<std::uint8_t>& rgba, unsigned w, unsigned h,
                               unsigned fullWidth, unsigned fullHeight) {
    if (rgba.size() != std::size_t(w) * h * 4)
        return false;
    if (w == fullWidth && h == fullHeight)
        return true;
    std::vector<std::uint8_t> scaled(std::size_t(fullWidth) * fullHeight * 4);
    std::vector<unsigned> sourceX(fullWidth);
    for (unsigned x = 0; x < fullWidth; ++x)
        sourceX[x] = unsigned(std::uint64_t(x) * w / fullWidth);
    const auto pitch = std::size_t(fullWidth) * 4;
    unsigned previous = h;
    for (unsigned y = 0; y < fullHeight; ++y) {
        const auto sy = unsigned(std::uint64_t(y) * h / fullHeight);
        auto* row = scaled.data() + pitch * y;
        if (sy == previous) {
            std::memcpy(row, row - pitch, pitch);
        } else {
            const auto* src = rgba.data() + std::size_t(sy) * w * 4;
            for (unsigned x = 0; x < fullWidth; ++x)
                std::memcpy(row + std::size_t(x) * 4, src + std::size_t(sourceX[x]) * 4, 4);
        }
        previous = sy;
    }
    rgba.swap(scaled);
    return true;
}

static bool PublishReferenceFrame(const SceneRenderList& list, unsigned width, unsigned height,
                                  std::string engine, rhi::FrameCopy copy,
                                  std::vector<std::uint8_t> rgba, rhi::RenderFrame& out,
                                  std::string& reason) {
    rhi::RenderFrame frame;
    frame.source = list.source;
    frame.finalColor = 1;
    rhi::FrameTarget target;
    target.id = 1;
    target.description = {width, height, rhi::TextureFormat::Rgba8,
                          rhi::TextureAccess::ColorAttachment | rhi::TextureAccess::CopySource |
                              rhi::TextureAccess::Sampled};
    frame.targets.push_back(target);
    if (!copy.shared && !copy.resident) {
        static std::atomic<std::uint64_t> version{1};
        rhi::ModelReplayResource upload;
        upload.key = {0x9100000000000001ull, version.fetch_add(1, std::memory_order_relaxed)};
        upload.kind = rhi::ReplayResourceKind::Texture;
        rhi::RgbaImage image;
        image.width = width;
        image.height = height;
        image.pixels = std::move(rgba);
        image.pixels.Seal();
        upload.texture.levels.push_back(std::move(image));
        copy.source = upload.key;
        frame.resources.push_back(std::move(upload));
    }
    rhi::FramePass pass;
    pass.name = std::move(engine);
    copy.destination = frame.finalColor;
    pass.copy = std::move(copy);
    frame.passes.push_back(std::move(pass));
    const auto valid = rhi::ValidateRenderFrame(frame);
    if (!valid) {
        reason = valid.reason;
        return false;
    }
    out = std::move(frame);
    reason.clear();
    return true;
}

bool TryBuildEmptyReferencePreview(const SceneRenderList& list, const SceneDisplayOptions& display,
                                   const std::filesystem::path& project, rhi::RenderFrame& out,
                                   unsigned previewWidth, unsigned previewHeight) {
    const auto width = list.camera.width, height = list.camera.height;
    if (!list.draws.empty() || !list.groundGrid.lineDraws.empty() ||
        !list.groundGrid.resources.empty() || !width || !height || width > 16384 ||
        height > 16384 || (!previewWidth != !previewHeight) || previewWidth > 16384 ||
        previewHeight > 16384 || !CanUseDefaultReferenceSky(display, project))
        return false;
    const ray::RayConfig config;
    rt::RtScene scene;
    std::string reason;
    if (!BuildReferenceScene(list, config, scene, reason))
        return false;
    // Empty scenes need no BVH, shader compilation, denoising or progressive
    // film. Bound the transcendental work on the input grid, not the size of
    // the output copy. Orthographic primary rays all have the same direction.
    const unsigned filmW = previewWidth ? previewWidth : width;
    const unsigned filmH = previewHeight ? previewHeight : height;
    const auto divisor = (std::max)({384u, filmW, filmH});
    const bool ortho = scene.camera.orthographicHalfHeight > 0.f;
    const unsigned w = ortho ? 1u : (std::max)(1u, filmW * 384u / divisor);
    const unsigned h = ortho ? 1u : (std::max)(1u, filmH * 384u / divisor);
    std::vector<std::uint8_t> rgba;
    rt::RenderProceduralSky(scene.camera, scene.sky, w, h, float(filmW) / float(filmH),
                            config.exposure, rgba);
    return ScaleReferenceFilm(rgba, w, h, width, height) &&
           PublishReferenceFrame(list, width, height, "RayTracing (analytic sky)", {},
                                 std::move(rgba), out, reason);
}

static bool TraceSceneFrameImpl(const SceneRenderList& list, const SceneDisplayOptions& display,
                                const std::filesystem::path& project, ReferenceQuality quality,
                                rhi::RenderFrame& result, std::string& reason,
                                const rhi::BackendOptions& backend, bool transparent,
                                const std::atomic_bool* cancelled, rt::ReferencePreview* preview,
                                bool restart, bool cameraOnly,
                                const std::function<bool(std::function<bool()>)>& submitGpu,
                                const std::shared_ptr<rt::ReferencePreview>& residentOwner,
                                const rt::ResidentPreviewDispatch& dispatchResident,
                                unsigned previewWidth, unsigned previewHeight) {
    reason.clear();
    if (preview)
        preview->rebuiltScene = false;
    rt::RtRenderOptions opts;
    const unsigned fullWidth = list.camera.width;
    const unsigned fullHeight = list.camera.height;
    unsigned traceWidth = fullWidth;
    unsigned traceHeight = fullHeight;
    // The interactive host traces at the document's output size (renderWidth/
    // renderHeight) and scales the finished film to the viewport. Tools and
    // tests that do not pass that size keep the bounded viewport-derived
    // preview; exports always render at their requested resolution.
    const bool documentPreview =
        quality == ReferenceQuality::Preview && previewWidth && previewHeight;
    if (documentPreview) {
        traceWidth = previewWidth;
        traceHeight = previewHeight;
    }
    unsigned previewEdge = 640;
    unsigned previewSamples = 4;
#ifdef __ANDROID__
    previewEdge = 320;
    previewSamples = 1;
#endif
    const auto envUnsigned = [](const char* name, unsigned fallback, unsigned low, unsigned high) {
        const char* value = std::getenv(name);
        if (!value || !*value)
            return fallback;
        char* end = nullptr;
        const auto parsed = std::strtoul(value, &end, 10);
        if (!end || *end || parsed < low || parsed > high)
            return fallback;
        return unsigned(parsed);
    };
    const char* previewEdgeValue = std::getenv("MDS_RT_PREVIEW_EDGE");
    const bool explicitPreviewEdge = previewEdgeValue && *previewEdgeValue;
    previewEdge = envUnsigned("MDS_RT_PREVIEW_EDGE", previewEdge, 160, 4096);
    previewSamples = envUnsigned("MDS_RT_PREVIEW_SAMPLES", previewSamples, 1, 64);
    // An explicit preview edge still works as a tuning override for the
    // document-sized film; without it the output size is not capped.
    if (quality == ReferenceQuality::Preview && (!documentPreview || explicitPreviewEdge) &&
        (std::max(traceWidth, traceHeight) > previewEdge)) {
        const double scale = double(previewEdge) / double((std::max)(traceWidth, traceHeight));
        traceWidth = (std::max)(1u, unsigned(double(traceWidth) * scale));
        traceHeight = (std::max)(1u, unsigned(double(traceHeight) * scale));
    }
    opts.width = traceWidth;
    opts.height = traceHeight;
    std::vector<std::uint8_t> rgba;
    std::string engine = "RayTracing";
    const bool gpu = ray::ResolveSceneRenderPath(display) == SceneRenderPath::RayTracingGpu;
    if (cancelled && cancelled->load()) {
        reason = "reference-render-cancelled";
        return false;
    }
    // Scheme 3 is the default, except for features it cannot render (e.g. spot
    // lights or dispersion). MDS_RT_SCHEME3_PREVIEW=0 selects the legacy worker.
    const char* scheme3Env = std::getenv("MDS_RT_SCHEME3_PREVIEW");
    const bool scheme3Enabled = !scheme3Env || std::string_view(scheme3Env) != "0";
    const auto cancelledNow = [&] {
        if (!cancelled || !cancelled->load())
            return false;
        reason = "reference-render-cancelled";
        return true;
    };
    const auto sharcDispatchFailed = [&] {
        if (reason.rfind("scheme3_preview_sharc_dispatch_failed:", 0) != 0)
            return false;
        if (preview)
            preview->samples = 0;
        return true;
    };
    const auto onGpu = [&](auto&& dispatch) {
        return submitGpu ? submitGpu(dispatch) : dispatch();
    };
    const auto publishScheme3 = [&] {
        preview->sharedFrame.reset();
        preview->gpu.reset();
        preview->samples = preview->scheme3.samples;
        return true;
    };
    rt::ResidentScheme3Preview::Result resident;
    bool legacyTemporal = false;
    const auto legacyOptions = [&] {
        auto legacy = opts;
        if (!legacyTemporal)
            legacy.previewHistoryMax = 0;
        return legacy;
    };
    const auto tryResident = [&](const rt::RtScene* scene, const rt::RtCamera* camera,
                                 const rt::Float3* sun) {
        if (!scheme3Enabled || !dispatchResident || !residentOwner || cancelledNow())
            return false;
        if (!dispatchResident([&](rt::ResidentScheme3Preview& devicePreview) {
                return devicePreview.Advance(residentOwner, scene, camera, sun, opts, backend,
                                             fullWidth, fullHeight, resident, engine, reason,
                                             cancelled);
            })) {
            if (!cancelledNow() && !sharcDispatchFailed())
                reason.clear();
            return false;
        }
        preview->scheme3 = {};
        preview->gpu.reset();
        preview->sharedFrame.reset();
        preview->samples = resident.samples;
        return true;
    };
    auto advance = [&](rt::RtScene* scene) {
        if (!gpu) {
            preview->scheme3 = {};
            preview->gpu.reset();
            preview->sharedFrame.reset();
            return rt::AdvanceCpuPreview(*preview, scene, opts, rgba, reason, cancelled);
        }
        if (dispatchResident && preview &&
            (scene ? rt::CanRenderWithScheme3(*scene)
                   : !preview->gpu && !preview->scheme3.samples) &&
            tryResident(scene, nullptr, nullptr))
            return true;
        if (cancelledNow() || sharcDispatchFailed())
            return false;
        return onGpu([&] {
            if (!preview) {
                if (scheme3Enabled && rt::CanRenderWithScheme3(*scene) &&
                    rt::RenderRtSceneScheme3(*scene, opts, backend, rgba, engine, reason,
                                             cancelled))
                    return true;
                if (cancelledNow())
                    return false;
                reason.clear();
                return rt::RenderRtSceneGpu(*scene, opts, backend, rgba, engine, reason, cancelled);
            }
            if (scheme3Enabled &&
                (scene ? rt::CanRenderWithScheme3(*scene) : preview->scheme3.samples != 0) &&
                rt::AdvanceScheme3Preview(preview->scheme3, scene, opts, backend, rgba, engine,
                                          reason, cancelled, scene != nullptr))
                return publishScheme3();
            if (cancelledNow() || sharcDispatchFailed() || (!scene && !preview->gpu))
                return false;
            preview->scheme3 = {};
            reason.clear();
            return rt::AdvanceGpuPreview(*preview, scene, legacyOptions(), backend, rgba, engine,
                                         reason, cancelled);
        });
    };
    // A camera move starts a new film for that view. Interactive SVGF display
    // history is separate and can survive the move when the scene is unchanged.
    const bool canContinue = preview && !restart && !cameraOnly && preview->samples != 0 &&
                             preview->frameOptions.width == traceWidth &&
                             preview->frameOptions.height == traceHeight &&
                             preview->frameOptions.transparentBackground == transparent;
    bool continued = false;
    if (canContinue) {
        // Keep the batch size, exposure and preview filters that started this film.
        const auto initial = opts;
        opts = preview->frameOptions;
        legacyTemporal = preview->frameLegacyTemporal;
        continued = advance(nullptr);
        if (!continued)
            opts = initial;
    }
    if (!continued) {
        if (cancelledNow() || sharcDispatchFailed())
            return false;
        ray::RayConfig config;
        // The viewport sets allowTemporalDenoise for asynchronous non-capture
        // jobs; the user's SVGF configuration is applied separately below.
        const bool interactiveGpuPreview = preview && preview->allowTemporalDenoise && gpu &&
                                           !transparent && quality == ReferenceQuality::Preview;
        std::filesystem::path sidecar;
        auto explicitPath = display.rayConfigPath;
        if (explicitPath.empty())
            if (auto env = std::getenv("MDS_RAY_CONFIG"))
                explicitPath = env;
        if (!explicitPath.empty()) {
            sidecar = std::filesystem::u8path(explicitPath);
            if (!ray::LoadRayConfigFile(sidecar, config, &reason))
                return false;
        } else {
            auto local = project;
            if (!local.empty())
                local.replace_extension(".ray.txt");
            if (!local.empty() && std::filesystem::is_regular_file(local)) {
                sidecar = local;
                if (!ray::LoadRayConfigFile(local, config, &reason))
                    return false;
            } else
                ray::LoadRayConfigForScene(project, config, &sidecar);
        }
        unsigned samples = quality == ReferenceQuality::Preview ? previewSamples : 64;
        opts.samples = samples;
        opts.transparentBackground = transparent;
        opts.exposure = config.exposure;
        opts.previewDenoise =
            quality == ReferenceQuality::Preview && !std::getenv("MDS_SCHEME3_NO_DENOISE");
        const char* sharcEnv = std::getenv("MDS_SCHEME3_SHARC");
        opts.previewSharc = interactiveGpuPreview && sharcEnv && std::string_view(sharcEnv) == "1";
        legacyTemporal = interactiveGpuPreview && config.svgfEnabled;
        const bool scheme3Temporal = interactiveGpuPreview && scheme3Enabled &&
                                     opts.previewDenoise &&
                                     (!config.svgfEnabledSpecified || config.svgfEnabled);
        if (scheme3Temporal || legacyTemporal) {
            opts.previewHistoryMax = config.svgfHistoryMax;
            opts.previewDepthRel = config.svgfDepthRel;
            opts.previewNormalDot = config.svgfNormalDot;
            opts.previewAlphaMin = config.svgfAlphaMin;
        }
        const auto settingsKey = preview && gpu ? ReferenceSettingsKey(sidecar) : std::string{};
        bool advanced = false;
        if (cameraOnly && preview && gpu && !settingsKey.empty() &&
            preview->settingsKey == settingsKey) {
            rt::RtCamera camera;
            cpu_math::Matrix undoOrbit;
            if (!UpdateReferenceCamera(list, camera, undoOrbit, reason))
                return false;
            const auto sun = ReferenceSunDirection(list, undoOrbit);
            if (!preview->gpu && !preview->scheme3.samples && tryResident(nullptr, &camera, &sun)) {
                advanced = true;
            } else if (sharcDispatchFailed()) {
                return false;
            } else if (scheme3Enabled && preview->scheme3.samples) {
                advanced = onGpu([&] {
                    return rt::AdvanceScheme3PreviewCamera(preview->scheme3, camera, sun, opts,
                                                           backend, rgba, engine, reason,
                                                           cancelled) &&
                           publishScheme3();
                });
            } else if (rt::CanAdvanceGpuPreviewCamera(*preview)) {
                rt::RtScene cameraScene;
                cameraScene.camera = camera;
                cameraScene.sky.sunDirection = sun;
                advanced = onGpu([&] {
                    return rt::AdvanceGpuPreview(*preview, &cameraScene, legacyOptions(), backend,
                                                 rgba, engine, reason, cancelled, true);
                });
                if (!advanced && reason != "reference-camera-scene-missing")
                    return false;
            }
        }
        if (!advanced) {
            if (cancelledNow() || sharcDispatchFailed())
                return false;
            if (preview) {
                preview->settingsKey.clear();
                preview->samples = 0;
            }
            rt::RtScene scene;
            if (!BuildReferenceScene(list, config, scene, reason) ||
                !ReadReferenceSettings(sidecar, false, scene, reason,
                                       quality == ReferenceQuality::Export ? &samples : nullptr,
                                       preview && quality == ReferenceQuality::Preview
                                           ? &opts.suppressPreviewFireflies
                                           : nullptr))
                return false;
            opts.samples = samples;
            if (preview || gpu) {
                advanced = advance(&scene);
            } else {
                advanced = rt::RenderRtScene(scene, opts, rgba, reason, {}, cancelled);
            }
            if (advanced && preview) {
                preview->settingsKey = settingsKey;
                preview->rebuiltScene = true;
            }
        }
        if (!advanced)
            return false;
        if (preview) {
            preview->frameOptions = opts; // Cache trace size, not the upscaled viewport size.
            preview->frameLegacyTemporal = legacyTemporal;
        }
    }
    if (cancelledNow())
        return false;
    rhi::FrameCopy copy{};
    if (resident.image) {
        copy.resident = std::move(resident.image);
    } else {
        if ((traceWidth != fullWidth || traceHeight != fullHeight) &&
            !ScaleReferenceFilm(rgba, traceWidth, traceHeight, fullWidth, fullHeight)) {
            reason = "reference-preview-resolution-mismatch";
            return false;
        }
        if (gpu && preview && preview->sharedFrame)
            copy.shared = std::move(preview->sharedFrame);
    }
    return PublishReferenceFrame(list, fullWidth, fullHeight, std::move(engine), std::move(copy),
                                 std::move(rgba), result, reason);
}
bool TraceSceneFrameResident(const SceneRenderList& list, const SceneDisplayOptions& display,
                             const std::filesystem::path& project, rhi::RenderFrame& result,
                             std::string& reason, const rhi::BackendOptions& backend,
                             const std::atomic_bool* cancelled,
                             const std::shared_ptr<rt::ReferencePreview>& owner, bool restart,
                             bool cameraOnly, const rt::ResidentPreviewDispatch& dispatch,
                             unsigned previewWidth, unsigned previewHeight) {
    return TraceSceneFrameImpl(list, display, project, ReferenceQuality::Preview, result, reason,
                               backend, false, cancelled, owner.get(), restart, cameraOnly, {},
                               owner, dispatch, previewWidth, previewHeight);
}

bool TraceSceneFrame(const SceneRenderList& list, const SceneDisplayOptions& display,
                     const std::filesystem::path& project, ReferenceQuality quality,
                     rhi::RenderFrame& result, std::string& reason,
                     const rhi::BackendOptions& backend, bool transparent,
                     const std::atomic_bool* cancelled, rt::ReferencePreview* preview, bool restart,
                     bool cameraOnly, const std::function<bool(std::function<bool()>)>& submitGpu,
                     unsigned previewWidth, unsigned previewHeight) {
    return TraceSceneFrameImpl(list, display, project, quality, result, reason, backend,
                               transparent, cancelled, preview, restart, cameraOnly, submitGpu, {},
                               {}, previewWidth, previewHeight);
}

bool TraceSceneFrame(const SceneRenderList& list, const SceneDisplayOptions& display,
                     const std::filesystem::path& project, ReferenceQuality quality,
                     rhi::RenderFrame& result, std::string& reason, bool transparent,
                     const std::atomic_bool* cancelled) {
    rhi::BackendOptions backend;
    backend.backend = rhi::DefaultBackend();
    return TraceSceneFrame(list, display, project, quality, result, reason, backend, transparent,
                           cancelled);
}
} // namespace mikudancestudio::render
