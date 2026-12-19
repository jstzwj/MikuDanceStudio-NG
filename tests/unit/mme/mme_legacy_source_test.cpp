#include "../../../third_party/mmeffect/include/mme_legacy_api.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x))                                                                                  \
            throw std::runtime_error(std::to_string(__LINE__) + ": " #x);                          \
    } while (false)
int main() try {
    std::ifstream file(std::string(MDS_TEST_SOURCE_DIR) +
                       "/assets/effects/portable/LegacyMaterial.fx");
    const std::string source{std::istreambuf_iterator<char>(file),
                             std::istreambuf_iterator<char>()};
    CHECK(!source.empty());
    MmeLegacyProgram program;
    std::string reason, hlsl;
    CHECK(MmeLegacyImport(source, program, reason));
    CHECK(program.variables.size() == 11 && program.samplers.size() == 1 &&
          program.passes.size() == 2);
    CHECK(program.samplers[0].name == "ColorSampler" && program.samplers[0].texture == "Albedo" &&
          program.samplers[0].semantic == "MATERIALTEXTURE");
    CHECK(program.hlsl.find("tex2D (") == std::string::npos);
    CHECK(program.hlsl.find("uint TintEnabled") != std::string::npos);
    MmeLegacyDiagnostic diagnostic;
    CHECK(!MmeLegacyImport(
        "#line 42 \"fixture.fxsub\"\nfloat4 value = 1;\ntechnique T { pass P { Bad 0; } }", program,
        reason, &diagnostic));
    CHECK(reason == "MME_legacy_syntax" && diagnostic.file == "fixture.fxsub" &&
          diagnostic.line == 43 && diagnostic.token == "0" && diagnostic.technique == "T" &&
          diagnostic.pass == "P" && diagnostic.message == "expected =");
    CHECK(!MmeLegacyImport("#line 9 \"comment.fx\"\n/*", program, reason, &diagnostic));
    CHECK(reason == "MME_legacy_unclosed_comment" && diagnostic.line == 9 &&
          diagnostic.file == "comment.fx" && diagnostic.column == 1);
    CHECK(!MmeLegacyImport("#line 7 \"C:\\\\effects\\\\source.fx\"\n/*", program, reason,
                           &diagnostic));
    CHECK(diagnostic.file == "C:\\effects\\source.fx" && diagnostic.line == 7);
    CHECK(MmeLegacyImport(source, program, reason, &diagnostic) && diagnostic.stage.empty());
    std::vector<MmeLegacyInput> inputs;
    CHECK(MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason));
    CHECK(inputs.size() == 3 && inputs[1].semantic == "NORMAL");
    CHECK(hlsl.find("SV_POSITION") != std::string::npos &&
          hlsl.find("SV_Target0") != std::string::npos);
    const auto rejects = [&](std::string text, const std::string& expected) {
        MmeLegacyProgram invalid;
        CHECK(!MmeLegacyImport(text, invalid, reason));
        if (reason != expected)
            std::fprintf(stderr, "expected %s, got %s\n", expected.c_str(), reason.c_str());
        CHECK(reason == expected && invalid.hlsl.empty());
    };
    const auto replace = [&](const char* from, const char* to) {
        auto text = source;
        const auto at = text.find(from);
        CHECK(at != std::string::npos);
        text.replace(at, std::string(from).size(), to);
        return text;
    };
    const auto sine =
        replace("return color;",
                "color.xy += sin(f.uv); color.r += sin(dot(f.uv, float2(34.483,89.637)));"
                "color.b += sin(sin(f.n.z)) + sin(12345.0) + sin(Exposure); return color;");
    CHECK(MmeLegacyImport(sine, program, reason));
    CHECK(MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason));
    CHECK(hlsl.find("mdsLegacySin ( f . uv )") != hlsl.npos &&
          hlsl.find("mdsLegacySin ( mdsLegacySineDot ( f . uv") != hlsl.npos &&
          hlsl.find("mdsLegacySin ( mdsLegacySin ( f . n . z )") != hlsl.npos);
    CHECK(hlsl.find("sin ( 12345.0 )") != hlsl.npos && hlsl.find("sin ( Exposure )") != hlsl.npos);
    CHECK(MmeLegacyImport("float sin(float x) { return x; }\n" + sine, program, reason));
    CHECK(program.hlsl.find("mdsLegacySin") == program.hlsl.npos);
    CHECK(MmeLegacyImport("float dot(float2 a,float2 b) { return a.x*b.y; }\n" + sine, program,
                          reason));
    CHECK(program.hlsl.find("mdsLegacySineDot") == program.hlsl.npos);
    const std::string uniformBasis =
        "float3 MakeBasis(float3 v,float scale) {"
        "float3 axis=cross(float3(0,0,1),v); if(any(axis)) axis=normalize(axis);"
        "float3x3 basis=float3x3(axis.x,0,0,axis.y,0,0,axis.z,0,1);"
        "return mul(-v*scale,basis); }\n"
        "static float3 uniformRow=MakeBasis(float3(.5,1,0),Exposure);\n";
    const auto usesRow = replace("return color;", "return color + uniformRow.x;");
    CHECK(MmeLegacyImport(uniformBasis + usesRow, program, reason));
    CHECK(program.hlsl.find("mdsLegacyUniformBasis ( - v * scale , basis )") != program.hlsl.npos);
    CHECK(program.hlsl.find("mdsLegacyUniformAxis ( axis )") != program.hlsl.npos);
    CHECK(MmeLegacyImport("float3 normalize(float3 v) { return v; }\n" + uniformBasis + usesRow,
                          program, reason));
    CHECK(program.hlsl.find("mdsLegacyUniformAxis") == program.hlsl.npos);
    const auto varyingBasis =
        replace("return color;", "return color + MakeBasis(f.n, Exposure).x + uniformRow.x;");
    CHECK(MmeLegacyImport(uniformBasis + varyingBasis, program, reason));
    CHECK(program.hlsl.find("mdsLegacyUniformBasis") == program.hlsl.npos);
    CHECK(program.hlsl.find("mdsLegacyUniformAxis") == program.hlsl.npos);
    CHECK(
        MmeLegacyImport("float3 mul(float3 v,float3x3 m) { return v; }\n" + uniformBasis + usesRow,
                        program, reason));
    CHECK(program.hlsl.find("mdsLegacyUniformBasis") == program.hlsl.npos);
    const auto hash =
        replace("return color;", "color.r += frac(dot(f.n, float3(2,3,5)));"
                                 "color.g += frac(dot(f.uv, float2(2,3)));"
                                 "color.b += frac(dot(f.n, float3(2,3,5)) + 1); return color;");
    CHECK(MmeLegacyImport(hash, program, reason));
    CHECK(program.hlsl.find("frac ( mdsLegacyFractionDot3 ( f . n") != program.hlsl.npos);
    CHECK(program.hlsl.find("frac ( dot ( f . uv") != program.hlsl.npos);
    CHECK(program.hlsl.find("frac ( dot ( f . n") != program.hlsl.npos);
    CHECK(MmeLegacyImport("float frac(float x) { return x; }\n" + hash, program, reason));
    CHECK(program.hlsl.find("mdsLegacyFractionDot3") == program.hlsl.npos);
    const auto defaulted =
        replace("float4 PixelMain(", "float3 Defaulted(float3 color, float range = max(6.0, 1.0)) "
                                     "{ return color / range; }\nfloat4 PixelMain(");
    auto called = defaulted;
    const auto pixel = called.find("float4 PixelMain(");
    const auto body = called.find('{', pixel);
    CHECK(pixel != called.npos && body != called.npos);
    called.insert(body + 1, "float3 adjusted = Defaulted(float3(1, 1, 1));");
    CHECK(MmeLegacyDescribe(called, program, reason));
    CHECK(MmeLegacyImport(called, program, reason));
    CHECK(program.functions.at("Defaulted").prototype.find("max") != std::string::npos &&
          program.functions.at("Defaulted").signature.find('=') == std::string::npos);
    CHECK(MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason));
    rejects("float F(out float n = 1) { return n; }\n" + source, "MME_legacy_default_argument");
    rejects("float F(float n = 1, float m) { return n; }\n" + source,
            "MME_legacy_default_argument");
    rejects("float F(float n =) { return n; }\n" + source, "MME_legacy_default_argument");
    // FX9 BORDER addressing has a representable equivalent on DX9 and every RHI
    // backend; a non-zero border color still has no portable mapping.
    CHECK(MmeLegacyImport(replace("AddressV=WRAP", "AddressV=BORDER"), program, reason));
    rejects(replace("AddressV=WRAP", "AddressV=BORDER; BorderColor=0.5"),
            "MME_legacy_sampler_border_color");
    rejects(replace("MipFilter=LINEAR", "MipFilter=NONE"), "MME_legacy_sampler_filter");
    rejects(replace("sampler2D ColorSampler", "samplerCUBE ColorSampler"),
            "MME_legacy_parameter_type");
    rejects(replace("tex2D(ColorSampler,", "tex2D(OtherSampler,"), "MME_legacy_texture_intrinsic");
    rejects(replace("float4 UserTint", "float4x3 UserTint"), "MME_legacy_parameter_type");
    CHECK(MmeLegacyDescribe("static float3x3 rotation = (float3x3)0;\n" + source, program, reason));
    CHECK(program.variables.front().immutable && program.variables.front().rows == 3 &&
          program.variables.front().columns == 3);
    rejects(source + "\n/*", "MME_legacy_unclosed_comment");
    rejects(source + "\nfloat Other,Also;", "MME_legacy_syntax");
    rejects("#include \"missing.fxsub\"\n" + source, "MME_legacy_preprocessor_directive");
    CHECK(MmeLegacyImport(source, program, reason));
    program.functions["PixelMain"].body += " f . p ;";
    CHECK(!MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason));
    CHECK(reason == "MME_legacy_pixel_position_read");
    CHECK(MmeLegacyImport(source, program, reason));
    program.functions["PixelMain"].body += " Helper ( f ) ;";
    CHECK(!MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason));
    CHECK(reason == "MME_legacy_pixel_input_escape");
    CHECK(MmeLegacyImport(source, program, reason));
    program.structures["Fragment"][1].semantic = "COLOR0";
    CHECK(!MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason));
    CHECK(reason == "MME_legacy_varying_semantic");
    CHECK(MmeLegacyImport(source, program, reason));
    program.functions["PixelMain"].parameters[0].direction = "inout";
    CHECK(!MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason));
    CHECK(reason == "MME_legacy_pixel_inout");
    CHECK(MmeLegacyImport(source, program, reason));
    program.structures["Fragment"][2].semantic = program.structures["Fragment"][1].semantic;
    CHECK(!MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason));
    CHECK(reason == "MME_legacy_varying_layout");
    CHECK(MmeLegacyImport(source, program, reason));
    program.functions["PixelMain"].semantic = "COLOR1";
    CHECK(!MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason));
    CHECK(reason == "MME_legacy_pixel_output_layout");
    std::ifstream sceneFile(std::string(MDS_TEST_SOURCE_DIR) +
                            "/assets/effects/portable/LegacyScene.fx");
    const std::string scene{std::istreambuf_iterator<char>(sceneFile),
                            std::istreambuf_iterator<char>()};
    CHECK(MmeLegacyImportScene(scene, program, reason));
    CHECK(program.scene && program.passes.size() == 2 && program.textures.size() == 4);
    CHECK(MmeLegacySamplers(program, program.passes[0]) == std::vector<unsigned>{0});
    CHECK(MmeLegacySamplers(program, program.passes[1]) == std::vector<unsigned>{1});
    CHECK(MmeLegacySamplers(program, program.passes[0], true).empty());
    CHECK(MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason));
    auto badScene = scene;
    const auto draw = badScene.find("Draw=Buffer;");
    badScene.replace(draw, 12, "Draw=Geometry;");
    CHECK(!MmeLegacyImportScene(badScene, program, reason));
    std::ifstream sharedFile(std::string(MDS_TEST_SOURCE_DIR) +
                             "/assets/effects/portable/LegacySharedMaterial.fx");
    const std::string shared{std::istreambuf_iterator<char>(sharedFile),
                             std::istreambuf_iterator<char>()};
    CHECK(MmeLegacyImport(shared, program, reason));
    CHECK(program.samplers.size() == 2 && program.samplers[0].semantic == "RENDERCOLORTARGET");
    for (const auto* name : {"DefaultEffectScene.fx", "NestedScene.fx", "LegacyChildMaterial.fx",
                             "LegacyLeafMaterial.fx", "LegacyMrtMaterial.fx", "LegacyMrtScene.fx",
                             "LegacyMaterialMap.fx", "LegacyMaterialMapScene.fx"}) {
        std::ifstream fixture(std::string(MDS_TEST_SOURCE_DIR) + "/assets/effects/portable/" +
                              name);
        const std::string text{std::istreambuf_iterator<char>(fixture),
                               std::istreambuf_iterator<char>()};
        const bool scene = std::string(name).find("Scene") != std::string::npos;
        if (!(scene ? MmeLegacyImportScene(text, program, reason)
                    : MmeLegacyImport(text, program, reason)))
            throw std::runtime_error(std::string(name) + ": " + reason);
        if (std::string(name) == "LegacyMaterialMap.fx") {
            CHECK(program.overloads.at("Scale").size() == 1);
            CHECK(program.hlsl.find("Unused") == std::string::npos);
            CHECK(program.hlsl.find("weights [ 2 ]") != std::string::npos);
            CHECK(program.samplers[0].anisotropicMin && program.samplers[0].anisotropicMag &&
                  program.samplers[0].anisotropicMip && program.samplers[0].maxAnisotropy == 16);
            auto active = text;
            const auto call = active.find("color=tex2D(Albedo,uv)");
            CHECK(call != std::string::npos);
            active.replace(call, std::string("color=tex2D(Albedo,uv)").size(),
                           "color=Unused(Albedo,uv)");
            rejects(active, "MME_legacy_texture_intrinsic");
            auto invalid = text;
            invalid.replace(invalid.find("weights[2]"), 10, "weights[257]");
            rejects(invalid, "MME_legacy_array_extent");
            invalid = text;
            invalid.replace(invalid.find("MaxAnisotropy=16"), 16, "MaxAnisotropy=17");
            rejects(invalid, "MME_legacy_sampler_anisotropy");
            invalid = text;
            invalid.erase(invalid.find("MaxAnisotropy=16;"), 17);
            rejects(invalid, "MME_legacy_sampler_anisotropy_missing");
        }
        for (const auto& pass : program.passes) {
            std::vector<unsigned> outputs;
            CHECK(MmeLegacyShader(program, pass, hlsl, inputs, reason, &outputs));
            const bool mrt = std::string(name) == "LegacyMrtMaterial.fx" ||
                             (std::string(name) == "LegacyMrtScene.fx" && pass.name == "Split");
            CHECK(outputs == (std::string(name) == "LegacyMaterialMap.fx"
                                  ? std::vector<unsigned>{4, 4, 4, 4}
                              : mrt ? std::vector<unsigned>{4, 4}
                                    : std::vector<unsigned>{4}));
            if (mrt) {
                auto invalid = program;
                if (invalid.structures.count("Gbuffer"))
                    invalid.structures["Gbuffer"][0].semantic = "COLOR0";
                else
                    invalid.functions["split"].parameters[1].semantic = "COLOR0";
                CHECK(!MmeLegacyShader(invalid, pass, hlsl, inputs, reason, &outputs));
                CHECK(reason == "MME_legacy_pixel_output_layout");
            }
        }
    }
    const std::string fourOutputs = R"(
struct V { float4 p:POSITION; float2 uv:TEXCOORD0; };
V vs(float4 p:POSITION,float2 uv:TEXCOORD0) { V v;v.p=p;v.uv=uv;return v; }
float4 ps(V v,out float2 c:COLOR2,out float a:COLOR,out float3 b:COLOR1):COLOR3 {
    a=v.uv.x;b=float3(1,2,3);c=v.uv;return float4(1,2,3,4);
}
technique Main { pass P { VertexShader=compile vs_3_0 vs();PixelShader=compile ps_3_0 ps(); } }
)";
    CHECK(MmeLegacyImport(fourOutputs, program, reason));
    std::vector<unsigned> outputs;
    CHECK(MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason, &outputs));
    CHECK(outputs == (std::vector<unsigned>{1, 3, 2, 4}));
    program.functions["ps"].semantic = "COLOR4";
    CHECK(!MmeLegacyShader(program, program.passes[0], hlsl, inputs, reason, &outputs));
    CHECK(reason == "MME_legacy_pixel_output_layout");
    CHECK(outputs ==
          (std::vector<unsigned>{1, 3, 2, 4})); // Failed export leaves the last result intact.
    std::puts(
        "PASS FX9 source import: entries, declarations, samplers, stage wrappers and unsupported syntax");
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
