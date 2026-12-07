// FX9 const/static declarations must survive strict import: host-writable
// consts become constant-block values, statics stay private shader text.
#include "mikudancestudio/mme_frontend.hpp"
#include "mikudancestudio/mme_runtime.hpp"
#include "mikudancestudio/tool_process.hpp"
#include "mme_legacy_api.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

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
static const MmeLegacyVariable* Variable(const MmeLegacyProgram& p, const std::string& name) {
    for (const auto& v : p.variables)
        if (v.name == name)
            return &v;
    throw std::runtime_error("missing variable " + name);
}
static std::string Trim(std::string text) {
    const auto at = text.find_last_not_of(" \t\r\n");
    return at == std::string::npos ? std::string{} : text.substr(0, at + 1);
}
static const char* kSource =
    "float4x4 Transform : WORLDVIEWPROJECTION;\n"
    "const float HostValue = 0.5;\n"
    "const float3 HostTint = {0.25,0.5,0.75};\n"
    "static float PrivateCounter = 2;\n"
    "static const float PrivateScale = 4;\n"
    "static const float3x3 PrivateBasis = {1,0,0, 0,1,0, 0,0,1};\n"
    "struct Input { float4 Position : POSITION; };\n"
    "struct Output { float4 Position : POSITION; };\n"
    "Output VertexMain(Input input) {\n"
    "  Output o; o.Position = mul(input.Position, Transform); return o;\n"
    "}\n"
    "float4 PixelMain(Input input) : COLOR0 {\n"
    "  float x = HostValue + PrivateCounter * PrivateScale + HostTint.x + PrivateBasis[0].x;\n"
    "  return float4(x, 1, 1, 1);\n"
    "}\n"
    "technique Main < string MMDPass = \"object\"; > {\n"
    "  pass DrawObject {\n"
    "    VertexShader = compile vs_3_0 VertexMain();\n"
    "    PixelShader = compile ps_3_0 PixelMain();\n"
    "  }\n"
    "}\n";

int main(int argc, char** argv) try {
    Check(argc == 3, "DXC and output directory required");
    const fs::path dxc = fs::absolute(argv[1]);
    const fs::path output = fs::absolute(argv[2]);
    Check(fs::is_regular_file(dxc), "dxc missing: " + dxc.u8string());

    // A. Strict import keeps both classes of declaration.
    MmeLegacyProgram program;
    std::string reason;
    MmeLegacyDiagnostic diagnostic;
    Check(MmeLegacyImport(kSource, program, reason, &diagnostic),
          "strict import rejected the const fixture: " + reason);
    const auto* host = Variable(program, "HostValue");
    Check(!host->immutable && host->constant && host->rows == 1 && host->columns == 1,
          "const scalar is a host parameter, not shader-private text");
    Check(Trim(host->initializer) == "0.5",
          "const initializer text is preserved: " + host->initializer);
    const auto* tint = Variable(program, "HostTint");
    Check(!tint->immutable && tint->constant && tint->columns == 3,
          "const vector stays host-writable");
    const auto* counter = Variable(program, "PrivateCounter");
    Check(counter->immutable && !counter->constant, "static declaration stays private");
    const auto* scale = Variable(program, "PrivateScale");
    Check(scale->immutable && scale->constant, "static const stays private and constant");
    const auto* basis = Variable(program, "PrivateBasis");
    Check(basis->immutable && basis->rows == 3 && basis->columns == 3,
          "private 3x3 matrix keeps its HLSL shape");
    Check(program.variables.size() == 6, "all six declarations are registered");

    // B. Packing: const enters the constant block, statics enter declarations.
    MmeLegacyPacking packing;
    reason.clear();
    Check(MmeLegacyPack(program, packing, reason), reason);
    Check(packing.constants.find("HostValue") != std::string::npos &&
              packing.constants.find("packoffset(c") != std::string::npos,
          "const value occupies a packed constant-block member");
    Check(packing.constants.find("PrivateScale") == std::string::npos,
          "private static is not part of the constant block");
    Check(packing.declarations.find("PrivateCounter") != std::string::npos &&
              packing.declarations.find("PrivateScale") != std::string::npos &&
              packing.declarations.find("PrivateBasis") != std::string::npos,
          "private declarations are emitted as shader text");
    bool hostLayout = false, privateLayout = false;
    for (const auto& member : packing.layout) {
        const auto& name = program.variables.at(member.variable).name;
        hostLayout |= name == "HostValue";
        privateLayout |= name == "PrivateScale" || name == "PrivateBasis";
    }
    Check(hostLayout && !privateLayout, "only host-writable values get binding offsets");

    // C. Wrapper generation plus DXC: the private names must be declared before
    // the generated bodies, otherwise the module cannot compile.
    Check(!program.passes.empty() && program.passes[0].name == "DrawObject", "pass parsed");
    MmeLegacyProgram modern;
    std::vector<unsigned> slots;
    reason.clear();
    Check(MmeLegacyGeneratePass(program, program.passes[0], packing, modern, slots, reason),
          reason);
    std::string hlsl;
    std::vector<MmeLegacyInput> inputs;
    std::vector<unsigned> colors;
    reason.clear();
    Check(MmeLegacyShader(modern, program.passes[0], hlsl, inputs, reason, &colors), reason);
    fs::create_directories(output);
    const auto module = output / "const_module.hlsl";
    Write(module, hlsl);
    const auto hostAt = hlsl.find("HostValue");
    const auto privateAt = hlsl.find("PrivateBasis");
    const auto bodyAt = hlsl.find("float x = HostValue");
    Check(hostAt != std::string::npos && privateAt != std::string::npos &&
              bodyAt != std::string::npos,
          "generated module contains the declarations");
    Check(privateAt < bodyAt, "private static declaration precedes function bodies");

    for (const char* stage : {"vs", "ps"}) {
        const auto spv = output / ("const_module." + std::string(stage) + ".spv");
        fs::remove(spv);
        // Shell-free invocation shared with the production shader compiler;
        // std::system cannot quote for both cmd.exe and POSIX shells.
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
        Check(mikudancestudio::platform::RunToolProcess(dxc, arguments, workspace, 120000,
                                                        diagnostic) &&
                  fs::is_regular_file(spv) && fs::file_size(spv) > 0,
              std::string(stage) + " compilation failed: " + diagnostic);
    }

    // D. Runtime view: the same declaration must be a settable instance value.
    const auto fixture = output / "const_fixture.fx";
    Write(fixture, kSource);
    SourceOptions options;
    options.preprocessor = dxc;
    std::shared_ptr<const EffectDefinition> definition;
    reason.clear();
    Check(LoadEffectDefinition(fixture, options, definition, reason), reason);
    std::map<std::string, ParameterValue> defaults;
    reason.clear();
    Check(EvaluateDefaults(*definition, defaults, reason), reason);
    Check(defaults.count("HostValue") && defaults.at("HostValue").words.size() == 1,
          "const value has a runtime default");
    Check(!defaults.count("PrivateScale") && !defaults.count("PrivateBasis"),
          "static declarations are not instance parameters");
    EffectPool pool;
    std::shared_ptr<EffectInstance> instance;
    reason.clear();
    Check(EffectInstance::Create(definition, pool, instance, reason), reason);
    ParameterValue write;
    write.type = ParameterValue::Type::Float;
    const float one = 1.f;
    write.words = {[&] {
        std::uint32_t word;
        std::memcpy(&word, &one, sizeof word);
        return word;
    }()};
    reason.clear();
    Check(instance->Write("HostValue", write, reason),
          "const value must be host-writable: " + reason);
    ParameterValue read;
    reason.clear();
    Check(instance->Read("HostValue", read, reason), reason);
    Check(read.words == write.words, "host write is visible");
    reason.clear();
    Check(!instance->Write("PrivateScale", write, reason), "static value stays read-only");

    std::cout << "const/static declarations survive strict import and compile\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
