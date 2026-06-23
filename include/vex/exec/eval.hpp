#pragma once

#include "vex/exec/plan.hpp"
#include "vex/exec/value.hpp"

#include <string>
#include <string_view>

namespace vex::exec {

struct EvalContext {
    const Value* fields = nullptr; // per-record field slots
    std::string_view line;         // raw record text (Op::RawLine)
    const Value* keys = nullptr;   // group key values (aggregate outputs)
    const Value* aggs = nullptr;   // finalized aggregates (aggregate outputs)
    std::string scratch_a;
    std::string scratch_b;
};

// Evaluates a compiled expression for one record. Returned string views stay
// valid as long as the record's inputs do.
Value eval(const Node& node, EvalContext& ctx);

// WHERE semantics: only True passes; False and Unknown (NULL) reject.
inline bool passes(const Node& node, EvalContext& ctx) {
    return truth(eval(node, ctx)) == Truth::True;
}

} // namespace vex::exec
