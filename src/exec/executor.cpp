#include "vex/exec/executor.hpp"

#include "vex/exec/eval.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <exception>
#include <thread>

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

std::vector<std::string_view> split_lines(std::string_view data, std::size_t parts) {
    std::vector<std::string_view> out;
    if (data.empty()) {
        return out;
    }
    parts = std::max<std::size_t>(parts, 1);
    std::size_t begin = 0;
    for (std::size_t k = 1; k < parts && begin < data.size(); ++k) {
        std::size_t cut = std::max(begin, data.size() / parts * k);
        const void* nl = std::memchr(data.data() + cut, '\n', data.size() - cut);
        if (nl == nullptr) {
            break;
        }
        cut = static_cast<std::size_t>(static_cast<const char*>(nl) - data.data()) + 1;
        if (cut > begin) {
            out.push_back(data.substr(begin, cut - begin));
            begin = cut;
        }
    }
    if (begin < data.size()) {
        out.push_back(data.substr(begin));
    }
    return out;
}

std::vector<std::string_view> split_records(std::string_view data, std::size_t record_size,
                                            std::size_t parts) {
    std::vector<std::string_view> out;
    if (data.empty()) {
        return out;
    }
    const std::size_t records = data.size() / record_size;
    parts = std::max<std::size_t>(1, std::min(parts, std::max<std::size_t>(records, 1)));
    std::size_t begin = 0;
    for (std::size_t k = 1; k < parts; ++k) {
        const std::size_t cut = records * k / parts * record_size;
        if (cut > begin) {
            out.push_back(data.substr(begin, cut - begin));
            begin = cut;
        }
    }
    out.push_back(data.substr(begin));
    return out;
}

namespace {

void scan_with(const Plan& plan, const ExecOptions& options, std::string_view data, Partial& out) {
    if (options.engine == Engine::Vector) {
        scan_vector(plan, data, out, options.count_records);
    } else {
        scan_rows(plan, data, out);
    }
}

} // namespace

ResultTable execute(const Plan& plan, std::string_view data, const ExecOptions& options,
                    ExecStats& stats) {
    unsigned threads = options.threads;
    if (threads == 0) {
        threads = std::max(1u, std::thread::hardware_concurrency());
    }
    if (options.min_bytes_per_thread > 0) {
        const std::size_t by_size = data.size() / options.min_bytes_per_thread;
        threads = static_cast<unsigned>(std::max<std::size_t>(1, std::min<std::size_t>(threads, by_size)));
    }

    Partial total;
    if (threads <= 1) {
        scan_with(plan, options, data, total);
    } else {
        // More chunks than threads, so a slow chunk does not hold everyone up.
        const std::size_t parts = std::size_t{threads} * 4;
        const std::vector<std::string_view> chunks =
            plan.format == SourceFormat::Binary
                ? split_records(data, plan.schema.record_size, parts)
                : split_lines(data, parts);
        std::vector<Partial> partials(chunks.size());
        std::atomic<std::size_t> next{0};
        std::exception_ptr error;
        std::atomic<bool> failed{false};
        auto worker = [&] {
            while (!failed.load(std::memory_order_relaxed)) {
                const std::size_t i = next.fetch_add(1);
                if (i >= chunks.size()) {
                    return;
                }
                try {
                    scan_with(plan, options, chunks[i], partials[i]);
                } catch (...) {
                    if (!failed.exchange(true)) {
                        error = std::current_exception();
                    }
                    return;
                }
            }
        };
        std::vector<std::thread> pool;
        for (unsigned t = 1; t < threads; ++t) {
            pool.emplace_back(worker);
        }
        worker();
        for (auto& th : pool) {
            th.join();
        }
        if (error) {
            std::rethrow_exception(error);
        }
        for (auto& p : partials) {
            merge_partial(plan, total, std::move(p));
        }
    }
    stats = total.stats;
    return finalize(plan, std::move(total));
}

} // namespace vex::exec
