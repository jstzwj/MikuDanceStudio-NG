#include "mikudancestudio/cpu_math.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <charconv>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>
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
} // namespace

bool ReadReferenceSettings(const std::filesystem::path& sidecar, bool useStillCamera,
                           rt::RtScene& scene, std::string& reason, unsigned* exportSamples,
                           bool* suppressPreviewFireflies) {
    float emissionScale = 0.0f;
    {
        std::ifstream stream(sidecar);
        std::string line;
        while (std::getline(stream, line)) {
            const auto comment = line.find('#');
            if (comment != std::string::npos)
                line.resize(comment);
            const auto eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            auto key = line.substr(0, eq);
            auto value = line.substr(eq + 1);
            auto trim = [](std::string& text) {
                while (!text.empty() &&
                       (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
                    text.pop_back();
                std::size_t start = 0;
                while (start < text.size() && (text[start] == ' ' || text[start] == '\t'))
                    ++start;
                text = text.substr(start);
            };
            trim(key);
            trim(value);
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
                std::filesystem::path envPath = value;
                if (envPath.is_relative())
                    envPath = sidecar.parent_path() / envPath;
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

// Refresh the reference camera from the MMD view matrices. Geometry-only
// callers pass undoOrbit to keep the environment fixed in PMM world space; a
// camera-only preview update leaves the cached triangles and sky untouched.
bool UpdateReferenceCamera(const SceneRenderList& list, rt::RtScene& scene,
                           cpu_math::Matrix* undoOrbit, std::string& reason) {
    cpu_math::Matrix orbit, cameraToWorld;
    if (!cpu_math::Inverse(list.camera.world, orbit) ||
        !cpu_math::Inverse(cpu_math::Multiply(list.camera.world, list.camera.view),
                           cameraToWorld)) {
        reason = "invalid_reference_camera";
        return false;
    }
    if (undoOrbit)
        *undoOrbit = orbit;
    scene.camera.eye = cpu_math::TransformPoint({0, 0, 0}, cameraToWorld);
    scene.camera.target = cpu_math::TransformPoint({0, 0, 1}, cameraToWorld);
    scene.camera.up = cpu_math::TransformDirection({0, 1, 0}, cameraToWorld);
    const auto& projection = list.camera.projection;
    if (!std::isfinite(projection[5]) || projection[5] == 0) {
        reason = "invalid_reference_projection";
        return false;
    }
    const float halfHeight = 1.f / std::abs(projection[5]);
    if (projection[15] == 1.f)
        scene.camera.orthographicHalfHeight = halfHeight;
    else
        scene.camera.fovYRadians = 2.f * std::atan(halfHeight);
    reason.clear();
    return true;
}

bool BuildReferenceScene(const SceneRenderList& list, const ray::RayConfig& config,
                         rt::RtScene& out, std::string& reason) {
    rt::RtScene scene;
    // MMD folds its orbit/pivot into every object's world transform. Remove it
    // from geometry so the environment stays fixed in PMM world coordinates.
    cpu_math::Matrix undoOrbit;
    if (!UpdateReferenceCamera(list, scene, &undoOrbit, reason))
        return false;
    scene.sky.zenith = config.skyZenithColor;
    scene.sky.horizon = config.skyHorizonColor;
    scene.sky.ground = config.skyGroundColor;
    scene.sky.intensity = config.iblIntensity;
    scene.sky.sunIntensity = list.light.enabled ? config.sunIntensity : 0.f;
    for (int c = 0; c < 3; ++c) {
        scene.sky.sunDirection[c] = -list.light.direction[c];
        scene.sky.sunColor[c] = config.sunColor[c] * list.light.color[c];
    }
    scene.sky.sunDirection = cpu_math::TransformDirection(scene.sky.sunDirection, undoOrbit);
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

bool TraceSceneFrame(const SceneRenderList& list, const SceneDisplayOptions& display,
                     const std::filesystem::path& project, ReferenceQuality quality,
                     rhi::RenderFrame& result, std::string& reason,
                     const rhi::BackendOptions& backend, bool transparent,
                     const std::atomic_bool* cancelled, rt::ReferencePreview* preview, bool restart,
                     bool cameraOnly, const std::function<bool(std::function<bool()>)>& submitGpu) {
    rt::RtRenderOptions opts;
    const unsigned fullWidth = list.camera.width;
    const unsigned fullHeight = list.camera.height;
    unsigned traceWidth = fullWidth;
    unsigned traceHeight = fullHeight;
    // Phone-class CPUs/GPUs cannot trace a full tablet/phone viewport at the
    // desktop preview sample count before the viewport appears frozen. The
    // interactive preview is deliberately bounded and can be tuned from the
    // command line; exports keep the requested resolution and sample count.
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
    previewEdge = envUnsigned("MDS_RT_PREVIEW_EDGE", previewEdge, 160, 4096);
    previewSamples = envUnsigned("MDS_RT_PREVIEW_SAMPLES", previewSamples, 1, 64);
    if (quality == ReferenceQuality::Preview && (std::max(fullWidth, fullHeight) > previewEdge)) {
        const double scale = double(previewEdge) / double((std::max)(fullWidth, fullHeight));
        traceWidth = (std::max)(1u, unsigned(double(fullWidth) * scale));
        traceHeight = (std::max)(1u, unsigned(double(fullHeight) * scale));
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
    auto advance = [&](rt::RtScene* scene, bool camera = false) {
        if (!gpu)
            return rt::AdvanceCpuPreview(*preview, scene, opts, rgba, reason, cancelled);
        auto dispatch = [&] {
            // Scheme 3 is the default; scenes with features it does not
            // implement yet (spot lights, dispersion, ...) fall back to the
            // scheme-2 worker. MDS_RT_SCHEME3_PREVIEW=0 keeps the legacy path
            // available for comparisons and as an escape hatch.
            const char* scheme3Env = std::getenv("MDS_RT_SCHEME3_PREVIEW");
            // Scheme 3 is the default ray tracer. The software-adapter and
            // empty-traversal safeguards in the bridge keep it correct, and the
            // legacy worker stays as the fallback for scenes it rejects. Opt out
            // with MDS_RT_SCHEME3_PREVIEW=0.
            const bool scheme3Enabled = !scheme3Env || std::string(scheme3Env) != "0";
            // A camera-only update carries no triangles and belongs to the legacy worker.
            if (scheme3Enabled && !camera) {
                if (!preview) {
                    if (scene && rt::CanRenderWithScheme3(*scene)) {
                        std::string engine3;
                        if (rt::RenderRtSceneScheme3(*scene, opts, backend, rgba, engine3, reason,
                                                     cancelled)) {
                            engine = engine3;
                            return true;
                        }
                        reason.clear();
                    }
                } else if (scene && rt::CanRenderWithScheme3(*scene)) {
                    if (rt::AdvanceScheme3Preview(preview->scheme3, scene, opts, backend, rgba,
                                                  engine, reason, cancelled, restart)) {
                        preview->samples = preview->scheme3.samples;
                        return true;
                    }
                    reason.clear();
                } else if (!scene && preview->scheme3.state && preview->scheme3.samples) {
                    if (rt::AdvanceScheme3Preview(preview->scheme3, nullptr, opts, backend, rgba,
                                                  engine, reason, cancelled, false)) {
                        preview->samples = preview->scheme3.samples;
                        return true;
                    }
                    reason.clear();
                }
            }
            if (!preview)
                return rt::RenderRtSceneGpu(*scene, opts, backend, rgba, engine, reason, cancelled);
            // A legacy film must not resume a previous scene's scheme-3 history.
            preview->scheme3.samples = 0;
            return rt::AdvanceGpuPreview(*preview, scene, opts, backend, rgba, engine, reason,
                                         cancelled, camera);
        };
        return submitGpu ? submitGpu(dispatch) : dispatch();
    };
    // A motion frame does not count toward the stationary integral. Rebuild
    // the full transport catalogue on the first refinement after movement.
    if (preview && !restart && preview->samples != 0 && preview->frameOptions.width == traceWidth &&
        preview->frameOptions.height == traceHeight &&
        preview->frameOptions.transparentBackground == transparent) {
        // No scene or sidecar is loaded on a refinement. Keep the batch size,
        // exposure and preview filters that started this film.
        opts = preview->frameOptions;
        if (!advance(nullptr))
            return false;
    } else {
        ray::RayConfig config;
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
        opts.previewDenoise =
            quality == ReferenceQuality::Preview && !std::getenv("MDS_SCHEME3_NO_DENOISE");
        if (preview && restart && gpu && !transparent && quality == ReferenceQuality::Preview &&
            config.svgfEnabled) {
            opts.previewHistoryMax = config.svgfHistoryMax;
            opts.previewDepthRel = config.svgfDepthRel;
            opts.previewNormalDot = config.svgfNormalDot;
            opts.previewAlphaMin = config.svgfAlphaMin;
        }
        bool advanced = false;
        if (cameraOnly && preview && gpu && rt::CanAdvanceGpuPreviewCamera(*preview)) {
            // Only the view matrices changed. Reuse the packed scene, its BVH
            // and all textures; rewrite the camera rows and restart at sample 0.
            rt::RtScene cameraScene;
            cpu_math::Matrix undoOrbit;
            if (!UpdateReferenceCamera(list, cameraScene, &undoOrbit, reason))
                return false;
            // The camera world also rotates the reference sun; the cached rows
            // keep its intensity/colour, only the direction is refreshed below.
            for (int c = 0; c < 3; ++c)
                cameraScene.sky.sunDirection[c] = -list.light.direction[c];
            cameraScene.sky.sunDirection =
                cpu_math::TransformDirection(cameraScene.sky.sunDirection, undoOrbit);
            opts.samples = samples;
            opts.transparentBackground = transparent;
            opts.exposure = config.exposure;
            advanced = advance(&cameraScene, true);
            if (!advanced && reason != "reference-camera-scene-missing")
                return false;
        }
        if (!advanced) {
            rt::RtScene scene;
            if (!BuildReferenceScene(list, config, scene, reason) ||
                !ReadReferenceSettings(sidecar, false, scene, reason,
                                       quality == ReferenceQuality::Export ? &samples : nullptr,
                                       preview && quality == ReferenceQuality::Preview
                                           ? &opts.suppressPreviewFireflies
                                           : nullptr))
                return false;
            opts.samples = samples;
            opts.transparentBackground = transparent;
            opts.exposure = config.exposure;
            if (preview || gpu) {
                advanced = advance(&scene);
            } else {
                advanced = rt::RenderRtScene(scene, opts, rgba, reason, {}, cancelled);
            }
        }
        if (!advanced)
            return false;
        if (preview)
            preview->frameOptions = opts; // Cache trace size, not the upscaled viewport size.
    }
    if (traceWidth != fullWidth || traceHeight != fullHeight) {
        if (rgba.size() != std::size_t(traceWidth) * traceHeight * 4) {
            reason = "reference-preview-resolution-mismatch";
            return false;
        }
        // Nearest-neighbour is intentional for the interactive film: the
        // denoiser and progressive accumulation still operate at trace size.
        std::vector<std::uint8_t> scaled(std::size_t(fullWidth) * fullHeight * 4);
        for (unsigned y = 0; y < fullHeight; ++y) {
            const unsigned sy = (std::min)(traceHeight - 1, unsigned(y * traceHeight / fullHeight));
            for (unsigned x = 0; x < fullWidth; ++x) {
                const unsigned sx =
                    (std::min)(traceWidth - 1, unsigned(x * traceWidth / fullWidth));
                const auto* src = &rgba[(std::size_t(sy) * traceWidth + sx) * 4];
                auto* dst = &scaled[(std::size_t(y) * fullWidth + x) * 4];
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
                dst[3] = src[3];
            }
        }
        rgba.swap(scaled);
        opts.width = fullWidth;
        opts.height = fullHeight;
    }
    rhi::RenderFrame frame;
    frame.source = list.source;
    frame.finalColor = 1;
    rhi::FrameTarget target;
    target.id = 1;
    target.description = {opts.width, opts.height, rhi::TextureFormat::Rgba8,
                          rhi::TextureAccess::ColorAttachment | rhi::TextureAccess::CopySource |
                              rhi::TextureAccess::Sampled};
    frame.targets.push_back(target);
    rhi::FramePass pass;
    pass.name = std::move(engine);
    if (gpu && preview && preview->sharedFrame) {
        pass.copy = rhi::FrameCopy{{}, 1, std::move(preview->sharedFrame)};
    } else {
        static std::atomic<std::uint64_t> version{1};
        rhi::ModelReplayResource upload;
        upload.key = {0x9100000000000001ull, version.fetch_add(1, std::memory_order_relaxed)};
        upload.kind = rhi::ReplayResourceKind::Texture;
        rhi::RgbaImage image;
        image.width = opts.width;
        image.height = opts.height;
        image.pixels = std::move(rgba);
        image.pixels.Seal();
        upload.texture.levels.push_back(std::move(image));
        pass.copy = rhi::FrameCopy{upload.key, 1};
        frame.resources.push_back(std::move(upload));
    }
    frame.passes.push_back(std::move(pass));
    const auto valid = rhi::ValidateRenderFrame(frame);
    if (!valid) {
        reason = valid.reason;
        return false;
    }
    result = std::move(frame);
    return true;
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
