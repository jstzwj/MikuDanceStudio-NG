#include "mikudancestudio/accessory_resource.hpp"
#include "mikudancestudio/text_encoding.hpp"
#include "x_decompress.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace mikudancestudio::runtime {
namespace {
constexpr std::size_t Limit = 1000000;
void Require(bool value, const char* reason) {
    if (!value)
        throw std::runtime_error(reason);
}
struct Token {
    enum Kind : std::uint8_t {
        Word,
        String,
        Number,
        Open,
        Close,
        Separator,
        End
    } kind = End;
    // Word/String payloads live in the lexer's text pool.  Keeping a token at
    // 16 bytes matters: each watercolor chunk stores ~5M number tokens, and a
    // std::string member made that ~48 bytes of memory traffic per value.
    std::uint32_t text = 0;
    double number = 0;
};
static_assert(sizeof(Token) == 16, "x-token-stays-compact");
// Characters the text scanner accepts inside a number token.  A fused
// from_chars conversion must end at the first byte outside this set; anything
// else means the source token was a malformed number such as "1-2".
bool IsScanChar(unsigned char c) {
    return (c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-';
}
// Decimal conversion for text X payloads.  Accessory chunks are mostly
// numbers (the watercolor studio is ~165 MB of ASCII across eight chunks), so
// the classic-locale iostreams path that the loader used before made number
// tokenisation the dominant import cost.  std::from_chars is locale
// independent and, for every token shape the lexer can produce, returns the
// same correctly rounded double as `classic >> double` (short decimal forms,
// a trailing '.', a leading '.', exponents, overflow and trailing junk all
// agree).  Toolchains without floating-point from_chars keep the original
// iostreams path so the rounding contract does not change.
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
const bool kNativeFromChars = [] {
    double probe = 0;
    const auto result = std::from_chars("1.5", "1.5" + 3, probe, std::chars_format::general);
    return result.ec == std::errc{} && result.ptr == "1.5" + 3 && probe == 1.5;
}();
#else
constexpr bool kNativeFromChars = false;
#endif
bool ParseDecimal(const char* first, const char* last, double& value) {
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
    if (kNativeFromChars) {
        const auto result = std::from_chars(first, last, value, std::chars_format::general);
        return result.ec == std::errc{} && result.ptr == last && std::isfinite(value);
    }
#endif
    std::istringstream number(std::string(first, last));
    number.imbue(std::locale::classic());
    number >> value;
    return number && number.peek() == std::char_traits<char>::eof() && std::isfinite(value);
}
struct Lexer {
    const unsigned char* bytes;
    std::size_t size, at = 16;
    bool binary = false, wide = false;
    std::size_t list = 0;
    unsigned listType = 0;
    std::vector<std::string> texts;
    const std::string& Text(const Token& token) const { return texts[token.text]; }
    Token MakeText(Token::Kind kind, std::string text) {
        texts.push_back(std::move(text));
        return {kind, unsigned(texts.size() - 1), 0};
    }
    template <class T> T Get() {
        Require(at <= size && sizeof(T) <= size - at, "x-truncated-token");
        T value;
        std::memcpy(&value, bytes + at, sizeof value);
        at += sizeof value;
        return value;
    }
    // Number token whose first byte at `begin` was already consumed by Next().
    // The from_chars path resolves the value and the token end together, so the
    // digits are walked once instead of scan-then-convert.
    bool ScanNumber(std::size_t begin, double& value) {
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
        if (kNativeFromChars) {
            const char* first = reinterpret_cast<const char*>(bytes + begin);
            // The previous loader removed one leading '+' and handed the rest
            // to the classic-locale stream, which then accepted one more sign
            // of its own: "++3" was a valid 3, "+-3" and "++-3" were not.
            // Reproduce that exactly before the locale-free conversion.
            if (*first == '+') {
                ++first;
                if (*first == '+') {
                    ++first;
                    if (*first == '-')
                        return false;
                }
            }
            const auto result = std::from_chars(first, reinterpret_cast<const char*>(bytes + size),
                                                value, std::chars_format::general);
            if (result.ec != std::errc{} || result.ptr == first)
                return false;
            at = std::size_t(result.ptr - reinterpret_cast<const char*>(bytes));
            // The text scanner used to consume every [0-9.eE+-] byte, so a
            // token that stops next to one of them ("1-2", "1.2.3") was a
            // malformed number rather than two valid numbers.
            return (at == size || !IsScanChar(bytes[at])) && std::isfinite(value);
        }
#endif
        while (at < size && IsScanChar(bytes[at]))
            ++at;
        const char* first = reinterpret_cast<const char*>(bytes + begin);
        if (*first == '+')
            ++first;
        return ParseDecimal(first, reinterpret_cast<const char*>(bytes + at), value);
    }
    Token Next() {
        while (binary) {
            if (list) {
                --list;
                return {Token::Number,
                        {},
                        listType == 6 ? double(Get<std::uint32_t>())
                        : wide        ? Get<double>()
                                      : double(Get<float>())};
            }
            if (at == size)
                return {};
            const auto token = Get<std::uint16_t>();
            if (token == 1 || token == 2) {
                const auto length = Get<std::uint32_t>();
                Require(length <= size - at && length <= Limit, "x-token-string-size");
                std::string text(reinterpret_cast<const char*>(bytes + at), length);
                at += length;
                if (!text.empty() && !text.back())
                    text.pop_back();
                Require(text.find('\0') == std::string::npos, "x-embedded-nul");
                return MakeText(token == 1 ? Token::Word : Token::String, std::move(text));
            }
            if (token == 3)
                return {Token::Number, 0, double(Get<std::uint32_t>())};
            if (token == 6 || token == 7) {
                list = Get<std::uint32_t>();
                Require(list <= Limit, "x-token-list-limit");
                listType = token;
                continue;
            }
            if (token == 10)
                return {Token::Open};
            if (token == 11)
                return {Token::Close};
            if (token == 19 || token == 20)
                return {Token::Separator};
            if (token == 31)
                return MakeText(Token::Word, "template");
            if (token == 5) {
                Require(size - at >= 16, "x-truncated-guid");
                at += 16;
                return MakeText(Token::Word, "guid");
            }
            // Template declarations are skipped by the parser; their primitive tokens have no payload.
            if ((token >= 12 && token <= 18) || (token >= 40 && token <= 52))
                return MakeText(Token::Word, "schema");
            throw std::runtime_error("x-unsupported-binary-token:" + std::to_string(token));
        }
        for (;;) {
            while (at < size && (bytes[at] == ' ' || bytes[at] == '\t' || bytes[at] == '\r' ||
                                 bytes[at] == '\n'))
                ++at;
            if (at >= size)
                return {};
            // Separators carry no meaning to the object grammar, which resumes
            // on the next value; skipping them here keeps ~7M tokens per
            // watercolor chunk out of the token stream entirely.
            if (bytes[at] == ';' || bytes[at] == ',') {
                ++at;
                continue;
            }
            if (bytes[at] == '#' || (at + 1 < size && bytes[at] == '/' && bytes[at + 1] == '/')) {
                while (at < size && bytes[at] != '\n')
                    ++at;
                continue;
            }
            if (at + 1 < size && bytes[at] == '/' && bytes[at + 1] == '*') {
                at += 2;
                while (at + 1 < size && !(bytes[at] == '*' && bytes[at + 1] == '/'))
                    ++at;
                Require(at + 1 < size, "x-unclosed-comment");
                at += 2;
                continue;
            }
            break;
        }
        const char c = char(bytes[at++]);
        if (c == '{')
            return {Token::Open};
        if (c == '}')
            return {Token::Close};
        if (c == '"') {
            std::string text;
            while (at < size && bytes[at] != '"') {
                char ch = char(bytes[at++]);
                if (ch == '\\' && at < size && (bytes[at] == '\\' || bytes[at] == '"'))
                    ch = char(bytes[at++]);
                Require(ch != 0, "x-embedded-nul");
                text += ch;
            }
            Require(at < size, "x-unclosed-string");
            ++at;
            return MakeText(Token::String, std::move(text));
        }
        const auto begin = at - 1;
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
            double value;
            Require(ScanNumber(begin, value), "x-invalid-number");
            return {Token::Number, 0, value};
        }
        while (at < size && bytes[at] != '{' && bytes[at] != '}' && bytes[at] != ';' &&
               bytes[at] != ',' && bytes[at] != ' ' && bytes[at] != '\t' && bytes[at] != '\r' &&
               bytes[at] != '\n')
            ++at;
        return MakeText(Token::Word,
                        std::string(reinterpret_cast<const char*>(bytes + begin), at - begin));
    }
};
struct Node {
    std::string type, name;
    std::vector<Token> values;
    std::vector<Node> children;
};
struct Parser {
    Lexer lexer;
    Token current;
    std::size_t nodes = 0;
    void Next() { current = lexer.Next(); }
    Node Object(unsigned depth = 0) {
        Require(depth < 32 && ++nodes <= Limit, "x-object-limit");
        Node node;
        Require(current.kind == Token::Word, "x-object-type");
        node.type = lexer.Text(current);
        Next();
        if (current.kind == Token::Word) {
            node.name = lexer.Text(current);
            Next();
        }
        Require(current.kind == Token::Open, "x-object-open");
        Next();
        while (current.kind != Token::Close) {
            Require(current.kind != Token::End, "x-unclosed-object");
            if (current.kind == Token::Separator) {
                Next();
                continue;
            }
            if (current.kind == Token::Word) {
                node.children.push_back(Object(depth + 1));
                continue;
            }
            if (current.kind == Token::Open) {
                Next();
                Require(current.kind == Token::Word, "x-reference-name");
                Node ref;
                ref.type = "reference";
                ref.name = lexer.Text(current);
                Next();
                Require(current.kind == Token::Close, "x-reference-close");
                Next();
                node.children.push_back(std::move(ref));
                continue;
            }
            Require(current.kind == Token::Number || current.kind == Token::String,
                    "x-object-value");
            Require(node.values.size() < Limit * 4, "x-value-limit");
            node.values.push_back(std::move(current));
            Next();
        }
        Next();
        return node;
    }
    std::vector<Node> Parse() {
        std::vector<Node> roots;
        Next();
        while (current.kind != Token::End) {
            if (current.kind == Token::Separator) {
                Next();
                continue;
            }
            if (current.kind == Token::Word && lexer.Text(current) == "template") {
                do {
                    Next();
                    Require(current.kind != Token::End, "x-truncated-template");
                } while (current.kind != Token::Open);
                int depth = 1;
                while (depth) {
                    Next();
                    Require(current.kind != Token::End, "x-truncated-template");
                    if (current.kind == Token::Open) {
                        ++depth;
                        Require(depth < 32, "x-template-depth");
                    } else if (current.kind == Token::Close)
                        --depth;
                }
                Next();
                continue;
            }
            roots.push_back(Object());
        }
        return roots;
    }
};
struct Data {
    const Node& node;
    std::size_t at = 0;
    double Number() {
        Require(at < node.values.size() && node.values[at].kind == Token::Number,
                "x-numeric-payload");
        return node.values[at++].number;
    }
    unsigned Count() {
        const auto v = Number();
        Require(v >= 0 && v <= Limit && v == std::floor(v), "x-count-limit");
        return unsigned(v);
    }
    float Float() {
        const auto v = float(Number());
        Require(std::isfinite(v), "x-nonfinite-payload");
        return v;
    }
    void End() { Require(at == node.values.size(), "x-payload-size"); }
};
}
bool AccessoryResource::Parse(const void* input, std::size_t size,
                              std::shared_ptr<const AccessoryResource>& output,
                              std::string& reason) {
    return ParseImpl(input, size, output, reason, false);
}
bool AccessoryResource::ParseOperationMesh(const void* input, std::size_t size,
                                           std::shared_ptr<const AccessoryResource>& output,
                                           std::string& reason) {
    return ParseImpl(input, size, output, reason, true);
}
bool AccessoryResource::ParseImpl(const void* input, std::size_t size,
                                  std::shared_ptr<const AccessoryResource>& output,
                                  std::string& reason, bool operationMesh) {
    try {
        Require(input && size >= 16 && size <= 64 * 1024 * 1024, "x-file-size");
        const auto* bytes = static_cast<const unsigned char*>(input);
        std::vector<unsigned char> decompressed;
        if (std::memcmp(bytes + 8, "tzip", 4) == 0 || std::memcmp(bytes + 8, "bzip", 4) == 0) {
            if (!DecompressX(bytes, size, decompressed, reason))
                return false;
            bytes = decompressed.data();
            size = decompressed.size();
        }
        const std::string_view header(reinterpret_cast<const char*>(bytes), 16);
        Require(header.substr(0, 4) == "xof " &&
                    (header.substr(4, 4) == "0302" || header.substr(4, 4) == "0303"),
                "x-header-version");
        Require(header.substr(8, 4) == "txt " || header.substr(8, 4) == "bin ",
                "x-unsupported-compression");
        Require(header.substr(12, 4) == "0032" || header.substr(12, 4) == "0064", "x-float-width");
        Parser parser{
            {bytes, size, 16, header.substr(8, 4) == "bin ", header.substr(12, 4) == "0064"}};
        const auto roots = parser.Parse();
        const Node* mesh = nullptr;
        std::map<std::string, const Node*> named;
        for (const auto& node : roots) {
            if (node.type == "Header")
                continue;
            if (node.type == "Material") {
                Require(!node.name.empty() && named.emplace(node.name, &node).second,
                        "x-material-name");
                continue;
            }
            Require(node.type == "Mesh" && !mesh, "x-only-one-static-mesh-supported");
            mesh = &node;
        }
        Require(mesh, "x-mesh-missing");
        auto next = std::shared_ptr<AccessoryResource>(new AccessoryResource);
        std::vector<cpu_math::Vec3> positions, normals;
        std::vector<std::array<float, 2>> uvs;
        std::vector<std::array<unsigned, 3>> faces, normalFaces;
        std::vector<unsigned> faceSources, faceCornerCounts;
        std::vector<unsigned> materials;
        // Reused corner buffer: a per-face std::vector allocated once per
        // source polygon (~300k allocations per watercolor chunk).
        std::vector<unsigned> face;
        const auto readFaces = [&](Data& data, std::size_t count,
                                   std::vector<std::array<unsigned, 3>>& out) {
            const auto sourceCount = data.Count();
            const bool geometry = &out == &faces;
            if (!geometry)
                Require(sourceCount == faceCornerCounts.size(), "x-normal-faces");
            if (geometry)
                faceCornerCounts.reserve(sourceCount);
            for (unsigned i = 0; i < sourceCount; ++i) {
                const auto corners = data.Count();
                Require(corners >= 3 && corners - 2 <= Limit - out.size(), "x-face-size");
                if (geometry)
                    faceCornerCounts.push_back(corners);
                else
                    Require(corners == faceCornerCounts[i], "x-normal-face-corners");
                face.resize(corners);
                for (auto& v : face) {
                    v = data.Count();
                    Require(v < count, "x-vertex-index");
                }
                // X MeshFace polygons use D3DX's first-corner triangle fan.
                // Preserve each source face's material and independently indexed
                // normal corners when expanding it into the render index list.
                for (unsigned c = 1; c + 1 < corners; ++c) {
                    out.push_back({face[0], face[c], face[c + 1]});
                    if (geometry)
                        faceSources.push_back(i);
                }
            }
        };
        {
            Data data{*mesh};
            positions.resize(data.Count());
            Require(!positions.empty(), "x-empty-mesh");
            for (auto& p : positions)
                for (auto& v : p)
                    v = data.Float();
            readFaces(data, positions.size(), faces);
            data.End();
        }
        bool hasMaterials = false, hasVertexColors = false;
        for (const auto& node : mesh->children) {
            Data data{node};
            if (node.type == "MeshNormals") {
                Require(normals.empty(), "x-duplicate-normals");
                normals.resize(data.Count());
                for (auto& p : normals)
                    for (auto& v : p)
                        v = data.Float();
                readFaces(data, normals.size(), normalFaces);
                Require(normalFaces.size() == faces.size(), "x-normal-faces");
                data.End();
            } else if (node.type == "MeshTextureCoords") {
                Require(uvs.empty(), "x-duplicate-uvs");
                uvs.resize(data.Count());
                Require(uvs.size() == positions.size(), "x-uv-count");
                for (auto& uv : uvs)
                    for (auto& v : uv)
                        v = data.Float();
                data.End();
            } else if (node.type == "MeshMaterialList") {
                Require(!hasMaterials, "x-duplicate-materials");
                hasMaterials = true;
                const auto count = data.Count();
                materials.resize(data.Count());
                Require(count && !faceSources.empty() && materials.size() == faceSources.back() + 1,
                        "x-material-faces");
                for (auto& index : materials) {
                    index = data.Count();
                    Require(index < count, "x-material-index");
                }
                data.End();
                for (const auto& child : node.children) {
                    const Node* source = &child;
                    if (child.type == "reference") {
                        const auto found = named.find(child.name);
                        Require(found != named.end(), "x-unresolved-material-reference");
                        source = found->second;
                    }
                    Require(source->type == "Material", "x-material-child");
                    AccessoryMaterial material;
                    Data m{*source};
                    for (auto& v : material.diffuse)
                        v = m.Float();
                    material.ambient = material.diffuse;
                    material.shininess = m.Float();
                    for (auto& v : material.specular)
                        v = m.Float();
                    for (auto& v : material.emissive)
                        v = m.Float();
                    m.End();
                    if (operationMesh)
                        material.ambient = {};
                    else
                        for (unsigned c = 0; c < 3; ++c) {
                            material.diffuse[c] *= .1f;
                            material.specular[c] *= .1f;
                        }
                    for (const auto& texture : source->children) {
                        Require(texture.type == "TextureFilename" &&
                                    material.originalTextureBytes.empty() &&
                                    texture.values.size() == 1 &&
                                    texture.values[0].kind == Token::String,
                                "x-material-extension-not-supported");
                        material.originalTextureBytes = parser.lexer.texts[texture.values[0].text];
                        Require(text::DecodeCp932(material.originalTextureBytes, material.texture),
                                "x-texture-encoding");
                    }
                    next->materials_.push_back(std::move(material));
                }
                Require(next->materials_.size() == count, "x-material-count");
            } else if (node.type == "MeshVertexColors") {
                Require(!hasVertexColors, "x-duplicate-colors");
                hasVertexColors = true;
                const auto count = data.Count();
                for (unsigned i = 0; i < count; ++i) {
                    Require(data.Count() < positions.size(), "x-color-index");
                    for (unsigned c = 0; c < 4; ++c) {
                        const auto value = data.Float();
                        if (operationMesh)
                            Require(value == 1, "x-operation-mesh-vertex-color");
                    }
                }
                data.End();
            } else
                throw std::runtime_error("x-mesh-extension-not-supported:" + node.type);
        }
        if (operationMesh && normals.empty())
            for (const auto& face : faces) {
                const auto& a = positions[face[0]];
                const auto& b = positions[face[1]];
                const auto& c = positions[face[2]];
                const cpu_math::Vec3 ab{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
                const cpu_math::Vec3 ac{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                const auto index = unsigned(normals.size());
                normals.push_back({ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2],
                                   ab[0] * ac[1] - ab[1] * ac[0]});
                normalFaces.push_back({index, index, index});
            }
        const bool generateNormals =
            !operationMesh && (normals.empty() || uvs.empty() || hasVertexColors);
        if (normals.empty()) {
            normals.resize(positions.size());
            normalFaces = faces;
        }
        Require(hasMaterials && !faces.empty(), "x-explicit-materials-required");
        for (auto& normal : normals) {
            const float length =
                std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
            const float inverse = length > 0 ? 1.f / length : 0;
            for (auto& v : normal)
                v *= inverse;
        }
        // Split-vertex lookup keyed by (position, normal).  The ordered std::map
        // this replaces did one red-black node allocation per unique pair
        // (~800k per watercolor chunk) and O(log n) lookups for a key that is
        // already a machine word.  The flat table assigns vertex slots in the
        // same first-encounter order, so the imported vertex list is identical.
        const auto vertexHash = [](std::uint64_t key) {
            key ^= key >> 33;
            key *= 0xff51afd7ed558ccdull;
            key ^= key >> 33;
            key *= 0xc4ceb9fe1a85ec53ull;
            key ^= key >> 33;
            return key;
        };
        std::size_t tableMask = 16;
        while (tableMask < faces.size() * 6)
            tableMask <<= 1;
        std::vector<std::uint64_t> tableKeys(tableMask, 0);
        std::vector<unsigned> tableSlots(tableMask, 0);
        const auto lookupVertex = [&](unsigned p, unsigned n, bool& inserted) {
            const std::uint64_t key = (std::uint64_t(p) << 32) | n;
            std::size_t slot = std::size_t(vertexHash(key)) & (tableMask - 1);
            for (;;) {
                if (!tableKeys[slot]) {
                    tableKeys[slot] = key + 1;
                    tableSlots[slot] = unsigned(next->vertices_.size());
                    inserted = true;
                    return tableSlots[slot];
                }
                if (tableKeys[slot] == key + 1) {
                    inserted = false;
                    return tableSlots[slot];
                }
                slot = (slot + 1) & (tableMask - 1);
            }
        };
        std::vector<std::vector<unsigned>> groups(next->materials_.size());
        for (std::size_t f = 0; f < faces.size(); ++f)
            for (unsigned c = 0; c < 3; ++c) {
                const auto p = faces[f][c], n = normalFaces[f][c];
                bool inserted = false;
                const auto index = lookupVertex(p, n, inserted);
                if (inserted) {
                    Require(next->vertices_.size() < Limit, "x-split-vertex-limit");
                    AccessoryVertex v;
                    v.position = positions[p];
                    // D3DXLoadMeshFromX applies the static root's identity
                    // coordinate transform. Its measured x64 reciprocal of
                    // homogeneous W=1 is the float below one, even without a
                    // Frame node. Preserve that import boundary before any
                    // accessory/world/projected-shadow transforms are built.
                    for (auto& component : v.position)
                        component = component == 0 ? 0 : component * 0x1.fffffep-1f;
                    v.normal = normals[n];
                    if (!uvs.empty())
                        v.uv = uvs[p];
                    next->vertices_.push_back(v);
                }
                groups[materials[faceSources[f]]].push_back(index);
            }
        if (generateNormals) {
            // The native accessory loader clones non-XYZ/NORMAL/TEX1 meshes
            // into FVF 274 and calls D3DXComputeNormals without adjacency.
            // Accumulate angle-weighted face normals at the split vertices,
            // after the same root-position import transform as that clone.
            for (auto& vertex : next->vertices_)
                vertex.normal = {};
            for (const auto& group : groups)
                for (std::size_t i = 0; i < group.size(); i += 3) {
                    AccessoryVertex* v[]{&next->vertices_[group[i]], &next->vertices_[group[i + 1]],
                                         &next->vertices_[group[i + 2]]};
                    cpu_math::Vec3 ab{}, ac{};
                    for (unsigned c = 0; c < 3; ++c) {
                        ab[c] = v[1]->position[c] - v[0]->position[c];
                        ac[c] = v[2]->position[c] - v[0]->position[c];
                    }
                    cpu_math::Vec3 normal{ab[1] * ac[2] - ab[2] * ac[1],
                                          ab[2] * ac[0] - ab[0] * ac[2],
                                          ab[0] * ac[1] - ab[1] * ac[0]};
                    const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] +
                                                   normal[2] * normal[2]);
                    if (!(length > 0))
                        continue;
                    for (auto& value : normal)
                        value /= length;
                    for (unsigned corner = 0; corner < 3; ++corner) {
                        float dot = 0, a2 = 0, b2 = 0;
                        cpu_math::Vec3 a{}, b{};
                        for (unsigned c = 0; c < 3; ++c) {
                            a[c] = v[(corner + 1) % 3]->position[c] - v[corner]->position[c];
                            b[c] = v[(corner + 2) % 3]->position[c] - v[corner]->position[c];
                            a2 += a[c] * a[c];
                            b2 += b[c] * b[c];
                        }
                        if (!(a2 > 0 && b2 > 0))
                            continue;
                        const float inverseA = 1.f / std::sqrt(a2), inverseB = 1.f / std::sqrt(b2);
                        for (unsigned c = 0; c < 3; ++c) {
                            a[c] *= inverseA;
                            b[c] *= inverseB;
                            dot += a[c] * b[c];
                        }
                        const float angle = std::acos(std::clamp(dot, -1.f, 1.f));
                        for (unsigned c = 0; c < 3; ++c)
                            v[corner]->normal[c] += normal[c] * angle;
                    }
                }
            for (auto& vertex : next->vertices_) {
                auto& n = vertex.normal;
                const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (length > 0)
                    for (auto& value : n)
                        value /= length;
            }
        }
        for (unsigned m = 0; m < groups.size(); ++m)
            if (!groups[m].empty()) {
                next->subsets_.push_back(
                    {m, std::uint32_t(next->indices_.size()), std::uint32_t(groups[m].size())});
                next->indices_.insert(next->indices_.end(), groups[m].begin(), groups[m].end());
            }
        output = std::move(next);
        reason.clear();
        return true;
    } catch (const std::exception& e) {
        reason = e.what();
        return false;
    }
}
}
