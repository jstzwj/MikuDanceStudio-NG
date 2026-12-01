#pragma once
#include <map>
#include <string>
#include <vector>

// Optional source diagnostic. The reason code remains stable for frame fallback;
// locations refer to expanded bytes and, when present, preprocessor #line maps.
struct MmeLegacyDiagnostic {
    std::size_t offset = 0;
    unsigned line = 1, column = 1;
    std::string file, token, declaration, technique, pass, stage, message;
};

// Source-only FX9 import. This model has no device, effect instance or native
// resource references. It never guesses the meaning of an unknown declaration.
struct MmeLegacyVariable {
    std::string name, type, semantic, object;
    unsigned rows = 1, columns = 1, elements = 1;
    // Static declarations are shader-private; const alone remains host-writable in FX9.
    bool shared = false, immutable = false, constant = false;
    // FX distinguishes a scalar from a one-element array in shared pools.
    bool array = false;
    std::string initializer;
    std::map<std::string, std::string> annotations;
    // False only when source inspection found no use beyond the declaration.
    bool referenced = true;
};
struct MmeLegacySampler {
    std::string name, texture, semantic;
    bool linearMin = true, linearMag = true, linearMip = true;
    bool clampU = false, clampV = false, mipNone = false;
    bool borderU = false, borderV = false;
    // Preserve the request; the portable material profile uses trilinear for
    // native anisotropy, as it does for built-in material samplers.
    unsigned maxAnisotropy = 1;
    bool anisotropicMin = false, anisotropicMag = false, anisotropicMip = false;
    // Source inventory also retains states outside the execution profile.
    std::map<std::string, std::string> states;
    std::string unsupportedState;
};
struct MmeLegacyPass {
    std::string technique, name, vertex, pixel;
    std::map<std::string, std::string> states;
    std::map<std::string, std::string> annotations;
    std::vector<std::string> vertexArguments, pixelArguments;
};
struct MmeLegacyTechnique {
    std::string name;
    std::map<std::string, std::string> annotations;
    std::vector<unsigned> passes;
};
struct MmeLegacyInput {
    std::string semantic;
    unsigned columns = 0;
};
struct MmeLegacyTexture {
    std::string name, semantic;
    bool shared = false;
    std::map<std::string, std::string> annotations;
    std::string type="texture";
};
struct MmeLegacyProgram {
    bool scene = false;
    bool passLocalBindings = false;
    std::vector<MmeLegacyTexture> textures;
    std::vector<MmeLegacyVariable> variables;
    std::vector<MmeLegacySampler> samplers;
    std::vector<MmeLegacyPass> passes;
    std::vector<MmeLegacyTechnique> techniques;
    // FX-only declarations are removed. Numeric values are read from b1;
    // textures/samplers have deterministic ordered tN/sN bindings.
    std::string hlsl;
    struct Function {
        struct Field {
            std::string type, name, semantic;
            std::string direction = "in";
            bool uniform = false;
        };
        std::string result, name, semantic;
        std::vector<Field> parameters;
        std::string body, signature, prototype;
    };
    std::map<std::string, std::vector<Function::Field>> structures;
    std::map<std::string, Function> functions;
    std::map<std::string, std::vector<Function>> overloads;
};
bool MmeLegacyImport(const std::string& expandedSource, MmeLegacyProgram&, std::string& reason,
                     MmeLegacyDiagnostic* diagnostic = nullptr);
bool MmeLegacyShader(const MmeLegacyProgram&, const MmeLegacyPass&, std::string& hlsl,
                     std::vector<MmeLegacyInput>&, std::string& reason,
                     std::vector<unsigned>* colorOutputs = nullptr,
                     MmeLegacyDiagnostic* diagnostic = nullptr);

bool MmeLegacyImportScene(const std::string&, MmeLegacyProgram&, std::string& reason,
                          MmeLegacyDiagnostic* diagnostic = nullptr);
// Syntax/metadata only: preserves source defaults and annotations without
// requiring SAS objects or asserting shader, state or execution support.
bool MmeLegacyDescribe(const std::string&, MmeLegacyProgram&, std::string& reason,
                       MmeLegacyDiagnostic* diagnostic = nullptr);
// Deterministic FX constant packing, shared by source generation and binding.
// Offsets are bytes; arrays start at a register and matrices contain four rows.
struct MmeLegacyConstant {
    unsigned variable = 0, offset = 0, stride = 0;
};
struct MmeLegacyPacking {
    std::string structures, constants, declarations;
    std::vector<MmeLegacyConstant> layout;
    unsigned bytes = 0;
};
inline std::string MmeLegacyMatrixName(const std::string& variable) {
    return "mdsLegacyMatrix_" + variable;
}
bool MmeLegacyPack(const MmeLegacyProgram&, MmeLegacyPacking&, std::string& reason,
                   const std::vector<unsigned>& computedMatrices = {});
// Local shader slots follow the returned declaration indices in order.
bool MmeLegacyGeneratePass(const MmeLegacyProgram&, const MmeLegacyPass&, const MmeLegacyPacking&,
                           MmeLegacyProgram& modern, std::vector<unsigned>& samplerIndices,
                           std::string& reason);
std::vector<unsigned> MmeLegacySamplers(const MmeLegacyProgram&, const MmeLegacyPass&,
                                        bool vertex = false);
