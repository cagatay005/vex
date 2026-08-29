#include "vex/exec/executor.hpp"

#include "vex/exec/eval.hpp"

#include <algorithm>

namespace vex::exec {

const char* engine_name(Engine engine) noexcept {
    return engine == Engine::Row ? "row" : "vector";
}

void merge_partial(const Plan& plan, Partial& into, Partial&& from) {
    into.stats.bytes += from.stats.bytes;
    into.stats.records += from.stats.records;
    into.stats.malformed += from.stats.malformed;
    into.stats.matched += from.stats.matched;

    if (plan.aggregate) {
        std::vector<Value> keys;
        for (std::uint32_t g = 0; g < from.groups.size(); ++g) {
            const auto& cells = from.groups.keys(g);
            keys.clear();
            for (const auto& c : cells) {
                keys.push_back(c.view());
            }
            const std::uint32_t target = into.groups.find_or_insert(keys.data(), keys.size());
            if (target == into.aggs.size()) {
                into.aggs.emplace_back(plan.aggs.size());
            }
            for (std::size_t i = 0; i < plan.aggs.size(); ++i) {
                agg_merge(plan.aggs[i].func, into.aggs[target][i], from.aggs[g][i]);
            }
        }
        return;
    }

    if (into.stopped_early) {
        return; // earlier chunk already satisfied LIMIT
    }
    for (auto& row : from.rows) {
        if (plan.sort.empty() && plan.limit && into.rows.size() >= *plan.limit) {
            into.stopped_early = true;
            return;
        }
        into.rows.push_back(std::move(row));
    }
    into.stopped_early = from.stopped_early;
}

namespace {

std::vector<std::vector<Cell>> aggregate_rows(const Plan& plan, Partial& partial) {
    if (partial.groups.size() == 0 && plan.group_keys.empty()) {
        // SELECT COUNT(*) ... over no matching rows still yields one row.
        partial.groups.find_or_insert(nullptr, 0);
        partial.aggs.emplace_back(plan.aggs.size());
    }
    std::vector<std::vector<Cell>> rows;
    rows.reserve(partial.groups.size());
    std::vector<Value> keys;
    std::vector<Cell> agg_cells(plan.aggs.size());
    std::vector<Value> agg_values(plan.aggs.size());
    EvalContext ctx;
    for (std::uint32_t g = 0; g < partial.groups.size(); ++g) {
        keys.clear();
        for (const auto& c : partial.groups.keys(g)) {
            keys.push_back(c.view());
        }
        for (std::size_t i = 0; i < plan.aggs.size(); ++i) {
            agg_cells[i] = agg_finalize(plan.aggs[i].func, partial.aggs[g][i]);
            agg_values[i] = agg_cells[i].view();
        }
        ctx.keys = keys.data();
        ctx.aggs = agg_values.data();
        std::vector<Cell> row;
        row.reserve(plan.outputs.size());
        for (const auto& output : plan.outputs) {
            row.push_back(Cell::from(eval(*output, ctx)));
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

} // namespace

ResultTable finalize(const Plan& plan, Partial&& partial) {
    ResultTable table;
    table.columns.assign(plan.column_names.begin(),
                         plan.column_names.begin() + static_cast<std::ptrdiff_t>(plan.visible_columns));
    table.rows = plan.aggregate ? aggregate_rows(plan, partial) : std::move(partial.rows);

    if (!plan.sort.empty()) {
        std::stable_sort(table.rows.begin(), table.rows.end(),
                         [&](const std::vector<Cell>& a, const std::vector<Cell>& b) {
                             for (const auto& key : plan.sort) {
                                 const Cell& x = a[key.column];
                                 const Cell& y = b[key.column];
                                 // NULLs go last in both directions.
                                 if ((x.type == Type::Null) != (y.type == Type::Null)) {
                                     return y.type == Type::Null;
                                 }
                                 const int c = sort_compare(x.view(), y.view());
                                 if (c != 0) {
                                     return key.descending ? c > 0 : c < 0;
                                 }
                             }
                             return false;
                         });
    }
    if (plan.limit && table.rows.size() > *plan.limit) {
        table.rows.resize(static_cast<std::size_t>(*plan.limit));
    }
    for (auto& row : table.rows) {
        row.resize(plan.visible_columns);
    }
    return table;
}

ResultTable execute(const Plan& plan, std::string_view data, const ExecOptions& options,
                    ExecStats& stats) {
    Partial partial;
    if (options.engine == Engine::Vector) {
        scan_vector(plan, data, partial);
    } else {
        scan_rows(plan, data, partial);
    }
    stats = partial.stats;
    return finalize(plan, std::move(partial));
}

} // namespace vex::exec
