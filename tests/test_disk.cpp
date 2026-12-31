// Files read in blocks must give exactly the result of the same bytes in memory,
// whatever the block size and wherever the threads divide the file.
#include "exec_helpers.hpp"
#include "temp_file.hpp"
#include "test.hpp"

#include "vex/io/file_reader.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

using vex::exec::Engine;
using vex::exec::Input;

namespace {

std::string render(const vex::exec::ResultTable& table) {
    return vex::exec::render(table, vex::exec::OutputFormat::Csv);
}

struct Outcome {
    std::string rows;
    vex::exec::ExecStats stats;
};

Outcome run(const vex::exec::Plan& plan, const std::vector<Input>& inputs, Engine engine,
            unsigned threads, std::size_t block, bool stream = false) {
    vex::exec::ExecOptions options;
    options.engine = engine;
    options.threads = threads;
    options.min_bytes_per_thread = 0;
    options.read_block = block;
    Outcome out;
    if (!stream) {
        out.rows = render(vex::exec::execute(plan, inputs, options, out.stats));
        return out;
    }
    vex::exec::ResultTable table;
    table.columns.assign(plan.column_names.begin(),
                         plan.column_names.begin() + static_cast<std::ptrdiff_t>(plan.visible_columns));
    vex::exec::execute_stream(plan, inputs, options, out.stats,
                              [&](std::vector<vex::exec::Cell>&& row) {
                                  table.rows.push_back(std::move(row));
                                  return true;
                              });
    out.rows = render(table);
    return out;
}

} // namespace

TEST_CASE("disk: blocks equal memory for every cut") {
    std::mt19937 rng(4711);
    const char* queries[] = {"SELECT k, COUNT(*), SUM(v), COUNT(DISTINCT v) FROM 'x.jsonl' GROUP BY k",
                             "SELECT _line FROM 'x.jsonl' WHERE s = 'hit'",
                             "SELECT v FROM 'x.jsonl' ORDER BY v DESC, k LIMIT 5",
                             "SELECT v FROM 'x.jsonl' LIMIT 4",
                             "SELECT line FROM 'x.log'"};
    for (int round = 0; round < 120; ++round) {
        std::vector<std::string> texts;
        for (unsigned f = rng() % 3 + 1; f > 0; --f) {
            std::string text = rng() % 3 == 0 ? "\xEF\xBB\xBF" : "";
            for (unsigned i = rng() % 60; i > 0; --i) {
                text += rng() % 12 == 0 ? std::string(rng() % 3, 'x')
                                        : "{\"k\":" + std::to_string(rng() % 4) + ",\"s\":\"" +
                                              (rng() % 3 == 0 ? "hit" : "miss") + "\",\"pad\":\"" +
                                              std::string(rng() % 10 == 0 ? 300 : rng() % 9, 'p') +
                                              "\",\"v\":" + std::to_string(rng() % 40) + "}";
                text += rng() % 6 == 0 ? "\r\n" : "\n";
            }
            if (rng() % 2 == 0 && text.size() > 3) {
                text.pop_back(); // no newline at the end
            }
            texts.push_back(std::move(text));
        }
        std::vector<std::unique_ptr<vex::test::TempFile>> files;
        std::vector<Input> memory;
        std::vector<Input> disk;
        for (const auto& text : texts) {
            files.push_back(std::make_unique<vex::test::TempFile>(text));
            memory.push_back({text, "memory"});
            disk.push_back(Input::from_file(files.back()->path()));
        }
        for (const std::string query : queries) {
            const auto plan = vex::exec::make_plan(vex::query::parse(query));
            const Outcome want = run(plan, memory, Engine::Row, 1, 1);
            for (const Engine engine : {Engine::Row, Engine::Vector}) {
                const std::size_t blocks[] = {1, 2, 7, 64, 500, 1 << 20};
                const std::size_t block = blocks[rng() % 6];
                const unsigned threads = rng() % 9 + 1;
                const bool stream = vex::exec::streamable(plan) && rng() % 2 == 0;
                const Outcome got = run(plan, disk, engine, threads, block, stream);
                CHECK_EQ(got.rows, want.rows);
                if (query.find("LIMIT 4") == std::string::npos) {
                    CHECK_EQ(got.stats.records, want.stats.records);
                    if (query.find("hit") == std::string::npos) { // the prefilter skips lines unread
                        CHECK_EQ(got.stats.malformed, want.stats.malformed);
                    }
                    CHECK_EQ(got.stats.matched, want.stats.matched);
                    CHECK_EQ(got.stats.bytes, want.stats.bytes);
                }
            }
        }
    }
}

TEST_CASE("disk: binary records") {
    std::mt19937 rng(99);
    vex::test::TempFile schema("a u8\nb u16\n");
    for (int round = 0; round < 60; ++round) {
        std::string bytes(rng() % 200, '\0'); // often with a partial record at the end
        for (auto& c : bytes) {
            c = static_cast<char>(rng() % 5 == 0 ? '\n' : rng() % 256);
        }
        const vex::test::TempFile file(bytes);
        const auto plan = vex::exec::make_plan(vex::query::parse(
            "SELECT a, b FROM 'x.bin' SCHEMA '" + schema.path() + "' ORDER BY b, a LIMIT 30"));
        const Outcome want = run(plan, {{bytes, "memory"}}, Engine::Row, 1, 1);
        for (const Engine engine : {Engine::Row, Engine::Vector}) {
            const Outcome got = run(plan, {Input::from_file(file.path())}, engine, rng() % 6 + 1,
                                    rng() % 40 + 1);
            CHECK_EQ(got.rows, want.rows);
            CHECK_EQ(got.stats.records, want.stats.records);
            CHECK_EQ(got.stats.malformed, want.stats.malformed);
        }
    }
}

TEST_CASE("disk: errors") {
    const auto plan = vex::exec::make_plan(vex::query::parse("SELECT COUNT(*) FROM 'x.jsonl'"));
    CHECK_THROWS(vex::io::FileReader::open(vex::test::temp_dir()));
    CHECK_THROWS(run(plan, {Input::from_file(vex::test::temp_dir() + "/vex_no_such_file")},
                     Engine::Vector, 2, 100));
    const vex::test::TempFile utf16(std::string("\xFF\xFE{\0", 4));
    CHECK_THROWS(run(plan, {Input::from_file(utf16.path())}, Engine::Vector, 1, 100));
    const auto csv = vex::exec::make_plan(vex::query::parse("SELECT a FROM 'x.csv'"));
    const vex::test::TempFile table("a\n1\n");
    CHECK_THROWS(run(csv, {Input::from_file(table.path())}, Engine::Vector, 1, 100));
}

TEST_CASE("disk: a file that shrinks during the query is an error") {
    std::string text;
    for (int i = 0; i < 5000; ++i) {
        text += "{\"i\":" + std::to_string(i) + "}\n";
    }
    const vex::test::TempFile file(text);
    const auto plan = vex::exec::make_plan(vex::query::parse("SELECT i FROM 'x.jsonl'"));
    vex::exec::ExecOptions options;
    options.threads = 1;
    options.read_block = 100;
    vex::exec::ExecStats stats;
    int rows = 0;
    CHECK_THROWS(vex::exec::execute_stream(plan, {Input::from_file(file.path())}, options, stats,
                                           [&](std::vector<vex::exec::Cell>&&) {
                                               if (++rows == 1) {
                                                   std::ofstream(file.path(), std::ios::binary)
                                                       << "{\"i\":0}\n";
                                               }
                                               return true;
                                           }));
}
