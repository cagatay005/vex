#include "exec_helpers.hpp"
#include "test.hpp"

#include "vex/csv/csv.hpp"
#include "vex/query/error.hpp"

#include <algorithm>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace csv = vex::csv;
using vex::exec::Engine;
using vex::test::run_csv;

namespace {

std::string names(std::string_view text, char delimiter = '\0') {
    csv::Header h;
    CHECK(csv::read_header(text, true, delimiter, h));
    std::string out(1, h.delimiter == '\t' ? 'T' : h.delimiter);
    for (const auto& c : h.columns) {
        out += "[" + c + "]";
    }
    return out;
}

std::vector<std::string> records(std::string_view text, char delimiter = ',') {
    std::vector<std::string> out;
    csv::RecordReader reader(text, delimiter);
    std::string_view r;
    while (reader.next(r)) {
        out.emplace_back(r);
    }
    return out;
}

std::string query_error(const std::string& query, const std::string& data) {
    try {
        (void)run_csv(query, data);
    } catch (const vex::query::QueryError& e) {
        return e.what();
    }
    return "";
}

// The result of a query for a stream that arrives in random pieces.
std::string run_pieces(const std::string& query, const std::string& data, Engine engine,
                       std::mt19937& rng) {
    const auto plan = vex::test::plan_for(query, data);
    std::size_t pos = 0;
    vex::exec::ExecStats stats;
    vex::exec::ExecOptions options;
    options.engine = engine;
    const auto table = vex::exec::execute_pipe(
        plan,
        [&](std::string& out) {
            const std::size_t n = std::min<std::size_t>(rng() % 30 + 1, data.size() - pos);
            out.append(data, pos, n);
            pos += n;
            return n > 0;
        },
        options, stats);
    return vex::exec::render(table, vex::exec::OutputFormat::Csv);
}

} // namespace

TEST_CASE("csv: header names and delimiter") {
    CHECK_EQ(names("a,b\n1,2\n"), std::string(",[a][b]"));
    CHECK_EQ(names("a;b,c;d\r\n"), std::string(";[a][b,c][d]"));
    CHECK_EQ(names("a\tb"), std::string("T[a][b]"));
    CHECK_EQ(names("a|b|c\n"), std::string("|[a][b][c]"));
    CHECK_EQ(names("single\n"), std::string(",[single]"));
    CHECK_EQ(names("\"x;y;z\",b\n"), std::string(",[x;y;z][b]")); // quoted ones do not count
    CHECK_EQ(names("\"a \"\"q\"\"\",\"two\nlines\"\n1,2"), std::string(",[a \"q\"][two\nlines]"));
    CHECK_EQ(names("x,,x,x_2,x\n"), std::string(",[x][column2][x_3][x_2][x_4]"));
    CHECK_EQ(names("a,b\n", '\t'), std::string("T[a,b]"));
    CHECK_EQ(names("\n\r\na,b\n"), std::string(",[a][b]"));
    CHECK_EQ(names(""), std::string(","));
    csv::Header h;
    CHECK(!csv::read_header("a,b", false, '\0', h)); // more names may follow
    CHECK(!csv::read_header("a,\"b\n", false, '\0', h));
    CHECK(csv::read_header("a,b\n1", false, '\0', h));
    CHECK_EQ(h.length, std::size_t{4});
}

TEST_CASE("csv: records end at newlines outside quoted fields") {
    using V = std::vector<std::string>;
    CHECK(records("a,b\r\nc\n\nd") == (V{"a,b", "c", "", "d"}));
    CHECK(records("\"x\ny\",1\n2,\"\"\"\n\"\n3") == (V{"\"x\ny\",1", "2,\"\"\"\n\"", "3"}));
    // A quote inside an unquoted field is an ordinary character.
    CHECK(records("5\" pipe,1\n6\",2\n") == (V{"5\" pipe,1", "6\",2"}));
    // An unterminated field ends at the newline instead of taking the rest along.
    CHECK(records("\"oops,1\n2,3\n4,5\n") == (V{"\"oops,1", "2,3", "4,5"}));
    const std::string big(csv::kMaxQuoted + 10, 'x');
    const auto far = records("\"oops,1\n" + big + "\"\n3,4\n");
    CHECK_EQ(far.size(), std::size_t{3});
    CHECK_EQ(far[0], std::string("\"oops,1"));
}

TEST_CASE("csv: splitting and streaming agree with reading record by record") {
    std::mt19937 rng(606);
    const std::string alphabet = ",,\"\"\"\n\n\r;ab1 ";
    for (int round = 0; round < 3000; ++round) {
        std::string text;
        for (unsigned i = rng() % 120; i > 0; --i) {
            text += alphabet[rng() % alphabet.size()];
        }
        const auto want = records(text);
        for (const std::size_t parts : {1u, 2u, 5u, 40u}) {
            std::vector<std::string> got;
            std::size_t bytes = 0;
            for (const auto piece : csv::split(text, ',', parts)) {
                CHECK(!piece.empty());
                bytes += piece.size();
                for (auto& r : records(piece)) {
                    got.push_back(std::move(r));
                }
            }
            CHECK(got == want);
            CHECK_EQ(bytes, text.size());
        }
        // Records reported as complete must not change when more text arrives.
        const std::size_t shown = rng() % (text.size() + 1);
        const std::size_t done = csv::complete_length(std::string_view(text).substr(0, shown), ',');
        CHECK(done <= shown);
        auto first = records(std::string_view(text).substr(0, done));
        for (auto& r : records(std::string_view(text).substr(done))) {
            first.push_back(std::move(r));
        }
        CHECK(first == want);
    }
}

TEST_CASE("csv: values and types") {
    const std::string data = "t,v\n"
                             "int,12\nquoted,\"12\"\nfraction,1.50\nzeros,007\ncode,12e4\n"
                             "exp,1.5e3\nhuge,123456789012345678901\nwide,18446744073709551615\n"
                             "empty,\nblank,\"\"\nbool,true\nescaped,\"a \"\"b\"\"\"\ncomma,\"x,y\"\n";
    for (const auto engine : {Engine::Row, Engine::Vector}) {
        CHECK_EQ(run_csv("SELECT v FROM 'x.csv'", data, engine),
                 std::string("v\n12\n12\n1.5\n007\n12e4\n1500\n123456789012345678901\n"
                             "18446744073709551615\n\n\ntrue\n\"a \"\"b\"\"\"\n\"x,y\"\n"));
        CHECK_EQ(run_csv("SELECT t FROM 'x.csv' WHERE v IS NULL", data, engine),
                 std::string("t\nempty\n"));
        CHECK_EQ(run_csv("SELECT t FROM 'x.csv' WHERE v = ''", data, engine), std::string("t\nblank\n"));
        CHECK_EQ(run_csv("SELECT t FROM 'x.csv' WHERE v CONTAINS '\"b\"'", data, engine),
                 std::string("t\nescaped\n"));
        CHECK_EQ(run_csv("SELECT v, COUNT(*) FROM 'x.csv' WHERE v BETWEEN 11 AND 13 GROUP BY v", data,
                         engine),
                 std::string("v,COUNT(*)\n12,2\n"));
        CHECK_EQ(run_csv("SELECT _line FROM 'x.csv' WHERE t = 'comma'", data, engine),
                 std::string("_line\n\"comma,\"\"x,y\"\"\"\n"));
        CHECK_EQ(run_csv("SELECT t FROM 'x.csv' ORDER BY v LIMIT 2", data, engine),
                 std::string("t\nfraction\nzeros\n")); // by value: 1.5, 007, 12
    }
}

TEST_CASE("csv: zero-padded values sort among the numbers") {
    const std::string data = "h,n\n10,1\n08,2\nx,3\n07,4\n11,5\n,6\n-05,7\n09.5,8\n08,9\n";
    for (const auto engine : {Engine::Row, Engine::Vector}) {
        for (const unsigned threads : {1u, 3u}) {
            CHECK_EQ(run_csv("SELECT h, n FROM 'x.csv' ORDER BY h", data, engine, threads),
                     std::string("h,n\n-05,7\n07,4\n08,2\n08,9\n09.5,8\n10,1\n11,5\nx,3\n,6\n"));
            CHECK_EQ(run_csv("SELECT h FROM 'x.csv' WHERE h >= 8 ORDER BY h DESC LIMIT 3", data, engine,
                             threads),
                     std::string("h\n11\n10\n09.5\n"));
            CHECK_EQ(run_csv("SELECT h, SUM(n) FROM 'x.csv' WHERE h > 0 GROUP BY h ORDER BY h", data,
                             engine, threads),
                     std::string("h,SUM(n)\n07,4\n08,11\n09.5,8\n10,1\n11,5\n"));
            CHECK_EQ(run_csv("SELECT DISTINCT h FROM 'x.csv' WHERE h IN (7, '10') ORDER BY h", data,
                             engine, threads),
                     std::string("h\n07\n10\n"));
        }
    }
}

TEST_CASE("csv: malformed records are skipped and counted") {
    const std::string data = "a,b\n1,2\n3\n4,5,6\n\"7\"x,8\n\n\"9,10\n11,12\n";
    for (const auto engine : {Engine::Row, Engine::Vector}) {
        vex::exec::ExecStats stats;
        CHECK_EQ(run_csv("SELECT * FROM 'x.csv'", data, engine, 1, &stats),
                 std::string("a,b\n1,2\n11,12\n"));
        CHECK_EQ(stats.malformed, std::uint64_t{4});
        CHECK_EQ(stats.records, std::uint64_t{7}); // the header is not a record
        // Checked even when no column is read.
        CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.csv'", data, engine), std::string("COUNT(*)\n2\n"));
    }
}

TEST_CASE("csv: columns are checked against the header") {
    const std::string data = "id,user.name,odd key,_line\n1,ada,x,z\n";
    CHECK_EQ(run_csv("SELECT user.name, `odd key`, _line FROM 'x.csv'", data),
             std::string("user.name,`odd key`,_line\nada,x,z\n"));
    CHECK_EQ(run_csv("SELECT * FROM 'x.csv' ORDER BY id", data),
             std::string("id,user.name,odd key,_line\n1,ada,x,z\n"));
    CHECK_EQ(run_csv("SELECT DISTINCT * FROM 'x.csv' ORDER BY `odd key`", data),
             std::string("id,user.name,odd key,_line\n1,ada,x,z\n"));
    CHECK(query_error("SELECT nmae FROM 'x.csv'", data).find("id, user.name") != std::string::npos);
    CHECK(!query_error("SELECT * FROM 'x.csv'", "").empty());
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.csv'", ""), std::string("COUNT(*)\n0\n"));
    CHECK_EQ(run_csv("SELECT * FROM 'x.tsv'", "a,b\tc\n1\t2\n"), std::string("\"a,b\",c\n1,2\n"));
}

TEST_CASE("csv: files may order their columns differently") {
    const std::vector<vex::exec::Input> inputs = {
        {"a,b\n1,2\n", "1"}, {"", "2"}, {"\xEF\xBB\xBF" "c;b;a\n9;8;7", "3"}};
    const auto query = vex::query::parse("SELECT * FROM '*.csv' WHERE a > 0");
    vex::exec::PlanOptions options;
    options.columns = vex::exec::csv_columns(vex::exec::SourceFormat::Csv, inputs);
    const auto plan = vex::exec::make_plan(query, options);
    for (const auto engine : {Engine::Row, Engine::Vector}) {
        vex::exec::ExecOptions exec;
        exec.engine = engine;
        vex::exec::ExecStats stats;
        CHECK_EQ(vex::exec::render(vex::exec::execute(plan, inputs, exec, stats),
                                   vex::exec::OutputFormat::Csv),
                 std::string("a,b,c\n1,2,\n7,8,9\n"));
    }
}

TEST_CASE("csv: engines, threads and streaming agree on random data") {
    std::mt19937 rng(1905);
    const char* values[] = {"ERROR", "INFO",   "12",    "-3.5",  "",     "\"\"",   "\"a,b\"",
                            "\"x\ny\"", "\"say \"\"ERROR\"\"\"", "007", "1e3", "\"5\"", "a\"b",
                            "\"open", "\"bad\"x", "\xC3\xA7", "\"ERR\"\"OR\""};
    const char* queries[] = {
        "SELECT * FROM 'x.csv'",
        "SELECT b, _line FROM 'x.csv' WHERE a = 'ERROR'",
        "SELECT a, COUNT(*), SUM(b), COUNT(DISTINCT c) FROM 'x.csv' GROUP BY a",
        "SELECT c FROM 'x.csv' WHERE a CONTAINS 'ERR' OR b > 5 ORDER BY c DESC, b LIMIT 9",
        "SELECT a FROM 'x.csv' WHERE b =~ 'ERR' AND c IS NOT NULL",
        "SELECT COUNT(*) FROM 'x.csv' WHERE a = 'say \"ERROR\"'",
        "SELECT COUNT(*) FROM 'x.csv' WHERE a IN ('INFO', 12) AND c NOT BETWEEN 0 AND 6",
        "SELECT _line FROM 'x.csv' WHERE _line CONTAINS 'ERROR'"};
    for (int round = 0; round < 60; ++round) {
        const bool plain = round % 3 == 0; // no quotes: the line paths of the vector engine
        std::string data = "a,b,c\n";
        for (unsigned i = rng() % 250; i > 0; --i) {
            const unsigned fields = rng() % 15 == 0 ? rng() % 6 : 3;
            for (unsigned f = 0; f < fields; ++f) {
                std::string v = values[rng() % (rng() % 8 == 0 ? 17 : 12)];
                if (plain) {
                    v.erase(std::remove(v.begin(), v.end(), '"'), v.end());
                }
                data += (f > 0 ? "," : "") + v;
            }
            data += rng() % 5 == 0 ? "\r\n" : "\n";
        }
        for (const std::string query : queries) {
            vex::exec::ExecStats base_stats;
            const std::string base = run_csv(query, data, Engine::Row, 1, &base_stats);
            for (const Engine engine : {Engine::Row, Engine::Vector}) {
                for (const unsigned threads : {1u, 2u, 7u}) {
                    vex::exec::ExecStats stats;
                    CHECK_EQ(run_csv(query, data, engine, threads, &stats), base);
                    CHECK_EQ(stats.records, base_stats.records);
                    CHECK_EQ(stats.matched, base_stats.matched);
                }
                CHECK_EQ(run_pieces(query, data, engine, rng), base);
            }
        }
    }
}
