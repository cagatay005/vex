// Vectorized engine: records are processed in batches of 1024.
//
//  1. Split the batch into lines; drop lines that lack a literal the WHERE clause
//     requires (see line_filter.hpp). When there is such a literal, lines are not
//     split one by one at all: the literal is searched across the whole input and
//     only lines around a hit become candidates (as ripgrep does).
//  2. Extract only the fields the WHERE clause needs (lazy phase 1).
//  3. Evaluate WHERE into bitmaps with three-valued logic (true / false / unknown).
//     Numeric comparisons against constants run as AVX2 compares over a dense
//     column of doubles; AND / OR / NOT are word-wise bit operations.
//  4. Extract the remaining fields only for rows that passed (lazy phase 2).
//  5. Aggregate column-at-a-time, or project the surviving rows.
//
// Results are identical to the row engine (the reference): every aggregate state
// still sees its values in input order.
#include "vex/exec/eval.hpp"
#include "vex/util/platform.hpp"
#include "vex/exec/executor.hpp"
#include "vex/exec/line_filter.hpp"
#include "vex/exec/top_rows.hpp"
#include "vex/exec/vector_kernels.hpp"
#include "vex/scan/lines.hpp"
#include "vex/simd/memmem.hpp"
#include "vex/simd/newline.hpp"

#include <algorithm>
#include <cstring>
#include <array>
#include <memory>

namespace vex::exec {

namespace {

// Whether a comparison with three-way result `order` holds.
bool holds(Op op, int order) noexcept {
    switch (op) {
    case Op::Eq:
        return order == 0;
    case Op::Ne:
        return order != 0;
    case Op::Lt:
        return order < 0;
    case Op::Le:
        return order <= 0;
    case Op::Gt:
        return order > 0;
    case Op::Ge:
        return order >= 0;
    default:
        return false;
    }
}

constexpr std::size_t kBatch = 1024;
constexpr std::size_t kWords = kBatch / 64;

struct Bits {
    std::array<std::uint64_t, kWords> w{};

    void set(std::size_t i) noexcept { w[i >> 6] |= std::uint64_t{1} << (i & 63); }
    void clear(std::size_t i) noexcept { w[i >> 6] &= ~(std::uint64_t{1} << (i & 63)); }
    bool test(std::size_t i) const noexcept { return (w[i >> 6] >> (i & 63)) & 1; }

    static Bits first(std::size_t n) noexcept {
        Bits b;
        for (std::size_t i = 0; i < kWords; ++i) {
            if (n >= (i + 1) * 64) {
                b.w[i] = ~std::uint64_t{0};
            } else if (n > i * 64) {
                b.w[i] = (std::uint64_t{1} << (n - i * 64)) - 1;
            }
        }
        return b;
    }

    Bits operator&(const Bits& o) const noexcept {
        Bits r;
        for (std::size_t i = 0; i < kWords; ++i) {
            r.w[i] = w[i] & o.w[i];
        }
        return r;
    }
    Bits operator|(const Bits& o) const noexcept {
        Bits r;
        for (std::size_t i = 0; i < kWords; ++i) {
            r.w[i] = w[i] | o.w[i];
        }
        return r;
    }
    Bits minus(const Bits& o) const noexcept {
        Bits r;
        for (std::size_t i = 0; i < kWords; ++i) {
            r.w[i] = w[i] & ~o.w[i];
        }
        return r;
    }
    std::size_t count() const noexcept {
        std::size_t n = 0;
        for (const auto x : w) {
            n += static_cast<std::size_t>(util::popcount64(x));
        }
        return n;
    }
    bool none() const noexcept {
        for (const auto x : w) {
            if (x != 0) {
                return false;
            }
        }
        return true;
    }

    template <typename Fn>
    void for_each(Fn&& fn) const {
        for (std::size_t i = 0; i < kWords; ++i) {
            std::uint64_t x = w[i];
            while (x != 0) {
                const auto bit = static_cast<std::size_t>(util::ctz64(x));
                fn(i * 64 + bit);
                x &= x - 1;
            }
        }
    }
};

// Rows where a condition is true / false; the rest of the active rows are unknown.
struct Tri {
    Bits t;
    Bits f;
};

bool is_comparison(Op op) {
    return op == Op::Eq || op == Op::Ne || op == Op::Lt || op == Op::Le || op == Op::Gt ||
           op == Op::Ge;
}

kernels::CmpOp to_cmp(Op op) {
    switch (op) {
    case Op::Eq:
        return kernels::CmpOp::Eq;
    case Op::Ne:
        return kernels::CmpOp::Ne;
    case Op::Lt:
        return kernels::CmpOp::Lt;
    case Op::Le:
        return kernels::CmpOp::Le;
    case Op::Gt:
        return kernels::CmpOp::Gt;
    default:
        return kernels::CmpOp::Ge;
    }
}

// x op c  <=>  c flip(op) x
Op flip(Op op) {
    switch (op) {
    case Op::Lt:
        return Op::Gt;
    case Op::Le:
        return Op::Ge;
    case Op::Gt:
        return Op::Lt;
    case Op::Ge:
        return Op::Le;
    default:
        return op;
    }
}

void collect_slots(const Node& n, std::vector<char>& used) {
    if (n.op == Op::Field) {
        used[static_cast<std::size_t>(n.index)] = 1;
    }
    if (n.a) {
        collect_slots(*n.a, used);
    }
    if (n.b) {
        collect_slots(*n.b, used);
    }
    for (const auto& item : n.list) {
        collect_slots(*item, used);
    }
}

class VectorScanner final : public RecordScanner {
public:
    VectorScanner(const Plan& plan, Partial& out, bool count_records, const CsvLayout* layout)
        : plan_(plan), out_(out), count_records_(count_records), layout_(layout),
          parsed_(plan.format == SourceFormat::Jsonl || layout != nullptr), slots_(plan.fields.size()), values_(kBatch * slots_),
          scratch_(kBatch * slots_), numbers_(kBatch * slots_), category_(kBatch * slots_),
          numbers_ready_(slots_, 0), keys_(plan.group_keys.size()),
          line_filter_(make_line_filter(plan)), top_(plan, out.rows) {
        std::vector<char> in_filter(slots_, 0);
        if (plan.where) {
            collect_slots(*plan.where, in_filter);
        }
        std::vector<std::vector<std::string>> filter_paths;
        std::vector<std::vector<std::string>> rest_paths;
        for (std::size_t s = 0; s < slots_; ++s) {
            if (in_filter[s]) {
                filter_paths.push_back(plan.fields[s]);
                filter_slots_.push_back(s);
            } else {
                rest_paths.push_back(plan.fields[s]);
                rest_slots_.push_back(s);
            }
        }
        filter_set_ = std::make_unique<json::FieldSet>(filter_paths);
        rest_set_ = std::make_unique<json::FieldSet>(rest_paths);
        filter_extractor_ = std::make_unique<json::Extractor>(*filter_set_);
        rest_extractor_ = std::make_unique<json::Extractor>(*rest_set_);
        raw_.resize(slots_ + 1);
        if (layout != nullptr) {
            filter_csv_ = make_csv_extractor(filter_slots_);
            rest_csv_ = make_csv_extractor(rest_slots_);
            csv_raw_.resize(slots_ + 1);
        }
        if (plan.format == SourceFormat::Binary) {
            for (const auto& path : plan.fields) {
                binary_fields_.push_back(&plan.schema.fields[static_cast<std::size_t>(
                    schema_index(plan.schema, path[0]))]);
            }
        }
    }

    void scan(std::string_view data) override {
        out_.stats.bytes += data.size();
        if (plan_.format == SourceFormat::Binary) {
            run_binary(data);
            return;
        }
        // Without quotes every line is a CSV record, and the line paths apply.
        if (layout_ != nullptr && data.find('"') != std::string_view::npos) {
            run_reader(csv::RecordReader(data, layout_->delimiter));
            return;
        }
        if (!line_filter_.empty()) {
            run_candidates(data);
            return;
        }
        run_reader(scan::LineReader(data));
    }

private:
    std::unique_ptr<csv::Extractor> make_csv_extractor(const std::vector<std::size_t>& slots) const {
        std::vector<int> wanted;
        for (const std::size_t s : slots) {
            wanted.push_back(layout_->slot_column[s]);
        }
        return std::make_unique<csv::Extractor>(wanted, layout_->columns, layout_->delimiter);
    }

    template <typename Reader>
    void run_reader(Reader reader) {
        while (true) {
            n_ = 0;
            std::string_view line;
            while (n_ < kBatch && reader.next(line)) {
                lines_[n_++] = line;
            }
            if (n_ == 0) {
                return;
            }
            out_.stats.records += n_;
            if (!process_batch()) {
                out_.stopped_early = true;
                return;
            }
            if (n_ < kBatch) {
                return;
            }
        }
    }

    void count_lines_in(const char* begin, const char* end) {
        if (count_records_ && end > begin) {
            out_.stats.records += simd::count_newlines(begin, static_cast<std::size_t>(end - begin));
        }
    }

    // Only lines containing the trigger literal (or, when needed, a backslash)
    // are cut out and processed; every other line cannot satisfy WHERE.
    void run_candidates(std::string_view data) {
        const std::string& lit = line_filter_.trigger();
        const bool escapes = line_filter_.trigger_needs_escape_check();
        const char* const begin = data.data();
        const char* const end = begin + data.size();
        const char* pos = begin;
        // Both searches cache their next position, so every byte is searched at
        // most once per literal. Re-searching from `pos` on each escaped line made
        // a rare literal with many escaped lines quadratic.
        const char* next_escape = nullptr; // cached position of the next '\\'
        const char* next_hit = nullptr;    // cached position of the next literal
        n_ = 0;
        while (pos < end) {
            if (next_hit == nullptr || next_hit < pos) {
                const char* found = simd::find_substring(
                    pos, static_cast<std::size_t>(end - pos), lit.data(), lit.size());
                next_hit = found != nullptr ? found : end;
            }
            const char* hit = next_hit < end ? next_hit : nullptr;
            if (escapes) {
                if (next_escape == nullptr || next_escape < pos) {
                    const void* b = std::memchr(pos, '\\', static_cast<std::size_t>(end - pos));
                    next_escape = b != nullptr ? static_cast<const char*>(b) : end;
                }
                if (next_escape < end && (hit == nullptr || next_escape < hit)) {
                    hit = next_escape;
                }
            }
            if (hit == nullptr) {
                break;
            }
            const char* line_start = hit;
            while (line_start > pos && line_start[-1] != '\n') {
                --line_start;
            }
            const char* nl = simd::find_newline(hit, end);
            count_lines_in(pos, line_start);
            if (count_records_) {
                ++out_.stats.records;
            }
            const char* stop = nl;
            if (stop > line_start && stop[-1] == '\r') {
                --stop;
            }
            lines_[n_++] = std::string_view(line_start, static_cast<std::size_t>(stop - line_start));
            pos = nl < end ? nl + 1 : end;
            if (n_ == kBatch) {
                if (!process_batch()) {
                    out_.stopped_early = true;
                    return;
                }
                n_ = 0;
            }
        }
        // Lines after the last candidate (a final line without '\n' counts too).
        if (pos < end) {
            count_lines_in(pos, end);
            if (count_records_ && end[-1] != '\n') {
                ++out_.stats.records;
            }
        }
        if (n_ > 0 && !process_batch()) {
            out_.stopped_early = true;
        }
    }

    void run_binary(std::string_view data) {
        const std::size_t size = plan_.schema.record_size;
        const std::size_t count = data.size() / size;
        if (data.size() % size != 0) {
            ++out_.stats.malformed;
        }
        for (std::size_t first = 0; first < count; first += kBatch) {
            n_ = std::min(kBatch, count - first);
            for (std::size_t i = 0; i < n_; ++i) {
                const char* record = data.data() + (first + i) * size;
                lines_[i] = std::string_view(record, size);
                for (std::size_t s = 0; s < slots_; ++s) {
                    value(i, s) = binary_value(record, *binary_fields_[s]);
                }
            }
            out_.stats.records += n_;
            if (!process_batch()) {
                out_.stopped_early = true;
                return;
            }
        }
    }

    Value& value(std::size_t row, std::size_t slot) { return values_[row * slots_ + slot]; }

    // Extracts `slots` (via `extractor`) for the rows in `rows`; returns the rows
    // that turned out to be empty or malformed.
    Bits extract(json::Extractor& extractor, const csv::Extractor* csv_extractor,
                 const std::vector<std::size_t>& slots, const Bits& rows) {
        Bits bad;
        rows.for_each([&](std::size_t i) {
            const auto status = csv_extractor != nullptr
                                    ? csv_extractor->extract(lines_[i], csv_raw_)
                                    : extractor.extract(lines_[i], raw_.data());
            if (status != json::LineStatus::Ok) {
                bad.set(i);
                if (status == json::LineStatus::Malformed) {
                    ++out_.stats.malformed;
                }
                return;
            }
            for (std::size_t k = 0; k < slots.size(); ++k) {
                const std::size_t s = slots[k];
                std::string& scratch = scratch_[i * slots_ + s];
                value(i, s) = csv_extractor != nullptr ? csv_value(csv_raw_[k], scratch)
                                                       : to_value(raw_[k], scratch);
            }
        });
        return bad;
    }

    bool process_batch() {
        std::fill(numbers_ready_.begin(), numbers_ready_.end(), 0);
        Bits valid = Bits::first(n_);
        if (!line_filter_.empty()) {
            for (std::size_t i = 0; i < n_; ++i) {
                if (!line_filter_.may_match(lines_[i])) {
                    valid.clear(i);
                }
            }
        }
        if (parsed_) {
            valid = valid.minus(
                extract(*filter_extractor_, filter_csv_.get(), filter_slots_, valid));
        }

        valid_cache_ = valid;
        Bits selected = valid;
        if (plan_.where) {
            selected = filter(*plan_.where, valid).t;
        }
        if (parsed_ && !rest_slots_.empty() && !selected.none()) {
            selected = selected.minus(
                extract(*rest_extractor_, rest_csv_.get(), rest_slots_, selected));
        }
        out_.stats.matched += selected.count();

        if (plan_.aggregate) {
            aggregate(selected);
            return true;
        }
        return project(selected);
    }

    // ------------------------------------------------------------- filtering

    void prepare_numbers(std::size_t slot, const Bits& active) {
        if (numbers_ready_[slot]) {
            return;
        }
        numbers_ready_[slot] = 1;
        double* nums = &numbers_[slot * kBatch];
        std::uint8_t* cat = &category_[slot * kBatch];
        for (std::size_t i = 0; i < n_; ++i) {
            nums[i] = 0.0;
            cat[i] = 0; // null / inactive
        }
        active.for_each([&](std::size_t i) {
            const Value& v = value(i, slot);
            Num x;
            if (v.type == Type::Null) {
                cat[i] = 0;
            } else if (to_num(v, x)) {
                nums[i] = x.value;
                // Integers beyond 2^53 can share a double with a different value:
                // those rows are compared exactly, one by one.
                cat[i] = x.wide == 0 ? 1 : 3;
            } else {
                cat[i] = 2; // a value that does not compare with numbers
            }
        });
    }

    // Field op number: an AVX2 compare over the whole batch column.
    Tri numeric_compare(Op op, std::size_t slot, const Num& literal, const Bits& active) {
        const double c = literal.value;
        // Rows outside `active` may hold stale values from an earlier batch, so the
        // column is rebuilt from the valid rows (a superset of every `active`).
        prepare_numbers(slot, valid_rows());
        Bits cmp;
        kernels::compare_doubles(&numbers_[slot * kBatch], n_, c, to_cmp(op), cmp.w.data());
        Bits numeric;
        Bits other;
        Bits exact_true;
        Bits exact_false;
        const std::uint8_t* cat = &category_[slot * kBatch];
        active.for_each([&](std::size_t i) {
            if (cat[i] == 1 && literal.wide == 0) {
                numeric.set(i);
            } else if (cat[i] == 2) {
                other.set(i);
            } else if (cat[i] != 0) { // a wide integer on either side
                Num x;
                to_num(value(i, slot), x);
                (holds(op, compare_num(x, literal)) ? exact_true : exact_false).set(i);
            }
        });
        Tri r;
        r.t = (numeric & cmp) | exact_true;
        r.f = numeric.minus(cmp) | exact_false;
        if (op == Op::Eq) {
            r.f = r.f | other; // never equal
        } else if (op == Op::Ne) {
            r.t = r.t | other;
        }
        return r;
    }

    Bits valid_rows() const { return valid_cache_; }

    Tri generic(const Node& node, const Bits& active) {
        Tri r;
        active.for_each([&](std::size_t i) {
            ctx_.fields = values_.data() + i * slots_;
            ctx_.line = lines_[i];
            ctx_.begin_record();
            const Truth t = truth(eval(node, ctx_));
            if (t == Truth::True) {
                r.t.set(i);
            } else if (t == Truth::False) {
                r.f.set(i);
            }
        });
        return r;
    }

    Tri filter(const Node& node, const Bits& active) {
        if (active.none()) {
            return Tri{};
        }
        switch (node.op) {
        case Op::And: {
            const Tri a = filter(*node.a, active);
            const Bits rest = active.minus(a.f); // b matters only where a is not false
            const Tri b = filter(*node.b, rest);
            return Tri{a.t & b.t, a.f | b.f};
        }
        case Op::Or: {
            const Tri a = filter(*node.a, active);
            const Bits rest = active.minus(a.t);
            const Tri b = filter(*node.b, rest);
            return Tri{a.t | b.t, a.f & b.f};
        }
        case Op::Not: {
            const Tri a = filter(*node.a, active);
            return Tri{a.f, a.t};
        }
        default:
            break;
        }
        if (is_comparison(node.op)) {
            const Node& lhs = *node.a;
            const Node& rhs = *node.b;
            if (lhs.op == Op::Field && rhs.op == Op::Literal && rhs.literal.type == Type::Number) {
                return numeric_compare(node.op, static_cast<std::size_t>(lhs.index), rhs.literal.num(),
                                       active);
            }
            if (rhs.op == Op::Field && lhs.op == Op::Literal && lhs.literal.type == Type::Number) {
                return numeric_compare(flip(node.op), static_cast<std::size_t>(rhs.index),
                                       lhs.literal.num(), active);
            }
        }
        return generic(node, active);
    }

    // ------------------------------------------------------------- output

    void aggregate(const Bits& selected) {
        const std::size_t na = plan_.aggs.size();
        if (plan_.group_keys.empty()) {
            if (out_.aggs.empty()) {
                out_.groups.find_or_insert(nullptr, 0);
                out_.aggs.emplace_back(na);
            }
            selected.for_each([&](std::size_t i) { group_[i] = 0; });
        } else {
            selected.for_each([&](std::size_t i) {
                ctx_.fields = values_.data() + i * slots_;
                ctx_.line = lines_[i];
                ctx_.begin_record();
                for (std::size_t k = 0; k < keys_.size(); ++k) {
                    keys_[k] = eval(*plan_.group_keys[k], ctx_);
                }
                const std::uint32_t g = out_.groups.find_or_insert(keys_.data(), keys_.size());
                if (g == out_.aggs.size()) {
                    out_.aggs.emplace_back(na);
                }
                group_[i] = g;
            });
        }
        // Column-at-a-time: one aggregate over all selected rows, then the next.
        for (std::size_t a = 0; a < na; ++a) {
            const AggSpec& spec = plan_.aggs[a];
            if (!spec.arg) {
                if (plan_.group_keys.empty()) {
                    out_.aggs[0][a].count += selected.count();
                } else {
                    selected.for_each([&](std::size_t i) { ++out_.aggs[group_[i]][a].count; });
                }
                continue;
            }
            if (spec.arg->op == Op::Field) {
                const auto slot = static_cast<std::size_t>(spec.arg->index);
                selected.for_each([&](std::size_t i) {
                    agg_update(spec.func, out_.aggs[group_[i]][a], value(i, slot));
                });
                continue;
            }
            selected.for_each([&](std::size_t i) {
                ctx_.fields = values_.data() + i * slots_;
                ctx_.line = lines_[i];
                ctx_.begin_record();
                agg_update(spec.func, out_.aggs[group_[i]][a], eval(*spec.arg, ctx_));
            });
        }
    }

    bool project(const Bits& selected) {
        bool more = true;
        selected.for_each([&](std::size_t i) {
            if (!more) {
                return;
            }
            ctx_.fields = values_.data() + i * slots_;
            ctx_.line = lines_[i];
            ctx_.begin_record();
            if (top_.rejects(ctx_)) {
                return;
            }
            std::vector<Cell> row;
            row.reserve(plan_.outputs.size());
            for (const auto& output : plan_.outputs) {
                row.push_back(Cell::from(eval(*output, ctx_)));
            }
            out_.rows.push_back(std::move(row));
            top_.added();
            if (plan_.sort.empty() && plan_.limit && out_.rows.size() >= *plan_.limit) {
                more = false;
            }
        });
        return more;
    }

    const Plan& plan_;
    Partial& out_;
    bool count_records_;
    const CsvLayout* layout_; // CSV sources only
    bool parsed_;             // JSONL or CSV: fields are extracted from the record
    std::size_t slots_;
    std::vector<std::size_t> filter_slots_;
    std::vector<std::size_t> rest_slots_;
    std::unique_ptr<json::FieldSet> filter_set_;
    std::unique_ptr<json::FieldSet> rest_set_;
    std::unique_ptr<json::Extractor> filter_extractor_;
    std::unique_ptr<json::Extractor> rest_extractor_;
    std::vector<json::RawValue> raw_;
    std::unique_ptr<csv::Extractor> filter_csv_;
    std::unique_ptr<csv::Extractor> rest_csv_;
    std::vector<csv::RawField> csv_raw_;

    std::array<std::string_view, kBatch> lines_{};
    std::size_t n_ = 0;
    std::vector<Value> values_;
    std::vector<std::string> scratch_;
    std::vector<double> numbers_;
    std::vector<std::uint8_t> category_;
    std::vector<char> numbers_ready_;
    Bits valid_cache_;
    std::array<std::uint32_t, kBatch> group_{};
    std::vector<Value> keys_;
    LineFilter line_filter_;
    TopRows top_;
    std::vector<const BinaryField*> binary_fields_;
    EvalContext ctx_;
};

} // namespace

void scan_vector(const Plan& plan, std::string_view data, Partial& out, bool count_records,
                 const CsvLayout* layout) {
    if (plan.limit && *plan.limit == 0 && !plan.aggregate) {
        return;
    }
    make_vector_scanner(plan, out, count_records, layout)->scan(data);
}

std::unique_ptr<RecordScanner> make_vector_scanner(const Plan& plan, Partial& out,
                                                   bool count_records, const CsvLayout* layout) {
    return std::make_unique<VectorScanner>(plan, out, count_records, layout);
}

} // namespace vex::exec
