#pragma once

#include "vex/exec/executor.hpp"
#include "vex/exec/output.hpp"
#include "vex/exec/plan.hpp"
#include "vex/query/parser.hpp"

#include <string>
#include <string_view>

namespace vex::test {

// Runs a query over in-memory data and renders the result as CSV.
inline std::string run_csv(std::string_view query, std::string_view data,
                           exec::Engine engine = exec::Engine::Row, unsigned threads = 1,
                           exec::ExecStats* stats_out = nullptr) {
    const auto parsed = query::parse(query);
    const auto plan = exec::make_plan(parsed);
    exec::ExecOptions options;
    options.engine = engine;
    options.threads = threads;
    options.min_bytes_per_thread = 0; // let tiny test inputs use every thread
    exec::ExecStats stats;
    const auto table = exec::execute(plan, data, options, stats);
    if (stats_out != nullptr) {
        *stats_out = stats;
    }
    return exec::render(table, exec::OutputFormat::Csv);
}

// Runs a query through execute_stream and renders the collected rows as CSV.
inline std::string run_stream_csv(std::string_view query, std::string_view data,
                                  exec::Engine engine, unsigned threads,
                                  exec::ExecStats* stats_out = nullptr) {
    const auto parsed = query::parse(query);
    const auto plan = exec::make_plan(parsed);
    exec::ExecOptions options;
    options.engine = engine;
    options.threads = threads;
    options.min_bytes_per_thread = 0;
    exec::ExecStats stats;
    exec::ResultTable table;
    table.columns.assign(plan.column_names.begin(),
                         plan.column_names.begin() + static_cast<std::ptrdiff_t>(plan.visible_columns));
    exec::execute_stream(plan, data, options, stats, [&](std::vector<exec::Cell>&& row) {
        table.rows.push_back(std::move(row));
        return true;
    });
    if (stats_out != nullptr) {
        *stats_out = stats;
    }
    return exec::render(table, exec::OutputFormat::Csv);
}

} // namespace vex::test
