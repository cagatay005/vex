#include "vex/exec/top_rows.hpp"

#include <algorithm>
#include <limits>

namespace vex::exec {

namespace {

int compare_key(const SortKey& key, const Value& x, const Value& y) noexcept {
    // NULLs go last in both directions.
    if ((x.type == Type::Null) != (y.type == Type::Null)) {
        return y.type == Type::Null ? -1 : 1;
    }
    const int c = sort_compare(x, y);
    return key.descending ? -c : c;
}

} // namespace

int compare_rows(const Plan& plan, const Row& a, const Row& b) noexcept {
    for (const auto& key : plan.sort) {
        const int c = compare_key(key, a[key.column].view(), b[key.column].view());
        if (c != 0) {
            return c;
        }
    }
    return 0;
}

void sort_and_limit(const Plan& plan, std::vector<Row>& rows) {
    if (!plan.sort.empty()) {
        std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
            return compare_rows(plan, a, b) < 0;
        });
    }
    if (plan.limit && rows.size() > *plan.limit) {
        rows.resize(static_cast<std::size_t>(*plan.limit));
    }
}

TopRows::TopRows(const Plan& plan, std::vector<Row>& rows) noexcept : plan_(plan), rows_(rows) {
    constexpr std::size_t kSlack = 1024; // keeps small limits from sorting all the time
    constexpr std::uint64_t kHuge = std::numeric_limits<std::size_t>::max() / 4;
    if (!plan.sort.empty() && plan.limit && *plan.limit < kHuge) {
        active_ = true;
        limit_ = static_cast<std::size_t>(*plan.limit);
        trigger_ = limit_ * 2 + kSlack;
    }
}

void TopRows::cut() {
    sort_and_limit(plan_, rows_);
    full_ = limit_ > 0;
}

bool TopRows::rejects(EvalContext& ctx) const {
    if (!full_) {
        return false;
    }
    const Row& worst = rows_[limit_ - 1];
    for (const auto& key : plan_.sort) {
        const int c =
            compare_key(key, eval(*plan_.outputs[key.column], ctx), worst[key.column].view());
        if (c != 0) {
            return c > 0;
        }
    }
    return true; // a tie goes to the earlier row
}

} // namespace vex::exec
