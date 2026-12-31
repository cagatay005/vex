#include "test.hpp"

#include "vex/query/error.hpp"
#include "vex/query/parser.hpp"

#include <string>

using namespace vex::query;

namespace {

std::string roundtrip_expr(std::string_view text) { return to_string(*parse_expression(text)); }

std::size_t error_offset(std::string_view text) {
    try {
        parse(text);
    } catch (const QueryError& e) {
        return e.offset();
    }
    return static_cast<std::size_t>(-1);
}

} // namespace

TEST_CASE("parser: precedence of arithmetic and logic") {
    CHECK_EQ(roundtrip_expr("a + b * c"), std::string("(a + (b * c))"));
    CHECK_EQ(roundtrip_expr("(a + b) * c"), std::string("((a + b) * c)"));
    CHECK_EQ(roundtrip_expr("a = 1 OR b = 2 AND c = 3"),
             std::string("((a = 1) OR ((b = 2) AND (c = 3)))"));
    CHECK_EQ(roundtrip_expr("NOT a = 1 AND b"), std::string("((NOT (a = 1)) AND b)"));
    CHECK_EQ(roundtrip_expr("a - b - c"), std::string("((a - b) - c)"));
    CHECK_EQ(roundtrip_expr("-x * 2"), std::string("((-x) * 2)"));
    CHECK_EQ(roundtrip_expr("-3.5"), std::string("-3.5"));
}

TEST_CASE("parser: string operators and null checks") {
    CHECK_EQ(roundtrip_expr("msg =~ 'ERR_[0-9]+'"), std::string("(msg =~ 'ERR_[0-9]+')"));
    CHECK_EQ(roundtrip_expr("msg !~ \"x\""), std::string("(msg !~ 'x')"));
    CHECK_EQ(roundtrip_expr("msg contains 'time'"), std::string("(msg CONTAINS 'time')"));
    CHECK_EQ(roundtrip_expr("path NOT LIKE '/api/%'"),
             std::string("(NOT (path LIKE '/api/%'))"));
    CHECK_EQ(roundtrip_expr("user IS NOT NULL"), std::string("(user IS NOT NULL)"));
    CHECK_EQ(roundtrip_expr("user is null"), std::string("(user IS NULL)"));
}

TEST_CASE("parser: IN and BETWEEN") {
    CHECK_EQ(roundtrip_expr("a in (1, 'x', -2)"), std::string("(a IN (1, 'x', -2))"));
    CHECK_EQ(roundtrip_expr("a + 1 NOT IN (b)"), std::string("(NOT ((a + 1) IN (b)))"));
    CHECK_EQ(roundtrip_expr("a BETWEEN 1 AND 2 AND b"), std::string("((a BETWEEN 1 AND 2) AND b)"));
    CHECK_EQ(roundtrip_expr("NOT a between b + 1 and c * 2 or d"),
             std::string("((NOT (a BETWEEN (b + 1) AND (c * 2))) OR d)"));
    CHECK_EQ(roundtrip_expr("a NOT BETWEEN 1 AND 2"), std::string("(NOT (a BETWEEN 1 AND 2))"));
    for (const char* text : {"a IN (1, 2)", "a NOT IN ('x')", "a BETWEEN 1 AND 2"}) {
        CHECK_EQ(roundtrip_expr(roundtrip_expr(text)), roundtrip_expr(text));
        CHECK_EQ(to_string(*clone(*parse_expression(text))), roundtrip_expr(text));
    }
    // Not reserved words: data with such keys (bytes in / out) still works.
    CHECK_EQ(roundtrip_expr("in > 5 AND between = 1"), std::string("((in > 5) AND (between = 1))"));
    CHECK_EQ(roundtrip_expr("in IN (in)"), std::string("(in IN (in))"));
    CHECK_EQ(error_offset("SELECT a FROM 'x' WHERE a IN ()"), std::size_t{30});
    CHECK_EQ(error_offset("SELECT a FROM 'x' WHERE a IN 5"), std::size_t{29});
    CHECK_EQ(error_offset("SELECT a FROM 'x' WHERE a BETWEEN 1"), std::size_t{35});
    // Nested BETWEEN must not double the work with every level.
    std::string nested = "a";
    for (int i = 0; i < 40; ++i) {
        nested = "(" + nested + " BETWEEN 0 AND 1)";
    }
    CHECK(parse("SELECT a FROM 'x' WHERE " + nested).where != nullptr);
}

TEST_CASE("parser: DISTINCT and HAVING") {
    const std::string text = "SELECT DISTINCT a, COUNT(DISTINCT b) FROM 'x' GROUP BY a HAVING (a > 1) "
                             "ORDER BY a LIMIT 2";
    CHECK_EQ(to_string(parse(text)), text);
    CHECK(parse("select distinct * from 'x'").distinct);
    CHECK(parse("select distinct (a + 1) from 'x'").distinct);
    CHECK(parse("select distinct not a from 'x'").distinct);
    CHECK_THROWS(parse_expression("SUM(DISTINCT a)"));
    CHECK_THROWS(parse_expression("COUNT(DISTINCT *)"));
    // Fields with these names still work.
    for (const char* query : {"SELECT distinct FROM 'x'", "SELECT distinct, a FROM 'x'",
                              "SELECT distinct * 2 FROM 'x'", "SELECT distinct AS d FROM 'x'",
                              "SELECT distinct.a FROM 'x'", "SELECT distinct = 1 FROM 'x'",
                              "SELECT distinct IN (1) FROM 'x'", "SELECT distinct NOT LIKE 'a' FROM 'x'",
                              "SELECT COUNT(distinct) FROM 'x'", "SELECT distinct - 1 FROM 'x'",
                              "SELECT having FROM 'x' WHERE having > 1 GROUP BY having"}) {
        const Query q = parse(query);
        CHECK(!q.distinct);
        CHECK(q.having == nullptr);
    }
    CHECK(parse("SELECT distinct distinct FROM 'x'").distinct);
}

TEST_CASE("parser: functions and OFFSET") {
    CHECK_EQ(roundtrip_expr("lower(a) = upper('x')"), std::string("(LOWER(a) = UPPER('x'))"));
    CHECK_EQ(roundtrip_expr("Substring(a, 1 + 1)"), std::string("SUBSTR(a, (1 + 1))"));
    CHECK_EQ(roundtrip_expr("length(substr(a, -3, 2)) * 2"),
             std::string("(LENGTH(SUBSTR(a, -3, 2)) * 2)"));
    CHECK_EQ(to_string(*clone(*parse_expression("upper(a)"))), std::string("UPPER(a)"));
    CHECK_THROWS(parse_expression("lower()"));
    CHECK_THROWS(parse_expression("lower(a, b)"));
    CHECK_THROWS(parse_expression("substr(a)"));
    CHECK_THROWS(parse_expression("substr(a, 1, 2, 3)"));
    CHECK_THROWS(parse_expression("SUM(lower(MAX(a)))"));
    CHECK_EQ(roundtrip_expr("lower + length"), std::string("(lower + length)")); // fields
    const std::string text = "SELECT a FROM 'x' ORDER BY a LIMIT 5 OFFSET 10";
    CHECK_EQ(to_string(parse(text)), text);
    CHECK_EQ(parse("SELECT offset FROM 'x' offset 3").offset, std::uint64_t{3});
    CHECK_EQ(error_offset("SELECT a FROM 'x' OFFSET -1"), std::size_t{25});
}

TEST_CASE("parser: field paths and aggregates") {
    auto e = parse_expression("http.request.status");
    CHECK(e->kind == ExprKind::Field);
    CHECK_EQ(e->path.size(), std::size_t{3});
    CHECK_EQ(e->field_name(), std::string("http.request.status"));
    CHECK_EQ(roundtrip_expr("`odd key`.x"), std::string("`odd key`.x"));

    CHECK_EQ(roundtrip_expr("count(*)"), std::string("COUNT(*)"));
    CHECK_EQ(roundtrip_expr("Avg(latency_ms) / 1000"), std::string("(AVG(latency_ms) / 1000)"));
    CHECK_THROWS(parse_expression("SUM(*)"));
    CHECK_THROWS(parse_expression("SUM(MAX(x))"));
    CHECK_THROWS(parse_expression("nosuch(x)"));
}

TEST_CASE("parser: full query") {
    const Query q = parse("SELECT service, COUNT(*) AS n, AVG(latency_ms) "
                          "FROM 'logs/app.jsonl' "
                          "WHERE level = 'ERROR' AND msg =~ \"ERR_[0-9]+\" "
                          "GROUP BY service ORDER BY n DESC, service LIMIT 10");
    CHECK(!q.select_star);
    CHECK_EQ(q.select.size(), std::size_t{3});
    CHECK_EQ(q.select[1].alias, std::string("n"));
    CHECK_EQ(display_name(q.select[2]), std::string("AVG(latency_ms)"));
    CHECK_EQ(q.source, std::string("logs/app.jsonl"));
    CHECK(q.where != nullptr);
    CHECK_EQ(q.group_by.size(), std::size_t{1});
    CHECK_EQ(q.order_by.size(), std::size_t{2});
    CHECK(q.order_by[0].descending);
    CHECK(!q.order_by[1].descending);
    CHECK(q.limit.has_value());
    CHECK_EQ(*q.limit, std::uint64_t{10});
}

TEST_CASE("parser: select star, format and schema") {
    const Query q = parse("select * from 'x.bin' format BINARY schema 'x.schema' limit 3");
    CHECK(q.select_star);
    CHECK_EQ(q.format, std::string("binary"));
    CHECK_EQ(q.schema, std::string("x.schema"));
    CHECK_EQ(to_string(q), std::string("SELECT * FROM 'x.bin' FORMAT binary SCHEMA 'x.schema' LIMIT 3"));
}

TEST_CASE("parser: file paths keep backslashes as written") {
    const Query q = parse(R"(SELECT * FROM 'C:\logs\new\tab.jsonl' SCHEMA 'D:\x\t.schema')");
    CHECK_EQ(q.source, std::string(R"(C:\logs\new\tab.jsonl)"));
    CHECK_EQ(q.schema, std::string(R"(D:\x\t.schema)"));
    CHECK_EQ(parse("SELECT * FROM 'it''s.log'").source, std::string("it's.log"));
}

TEST_CASE("parser: round trip is stable") {
    const std::string text =
        "SELECT level, COUNT(*) AS c FROM 'a.jsonl' WHERE ((status >= 500) OR (msg CONTAINS 'x')) "
        "GROUP BY level ORDER BY c DESC LIMIT 5";
    const std::string once = to_string(parse(text));
    CHECK_EQ(to_string(parse(once)), once);
}

TEST_CASE("parser: errors point at the offending token") {
    CHECK_EQ(error_offset("SELECT a FORM 'x'"), std::size_t{9});
    CHECK_EQ(error_offset("SELECT FROM 'x'"), std::size_t{7});
    CHECK_EQ(error_offset("SELECT a FROM x"), std::size_t{14});
    CHECK_EQ(error_offset("SELECT a FROM 'x' WHERE"), std::size_t{23});
    CHECK_EQ(error_offset("SELECT a FROM 'x' LIMIT -1"), std::size_t{24});
    CHECK_EQ(error_offset("SELECT a FROM 'x' LIMIT 2.5"), std::size_t{24});
    CHECK_EQ(error_offset("SELECT (a FROM 'x'"), std::size_t{10});
    CHECK_EQ(error_offset("SELECT a FROM 'x' extra"), std::size_t{18});
    CHECK_EQ(error_offset("SELECT a. FROM 'x'"), std::size_t{10});
}

TEST_CASE("parser: nesting and depth are bounded, not a stack overflow") {
    auto repeat = [](const std::string& s, int n) {
        std::string out;
        for (int i = 0; i < n; ++i) {
            out += s;
        }
        return out;
    };
    const std::string head = "SELECT a FROM 'x.jsonl' WHERE ";
    // 62 parentheses inside the WHERE expression are fine; far more are an error.
    CHECK(parse(head + repeat("(", 62) + "a = 1" + repeat(")", 62)).where != nullptr);
    CHECK_THROWS(parse(head + repeat("(", 100000) + "a = 1" + repeat(")", 100000)));
    CHECK_THROWS(parse(head + repeat("NOT ", 100000) + "TRUE"));
    CHECK_THROWS(parse(head + repeat("- ", 100000) + "1 = 1"));
    CHECK_THROWS(parse(head + repeat("1 + ", 100000) + "1 = 1"));
    CHECK_THROWS(parse("SELECT " + repeat("1 * ", 300) + "1 FROM 'x.jsonl'"));
    try {
        parse(head + repeat("(", 1000) + "a" + repeat(")", 1000));
    } catch (const QueryError& e) {
        CHECK(std::string(e.what()).find("nested too deeply") != std::string::npos);
    }
}

TEST_CASE("parser: long AND/OR chains are built balanced") {
    std::string where;
    for (int i = 0; i < 20000; ++i) {
        where += (i > 0 ? " OR " : "") + std::string("a = ") + std::to_string(i);
    }
    const Query q = parse("SELECT a FROM 'x.jsonl' WHERE " + where);
    CHECK(q.where->depth <= 20); // log2(20000) + leaves
    // Operands keep their left-to-right order.
    CHECK_EQ(roundtrip_expr("a OR b OR c OR d"), std::string("((a OR b) OR (c OR d))"));
    CHECK_EQ(roundtrip_expr("a AND b AND c"), std::string("(a AND (b AND c))"));
}
