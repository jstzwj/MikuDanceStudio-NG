#include "../include/mme_legacy_api.h"
#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>
#include <stdexcept>

namespace {
std::string Upper(std::string s) {
    for (auto& c : s)
        c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}
bool Identifier(const std::string& s) {
    return !s.empty() && (std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_') &&
           std::all_of(s.begin(), s.end(),
                       [](unsigned char c) { return std::isalnum(c) || c == '_'; });
}
struct SourceError : std::runtime_error {
    std::size_t offset;
    SourceError(const char* reason, std::size_t at) : std::runtime_error(reason), offset(at) {}
};
void Locate(const std::string& source, std::size_t offset, MmeLegacyDiagnostic& d) {
    d.offset = std::min(offset, source.size());
    d.line = d.column = 1;
    for (std::size_t start = 0; start <= d.offset;) {
        const auto end = source.find('\n', start);
        if (end == std::string::npos || end >= d.offset) {
            d.column = unsigned(d.offset - start + 1);
            break;
        }
        const auto line = source.substr(start, end - start);
        std::istringstream directive(line);
        std::string marker;
        unsigned mapped;
        if ((directive >> marker) && marker == "#line" && (directive >> mapped) && mapped) {
            d.line = mapped;
            const auto quote = line.find('"'), last = line.rfind('"');
            if (quote != std::string::npos && last > quote) {
                d.file.clear();
                for (auto i = quote + 1; i < last; ++i) {
                    if (line[i] == '\\' && i + 1 < last &&
                        (line[i + 1] == '\\' || line[i + 1] == '"'))
                        ++i;
                    d.file += line[i];
                }
            }
        } else
            ++d.line;
        start = end + 1;
    }
}
std::vector<std::string> Lex(const std::string& source,
                             std::vector<std::size_t>* offsets = nullptr) {
    std::vector<std::string> tokens;
    for (std::size_t p = 0; p < source.size();) {
        const auto start = p;
        const unsigned char c = source[p];
        if (std::isspace(c) || !c) {
            ++p;
            continue;
        }
        if (c == '#') {
            const auto end = source.find('\n', p);
            if (source.compare(p, 5, "#line") != 0)
                throw SourceError("MME_legacy_preprocessor_directive", start);
            p = end == std::string::npos ? source.size() : end + 1;
            continue;
        }
        if (source.compare(p, 2, "//") == 0) {
            const auto end = source.find('\n', p);
            p = end == std::string::npos ? source.size() : end + 1;
            continue;
        }
        if (source.compare(p, 2, "/*") == 0) {
            const auto end = source.find("*/", p + 2);
            if (end == std::string::npos)
                throw SourceError("MME_legacy_unclosed_comment", start);
            p = end + 2;
            continue;
        }
        if (c == '"') {
            ++p;
            bool closed = false;
            while (p < source.size()) {
                if (source[p] == '\\')
                    p += 2;
                else if (source[p++] == '"') {
                    closed = true;
                    break;
                }
            }
            if (!closed)
                throw SourceError("MME_legacy_unclosed_string", start);
        } else if (std::isalpha(c) || c == '_') {
            while (++p < source.size() &&
                   (std::isalnum(static_cast<unsigned char>(source[p])) || source[p] == '_')) {}
        } else if (std::isdigit(c) || (c == '.' && p + 1 < source.size() &&
                                       std::isdigit(static_cast<unsigned char>(source[p + 1])))) {
            ++p;
            while (p < source.size()) {
                const unsigned char n = source[p];
                if (std::isalnum(n) || n == '.' ||
                    ((n == '+' || n == '-') && (source[p - 1] == 'e' || source[p - 1] == 'E')))
                    ++p;
                else
                    break;
            }
        } else {
            ++p;
            static const std::set<std::string> pairs = {
                "++", "--", "<=", ">=", "==", "!=", "&&", "||",
                "+=", "-=", "*=", "/=", "<<", ">>", "&=", "|="};
            if (p < source.size() && pairs.count(source.substr(start, 2)))
                ++p;
        }
        tokens.push_back(source.substr(start, p - start));
        if (offsets)
            offsets->push_back(start);
        if (tokens.size() > 1024 * 1024)
            throw std::runtime_error("MME_legacy_source_budget");
    }
    return tokens;
}
std::string Join(const std::vector<std::string>& tokens, std::size_t begin, std::size_t end) {
    std::string out;
    for (auto p = begin; p < end; ++p)
        out += tokens[p] + " ";
    return out;
}
// Recognize frac(dot(value, float3(...))) without changing other dot
// overloads or a larger expression inside frac. Only a constructor occupying
// the entire second argument establishes its vector width here.
bool FractionalDot3(const std::vector<std::string>& tokens, std::size_t dot) {
    if (dot < 2 || tokens[dot - 2] != "frac" || tokens[dot - 1] != "(" ||
        dot + 1 >= tokens.size() || tokens[dot + 1] != "(")
        return false;
    unsigned depth = 0;
    bool constructor = false;
    for (auto i = dot + 2; i < tokens.size(); ++i) {
        if (tokens[i] == "(") {
            ++depth;
        } else if (tokens[i] == ")") {
            if (!depth)
                return false;
            if (--depth == 0 && constructor)
                return i + 2 < tokens.size() && tokens[i + 1] == ")" && tokens[i + 2] == ")";
        } else if (!depth && tokens[i] == ",") {
            if (i + 2 >= tokens.size() || tokens[i + 1] != "float3" || tokens[i + 2] != "(")
                return false;
            constructor = true;
        }
    }
    return false;
}
// SM3 pixel/vertex SINCOS takes radians in [-pi, pi]. D3DX inserts MAD,
// FRC, MAD for a shader input, but can evaluate constant expressions on the
// host. Only lower calls whose argument directly mentions a non-uniform
// function parameter. Leave literal and effect-parameter expressions alone.
std::string LowerParameterSines(const MmeLegacyProgram::Function& f, bool builtinDot,
                                bool& usesReducedSine, bool& usesSineDot) {
    if (f.body.find("sin") == std::string::npos)
        return f.body;
    std::set<std::string> parameters;
    for (const auto& p : f.parameters)
        if (!p.uniform)
            parameters.insert(p.name);
    auto tokens = Lex(f.body);
    std::vector<std::size_t> opens;
    std::size_t lastParameter = 0, previousOpen = 0;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i] == "(") {
            opens.push_back(i);
        } else if (tokens[i] == ")" && !opens.empty()) {
            const auto open = opens.back();
            opens.pop_back();
            if (open && lastParameter > open && tokens[open - 1] == "sin") {
                tokens[open - 1] = "mdsLegacySin";
                usesReducedSine = true;
                // For sin(dot(a,b)), preserve the SM3 DP2ADD accumulation
                // order before range reduction. SPIR-V OpDot leaves it open.
                if (builtinDot && previousOpen == open + 2 && tokens[open + 1] == "dot" &&
                    tokens[i - 1] == ")") {
                    tokens[open + 1] = "mdsLegacySineDot";
                    usesSineDot = true;
                }
            }
            previousOpen = open;
        } else if (parameters.count(tokens[i]) && (i == 0 || tokens[i - 1] != ".")) {
            lastParameter = i;
        }
    }
    return Join(tokens, 0, tokens.size());
}
// A homogeneous point projected by a private float4x4 uses DP4 in SM3.
// One ULP of reassociation here can rotate the subsequent shadow sample kernel.
std::string LowerPointProjections(const MmeLegacyProgram::Function& f, const std::string& body,
                                  const std::set<std::string>& privateMatrices, bool& used) {
    if (privateMatrices.empty() || body.find("mul") == body.npos)
        return body;
    auto matrices = privateMatrices;
    std::set<std::string> points;
    for (const auto& field : f.parameters) {
        matrices.erase(field.name);
        if (field.type == "float3" && !field.uniform)
            points.insert(field.name);
    }
    if (points.empty() || matrices.empty())
        return body;
    auto tokens = Lex(body);
    bool matched = false;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        // Only trust a global whose prior occurrences were call arguments.
        // A local declaration (including a comma declarator) can shadow it.
        if (i == 0 || i + 1 == tokens.size() || tokens[i - 1] != "," || tokens[i + 1] != ")")
            matrices.erase(tokens[i]);
        if (i + 10 >= tokens.size() || tokens[i] != "mul" || (i && tokens[i - 1] == ".") ||
            tokens[i + 1] != "(" || tokens[i + 2] != "float4" || tokens[i + 3] != "(" ||
            !points.count(tokens[i + 4]) || tokens[i + 5] != "," ||
            (tokens[i + 6] != "1" && tokens[i + 6] != "1.0" && tokens[i + 6] != "1.0f") ||
            tokens[i + 7] != ")" || tokens[i + 8] != "," || !matrices.count(tokens[i + 9]) ||
            tokens[i + 10] != ")")
            continue;
        tokens[i] = "mdsLegacyProjectPoint";
        matched = used = true;
    }
    return matched ? Join(tokens, 0, tokens.size()) : body;
}
class Parser {
public:
    const std::string& source;
    std::vector<std::size_t> offsets;
    std::vector<std::string> t;
    std::size_t p = 0;
    MmeLegacyProgram result;
    std::map<std::string, std::string> textures;
    std::set<std::string> names;
    std::string constants, code;
    MmeLegacyDiagnostic* diagnostic;
    bool describe = false;
    bool explicitLayout = false;
    std::string declaration, technique, pass;
    explicit Parser(const std::string& text, bool scene, MmeLegacyDiagnostic* d, bool metadata)
        : source(text), t(Lex(text, &offsets)), diagnostic(d), describe(metadata) {
        result.scene = scene;
    }
    std::string Peek() const { return p < t.size() ? t[p] : ""; }
    bool Eat(const char* s) {
        if (Peek() != s)
            return false;
        ++p;
        return true;
    }
    std::string Take() {
        if (p == t.size())
            Fail("unexpected_end");
        return t[p++];
    }
    void FindParameterReferences() {
        std::map<std::string, unsigned> identifiers;
        std::set<std::string> annotationWords;
        for (const auto& token : t) {
            if (Identifier(token))
                ++identifiers[token];
            else if (token.front() == '"') {
                // SAS commands can reference a parameter inside a string.
                const auto isWord = [](unsigned char c) { return std::isalnum(c) || c == '_'; };
                for (auto start = token.begin(); start != token.end();) {
                    start = std::find_if(start, token.end(), isWord);
                    const auto end = std::find_if_not(start, token.end(), isWord);
                    if (start != end)
                        annotationWords.insert(Upper(std::string(start, end)));
                    start = end;
                }
            }
        }
        for (auto& v : result.variables)
            v.referenced = identifiers[v.name] > 1 || annotationWords.count(Upper(v.name));
    }
    std::string Name() {
        auto s = Take();
        if (!Identifier(s) || s.rfind("mdsLegacy", 0) == 0)
            Fail("identifier");
        return s;
    }
    void Need(const char* s) {
        if (!Eat(s)) {
            if (diagnostic)
                diagnostic->message = std::string("expected ") + s;
            Fail("syntax");
        }
    }
    [[noreturn]] void Fail(const char* s, std::size_t at = std::size_t(-1)) const {
        if (diagnostic) {
            if (at == std::size_t(-1))
                at = p;
            Locate(source, at < offsets.size() ? offsets[at] : source.size(), *diagnostic);
            diagnostic->token = at < t.size() ? t[at] : "";
            diagnostic->declaration = declaration;
            diagnostic->technique = technique;
            diagnostic->pass = pass;
            diagnostic->stage = "source";
            if (diagnostic->message.empty())
                diagnostic->message = std::string("MME_legacy_") + s;
        }
        throw std::runtime_error(std::string("MME_legacy_") + s);
    }
    void Unique(const std::string& name) {
        if (!names.insert(name).second)
            Fail("duplicate_declaration");
    }
    void Annotations(std::map<std::string, std::string>& values) {
        if (!Eat("<"))
            return;
        while (!Eat(">")) {
            const auto type = Take(), name = Upper(Name());
            Need("=");
            auto value = Take();
            if (type == "string") {
                if (value.size() < 2 || value.front() != '"' || value.back() != '"')
                    Fail("annotation");
                value = value.substr(1, value.size() - 2);
                while (!Peek().empty() && Peek().front() == '"') {
                    auto next = Take();
                    if (next.size() < 2 || next.back() != '"')
                        Fail("annotation");
                    value += next.substr(1, next.size() - 2);
                }
            } else {
                if (type != "bool" && type != "int" && type != "int2" && type != "int3" &&
                    type != "int4" && type != "float" && type != "float2" &&
                    type != "float3" && type != "float4")
                    Fail("annotation");
                while (Peek() != ";") {
                    if (Peek().empty() || Peek() == ">")
                        Fail("annotation");
                    value += Take();
                }
            }
            Need(";");
            if (!values.emplace(name, value).second)
                Fail("duplicate_annotation");
        }
    }
    std::string Semantic() { return Eat(":") ? Upper(Name()) : ""; }
    static const char* ResolveSampler(MmeLegacySampler& sampler,
                                      std::map<std::string, std::string> states,
                                      bool portable) {
        const auto filter = [&](const char* name, bool& linear, bool& anisotropic, bool mip) {
            const auto v = states[name];
            states.erase(name);
            // FX9 "None" filtering has no direct modern equivalent on min/mag:
            // the portable profile already lowers it to point sampling, so the
            // strict profile uses the same mapping; mip None keeps its meaning.
            if (v == "NONE") {
                sampler.mipNone = mip;
                linear = false;
                return true;
            }
            linear = v == "LINEAR" || v == "ANISOTROPIC";
            anisotropic = v == "ANISOTROPIC";
            return linear || v == "POINT";
        };
        if (!filter("MINFILTER", sampler.linearMin, sampler.anisotropicMin, false) ||
            !filter("MAGFILTER", sampler.linearMag, sampler.anisotropicMag, false) ||
            !filter("MIPFILTER", sampler.linearMip, sampler.anisotropicMip, true))
            return "sampler_filter";
        const bool anisotropic =
            sampler.anisotropicMin || sampler.anisotropicMag || sampler.anisotropicMip;
        if (anisotropic && !states.count("MAXANISOTROPY"))
            return "sampler_anisotropy_missing";
        if (auto it = states.find("MAXANISOTROPY"); it != states.end()) {
            const auto& v = it->second;
            if (v.empty() || v.size() > 2 ||
                !std::all_of(v.begin(), v.end(), [](unsigned char c) { return std::isdigit(c); }) ||
                std::stoul(v) < (!anisotropic ? 0u : 1u) || std::stoul(v) > 16)
                return "sampler_anisotropy";
            sampler.maxAnisotropy = std::max(1u, unsigned(std::stoul(v)));
            states.erase(it);
        }
        const auto address = [&](const char* name, bool& clamp, bool& border) {
            const auto v = states[name];
            states.erase(name);
            clamp = v == "CLAMP";
            border = v == "BORDER";
            return clamp || border || v == "WRAP";
        };
        if (!address("ADDRESSU", sampler.clampU, sampler.borderU) ||
            !address("ADDRESSV", sampler.clampV, sampler.borderV))
            return "sampler_address";
        if (sampler.borderU || sampler.borderV) {
            if (auto it = states.find("BORDERCOLOR"); it != states.end()) {
                if (it->second != "0" && it->second != "0.0" && it->second != "0.0F" &&
                    it->second != "0X00000000")
                    return "sampler_border_color";
                states.erase(it);
            }
        }
        if (auto it = states.find("SRGBTEXTURE"); it != states.end()) {
            if (it->second != "FALSE" && it->second != "0")
                return "sampler_srgb";
            states.erase(it);
        }
        return states.empty() ? nullptr : "sampler_state";
    }
    void ArgumentExpression(const char* reason) {
        const auto start = p;
        std::vector<std::string> closing;
        while (!Peek().empty() && (!closing.empty() || (Peek() != "," && Peek() != ")"))) {
            const auto token = Take();
            if (token == "(")
                closing.emplace_back(")");
            else if (token == "[")
                closing.emplace_back("]");
            else if (token == "{")
                closing.emplace_back("}");
            else if (token == ")" || token == "]" || token == "}") {
                if (closing.empty() || closing.back() != token)
                    Fail(reason, p - 1);
                closing.pop_back();
            } else if (token == ";")
                Fail(reason, p - 1);
        }
        if (p == start || !closing.empty())
            Fail(reason);
    }
    std::string Initializer() {
        const auto start = p + 1;
        bool present = false;
        if (Eat("=")) {
            present = true;
            unsigned paren = 0, brace = 0, bracket = 0;
            while (Peek() != ";" || paren || brace || bracket) {
                const auto v = Take();
                if (v == "(")
                    ++paren;
                else if (v == ")") {
                    if (!paren)
                        Fail("initializer");
                    --paren;
                } else if (v == "{")
                    ++brace;
                else if (v == "}") {
                    if (!brace)
                        Fail("initializer");
                    --brace;
                } else if (v == "[")
                    ++bracket;
                else if (v == "]") {
                    if (!bracket)
                        Fail("initializer");
                    --bracket;
                } else if (v == "," && !paren && !brace && !bracket)
                    Fail("multiple_declarators");
            }
        }
        const auto value = present ? Join(t, start, p) : "";
        if (present && value.empty())
            Fail("initializer");
        Need(";");
        return value;
    }
    std::string Body() {
        const auto start = p;
        Need("{");
        unsigned depth = 1;
        while (depth) {
            const auto v = Take();
            if (v == "{")
                ++depth;
            if (v == "}")
                --depth;
        }
        return Join(t, start, p);
    }
    void Structure() {
        const auto begin = p;
        Need("struct");
        const auto name = Name();
        declaration = name;
        Unique(name);
        Need("{");
        std::vector<MmeLegacyProgram::Function::Field> fields;
        while (!Eat("}")) {
            const auto type = Name(), member = Name(), semantic = Semantic();
            Need(";");
            fields.push_back({type, member, semantic});
        }
        Need(";");
        result.structures.emplace(name, fields);
        code += Join(t, begin, p);
    }
    void Technique() {
        Take();
        technique = Name();
        declaration = technique;
        Unique(technique);
        std::map<std::string, std::string> annotations;
        Annotations(annotations);
        MmeLegacyTechnique metadata{technique, annotations, {}};
        // The source importer retains shader declarations. Production export
        // separately validates the actual parsed SAS material command table.
        Need("{");
        while (!Eat("}")) {
            Need("pass");
            MmeLegacyPass pass;
            pass.technique = technique;
            pass.name = Name();
            this->pass = pass.name;
            annotations.clear();
            Annotations(annotations);
            pass.annotations = annotations;
            if (!describe && !annotations.empty() && (!result.scene || annotations.size() != 1 ||
                                         annotations["SCRIPT"] != "Draw=Buffer;"))
                Fail("pass_annotations");
            Need("{");
            while (!Eat("}")) {
                const auto state = Upper(Name());
                Need("=");
                if (state == "VERTEXSHADER" || state == "PIXELSHADER") {
                    Need("compile");
                    const auto profile = Take();
                    if (profile != (state == "VERTEXSHADER" ? "vs_3_0" : "ps_3_0"))
                        Fail("shader_model");
                    auto& entry = state == "VERTEXSHADER" ? pass.vertex : pass.pixel;
                    if (!entry.empty())
                        Fail("duplicate_state");
                    entry = Name();
                    Need("(");
                    if (Peek() != ")") {
                        auto& arguments =
                            state == "VERTEXSHADER" ? pass.vertexArguments : pass.pixelArguments;
                        do {
                            const auto start = p;
                            ArgumentExpression("compile_argument");
                            arguments.push_back(Join(t, start, p));
                        } while (Eat(","));
                    }
                    Need(")");
                    Need(";");
                } else {
                    auto value = Upper(Take());
                    if (value == "-" || value == "+")
                        value += Take();
                    Need(";");
                    if (!pass.states.emplace(state, value).second)
                        Fail("duplicate_state");
                }
            }
            if (!describe && (pass.vertex.empty() || pass.pixel.empty()))
                Fail("missing_shaders");
            metadata.passes.push_back(unsigned(result.passes.size()));
            result.passes.push_back(std::move(pass));
            if (result.passes.size() > 64)
                Fail("pass_budget");
        }
        Eat(";");
        result.techniques.push_back(std::move(metadata));
    }
    void Declaration() {
        const auto begin = p;
        bool isStatic = false, isConst = false, shared = false;
        while (Peek() == "shared" || Peek() == "uniform" || Peek() == "extern" ||
               Peek() == "row_major" || Peek() == "column_major" || Peek() == "static" ||
               Peek() == "const") {
            const auto q = Take();
            isStatic |= q == "static";
            shared |= q == "shared";
            isConst |= q == "const";
        }
        const auto type = Name(), name = Name();
        declaration = name;
        if (Eat("(")) {
            MmeLegacyProgram::Function f;
            f.result = type;
            f.name = name;
            auto signatureStart = begin;
            bool hasDefault = false;
            if (!Eat(")")) {
                do {
                    const bool uniform = Eat("uniform");
                    std::string direction = "in";
                    if (Peek() == "in" || Peek() == "out" || Peek() == "inout")
                        direction = Take();
                    const auto pt = Name(), pn = Name(), semantic = Semantic();
                    f.parameters.push_back({pt, pn, semantic, direction, uniform});
                    const auto argument = p;
                    if (Eat("=")) {
                        if (direction != "in")
                            Fail("default_argument", argument);
                        ArgumentExpression("default_argument");
                        f.signature += Join(t, signatureStart, argument) + " ";
                        signatureStart = p;
                        hasDefault = true;
                    } else if (hasDefault)
                        Fail("default_argument");
                } while (Eat(","));
                Need(")");
            }
            f.semantic = Semantic();
            f.signature += Join(t, signatureStart, p);
            f.prototype = hasDefault ? Join(t, begin, p) : f.signature;
            f.body = Body();
            if (!result.functions.count(name))
                Unique(name);
            if (!result.functions.emplace(name, f).second)
                result.overloads[name].push_back(std::move(f));
            return;
        }
        Unique(name);
        unsigned elements = 1;
        const bool array = Eat("[");
        if (array) {
            const auto n = Take();
            if (n.empty() || n.size() > 3 ||
                !std::all_of(n.begin(), n.end(), [](unsigned char c) { return std::isdigit(c); }))
                Fail("array_extent");
            elements = unsigned(std::stoul(n));
            if (!elements || elements > 256)
                Fail("array_extent");
            Need("]");
        }
        // FX9 consts are host-writable instance values (the qualifier only
        // protects them from shader writes), so they join the parameter block.
        // Static declarations stay shader-private text. Matrix shapes that
        // cannot occupy a host binding (anything but float4x4) stay text too.
        bool privateDeclaration = isStatic;
        if (!describe && isConst && type != "float4x4" && type.size() == 8 &&
            type.compare(0, 5, "float") == 0 && type[6] == 'x')
            privateDeclaration = true;
        if (!describe && isStatic && !isConst && Peek() != "=")
            Fail("static_initializer");
        const auto semantic = Semantic();
        std::map<std::string, std::string> annotations;
        Annotations(annotations);
        if (!describe && result.scene && semantic == "STANDARDSGLOBAL") {
            if (type != "float" || elements != 1 || shared || annotations.size() != 3 ||
                annotations["SCRIPTCLASS"] != "scene" ||
                annotations["SCRIPTORDER"] != "postprocess" ||
                annotations["SCRIPTOUTPUT"] != "color")
                Fail("scene_global");
            Initializer();
            return;
        }
        if (type == "texture" || type == "texture2D") {
            const bool target = semantic == "RENDERCOLORTARGET" ||
                                semantic == "RENDERDEPTHSTENCILTARGET" ||
                                semantic == "OFFSCREENRENDERTARGET";
            const bool sharedReference =
                shared && annotations.empty() && (target || semantic.empty());
            const bool upload = annotations.empty() &&
                                (semantic == "MATERIALTEXTURE" || semantic == "MATERIALSPHEREMAP" ||
                                 semantic == "MATERIALTOONTEXTURE");
            if (elements != 1 || (!describe &&
                !(result.scene ? (target || sharedReference)
                               : (upload || sharedReference ||
                                  (target && semantic == "OFFSCREENRENDERTARGET")))))
                Fail("texture_semantic");
            if (!describe && target && !annotations.empty()) {
                static const std::set<std::string> supported = {
                    "FORMAT",      "MIPLEVELS",  "LEVELS",     "DEFAULTEFFECT", "CLEARCOLOR",
                    "CLEARDEPTH",  "WIDTH",      "HEIGHT",     "VIEWPORTRATIO", "DESCRIPTION",
                    "DIMENSIONS",  "ANTIALIAS"};
                for (const auto& a : annotations)
                    if (!supported.count(a.first))
                        Fail("scene_target_annotations");
            }
            textures.emplace(name, semantic);
            result.textures.push_back({name, semantic, shared, annotations});
            result.textures.back().type=type;
            Need(";");
            return;
        }
        if (type == "sampler" || type == "sampler2D") {
            if (elements != 1 || !semantic.empty() || !annotations.empty())
                Fail("sampler_layout");
            MmeLegacySampler s;
            s.name = name;
            Need("=");
            Need("sampler_state");
            Need("{");
            std::map<std::string, std::string> states;
            while (!Eat("}")) {
                const auto state = Upper(Name());
                Need("=");
                auto v = Take();
                if (state == "TEXTURE") {
                    if (v == "<") {
                        v = Name();
                        Need(">");
                    } else if (!Identifier(v))
                        Fail("sampler_texture", p - 1);
                } else
                    v = Upper(v);
                Need(";");
                if (!states.emplace(state, v).second)
                    Fail("duplicate_state");
            }
            Need(";");
            s.texture = states["TEXTURE"];
            states.erase("TEXTURE");
            if (const auto* unsupported = ResolveSampler(s, states, describe)) {
                if (!describe)
                    Fail(unsupported);
                s.unsupportedState = "MME_legacy_" + std::string(unsupported);
            }
            if (s.texture.empty())
                Fail("sampler_state");
            s.states = std::move(states);
            result.samplers.push_back(std::move(s));
            return;
        }
        MmeLegacyVariable v;
        v.name = name;
        v.type = type;
        v.semantic = semantic;
        v.elements = elements;
        v.array = array;
        v.shared = shared;
        v.immutable = privateDeclaration;
        v.constant = isConst;
        v.annotations = annotations;
        if (type == "float4x4") {
            v.rows = v.columns = 4;
        } else if (privateDeclaration && type.size() == 8 && type.compare(0, 5, "float") == 0 &&
                   type[6] == 'x' && type[5] >= '2' && type[5] <= '4' &&
                   type[7] >= '2' && type[7] <= '4') {
            // Shader-local matrices keep their HLSL type and do not occupy effect bindings.
            v.rows = unsigned(type[5] - '0');
            v.columns = unsigned(type[7] - '0');
        } else if (describe && type == "string") {
            v.rows = v.columns = 0;
        } else if (type == "float" || type == "int" || type == "bool") {
        } else if (type.size() == 6 && type.substr(0, 5) == "float" && type[5] >= '2' &&
                   type[5] <= '4')
            v.columns = unsigned(type[5] - '0');
        else
            Fail("parameter_type");
        if (describe) {
            const auto object = annotations.find("OBJECT");
            if (object != annotations.end())
                v.object = Upper(object->second);
            if (semantic == "STANDARDSGLOBAL")
                result.scene = annotations["SCRIPTCLASS"] == "scene" ||
                               annotations["SCRIPTCLASS"] == "sceneorobject";
        } else if (!annotations.empty()) {
            if (semantic == "CONTROLOBJECT") {
                for (const auto& a : annotations)
                    if (a.first != "NAME" && a.first != "ITEM")
                        Fail("control_annotation");
                if (!annotations.count("NAME"))
                    Fail("control_annotation");
            } else {
                if (annotations.size() != 1 || !annotations.count("OBJECT") ||
                    (Upper(annotations["OBJECT"]) != "GEOMETRY" &&
                     Upper(annotations["OBJECT"]) != "CAMERA" &&
                     Upper(annotations["OBJECT"]) != "LIGHT" &&
                     Upper(annotations["OBJECT"]) != "LIGHT0"))
                    Fail("parameter_annotation");
                v.object = Upper(annotations["OBJECT"]);
            }
        }
        v.initializer = Initializer();
        // Private declarations keep their authored text (the shader compiler
        // validates it); host-writable values feed the constant block.
        if (v.immutable)
            code += (isStatic ? "" : "static ") + Join(t, begin, p);
        else {
            constants +=
                (v.rows == 4 ? "row_major " : "") + (type == "bool" ? "uint" : type) + " " + name;
            if (array)
                constants += "[" + std::to_string(elements) + "]";
            constants += ";\n";
        }
        result.variables.push_back(v);
        if (result.variables.size() > 256)
            Fail("parameter_budget");
    }
    // FX9 evaluates uniform-only transforms in its preshader. In particular,
    // an orthogonal basis may cancel two large products in its translation.
    // OpDot and native shader dot instructions can leave opposite residuals.
    // Recognize a vector parameter (optionally scaled by a scalar parameter)
    // times a local 3x3 basis. Keep other mul shapes with the HLSL compiler.
    static std::string LowerUniformBasis(const MmeLegacyProgram::Function& f,
                                         const std::string& body, bool builtinAxes,
                                         bool& usesProduct, bool& usesAxis) {
        if (body.find("float3x3") == body.npos || body.find("mul") == body.npos)
            return body;
        std::map<std::string, std::string> types;
        for (const auto& field : f.parameters)
            types[field.name] = field.type;
        auto tokens = Lex(body);
        std::set<std::string> matrices, axes;
        std::vector<std::size_t> normalizations;
        bool matched = false;
        unsigned depth = 0;
        for (std::size_t i = 0; i + 3 < tokens.size(); ++i) {
            if (tokens[i] == "{")
                ++depth;
            if (tokens[i] == "}")
                --depth;
            if (depth == 1 && tokens[i] == "float3x3" && tokens[i + 2] == "=")
                matrices.insert(tokens[i + 1]);
            if (depth == 1 && tokens[i] == "float3" && tokens[i + 2] == "=" &&
                tokens[i + 3] == "cross") {
                axes.insert(tokens[i + 1]);
            } else if (depth > 1 && axes.count(tokens[i + 1]) && Identifier(tokens[i]) &&
                       tokens[i] != "return") {
                // Do not rewrite a nested declaration shadowing the outer axis.
                axes.erase(tokens[i + 1]);
            }
            if (builtinAxes && tokens[i] == "normalize" && tokens[i + 1] == "(" &&
                axes.count(tokens[i + 2]) && tokens[i + 3] == ")" && i >= 2 &&
                tokens[i - 1] == "=" && tokens[i - 2] == tokens[i + 2])
                normalizations.push_back(i);
            if (depth != 1 || matrices.empty() || tokens[i] != "mul" || tokens[i + 1] != "(" ||
                (i && tokens[i - 1] == "."))
                continue;
            auto pos = i + 2;
            if (tokens[pos] == "-")
                ++pos;
            auto first = types.find(tokens[pos++]);
            if (first == types.end())
                continue;
            bool vector = first->second == "float3";
            if (pos + 2 < tokens.size() && tokens[pos] == "*") {
                auto second = types.find(tokens[pos + 1]);
                if (second == types.end())
                    continue;
                vector = (vector && second->second == "float") ||
                         (first->second == "float" && second->second == "float3");
                pos += 2;
            }
            if (vector && pos + 2 < tokens.size() && tokens[pos] == "," &&
                matrices.count(tokens[pos + 1]) && tokens[pos + 2] == ")") {
                tokens[i] = "mdsLegacyUniformBasis";
                matched = true;
            }
        }
        if (!matched)
            return body;
        usesProduct = true;
        for (const auto at : normalizations) {
            tokens[at] = "mdsLegacyUniformAxis";
            usesAxis = true;
        }
        return Join(tokens, 0, tokens.size());
    }
    void Finish() {
        // FX9 shader model 3 exposes 16 sampler slots per shader, not per
        // effect library: passes may share a larger declared inventory.
        if (!explicitLayout)
            for (const auto& pass : result.passes)
                if (MmeLegacySamplers(result, pass).size() > 16)
                    Fail("sampler_budget");
        for (auto& s : result.samplers) {
            if (!textures.count(s.texture))
                Fail("sampler_texture");
            s.semantic = textures.at(s.texture);
            if (s.mipNone && !explicitLayout && !result.scene && !s.semantic.empty() &&
                s.semantic != "RENDERCOLORTARGET" && s.semantic != "OFFSCREENRENDERTARGET")
                Fail("sampler_filter");
        }
        // FX9 libraries contain unused sampler-parameter helpers. Emit the
        // conservative reachable function graph for all declared pass entries;
        // never invent texture/state pairs for a reachable sampler parameter.
        std::set<std::string> visited;
        std::vector<std::string> pending;
        for (const auto& pass : result.passes) {
            pending.push_back(pass.vertex);
            pending.push_back(pass.pixel);
        }
        std::vector<std::string> uniformRoots;
        for (const auto& token : Lex(code))
            if (result.functions.count(token))
                uniformRoots.push_back(token);
        std::string prototypes, definitions;
        bool usesReducedSine = false, usesSineDot = false;
        bool uniformOnly = false, usesUniformBasis = false, usesUniformAxis = false;
        std::set<std::string> privateMatrices;
        if (!result.functions.count("mul"))
            for (const auto& v : result.variables)
                if (v.immutable && !v.array && v.type == "float4x4")
                    privateMatrices.insert(v.name);
        bool usesPointProjection = false;
        while (!pending.empty() || !uniformRoots.empty()) {
            if (pending.empty()) {
                // All functions callable from either shader entry have been
                // visited, including overloads and indirect calls.
                pending.swap(uniformRoots);
                uniformOnly = true;
            }
            const auto name = pending.back();
            pending.pop_back();
            if (!visited.insert(name).second || !result.functions.count(name))
                continue;
            auto functions = result.overloads[name];
            functions.insert(functions.begin(), result.functions.at(name));
            for (const auto& f : functions) {
                prototypes += f.prototype + ";\n";
                auto body = result.functions.count("sin")
                                ? f.body
                                : LowerParameterSines(f, !result.functions.count("dot"),
                                                      usesReducedSine, usesSineDot);
                if (uniformOnly && !result.functions.count("mul"))
                    body = LowerUniformBasis(f, body,
                                             !result.functions.count("normalize") &&
                                                 !result.functions.count("cross"),
                                             usesUniformBasis, usesUniformAxis);
                if (!uniformOnly)
                    body = LowerPointProjections(f, body, privateMatrices, usesPointProjection);
                definitions += f.signature + body + "\n";
                for (const auto& token : Lex(f.prototype + " " + f.body))
                    if (result.functions.count(token))
                        pending.push_back(token);
            }
        }
        const auto tokens = Lex(explicitLayout ? prototypes + code + definitions
                                               : code + prototypes + definitions);
        // A legacy entry may take its sampler from the pass compile arguments
        // (ps_3_0 Blur(ShadowMapSamp, ...)). Per-pass specialization lowers the
        // parameter to a slot value; the shared legacy module keeps the authored
        // name and leaves the binding to MmeLegacyGeneratePass.
        std::set<std::string> deferredSamplers;
        if (!explicitLayout) {
            // Only a pass whose compile arguments bind a declared sampler can
            // supply a sampler parameter at run time. Without that binding an
            // unresolved sampler stays an error instead of a silent deferral.
            bool passLocalBinding = false;
            for (const auto& pass : result.passes)
                for (const auto* entry : {&pass.vertex, &pass.pixel}) {
                    const auto function = result.functions.find(*entry);
                    if (function == result.functions.end())
                        continue;
                    const auto& arguments = entry == &pass.vertex ? pass.vertexArguments
                                                                  : pass.pixelArguments;
                    unsigned index = 0;
                    for (const auto& field : function->second.parameters) {
                        if (!field.uniform)
                            continue;
                        if (index < arguments.size() &&
                            (field.type == "sampler" || field.type == "sampler2D")) {
                            const auto tokens = Lex(arguments[index]);
                            if (tokens.size() == 1 &&
                                std::any_of(result.samplers.begin(), result.samplers.end(),
                                            [&](const auto& s) { return s.name == tokens[0]; }))
                                passLocalBinding = true;
                        }
                        ++index;
                    }
                }
            if (passLocalBinding)
                for (const auto& [name, function] : result.functions)
                    for (const auto& field : function.parameters)
                        if (field.type == "sampler" || field.type == "sampler2D")
                            deferredSamplers.insert(field.name);
        }
        code.clear();
        // Shader model 3 RSQ takes the magnitude of its source. D3DX also
        // emits RSQ followed by RCP for a varying sqrt. Preserve this in
        // translated FX9 calls, including vector and matrix overloads.
        std::set<std::string> magnitudeIntrinsics;
        bool usesFractionalDot3 = false;
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            const auto& token = tokens[i];
            if (explicitLayout && (token == "sampler" || token == "sampler2D")) {
                code += "uint ";
                continue;
            }
            if (explicitLayout && token == "uniform")
                continue;
            if (token == "dot" && !result.functions.count("dot") &&
                !result.functions.count("frac") && FractionalDot3(tokens, i)) {
                usesFractionalDot3 = true;
                code += "mdsLegacyFractionDot3 ";
                continue;
            }
            if ((token == "sqrt" || token == "rsqrt") && i + 1 < tokens.size() &&
                tokens[i + 1] == "(" && !result.functions.count(token)) {
                magnitudeIntrinsics.insert(token);
                code += "mdsLegacy_" + token + " ";
                continue;
            }
            if (token.rfind("tex", 0) == 0 && token != "texture" && i + 1 < tokens.size() &&
                tokens[i + 1] == "(") {
                if (i + 3 >= tokens.size() || tokens[i + 3] != ",")
                    Fail("sampler_expression");
                if (token != "tex2D" && token != "tex2Dlod" && token != "tex2Dbias" &&
                    token != "tex2Dgrad" && token != "tex2Dproj")
                    Fail("texture_intrinsic");
                if (explicitLayout) {
                    code += "mdsLegacyFetch" + token.substr(5) + " ";
                    continue;
                }
                const auto s = std::find_if(result.samplers.begin(), result.samplers.end(),
                                            [&](const auto& s) { return s.name == tokens[i + 2]; });
                if (s == result.samplers.end()) {
                    if (deferredSamplers.count(tokens[i + 2])) {
                        code += token + " ";
                        continue;
                    }
                    Fail("texture_intrinsic");
                }
                code += "mdsLegacySample" + std::to_string(s - result.samplers.begin()) +
                        token.substr(5) + " ( ";
                i += 3;
            } else
                code += token + " ";
        }
        std::string resources;
        if (explicitLayout && !result.samplers.empty()) {
            resources += "cbuffer mdsLegacyTextureFormats:register(b2){uint mdsLegacySampleFormats;};\n";
            resources += "float4 mdsLegacyDecode(float4 v,uint slot){"
                         "uint mode=(mdsLegacySampleFormats>>(slot*2u))&3u;"
                         "if(mode==1u)return float4(0,0,0,v.a);"
                         "if(mode==2u)return float4(v.rrr,1);"
                         "if(mode==3u)return float4(v.r,1,1,1);"
                         "return v;}\n";
        }
        for (unsigned i = 0; i < result.samplers.size(); ++i) {
            const auto n = std::to_string(i), image = "mdsLegacyTexture" + n,
                       sampler = "mdsLegacySampler" + n, sample = "mdsLegacySample" + n;
            if (explicitLayout)
                resources += "static const uint " + result.samplers[i].name + "=" + n + "u;\n";
            resources += "Texture2D " + image + ":register(t" + n + ");SamplerState " + sampler +
                         ":register(s" + n + ");\n";
            const auto emit = [&](const char* signature, const char* method, const char* args) {
                const auto fetch = image + "." + method + "(" + sampler + "," + args + ")";
                resources += "float4 " + sample + signature + "{return " +
                             (explicitLayout ? "mdsLegacyDecode(" + fetch + "," + n + "u)" : fetch) +
                             ";}\n";
            };
            emit("(float2 uv)", "Sample", "uv");
            emit("lod(float4 uv)", "SampleLevel", "uv.xy,uv.w");
            emit("bias(float4 uv)", "SampleBias", "uv.xy,uv.w");
            emit("grad(float2 uv,float2 dx,float2 dy)", "SampleGrad", "uv,dx,dy");
            emit("proj(float4 uv)", "Sample", "uv.xy/uv.w");
        }
        if (explicitLayout) {
            const auto dispatch = [&](const char* suffix, const char* parameters, const char* args) {
                resources += "float4 mdsLegacyFetch" + std::string(suffix) + "(uint slot," +
                             parameters + "){switch(slot){";
                for (unsigned i = 0; i < result.samplers.size(); ++i) {
                    const auto n = std::to_string(i);
                    resources += "case " + n + "u:return mdsLegacySample" + n + suffix +
                                 "(" + args + ");";
                }
                resources += "default:return 0;}}\n";
            };
            dispatch("", "float2 uv", "uv");
            dispatch("lod", "float4 uv", "uv");
            dispatch("bias", "float4 uv", "uv");
            dispatch("grad", "float2 uv,float2 dx,float2 dy", "uv,dx,dy");
            dispatch("proj", "float4 uv", "uv");
        }
        result.hlsl = "cbuffer mdsLegacyViewportBlock:register(b0){float4 mdsLegacyViewport;};\n";
        if (!constants.empty())
            result.hlsl += "cbuffer mdsLegacyValues:register(b1){\n" + constants + "};\n";
        result.hlsl += resources;
        if (usesPointProjection)
            result.hlsl += "float4 mdsLegacyProjectPoint(float4 v,float4x4 m){"
                           "precise float4 x=v.x*m[0];precise float4 xy=mad(v.y,m[1],x);"
                           "precise float4 xyz=mad(v.z,m[2],xy);"
                           "precise float4 result=mad(v.w,m[3],xyz);return result;}\n";
        if (usesUniformAxis)
            // Evaluate each direction cosine from its share of the squared
            // length. A fused rsqrt followed by multiply can round the long
            // axis one ULP high at every shadow receiver.
            result.hlsl += "float3 mdsLegacyUniformAxis(float3 v){"
                           "float scale=max(abs(v.x),max(abs(v.y),abs(v.z)));"
                           "if(!(scale>0) || !isfinite(scale))return normalize(v);"
                           "precise float3 r=v/scale, sq=r*r;"
                           "precise float sum=(sq.x+sq.y)+sq.z;precise float3 fraction=sq/sum;"
                           "float3 axis=sign(r)*sqrt(fraction);"
                           "return abs(r)<1e-18f?r*rsqrt(sum):axis;}\n";
        if (usesUniformBasis)
            result.hlsl += "float3 mdsLegacyUniformBasis(float3 v,float3x3 m){"
                           "precise float3 x=v.x*m[0], y=v.y*m[1], z=v.z*m[2];"
                           "precise float3 sum=(x+y)+z;return sum;}\n";
        if (usesFractionalDot3) {
            // FX9 DP3 rounds the X product, then accumulates Y and Z. A native
            // SPIR-V OpDot may choose Y first, wrapping frac across an integer.
            result.hlsl += "float mdsLegacyFractionDot3(float3 a,float3 b){"
                           "return mad(a.z,b.z,mad(a.y,b.y,a.x*b.x));}\n";
            for (const auto* type : {"float", "float2", "float4"})
                result.hlsl += std::string("float mdsLegacyFractionDot3(") + type +
                               " a,float3 b){return dot(a,b);}\n";
        }
        if (usesReducedSine)
            result.hlsl += "#define mdsLegacySin(x) "
                           "sin(mad(frac(mad((x),0.159154937f,0.5f)),6.28318548f,-3.14159274f))\n";
        if (usesSineDot)
            result.hlsl +=
                "float mdsLegacySineDot(float2 a,float2 b){return mad(a.y,b.y,a.x*b.x);}\n"
                "float mdsLegacySineDot(float a,float b){return dot(a,b);}\n"
                "float mdsLegacySineDot(float3 a,float3 b){return dot(a,b);}\n"
                "float mdsLegacySineDot(float4 a,float4 b){return dot(a,b);}\n";
        for (const auto& name : magnitudeIntrinsics)
            result.hlsl += "#define mdsLegacy_" + name + "(x) " + name + "(abs(x))\n";
        result.hlsl += code;
        if (result.passes.empty())
            Fail("empty_effect");
    }
};
}
namespace {
bool Import(const std::string& source, MmeLegacyProgram& out, std::string& reason, bool scene,
            MmeLegacyDiagnostic* diagnostic, bool describe = false) {
    if (diagnostic)
        *diagnostic = {};
    try {
        if (source.size() > 16 * 1024 * 1024)
            throw std::runtime_error("MME_legacy_source_budget");
        Parser parser(source, scene, diagnostic, describe);
        while (!parser.Peek().empty()) {
            parser.declaration.clear();
            parser.technique.clear();
            parser.pass.clear();
            if (parser.Peek() == "struct")
                parser.Structure();
            else if (parser.Peek() == "technique")
                parser.Technique();
            else
                parser.Declaration();
        }
        if (!describe)
            parser.Finish();
        else if (parser.result.techniques.empty())
            parser.Fail("missing_techniques");
        else
            parser.FindParameterReferences();
        out = std::move(parser.result);
        reason.clear();
        return true;
    } catch (const SourceError& e) {
        reason = e.what();
        if (diagnostic) {
            Locate(source, e.offset, *diagnostic);
            diagnostic->stage = "source";
            diagnostic->message = reason;
        }
        return false;
    } catch (const std::exception& e) {
        reason = e.what();
        if (diagnostic && diagnostic->stage.empty()) {
            diagnostic->stage = "source";
            diagnostic->message = reason;
        }
        return false;
    }
}
}
bool MmeLegacyDescribe(const std::string& source, MmeLegacyProgram& out, std::string& reason,
                       MmeLegacyDiagnostic* diagnostic) {
    return Import(source, out, reason, false, diagnostic, true);
}
bool MmeLegacyLower(MmeLegacyProgram& program, const MmeLegacyPacking& packing,
                    std::string& reason) try {
    const std::string empty;
    Parser parser(empty, program.scene, nullptr, true);
    parser.result = program;
    parser.result.passLocalBindings = true;
    parser.explicitLayout = true;
    parser.constants = packing.constants;
    parser.code = packing.declarations;
    for (const auto& t : program.textures)
        parser.textures.emplace(t.name, t.semantic);
    if (!program.passes.empty())
        parser.Finish();
    parser.result.hlsl.insert(0, packing.structures);
    program = std::move(parser.result);
    reason.clear();
    return true;
} catch (const std::exception& e) {
    reason = e.what();
    return false;
}
bool MmeLegacyImport(const std::string& source, MmeLegacyProgram& out, std::string& reason,
                     MmeLegacyDiagnostic* diagnostic) {
    return Import(source, out, reason, false, diagnostic);
}
bool MmeLegacyShader(const MmeLegacyProgram& program, const MmeLegacyPass& pass, std::string& hlsl,
                     std::vector<MmeLegacyInput>& inputs, std::string& reason,
                     std::vector<unsigned>* colorOutputs, MmeLegacyDiagnostic* diagnostic) {
    if (diagnostic) {
        *diagnostic = {};
        diagnostic->stage = "wrapper";
        diagnostic->technique = pass.technique;
        diagnostic->pass = pass.name;
        diagnostic->declaration = pass.vertex + "/" + pass.pixel;
    }
    const auto fail = [&](const char* s) {
        reason = std::string("MME_legacy_") + s;
        if (diagnostic)
            diagnostic->message = reason;
        return false;
    };
    const auto vs = program.functions.find(pass.vertex), ps = program.functions.find(pass.pixel);
    if (vs == program.functions.end() || ps == program.functions.end())
        return fail("entry_not_found");
    const auto validArguments = [&](const auto& function, const auto& arguments) {
        unsigned index = 0;
        for (const auto& field : function.parameters) {
            if (!field.uniform)
                continue;
            if (!program.passLocalBindings || field.direction != "in" ||
                !field.semantic.empty() || index == arguments.size())
                return false;
            if (field.type == "sampler" || field.type == "sampler2D") {
                const auto tokens = Lex(arguments[index]);
                if (tokens.size() != 1 ||
                    std::none_of(program.samplers.begin(), program.samplers.end(),
                                 [&](const auto& s) { return s.name == tokens.front(); }))
                    return false;
            }
            ++index;
        }
        return index == arguments.size();
    };
    if (!validArguments(vs->second, pass.vertexArguments) ||
        !validArguments(ps->second, pass.pixelArguments))
        return fail("compile_argument");
    for (const auto& entry : {pass.vertex, pass.pixel}) {
        const auto overload = program.overloads.find(entry);
        if (overload != program.overloads.end() && !overload->second.empty())
            return fail("overloaded_entry");
    }
    using Field = MmeLegacyProgram::Function::Field;
    struct Value {
        Field field;
        std::string expression;
    };
    const auto canonical = [](std::string s) {
        return s == "POSITION0" ? "POSITION"
               : s == "NORMAL0" ? "NORMAL"
               : s == "TEXCOORD" ? "TEXCOORD0"
                                  : s;
    };
    const auto fields = [&](const Field& field, const std::string& expression) {
        std::vector<Value> values;
        const auto structure = program.structures.find(field.type);
        if (structure == program.structures.end())
            values.push_back({field, expression});
        else if (field.semantic.empty())
            for (const auto& f : structure->second)
                values.push_back({f, expression + "." + f.name});
        return values;
    };
    std::vector<MmeLegacyInput> nextInputs;
    std::map<std::string, std::string> vertexInputs;
    std::string inputStruct = "struct mdsLegacyVertexInput {", declarations, call;
    const auto appendArgument = [&](const std::string& name) {
        if (!call.empty())
            call += ",";
        call += name;
    };
    const auto vertexAssign = [&](const Value& v) {
        const auto semantic = canonical(v.field.semantic);
        const bool position = semantic == "POSITION";
        const bool texcoord = semantic == "TEXCOORD0";
        const unsigned columns = position || semantic == "NORMAL" ? 3
                                 : texcoord                        ? 2
                                                                  : 0;
        if (!columns || (v.field.type != "float" + std::to_string(columns) &&
                         !((position || texcoord) && v.field.type == "float4") &&
                         !(texcoord && v.field.type == "float3")))
            return false;
        auto found = vertexInputs.find(semantic);
        if (found == vertexInputs.end()) {
            const auto name = "v" + std::to_string(nextInputs.size());
            nextInputs.push_back({semantic, columns});
            inputStruct += "float" + std::to_string(columns) + " " + name + ":" + semantic + ";";
            found = vertexInputs.emplace(semantic, "input." + name).first;
        }
        auto expression = found->second;
        if (v.field.type == "float4")
            expression = "float4(" + expression + (position ? ",1)" : ",0,1)");
        else if (texcoord && v.field.type == "float3")
            expression = "float3(" + expression + ",0)";
        declarations += v.expression + "=" + expression + ";";
        return true;
    };
    std::vector<Value> outputs;
    unsigned uniformIndex = 0;
    for (unsigned i = 0; i < vs->second.parameters.size(); ++i) {
        const auto& p = vs->second.parameters[i];
        if (p.uniform) {
            appendArgument(pass.vertexArguments[uniformIndex++]);
            continue;
        }
        const auto name = "mdsLegacyArg" + std::to_string(i);
        declarations += p.type + " " + name + ";";
        const auto values = fields(p, name);
        if (values.empty())
            return fail("vertex_input");
        if (p.direction != "out")
            for (const auto& v : values)
                if (!vertexAssign(v))
                    return fail("vertex_input");
        if (p.direction != "in")
            outputs.insert(outputs.end(), values.begin(), values.end());
        appendArgument(name);
    }
    if (vs->second.result != "void") {
        const auto values = fields({vs->second.result, "", vs->second.semantic}, "original");
        outputs.insert(outputs.end(), values.begin(), values.end());
    }
    if (outputs.empty() || nextInputs.empty())
        return fail("stage_signature");
    std::map<std::string, Value> varyings;
    std::string varyingStruct = "struct mdsLegacyVaryings {", copy;
    std::string position;
    for (const auto& v : outputs) {
        const auto semantic = canonical(v.field.semantic);
        if (varyings.count(semantic))
            return fail("varying_layout");
        const auto name = "v" + std::to_string(varyings.size());
        if (semantic == "POSITION") {
            if (v.field.type != "float4")
                return fail("vertex_position");
            position = name;
        } else if (semantic.rfind("TEXCOORD", 0) != 0)
            return fail("varying_semantic");
        varyingStruct += v.field.type + " " + name + ":" +
                         (semantic == "POSITION" ? "SV_POSITION" : semantic) + ";";
        copy += "output." + name + "=" + v.expression + ";";
        varyings.emplace(semantic, Value{v.field, "input." + name});
    }
    if (position.empty())
        return fail("vertex_position");
    std::string wrappers = inputStruct + "};\n" + varyingStruct +
                           "};\nmdsLegacyVaryings mdsLegacyVS(mdsLegacyVertexInput input){" +
                           declarations;
    wrappers += (vs->second.result == "void" ? "" : vs->second.result + " original=") +
                pass.vertex + "(" + call + ");mdsLegacyVaryings output;" + copy;
    wrappers += "output." + position +
                ".xy+=float2(mdsLegacyViewport.x,-mdsLegacyViewport.y)*output." + position +
                ".w;return output;}\n";
    const auto pixelTokens = Lex(ps->second.body);
    declarations.clear();
    call.clear();
    uniformIndex = 0;
    std::vector<Value> pixelOutputs;
    for (unsigned i = 0; i < ps->second.parameters.size(); ++i) {
        const auto& p = ps->second.parameters[i];
        if (p.uniform) {
            appendArgument(pass.pixelArguments[uniformIndex++]);
            continue;
        }
        if (p.direction == "inout")
            return fail("pixel_inout");
        const auto name = "mdsLegacyArg" + std::to_string(i);
        const auto values = fields(p, name);
        if (values.empty())
            return fail("stage_signature");
        declarations += p.type + " " + name + ";";
        if (p.direction == "out")
            pixelOutputs.insert(pixelOutputs.end(), values.begin(), values.end());
        else {
            const bool structure = program.structures.count(p.type) != 0;
            bool hasPosition = false;
            for (const auto& v : values)
                hasPosition |= canonical(v.field.semantic) == "POSITION";
            if (hasPosition && structure)
                for (std::size_t n = 0; n < pixelTokens.size(); ++n)
                    if (pixelTokens[n] == p.name &&
                        (n + 1 == pixelTokens.size() || pixelTokens[n + 1] != "."))
                        return fail("pixel_input_escape");
            for (const auto& v : values) {
                const auto semantic = canonical(v.field.semantic);
                if (program.passLocalBindings && program.scene &&
                    (semantic == "SV_POSITION" || semantic == "VPOS")) {
                    if (v.field.type != "float2" && v.field.type != "float4")
                        return fail("pixel_position_type");
                    // FX9 VPOS uses integral pixel centers. The shared raster
                    // position is in target pixels with half-integer centers.
                    const auto pixel = "floor(input." + position + ".xy)";
                    declarations += v.expression + "=" +
                                    (v.field.type == "float4" ? "float4(" + pixel + ",0,1)" : pixel) +
                                    ";";
                    continue;
                }
                const auto found = varyings.find(semantic);
                if (found == varyings.end())
                    return fail("stage_interface");
                auto expression = found->second.expression;
                if (found->second.field.type != v.field.type) {
                    const auto& provided = found->second.field.type;
                    const auto& requested = v.field.type;
                    if (semantic.rfind("TEXCOORD", 0) != 0)
                        return fail("stage_interface");
                    if ((provided == "float3" || provided == "float4") && requested == "float2")
                        expression += ".xy";
                    else if (provided == "float4" && requested == "float3")
                        expression += ".xyz";
                    else if (program.passLocalBindings && provided == "float3" &&
                             requested == "float4")
                        expression = "float4(" + expression + ",1)";
                    else if (program.passLocalBindings && provided == "float2" &&
                             (requested == "float3" || requested == "float4"))
                        expression = requested + "(" + expression +
                                     (requested == "float3" ? ",0)" : ",0,1)");
                    else
                        return fail("stage_interface");
                }
                if (semantic == "POSITION") {
                    for (std::size_t n = 0; n < pixelTokens.size(); ++n)
                        if (pixelTokens[n] == p.name) {
                            if (!structure ||
                                (n + 2 < pixelTokens.size() && pixelTokens[n + 1] == "." &&
                                 pixelTokens[n + 2] == v.field.name))
                                return fail("pixel_position_read");
                        }
                }
                declarations += v.expression + "=" + expression + ";";
            }
        }
        appendArgument(name);
    }
    if (ps->second.result != "void") {
        const auto values = fields({ps->second.result, "", ps->second.semantic}, "original");
        pixelOutputs.insert(pixelOutputs.end(), values.begin(), values.end());
    }
    if (pixelOutputs.empty() || pixelOutputs.size() > 4)
        return fail("stage_signature");
    std::map<unsigned, Value> targets;
    std::vector<unsigned> components;
    for (const auto& output : pixelOutputs) {
        const auto& semantic = output.field.semantic;
        const auto& type = output.field.type;
        if ((semantic != "COLOR" && (semantic.size() != 6 || semantic.substr(0, 5) != "COLOR" ||
                                     semantic[5] < '0' || semantic[5] > '3')) ||
            (type != "float" && type != "float2" && type != "float3" && type != "float4"))
            return fail("pixel_output_layout");
        const auto slot = semantic == "COLOR" ? 0u : unsigned(semantic[5] - '0');
        if (!targets.emplace(slot, output).second)
            return fail("pixel_output_layout");
    }
    std::string resultStruct = "struct mdsLegacyPixelOutput{", assignments;
    for (unsigned slot = 0; slot < targets.size(); ++slot) {
        const auto found = targets.find(slot);
        if (found == targets.end())
            return fail("pixel_output_layout");
        const auto& output = found->second;
        const auto name = "target" + std::to_string(slot);
        components.push_back(
            output.field.type == "float" ? 1u : unsigned(output.field.type.back() - '0'));
        resultStruct += output.field.type + " " + name + ":SV_Target" + std::to_string(slot) + ";";
        assignments += "output." + name + "=" + output.expression + ";";
    }
    wrappers += resultStruct + "};\nmdsLegacyPixelOutput mdsLegacyPS(mdsLegacyVaryings input){" +
                declarations +
                (ps->second.result == "void" ? "" : ps->second.result + " original=") + pass.pixel +
                "(" + call + ");mdsLegacyPixelOutput output;" + assignments + "return output;}\n";
    hlsl = program.hlsl + wrappers;
    inputs = std::move(nextInputs);
    if (colorOutputs)
        *colorOutputs = std::move(components);
    reason.clear();
    if (diagnostic)
        *diagnostic = {};
    return true;
}

bool MmeLegacyImportScene(const std::string& source, MmeLegacyProgram& out, std::string& reason,
                          MmeLegacyDiagnostic* diagnostic) {
    return Import(source, out, reason, true, diagnostic);
}
std::vector<unsigned> MmeLegacySamplers(const MmeLegacyProgram& program, const MmeLegacyPass& pass,
                                        bool vertex) {
    std::set<std::string> visited, identifiers;
    std::vector<std::string> pending{vertex ? pass.vertex : pass.pixel};
    const auto collect = [&](const std::string& source) {
        for (auto& token : Lex(source))
            if (identifiers.insert(token).second && program.functions.count(token))
                pending.push_back(std::move(token));
    };
    for (const auto& argument : vertex ? pass.vertexArguments : pass.pixelArguments)
        collect(argument);
    while (!pending.empty()) {
        auto name = pending.back();
        pending.pop_back();
        if (!visited.insert(name).second)
            continue;
        const auto function = program.functions.find(name);
        if (function == program.functions.end())
            continue;
        auto functions = std::vector<MmeLegacyProgram::Function>{function->second};
        const auto overloads = program.overloads.find(name);
        if (overloads != program.overloads.end())
            functions.insert(functions.end(), overloads->second.begin(), overloads->second.end());
        for (const auto& f : functions) {
            collect(f.prototype);
            collect(f.body);
        }
    }
    std::vector<unsigned> slots;
    for (unsigned slot = 0; slot < program.samplers.size(); ++slot)
        if (identifiers.count(program.samplers[slot].name))
            slots.push_back(slot);
    return slots;
}
