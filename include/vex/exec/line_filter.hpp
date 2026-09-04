#pragma once

#include "vex/exec/plan.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace vex::exec {

// Byte strings a raw line must contain for WHERE to possibly be true. Lets the
// vectorized engine skip JSON parsing for most non-matching lines.
//
// Soundness: a JSON string value appears verbatim in its line unless the line uses
// escapes, and every escape starts with a backslash. So `in_values` literals may
// only reject lines that contain no backslash at all. `in_line` literals come
// from conditions on the raw line itself and always apply.
struct LineFilter {
    std::vector<std::string> in_line;
    std::vector<std::string> in_values;

    bool empty() const noexcept { return in_line.empty() && in_values.empty(); }

    // False only when the line certainly fails WHERE.
    bool may_match(std::string_view line) const noexcept;
};

// Collects literals from the top-level AND conjuncts of `plan.where`:
//   field = 'text'      (text that is not a number)
//   field =~ / LIKE / CONTAINS with a required literal that is not number-like
//   _line / line with any of the above
LineFilter make_line_filter(const Plan& plan);

std::string describe(const LineFilter& filter);

} // namespace vex::exec
