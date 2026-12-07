// Strict-import walls that gate ray.fx: scene target annotations, per-pass
// sampler budget, uniform parameters, compile arguments, border addressing and
// pass-local sampler binding. Each case is a small FX9 fixture, not a Ray asset.
#include "mikudancestudio/mme_frontend.hpp"
#include "mikudancestudio/tool_process.hpp"
#include "mme_legacy_api.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mikudancestudio::mme;
namespace fs = std::filesystem;

static void Check(bool value, const std::string& reason) {
    if (!value)
        throw std::runtime_error(reason);
}
static void Write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(text.data(), std::streamsize(text.size()));
    Check(bool(out), "write " + path.u8string());
}
static std::string Import(const std::string& source, bool scene) {
    MmeLegacyProgram program;
    std::string reason;
    const bool ok = scene ? MmeLegacyImportScene(source, program, reason)
                          : MmeLegacyImport(source, program, reason);
    return ok ? std::string{} : (reason.empty() ? "failed" : reason);
}

// Material fixture with `declared` samplers and `used` of them reached from the
// pixel entry; `border` switches addressing and carries a zero border color.
static std::string MaterialSource(unsigned declared, unsigned used, bool border) {
    const char* address = border ? "BORDER" : "WRAP";
    const char* borderColor = border ? " BorderColor = 0.0;" : "";
    std::string text = "float4x4 Transform : WORLDVIEWPROJECTION;\n"
                       "texture Albedo : MATERIALTEXTURE;\n";
    for (unsigned i = 0; i < declared; ++i)
        text += "sampler S" + std::to_string(i) +
                " = sampler_state { texture = <Albedo>; MinFilter = LINEAR; MagFilter = LINEAR; "
                "MipFilter = LINEAR; AddressU = " +
                address + "; AddressV = " + address + ";" + borderColor + " };\n";
    text += "struct In { float4 Position : POSITION; float2 Uv : TEXCOORD0; };\n"
            "struct Out { float4 Position : POSITION; float2 Uv : TEXCOORD0; };\n"
            "Out VertexMain(float4 Position : POSITION, float2 Uv : TEXCOORD0) {\n"
            "  Out o; o.Position = mul(Position, Transform); o.Uv = Uv; return o;\n"
            "}\n"
            "float4 PixelMain(Out i) : COLOR {\n"
            "  float4 sum = 0;\n";
    for (unsigned i = 0; i < used; ++i)
        text += "  sum += tex2D(S" + std::to_string(i) + ", i.Uv);\n";
    text += "  return sum;\n"
            "}\n"
            "technique Main < string MMDPass = \"object\"; > {\n"
            "  pass DrawObject {\n"
            "    VertexShader = compile vs_3_0 VertexMain();\n"
            "    PixelShader = compile ps_3_0 PixelMain();\n"
            "  }\n"
            "}\n";
    return text;
}

// Pixel entry takes its sampler and a vector from the pass compile arguments.
static const char* kArgumentSource =
    "float4x4 Transform : WORLDVIEWPROJECTION;\n"
    "texture Albedo : MATERIALTEXTURE;\n"
    "sampler AlbedoSamp = sampler_state { texture = <Albedo>; MinFilter = LINEAR; "
    "MagFilter = LINEAR; MipFilter = LINEAR; AddressU = WRAP; AddressV = WRAP; };\n"
    "struct In { float4 Position : POSITION; float2 Uv : TEXCOORD0; };\n"
    "struct Out { float4 Position : POSITION; float2 Uv : TEXCOORD0; };\n"
    "Out VertexMain(float4 Position : POSITION, float2 Uv : TEXCOORD0) {\n"
    "  Out o; o.Position = mul(Position, Transform); o.Uv = Uv; return o;\n"
    "}\n"
    "float4 PixelMain(Out i, uniform sampler source, uniform float2 offset) : COLOR {\n"
    "  return tex2Dlod(source, float4(i.Uv + offset, 0, 0));\n"
    "}\n"
    "technique Main < string MMDPass = \"object\"; > {\n"
    "  pass DrawObject {\n"
    "    VertexShader = compile vs_3_0 VertexMain();\n"
    "    PixelShader = compile ps_3_0 PixelMain(AlbedoSamp, float2(0.25,0.5));\n"
    "  }\n"
    "}\n";

static const char* kSceneSource =
    "float4x4 Transform : WORLDVIEWPROJECTION;\n"
    "float Script : STANDARDSGLOBAL < string SCRIPTCLASS = \"scene\"; "
    "string SCRIPTORDER = \"postprocess\"; string SCRIPTOUTPUT = \"color\"; >;\n"
    "texture SceneColor : RENDERCOLORTARGET <\n"
    "  string Description = \"capture\";\n"
    "  int2 Dimensions = {64, 32};\n"
    "  bool Antialias = false;\n"
    "  string Format = \"A8R8G8B8\";\n"
    ">;\n"
    "sampler SceneSamp = sampler_state { texture = <SceneColor>; MinFilter = POINT; "
    "MagFilter = POINT; MipFilter = NONE; AddressU = CLAMP; AddressV = CLAMP; };\n"
    "struct In { float4 Position : POSITION; float2 Uv : TEXCOORD0; };\n"
    "struct Out { float4 Position : POSITION; float2 Uv : TEXCOORD0; };\n"
    "Out VertexMain(float4 Position : POSITION, float2 Uv : TEXCOORD0) {\n"
    "  Out o; o.Position = mul(Position, Transform); o.Uv = Uv; return o;\n"
    "}\n"
    "float4 PixelMain(Out i) : COLOR { return tex2D(SceneSamp, i.Uv); }\n"
    "technique Post {\n"
    "  pass Draw < string SCRIPT = \"Draw=Buffer;\"; > {\n"
    "    VertexShader = compile vs_3_0 VertexMain();\n"
    "    PixelShader = compile ps_3_0 PixelMain();\n"
    "  }\n"
    "}\n";

static bool CompilePass(const MmeLegacyProgram& program, const fs::path& dxc,
                        const fs::path& output, std::string& reason, std::string* hlslOut) {
    MmeLegacyPacking packing;
    if (!MmeLegacyPack(program, packing, reason))
        return false;
    MmeLegacyProgram modern;
    std::vector<unsigned> slots;
    if (!MmeLegacyGeneratePass(program, program.passes.at(0), packing, modern, slots, reason))
        return false;
    std::string hlsl;
    std::vector<MmeLegacyInput> inputs;
    std::vector<unsigned> colors;
    if (!MmeLegacyShader(modern, program.passes.at(0), hlsl, inputs, reason, &colors))
        return false;
    const auto module = output / "wall_module.hlsl";
    Write(module, hlsl);
    if (hlslOut)
        *hlslOut = hlsl;
    for (const char* stage : {"vs", "ps"}) {
        const auto spv = output / ("wall_module." + std::string(stage) + ".spv");
        fs::remove(spv);
        // Shell-free invocation: cmd.exe mangles quoted command lines and
        // POSIX quoting never works there, so both hosts use the production
        // process helper instead.
        mikudancestudio::platform::ToolWorkspace workspace;
        std::string diagnostic;
        const std::vector<std::string> arguments{"-T",
                                                 std::string(stage) + "_6_0",
                                                 "-spirv",
                                                 "-HV",
                                                 "2016",
                                                 "-E",
                                                 std::string(stage) == "vs" ? "mdsLegacyVS"
                                                                            : "mdsLegacyPS",
                                                 module.u8string(),
                                                 "-Fo",
                                                 spv.u8string()};
        if (!mikudancestudio::platform::RunToolProcess(dxc, arguments, workspace, 120000,
                                                       diagnostic) ||
            !fs::is_regular_file(spv) || fs::file_size(spv) == 0) {
            reason = diagnostic.empty() ? "dxc_" + std::string(stage) + "_failed" : diagnostic;
            return false;
        }
    }
    return true;
}

int main(int argc, char** argv) try {
    Check(argc == 3, "DXC and output directory required");
    const fs::path dxc = fs::absolute(argv[1]);
    const fs::path output = fs::absolute(argv[2]);
    fs::create_directories(output);

    // Wall 1: scene target annotations DESCRIPTION/DIMENSIONS/ANTIALIAS.
    const auto sceneReason = Import(kSceneSource, true);
    Check(sceneReason.empty(), "scene target annotations rejected: " + sceneReason);
    std::string unknown = kSceneSource;
    unknown.insert(unknown.find("string Description"), "string Unknown = \"x\";\n");
    Check(Import(unknown, true).find("scene_target_annotations") != std::string::npos,
          "unknown scene annotation must still be rejected");

    // Wall 2: the sampler budget applies to what one pass reaches, not to the
    // declared inventory.
    Check(Import(MaterialSource(20, 3, false), false).empty(),
          "20 declared samplers with 3 reached must import");
    const auto budget = Import(MaterialSource(20, 17, false), false);
    Check(budget.find("sampler_budget") != std::string::npos,
          "17 samplers reached from one pass must fail: " + budget);

    // Walls 3, 4 and 6: uniform parameter, constructor compile argument and the
    // pass-local sampler binding lowered to a slot dispatch.
    MmeLegacyProgram program;
    std::string reason;
    Check(MmeLegacyImport(kArgumentSource, program, reason),
          "uniform/argument import rejected: " + reason);
    Check(!program.passes.empty() && program.passes[0].pixelArguments.size() == 2,
          "constructor compile arguments are retained");
    std::string hlsl;
    Check(CompilePass(program, dxc, output, reason, &hlsl), "compiled pass: " + reason);
    Check(hlsl.find("mdsLegacyFetchlod") != std::string::npos,
          "pass-local sampler is lowered to the slot dispatch");

    // Wall 5: BORDER addressing with a zero border color.
    Check(Import(MaterialSource(1, 1, true), false).empty(), "border addressing must import");
    std::string nonzeroBorder = MaterialSource(1, 1, true);
    const auto color = nonzeroBorder.find("BorderColor = 0.0;");
    Check(color != std::string::npos, "border fixture carries a border color");
    nonzeroBorder.replace(color, 18, "BorderColor = 0.5;");
    Check(Import(nonzeroBorder, false).find("sampler_border_color") != std::string::npos,
          "a non-zero border color must still be rejected");

    std::cout << "strict-import walls pass\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
