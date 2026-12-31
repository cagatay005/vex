#pragma once

#include "vex/exec/eval.hpp"
#include "vex/exec/plan.hpp"
#include "vex/exec/value.hpp"

#include <cstddef>
#include <vector>

namespace vex::exec {

using Row = std::vector<Cell>;

// Three-way ORDER BY comparison of two rows; NULLs go last in both directions.
int compare_rows(const Plan& plan, const Row& a, const Row& b) noexcept;

// Stable sort by ORDER BY, then LIMIT.
void sort_and_limit(const Plan& plan, std::vector<Row>& rows);

// ORDER BY ... LIMIT k needs only the best k rows. Rows are appended in input order
// and cut back to the best k whenever a few times that many have piled up, so memory
// depends on k and not on the number of matching rows. Because the cut is a stable
// sort and later rows are appended after it, ties are still won by the earlier row:
// the result is exactly that of sorting everything.
class TopRows {
public:
    // Applies to queries with ORDER BY and LIMIT; does nothing for others.
    TopRows(const Plan& plan, std::vector<Row>& rows) noexcept;

    bool active() const noexcept { return active_; }

    // True when the record in `ctx` cannot be among the best k. Only the ORDER BY
    // columns are evaluated, so most rows are dropped without being copied.
    bool rejects(EvalContext& ctx) const;

    // Call after appending a row.
    void added() {
        if (active_ && rows_.size() >= trigger_) {
            cut();
        }
    }

private:
    void cut();

    const Plan& plan_;
    std::vector<Row>& rows_;
    bool active_ = false;
    std::size_t limit_ = 0;
    std::size_t trigger_ = 0;
    bool full_ = false; // rows_[limit_ - 1] is the worst row that can still matter
};

} // namespace vex::exec
