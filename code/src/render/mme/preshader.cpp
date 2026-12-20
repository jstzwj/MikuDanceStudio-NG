#include "preshader.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace mikudancestudio::mme::detail {
namespace {
using Op = MatrixPreshader::Op;
struct Unsupported {};
void Require(bool ok) {
    if (!ok)
        throw Unsupported{};
}

// Values carry the HLSL shape while their components refer to earlier scalar
// instructions. Node zero denotes an unassigned local or matrix row.
struct Value {
    unsigned rows = 1, cols = 1;
    std::vector<unsigned> data;
    bool integer = false;
    bool SameShape(const Value& v) const { return rows == v.rows && cols == v.cols; }
};
using Scope = std::map<std::string, Value>;
Value Type(const std::string& name) {
    Value v;
    if (name == "int")
        v.integer = true;
    else if (name != "float") {
        Require(name.compare(0, 5, "float") == 0 && (name.size() == 6 || name.size() == 8));
        auto width = [](char c) {
            Require(c >= '2' && c <= '4');
            return unsigned(c - '0');
        };
        v.cols = width(name[5]);
        if (name.size() == 8) {
            Require(name[6] == 'x');
            v.rows = v.cols;
            v.cols = width(name[7]);
        }
    }
    v.data.resize(v.rows * v.cols);
    return v;
}
struct Tokens {
    std::vector<std::string> words;
    std::size_t at{};
    explicit Tokens(const std::string& joined) {
        Require(joined.size() <= 32768);
        // The effect parser has already lexed these bodies and initializers.
        std::istringstream stream(joined);
        for (std::string word; stream >> word;)
            words.push_back(std::move(word));
    }
    bool End() const { return at == words.size(); }
    std::string Peek() const { return End() ? "" : words[at]; }
    std::string Pop() {
        Require(!End());
        return words[at++];
    }
    bool Eat(const char* s) {
        if (Peek() != s)
            return false;
        ++at;
        return true;
    }
    void Need(const char* s) { Require(Eat(s)); }
};
struct Builder {
    const MmeLegacyProgram& fx;
    MatrixPreshader& plan;
    const std::map<std::string, unsigned>& variables;
    const std::map<unsigned, unsigned>& offsets;
    Scope globals;
    std::vector<std::string> initialized;
    unsigned depth = 0, work = 0;
    struct Nest {
        unsigned& depth;
        explicit Nest(unsigned& d) : depth(d) {
            Require(depth < 48);
            ++depth;
        }
        ~Nest() { --depth; }
    };
    unsigned Emit(Op op, unsigned a = 0, unsigned b = 0, unsigned c = 0, double n = 0) {
        Require(plan.code.size() < 16384);
        plan.code.push_back({op, a, b, c, n});
        return unsigned(plan.code.size() - 1);
    }
    Value Scalar(double x, bool integer = false) {
        return {1, 1, {Emit(Op::Literal, 0, 0, 0, x)}, integer};
    }
    Value Number(std::string word) {
        bool integer = word.find_first_of(".eEfF") == word.npos;
        if (word.back() == 'f' || word.back() == 'F')
            word.pop_back();
        Require(!word.empty());
        float x = 0;
        std::istringstream input(word);
        input.imbue(std::locale::classic());
        input >> std::noskipws >> x;
        Require(input && input.eof() && std::isfinite(x));
        if (integer)
            Require(std::abs(x) < 16777216 && (word.size() == 1 || word.front() != '0'));
        return Scalar(x, integer);
    }
    Value Convert(Value src, const Value& type) {
        if (type.integer && !src.integer) {
            Require(src.data.size() == 1);
            const auto& node = plan.code.at(src.data[0]);
            Require(node.op == Op::Literal && node.literal >= -2147483648. &&
                    node.literal <= 2147483647.);
            src = Scalar(std::trunc(node.literal), true);
        }
        if (src.data.size() == 1 && type.data.size() > 1)
            src.data.resize(type.data.size(), src.data.front());
        else
            Require(src.SameShape(type));
        src.rows = type.rows;
        src.cols = type.cols;
        src.integer = type.integer;
        return src;
    }
    Value Global(const std::string& name) {
        Nest nest(depth);
        if (auto it = globals.find(name); it != globals.end())
            return it->second;
        auto it = variables.find(name);
        Require(it != variables.end());
        const auto& v = fx.variables[it->second];
        Require(!v.array && v.elements == 1);
        auto type = Type(v.type);
        if (v.immutable) {
            Tokens t(v.initializer);
            Scope locals;
            type = Convert(Expression(t, locals), type);
            Require(t.End());
        } else {
            Require(!type.integer);
            auto offset = offsets.find(it->second);
            Require(offset != offsets.end());
            for (unsigned i = 0; i < type.data.size(); ++i)
                type.data[i] = Emit(Op::Input, offset->second + 4 * i);
        }
        globals.emplace(name, type);
        initialized.push_back(name);
        return type;
    }
    Value Binary(Op op, Value a, Value b) {
        Require(!(a.integer && b.integer)); // integer overflow and division use different rules
        const auto shape = a.data.size() == 1 ? b : a;
        Value result = shape;
        result.integer = false;
        a = Convert(a, result);
        b = Convert(b, result);
        for (unsigned i = 0; i < result.data.size(); ++i)
            result.data[i] = Emit(op, a.data[i], b.data[i]);
        return result;
    }
    unsigned Dot(const Value& a, unsigned start, unsigned stride, const Value& b, unsigned other,
                 unsigned step, unsigned n) {
        unsigned sum = 0;
        for (unsigned i = 0; i < n; ++i) {
            auto p = Emit(Op::Mul, a.data[start + i * stride], b.data[other + i * step]);
            sum = i ? Emit(Op::Add, sum, p) : p;
        }
        return sum;
    }
    Value Call(const std::string& name, std::vector<Value> args);
    Value Postfix(Tokens& t, Value v) {
        for (;;) {
            if (t.Eat("[")) {
                unsigned index = Index(t);
                Require(v.rows > 1 && index < v.rows);
                v.data = std::vector<unsigned>(v.data.begin() + index * v.cols,
                                               v.data.begin() + (index + 1) * v.cols);
                v.rows = 1;
            } else if (t.Eat(".")) {
                const auto field = t.Pop();
                Value selected;
                selected.integer = v.integer;
                if (v.rows > 1) {
                    Require(field.size() % 3 == 0);
                    for (std::size_t i = 0; i < field.size(); i += 3) {
                        auto row = unsigned(field[i + 1] - '1'), col = unsigned(field[i + 2] - '1');
                        Require(field[i] == '_' && row < v.rows && col < v.cols);
                        selected.data.push_back(v.data[row * v.cols + col]);
                    }
                } else
                    for (char c : field) {
                        auto i = std::string_view("xyzw").find(c);
                        Require(i < v.cols);
                        selected.data.push_back(v.data[i]);
                    }
                selected.cols = unsigned(selected.data.size());
                Require(selected.cols >= 1 && selected.cols <= 4);
                v = selected;
            } else
                break;
        }
        Require(std::find(v.data.begin(), v.data.end(), 0u) == v.data.end());
        return v;
    }
    unsigned Index(Tokens& t) {
        const auto n = t.Pop();
        Require(n.size() == 1 && n[0] >= '0' && n[0] <= '3');
        t.Need("]");
        return n[0] - '0';
    }
    Value Expression(Tokens& t, Scope& locals, unsigned min = 1) {
        Nest nest(depth);
        Require(++work <= 32768);
        Value left;
        const auto name = t.Pop();
        if (name == "-") {
            left = Expression(t, locals, 3);
            for (auto& n : left.data)
                n = Emit(Op::Neg, n);
        } else if (name == "(") {
            left = Expression(t, locals);
            t.Need(")");
        } else if ((name[0] >= '0' && name[0] <= '9') || name[0] == '.')
            left = Number(name);
        else if (t.Eat("(")) {
            std::vector<Value> args;
            if (!t.Eat(")")) {
                do {
                    Require(args.size() < 16);
                    args.push_back(Expression(t, locals));
                } while (t.Eat(","));
                t.Need(")");
            }
            left = Call(name, std::move(args));
        } else {
            auto i = locals.find(name);
            left = i == locals.end() ? Global(name) : i->second;
        }
        left = Postfix(t, left);
        for (;;) {
            const auto op = t.Peek();
            unsigned prec = (op == "+" || op == "-") ? 1 : (op == "*" || op == "/") ? 2 : 0;
            if (prec < min)
                break;
            t.Pop();
            auto right = Expression(t, locals, prec + 1);
            left = Binary(op == "+"   ? Op::Add
                          : op == "-" ? Op::Sub
                          : op == "*" ? Op::Mul
                                      : Op::Div,
                          left, right);
        }
        return left;
    }
    void Branch(Tokens& t, Scope& locals) {
        Nest nest(depth);
        Scope block = locals;
        t.Need("{");
        while (!t.Eat("}"))
            Statement(t, block);
        for (auto& [k, v] : locals)
            v = block.at(k);
    }
    void Statement(Tokens& t, Scope& locals) {
        Require(++work <= 32768);
        if (t.Eat("if")) {
            t.Need("(");
            auto cond = Expression(t, locals);
            Require(cond.data.size() == 1);
            t.Need(")");
            auto yes = locals, no = locals;
            Branch(t, yes);
            if (t.Eat("else"))
                Branch(t, no);
            for (auto& [k, v] : locals)
                for (unsigned i = 0; i < v.data.size(); ++i) {
                    auto a = yes.at(k).data[i], b = no.at(k).data[i];
                    v.data[i] = a == b ? a : (a && b ? Emit(Op::Select, cond.data[0], a, b) : 0);
                }
            return;
        }
        bool constant = t.Eat("const");
        auto name = t.Pop();
        if (name.rfind("float", 0) == 0 || name == "int") {
            Value value = Type(name);
            name = t.Pop();
            Require(!locals.count(name));
            if (t.Eat("=")) {
                if (t.Eat("{")) {
                    std::vector<Value> fields;
                    do {
                        Require(fields.size() < 16);
                        fields.push_back(Expression(t, locals));
                    } while (t.Eat(","));
                    t.Need("}");
                    std::vector<unsigned> nodes;
                    for (const auto& f : fields)
                        nodes.insert(nodes.end(), f.data.begin(), f.data.end());
                    Require(nodes.size() == value.data.size() && !value.integer);
                    value.data = std::move(nodes);
                } else
                    value = Convert(Expression(t, locals), value);
            } else
                Require(!constant);
            locals.emplace(name, std::move(value));
        } else {
            auto it = locals.find(name);
            Require(!constant && it != locals.end());
            auto& dest = it->second;
            if (t.Eat("[")) {
                auto row = Index(t);
                Require(dest.rows > 1 && row < dest.rows);
                t.Need("=");
                Value shape{1, dest.cols, std::vector<unsigned>(dest.cols)};
                auto v = Convert(Expression(t, locals), shape);
                std::copy(v.data.begin(), v.data.end(), dest.data.begin() + row * dest.cols);
            } else {
                t.Need("=");
                dest = Convert(Expression(t, locals), dest);
            }
        }
        t.Need(";");
    }
};

Value Builder::Call(const std::string& name, std::vector<Value> a) {
    if (name.rfind("float", 0) == 0) {
        Value v = Type(name);
        Require(!a.empty());
        if (a.size() == 1)
            return Convert(a[0], v);
        std::vector<unsigned> parts;
        for (const auto& arg : a)
            parts.insert(parts.end(), arg.data.begin(), arg.data.end());
        Require(parts.size() == v.data.size());
        v.data = std::move(parts);
        return v;
    }
    if (auto it = fx.functions.find(name); it != fx.functions.end()) {
        auto overload = fx.overloads.find(name);
        Require(overload == fx.overloads.end() || overload->second.empty());
        const auto& f = it->second;
        Require(f.parameters.size() == a.size());
        Scope locals;
        for (unsigned i = 0; i < a.size(); ++i) {
            const auto& param = f.parameters[i];
            Require(param.direction == "in");
            locals.emplace(param.name, Convert(a[i], Type(param.type)));
        }
        Tokens t(f.body);
        t.Need("{");
        while (!t.Eat("return"))
            Statement(t, locals);
        auto v = Convert(Expression(t, locals), Type(f.result));
        t.Need(";");
        t.Need("}");
        Require(t.End());
        return v;
    }
    Require(!a.empty());
    Value v = a[0];
    if (name == "any" && a.size() == 1) {
        unsigned result = Emit(Op::Literal);
        for (auto n : v.data)
            result = Emit(Op::Any, result, n);
        return {1, 1, {result}};
    }
    if ((name == "sign" || name == "ceil") && a.size() == 1) {
        for (auto& n : v.data)
            n = Emit(name == "sign" ? Op::Sign : Op::Ceil, n);
        return v;
    }
    if (name == "normalize" && a.size() == 1 && v.rows == 1 && !v.integer) {
        auto length = Emit(Op::Sqrt, Dot(v, 0, 1, v, 0, 1, v.cols));
        for (auto& n : v.data)
            n = Emit(Op::Div, n, length);
        return v;
    }
    Require(a.size() >= 2);
    const auto& b = a[1];
    if (name == "lerp" && a.size() == 3)
        return Binary(Op::Add, v, Binary(Op::Mul, Binary(Op::Sub, b, v), a[2]));
    Require(a.size() == 2);
    if (name == "min" || name == "max" || name == "pow")
        return Binary(name == "min" ? Op::Min : name == "max" ? Op::Max : Op::Pow, v, b);
    if (name == "cross" && v.rows == 1 && v.cols == 3 && v.SameShape(b)) {
        const auto x = v.data;
        for (unsigned i = 0; i < 3; ++i) {
            unsigned j = (i + 1) % 3, k = (i + 2) % 3;
            v.data[i] =
                Emit(Op::Sub, Emit(Op::Mul, x[j], b.data[k]), Emit(Op::Mul, x[k], b.data[j]));
        }
        return v;
    }
    if (name == "dot" && v.rows == 1 && v.SameShape(b))
        return {1, 1, {Dot(v, 0, 1, b, 0, 1, v.cols)}};
    if (name == "mul" && !v.integer && !b.integer && b.rows > 1 && v.cols == b.rows) {
        Value out{v.rows, b.cols, {}};
        for (unsigned r = 0; r < v.rows; ++r)
            for (unsigned c = 0; c < b.cols; ++c)
                out.data.push_back(Dot(v, r * v.cols, 1, b, c, b.cols, v.cols));
        return out;
    }
    throw Unsupported{};
}
}

std::shared_ptr<MatrixPreshader> CompileMatrixPreshader(const MmeLegacyProgram& fx,
                                                        const MmeLegacyPacking& packing) {
    auto plan = std::make_shared<MatrixPreshader>();
    plan->code.push_back({Op::Literal});
    std::map<unsigned, unsigned> offsets;
    for (const auto& b : packing.layout)
        offsets.emplace(b.variable, b.offset);
    std::map<std::string, unsigned> names;
    for (unsigned i = 0; i < fx.variables.size(); ++i)
        names.emplace(fx.variables[i].name, i);
    Builder builder{fx, *plan, names, offsets, {}, {}};
    for (unsigned i = 0; i < fx.variables.size(); ++i) {
        const auto& v = fx.variables[i];
        if (v.type != "float4x4" || !v.immutable || v.constant || v.array || !v.referenced)
            continue;
        const auto before = plan->code.size();
        // Failed lowering keeps the authored shader initializer.
        const auto checkpoint = builder.initialized.size();
        try {
            auto value = builder.Global(v.name);
            MatrixPreshader::Output out{i, {}};
            std::copy(value.data.begin(), value.data.end(), out.components.begin());
            plan->outputs.push_back(out);
        } catch (const Unsupported&) {
            plan->code.resize(before);
            while (builder.initialized.size() > checkpoint) {
                builder.globals.erase(builder.initialized.back());
                builder.initialized.pop_back();
            }
        }
    }
    std::vector<bool> dynamic(plan->code.size());
    for (unsigned i = 0; i < plan->code.size(); ++i) {
        const auto& n = plan->code[i];
        dynamic[i] = n.op == Op::Input || dynamic[n.a] || dynamic[n.b] || dynamic[n.c];
    }
    auto& outputs = plan->outputs;
    outputs.erase(std::remove_if(outputs.begin(), outputs.end(),
                                 [&](const auto& out) {
                                     return std::none_of(out.components.begin(),
                                                         out.components.end(),
                                                         [&](unsigned id) { return dynamic[id]; });
                                 }),
                  outputs.end());
    if (outputs.empty())
        return {};
    auto& inputs = plan->inputOffsets;
    for (const auto& n : plan->code)
        if (n.op == Op::Input)
            inputs.push_back(n.a);
    std::sort(inputs.begin(), inputs.end());
    inputs.erase(std::unique(inputs.begin(), inputs.end()), inputs.end());
    return plan;
}

void MatrixPreshader::Evaluate(const std::vector<std::uint8_t>& block,
                               std::vector<float>& result) const {
    if (block.size() < inputOffsets.back() + sizeof(float))
        throw std::runtime_error("MME_render_parameter_bounds");
    std::vector<double> v(code.size());
    for (unsigned i = 0; i < code.size(); ++i) {
        const auto& n = code[i];
        double x = v[n.op == Op::Input ? 0 : n.a], y = v[n.b];
        double value = 0;
        switch (n.op) {
        case Op::Literal:
            value = n.literal;
            break;
        case Op::Input: {
            float word;
            std::memcpy(&word, block.data() + n.a, 4);
            value = word;
            break;
        }
        case Op::Add:
            value = x + y;
            break;
        case Op::Sub:
            value = x - y;
            break;
        case Op::Mul:
            value = x * y;
            break;
        case Op::Div:
            value = x / y;
            break;
        case Op::Neg:
            value = -x;
            break;
        case Op::Sqrt:
            value = std::sqrt(x);
            break;
        case Op::Pow:
            value = std::pow(x, y);
            break;
        case Op::Ceil:
            value = std::ceil(x);
            break;
        case Op::Sign:
            value = (x > 0) - (x < 0);
            break;
        case Op::Min:
            value = std::min(x, y);
            break;
        case Op::Max:
            value = std::max(x, y);
            break;
        case Op::Any:
            value = x != 0 || y != 0;
            break;
        case Op::Select:
            value = x != 0 ? y : v[n.c];
            break;
        }
        v[i] = value;
    }
    result.clear();
    for (const auto& out : outputs)
        for (auto id : out.components)
            result.push_back(float(v[id]));
}
}
