#pragma once
#include "mme_legacy_api.h"
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace mikudancestudio::mme::detail {
// Each instruction produces one binary64 component. Bindings address the
// already packed b1 block, so draw, offscreen and export use the same inputs.
struct MatrixPreshader {
    enum class Op {
        Literal,
        Input,
        Add,
        Sub,
        Mul,
        Div,
        Neg,
        Sqrt,
        Pow,
        Ceil,
        Min,
        Max,
        Sign,
        Any,
        Select
    };
    struct Instruction {
        Op op;
        unsigned a{}, b{}, c{};
        double literal{};
    };
    struct Output {
        unsigned variable;
        std::array<unsigned, 16> components;
    };
    std::vector<Instruction> code;
    std::vector<Output> outputs;
    std::vector<unsigned> inputOffsets;
    void Evaluate(const std::vector<std::uint8_t>& block, std::vector<float>& result) const;
};
std::shared_ptr<MatrixPreshader> CompileMatrixPreshader(const MmeLegacyProgram&,
                                                        const MmeLegacyPacking&);
}
