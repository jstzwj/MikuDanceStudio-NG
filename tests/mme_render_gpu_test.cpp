#include "mme_render_fixture.hpp"
#include "rhi_test_platform.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/rhi_float.hpp"
#include <algorithm>
#include <cmath>
using namespace mme_test;
namespace {
float Component(const AttachmentReadback& image, unsigned x, unsigned y, unsigned c) {
    std::uint16_t word;
    std::memcpy(&word,
                image.bytes.data() + ((std::size_t(y) * image.description.width + x) * 4 + c) * 2,
                2);
    return HalfToFloat(word);
}
void Save(const std::filesystem::path& path, const AttachmentReadback& image) {
    std::ofstream raw(path, std::ios::binary);
    raw.write(reinterpret_cast<const char*>(image.bytes.data()), image.bytes.size());
    Check(bool(raw), "write image evidence");
    if (image.description.format != TextureFormat::Rgba8)
        return;
    std::ofstream ppm(path.string() + ".ppm", std::ios::binary);
    ppm << "P6\n" << image.description.width << ' ' << image.description.height << "\n255\n";
    for (std::size_t n = 0; n < image.bytes.size(); n += 4)
        ppm.write(reinterpret_cast<const char*>(image.bytes.data() + n), 3);
}
ScheduleInput Input(EffectPool& pool, const std::filesystem::path& dxc, unsigned kind) {
    if (kind == 1)
        return NestedInput(pool, dxc);
    ScheduleInput input;
    if (kind == 3) {
        input.effects.push_back(RenderEffect(pool, 12, "execution/ChannelTargets.fx", dxc));
        input.objects = {{1, "/scene.x", 30, true, true, {0}, true}};
        input.assignments.effects[{0, 1, -1}] = {Assignment::Kind::Effect, 12};
        return input;
    }
    input.effects.push_back(RenderEffect(
        pool, 10, kind == 0 ? "execution/LayoutMaterial.fx" : "portable/LegacyMrtMaterial.fx",
        dxc));
    input.objects = {{3, "/models/leaf.pmx", 10, false, true, {1}}};
    input.assignments.effects[{0, 3, -1}] = {Assignment::Kind::Effect, 10};
    if (kind == 2) {
        input.effects.push_back(RenderEffect(pool, 12, "execution/MrtScene.fx", dxc));
        input.objects.push_back({1, "/scene.x", 30, true, true, {0}, true});
        input.assignments.effects[{0, 1, -1}] = {Assignment::Kind::Effect, 12};
    }
    return input;
}
void RenderRayRoot(const std::filesystem::path& path, const std::filesystem::path& dxc,
                   const std::filesystem::path& directory, const BackendOptions& options,
                   EffectCompiler& compiler) {
    EffectPool pool;
    FrameClock clock;
    TargetRegistry registry;
    ScheduleInput input;
    input.effects.push_back(RenderEffect(pool, 1, std::filesystem::absolute(path), dxc));
    input.objects = {{1, "/ray.x", 0, true, true, {0}, true}};
    input.assignments.effects[{0, 1, -1}] = {Assignment::Kind::Effect, 1};
    const auto compiled = CompileEffects(input, compiler);
    const auto& effect = *compiled.at(1);
    auto& script = input.effects.front().techniques.front().script;
    using Command = MmePortableCommand::Kind;
    const auto capture = std::find_if(script.begin(), script.end(), [](const auto& step) {
        return step.kind == Command::Capture;
    });
    Check(capture != script.end(), "Ray root capture");
    const auto draws = std::count_if(script.begin(), script.end(),
                                     [](const auto& step) { return step.kind == Command::Pass; });
    Check(draws == 31 && effect.passes.size() == 31,
          "Ray root pass count for the tested configuration");
    const auto& passes = effect.definition->metadata.passes;
    const auto transparency = std::find_if(passes.begin(), passes.end(), [](const auto& pass) {
        return pass.name == "ShadingTransparent";
    });
    Check(transparency != passes.end() &&
              effect.passes.at(transparency - passes.begin()).samplers.size() == 13,
          "Ray root transparent lighting sampler layout");

    // Separate child effects normally produce these attachments. Seed them
    // after the capture so this case runs the root's original draw sequence.
    std::vector<MmePortableCommand> seed;
    for (const auto* name :
         {"Gbuffer2RT", "Gbuffer3RT", "Gbuffer4RT", "Gbuffer5RT", "Gbuffer6RT", "Gbuffer7RT",
          "Gbuffer8RT", "LightSpecMap", "LightAlphaMap", "EnvLightAlphaMap"}) {
        seed.push_back({Command::ColorTarget, name, 0});
        seed.push_back({Command::Clear, "", 1});
    }
    seed.push_back({Command::ColorTarget, "ScnMap", 0});
    script.insert(capture + 1, seed.begin(), seed.end());
    std::string reason;
    Check(registry.Reconcile(input.effects, 64, 48, 1, reason), reason);
    std::unique_ptr<ScheduledFrame> scheduled;
    Check(ScheduledFrame::Prepare(input, registry, pool, clock, 1, 0, 0, true, scheduled, reason),
          reason);
    unsigned bufferDraws = 0, snapshots = 0;
    for (const auto& step : scheduled->Steps()) {
        bufferDraws += step.kind == PlannedStep::Kind::Buffer;
        snapshots += step.kind == PlannedStep::Kind::CopyColor;
    }
    Check(bufferDraws == 31 && snapshots == 1, "Ray root draw and snapshot count");
    RenderFrame frame;
    Check(AssembleRenderFrame(*scheduled, compiled, registry, {}, frame, reason), reason);
    auto native = CreateOffscreenBackendDevice(64, 48, options);
    Check(bool(native), native.reason);
    SceneRenderer renderer(*native.device);
    AttachmentReadback first;
    for (unsigned repeat = 0; repeat < 2; ++repeat) {
        PreparedModelFrame prepared;
        CompletionToken token;
        const auto ready = renderer.Prepare(1, frame, prepared);
        Check(bool(ready), ready.reason);
        const auto submitted = renderer.Submit(prepared, token);
        Check(bool(submitted), submitted.reason);
        AttachmentReadback final;
        Check(renderer.ReadTarget(1, frame.finalColor, final), "Ray root finalColor readback");
        if (!repeat)
            first = std::move(final);
        else
            Check(first.bytes == final.bytes, "Ray root repeat comparison");
    }
    Check(first.description.width == 64 && first.description.height == 48 &&
              first.description.format == TextureFormat::Rgba8 && first.bytes.size() == 64 * 48 * 4,
          "Ray root finalColor extent and format");
    for (std::size_t pixel = 0; pixel < first.bytes.size(); pixel += 4)
        Check(first.bytes[pixel + 3] == 255, "Ray root finalColor alpha");
    Save(directory / "ray-root.rgba", first);
    std::cout << "Ray root rendered " << bufferDraws << " original passes, " << frame.passes.size()
              << " total passes, " << first.bytes.size() << " finalColor bytes\n";
    Check(scheduled->Commit(reason), reason);
}
}
int main(int argc, char** argv) try {
    Check(argc == 4 || argc == 5, "usage: mme_render_gpu_test api dxc evidence-directory [ray.fx]");
    const std::string api = argv[1];
    const std::filesystem::path directory = argv[3];
    std::filesystem::create_directories(directory);
    BackendOptions options;
    options.backend = api.find("dx11") == 0   ? Backend::D3D11
                      : api.find("dx12") == 0 ? Backend::D3D12
                                              : Backend::Vulkan;
    ConfigureVulkanTest(options, api);
    auto tool = CreateDxcSpirvCompiler({argv[2]});
    Check(tool->Available(), tool->Identity());
    EffectCompiler compiler({tool, api});
    if (argc == 5) {
        RenderRayRoot(std::filesystem::u8path(argv[4]), argv[2], directory, options, compiler);
        return 0;
    }
    unsigned draws = 0, submissions = 0, mips = 0;
    for (unsigned kind = 0; kind < 4; ++kind) {
        EffectPool pool;
        FrameClock clock;
        TargetRegistry registry;
        auto input = Input(pool, argv[2], kind);
        auto compiled = CompileEffects(input, compiler);
        if (kind == 0)
            input.context = [](auto, int, auto) {
                auto context = Context();
                context.standard.world[12] = .25f;
                context.standard.world[13] = -.125f;
                return context;
            };
        auto native = CreateOffscreenBackendDevice(64, 48, options);
        Check(bool(native), native.reason);
        OffscreenBackendDevice replacement;
        SceneRenderer renderer(*native.device);
        std::string reason;
        for (unsigned iteration = 0; iteration < 3; ++iteration) {
            const unsigned width = iteration == 1 ? 80 : 64, height = iteration == 1 ? 64 : 48;
            if (iteration == 1) {
                replacement = CreateOffscreenBackendDevice(width, height, options);
                Check(bool(replacement), replacement.reason);
                Check(renderer.Rebind(*replacement.device), "replace native device");
            }
            Check(registry.Reconcile(input.effects, width, height, iteration + 1, reason), reason);
            if (kind == 0 && iteration == 2)
                Check(input.effects[0].binding.instance->Write("host", Float(.75f), reason),
                      reason);
            std::unique_ptr<ScheduledFrame> scheduled;
            Check(ScheduledFrame::Prepare(input, registry, pool, clock, iteration + 1, 10, 0, true,
                                          scheduled, reason),
                  reason);
            RenderFrame frame;
            auto geometry = Geometry();
            if (kind == 0) {
                const float wide[][8] = {{-4, 4, 0, 0, 0, 1, 0, 0},
                                         {8, 4, 0, 0, 0, 1, 2, 0},
                                         {-4, -8, 0, 0, 0, 1, 0, 2}};
                geometry.resources[0].bytes.resize(sizeof(wide));
                std::memcpy(geometry.resources[0].bytes.data(), wide, sizeof(wide));
            }
            const auto assembled =
                AssembleRenderFrame(*scheduled, compiled, registry, geometry, frame, reason);
            Check(assembled, "assemble case " + std::to_string(kind) + ":" + reason);
            for (const auto& pass : frame.passes) {
                draws += unsigned(pass.draws.size());
                mips += !!pass.generateMips;
            }
            AttachmentReadback first;
            for (unsigned repeat = 0; repeat < 3; ++repeat) {
                PreparedModelFrame prepared;
                CompletionToken token;
                auto result = renderer.Prepare(1, frame, prepared);
                Check(bool(result), "prepare:" + result.reason);
                result = renderer.Submit(prepared, token);
                Check(bool(result), "submit:" + result.reason);
                ++submissions;
                AttachmentReadback image;
                Check(renderer.ReadTarget(1, frame.finalColor, image), "final readback");
                if (!repeat)
                    first = image;
                else
                    Check(image.bytes == first.bytes, "strict repeated submission comparison");
            }
            if (kind < 2) {
                const float control = iteration == 2 ? .75f : .5f;
                const auto alpha = std::lround(
                    (.25f + .5f * control + (float(width) / float(height) - 1.25f)) * 255.f);
                const int expected[4] = {kind == 0 ? 128 : 64, kind == 0 ? 96 : 128, 191,
                                         kind == 0 ? int(alpha) : 255};
                for (std::size_t p = 0; p < first.bytes.size(); ++p)
                    Check(std::abs(int(first.bytes[p]) - expected[p % 4]) <= 1,
                          "layout/nested pixel " + std::to_string(p) + "=" +
                              std::to_string(first.bytes[p]));
            } else if (kind == 3) {
                const std::uint8_t expected[] = {127, 127, 64, 255};
                for (std::size_t p = 0; p < first.bytes.size(); ++p)
                    Check(first.bytes[p] == expected[p % 4],
                          "FX9 scalar target channel mismatch at byte " + std::to_string(p));
                for (const auto* name : {"Shadow", "Cascade"}) {
                    TargetLease lease;
                    FrameTarget target;
                    Check(registry.Resolve(12, name, lease, target, reason), reason);
                    AttachmentReadback scalar;
                    Check(renderer.ReadTarget(1, target.id, scalar), "scalar readback");
                    if (std::string(name) == "Shadow") {
                        Check(scalar.description.format == TextureFormat::R8Unorm &&
                                  scalar.bytes.size() == std::size_t(width) * height &&
                                  std::all_of(scalar.bytes.begin(), scalar.bytes.end(),
                                              [](auto value) { return value == 127; }),
                              "L8 stores one luminance byte per pixel");
                    } else {
                        Check(scalar.description.format == TextureFormat::R32Float &&
                                  scalar.description.width == 32 && scalar.description.height == 24,
                              "R32F uses its fixed cascade extent");
                        for (std::size_t offset = 0; offset < scalar.bytes.size(); offset += 4) {
                            float value;
                            std::memcpy(&value, scalar.bytes.data() + offset, sizeof(value));
                            Check(value == .25f, "R32F readback preserves the scalar value");
                        }
                    }
                }
            } else {
                TargetLease lease;
                FrameTarget target;
                Check(registry.Resolve(12, "Tone", lease, target, reason), reason);
                AttachmentReadback tone;
                Check(renderer.ReadTarget(1, target.id, tone), "tone readback");
                Check(tone.bytes == first.bytes,
                      "strict FX copy comparison including alpha and edges");
                for (const auto& name : {"CaptureA", "CaptureB", "QuarterHdr"}) {
                    Check(registry.Resolve(12, name, lease, target, reason), reason);
                    AttachmentReadback hdr;
                    Check(renderer.ReadTarget(1, target.id, hdr), "native float readback");
                    Check(hdr.description.format == TextureFormat::Rgba16Float,
                          "float readback format");
                    Save(directory / (std::to_string(kind) + "-" + std::to_string(width) + "-" +
                                      name + ".bin"),
                         hdr);
                    const auto half = [](float value) { return HalfToFloat(FloatToHalf(value)); };
                    for (unsigned y = 0; y < hdr.description.height; ++y)
                        for (unsigned x = 0; x < hdr.description.width; ++x) {
                            std::array<float, 4> expected{};
                            const bool quarter = std::string(name) == "QuarterHdr";
                            const float u = float(quarter ? 4 * x + 3 : x) / width;
                            const float v = float(quarter ? 4 * y + 3 : y) / height;
                            const float root = half(std::sqrt(.25f + u));
                            const float reciprocalRoot = half(1.f / std::sqrt(.25f + v));
                            if (std::string(name) == "CaptureA")
                                expected = {half(2 + u), -.5f, root, .5f};
                            else if (std::string(name) == "CaptureB")
                                expected = {-1, half(3 + v), reciprocalRoot, .25f};
                            else
                                expected = {half(half(half(2 + u) * .5f) - .75f),
                                            half(half(half(3 + v) * .25f) - 1),
                                            half(half(root * .5f) + half(reciprocalRoot * .25f)),
                                            .3125f};
                            for (unsigned c = 0; c < 4; ++c)
                                Check(std::abs(Component(hdr, x, y, c) - expected[c]) <= .002f,
                                      std::string(name) + " float reference mismatch at " +
                                          std::to_string(x) + "," + std::to_string(y) + "," +
                                          std::to_string(c) +
                                          " actual=" + std::to_string(Component(hdr, x, y, c)) +
                                          " expected=" + std::to_string(expected[c]));
                        }
                    if (std::string(name) == "QuarterHdr")
                        for (unsigned y = 0; y < height; ++y)
                            for (unsigned x = 0; x < width; ++x)
                                for (unsigned c = 0; c < 4; ++c) {
                                    float v = Component(hdr, x / 4, y / 4, c);
                                    if (c < 3)
                                        v = std::abs(v) / (1 + std::abs(v));
                                    const int expected = int(std::round(v * 255));
                                    Check(
                                        std::abs(
                                            int(first.bytes[(std::size_t(y) * width + x) * 4 + c]) -
                                            expected) <= 1,
                                        "full tone image/axis/alpha reference mismatch");
                                }
                    const float value = Component(hdr, target.description.width / 2,
                                                  target.description.height / 2, 0);
                    if (std::string(name) == "CaptureA")
                        Check(value > 2 && Component(hdr, 1, 1, 1) < 0,
                              "HDR signed and >1 data retained");
                    if (std::string(name) == "CaptureB")
                        Check(value == -1, "second MRT semantic maps to COLOR1");
                    if (std::string(name) == "QuarterHdr")
                        Check(value > .45f && value < .6f, "relative-size HDR compose");
                }
                const auto center = (std::size_t(height / 2) * width + width / 2) * 4;
                Check(first.bytes[center] > 80 && first.bytes[center] < 100 &&
                          first.bytes[center + 3] == 80,
                      "tone RGB/alpha");
                Check(first.bytes[(std::size_t(height / 4) * width + width / 4) * 4] <
                          first.bytes[(std::size_t(height * 3 / 4) * width + width * 3 / 4) * 4],
                      "horizontal direction");
            }
            Save(directory / (std::to_string(kind) + "-" + std::to_string(width) + ".rgba"), first);
            Check(scheduled->Commit(reason), reason);
            Check(renderer.Unload(1), "unload before next reload");
        }
    }
    Check(mips == 6, "nested scopes generate mips at completion");
    std::ofstream report(directory / "report.json");
    report << "{\"backend\":\"" << api << "\",\"draws\":" << draws
           << ",\"submissions\":" << submissions << ",\"mipOperations\":" << mips
           << ",\"floatAbsoluteTolerance\":0.002,\"toneByteTolerance\":1"
           << ",\"strictCopy\":true,\"strictRepeat\":true,\"passed\":true}\n";
    std::cout
        << api
        << ": raw FX layout/material, shared nested/mips, HDR and scalar targets, strict copy/repeat, resize/device/unload passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
