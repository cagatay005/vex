#pragma once

#include "vex/exec/plan.hpp"
#include "vex/exec/value.hpp"

#include <cstddef>
#include <deque>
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

    // Call when moving to another record: strings made by functions for the previous
    // one are then reused.
    void begin_record() noexcept { made_used_ = 0; }

    // An empty string that lives until the next begin_record().
    std::string& make_string() {
        if (made_used_ == made_.size()) {
            made_.emplace_back(); // a deque: earlier strings stay where they are
        }
        std::string& s = made_[made_used_++];
        s.clear();
        return s;
    }

private:
    std::deque<std::string> made_;
    std::size_t made_used_ = 0;
};

// Evaluates a compiled expression for one record. Returned string views stay
// valid as long as the record's inputs do and until ctx.begin_record().
Value eval(const Node& node, EvalContext& ctx);

// WHERE semantics: only True passes; False and Unknown (NULL) reject.
inline bool passes(const Node& node, EvalContext& ctx) {
    return truth(eval(node, ctx)) == Truth::True;
}

} // namespace vex::exec
