#include "ray_script_ir.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>

namespace mikudancestudio::graphics {
namespace {

std::string_view Trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    return text;
}

bool StartsWith(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

bool IsIdentifierChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

// Small recursive-descent evaluator for the #if subset ray.fx uses: identifiers,
// integer literals, ! && || == != < <= > >= and parentheses. An undefined
// identifier is 0, exactly like the C preprocessor.
class GuardExpression {
public:
    GuardExpression(std::string_view text, const RayDefines& defines)
        : text_(text), defines_(defines) {}

    bool Evaluate() {
        index_ = 0;
        Tokenize();
        if (tokens_.empty())
            return false;
        const auto value = ParseOr();
        if (!ok_ || index_ != tokens_.size())
            return false;
        return value != 0;
    }

private:
    void Tokenize() {
        std::size_t i = 0;
        while (i < text_.size()) {
            const char c = text_[i];
            if (std::isspace(static_cast<unsigned char>(c))) {
                ++i;
                continue;
            }
            if (IsIdentifierChar(c) && !std::isdigit(static_cast<unsigned char>(c))) {
                std::size_t begin = i;
                while (i < text_.size() && IsIdentifierChar(text_[i]))
                    ++i;
                tokens_.emplace_back(text_.substr(begin, i - begin));
                continue;
            }
            if (std::isdigit(static_cast<unsigned char>(c))) {
                std::size_t begin = i;
                while (i < text_.size() && std::isdigit(static_cast<unsigned char>(text_[i])))
                    ++i;
                tokens_.emplace_back(text_.substr(begin, i - begin));
                continue;
            }
            if (i + 1 < text_.size()) {
                const std::string_view two = text_.substr(i, 2);
                if (two == "&&" || two == "||" || two == "==" || two == "!=" || two == "<=" ||
                    two == ">=") {
                    tokens_.emplace_back(two);
                    i += 2;
                    continue;
                }
            }
            tokens_.emplace_back(std::string(1, c));
            ++i;
        }
    }

    bool Accept(std::string_view token) {
        if (index_ < tokens_.size() && tokens_[index_] == token) {
            ++index_;
            return true;
        }
        return false;
    }

    long long ParseOr() {
        long long value = ParseAnd();
        while (Accept("||")) {
            const long long right = ParseAnd();
            value = (value || right) ? 1 : 0;
        }
        return value;
    }

    long long ParseAnd() {
        long long value = ParseComparison();
        while (Accept("&&")) {
            const long long right = ParseComparison();
            value = (value && right) ? 1 : 0;
        }
        return value;
    }

    long long ParseComparison() {
        long long value = ParseUnary();
        while (index_ < tokens_.size()) {
            const std::string& op = tokens_[index_];
            if (op != "==" && op != "!=" && op != "<" && op != "<=" && op != ">" && op != ">=")
                break;
            ++index_;
            const long long right = ParseUnary();
            if (op == "==")
                value = value == right;
            else if (op == "!=")
                value = value != right;
            else if (op == "<")
                value = value < right;
            else if (op == "<=")
                value = value <= right;
            else if (op == ">")
                value = value > right;
            else
                value = value >= right;
        }
        return value;
    }

    long long ParseUnary() {
        if (Accept("!"))
            return ParseUnary() ? 0 : 1;
        if (Accept("-"))
            return -ParseUnary();
        return ParsePrimary();
    }

    long long ParsePrimary() {
        if (index_ >= tokens_.size()) {
            ok_ = false;
            return 0;
        }
        if (tokens_[index_] == "defined") {
            ++index_;
            const bool parenthesis = Accept("(");
            if (index_ >= tokens_.size()) {
                ok_ = false;
                return 0;
            }
            const std::string& name = tokens_[index_++];
            const bool defined = defines_.count(name) != 0;
            if (parenthesis && !Accept(")")) {
                ok_ = false;
                return 0;
            }
            return defined ? 1 : 0;
        }
        if (Accept("(")) {
            const long long value = ParseOr();
            if (!Accept(")")) {
                ok_ = false;
                return 0;
            }
            return value;
        }
        const std::string& token = tokens_[index_++];
        if (token.empty())
            return 0;
        if (std::isdigit(static_cast<unsigned char>(token.front())))
            return std::strtoll(token.c_str(), nullptr, 10);
        const auto found = defines_.find(token);
        return found == defines_.end() ? 0 : found->second;
    }

    std::string_view text_;
    const RayDefines& defines_;
    std::vector<std::string> tokens_;
    std::size_t index_ = 0;
    bool ok_ = true;
};

bool ParseAttributes(std::string_view attributes, RayTargetDecl& decl) {
    if (const auto format = attributes.find("Format"); format != std::string_view::npos) {
        const auto equals = attributes.find('=', format);
        if (equals != std::string_view::npos) {
            const auto open = attributes.find('"', equals);
            const auto close =
                open == std::string_view::npos ? open : attributes.find('"', open + 1);
            if (open != std::string_view::npos && close != std::string_view::npos)
                decl.format = std::string(attributes.substr(open + 1, close - open - 1));
        }
    }
    const auto readPair = [&](std::string_view key, float& x, float& y, bool asInteger,
                              std::uint32_t& ix, std::uint32_t& iy) {
        const auto at = attributes.find(key);
        if (at == std::string_view::npos)
            return;
        const auto equals = attributes.find('=', at);
        const auto open = equals == std::string_view::npos ? equals : attributes.find('{', equals);
        const auto close = open == std::string_view::npos ? open : attributes.find('}', open + 1);
        if (open == std::string_view::npos || close == std::string_view::npos)
            return;
        const std::string body(attributes.substr(open + 1, close - open - 1));
        const auto comma = body.find(',');
        if (comma == std::string::npos)
            return;
        const auto left = std::strtod(body.substr(0, comma).c_str(), nullptr);
        const auto right = std::strtod(body.substr(comma + 1).c_str(), nullptr);
        if (asInteger) {
            ix = static_cast<std::uint32_t>(left);
            iy = static_cast<std::uint32_t>(right);
        } else {
            x = static_cast<float>(left);
            y = static_cast<float>(right);
        }
    };
    readPair("ViewportRatio", decl.scaleX, decl.scaleY, false, decl.width, decl.height);
    readPair("Dimensions", decl.scaleX, decl.scaleY, true, decl.width, decl.height);
    return true;
}

bool ApplyCommand(RayScriptIr& ir, std::string_view key, std::string_view value, std::uint32_t line,
                  std::string& reason) {
    const auto push = [&](RayStepKind kind, int target, std::uint32_t slot, std::string name) {
        RayStep step;
        step.kind = kind;
        step.target = target;
        step.slot = slot;
        step.name = std::move(name);
        step.bindings = ir.steps.empty() ? RayBindingState{} : ir.steps.back().bindings;
        step.sourceLine = line;
        ir.steps.push_back(std::move(step));
        return &ir.steps.back();
    };

    if (StartsWith(key, "RenderColorTarget")) {
        const auto suffix = key.substr(std::string_view("RenderColorTarget").size());
        std::uint32_t slot = 0;
        if (suffix.size() == 1) {
            if (suffix[0] < '0' || suffix[0] > '3') {
                reason = "ray_script_invalid_color_target_slot";
                return false;
            }
            slot = static_cast<std::uint32_t>(suffix[0] - '0');
        } else if (!suffix.empty()) {
            reason = "ray_script_invalid_color_target_slot";
            return false;
        }
        const int target = value.empty() ? -1 : ir.InternTarget(value, RayTargetKind::Color);
        RayStep* step = push(RayStepKind::BindColor, target, slot, {});
        step->bindings.color[slot] = target;
        return true;
    }
    if (key == "RenderDepthStencilTarget") {
        const int target = value.empty() ? -1 : ir.InternTarget(value, RayTargetKind::Depth);
        RayStep* step = push(RayStepKind::BindDepth, target, 0, {});
        step->bindings.depth = target;
        return true;
    }
    if (key == "ClearSetColor") {
        push(RayStepKind::SetClearColor, -1, 0, std::string(value));
        return true;
    }
    if (key == "ClearSetDepth") {
        push(RayStepKind::SetClearDepth, -1, 0, std::string(value));
        return true;
    }
    if (key == "ClearSetStencil")
        return true; // Stencil clear values are not representable yet; see the report.
    if (key == "Clear") {
        if (value == "Color") {
            push(RayStepKind::ClearColor, -1, 0, {});
            return true;
        }
        if (value == "Depth" || value == "Stencil") {
            push(RayStepKind::ClearDepth, -1, 0, {});
            return true;
        }
        if (value == "All") {
            push(RayStepKind::ClearColor, -1, 0, {});
            push(RayStepKind::ClearDepth, -1, 0, {});
            return true;
        }
        reason = "ray_script_unknown_clear_target";
        return false;
    }
    if (key == "Pass") {
        if (value.empty()) {
            reason = "ray_script_empty_pass_name";
            return false;
        }
        RayStep* step = push(RayStepKind::Draw, -1, 0, std::string(value));
        RayPassIr pass;
        pass.name = std::string(value);
        for (int i = 0; i < 4; ++i)
            pass.colors[i] = step->bindings.color[i];
        pass.depth = step->bindings.depth;
        pass.sourceLine = line;
        pass.step = static_cast<std::uint32_t>(ir.steps.size() - 1);
        ir.passes.push_back(std::move(pass));
        return true;
    }
    if (key == "ScriptExternal") {
        if (value.empty()) {
            reason = "ray_script_empty_script_external";
            return false;
        }
        push(RayStepKind::ScriptExternal, -1, 0, std::string(value));
        ++ir.scriptExternalCount;
        return true;
    }
    if (key == "Draw")
        return true; // Pass-level script attribute (Draw=Buffer), not a scene command.
    reason = "ray_script_unsupported_command:" + std::string(key);
    return false;
}

} // namespace

std::vector<std::string> RayScriptIr::UndeclaredPasses() const {
    std::vector<std::string> missing;
    for (const auto& pass : passes) {
        const bool declared = std::find(declaredPasses.begin(), declaredPasses.end(), pass.name) !=
                              declaredPasses.end();
        const bool already = std::find(missing.begin(), missing.end(), pass.name) != missing.end();
        if (!declared && !already)
            missing.push_back(pass.name);
    }
    return missing;
}

int RayScriptIr::FindTarget(std::string_view name) const {
    for (std::size_t i = 0; i < targets.size(); ++i)
        if (targets[i].name == name)
            return static_cast<int>(i);
    return -1;
}

int RayScriptIr::InternTarget(std::string_view name, RayTargetKind kind) {
    if (const int found = FindTarget(name); found >= 0)
        return found;
    RayTargetDecl decl;
    decl.name = std::string(name);
    decl.kind = kind;
    targets.push_back(std::move(decl));
    return static_cast<int>(targets.size() - 1);
}

std::size_t RayScriptIr::ColorTargetCount() const {
    std::size_t count = 0;
    for (const auto& target : targets)
        if (target.kind == RayTargetKind::Color)
            ++count;
    return count;
}

std::size_t RayScriptIr::DepthTargetCount() const {
    std::size_t count = 0;
    for (const auto& target : targets)
        if (target.kind == RayTargetKind::Depth)
            ++count;
    return count;
}

bool EvaluateRayCondition(std::string_view expression, const RayDefines& defines) {
    GuardExpression evaluator(expression, defines);
    return evaluator.Evaluate();
}

bool ParseRayDefines(std::string_view text, RayDefines& defines) {
    std::size_t pos = 0;
    while (pos < text.size()) {
        auto end = text.find('\n', pos);
        if (end == std::string_view::npos)
            end = text.size();
        std::string_view line = Trim(text.substr(pos, end - pos));
        pos = end + 1;
        if (!StartsWith(line, "#define"))
            continue;
        line = Trim(line.substr(std::string_view("#define").size()));
        std::size_t split = 0;
        while (split < line.size() && !std::isspace(static_cast<unsigned char>(line[split])))
            ++split;
        const std::string name(line.substr(0, split));
        std::string_view rest = Trim(line.substr(split));
        if (const auto comment = rest.find("//"); comment != std::string_view::npos)
            rest = Trim(rest.substr(0, comment));
        if (name.empty() || rest.empty())
            continue;
        char* stop = nullptr;
        const long long value = std::strtoll(std::string(rest).c_str(), &stop, 0);
        if (stop && *stop == '\0')
            defines[name] = value;
    }
    return true;
}

bool ParseRayScript(std::string_view source, const RayDefines& defines, RayScriptIr& ir,
                    std::string& reason) {
    ir = {};
    // A guard carries its parent's state: #elif/#else must stay inactive when an
    // enclosing #if is false, even if their own condition would be true.
    struct Guard {
        bool parentActive = true;
        bool active = false;
        bool taken = false;
    };
    std::vector<Guard> guards;
    bool inTechnique = false;
    bool inBody = false;
    int bodyDepth = 0;
    std::uint32_t lineNumber = 0;
    std::size_t pos = 0;
    while (pos <= source.size()) {
        auto end = source.find('\n', pos);
        if (end == std::string_view::npos)
            end = source.size();
        const std::string_view line = source.substr(pos, end - pos);
        ++lineNumber;
        pos = end + 1;
        const std::string_view trimmed = Trim(line);
        const bool active = guards.empty() || guards.back().active;

        if (StartsWith(trimmed, "#if")) {
            const bool parentActive = active;
            bool condition = false;
            if (StartsWith(trimmed, "#ifdef") || StartsWith(trimmed, "#ifndef")) {
                const bool ifndef = StartsWith(trimmed, "#ifndef");
                const auto name = Trim(trimmed.substr(ifndef ? 7 : 6));
                const bool defined = defines.count(std::string(name)) != 0;
                condition = ifndef ? !defined : defined;
            } else if (parentActive) {
                GuardExpression expression(trimmed.substr(3), defines);
                condition = expression.Evaluate();
            }
            Guard guard;
            guard.parentActive = parentActive;
            guard.active = parentActive && condition;
            guard.taken = guard.active;
            guards.push_back(guard);
            if (end == source.size())
                break;
            continue;
        }
        if (StartsWith(trimmed, "#elif")) {
            if (guards.empty()) {
                reason = "ray_script_unbalanced_elif";
                return false;
            }
            Guard& guard = guards.back();
            bool condition = false;
            if (guard.parentActive && !guard.taken) {
                GuardExpression expression(trimmed.substr(5), defines);
                condition = expression.Evaluate();
            }
            guard.active = guard.parentActive && !guard.taken && condition;
            guard.taken = guard.taken || guard.active;
            if (end == source.size())
                break;
            continue;
        }
        if (StartsWith(trimmed, "#else")) {
            if (guards.empty()) {
                reason = "ray_script_unbalanced_else";
                return false;
            }
            Guard& guard = guards.back();
            guard.active = guard.parentActive && !guard.taken;
            guard.taken = true;
            if (end == source.size())
                break;
            continue;
        }
        if (StartsWith(trimmed, "#endif")) {
            if (guards.empty()) {
                reason = "ray_script_unbalanced_endif";
                return false;
            }
            guards.pop_back();
            if (end == source.size())
                break;
            continue;
        }
        if (!active) {
            if (end == source.size())
                break;
            continue;
        }

        if (!inTechnique) {
            if (StartsWith(trimmed, "technique ") && trimmed.back() != '\\') {
                inTechnique = true;
                inBody = false;
                bodyDepth = 0;
                // A one-line technique ("technique X<...>{}") has no script body.
                if (trimmed.rfind("{}") != std::string_view::npos ||
                    (trimmed.back() == '{' && trimmed.find('"') == std::string_view::npos))
                    inTechnique = false;
            }
            if (end == source.size())
                break;
            continue;
        }

        if (!inBody) {
            // The technique body starts at the line holding the opening brace.
            if (trimmed == "{" || trimmed == ">{" ||
                trimmed.rfind("{}") != std::string_view::npos) {
                if (trimmed.rfind("{}") != std::string_view::npos) {
                    inTechnique = false; // empty body
                } else {
                    inBody = true;
                    bodyDepth = 1;
                }
                if (end == source.size())
                    break;
                continue;
            }
        } else {
            // Declared pass entries: the unit MME compiles to SPIR-V. They are
            // counted even when the default script never binds them.
            if (trimmed.back() != '\\' && StartsWith(trimmed, "pass ")) {
                const auto name = Trim(trimmed.substr(5));
                std::size_t length = 0;
                while (length < name.size() && IsIdentifierChar(name[length]))
                    ++length;
                if (length)
                    ir.declaredPasses.emplace_back(name.substr(0, length));
            }
            for (const char c : trimmed) {
                if (c == '{')
                    ++bodyDepth;
                else if (c == '}' && --bodyDepth <= 0) {
                    inBody = false;
                    inTechnique = false;
                    break;
                }
            }
            if (end == source.size())
                break;
            continue;
        }

        std::size_t cursor = 0;
        while (cursor < line.size()) {
            const auto open = line.find('"', cursor);
            if (open == std::string_view::npos)
                break;
            std::size_t scan = open + 1;
            std::string text;
            bool closed = false;
            while (scan < line.size()) {
                if (line[scan] == '\\' && scan + 1 < line.size()) {
                    text.push_back(line[scan + 1]);
                    scan += 2;
                    continue;
                }
                if (line[scan] == '"') {
                    closed = true;
                    break;
                }
                text.push_back(line[scan]);
                ++scan;
            }
            if (!closed)
                break;
            cursor = scan + 1;
            std::size_t begin = 0;
            while (begin <= text.size()) {
                auto stop = text.find(';', begin);
                if (stop == std::string::npos)
                    stop = text.size();
                const std::string_view command =
                    Trim(std::string_view(text).substr(begin, stop - begin));
                begin = stop + 1;
                if (command.empty())
                    continue;
                const auto equals = command.find('=');
                if (equals == std::string_view::npos)
                    continue;
                const std::string_view key = Trim(command.substr(0, equals));
                const std::string_view value = Trim(command.substr(equals + 1));
                if (key.empty())
                    continue;
                ++ir.commandCount;
                std::string applied;
                if (!ApplyCommand(ir, key, value, lineNumber, applied)) {
                    reason = applied + " (line " + std::to_string(lineNumber) + ")";
                    return false;
                }
            }
        }
        if (end == source.size())
            break;
    }
    if (!guards.empty()) {
        reason = "ray_script_unbalanced_conditionals";
        return false;
    }
    reason.clear();
    return true;
}

bool ParseRayTargetDeclarations(std::string_view source, std::vector<RayTargetDecl>& out,
                                std::string& reason) {
    for (const std::string_view token : {"RENDERCOLORTARGET", "RENDERDEPTHSTENCILTARGET"}) {
        std::size_t pos = 0;
        while ((pos = source.find(token, pos)) != std::string_view::npos) {
            const bool depth = token == "RENDERDEPTHSTENCILTARGET";
            std::size_t value = pos + token.size();
            const auto colon = source.rfind(':', pos);
            if (colon == std::string_view::npos) {
                pos = value;
                continue;
            }
            std::size_t nameEnd = colon;
            while (nameEnd > 0 && std::isspace(static_cast<unsigned char>(source[nameEnd - 1])))
                --nameEnd;
            std::size_t nameBegin = nameEnd;
            while (nameBegin > 0 && IsIdentifierChar(source[nameBegin - 1]))
                --nameBegin;
            if (nameBegin == nameEnd) {
                pos = value;
                continue;
            }
            RayTargetDecl decl;
            decl.name = std::string(source.substr(nameBegin, nameEnd - nameBegin));
            decl.kind = depth ? RayTargetKind::Depth : RayTargetKind::Color;
            while (value < source.size() && std::isspace(static_cast<unsigned char>(source[value])))
                ++value;
            if (value < source.size() && source[value] == '<') {
                int nesting = 0;
                std::size_t scan = value;
                for (; scan < source.size(); ++scan) {
                    if (source[scan] == '<')
                        ++nesting;
                    else if (source[scan] == '>' && --nesting == 0) {
                        ++scan;
                        break;
                    }
                }
                ParseAttributes(source.substr(value, scan - value), decl);
                value = scan;
            }
            out.push_back(std::move(decl));
            pos = value;
        }
    }
    reason.clear();
    return true;
}

void MergeRayTargetDeclarations(const std::vector<RayTargetDecl>& declarations, RayScriptIr& ir) {
    for (auto& target : ir.targets) {
        const RayTargetDecl* last = nullptr;
        for (const auto& decl : declarations)
            if (decl.name == target.name)
                last = &decl;
        if (!last)
            continue;
        target.format = last->format;
        target.scaleX = last->scaleX;
        target.scaleY = last->scaleY;
        target.width = last->width;
        target.height = last->height;
        target.kind = last->kind;
    }
}

bool ParseRayGraphicsFormat(std::string_view token, GraphicsFormat& format) {
    if (token.empty() || token == "A8R8G8B8" || token == "A8B8G8R8" || token == "X8R8G8B8" ||
        token == "DEFAULT") {
        format = GraphicsFormat::Rgba8Unorm;
        return true;
    }
    if (token == "A16B16G16R16F") {
        format = GraphicsFormat::Rgba16Float;
        return true;
    }
    if (token == "L8" || token == "A8") {
        format = GraphicsFormat::R8Unorm;
        return true;
    }
    if (token == "R32F") {
        format = GraphicsFormat::R32Float;
        return true;
    }
    if (token == "D24S8") {
        format = GraphicsFormat::Depth24Stencil8;
        return true;
    }
    // A8L8 (RG8), R16F and A2B10G10R10 are real Ray targets but have no RHI
    // format yet; substituting another format would change pixels silently.
    return false;
}

} // namespace mikudancestudio::graphics
