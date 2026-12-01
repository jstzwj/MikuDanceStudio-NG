#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_material_textures.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/rhi_vulkan.hpp"
#include "self_shadow_compare.hpp"
#include "material_sampling_fixture.hpp"
#include <cstdio>
#include <cstring>
#include <stdexcept>
using namespace mikudancestudio::rhi;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x))                                                                                  \
            throw std::runtime_error(#x);                                                          \
    } while (0)
namespace {
using sampling_fixture::Fixture;
void UseFx9Sampler(RenderFrame& frame, bool perspective, bool alphaTest) {
    ShaderProgramDesc desc;
    desc.name = "FX9 authored sampler qualification";
    desc.vertex.hlsl =
        "struct V {float4 p:SV_Position;float2 uv:TEXCOORD0;};"
        "V main(float3 p:POSITION,float2 uv:TEXCOORD0){V o;o.uv=uv;o.p=" +
        std::string(perspective ? "float4(p.xy,p.z*.5,p.z)" : "float4(p,1)") + ";return o;}";
    desc.pixel.hlsl =
        "Texture2D t:register(t0); SamplerState s:register(s0);"
        "float4 main(float4 p:SV_Position,float2 uv:TEXCOORD0):SV_Target{float4 c=t.Sample(s,uv);" +
        std::string(alphaTest ? "clip(c.a-0.5);" : "") + "return c;}";
    desc.bindings = {{ShaderBindingKind::Texture, 0}, {ShaderBindingKind::Sampler, 0}};
    desc.inputs = {{"POSITION", 0, 0, 0, ShaderVertexFormat::Float3},
                   {"TEXCOORD", 0, 1, 24, ShaderVertexFormat::Float2}};
    auto& draw = frame.passes.back().draws.front();
    ReplayShader shader;
    shader.pipeline.program = std::make_shared<ShaderProgram>(std::move(desc));
    shader.pipeline.raster = draw.pipeline.raster;
    shader.samplers.push_back({0, draw.pipeline.shader.samplers[0], true});
    shader.textures.push_back({0, draw.textures[0]});
    draw.textures = {};
    draw.pipeline.shader.layout = {};
    draw.shader = std::move(shader);
}
AttachmentReadback Render(Device& device, const RenderFrame& frame, const char* api = "") {
    SceneRenderer renderer(device);
    PreparedModelFrame prepared;
    CompletionToken token;
    AttachmentReadback out, repeated;
    CHECK(renderer.Prepare(1, frame, prepared));
    const auto submitted = renderer.Submit(prepared, token);
    if (!submitted)
        throw std::runtime_error(std::string(api) + " submit failed: " + submitted.reason + " " +
                                 device.ShaderDiagnostic());
    CHECK(renderer.ReadTarget(1, 1, out));
    RgbaImage final;
    CHECK(device.ReadModelTarget(final));
    CHECK(final.width == out.description.width && final.height == out.description.height &&
          final.pixels == out.bytes);
    CHECK(renderer.Submit(prepared, token));
    CHECK(renderer.ReadTarget(1, 1, repeated));
    CHECK(out.bytes == repeated.bytes);
    CHECK(renderer.Unload(1) && renderer.Detach());
    return out;
}
}
int main(int argc, char** argv) try {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const bool measure = argc > 1 && std::strcmp(argv[1], "native-measure") == 0;
    const bool nativeGate = argc > 1 && std::strcmp(argv[1], "native-gate") == 0;
    const bool specularOnly = argc > 1 && std::strcmp(argv[1], "specular") == 0;
    const bool fx9Gate = argc == 2 && std::strcmp(argv[1], "fx9-16x-gate") == 0;
    CHECK(argc == 1 || (argc == 2 && (measure || nativeGate || specularOnly || fx9Gate)));
    BackendOptions options;
    options.backend = Backend::D3D11;
    auto eleven = CreateOffscreenBackendDevice(96, 64, options);
    options.backend = Backend::D3D12;
    auto twelve = CreateOffscreenBackendDevice(96, 64, options);
    options.backend = Backend::Vulkan;
    auto vulkan = CreateOffscreenBackendDevice(96, 64, options);
    CHECK(eleven && twelve && vulkan);
    // A one-step difference in a sampled mip crosses this material threshold.
    // Force minification to 1x1. The half-up control must paint the quad, and
    // the model-file recipe must leave its white background visible.
    if (argc == 1) {
        MaterialTextureAsset asset;
        asset.content.image = {2, 2, {255,0,0,127, 255,0,0,128, 255,0,0,127, 255,0,0,128}};
        asset.content.revision = ImageRevision(asset.content.image);
        auto frame = Fixture(2, SamplerFilter::Point, 1, SamplerAddress::Wrap, 512, true, false);
        frame.finalColor = 1;
        frame.passes.back().draws[0].pipeline.raster.alphaBlend = false;
        for (const auto policy : {MipPreparationPolicy::BoxLinear, MipPreparationPolicy::ModelLinear}) {
            CHECK(PrepareModelFileTexture(asset, policy));
            frame.resources.at(1).texture.levels = asset.mipChain->levels;
            for (auto* device : {eleven.device.get(), twelve.device.get(), vulkan.device.get()}) {
                const auto image = Render(*device, frame);
                const auto center = 4 * (32 * image.description.width + 48);
                const unsigned gb = policy == MipPreparationPolicy::BoxLinear ? 0 : 255;
                CHECK(image.bytes[center] == 255 && image.bytes[center + 1] == gb &&
                      image.bytes[center + 2] == gb);
            }
        }
    }
    // The model pixel stage must consume COLOR1 on every API. The old Vulkan
    // build omitted MDS_MODEL_SPECULAR and silently discarded all highlights;
    // unlit sampling fixtures could not detect that missing shader variant.
    for (bool textured : {false, true})
        for (bool enabled : {false, true}) {
            auto frame =
                Fixture(1, SamplerFilter::Linear, 1, SamplerAddress::Wrap, .37f, false, false);
            frame.finalColor = 1;
            auto& draw = frame.passes.back().draws[0];
            auto& shader = draw.pipeline.shader;
            shader.lighting = shader.normalizeNormals = true;
            shader.specularEnabled = enabled;
            shader.nativeDiffuse = shader.diffuse = {0, 0, 0, 1};
            shader.materialSpecular = {.25f, .5f, .75f, 1};
            shader.shininess = 8;
            shader.lights[0].enabled = true;
            shader.lights[0].direction = {0, 0, 1};
            shader.lights[0].specular = {1, 1, 1, 1};
            if (!textured) {
                shader.layout = {};
                draw.textures = {};
            }
            const auto a = Render(*eleven.device, frame), b = Render(*twelve.device, frame),
                       c = Render(*vulkan.device, frame);
            CHECK(a.bytes == b.bytes && a.bytes == c.bytes);
            const auto pixel = (32 * 96 + 48) * 4;
            // Normalization/pow rounding can land on either neighboring
            // UNORM byte. Cross-backend equality above remains byte-exact.
            const int expected[] = {64, 128, 191};
            for (unsigned channel = 0; channel < 3; ++channel)
                CHECK(enabled ? std::abs(int(a.bytes[pixel + channel]) - expected[channel]) <= 1
                              : a.bytes[pixel + channel] == 0);
            CHECK(a.bytes[pixel + 3] == 255);
        }
    std::puts(
        "PASS four lit material specular cases: three APIs, exact highlight, alpha, final copy and repeat");
    if (specularOnly)
        return 0;
    bool accepted = true;
    std::size_t cases = 0;
    for (float scale : {.37f, 7.37f, 37.37f})
        for (bool perspective : {false, true})
            for (bool shadow : {false, true})
                for (unsigned pattern : {0u, 1u, 2u})
                    for (bool mips : {false, true})
                        for (auto address : {SamplerAddress::Wrap, SamplerAddress::Clamp})
                            for (auto filter : {SamplerFilter::Point, SamplerFilter::Linear,
                                                SamplerFilter::Anisotropic})
                                for (unsigned anisotropy : {1u, 4u, 16u}) {
                                    if (fx9Gate && (anisotropy != 16 || !mips || shadow))
                                        continue;
                                    if (filter != SamplerFilter::Anisotropic && anisotropy != 1)
                                        continue;
                                    auto frame = Fixture(pattern, filter, anisotropy, address,
                                                         scale, mips, shadow, perspective);
                                    if (fx9Gate)
                                        UseFx9Sampler(frame, perspective, pattern == 2);
                                    else if (filter == SamplerFilter::Anisotropic && !measure &&
                                        !nativeGate)
                                        CHECK(ApplyMaterialSampling(
                                            frame, MaterialSamplingPolicy::PortableTrilinear));
                                    frame.finalColor = 1;
                                    const auto a = Render(*eleven.device, frame, "DX11"),
                                               b = Render(*twelve.device, frame, "DX12"),
                                               c = Render(*vulkan.device, frame, "Vulkan");
                                    const auto dx = shadow_acceptance::Compare(a, b),
                                               vk = shadow_acceptance::Compare(a, c);
                                    ++cases;
                                    const bool matches = fx9Gate ? dx.Exact() && vk.Exact()
                                                                 : dx.Accepted() && vk.Accepted();
                                    if (measure || !matches)
                                        std::printf(
                                            "scale=%.2f perspective=%d shadow=%d pattern=%u mips=%d address=%u filter=%u aniso=%u dx=%zu/%.0f vk=%zu/%.0f outside=%zu coverage=%zu\n",
                                            scale, perspective, shadow, pattern, mips,
                                            unsigned(address), unsigned(filter), anisotropy,
                                            dx.elements, dx.maximum, vk.elements, vk.maximum,
                                            vk.outsideTolerance, vk.coverageDifferences);
                                    accepted &= matches;
                                }
    std::printf("%s: %zu sampling cases, acceptance=%s\n",
                fx9Gate      ? "FX9 16x byte-exact gate"
                : measure    ? "native measurement"
                : nativeGate ? "native gate"
                             : "portable gate",
                cases, accepted ? "pass" : "fail");
    return measure || accepted ? 0 : 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
