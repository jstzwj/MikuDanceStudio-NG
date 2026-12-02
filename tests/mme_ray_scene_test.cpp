#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_float.hpp"
#include "mikudancestudio/rhi_material_sampling.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/scene_effects.hpp"
#include "rhi_test_platform.hpp"
#include "ray_pixel_trace.hpp"
#include "ray_material_probe.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

using namespace mikudancestudio;
using namespace mikudancestudio::rhi;
namespace {
void Check(bool ok, const std::string& reason) {
    if (!ok)
        throw std::runtime_error(reason);
}
void Save(const std::filesystem::path& path, const AttachmentReadback& image) {
    std::ofstream bytes(path, std::ios::binary);
    bytes.write(reinterpret_cast<const char*>(image.bytes.data()), image.bytes.size());
    Check(bool(bytes), "write raw attachment");
    if (image.description.format == TextureFormat::Rgba8) {
        std::ofstream ppm(path.string() + ".ppm", std::ios::binary);
        ppm << "P6\n" << image.description.width << ' ' << image.description.height << "\n255\n";
        for (std::size_t pixel = 0; pixel < image.bytes.size(); pixel += 4)
            ppm.write(reinterpret_cast<const char*>(image.bytes.data() + pixel), 3);
        Check(bool(ppm), "write attachment preview");
    }
}
struct RayTargets {
    std::set<std::uint64_t> attachments, gbuffer, pointLight;
    std::uint64_t visibility = 0, specular = 0;
};
RayTargets ValidateProducers(const RenderFrame& frame, bool pointLight) {
    std::set<std::uint64_t> cascades, gbuffer, visibility, lit, cleared;
    bool rootStarted = false;
    unsigned rootPasses = 0;
    std::uint64_t specular = 0;
    for (const auto& pass : frame.passes) {
        if (pass.draws.empty())
            for (const auto& a : pass.colors)
                if (a.load == AttachmentLoad::Clear)
                    cleared.insert(a.target);
        for (const auto& draw : pass.draws) {
            Check(draw.sceneObject != 1 || !draw.sceneAuxiliary,
                  "Ray main material consumes its empty edge and shadow techniques");
            if (!draw.shader)
                continue;
            const auto& name = draw.shader->pipeline.program->description.name;
            if (name.find("DeferredLighting/") == 0) {
                if (name == "DeferredLighting/ShadowMapGen") {
                    Check(cascades.size() == 4 && gbuffer.size() == 7 && visibility.size() == 1,
                          "Ray input producers precede ShadowMapGen");
                    rootStarted = true;
                }
                ++rootPasses;
            } else if (name == "DepthTech/CascadeShadowMap") {
                Check(!rootStarted && pass.colors.size() == 1, "cascade draw order");
                cascades.insert(pass.colors.front().target);
            } else if (name == "DepthTecBS/DrawObject" || name == "DepthTec/DrawObject") {
                Check(!rootStarted && pass.colors.size() == 1, "visibility draw order");
                visibility.insert(pass.colors.front().target);
            } else if ((name == "MainTecBS0/DrawObject" || name == "MainTec0/DrawObject") &&
                       pass.colors.size() == 4) {
                for (unsigned slot = 1; slot < 4; ++slot)
                    gbuffer.insert(pass.colors[slot].target);
            } else if (name.find("/DrawAlphaObject") != name.npos) {
                Check(!rootStarted && pass.colors.size() == 4, "GBuffer MRT layout");
                for (const auto& a : pass.colors)
                    gbuffer.insert(a.target);
            } else if ((name == "MainTechBS0/DrawObject" || name == "MainTech0/DrawObject") &&
                       pass.colors.size() == 3) {
                const auto& raster = draw.shader->pipeline.raster;
                Check(!rootStarted && raster.alphaBlend && raster.sourceBlend == BlendFactor::One &&
                          raster.destinationBlend == BlendFactor::One,
                      "Ray additive point light");
                for (const auto& a : pass.colors) {
                    Check(cleared.count(a.target), "light target must be cleared before addition");
                    lit.insert(a.target);
                }
                specular = pass.colors[1].target;
            }
        }
    }
    Check(rootStarted && rootPasses == 31, "all original root passes rendered");
    Check(lit.size() == (pointLight ? 3u : 0u), "point light output count");
    std::set<std::uint64_t> readbacks = cascades;
    readbacks.insert(gbuffer.begin(), gbuffer.end());
    readbacks.insert(visibility.begin(), visibility.end());
    readbacks.insert(lit.begin(), lit.end());
    readbacks.insert(frame.finalColor);
    return {std::move(readbacks), std::move(gbuffer), std::move(lit), *visibility.begin(),
            specular};
}
struct RayReadback {
    SnapshotBytes final;
    std::vector<std::size_t> specularNaNs;
};
void SaveControlFrame(Device& device, const RenderFrame& frame, const std::filesystem::path& path) {
    SceneRenderer control(device);
    PreparedModelFrame prepared;
    CompletionToken token;
    auto ready = control.Prepare(1, frame, prepared);
    Check(bool(ready), ready.reason);
    ready = control.Submit(prepared, token);
    Check(bool(ready), ready.reason);
    AttachmentReadback result;
    Check(control.ReadTarget(1, frame.finalColor, result), "control frame readback");
    Save(path, result);
}
// Independent control for the FX9 MipFilter=ANISOTROPIC mapping. Keep the
// authored min/mag filters, and leave the live renderer and evidence untouched.
void MeasureNearestMip(Device& device, RenderFrame frame, const std::filesystem::path& directory) {
    for (auto& pass : frame.passes)
        for (auto& draw : pass.draws)
            if (draw.shader)
                for (auto& binding : draw.shader->samplers)
                    if (binding.explicitFx9 && binding.sampler.mip == SamplerFilter::Anisotropic)
                        binding.sampler.mip = SamplerFilter::Point;
    SaveControlFrame(device, frame, directory / "nearest-mip.rgba");
}
// Replace only the first bilateral pass's shadow input. All later reads must
// still see the targets produced by this frame, including the vertical blur.
void MeasureReferenceShadow(Device& device, RenderFrame frame,
                            const std::filesystem::path& reference,
                            const std::filesystem::path& directory) {
    std::ifstream file(reference, std::ios::binary);
    std::vector<std::uint8_t> shadow(ray_scene::width * ray_scene::height);
    Check(file.read(reinterpret_cast<char*>(shadow.data()), shadow.size()) && file.peek() == EOF,
          "expected a complete 320x240 R8 shadow readback: " + reference.string());
    ModelReplayResource upload;
    upload.kind = ReplayResourceKind::Texture;
    upload.key = {1, 1};
    while (std::any_of(frame.resources.begin(), frame.resources.end(),
                       [&](const auto& resource) { return resource.key.id == upload.key.id; }))
        ++upload.key.id;
    std::vector<std::uint8_t> rgba;
    rgba.reserve(shadow.size() * 4);
    for (auto value : shadow)
        rgba.insert(rgba.end(), {value, value, value, 255});
    upload.texture.levels.push_back({ray_scene::width, ray_scene::height, std::move(rgba)});
    std::uint64_t target = 0;
    unsigned replacements = 0;
    for (auto& pass : frame.passes)
        for (auto& draw : pass.draws) {
            if (!draw.shader)
                continue;
            const auto& name = draw.shader->pipeline.program->description.name;
            if (name == "DeferredLighting/ShadowMapGen") {
                Check(pass.colors.size() == 1, "expected a single shadow output");
                target = pass.colors.front().target;
            } else if (name == "DeferredLighting/ShadowBlurX" && target) {
                for (auto& binding : draw.shader->textures)
                    if (binding.target.target == target) {
                        Check(binding.target.width == ray_scene::width &&
                                  binding.target.height == ray_scene::height,
                              "unexpected shadow blur input extent");
                        binding.target = {};
                        binding.texture = upload.key;
                        ++replacements;
                    }
            }
        }
    Check(replacements == 1, "expected one horizontal blur input from ShadowMapGen");
    frame.resources.push_back(std::move(upload));
    SaveControlFrame(device, frame, directory / "reference-shadow-final.rgba");
}
// Read a prefix before a later pass can overwrite its attachment. A separate
// renderer owns these diagnostic submissions, preserving the live scene history.
void TracePassPixels(Device& device, const RenderFrame& frame,
                     const std::filesystem::path& directory) {
    SceneRenderer trace(device);
    RenderFrame prefix = frame;
    prefix.passes.clear();
    prefix.finalColor = 0;
    unsigned index = 0;
    std::ofstream samples(directory / "root-samples.txt");
    std::ofstream materials(directory / "material-samples.txt");
    for (const auto& pass : frame.passes) {
        prefix.passes.push_back(pass);
        if (pass.draws.empty() || !pass.draws.back().shader)
            continue;
        const auto& name = pass.draws.back().shader->pipeline.program->description.name;
        const bool root = name.rfind("DeferredLighting/", 0) == 0;
        if (!root && pass.colors.size() < 3)
            continue;
        PreparedModelFrame prepared;
        CompletionToken token;
        auto result = trace.Prepare(1, prefix, prepared);
        Check(bool(result), result.reason);
        result = trace.Submit(prepared, token);
        Check(bool(result), result.reason);
        if (root)
            ++index;
        for (unsigned slot = 0; slot < pass.colors.size(); ++slot) {
            AttachmentReadback image;
            Check(trace.ReadTarget(1, pass.colors[slot].target, image), "pixel trace readback");
            const auto& d = image.description;
            const auto raw = ray_scene::RootTraceAttachment(root && slot == 0 ? index : 0);
            if (raw.filename) {
                const auto expected =
                    raw.pixelBytes == 1 ? TextureFormat::R8Unorm : TextureFormat::Rgba16Float;
                Check(d.format == expected && d.width == ray_scene::width &&
                          d.height == ray_scene::height,
                      "unexpected Ray full-resolution attachment");
                Save(directory / raw.filename, image);
            }
            const unsigned stride = unsigned(image.bytes.size() / (d.width * d.height));
            auto& out = root ? samples : materials;
            if (root)
                out << index << " slot=" << slot << ' ';
            else
                out << "subset=" << pass.draws.back().sceneSubset << " slot=" << slot << ' ';
            out << name << ' ' << d.width << 'x' << d.height << " fmt=" << unsigned(d.format);
            ray_scene::TracePixels(out, image.bytes.data(), d.width, d.height, stride,
                                   d.width * stride);
            out << '\n';
        }
    }
    Check(samples && materials && index == 31, "trace original root");
}
RayReadback ReadFrame(SceneRenderer& renderer, const RenderFrame& frame, const RayTargets& targets,
                      const std::filesystem::path& evidence, bool lightOn) {
    std::filesystem::create_directories(evidence);
    unsigned drawnCascades = 0;
    RayReadback result;
    for (auto target : targets.attachments) {
        AttachmentReadback image;
        Check(renderer.ReadTarget(1, target, image), "Ray attachment readback");
        Save(evidence / (target == frame.finalColor ? "final.rgba"
                         : target == targets.specular
                             ? "light-specular.rgba16f"
                             : "target-" + std::to_string(target) + ".bin"),
             image);
        if (target == frame.finalColor) {
            std::set<std::array<std::uint8_t, 3>> colors;
            for (std::size_t i = 0; i < image.bytes.size(); i += 4)
                colors.insert({image.bytes[i], image.bytes[i + 1], image.bytes[i + 2]});
            Check(colors.size() > 20, "real model must be visible in finalColor");
            result.final = std::move(image.bytes);
        } else if (target == targets.visibility) {
            Check(image.description.format == TextureFormat::Rgba8, "Ray SSAO visibility format");
            for (std::size_t i = 3; i < image.bytes.size(); i += 4)
                Check(image.bytes[i] == 255, "Ray SSAO visibility alpha");
        } else if (targets.gbuffer.count(target)) {
            const auto format = image.description.format;
            Check(format == TextureFormat::Rgba8 || format == TextureFormat::Rgba16Float,
                  "Ray GBuffer format");
            const std::size_t stride = format == TextureFormat::Rgba8 ? 4 : 8;
            bool varied = false;
            for (std::size_t i = stride; i < image.bytes.size() && !varied; i += stride)
                varied = std::memcmp(image.bytes.data(), image.bytes.data() + i, stride) != 0;
            Check(varied, "Ray GBuffer must contain material coverage");
        } else if (image.description.format == TextureFormat::R32Float) {
            bool nonzero = false;
            for (std::size_t i = 0; i < image.bytes.size(); i += 4) {
                float depth;
                std::memcpy(&depth, image.bytes.data() + i, sizeof(depth));
                Check(std::isfinite(depth), "finite Ray cascade depth");
                nonzero |= depth != 0;
            }
            drawnCascades += nonzero;
        } else if (targets.pointLight.count(target)) {
            Check(image.description.format == TextureFormat::Rgba16Float, "HDR point light target");
            float maximum = 0;
            for (std::size_t i = 0; i < image.bytes.size(); i += 2) {
                std::uint16_t half;
                std::memcpy(&half, image.bytes.data() + i, sizeof(half));
                const auto value = HalfToFloat(half);
                if (!std::isfinite(value)) {
                    // Preserve exceptional values so the external DX9 oracle
                    // can compare the exact pixel and channel locations.
                    Check(target == targets.specular && std::isnan(value) && (i / 2) % 4 != 3,
                          "non-finite point light output outside specular RGB");
                    result.specularNaNs.push_back(i / 2);
                    continue;
                }
                maximum = std::max(maximum, std::abs(value));
            }
            Check(lightOn ? maximum > .01f : maximum == 0, "point light HDR contribution");
        }
    }
    Check(drawnCascades > 0, "Ray shadow casters reached cascade color textures");
    return result;
}
using Matrix = std::array<float, 16>;
std::array<Matrix, 2> ShadowReceiverMatrices(const RenderFrame& frame) {
    const std::array<std::string, 2> names{"mdsLegacyMatrix_matLightProjectFromCameraView",
                                           "mdsLegacyMatrix_lightCropParams"};
    for (const auto& pass : frame.passes)
        for (const auto& draw : pass.draws) {
            if (!draw.shader ||
                draw.shader->pipeline.program->description.name != "DeferredLighting/ShadowMapGen")
                continue;
            const auto& shader = *draw.shader;
            const auto& bindings = shader.pipeline.program->description.bindings;
            const auto layout = std::find_if(bindings.begin(), bindings.end(), [](const auto& b) {
                return b.kind == ShaderBindingKind::Constants && b.slot == 1;
            });
            const auto block = std::find_if(shader.constants.begin(), shader.constants.end(),
                                            [](const auto& b) { return b.slot == 1; });
            Check(layout != bindings.end() && block != shader.constants.end(),
                  "missing effect constants");
            std::array<Matrix, 2> matrices;
            for (unsigned i = 0; i < names.size(); ++i) {
                const auto m =
                    std::find_if(layout->members.begin(), layout->members.end(),
                                 [&](const auto& member) { return member.name == names[i]; });
                Check(m != layout->members.end() && m->type == ShaderValueType::Matrix4x4 &&
                          m->offset + sizeof(Matrix) <= block->bytes.size(),
                      "missing receiver matrix " + names[i]);
                std::memcpy(matrices[i].data(), block->bytes.data() + m->offset, sizeof(Matrix));
                for (float component : matrices[i])
                    Check(std::isfinite(component), "nonfinite receiver matrix");
            }
            return matrices;
        }
    throw std::runtime_error("missing shadow receiver draw");
}
}
int main(int argc, char** argv) try {
    const std::string lightMode = argc >= 8 ? argv[7] : "";
    const bool probe = lightMode == "probe" && (argc == 11 || argc == 12);
    Check(probe || argc == 7 ||
              (argc == 8 && (lightMode == "point" || lightMode == "point-off" ||
                             lightMode == "toggle" || lightMode == "motion")),
          "usage: mme_ray_scene_test api dxc asset-dir ray-dir model.pmx evidence-dir "
          "[point|point-off|toggle|motion|probe subset x y [reference-inputs.txt]]");
    const bool light = !lightMode.empty();
    const auto pose = ray_scene::CaptureView();
    const bool sweep = std::string_view(pose.name) == "far-sweep";
    Check(!sweep || lightMode == "point", "far-sweep requires the point light");
    std::cout << "Ray candidate view: " << pose.name << '\n';
    const auto ray = std::filesystem::absolute(std::filesystem::u8path(argv[4]));
    const auto model = std::filesystem::absolute(std::filesystem::u8path(argv[5]));
    const std::filesystem::path evidence = argv[6];
    std::string reason;
    editor::EditorSession session;
    // The original harness poses and skins at frame zero without a Bullet step.
    Check(session.Edit(
              "ray-static-pose",
              [](auto& doc, auto&) {
                  doc.physics.playbackMode = 0;
                  return true;
              },
              reason),
          reason);
    Check(session.ImportModel(model, reason), reason);
    Check(session.ImportAccessory(ray / ray_scene::carrier, reason), reason);
    Check(session.ImportModel(ray / ray_scene::sky, reason), reason);
    unsigned redMorph = 0;
    if (light) {
        Check(session.ImportModel(ray / ray_scene::lamp, reason), reason);
        const auto resource = session.Runtime().Resource(2);
        Check(bool(resource), "point light model");
        const auto& bones = resource->BoneNames();
        const auto position = std::find(bones.begin(), bones.end(), "Position");
        Check(position != bones.end(), "point light Position bone");
        const auto& p = ray_scene::lightPosition;
        Check(session.SetBone(2, unsigned(position - bones.begin()), {p[0], p[1], p[2]},
                              {0, 0, 0, 1}, reason),
              reason);
        const auto& morphs = resource->MorphNames();
        const auto red = std::find(morphs.begin(), morphs.end(), "R+");
        Check(red != morphs.end(), "point light R+ morph");
        redMorph = unsigned(red - morphs.begin());
    }
    const auto setView = [&](const ray_scene::View& view) {
        Check(session.Edit(
                  "ray-view",
                  [&](auto& document, auto&) {
                      document.view.groundGrid = document.view.groundShadow = 0;
                      document.selfShadowMode = 1;
                      document.selfShadowEnabled = 1;
                      auto& camera = document.cameraKeys.dense.at(0);
                      camera.target = {view.pitch, view.yaw, 0};
                      camera.fov = view.fov;
                      document.envelope.settings.cameraFov = float(view.fov);
                      camera.distance = document.cameraState[5] = view.distance;
                      document.cameraState[6] = view.pitch;
                      document.cameraState[7] = view.yaw;
                      document.lightKeys.dense.at(0).direction = view.lightDirection;
                      std::copy(view.lightDirection.begin(), view.lightDirection.end(),
                                document.lightState.begin() + 3);
                      return true;
                  },
                  reason),
              reason);
    };
    setView(pose);
    editor::EffectDocument assignments;
    assignments.assignments[{true, 0, -1}].source = ray / "ray.fx";
    assignments.assignments[{false, 0, -1}].source = ray / "Main/main.fx";
    assignments.assignments[{false, 1, -1}].source =
        (ray / ray_scene::sky).replace_extension(".fx");
    FileAssetSource assets(argv[3]);
    render::SceneRenderSources sources;
    sources.models = session.Assets().modelPaths;
    sources.accessories = session.Assets().accessoryPaths;
    render::SceneFrameProducer producer;
    Check(producer.Load(session.Runtime(), sources, assets, reason), reason);
    render::SceneRenderSettings settings;
    settings.width = ray_scene::width;
    settings.height = ray_scene::height;
    settings.shadow.mode = 1;
    settings.shadow.mapSize = ray_scene::shadowSize;
    BackendOptions options;
    const std::string api = argv[1];
    Check(api == "dx11" || api == "dx12" || api == "vulkan" || api == "metal",
          "unrecognized Ray test backend: " + api);
    options.backend = api == "dx11"   ? Backend::D3D11
                      : api == "dx12" ? Backend::D3D12
                                      : Backend::Vulkan;
    ConfigureVulkanTest(options, api);
    render::SceneEffects effects;
    effects.SetSourceOptions({argv[2]});
    auto native = CreateOffscreenBackendDevice(settings.width, settings.height, options);
    Check(bool(native), native.reason);
    std::cout << api << " adapter: " << native.adapter << '\n';
    SceneRenderer renderer(*native.device);
    RenderFrame base, frame;
    const auto render = [&](bool lightOn, const std::filesystem::path& output,
                            bool recovering = false) {
        if (light && !recovering)
            Check(session.SetMorph(2, redMorph, lightOn ? 1.f : 0.f, reason), reason);
        Check(producer.Build(session.Runtime(), settings, base, reason), reason);
        Check(effects.Build(assignments, recovering ? 3 : 1, session.Runtime(), sources, settings,
                            options, base, frame, reason),
              reason);
        const auto targets = ValidateProducers(frame, light);
        std::uint64_t captureTarget = frame.finalColor;
        const bool sweepMask = sweep && std::getenv("MDS_RAY_CASCADE_MASK");
        if (sweepMask) {
            // ShadowBlurY reuses the ShadowMapGen output. Stop at the producer
            // for the diagnostic run so the mask is still intact at readback.
            const auto pass =
                std::find_if(frame.passes.begin(), frame.passes.end(), [](const auto& p) {
                    return !p.draws.empty() && p.draws.back().shader &&
                           p.draws.back().shader->pipeline.program->description.name ==
                               "DeferredLighting/ShadowMapGen";
                });
            Check(pass != frame.passes.end() && pass->colors.size() == 1, "sweep shadow producer");
            captureTarget = pass->colors.front().target;
            frame.passes.erase(pass + 1, frame.passes.end());
            frame.finalColor = 0;
        }
        // Compare the restored viewport's sampling policy with the preceding export frame.
        if (recovering)
            Check(ApplyMaterialSampling(frame, options.materialSampling),
                  "apply viewport sampling");
        PreparedModelFrame prepared;
        CompletionToken completion;
        const auto ready = renderer.Prepare(1, frame, prepared);
        Check(bool(ready), ready.reason);
        const auto submitted = renderer.Submit(prepared, completion);
        Check(bool(submitted), submitted.reason);
        Check(effects.Commit(reason), reason);
        producer.Commit();
        if (lightMode == "motion" || sweep) {
            AttachmentReadback color;
            Check(renderer.ReadTarget(1, captureTarget, color), "camera sequence readback");
            if (sweep) {
                Check(color.description.width == ray_scene::width &&
                          color.description.height == ray_scene::height &&
                          color.description.format ==
                              (sweepMask ? TextureFormat::R8Unorm : TextureFormat::Rgba8),
                      "sweep attachment format");
                std::filesystem::create_directories(output);
                Save(output / (sweepMask ? "shadow.r8" : "final.rgba"), color);
                if (const char* reference = std::getenv("MDS_RAY_SHADOW_REFERENCE");
                    reference && !sweepMask)
                    MeasureReferenceShadow(*native.device, frame, std::filesystem::u8path(reference) /
                                               output.filename() / "shadow.r8", output);
            }
            RayReadback pixels;
            pixels.final = std::move(color.bytes);
            return pixels;
        }
        auto pixels = ReadFrame(renderer, frame, targets, output, lightOn);
        if (std::getenv("MDS_RAY_NEAREST_CONTROL"))
            MeasureNearestMip(*native.device, frame, output);
        if (const char* reference = std::getenv("MDS_RAY_SHADOW_REFERENCE");
            reference && lightMode == "toggle" && !recovering) {
            const auto stage = lightOn ? "on" : "off";
            MeasureReferenceShadow(*native.device, frame,
                                   std::filesystem::u8path(reference) / stage / "shadow.r8",
                                   output);
        }
        if (probe && !recovering)
            ray_scene::ProbeMaterial(*native.device, frame, argv[2], output, argv[8], argv[9],
                                     argv[10], argc == 12 ? argv[11] : nullptr);
        if (lightMode == "toggle" && ray_scene::TraceStage(output.filename().string()))
            TracePassPixels(*native.device, frame, output);
        std::ofstream report(output / "schedule.txt");
        report << effects.Report();
        Check(bool(report), "write Ray frame schedule");
        std::cout << api << " rendered " << frame.passes.size() << " passes, light=" << lightOn
                  << ", specular NaNs=" << pixels.specularNaNs.size() << '\n';
        return pixels;
    };
    RayReadback last;
    if (sweep) {
        auto view = pose;
        SnapshotBytes first;
        for (unsigned i = 0; i < ray_scene::sweepDistances.size(); ++i) {
            view.distance = -float(ray_scene::sweepDistances[i]);
            setView(view);
            const auto current = render(true, evidence / ray_scene::SweepFrame(i));
            if (i == 0)
                first = current.final;
            else if (i + 1 == ray_scene::sweepDistances.size())
                Check(first == current.final, "sweep returns to its starting frame");
        }
        return 0;
    }
    if (lightMode == "motion") {
        const auto initial = render(false, {});
        const auto start = ShadowReceiverMatrices(frame);
        auto previous = start;
        auto previousColor = initial.final;
        auto view = pose;
        // Move the camera, change only the sun, then only the field of view.
        for (int step = 0; step < 3; ++step) {
            if (step == 0) {
                view.pitch += .08f;
                view.yaw += .2f;
            } else if (step == 1)
                view.lightDirection = {.2f, -.7f, .6f};
            else
                view.fov += 5;
            setView(view);
            const auto current = render(false, {});
            const auto matrices = ShadowReceiverMatrices(frame);
            Check((matrices[0] != previous[0]) == (step != 2),
                  "camera/light-space projection dependency");
            Check(matrices[1] != previous[1] && current.final != previousColor,
                  "cascade crops and finalColor respond on the same frame");
            previous = matrices;
            previousColor = current.final;
        }
        setView(pose);
        last = render(false, {});
        Check(ShadowReceiverMatrices(frame) == start && last.final == initial.final,
              "restored parameters reproduce both matrices and every finalColor byte");
    } else if (lightMode == "toggle") {
        const auto unlit = render(false, evidence / "off");
        const auto lit = render(true, evidence / "on");
        Check(lit.final != unlit.final, "point light changes finalColor on the next live frame");
        last = render(false, evidence / "off-again");
        // Dither and rasterization may vary across independent devices. This
        // comparison reuses the same scene, shader cache, and device.
        Check(unlit.final == last.final, "turning the light off restores finalColor");
        Check(lit.specularNaNs == unlit.specularNaNs && last.specularNaNs == unlit.specularNaNs,
              "point light toggle preserves the specular NaN coverage");
    } else
        last = render(lightMode == "point", evidence);

    auto broken = assignments;
    broken.assignments.at({false, 0, -1}).source = ray / "Main/missing-ray-test-effect.fx";
    const auto previousPasses = frame.passes.size();
    const auto cursor = session.CursorSeconds();
    const auto publication = session.Runtime().Snapshot(0)->publication;
    Check(!effects.Build(broken, 2, session.Runtime(), sources, settings, options, base, frame,
                         reason) &&
              reason.find("MME_source_not_found") != reason.npos &&
              frame.passes.size() == previousPasses && session.CursorSeconds() == cursor &&
              session.Runtime().Snapshot(0)->publication == publication,
          "failed effect preparation retains the current frame and scene time");
    const auto recovered = render(lightMode == "point", evidence / "recovered", true);
    Check(recovered.final == last.final && recovered.specularNaNs == last.specularNaNs &&
              session.CursorSeconds() == cursor &&
              session.Runtime().Snapshot(0)->publication == publication,
          "restored effect renders the exact same scene on the existing device");
    Check(last.specularNaNs.empty(), "non-finite light specular RGB (original DX9 is finite)");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
