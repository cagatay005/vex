#pragma once

#include "vex/exec/value.hpp"
#include "vex/query/ast.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace vex::exec {

using query::AggregateFunc;

// Exactly rounded floating-point sum (Shewchuk's algorithm, as in Python's
// math.fsum). The result does not depend on the order of additions, so SUM and AVG
// are identical for every engine and thread count.
class ExactSum {
public:
    void add(double x);
    void add(const Num& x); // integers beyond 2^53 are added exactly
    void merge(const ExactSum& other);
    double value() const;
    // The exact sum, when it is an integer of magnitude below 2^64; this keeps
    // SUM over 64-bit integers exact. Otherwise value() rounded to a Num.
    Num num() const;

private:
    void add_exact(double x);

    std::vector<double> partials_; // non-overlapping, increasing magnitude
    bool overflow_ = false;        // an intermediate sum left the finite range
    double naive_ = 0.0;           // used only after overflow
};

// Running state of one aggregate in one group.
//  COUNT(*)  counts rows; COUNT(x) counts non-NULL x
//  COUNT(DISTINCT x)  counts different non-NULL x, with the equality of GROUP BY
//  SUM, AVG  use values convertible to numbers, ignore the rest; NULL if none
//  MIN, MAX  numeric order if any numeric value was seen, else byte order of strings
struct AggState {
    std::uint64_t count = 0;
    ExactSum sum;
    bool has_number = false;
    Num min_number;
    Num max_number;
    bool has_string = false;
    std::string min_string;
    std::string max_string;
    std::unique_ptr<std::unordered_set<std::string>> distinct; // keys from append_key
};

// COUNT(*) for one row.
inline void agg_count_row(AggState& s) noexcept { ++s.count; }

void agg_update(AggregateFunc func, AggState& s, const Value& v);
void agg_update_number(AggregateFunc func, AggState& s, const Num& x);
void agg_merge(AggregateFunc func, AggState& into, AggState&& from);
Cell agg_finalize(AggregateFunc func, const AggState& s);

} // namespace vex::exec
