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
    exec::ExecStats stats;
    const auto table = exec::execute(plan, data, options, stats);
    if (stats_out != nullptr) {
        *stats_out = stats;
    }
    return exec::render(table, exec::OutputFormat::Csv);
}

} // namespace vex::test
