// Compiles a DFA into straight-line x86-64 code: one block per state that loads a
// byte, advances, and branches to the next state's block through a binary search
// over byte ranges. Accepting and dead states become `return 1` / `return 0`.
#include "vex/jit/x64_emitter.hpp"
#include "vex/regex/internal.hpp"

namespace vex::regex::detail {

namespace {

struct Range {
    int lo;
    int hi;
    int target; // label index: state id, or kTrue / kFalse
};

constexpr int kTrue = -1;
constexpr int kFalse = -2;

class DfaCompiler {
public:
    DfaCompiler(const Dfa& dfa, jit::CallingConvention cc) : dfa_(dfa), cc_(cc) {}

    std::vector<std::uint8_t> run(std::size_t max_code) {
        const std::size_t n = dfa_.size();
        labels_.reserve(n);
        for (std::size_t s = 0; s < n; ++s) {
            labels_.push_back(e_.new_label());
        }
        true_ = e_.new_label();
        false_ = e_.new_label();

        e_.load_arguments(cc_);
        e_.jmp(label_for(dfa_.start));

        std::vector<Range> ranges;
        for (std::size_t s = 0; s < n; ++s) {
            if (dfa_.accept_now[s] || dfa_.dead[s]) {
                continue; // reached only through label_for(), which maps them to true/false
            }
            e_.bind(labels_[s]);
            e_.cmp_r8_r9();
            e_.jcc(jit::Cond::AboveOrEqual, dfa_.accept_end[s] ? true_ : false_);
            e_.movzx_eax_byte_r8();
            e_.inc_r8();
            build_ranges(s, ranges);
            dispatch(ranges, 0, ranges.size() - 1);
            if (e_.size() > max_code) {
                return {};
            }
        }
        e_.bind(true_);
        e_.mov_eax_imm32(1);
        e_.ret();
        e_.bind(false_);
        e_.mov_eax_imm32(0);
        e_.ret();
        // Labels of skipped states are never jumped to but must be bound.
        for (std::size_t s = 0; s < n; ++s) {
            if (dfa_.accept_now[s] || dfa_.dead[s]) {
                e_.bind(labels_[s]);
            }
        }
        return e_.finish();
    }

private:
    int target_of(int state) const {
        const auto s = static_cast<std::size_t>(state);
        if (dfa_.accept_now[s]) {
            return kTrue;
        }
        if (dfa_.dead[s]) {
            return kFalse;
        }
        return state;
    }

    jit::Emitter::Label label_for(int target) const {
        if (target == kTrue) {
            return true_;
        }
        if (target == kFalse) {
            return false_;
        }
        const auto s = static_cast<std::size_t>(target);
        if (dfa_.accept_now[s]) {
            return true_;
        }
        if (dfa_.dead[s]) {
            return false_;
        }
        return labels_[s];
    }

    void build_ranges(std::size_t s, std::vector<Range>& ranges) const {
        ranges.clear();
        const auto classes = static_cast<std::size_t>(dfa_.classes);
        for (int b = 0; b < 256; ++b) {
            const int next =
                dfa_.next[s * classes + dfa_.class_of[static_cast<std::size_t>(b)]];
            const int t = target_of(next);
            if (!ranges.empty() && ranges.back().target == t) {
                ranges.back().hi = b;
            } else {
                ranges.push_back({b, b, t});
            }
        }
    }

    // Binary search over [l, r]: compare with the first byte of the middle range.
    void dispatch(const std::vector<Range>& ranges, std::size_t l, std::size_t r) {
        if (l == r) {
            e_.jmp(label_for(ranges[l].target));
            return;
        }
        const std::size_t mid = (l + r + 1) / 2;
        e_.cmp_eax_imm32(static_cast<std::uint32_t>(ranges[mid].lo));
        if (mid - 1 == l) {
            // A single range on the left: branch straight to its target instead of
            // to a block that only jumps on.
            e_.jcc(jit::Cond::Below, label_for(ranges[l].target));
            dispatch(ranges, mid, r);
            return;
        }
        const jit::Emitter::Label left = e_.new_label();
        e_.jcc(jit::Cond::Below, left);
        dispatch(ranges, mid, r);
        e_.bind(left);
        dispatch(ranges, l, mid - 1);
    }

    const Dfa& dfa_;
    jit::CallingConvention cc_;
    jit::Emitter e_;
    std::vector<jit::Emitter::Label> labels_;
    jit::Emitter::Label true_;
    jit::Emitter::Label false_;
};

} // namespace

std::vector<std::uint8_t> compile_dfa_x64(const Dfa& dfa, jit::CallingConvention cc,
                                          std::size_t max_code) {
    return DfaCompiler(dfa, cc).run(max_code);
}

} // namespace vex::regex::detail
