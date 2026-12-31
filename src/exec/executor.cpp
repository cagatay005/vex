#include "vex/exec/executor.hpp"

#include "vex/exec/eval.hpp"
#include "vex/scan/encoding.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <mutex>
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

unsigned thread_count(const ExecOptions& options, std::size_t bytes) {
    unsigned threads = options.threads;
    if (threads == 0) {
        threads = std::max(1u, std::thread::hardware_concurrency());
    }
    if (options.min_bytes_per_thread > 0) {
        const std::size_t by_size = bytes / options.min_bytes_per_thread;
        threads = static_cast<unsigned>(std::max<std::size_t>(1, std::min<std::size_t>(threads, by_size)));
    }
    return threads;
}

// The records of the input: text formats without a byte order mark, binary as it is.
std::string_view source_content(const Plan& plan, std::string_view data) {
    return plan.format == SourceFormat::Binary ? data : scan::text_content(data, plan.source);
}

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
    data = source_content(plan, data);
    const unsigned threads = thread_count(options, data.size());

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

bool streamable(const Plan& plan) noexcept {
    return !plan.aggregate && plan.sort.empty();
}

namespace {

constexpr std::size_t kStreamChunkBytes = std::size_t{4} << 20;

void add_stats(ExecStats& into, const ExecStats& from) {
    into.bytes += from.bytes;
    into.records += from.records;
    into.malformed += from.malformed;
    into.matched += from.matched;
}

} // namespace

void execute_stream(const Plan& plan, std::string_view data, const ExecOptions& options,
                    ExecStats& stats, const RowSink& sink) {
    stats = ExecStats{};
    data = source_content(plan, data);
    const unsigned threads = thread_count(options, data.size());
    // Bounded chunks keep the rows held in memory bounded too.
    const std::size_t parts = std::max<std::size_t>(std::size_t{threads} * 4,
                                                    data.size() / kStreamChunkBytes + 1);
    const std::vector<std::string_view> chunks =
        plan.format == SourceFormat::Binary ? split_records(data, plan.schema.record_size, parts)
                                            : split_lines(data, parts);
    std::uint64_t emitted = 0;

    // Hands the rows of chunk `p` to the sink; false once LIMIT is reached or the
    // sink asked to stop.
    auto emit = [&](Partial& p) {
        add_stats(stats, p.stats);
        for (auto& row : p.rows) {
            if (plan.limit && emitted >= *plan.limit) {
                return false;
            }
            row.resize(plan.visible_columns);
            ++emitted;
            if (!sink(std::move(row))) {
                return false;
            }
        }
        std::vector<std::vector<Cell>>().swap(p.rows); // `= {}` would keep the capacity
        return !(plan.limit && emitted >= *plan.limit);
    };

    if (threads <= 1) {
        for (const auto chunk : chunks) {
            Partial p;
            scan_with(plan, options, chunk, p);
            if (!emit(p)) {
                return;
            }
        }
        return;
    }

    // Workers take chunks in order but stay at most `window` chunks ahead of the
    // chunk being written; the calling thread writes the chunks in input order.
    const std::size_t window = std::size_t{threads} * 2;
    std::vector<Partial> partials(chunks.size());
    std::vector<char> done(chunks.size(), 0);
    std::mutex mutex;
    std::condition_variable changed;
    std::size_t next = 0;    // next chunk to hand out
    std::size_t written = 0; // chunks already written
    bool stop = false;
    std::exception_ptr error;

    auto worker = [&] {
        std::unique_lock<std::mutex> lock(mutex);
        while (true) {
            changed.wait(lock, [&] {
                return stop || next >= chunks.size() || next < written + window;
            });
            if (stop || next >= chunks.size()) {
                return;
            }
            const std::size_t i = next++;
            lock.unlock();
            std::exception_ptr failure;
            try {
                scan_with(plan, options, chunks[i], partials[i]);
            } catch (...) {
                failure = std::current_exception();
            }
            lock.lock();
            if (failure && !error) {
                error = failure;
                stop = true;
            }
            done[i] = 1;
            changed.notify_all();
        }
    };

    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t) {
        pool.emplace_back(worker);
    }
    std::exception_ptr sink_error;
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        {
            std::unique_lock<std::mutex> lock(mutex);
            changed.wait(lock, [&] { return done[i] != 0 || stop; });
            if (stop) {
                break;
            }
        }
        bool more = true;
        try {
            more = emit(partials[i]);
        } catch (...) {
            sink_error = std::current_exception();
            more = false;
        }
        partials[i] = Partial{}; // release everything this chunk held
        std::lock_guard<std::mutex> lock(mutex);
        written = i + 1;
        if (!more) {
            stop = true;
        }
        changed.notify_all();
        if (stop) {
            break;
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        stop = true;
        changed.notify_all();
    }
    for (auto& th : pool) {
        th.join();
    }
    if (error) {
        std::rethrow_exception(error);
    }
    if (sink_error) {
        std::rethrow_exception(sink_error);
    }
}

} // namespace vex::exec
