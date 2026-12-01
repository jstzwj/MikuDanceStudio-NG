#include "ray_material_probe.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/shader_compiler.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace ray_scene {
using namespace mikudancestudio::rhi;
namespace {
unsigned Number(std::string_view s) {
    unsigned n = 0;
    const auto result = std::from_chars(s.data(), s.data() + s.size(), n);
    if (result.ec != std::errc{} || result.ptr != s.data() + s.size())
        throw std::runtime_error("invalid material probe coordinate or subset");
    return n;
}

// The file stores six IEEE-754 words, avoiding any decimal round trip when
// another GPU samples the same UV and gradients.
using Inputs = std::array<float, 6>;
std::uint32_t Bits(float v) {
    std::uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}
Inputs LoadInputs(const char* path) {
    Inputs inputs;
    std::ifstream file(std::filesystem::u8path(path));
    for (float& v : inputs) {
        std::uint32_t bits;
        if (!(file >> std::hex >> bits))
            throw std::runtime_error("invalid reference sampling inputs");
        std::memcpy(&v, &bits, sizeof(v));
        if (!std::isfinite(v))
            throw std::runtime_error("nonfinite reference sampling inputs");
    }
    return inputs;
}
std::string Vector(float x, float y) {
    return "asfloat(uint2(" + std::to_string(Bits(x)) + "u," + std::to_string(Bits(y)) + "u))";
}
void SubmitProbe(SceneRenderer& renderer, const RenderFrame& frame) {
    PreparedModelFrame prepared;
    CompletionToken token;
    auto result = renderer.Prepare(1, frame, prepared);
    if (result)
        result = renderer.Submit(prepared, token);
    if (!result)
        throw std::runtime_error(result.reason);
}
// Keep the authored material shader and replay only the winning triangle.
// In the control draw only its albedo binding receives the DX9 mip bytes.
void CompareAlbedoMips(Device& device, RenderFrame prefix, unsigned firstIndex, unsigned x,
                       unsigned y, const std::filesystem::path& native,
                       const std::filesystem::path& output) {
    auto& pass = prefix.passes.back();
    auto& draw = pass.draws.front();
    draw.firstIndex = firstIndex;
    draw.indexCount = 3;
    auto& bindings = draw.shader->textures;
    auto binding =
        std::find_if(bindings.begin(), bindings.end(), [](auto& b) { return b.slot == 0; });
    if (binding == bindings.end() ||
        draw.shader->pipeline.program->description.pixel.hlsl.find(
            "static const uint AlbedoMapSamp=0u;") == std::string::npos)
        throw std::runtime_error("expected Ray albedo at slot zero");
    auto resource = std::find_if(prefix.resources.begin(), prefix.resources.end(), [&](auto& r) {
        return r.key.id == binding->texture.id && r.key.version == binding->texture.version;
    });
    if (resource == prefix.resources.end() || resource->texture.levels.empty() ||
        resource->texture.generateMips)
        throw std::runtime_error("expected an explicit albedo mip chain");
    std::ofstream log(output / "albedo-comparison.txt");
    const auto sample = [&](const char* label) {
        SceneRenderer renderer(device);
        SubmitProbe(renderer, prefix);
        AttachmentReadback result;
        if (!renderer.ReadTarget(1, pass.colors[0].target, result) ||
            result.description.format != TextureFormat::Rgba8 || x >= result.description.width ||
            y >= result.description.height)
            throw std::runtime_error("albedo attachment readback failed");
        log << label;
        for (unsigned c = 0; c < 4; ++c)
            log << ' ' << unsigned(result.bytes[4 * (y * result.description.width + x) + c]);
        log << '\n';
    };
    sample("portable");
    auto control = *resource;
    for (std::size_t n = 0; n < control.texture.levels.size(); ++n) {
        auto& level = control.texture.levels[n];
        const auto path = native / ("albedo-" + std::to_string(n) + ".rgba");
        std::ifstream in(path, std::ios::binary);
        std::vector<std::uint8_t> bytes(level.pixels.size());
        if (!in.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) || in.peek() != EOF)
            throw std::runtime_error("incorrect native mip byte count: " + path.string());
        const auto& uploaded = std::as_const(level.pixels);
        unsigned maxError = 0;
        std::size_t differences = 0;
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            differences += bytes[i] != uploaded[i];
            maxError = std::max(maxError, unsigned(std::abs(int(bytes[i]) - int(uploaded[i]))));
        }
        log << "mip " << n << ' ' << level.width << 'x' << level.height << " differentChannels "
            << differences << " maxError " << maxError << '\n';
        if (n == 0 && differences)
            throw std::runtime_error("native and portable albedo level zero differ");
        level.pixels = std::move(bytes);
        level.pixels.Seal();
    }
    control.key = {1, 1};
    while (std::any_of(prefix.resources.begin(), prefix.resources.end(),
                       [&](auto& r) { return r.key.id == control.key.id; }))
        ++control.key.id;
    binding->texture = control.key;
    prefix.resources.push_back(std::move(control));
    sample("nativeMips");
    log.close();
    if (!log)
        throw std::runtime_error("writing albedo comparison failed");
}
}

void ProbeMaterial(Device& device, const RenderFrame& frame, const std::filesystem::path& dxc,
                   const std::filesystem::path& output, const char* subsetText, const char* xText,
                   const char* yText, const char* reference) {
    const auto subset = Number(subsetText), x = Number(xText), y = Number(yText);
    auto prefix = frame;
    const auto selected =
        std::find_if(prefix.passes.begin(), prefix.passes.end(), [&](const auto& p) {
            if (p.draws.size() != 1 || p.colors.size() != 4)
                return false;
            const auto& d = p.draws.front();
            return d.sceneObject == 1 && unsigned(d.sceneSubset) == subset && d.shader &&
                   d.shader->pipeline.program->description.name == "MainTecBS0/DrawObject";
        });
    if (selected == prefix.passes.end())
        throw std::runtime_error("opaque Ray material subset missing");
    prefix.passes.erase(selected + 1, prefix.passes.end());
    prefix.finalColor = 0;
    auto& pass = prefix.passes.back();
    auto& draw = pass.draws.front();
    auto& pipeline = draw.shader->pipeline;
    const auto original = pipeline.program;
    const auto view = pipeline.viewport.value();
    if (x >= view.width || y >= view.height)
        throw std::runtime_error("material probe outside viewport");
    auto id = std::max_element(prefix.targets.begin(), prefix.targets.end(),
                               [](const auto& a, const auto& b) { return a.id < b.id; })
                  ->id;
    for (auto& attachment : pass.colors) {
        attachment = {++id};
        prefix.targets.push_back({id,
                                  {view.width, view.height, TextureFormat::R32Float,
                                   TextureAccess::ColorAttachment | TextureAccess::CopySource}});
    }
    pipeline.colorFormats.assign(4, TextureFormat::R32Float);
    auto compiler = CreateDxcSpirvCompiler({dxc});
    SceneRenderer renderer(device);
    const auto program = [&](const std::string& measurements) {
        auto desc = original->description;
        // Ray material_2.0's vertex shader exports the original UV and world
        // position through these fields. Refuse a different varying layout.
        if (desc.pixel.hlsl.find("float2 v1:TEXCOORD1;") == std::string::npos ||
            desc.pixel.hlsl.find("float4 v2:TEXCOORD3;") == std::string::npos)
            throw std::runtime_error("unexpected Ray material vertex outputs");
        desc.pixel.entry = "probeMaterial";
        desc.pixel.hlsl += R"(
struct ProbeOutput { float a:SV_Target0; float b:SV_Target1; float c:SV_Target2; float d:SV_Target3; };
ProbeOutput probeMaterial(mdsLegacyVaryings input) {
    float2 uv=input.v1; float2 dx=ddx(uv); float2 dy=ddy(uv);
    ProbeOutput result;
)" + measurements + "\nreturn result; }\n";
        desc.pixel.spirv = {};
        desc.colorOutputs.assign(4, 1);
        std::string reason;
        if (!compiler->Compile(desc.pixel, desc.pixel.spirv, reason))
            throw std::runtime_error(reason);
        pipeline.program = std::make_shared<const ShaderProgram>(std::move(desc));
    };
    const auto measure = [&]() {
        SubmitProbe(renderer, prefix);
        std::array<float, 4> values;
        for (unsigned i = 0; i < values.size(); ++i) {
            AttachmentReadback image;
            if (!renderer.ReadTarget(1, pass.colors[i].target, image) ||
                image.description.format != TextureFormat::R32Float)
                throw std::runtime_error("material probe R32F readback failed");
            std::memcpy(&values[i], image.bytes.data() + (y * image.description.width + x) * 4, 4);
        }
        return values;
    };
    program("result.a=uv.x; result.b=uv.y; result.c=input.v2.w; result.d=GetAlpha(uv);");
    const auto geometry = measure();
    if (!(geometry[2] > 0) || !draw.indexed || draw.indexCount % 3)
        throw std::runtime_error("no indexed material fragment at requested pixel");
    // Find the first triangle that reaches the winning depth, then check that
    // triangle independently. Derivatives still come from a fragment quad.
    const auto first = draw.firstIndex, triangles = draw.indexCount / 3;
    unsigned lo = 1, hi = triangles;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        draw.indexCount = mid * 3;
        if (measure() == geometry)
            hi = mid;
        else
            lo = mid + 1;
    }
    draw.firstIndex = first + (lo - 1) * 3;
    draw.indexCount = 3;
    if (measure() != geometry)
        throw std::runtime_error("isolated triangle does not reproduce the material fragment");
    if (const auto* native = std::getenv("MDS_RAY_PROBE_NATIVE_MIPS")) {
        auto authored = frame;
        authored.passes.resize(prefix.passes.size());
        authored.finalColor = 0;
        CompareAlbedoMips(device, std::move(authored), draw.firstIndex, x, y,
                          std::filesystem::u8path(native), output);
    }
    program("result.a=dx.x; result.b=dx.y; result.c=dy.x; result.d=dy.y;");
    const auto gradients = measure();
    const Inputs live{geometry[0],  geometry[1],  gradients[0],
                      gradients[1], gradients[2], gradients[3]};
    const auto fixed = reference ? LoadInputs(reference) : live;
    std::ofstream words(output / "sampling-inputs.txt");
    for (const auto v : live)
        words << std::hex << Bits(v) << '\n';
    words.close();
    if (!words)
        throw std::runtime_error("could not write sampling inputs");
    const auto u = Vector(fixed[0], fixed[1]), gx = Vector(fixed[2], fixed[3]),
               gy = Vector(fixed[4], fixed[5]);
    program("result.a=GetAlpha(uv); result.b=mdsLegacyFetchgrad(AlphaMapSamp,uv,dx,dy).a;"
            "result.c=mdsLegacyFetchgrad(AlphaMapSamp," +
            u + "," + gx + "," + gy +
            ").a;"
            "result.d=mdsLegacyFetchlod(AlphaMapSamp,float4(" +
            u + ",0,0)).a;");
    const auto alpha = measure();
    if (alpha[0] != geometry[3])
        throw std::runtime_error("geometry and alpha probes selected different fragments");
    std::ofstream log(output / "material-probe.txt");
    log << std::setprecision(std::numeric_limits<float>::max_digits10) << "subset " << subset
        << " pixel " << x << ' ' << y << " firstIndex " << draw.firstIndex << " viewDepth "
        << geometry[2] << "\nuv " << live[0] << ' ' << live[1] << "\nddx " << live[2] << ' '
        << live[3] << "\nddy " << live[4] << ' ' << live[5] << "\nauthoredAlpha " << alpha[0]
        << "\ngradAlpha " << alpha[1] << "\nfixedGradAlpha " << alpha[2] << "\nfixedLodZeroAlpha "
        << alpha[3] << '\n';

    // Tag four mip levels at a time with distinct channels. Each level is
    // spatially constant, so the readback directly measures its filter weight.
    // Use a fresh resource identity per upload. Earlier passes keep their PMX textures.
    if (original->description.pixel.hlsl.find("static const uint AlphaMapSamp=1u;") ==
        std::string::npos)
        throw std::runtime_error("unexpected Ray alpha sampler binding");
    auto& samplers = draw.shader->samplers;
    const auto sampler =
        std::find_if(samplers.begin(), samplers.end(), [](const auto& s) { return s.slot == 1; });
    if (sampler == samplers.end() || !sampler->explicitFx9)
        throw std::runtime_error("authored Ray alpha sampler missing");
    sampler->explicitFx9 = false;
    const auto native = measure();
    sampler->explicitFx9 = true;
    if (measure() != alpha)
        throw std::runtime_error("return to the FX9 sampler changed the probe values");
    log << "nativeFixedGradAlpha " << native[2] << '\n';
    auto& textures = draw.shader->textures;
    const auto binding =
        std::find_if(textures.begin(), textures.end(), [](const auto& t) { return t.slot == 1; });
    if (binding == textures.end() || !binding->texture.id)
        throw std::runtime_error("Ray alpha sampler requires an uploaded texture");
    const auto found =
        std::find_if(prefix.resources.begin(), prefix.resources.end(), [&](const auto& r) {
            return r.key.id == binding->texture.id && r.key.version == binding->texture.version;
        });
    if (found == prefix.resources.end() || found->texture.levels.empty() ||
        found->texture.generateMips)
        throw std::runtime_error("material probe requires explicit alpha mip levels");
    const auto levels = found->texture.levels;
    std::uint64_t resourceId = 0;
    // Scale the same footprint by exact quarter-octave steps around the
    // measured sample to distinguish nearest-mip selection from interpolation.
    constexpr std::array<int, 5> quarterSteps{-2, -1, 0, 1, 2};
    std::array<float, quarterSteps.size()> sums{};
    for (unsigned start = 0; start < levels.size(); start += 4) {
        ModelReplayResource coded;
        coded.kind = ReplayResourceKind::Texture;
        do {
            ++resourceId;
        } while (std::any_of(prefix.resources.begin(), prefix.resources.end(),
                             [&](const auto& r) { return r.key.id == resourceId; }));
        coded.key = {resourceId, 1};
        for (unsigned i = 0; i < levels.size(); ++i) {
            const auto& level = levels[i];
            std::vector<std::uint8_t> data(level.pixels.size());
            if (i >= start && i < start + 4)
                for (std::size_t byte = i - start; byte < data.size(); byte += 4)
                    data[byte] = 255;
            coded.texture.levels.push_back(
                {level.width, level.height, SnapshotBytes(std::move(data))});
            coded.texture.levels.back().pixels.Seal();
        }
        binding->texture = coded.key;
        prefix.resources.push_back(std::move(coded));
        for (std::size_t step = 0; step < quarterSteps.size(); ++step) {
            const auto scale = std::exp2(.25f * quarterSteps[step]);
            const auto scaledX = Vector(fixed[2] * scale, fixed[3] * scale);
            const auto scaledY = Vector(fixed[4] * scale, fixed[5] * scale);
            program("float4 w=mdsLegacyFetchgrad(AlphaMapSamp," + u + "," + scaledX + "," +
                    scaledY + "); result.a=w.r; result.b=w.g; result.c=w.b; result.d=w.a;");
            const auto weights = measure();
            for (unsigned i = 0; i < 4 && start + i < levels.size(); ++i) {
                if (!std::isfinite(weights[i]) || weights[i] < 0 || weights[i] > 1)
                    throw std::runtime_error("invalid measured mip weight");
                if (weights[i] > 0)
                    log << "footprintOctaves " << .25f * quarterSteps[step] << " mip " << start + i
                        << " weight " << weights[i] << '\n';
                sums[step] += weights[i];
            }
        }
        prefix.resources.pop_back();
    }
    for (const auto sum : sums)
        if (std::abs(sum - 1) > .001f)
            throw std::runtime_error("measured mip weights do not sum to one");
    log.close();
    if (!log)
        throw std::runtime_error("could not write material probe");
}
}
