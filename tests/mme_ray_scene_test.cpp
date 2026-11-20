#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_float.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/scene_effects.hpp"
#include "rhi_test_platform.hpp"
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
RayReadback ReadFrame(SceneRenderer& renderer, const RenderFrame& frame, const RayTargets& targets,
                      const std::filesystem::path& evidence, bool lightOn) {
    std::filesystem::create_directories(evidence);
    unsigned drawnCascades = 0;
    RayReadback result;
    for (auto target : targets.attachments) {
        AttachmentReadback image;
        Check(renderer.ReadTarget(1, target, image), "Ray attachment readback");
        Save(evidence / (target == frame.finalColor ? "final.rgba"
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
                    // Ray evaluates the opaque BRDF on transparent-only
                    // coverage. Retain the original specular RGB NaNs.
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
}
int main(int argc, char** argv) try {
    const std::string lightMode = argc == 8 ? argv[7] : "";
    Check(
        argc == 7 || (argc == 8 &&
                      (lightMode == "point" || lightMode == "point-off" || lightMode == "toggle")),
        "usage: mme_ray_scene_test api dxc asset-dir ray-dir model.pmx evidence-dir [point|point-off|toggle]");
    const bool light = !lightMode.empty();
    const auto ray = std::filesystem::absolute(std::filesystem::u8path(argv[4]));
    const auto model = std::filesystem::absolute(std::filesystem::u8path(argv[5]));
    const std::filesystem::path evidence = argv[6];
    std::string reason;
    editor::EditorSession session;
    Check(session.ImportModel(model, reason), reason);
    Check(session.ImportAccessory(ray / "ray.x", reason), reason);
    Check(session.ImportModel(ray / "Skybox/Sky Hemisphere/Sky with box.pmx", reason), reason);
    unsigned redMorph = 0;
    if (light) {
        Check(session.ImportModel(ray / "Lighting/PointLight.pmx", reason), reason);
        const auto resource = session.Runtime().Resource(2);
        Check(bool(resource), "point light model");
        const auto& bones = resource->BoneNames();
        const auto position = std::find(bones.begin(), bones.end(), "Position");
        Check(position != bones.end(), "point light Position bone");
        Check(session.SetBone(2, unsigned(position - bones.begin()), {0, 15, -8}, {0, 0, 0, 1},
                              reason),
              reason);
        const auto& morphs = resource->MorphNames();
        const auto red = std::find(morphs.begin(), morphs.end(), "R+");
        Check(red != morphs.end(), "point light R+ morph");
        redMorph = unsigned(red - morphs.begin());
    }
    Check(session.Edit(
              "ray-view",
              [](auto& document, auto&) {
                  document.view.groundGrid = document.view.groundShadow = 0;
                  document.selfShadowMode = 1;
                  document.selfShadowEnabled = 1;
                  return true;
              },
              reason),
          reason);

    editor::EffectDocument assignments;
    assignments.assignments[{true, 0, -1}].source = ray / "ray.fx";
    assignments.assignments[{false, 0, -1}].source = ray / "Main/main.fx";
    FileAssetSource assets(argv[3]);
    render::SceneRenderSources sources;
    sources.models = session.Assets().modelPaths;
    sources.accessories = session.Assets().accessoryPaths;
    render::SceneFrameProducer producer;
    Check(producer.Load(session.Runtime(), sources, assets, reason), reason);
    render::SceneRenderSettings settings;
    settings.width = 320;
    settings.height = 240;
    settings.shadow.mode = 1;
    settings.shadow.mapSize = 128;
    BackendOptions options;
    const std::string api = argv[1];
    options.backend = api == "dx11"   ? Backend::D3D11
                      : api == "dx12" ? Backend::D3D12
                                      : Backend::Vulkan;
    ConfigureVulkanTest(options, api);
    render::SceneEffects effects;
    effects.SetSourceOptions({argv[2]});
    auto native = CreateOffscreenBackendDevice(settings.width, settings.height, options);
    Check(bool(native), native.reason);
    SceneRenderer renderer(*native.device);
    RenderFrame base, frame;
    const auto render = [&](bool lightOn, const std::filesystem::path& output) {
        if (light)
            Check(session.SetMorph(2, redMorph, lightOn ? 1.f : 0.f, reason), reason);
        Check(producer.Build(session.Runtime(), settings, base, reason), reason);
        Check(effects.Build(assignments, 1, session.Runtime(), sources, settings, options, base,
                            frame, reason),
              reason);
        const auto targets = ValidateProducers(frame, light);
        PreparedModelFrame prepared;
        CompletionToken completion;
        const auto ready = renderer.Prepare(1, frame, prepared);
        Check(bool(ready), ready.reason);
        const auto submitted = renderer.Submit(prepared, completion);
        Check(bool(submitted), submitted.reason);
        Check(effects.Commit(reason), reason);
        producer.Commit();
        auto pixels = ReadFrame(renderer, frame, targets, output, lightOn);
        std::ofstream report(output / "schedule.txt");
        report << effects.Report();
        Check(bool(report), "write Ray frame schedule");
        std::cout << api << " rendered " << frame.passes.size() << " passes, light=" << lightOn
                  << ", specular NaNs=" << pixels.specularNaNs.size() << '\n';
        return pixels;
    };
    if (lightMode == "toggle") {
        const auto unlit = render(false, evidence / "off");
        const auto lit = render(true, evidence / "on");
        Check(lit.final != unlit.final, "point light changes finalColor on the next live frame");
        const auto off = render(false, evidence / "off-again");
        // Dither and rasterization may vary across independent devices. This
        // comparison reuses the same scene, shader cache, and device.
        Check(unlit.final == off.final, "turning the light off restores finalColor");
        Check(lit.specularNaNs == unlit.specularNaNs && off.specularNaNs == unlit.specularNaNs,
              "point light toggle preserves the specular NaN coverage");
    } else
        render(lightMode == "point", evidence);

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
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
