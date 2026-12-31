#include "exec_helpers.hpp"
#include "test.hpp"

#include "vex/exec/text.hpp"
#include "vex/query/error.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

using vex::test::run_csv;

namespace {

const char* kLogs =
    R"({"level":"INFO","service":"auth","ms":10,"status":200,"msg":"ok"}
{"level":"ERROR","service":"billing","ms":250.5,"status":502,"msg":"ERR_502 reset"}
{"level":"INFO","service":"auth","ms":30,"status":"200","msg":"ok again"}
{"level":"WARN","service":"search","ms":120,"status":429,"msg":"slow \"query\""}
{"level":"ERROR","service":"auth","ms":1000,"status":500,"msg":"ERR_1337 timeout"}

this line is broken
{"level":"INFO","service":"billing","msg":"no timing"}
)";

std::size_t plan_error_offset(std::string_view text) {
    try {
        (void)vex::exec::make_plan(vex::query::parse(text));
    } catch (const vex::query::QueryError& e) {
        return e.offset();
    }
    return static_cast<std::size_t>(-1);
}

} // namespace

TEST_CASE("exec: global aggregates") {
    vex::exec::ExecStats stats;
    const auto out = run_csv("SELECT COUNT(*), COUNT(ms), SUM(ms), AVG(ms), MIN(ms), MAX(ms) "
                             "FROM 'x.jsonl'",
                             kLogs, vex::exec::Engine::Row, 1, &stats);
    CHECK_EQ(out, std::string("COUNT(*),COUNT(ms),SUM(ms),AVG(ms),MIN(ms),MAX(ms)\n"
                              "6,5,1410.5,282.1,10,1000\n"));
    CHECK_EQ(stats.records, std::uint64_t{8});
    CHECK_EQ(stats.malformed, std::uint64_t{1});
    CHECK_EQ(stats.matched, std::uint64_t{6});
}

TEST_CASE("exec: IN and BETWEEN") {
    for (const auto engine : {vex::exec::Engine::Row, vex::exec::Engine::Vector}) {
        CHECK_EQ(run_csv("SELECT ms FROM 'x.jsonl' WHERE level IN ('WARN', 'ERROR')", kLogs, engine),
                 std::string("ms\n250.5\n120\n1000\n"));
        // "200" and 200 both equal the number 200, and a missing status is unknown.
        CHECK_EQ(run_csv("SELECT ms FROM 'x.jsonl' WHERE status IN (200, 429)", kLogs, engine),
                 std::string("ms\n10\n30\n120\n"));
        // The other way round: a numeric string in the list equals the number 429.
        CHECK_EQ(run_csv("SELECT ms FROM 'x.jsonl' WHERE status IN ('200', '429')", kLogs, engine),
                 std::string("ms\n10\n30\n120\n"));
        CHECK_EQ(run_csv("SELECT ms FROM 'x.jsonl' WHERE status NOT IN (200, 429)", kLogs, engine),
                 std::string("ms\n250.5\n1000\n"));
        CHECK_EQ(run_csv("SELECT ms FROM 'x.jsonl' WHERE status NOT IN (200, NULL)", kLogs, engine),
                 std::string("ms\n"));
        CHECK_EQ(run_csv("SELECT ms FROM 'x.jsonl' WHERE ms BETWEEN 30 AND 250.5", kLogs, engine),
                 std::string("ms\n250.5\n30\n120\n"));
        CHECK_EQ(run_csv("SELECT ms FROM 'x.jsonl' WHERE ms * 2 NOT BETWEEN 60 AND 501", kLogs,
                         engine),
                 std::string("ms\n10\n1000\n"));
    }
    std::string nested = "ms";
    for (int i = 0; i < 40; ++i) {
        nested = "(" + nested + " BETWEEN 0 AND 1)";
    }
    (void)run_csv("SELECT ms FROM 'x.jsonl' WHERE " + nested, kLogs); // finishes: linear plan
}

TEST_CASE("exec: strings with leading zeros compare as numbers") {
    // Documented: hours and months are often written "08", and `hour >= 8` must not
    // silently lose them.
    const std::string data = "{\"h\":\"07\"}\n{\"h\":\"08\"}\n{\"h\":\"10\"}\n";
    for (const auto engine : {vex::exec::Engine::Row, vex::exec::Engine::Vector}) {
        CHECK_EQ(run_csv("SELECT h FROM 'x.jsonl' WHERE h >= 8", data, engine),
                 std::string("h\n08\n10\n"));
        CHECK_EQ(run_csv("SELECT h FROM 'x.jsonl' WHERE h = 7", data, engine), std::string("h\n07\n"));
        CHECK_EQ(run_csv("SELECT h FROM 'x.jsonl' WHERE h = '7'", data, engine), std::string("h\n"));
    }
}

TEST_CASE("exec: text functions") {
    using namespace vex::exec;
    auto lower = [](std::string_view s) {
        std::string out;
        append_lower(s, out);
        return out;
    };
    auto upper = [](std::string_view s) {
        std::string out;
        append_upper(s, out);
        return out;
    };
    CHECK_EQ(lower("ABC xyz-09 ÇĞÖŞÜİI"), std::string("abc xyz-09 çğöşüii"));
    CHECK_EQ(upper("çğöşüıiß€"), std::string("ÇĞÖŞÜIIß€"));
    CHECK_EQ(lower("ЖЁΩŽŸ"), std::string("жёωžÿ"));
    CHECK_EQ(upper("жёωžÿ"), std::string("ЖЁΩŽŸ"));
    CHECK_EQ(lower("\xC3"), std::string("\xC3")); // broken UTF-8 passes through
    // substring against a direct definition, for every small argument.
    const std::string_view texts[] = {"", "a", "hçllo", "€xü"};
    for (const auto text : texts) {
        std::vector<std::string> chars;
        for (const char c : text) {
            if ((static_cast<unsigned char>(c) & 0xC0) == 0x80) {
                chars.back() += c;
            } else {
                chars.emplace_back(1, c);
            }
        }
        const int n = static_cast<int>(chars.size());
        CHECK_EQ(count_characters(text), chars.size());
        for (int start = -8; start <= 8; ++start) {
            for (int length = -1; length <= 12; ++length) {
                const int first = start < 0 ? n + 1 + start : start;
                std::string want;
                for (int i = 1; i <= n; ++i) {
                    if (i >= first && i < first + length) {
                        want += chars[static_cast<std::size_t>(i - 1)];
                    }
                }
                CHECK_EQ(std::string(substring(text, start, length)), want);
            }
            const std::int64_t huge = std::int64_t{1} << 62;
            const int first = start < 0 ? n + 1 + start : start;
            CHECK_EQ(count_characters(substring(text, start, huge)),
                     static_cast<std::size_t>(std::clamp(n + 1 - std::max(first, 1), 0, n)));
        }
        CHECK_EQ(substring(text, -(std::int64_t{1} << 60), 5), std::string_view());
        CHECK_EQ(substring(text, std::int64_t{1} << 60, std::int64_t{1} << 62), std::string_view());
    }

    for (const auto engine : {Engine::Row, Engine::Vector}) {
        CHECK_EQ(run_csv("SELECT DISTINCT lower(level), substr(service, 1, 2) AS s FROM 'x.jsonl' "
                         "WHERE upper(service) IN ('AUTH', 'SEARCH') ORDER BY s, 1",
                         kLogs, engine),
                 std::string("LOWER(level),s\nerror,au\ninfo,au\nwarn,se\n"));
        CHECK_EQ(run_csv("SELECT substr(status, 1, 1) AS class, COUNT(*), upper(MIN(service)) "
                         "FROM 'x.jsonl' GROUP BY substr(status, 1, 1) HAVING length(MAX(service)) > 3 "
                         "ORDER BY class",
                         kLogs, engine),
                 std::string("class,COUNT(*),UPPER(MIN(service))\n2,2,AUTH\n4,1,SEARCH\n5,2,AUTH\n"
                             ",1,BILLING\n"));
        CHECK_EQ(run_csv("SELECT length(nope), length(ms), substr(level, 'x') FROM 'x.jsonl' LIMIT 1",
                         kLogs, engine),
                 std::string("LENGTH(nope),LENGTH(ms),\"SUBSTR(level, 'x')\"\n,2,\n"));
    }
}

TEST_CASE("exec: OFFSET") {
    std::string data;
    for (int i = 0; i < 50; ++i) {
        data += "{\"i\":" + std::to_string(i) + "}\n";
    }
    for (const auto engine : {vex::exec::Engine::Row, vex::exec::Engine::Vector}) {
        for (const unsigned threads : {1u, 4u}) {
            for (const auto run : {&run_csv, &vex::test::run_stream_csv}) {
                CHECK_EQ(run("SELECT i FROM 'x.jsonl' LIMIT 3 OFFSET 7", data, engine, threads, nullptr),
                         std::string("i\n7\n8\n9\n"));
                CHECK_EQ(run("SELECT i FROM 'x.jsonl' OFFSET 48", data, engine, threads, nullptr),
                         std::string("i\n48\n49\n"));
                CHECK_EQ(run("SELECT i FROM 'x.jsonl' LIMIT 0 OFFSET 5", data, engine, threads, nullptr),
                         std::string("i\n"));
                CHECK_EQ(run("SELECT i FROM 'x.jsonl' LIMIT 18446744073709551615 OFFSET 49", data,
                             engine, threads, nullptr),
                         std::string("i\n49\n"));
                CHECK_EQ(run("SELECT i FROM 'x.jsonl' LIMIT 5 OFFSET 500", data, engine, threads,
                             nullptr),
                         std::string("i\n"));
            }
            CHECK_EQ(run_csv("SELECT i FROM 'x.jsonl' ORDER BY i DESC LIMIT 2 OFFSET 3", data, engine,
                             threads),
                     std::string("i\n46\n45\n"));
            CHECK_EQ(run_csv("SELECT i > 24 AS b, COUNT(*) FROM 'x.jsonl' GROUP BY i > 24 LIMIT 5 OFFSET 1",
                             data, engine, threads),
                     std::string("b,COUNT(*)\ntrue,25\n"));
        }
    }
}

TEST_CASE("exec: HAVING filters groups") {
    for (const auto engine : {vex::exec::Engine::Row, vex::exec::Engine::Vector}) {
        CHECK_EQ(run_csv("SELECT service, COUNT(*) AS n FROM 'x.jsonl' GROUP BY service "
                         "HAVING COUNT(*) > 1",
                         kLogs, engine),
                 std::string("service,n\nauth,3\nbilling,2\n"));
        // A selected alias, a group key and an aggregate that is not selected.
        CHECK_EQ(run_csv("SELECT service, COUNT(*) AS n FROM 'x.jsonl' GROUP BY service "
                         "HAVING n < 3 AND service != 'search' OR MAX(ms) = 120 ORDER BY n",
                         kLogs, engine),
                 std::string("service,n\nsearch,1\nbilling,2\n"));
        CHECK_EQ(run_csv("SELECT service FROM 'x.jsonl' GROUP BY service HAVING COUNT(*) > 0 LIMIT 1",
                         kLogs, engine),
                 std::string("service\nauth\n"));
        // Without GROUP BY there is one group, which HAVING can drop.
        CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' HAVING COUNT(*) > 100", kLogs, engine),
                 std::string("COUNT(*)\n"));
        CHECK_EQ(run_csv("SELECT 1 FROM 'x.jsonl' HAVING COUNT(*) = 6", kLogs, engine),
                 std::string("1\n1\n"));
    }
    // An alias that shadows a field: the aliased expression sees the field.
    CHECK_EQ(run_csv("SELECT service, MAX(ms) AS ms FROM 'x.jsonl' GROUP BY service HAVING ms > 500",
                     kLogs),
             std::string("service,ms\nauth,1000\n"));
    CHECK_EQ(plan_error_offset("SELECT service FROM 'x.jsonl' GROUP BY service HAVING ms > 5"),
             std::size_t{54});
    CHECK_EQ(plan_error_offset("SELECT * FROM 'x.jsonl' HAVING COUNT(*) > 5"), std::size_t{7});
}

TEST_CASE("exec: SELECT DISTINCT and COUNT(DISTINCT x)") {
    for (const auto engine : {vex::exec::Engine::Row, vex::exec::Engine::Vector}) {
        CHECK_EQ(run_csv("SELECT DISTINCT level FROM 'x.jsonl'", kLogs, engine),
                 std::string("level\nINFO\nERROR\nWARN\n"));
        CHECK_EQ(run_csv("SELECT DISTINCT level, service AS s FROM 'x.jsonl' ORDER BY s, 1 DESC LIMIT 3",
                         kLogs, engine),
                 std::string("level,s\nINFO,auth\nERROR,auth\nINFO,billing\n"));
        CHECK_EQ(run_csv("SELECT DISTINCT * FROM 'x.log'", "b\na\nb\n", engine),
                 std::string("_line\nb\na\n"));
        // Counts 3, 2, 1 become two different answers to "more than one?".
        CHECK_EQ(run_csv("SELECT DISTINCT COUNT(*) > 1 AS many FROM 'x.jsonl' GROUP BY service",
                         kLogs, engine),
                 std::string("many\ntrue\nfalse\n"));
        // As in GROUP BY, the number 200 and the string "200" are different values.
        CHECK_EQ(run_csv("SELECT COUNT(DISTINCT status), COUNT(DISTINCT service), "
                         "COUNT(DISTINCT nope), COUNT(status) FROM 'x.jsonl'",
                         kLogs, engine),
                 std::string("COUNT(DISTINCT status),COUNT(DISTINCT service),"
                             "COUNT(DISTINCT nope),COUNT(status)\n5,3,0,5\n"));
        CHECK_EQ(run_csv("SELECT COUNT(DISTINCT v) FROM 'x.jsonl'",
                         "{\"v\":1}\n{\"v\":1.0}\n{\"v\":-0}\n{\"v\":0}\n"
                         "{\"v\":9007199254740993}\n{\"v\":9007199254740992}\n",
                         engine, 2),
                 std::string("COUNT(DISTINCT v)\n4\n"));
    }
    CHECK_EQ(plan_error_offset("SELECT DISTINCT level FROM 'x.jsonl' ORDER BY ms"), std::size_t{46});
}

TEST_CASE("exec: group by keeps first-seen order and orders on request") {
    CHECK_EQ(run_csv("SELECT service, COUNT(*) AS n FROM 'x.jsonl' GROUP BY service", kLogs),
             std::string("service,n\nauth,3\nbilling,2\nsearch,1\n"));
    CHECK_EQ(run_csv("SELECT service, COUNT(*) AS n FROM 'x.jsonl' GROUP BY service "
                     "ORDER BY n, service DESC",
                     kLogs),
             std::string("service,n\nsearch,1\nbilling,2\nauth,3\n"));
    CHECK_EQ(run_csv("SELECT service FROM 'x.jsonl' GROUP BY service ORDER BY MAX(ms) DESC LIMIT 2",
                     kLogs),
             std::string("service\nauth\nbilling\n"));
    CHECK_EQ(run_csv("SELECT level, service, COUNT(*) FROM 'x.jsonl' GROUP BY level, service "
                     "ORDER BY 3 DESC, 1, 2 LIMIT 1",
                     kLogs),
             std::string("level,service,COUNT(*)\nINFO,auth,2\n"));
}

TEST_CASE("exec: where with null semantics and coercion") {
    // "200" (string) compares equal to 200; the row without status is NULL -> filtered.
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE status = 200", kLogs),
             std::string("COUNT(*)\n2\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE status != 200", kLogs),
             std::string("COUNT(*)\n3\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE status IS NULL", kLogs),
             std::string("COUNT(*)\n1\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE NOT (ms > 100)", kLogs),
             std::string("COUNT(*)\n2\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE ms > 100 OR status >= 500", kLogs),
             std::string("COUNT(*)\n3\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE ms > 100 AND level = 'ERROR'", kLogs),
             std::string("COUNT(*)\n2\n"));
}

TEST_CASE("exec: string predicates") {
    CHECK_EQ(run_csv("SELECT service FROM 'x.jsonl' WHERE msg =~ 'ERR_[0-9]+' ", kLogs),
             std::string("service\nbilling\nauth\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE msg !~ '^ok'", kLogs),
             std::string("COUNT(*)\n4\n"));
    CHECK_EQ(run_csv("SELECT msg FROM 'x.jsonl' WHERE msg CONTAINS '\"query\"'", kLogs),
             std::string("msg\n\"slow \"\"query\"\"\"\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE msg LIKE 'ok%'", kLogs),
             std::string("COUNT(*)\n2\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE service NOT LIKE '_uth'", kLogs),
             std::string("COUNT(*)\n3\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE status =~ '^5'", kLogs),
             std::string("COUNT(*)\n2\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE msg CONTAINS service", kLogs),
             std::string("COUNT(*)\n0\n"));
}

TEST_CASE("exec: projection, arithmetic, limit and star") {
    CHECK_EQ(run_csv("SELECT service, ms / 1000 AS s, ms / 0 FROM 'x.jsonl' WHERE ms >= 250", kLogs),
             std::string("service,s,ms / 0\nbilling,0.2505,\nauth,1,\n"));
    CHECK_EQ(run_csv("SELECT ms FROM 'x.jsonl' ORDER BY ms DESC LIMIT 2", kLogs), // NULL ms last
             std::string("ms\n1000\n250.5\n"));
    CHECK_EQ(run_csv("SELECT service FROM 'x.jsonl' ORDER BY ms LIMIT 1", kLogs),
             std::string("service\nauth\n"));
    CHECK_EQ(run_csv("SELECT * FROM 'x.jsonl' WHERE status = 429", kLogs),
             std::string("_line\n\"{\"\"level\"\":\"\"WARN\"\",\"\"service\"\":\"\"search\"\",\"\"ms\"\":120,"
                         "\"\"status\"\":429,\"\"msg\"\":\"\"slow \\\"\"query\\\"\"\"\"}\"\n"));
    CHECK_EQ(run_csv("SELECT level FROM 'x.jsonl' LIMIT 0", kLogs), std::string("level\n"));
}

TEST_CASE("exec: nulls sort last in both directions") {
    CHECK_EQ(run_csv("SELECT ms FROM 'x.jsonl' WHERE service = 'billing' ORDER BY ms", kLogs),
             std::string("ms\n250.5\n\n"));
    CHECK_EQ(run_csv("SELECT ms FROM 'x.jsonl' WHERE service = 'billing' ORDER BY ms DESC", kLogs),
             std::string("ms\n250.5\n\n"));
}

TEST_CASE("exec: empty inputs") {
    CHECK_EQ(run_csv("SELECT COUNT(*), SUM(ms) FROM 'x.jsonl'", ""), std::string("COUNT(*),SUM(ms)\n0,\n"));
    CHECK_EQ(run_csv("SELECT level, COUNT(*) FROM 'x.jsonl' GROUP BY level", ""),
             std::string("level,COUNT(*)\n"));
}

TEST_CASE("exec: lines format and raw line") {
    const char* text = "GET /a 200\nPOST /b 500\n\nGET /c 404\r\n";
    CHECK_EQ(run_csv("SELECT line FROM 'x.log' WHERE line =~ ' [45][0-9][0-9]$'", text),
             std::string("line\nPOST /b 500\nGET /c 404\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'access.txt'", text), std::string("COUNT(*)\n4\n"));
}

TEST_CASE("exec: nested paths and escaped strings") {
    const char* data = R"({"http":{"status":404,"path":"/caf\u00e9"},"user":{"name":"a\"b"}}
{"http":{"status":200,"path":"/x"}})";
    CHECK_EQ(run_csv("SELECT http.path, user.name FROM 'x.jsonl' WHERE http.status = 404", data),
             std::string("http.path,user.name\n/caf\xc3\xa9,\"a\"\"b\"\n"));
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE user.name = 'a\"b'", data),
             std::string("COUNT(*)\n1\n"));
}

TEST_CASE("exec: min and max over strings") {
    CHECK_EQ(run_csv("SELECT MIN(service), MAX(service), MIN(status) FROM 'x.jsonl'", kLogs),
             std::string("MIN(service),MAX(service),MIN(status)\nauth,search,200\n"));
}

TEST_CASE("planner: semantic errors") {
    CHECK_EQ(plan_error_offset("SELECT service, COUNT(*) FROM 'x.jsonl'"), std::size_t{7});
    CHECK_EQ(plan_error_offset("SELECT COUNT(*) FROM 'x.jsonl' WHERE COUNT(*) > 1"), std::size_t{37});
    CHECK_EQ(plan_error_offset("SELECT a FROM 'x.jsonl' WHERE a =~ b"), std::size_t{35});
    CHECK_EQ(plan_error_offset("SELECT a FROM 'x.jsonl' ORDER BY 2"), std::size_t{33});
    CHECK_EQ(plan_error_offset("SELECT a FROM 'x.log'"), std::size_t{7});
    CHECK_EQ(plan_error_offset("SELECT * FROM 'x.jsonl' GROUP BY a"), std::size_t{7});
    CHECK_EQ(plan_error_offset("SELECT a FROM 'x.jsonl' WHERE a =~ '('"), std::size_t{35});
    CHECK_EQ(plan_error_offset("SELECT a FROM 'x.jsonl' GROUP BY COUNT(*)"), std::size_t{33});
    CHECK(plan_error_offset("SELECT a FROM 'x' FORMAT nope") != static_cast<std::size_t>(-1));
}

TEST_CASE("planner: explain lists fields, filter and aggregates") {
    const auto plan = vex::exec::make_plan(vex::query::parse(
        "SELECT service, AVG(ms) FROM 'x.jsonl' WHERE level = 'ERROR' GROUP BY service "
        "ORDER BY AVG(ms) DESC"));
    const std::string text = vex::exec::explain(plan);
    CHECK(text.find("fields:     $0=level, $1=service, $2=ms") != std::string::npos);
    CHECK(text.find("filter:     ($0 = 'ERROR')") != std::string::npos);
    CHECK(text.find("aggregate:  agg0=AVG(ms)") != std::string::npos);
    CHECK(text.find("order by:   AVG(ms) DESC") != std::string::npos);
    CHECK_EQ(plan.outputs.size(), std::size_t{2}); // ORDER BY reused the select column
}
