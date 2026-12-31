// Reading a byte stream in blocks must give the result of the whole input, however
// the stream was divided.
#include "exec_helpers.hpp"
#include "test.hpp"

#include <algorithm>
#include <random>
#include <string>
#include <vector>

using vex::exec::Engine;

namespace {

// Hands out `data` in random pieces: often single bytes, sometimes everything.
vex::exec::ByteSource random_pieces(const std::string& data, std::mt19937& rng) {
    return [&data, &rng, pos = std::size_t{0}](std::string& out) mutable {
        if (pos == data.size()) {
            return false;
        }
        const std::size_t sizes[] = {1, 2, 40, 700, data.size()};
        const std::size_t n = std::min(sizes[rng() % (rng() % 50 == 0 ? 5 : 4)], data.size() - pos);
        out.append(data, pos, n);
        pos += n;
        return true;
    };
}

std::string run_pipe_csv(const vex::exec::Plan& plan, const vex::exec::ByteSource& source,
                         Engine engine, unsigned threads, vex::exec::ExecStats& stats) {
    vex::exec::ExecOptions options;
    options.engine = engine;
    options.threads = threads;
    options.min_bytes_per_thread = 0;
    if (!vex::exec::streamable(plan)) {
        return vex::exec::render(vex::exec::execute_pipe(plan, source, options, stats),
                                 vex::exec::OutputFormat::Csv);
    }
    vex::exec::ResultTable table;
    table.columns.assign(plan.column_names.begin(),
                         plan.column_names.begin() + static_cast<std::ptrdiff_t>(plan.visible_columns));
    vex::exec::execute_pipe_stream(plan, source, options, stats,
                                   [&](std::vector<vex::exec::Cell>&& row) {
                                       table.rows.push_back(std::move(row));
                                       return true;
                                   });
    return vex::exec::render(table, vex::exec::OutputFormat::Csv);
}

} // namespace

TEST_CASE("pipe: blocks give the result of the whole input") {
    std::mt19937 rng(8080);
    for (int round = 0; round < 25; ++round) {
        std::string data = round % 4 == 0 ? "\xEF\xBB\xBF" : "";
        for (unsigned i = rng() % 150; i > 0; --i) {
            data += rng() % 25 == 0 ? std::string("broken")
                                    : "{\"k\":" + std::to_string(rng() % 6) +
                                          ",\"s\":\"\xC3\xA7" + std::to_string(rng() % 90) + "\"}";
            data += rng() % 9 == 0 ? "\r\n" : (rng() % 30 == 0 ? "\n\n" : "\n");
        }
        if (round % 3 == 0 && !data.empty()) {
            data.pop_back();
        }
        for (const char* query :
             {"SELECT k, COUNT(*), MIN(s) FROM '-' GROUP BY k", "SELECT s FROM '-' WHERE k = 2",
              "SELECT s FROM '-' WHERE k > 1 LIMIT 3", "SELECT s FROM '-' LIMIT 0",
              "SELECT upper(s) FROM '-' OFFSET 20", "SELECT s FROM '-' LIMIT 3 OFFSET 30",
              "SELECT s, k FROM '-' ORDER BY k, s DESC LIMIT 4", "SELECT COUNT(*) FROM '-'",
              "SELECT line FROM '-' FORMAT lines WHERE line CONTAINS '\xC3\xA7'"}) {
            const auto plan = vex::exec::make_plan(vex::query::parse(query));
            vex::exec::ExecStats want_stats;
            const std::string want = vex::test::run_csv(query, data, Engine::Row, 1, &want_stats);
            for (const Engine engine : {Engine::Row, Engine::Vector}) {
                vex::exec::ExecStats stats;
                CHECK_EQ(run_pipe_csv(plan, random_pieces(data, rng), engine, rng() % 3 + 1, stats),
                         want);
                if (std::string(query).find("LIMIT 3") == std::string::npos &&
                    std::string(query).find("LIMIT 0") == std::string::npos) {
                    CHECK_EQ(stats.records, want_stats.records);
                    CHECK_EQ(stats.malformed, want_stats.malformed);
                    CHECK_EQ(stats.matched, want_stats.matched);
                }
            }
        }
    }
}

TEST_CASE("pipe: LIMIT stops reading and rows are handed out per block") {
    const auto plan = vex::exec::make_plan(vex::query::parse("SELECT i FROM '-' LIMIT 3"));
    int reads = 0;
    int blocks = 0;
    std::vector<double> rows;
    vex::exec::ExecStats stats;
    vex::exec::execute_pipe_stream(
        plan,
        [&](std::string& out) { // an endless producer, one record at a time
            out += "{\"i\":" + std::to_string(reads++) + "}\n";
            return true;
        },
        {}, stats,
        [&](std::vector<vex::exec::Cell>&& row) {
            rows.push_back(row[0].number);
            return true;
        },
        [&] { CHECK_EQ(rows.size(), static_cast<std::size_t>(++blocks)); });
    CHECK_EQ(reads, 3);
    CHECK_EQ(rows.size(), std::size_t{3});
}

TEST_CASE("pipe: UTF-16 is an error and a very long line is read once") {
    const auto plan = vex::exec::make_plan(vex::query::parse("SELECT COUNT(*) FROM '-' FORMAT lines"));
    std::mt19937 rng(1);
    vex::exec::ExecStats stats;
    const std::string utf16("\xFF\xFE" "a\0", 4);
    CHECK_THROWS(vex::exec::execute_pipe(plan, random_pieces(utf16, rng), {}, stats));
    // 200000 small reads of one line: searching it again each time would take minutes.
    int left = 200000;
    const auto table = vex::exec::execute_pipe(
        plan,
        [&](std::string& out) {
            out += "0123456789";
            return left-- > 0;
        },
        {}, stats);
    CHECK_EQ(table.rows[0][0].number, 1.0);
}
