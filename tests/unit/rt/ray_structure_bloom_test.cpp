// Structure test for the Ray-MMD bloom vertical slice (user layer).
//
// Runs on the Null backend: it proves the IR -> RenderGraph lowering, target
// sizes, pass order, explicit sampled dependencies, culling and the
// whole-slice failure contract. Pixel comparison lives in ray_bloom_pixel_test.
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "ray_bloom_slice.hpp"
#include "ray_script_ir.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("ray_structure_bloom: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc Color16f(std::uint32_t width, std::uint32_t height) {
    RenderTextureDesc description;
    description.width = width;
    description.height = height;
    description.format = GraphicsFormat::Rgba16Float;
    description.access =
        TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

RenderTextureDesc Color8(std::uint32_t width, std::uint32_t height) {
    RenderTextureDesc description = Color16f(width, height);
    description.format = GraphicsFormat::Rgba8Unorm;
    return description;
}

int AddTarget(RayScriptIr& ir, const char* name, RayTargetKind kind, const char* format,
              float scale) {
    RayTargetDecl decl;
    decl.name = name;
    decl.kind = kind;
    decl.format = format;
    decl.scaleX = scale;
    decl.scaleY = scale;
    ir.targets.push_back(std::move(decl));
    return static_cast<int>(ir.targets.size() - 1);
}

void BindDepth(RayScriptIr& ir, int target) {
    RayStep step;
    step.kind = RayStepKind::BindDepth;
    step.target = target;
    step.bindings = ir.steps.empty() ? RayBindingState{} : ir.steps.back().bindings;
    step.bindings.depth = target;
    ir.steps.push_back(std::move(step));
}

void BindAndDraw(RayScriptIr& ir, int target, const char* passName) {
    RayStep bind;
    bind.kind = RayStepKind::BindColor;
    bind.target = target;
    bind.slot = 0;
    bind.bindings = ir.steps.empty() ? RayBindingState{} : ir.steps.back().bindings;
    bind.bindings.color[0] = target;
    ir.steps.push_back(std::move(bind));

    RayStep draw;
    draw.kind = RayStepKind::Draw;
    draw.name = passName;
    draw.bindings = ir.steps.back().bindings;
    ir.steps.push_back(std::move(draw));

    RayPassIr pass;
    pass.name = passName;
    for (int slot = 0; slot < 4; ++slot)
        pass.colors[slot] = ir.steps.back().bindings.color[slot];
    pass.depth = ir.steps.back().bindings.depth;
    pass.step = static_cast<std::uint32_t>(ir.steps.size() - 1);
    ir.passes.push_back(std::move(pass));
}

// Mirrors the real attachments/samples/sizes of ray.fx lines 289-296.
RayScriptIr BloomFixtureIr() {
    RayScriptIr ir;
    AddTarget(ir, "ShadingMap", RayTargetKind::Color, "A16B16G16R16F", 1.0f);
    const int downsample =
        AddTarget(ir, "DownsampleMap1st", RayTargetKind::Color, "A16B16G16R16F", 0.5f);
    const int blurTemp =
        AddTarget(ir, "BloomMap1stTemp", RayTargetKind::Color, "A16B16G16R16F", 0.5f);
    const int bloom = AddTarget(ir, "BloomMap1st", RayTargetKind::Color, "A16B16G16R16F", 0.5f);
    // ray.fx keeps DepthBuffer bound through the whole post chain (line 183
    // binds it and the bloom passes never unbind it).
    BindDepth(ir, AddTarget(ir, "DepthBuffer", RayTargetKind::Depth, "D24S8", 1.0f));
    BindAndDraw(ir, downsample, "GlareDetection");
    BindAndDraw(ir, blurTemp, "BloomBlurX1");
    BindAndDraw(ir, bloom, "BloomBlurY1");
    return ir;
}

bool ReadFile(const std::filesystem::path& path, std::string& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

// Conditional-evaluation contract for the script preprocessor: #elif must stay
// inactive inside a false parent, `defined()` works with and without
// parentheses, and #ifdef/#ifndef agree with the define table.
int CheckConditionals() {
    static constexpr const char* kSource = R"(technique Probe<
    string Script =
        "Pass=One;"
#if ENABLE_TWO
        "Pass=Two;"
#elif defined(ZERO)
        "Pass=Three;"
#else
        "Pass=Four;"
#endif
#if ZERO
#if defined(ENABLE_TWO)
        "Pass=Five;"
#elif defined(ZERO)
        "Pass=Six;"
#endif
#endif
#if defined(ENABLE_TWO) && (ZERO == 0)
        "Pass=Seven;"
#endif
>;
{
    pass One<string Script="Draw=Buffer;">{}
    pass Two<string Script="Draw=Buffer;">{}
    pass Three<string Script="Draw=Buffer;">{}
    pass Four<string Script="Draw=Buffer;">{}
    pass Five<string Script="Draw=Buffer;">{}
    pass Six<string Script="Draw=Buffer;">{}
    pass Seven<string Script="Draw=Buffer;">{}
}
)";
    RayDefines defines;
    defines["ZERO"] = 0;
    RayScriptIr ir;
    std::string reason;
    if (!ParseRayScript(kSource, defines, ir, reason)) {
        std::printf("ray_structure_bloom: conditional parse failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(ir.declaredPasses.size() == 7);
    CHECK(ir.passes.size() == 2);
    CHECK(ir.passes[0].name == "One");
    CHECK(ir.passes[1].name == "Three"); // #elif taken, nested #elif must not run
    CHECK(ir.UndeclaredPasses().empty());

    defines["ENABLE_TWO"] = 1;
    RayScriptIr enabled;
    CHECK(ParseRayScript(kSource, defines, enabled, reason));
    CHECK(enabled.passes.size() == 3);
    CHECK(enabled.passes[0].name == "One");
    CHECK(enabled.passes[1].name == "Two");
    CHECK(enabled.passes[2].name == "Seven"); // defined() && (ZERO == 0)
    return 0;
}

// --- include-chain target declarations -------------------------------------
// A = every color/depth target declared by ray.fx and its include chain, with
// #if/#elif evaluated and #define applied as the FX preprocessor does. The walk
// is deliberately literal: a guard that cannot be evaluated keeps its branch,
// so "not parsed" can never be mistaken for "does not exist".
struct DeclaredTargets {
    std::vector<std::string> color;
    std::vector<std::string> depth;
};

bool ReadText(const std::filesystem::path& path, std::string& out) {
    return ReadFile(path, out);
}

std::string_view TrimView(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    return text;
}

bool StartsWithView(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

// Include paths in ray.fx use a different case than the on-disk directory
// ("shader/" vs "Shader/"), so resolve components case-insensitively.
std::filesystem::path ResolveInclude(const std::filesystem::path& base,
                                     const std::string& relative) {
    std::filesystem::path result = base;
    std::size_t start = 0;
    while (start <= relative.size()) {
        const std::size_t slash = relative.find('/', start);
        const std::string part =
            relative.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (!part.empty() && part != "." && part != "..") {
            std::error_code error;
            if (!std::filesystem::exists(result / part, error)) {
                std::string lower = part;
                for (auto& c : lower)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                for (const auto& entry : std::filesystem::directory_iterator(result, error)) {
                    std::string name = entry.path().filename().string();
                    for (auto& c : name)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (name == lower) {
                        result /= entry.path().filename();
                        break;
                    }
                }
            } else {
                result /= part;
            }
        } else if (part == "..") {
            result = result.parent_path();
        }
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    return result;
}

void WalkIncludes(const std::filesystem::path& file, RayDefines defines,
                  std::set<std::filesystem::path>& visited, DeclaredTargets& declared) {
    std::error_code error;
    const auto canonical = std::filesystem::weakly_canonical(file, error);
    if (!visited.insert(canonical).second)
        return;
    std::string text;
    if (!ReadText(canonical, text))
        return;
    std::vector<RayTargetDecl> declarations;
    std::string reason;
    ParseRayTargetDeclarations(text, declarations, reason);
    for (const auto& declaration : declarations) {
        auto& list = declaration.kind == RayTargetKind::Depth ? declared.depth : declared.color;
        if (std::find(list.begin(), list.end(), declaration.name) == list.end())
            list.push_back(declaration.name);
    }

    std::vector<bool> guards;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        auto end = text.find('\n', pos);
        if (end == std::string::npos)
            end = text.size();
        const auto line = TrimView(std::string_view(text).substr(pos, end - pos));
        pos = end + 1;
        const bool active = guards.empty() || guards.back();
        // Directives may be written "#include" or "#\tinclude" in Ray sources.
        std::string_view directive = line;
        if (StartsWithView(directive, "#"))
            directive = TrimView(directive.substr(1));
        if (StartsWithView(directive, "ifdef") || StartsWithView(directive, "ifndef")) {
            const bool ifndef = StartsWithView(directive, "ifndef");
            const bool parent = active;
            const auto name = TrimView(directive.substr(ifndef ? 6 : 5));
            const bool defined = defines.count(std::string(name)) != 0;
            guards.push_back(parent && (ifndef ? !defined : defined));
            continue;
        }
        if (StartsWithView(directive, "if")) {
            guards.push_back(active && EvaluateRayCondition(directive.substr(2), defines));
            continue;
        }
        if (StartsWithView(directive, "elif")) {
            if (!guards.empty())
                guards.back() = active && EvaluateRayCondition(directive.substr(4), defines);
            continue;
        }
        if (StartsWithView(directive, "else")) {
            if (!guards.empty())
                guards.back() = !guards.back();
            continue;
        }
        if (StartsWithView(directive, "endif")) {
            if (!guards.empty())
                guards.pop_back();
            continue;
        }
        if (!active)
            continue;
        if (StartsWithView(directive, "define")) {
            const auto body = TrimView(directive.substr(6));
            std::size_t split = 0;
            while (split < body.size() && !std::isspace(static_cast<unsigned char>(body[split])))
                ++split;
            const std::string name(body.substr(0, split));
            const auto value = TrimView(body.substr(split));
            if (!name.empty() && !value.empty()) {
                char* stop = nullptr;
                const auto number = std::strtoll(std::string(value).c_str(), &stop, 0);
                if (stop && *stop == '\0')
                    defines[name] = number;
            }
            continue;
        }
        if (!StartsWithView(directive, "include"))
            continue;
        const auto open = directive.find('"');
        const auto close = open == std::string_view::npos ? open : directive.find('"', open + 1);
        if (open == std::string_view::npos || close == std::string_view::npos)
            continue;
        const std::string relative(directive.substr(open + 1, close - open - 1));
        WalkIncludes(ResolveInclude(canonical.parent_path(), relative), defines, visited, declared);
    }
}

// Pass counting has two legitimate units, and ray.fx makes them differ:
//   declared = technique `pass` entries the FX compiler turns into programs
//              (declaration order, the unit MME reports as "31 pass");
//   executed = draws produced by `Pass=` commands in the scene script (script
//              order; SSSS passes run before ShadingTransparent).
// Two guard macros live in included libraries, not ray.conf:
//   Shader/ShadowMap.fxsub           -> #define SHADOW_BLUR_COUNT 6
//   Shader/PostProcessOcclusion.fxsub-> #define SSDO_BLUR_RADIUS 6
// Feeding only ray.conf skips ShadowBlurX/Y and SSDOBlurX/Y (4 script lines,
// 8 commands), which is exactly the old 71/27 number.
struct GoldenCounts {
    std::uint32_t commands = 0;
    std::uint32_t declared = 0;
    std::uint32_t executed = 0;
    std::size_t colorTargets = 0;
    std::size_t depthTargets = 0;
};

constexpr const char* kDeclaredOrder[] = {"ShadowMapGen",
                                          "ShadowBlurX",
                                          "ShadowBlurY",
                                          "SSDO",
                                          "SSDOBlurX",
                                          "SSDOBlurY",
                                          "ShadingOpacity",
                                          "ShadingTransparent",
                                          "SSSSStencilTest",
                                          "SSSSBlurX",
                                          "SSSSBlurY",
                                          "ShadingOpacityAlbedo",
                                          "ShadingOpacitySpecular",
                                          "GlareDetection",
                                          "BloomBlurX1",
                                          "BloomBlurY1",
                                          "BloomDownsampleX2",
                                          "BloomBlurX2",
                                          "BloomBlurY2",
                                          "BloomDownsampleX3",
                                          "BloomBlurX3",
                                          "BloomBlurY3",
                                          "BloomDownsampleX4",
                                          "BloomBlurX4",
                                          "BloomBlurY4",
                                          "BloomDownsampleX5",
                                          "BloomBlurX5",
                                          "BloomBlurY5",
                                          "GlareLightComp",
                                          "HDRTonemapping",
                                          "FXAA"};

constexpr const char* kExecutedOrder[] = {"ShadowMapGen",
                                          "ShadowBlurX",
                                          "ShadowBlurY",
                                          "SSDO",
                                          "SSDOBlurX",
                                          "SSDOBlurY",
                                          "ShadingOpacity",
                                          "SSSSStencilTest",
                                          "SSSSBlurX",
                                          "SSSSBlurY",
                                          "ShadingOpacityAlbedo",
                                          "ShadingOpacitySpecular",
                                          "ShadingTransparent",
                                          "GlareDetection",
                                          "BloomBlurX1",
                                          "BloomBlurY1",
                                          "BloomDownsampleX2",
                                          "BloomBlurX2",
                                          "BloomBlurY2",
                                          "BloomDownsampleX3",
                                          "BloomBlurX3",
                                          "BloomBlurY3",
                                          "BloomDownsampleX4",
                                          "BloomBlurX4",
                                          "BloomBlurY4",
                                          "BloomDownsampleX5",
                                          "BloomBlurX5",
                                          "BloomBlurY5",
                                          "GlareLightComp",
                                          "HDRTonemapping",
                                          "FXAA"};

int CheckOrder(const std::vector<std::string>& actual, const char* const* expected,
               std::size_t expectedCount) {
    CHECK(actual.size() == expectedCount);
    for (std::size_t i = 0; i < expectedCount; ++i)
        CHECK(actual[i] == expected[i]);
    return 0;
}

int CheckRayScriptGolden(RenderTextureHandle source) {
    const char* rayFx = std::getenv("MDS_RAY_FX");
    if (!rayFx) {
        std::printf("ray_structure_bloom: MDS_RAY_FX unset, skipping ray.fx golden parse\n");
        return 0;
    }
    const std::filesystem::path fxPath(rayFx);
    const auto root = fxPath.parent_path();
    std::string script, definesText, advanced, textures, bloomLib, shadowLib, occlusionLib;
    CHECK(ReadFile(fxPath, script));
    CHECK(ReadFile(root / "ray.conf", definesText));
    CHECK(ReadFile(root / "ray_advanced.conf", advanced));
    CHECK(ReadFile(root / "Shader" / "textures.fxsub", textures));
    CHECK(ReadFile(root / "Shader" / "PostProcessBloom.fxsub", bloomLib));
    CHECK(ReadFile(root / "Shader" / "ShadowMap.fxsub", shadowLib));
    CHECK(ReadFile(root / "Shader" / "PostProcessOcclusion.fxsub", occlusionLib));
    // Keep the two library-provided guard macros honest instead of trusting a
    // constant in this test.
    CHECK(shadowLib.find("#define SHADOW_BLUR_COUNT 6") != std::string::npos);
    CHECK(occlusionLib.find("define SSDO_BLUR_RADIUS 6") != std::string::npos);

    RayDefines defines;
    ParseRayDefines(definesText, defines);
    ParseRayDefines(advanced, defines);
    const auto parse = [&](const RayDefines& values, RayScriptIr& ir, GoldenCounts& counts) {
        std::string reason;
        if (!ParseRayScript(script, values, ir, reason)) {
            std::printf("ray_structure_bloom: script parse failed: %s\n", reason.c_str());
            return false;
        }
        counts.commands = ir.commandCount;
        counts.declared = static_cast<std::uint32_t>(ir.declaredPasses.size());
        counts.executed = static_cast<std::uint32_t>(ir.passes.size());
        counts.colorTargets = ir.ColorTargetCount();
        counts.depthTargets = ir.DepthTargetCount();
        return true;
    };

    // ray.conf alone: the include-provided guard macros are undefined, so the
    // ShadowBlur/SSDOBlur entries disappear. Kept as a documented case so the
    // old 71/27 figure can never be mistaken for a unit mismatch again.
    RayScriptIr confOnly;
    GoldenCounts confCounts;
    CHECK(parse(defines, confOnly, confCounts));
    std::printf("ray.fx ray.conf only: commands=%u declared=%u executed=%u color=%zu\n",
                confCounts.commands, confCounts.declared, confCounts.executed,
                confCounts.colorTargets);
    CHECK(confCounts.commands == 71);
    CHECK(confCounts.declared == 29);
    CHECK(confCounts.executed == 27);
    CHECK(confCounts.colorTargets == 17);
    CHECK(confCounts.depthTargets == 1);

    // Full expand: the two library macros are active, which is what the FX
    // compiler sees and what MME reports as 79 commands / 31 pass.
    RayScriptIr ir;
    RayDefines expanded = defines;
    expanded["SHADOW_BLUR_COUNT"] = 6;
    expanded["SSDO_BLUR_RADIUS"] = 6;
    GoldenCounts counts;
    CHECK(parse(expanded, ir, counts));
    std::printf("ray.fx expanded: commands=%u declared=%u executed=%u color=%zu depth=%zu\n",
                counts.commands, counts.declared, counts.executed, counts.colorTargets,
                counts.depthTargets);
    CHECK(counts.commands == 79);
    CHECK(counts.declared == 31);
    CHECK(counts.executed == 31);
    // Distinct target names bound by the executed script. MME's "18" counts
    // declarations in textures.fxsub + the bloom library only; the two blur
    // temp targets below are declared in ShadowMap.fxsub and
    // PostProcessOcclusion.fxsub, so the script-bound set is 19.
    // Two named constants, two units: B = names bound by the executed script,
    // A = names declared by ray.fx + its include chain (walked with guards).
    const std::size_t scriptBoundColorTargets = counts.colorTargets;
    CHECK(scriptBoundColorTargets == 19);
    CHECK(counts.depthTargets == 1);

    DeclaredTargets declared;
    std::set<std::filesystem::path> visited;
    WalkIncludes(fxPath, expanded, visited, declared);
    std::printf("declared via includes: color=%zu depth=%zu (files=%zu)\n", declared.color.size(),
                declared.depth.size(), visited.size());
    const std::size_t declaredColorTargets = declared.color.size();
    // A = 31 declarations across the include chain (textures.fxsub, the bloom
    // and lensflare libraries, ShadowMap.fxsub, PostProcessOcclusion.fxsub, ...).
    CHECK(declaredColorTargets == 31);
    CHECK(declared.depth.size() == 1);
    CHECK(declaredColorTargets >= scriptBoundColorTargets);
    // The critical direction: a target the script binds but no declaration
    // provides would have no format to create. Must be empty.
    for (const auto& target : ir.targets) {
        if (target.kind != RayTargetKind::Color)
            continue;
        const bool found = std::find(declared.color.begin(), declared.color.end(), target.name) !=
                           declared.color.end();
        if (!found)
            std::printf("ray_structure_bloom: bound but not declared: %s\n", target.name.c_str());
        CHECK(found);
    }
    // Harmless redundancy: declared but never bound in this configuration.
    std::vector<std::string> unused;
    for (const auto& name : declared.color)
        if (std::find_if(ir.targets.begin(), ir.targets.end(), [&](const RayTargetDecl& t) {
                return t.kind == RayTargetKind::Color && t.name == name;
            }) == ir.targets.end())
            unused.push_back(name);
    std::printf("declared but unbound (%zu):", unused.size());
    for (const auto& name : unused)
        std::printf(" %s", name.c_str());
    std::printf("\n");
    // Declared-but-unbound is a known, harmless class: G-buffer and light maps
    // are produced by material/offscreen turns, the outline chain is disabled
    // here, and DownsampleMap2nd only exists for star/flare modes.
    CHECK(unused.size() == 12);
    for (const char* name : {"Gbuffer3RT", "LightSpecMap", "OutlineTempMap", "DownsampleMap2nd"})
        CHECK(std::find(unused.begin(), unused.end(), name) != unused.end());
    CHECK(ir.UndeclaredPasses().empty());
    CHECK(CheckOrder(ir.declaredPasses, kDeclaredOrder, 31) == 0);
    std::vector<std::string> executed;
    executed.reserve(ir.passes.size());
    for (const auto& pass : ir.passes)
        executed.push_back(pass.name);
    CHECK(CheckOrder(executed, kExecutedOrder, 31) == 0);
    CHECK(ir.FindTarget("ShadowMapTemp") >= 0);
    CHECK(ir.FindTarget("SSDOMapTemp") >= 0);

    // The parsed IR must drive the lowering, not only the counts: the three
    // bloom targets carry the real declarations from PostProcessBloom.fxsub.
    std::vector<RayTargetDecl> declarations;
    std::string reason;
    ParseRayTargetDeclarations(textures, declarations, reason);
    ParseRayTargetDeclarations(bloomLib, declarations, reason);
    MergeRayTargetDeclarations(declarations, ir);
    for (std::size_t i = 0; i < RayBloomPassCount(); ++i) {
        const int index = ir.FindTarget(RayBloomWriteTarget(i));
        CHECK(index >= 0);
        const auto& target = ir.targets[static_cast<std::size_t>(index)];
        CHECK(target.scaleX == 0.5f && target.scaleY == 0.5f);
        GraphicsFormat format = GraphicsFormat::Rgba8Unorm;
        CHECK(ParseRayGraphicsFormat(target.format, format));
        CHECK(format == GraphicsFormat::Rgba16Float);
    }
    CHECK(ValidateRayBloomSlice(ir, reason));

    RenderGraph graph;
    CHECK(graph.Begin(reason));
    RayBloomSliceDesc description;
    description.source = source;
    description.width = 64;
    description.height = 64;
    RayBloomSliceResult slice;
    CHECK(AddRayBloomSlicePasses(graph, ir, description, slice, reason));
    CHECK(slice.passCount == 3);
    CHECK(slice.depthBound);
    return 0;
}

} // namespace

int main() {
    std::string reason;
    // The Null device accepts one offscreen submission per instance (its ready
    // flag only clears on Present), so each submitting frame gets its own host;
    // compile-only checks can share the last one.
    auto host = GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Null, reason);
    if (!host) {
        std::printf("ray_structure_bloom: null host unavailable: %s\n", reason.c_str());
        return 77;
    }

    // Truncating ratio sizing: 65 * 0.5 is 32, the same integer conversion MME
    // applies to ViewportRatio targets.
    CHECK(RayScaledExtent(64, 0.5f) == 32);
    CHECK(RayScaledExtent(65, 0.5f) == 32);
    CHECK(RayScaledExtent(1, 0.5f) == 1);
    CHECK(RayScaledExtent(0, 0.5f) == 0);

    if (const auto result = CheckConditionals())
        return result;

    const auto source = Graphics::CreateRenderTexture(Color16f(64, 64), reason);
    CHECK(source);

    // 1) Three slice passes, then the RGBA8 composite that closes the chain:
    //    a RenderGraph final output must be RGBA8, so the ray frame always ends
    //    with a tone-map/backbuffer pass.
    {
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        RayBloomSliceDesc description;
        description.source = source;
        description.width = 64;
        description.height = 64;
        RayBloomSliceResult slice;
        CHECK(AddRayBloomSlicePasses(graph, BloomFixtureIr(), description, slice, reason));
        CHECK(slice.passCount == 3);
        CHECK(slice.depthBound); // script binds DepthBuffer; the slice elides it
        CHECK(slice.downsample && slice.blurTemp && slice.bloom);

        const auto finalTarget = Graphics::CreateRenderTexture(Color8(64, 64), reason);
        CHECK(finalTarget);
        const auto finalHandle = graph.ImportTexture(finalTarget);
        auto composite = graph.AddPass("Composite");
        composite.ReadTexture(slice.bloom);
        composite.UseColorBuffer(finalHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
        graph.SetFinalOutput(finalHandle);
        CHECK(graph.End(reason));

        CommandBuffer commands;
        RenderTextureHandle compiled;
        if (!graph.Compile(commands, compiled, reason)) {
            std::printf("ray_structure_bloom: compile failed: %s\n", reason.c_str());
            return 1;
        }
        const auto stats = graph.Stats();
        CHECK(stats.declaredPasses == 4); // three slice passes + test composite
        CHECK(stats.compiledPasses == 4);
        CHECK(stats.culledPasses == 0);
        CHECK(stats.transientTextures == 3); // DownsampleMap1st, Temp, BloomMap1st
        CHECK(stats.colorAttachments == 4);

        GraphicsFence fence;
        CHECK(host->SubmitCommandBuffer(commands, &fence, reason));
        CHECK(fence.Wait(5000));
        RenderTargetReadback readback;
        CHECK(host->ReadTarget(compiled, readback, reason));
        CHECK(readback.width == 64 && readback.height == 64);
        CHECK(!readback.bytes.empty() && readback.bytes[0] == 0 && readback.bytes[1] == 0 &&
              readback.bytes[2] == 0);
        Graphics::Destroy(finalTarget);
    }

    // 1b) Pixel-harness interface: caller-owned targets are imported instead of
    //     allocated, so a pixel harness can read each intermediate back (ratio
    //     size 64 * 0.5 = 32) after closing the frame with its own RGBA8 pass.
    {
        RenderTextureHandle targets[3] = {Graphics::CreateRenderTexture(Color16f(32, 32), reason),
                                          Graphics::CreateRenderTexture(Color16f(32, 32), reason),
                                          Graphics::CreateRenderTexture(Color16f(32, 32), reason)};
        CHECK(targets[0] && targets[1] && targets[2]);
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        RayBloomSliceDesc description;
        description.source = source;
        description.width = 64;
        description.height = 64;
        for (std::size_t i = 0; i < 3; ++i)
            description.importedTargets[i] = targets[i];
        RayBloomSliceResult slice;
        CHECK(AddRayBloomSlicePasses(graph, BloomFixtureIr(), description, slice, reason));
        graph.SetFinalOutput(slice.bloom);
        CHECK(graph.End(reason));
        CommandBuffer commands;
        RenderTextureHandle compiled;
        // BloomMap1st is RGBA16F and cannot be the graph final output; the pixel
        // harness closes the frame with its own RGBA8 pass. Compiling here is
        // enough to prove the imports resolve and nothing was allocated.
        CHECK(!graph.Compile(commands, compiled, reason));
        CHECK(graph.Stats().transientTextures == 0);
        for (std::size_t i = 0; i < 3; ++i)
            Graphics::Destroy(targets[i]);
    }

    // 2) Culling counterexample: consuming BloomMap1stTemp instead of the blur
    //    result makes the third pass dead, and its transient is not allocated.
    {
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        RayBloomSliceDesc description;
        description.source = source;
        description.width = 64;
        description.height = 64;
        RayBloomSliceResult slice;
        CHECK(AddRayBloomSlicePasses(graph, BloomFixtureIr(), description, slice, reason));

        const auto finalTarget = Graphics::CreateRenderTexture(Color8(64, 64), reason);
        CHECK(finalTarget);
        const auto finalHandle = graph.ImportTexture(finalTarget);
        auto composite = graph.AddPass("Composite");
        composite.ReadTexture(slice.blurTemp);
        composite.UseColorBuffer(finalHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
        graph.SetFinalOutput(finalHandle);
        CHECK(graph.End(reason));

        CommandBuffer commands;
        RenderTextureHandle compiled;
        if (!graph.Compile(commands, compiled, reason)) {
            std::printf("ray_structure_bloom: compile failed: %s\n", reason.c_str());
            return 1;
        }
        const auto stats = graph.Stats();
        CHECK(stats.declaredPasses == 4);
        CHECK(stats.culledPasses == 1);
        CHECK(stats.compiledPasses == 3);
        CHECK(stats.transientTextures == 2);
        Graphics::Destroy(finalTarget);
    }

    // 3) Whole-slice failure: a missing tail pass rejects the slice before any
    //    graph mutation, so the caller can fall back for the entire frame.
    {
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        RayScriptIr broken = BloomFixtureIr();
        broken.passes.pop_back();
        broken.steps.pop_back();
        broken.steps.pop_back();
        RayBloomSliceDesc description;
        description.source = source;
        description.width = 64;
        description.height = 64;
        RayBloomSliceResult slice;
        CHECK(!AddRayBloomSlicePasses(graph, broken, description, slice, reason));
        CHECK(!reason.empty());
        CHECK(graph.Stats().declaredPasses == 0);
        CHECK(graph.Stats().transientTextures == 0);
    }

    // 4) A 16F target cannot be the graph final output: Compile must reject it
    //    instead of emitting a half frame.
    {
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        RayBloomSliceDesc description;
        description.source = source;
        description.width = 64;
        description.height = 64;
        RayBloomSliceResult slice;
        CHECK(AddRayBloomSlicePasses(graph, BloomFixtureIr(), description, slice, reason));
        graph.SetFinalOutput(slice.bloom);
        CHECK(graph.End(reason));
        CommandBuffer commands;
        RenderTextureHandle compiled;
        CHECK(!graph.Compile(commands, compiled, reason));
        CHECK(reason.find("invalid_final_color") != std::string::npos);
    }

    if (const auto golden = CheckRayScriptGolden(source))
        return golden;

    Graphics::Destroy(source);
    std::puts("ray_structure_bloom passed");
    return 0;
}
