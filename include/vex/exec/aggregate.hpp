#pragma once

#include "vex/exec/value.hpp"
#include "vex/query/ast.hpp"

#include <cstdint>
#include <string>

namespace vex::exec {

using query::AggregateFunc;

// Running state of one aggregate in one group.
//  COUNT(*)  counts rows; COUNT(x) counts non-NULL x
//  SUM, AVG  use values convertible to numbers, ignore the rest; NULL if none
//  MIN, MAX  numeric order if any numeric value was seen, else byte order of strings
struct AggState {
    std::uint64_t count = 0;
    double sum = 0.0;          // Neumaier compensated sum
    double compensation = 0.0; //   ... and its running error term
    bool has_number = false;
    double min_number = 0.0;
    double max_number = 0.0;
    bool has_string = false;
    std::string min_string;
    std::string max_string;
};

inline void add_compensated(AggState& s, double x) noexcept {
    const double t = s.sum + x;
    if ((s.sum >= 0 ? s.sum : -s.sum) >= (x >= 0 ? x : -x)) {
        s.compensation += (s.sum - t) + x;
    } else {
        s.compensation += (x - t) + s.sum;
    }
    s.sum = t;
}

// COUNT(*) for one row.
inline void agg_count_row(AggState& s) noexcept { ++s.count; }

void agg_update(AggregateFunc func, AggState& s, const Value& v);
void agg_update_number(AggregateFunc func, AggState& s, double x);
void agg_merge(AggregateFunc func, AggState& into, const AggState& from);
Cell agg_finalize(AggregateFunc func, const AggState& s);

} // namespace vex::exec
