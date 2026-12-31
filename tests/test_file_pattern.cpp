#include "exec_helpers.hpp"
#include "temp_file.hpp"
#include "test.hpp"

#include "vex/io/file_pattern.hpp"
#include "vex/io/mapped_file.hpp"
#include "vex/query/error.hpp"
#include "vex/util/platform.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using vex::exec::Engine;
using vex::io::expand_path;
using vex::io::matches_name;

namespace {

// A directory tree that is removed at the end of the test.
struct TempTree {
    std::string root;

    TempTree() {
        const vex::test::TempFile unique("");
        root = unique.path() + "_dir";
        fs::create_directories(root);
    }
    ~TempTree() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    TempTree(const TempTree&) = delete;
    TempTree& operator=(const TempTree&) = delete;

    void add(const std::string& name, const std::string& text = "") const {
        const fs::path path = fs::path(root) / fs::path(std::u8string(name.begin(), name.end()));
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
    }

    // Matches of root/pattern, without the root.
    std::string find(const std::string& pattern) const {
        std::string out;
        for (const auto& f : expand_path(root + "/" + pattern)) {
            out += (out.empty() ? "" : " ") + f.substr(root.size() + 1);
        }
        return out;
    }
};

} // namespace

TEST_CASE("file pattern: names") {
    CHECK(matches_name("*.log", "app.log"));
    CHECK(matches_name("*", "app"));
    CHECK(matches_name("a*b*c", "a-b-b-c"));
    CHECK(matches_name("a*b*c", "abcbc"));
    CHECK(matches_name("app-?.log", "app-1.log"));
    CHECK(matches_name("?.log", "\xC3\xA7.log")); // one character, two bytes
    CHECK(matches_name("*?", "x"));
    CHECK(matches_name("[1].log", "[1].log")); // brackets are ordinary characters
    CHECK(!matches_name("*.log", "app.log.1"));
    CHECK(!matches_name("app-?.log", "app-.log"));
    CHECK(!matches_name("a*b", "a-c"));
    CHECK(!matches_name("*?", ""));
    CHECK(!matches_name("*", ".hidden"));
    CHECK(matches_name(".*", ".hidden"));
    CHECK_EQ(matches_name("*.LOG", "app.log"), VEX_WINDOWS != 0);
    // Many stars must not take exponential time.
    CHECK(!matches_name("*a*a*a*a*a*a*a*a*a*a*b", std::string(5000, 'a')));
}

TEST_CASE("file pattern: expansion is sorted and limited to regular files") {
    const TempTree tree;
    for (const char* name : {"b.log", "a.log", "a.txt", ".hidden.log", "2026-01/x.log",
                             "2026-02/x.log", "2026-02/y.log", "2026-02/deep/x.log",
                             "\xC3\xA7\xC4\x9F.txt"}) {
        tree.add(name);
    }
    fs::create_directories(tree.root + "/dir.log"); // a directory, not a log
    CHECK_EQ(tree.find("*.log"), std::string("a.log b.log"));
    CHECK_EQ(tree.find("2026-*/x.log"), std::string("2026-01/x.log 2026-02/x.log"));
    CHECK_EQ(tree.find("2026-0?/*.log"),
             std::string("2026-01/x.log 2026-02/x.log 2026-02/y.log"));
    CHECK_EQ(tree.find("*/deep/*"), std::string("2026-02/deep/x.log"));
    CHECK_EQ(tree.find("??.txt"), std::string("\xC3\xA7\xC4\x9F.txt"));
    CHECK_THROWS(tree.find("*.csv"));
    CHECK_THROWS(tree.find("none/*.log"));
    CHECK_THROWS(tree.find("a.log/*"));
    // No wildcard: returned as written, even if it does not exist (opening it reports that).
    CHECK_EQ(expand_path("missing.log").size(), std::size_t{1});
#if !VEX_WINDOWS
    tree.add("we*ird.log");
    tree.add("we-ird.log");
    CHECK_EQ(tree.find("we*ird.log"), std::string("we*ird.log")); // an existing file wins
#endif
}

TEST_CASE("file pattern: several inputs equal their concatenation") {
    std::mt19937 rng(55);
    for (int round = 0; round < 60; ++round) {
        std::vector<std::string> parts;
        std::string joined;
        const int files = static_cast<int>(rng() % 6) + 1;
        for (int f = 0; f < files; ++f) {
            std::string text;
            for (unsigned i = rng() % 80; i > 0; --i) {
                text += "{\"k\":" + std::to_string(rng() % 7) + ",\"v\":" + std::to_string(rng() % 50) +
                        (rng() % 20 == 0 ? "\n" : "}\n");
            }
            joined += text;
            if (!text.empty() && rng() % 2 == 0) {
                text.pop_back(); // a last line without '\n' must not run into the next file
            }
            if (rng() % 3 == 0) {
                text = "\xEF\xBB\xBF" + text; // a mark in every file, not only the first
            }
            parts.push_back(text);
        }
        std::vector<vex::exec::Input> inputs;
        for (const auto& p : parts) {
            inputs.push_back({p, "part"});
        }
        for (const char* query :
             {"SELECT k, COUNT(*), SUM(v), COUNT(DISTINCT v) FROM 'x.jsonl' GROUP BY k",
              "SELECT v FROM 'x.jsonl' WHERE k = 3 LIMIT 5", "SELECT v FROM 'x.jsonl'",
              "SELECT v, k FROM 'x.jsonl' ORDER BY v DESC LIMIT 6"}) {
            const auto plan = vex::exec::make_plan(vex::query::parse(query));
            vex::exec::ExecStats want_stats;
            const std::string want = vex::test::run_csv(query, joined, Engine::Row, 1, &want_stats);
            const bool full_scan = std::string(query).find("LIMIT 5") == std::string::npos;
            for (const Engine engine : {Engine::Row, Engine::Vector}) {
                for (const unsigned threads : {1u, 3u}) {
                    vex::exec::ExecOptions options;
                    options.engine = engine;
                    options.threads = threads;
                    options.min_bytes_per_thread = 0;
                    vex::exec::ExecStats stats;
                    const auto table = vex::exec::execute(plan, inputs, options, stats);
                    CHECK_EQ(vex::exec::render(table, vex::exec::OutputFormat::Csv), want);
                    if (full_scan) {
                        CHECK_EQ(stats.records, want_stats.records);
                        CHECK_EQ(stats.malformed, want_stats.malformed);
                    }
                    if (vex::exec::streamable(plan)) {
                        vex::exec::ResultTable streamed;
                        streamed.columns = table.columns;
                        vex::exec::execute_stream(plan, inputs, options, stats,
                                                  [&](std::vector<vex::exec::Cell>&& row) {
                                                      streamed.rows.push_back(std::move(row));
                                                      return true;
                                                  });
                        CHECK_EQ(vex::exec::render(streamed, vex::exec::OutputFormat::Csv), want);
                    }
                }
            }
        }
    }
}

TEST_CASE("file pattern: a UTF-16 file among the inputs is named in the error") {
    const auto plan = vex::exec::make_plan(vex::query::parse("SELECT COUNT(*) FROM '*.jsonl'"));
    vex::exec::ExecStats stats;
    try {
        (void)vex::exec::execute(plan, {{"{}\n", "good.jsonl"}, {"\xFF\xFE", "bad.jsonl"}}, {}, stats);
        CHECK(false);
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("bad.jsonl") != std::string::npos);
    }
}

TEST_CASE("file pattern: binary sources need an explicit schema") {
    const TempTree tree;
    tree.add("s.schema", "a u8\n");
    CHECK_THROWS(vex::exec::make_plan(vex::query::parse("SELECT a FROM '" + tree.root + "/*.bin'")));
    const auto plan = vex::exec::make_plan(vex::query::parse(
        "SELECT SUM(a), COUNT(*) FROM '" + tree.root + "/*.bin' SCHEMA '" + tree.root + "/s.schema'"));
    vex::exec::ExecStats stats;
    const auto table = vex::exec::execute(plan, {{"\x01\x02", "1.bin"}, {"\x03", "2.bin"}}, {}, stats);
    CHECK_EQ(vex::exec::render(table, vex::exec::OutputFormat::Csv),
             std::string("SUM(a),COUNT(*)\n6,3\n"));
}

#if !VEX_WINDOWS
TEST_CASE("file pattern: hundreds of mapped files stay guarded against truncation") {
    const TempTree tree;
    std::vector<vex::io::MappedFile> files;
    for (int i = 0; i < 300; ++i) {
        const std::string name = std::to_string(i);
        tree.add(name, std::string(20000, 'x'));
        files.push_back(vex::io::MappedFile::open(tree.root + "/" + name));
    }
    fs::resize_file(tree.root + "/299", 0);
    const volatile char* p = files.back().data();
    CHECK_EQ(static_cast<int>(p[16384]), 0); // would be a fatal SIGBUS without the guard
    CHECK(files.back().damaged());
    CHECK(vex::io::MappedFile::any_damaged());
    CHECK(!files.front().damaged());
}
#endif
