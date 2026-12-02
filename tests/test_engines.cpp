// Differential tests: the vectorized (and, later, parallel) engines must produce
// exactly what the row-at-a-time reference engine produces.
#include "exec_helpers.hpp"
#include "test.hpp"

#include <random>
#include <string>
#include <vector>

namespace {

std::string make_random_jsonl(std::mt19937& rng, int lines) {
    // "\\u0061lpha" is "alpha" written with an escape: the line prefilter must not
    // reject it for alpha = 'alpha'.
    const char* strings[] = {"alpha", "beta", "gamma", "ERR_42 timeout", "ERR_7 reset",
                             "say \\\"hi\\\"", "\\u00e7a\\u011f", "", "500", "12.5", "x,y",
                             "\\u0061lpha", "ERR\\u005f9 timeout", "\\u00e7ay"};
    std::string out;
    for (int i = 0; i < lines; ++i) {
        const int kind = static_cast<int>(rng() % 100);
        if (kind == 0) {
            out += "\n";
            continue;
        }
        if (kind == 1) {
            out += "not json at all\n";
            continue;
        }
        if (kind == 2) {
            out += "{\"a\": 1, \"s\": \"broken\n";
            continue;
        }
        std::string obj = "{";
        bool first = true;
        auto field = [&](const std::string& k, const std::string& v) {
            obj += (first ? "" : ",") + std::string("\"") + k + "\":" + v;
            first = false;
        };
        if (rng() % 10 != 0) {
            switch (rng() % 6) {
            case 0:
                field("a", "null");
                break;
            case 1:
                field("a", "\"" + std::to_string(rng() % 50) + "\"");
                break;
            case 2:
                field("a", rng() % 2 ? "true" : "false");
                break;
            default:
                field("a", std::to_string(static_cast<int>(rng() % 100) - 20));
            }
        }
        if (rng() % 8 != 0) {
            field("b", std::to_string(static_cast<double>(rng() % 100000) / 100.0));
        }
        if (rng() % 9 != 0) {
            field("s", std::string("\"") + strings[rng() % 14] + "\"");
        }
        if (rng() % 3 == 0) {
            field("n", "{\"x\":" + std::to_string(rng() % 5) + ",\"y\":[1,{\"z\":\"}\"}]}");
        }
        if (rng() % 4 == 0) {
            field("pad", "\"" + std::string(rng() % 40, 'p') + "\"");
        }
        obj += "}";
        out += obj + (rng() % 7 == 0 ? "\r\n" : "\n");
    }
    return out;
}

const char* fields[] = {"a", "b", "s", "n.x", "missing"};

std::string random_operand(std::mt19937& rng) {
    switch (rng() % 7) {
    case 0:
        return std::to_string(static_cast<int>(rng() % 60) - 10);
    case 1:
        return std::to_string(rng() % 1000) + ".5";
    case 2: {
        const char* lits[] = {"'alpha'", "'500'", "'12.5'", "''",   "'zzz'",
                              "'say \"hi\"'", "'çağ'", "'çay'",  "'beta'"};
        return lits[rng() % 9];
    }
    case 3:
        return "TRUE";
    default:
        return fields[rng() % 5];
    }
}

std::string random_condition(std::mt19937& rng, int depth) {
    const int pick = static_cast<int>(rng() % (depth > 2 ? 6 : 10));
    const char* ops[] = {"=", "!=", "<", "<=", ">", ">="};
    switch (pick) {
    case 0:
    case 1:
    case 2:
        return std::string(fields[rng() % 5]) + " " + ops[rng() % 6] + " " + random_operand(rng);
    case 3:
        return random_operand(rng) + " " + ops[rng() % 6] + " " + fields[rng() % 5];
    case 4: {
        const char* pats[] = {"'ERR_[0-9]+'", "'^a'", "'(?i)BETA'", "'[^a-z]'", "'^$'", "'ç'"};
        return std::string(fields[rng() % 5]) + (rng() % 2 ? " =~ " : " !~ ") + pats[rng() % 6];
    }
    case 5:
        return std::string(fields[rng() % 5]) + (rng() % 2 ? " IS NULL" : " IS NOT NULL");
    case 6:
        return "(" + random_condition(rng, depth + 1) + " AND " + random_condition(rng, depth + 1) + ")";
    case 7:
        return "(" + random_condition(rng, depth + 1) + " OR " + random_condition(rng, depth + 1) + ")";
    case 8:
        return "NOT " + random_condition(rng, depth + 1);
    default: {
        const char* tails[] = {" LIKE '%a%'", " CONTAINS 'ERR'", " CONTAINS 'ph'", " LIKE 'ERR%out'",
                               " =~ 'ERR_[0-9] t'", " CONTAINS 'ça'"};
        const char* subject = rng() % 4 == 0 ? "_line" : fields[rng() % 5];
        return std::string(subject) + tails[rng() % 6];
    }
    }
}

std::string random_query(std::mt19937& rng) {
    std::string where = rng() % 6 == 0 ? "" : " WHERE " + random_condition(rng, 0);
    switch (rng() % 4) {
    case 0:
        return "SELECT COUNT(*), COUNT(a), SUM(b), AVG(a), MIN(s), MAX(b), SUM(a * 2 + b) "
               "FROM 'd.jsonl'" + where;
    case 1:
        return "SELECT s, COUNT(*) AS c, AVG(b), MAX(a) FROM 'd.jsonl'" + where +
               " GROUP BY s ORDER BY c DESC, s";
    case 2:
        return "SELECT a, n.x, COUNT(*) FROM 'd.jsonl'" + where + " GROUP BY a, n.x";
    default:
        return "SELECT a, b, s, _line FROM 'd.jsonl'" + where +
               (rng() % 2 ? " ORDER BY b DESC, a LIMIT 25" : " LIMIT 40");
    }
}

} // namespace

TEST_CASE("engines: vector engine matches the row engine on random queries") {
    using vex::exec::Engine;
    std::mt19937 rng(424242);
    for (int dataset = 0; dataset < 4; ++dataset) {
        const std::string data = make_random_jsonl(rng, 1500 + dataset * 700);
        for (int q = 0; q < 250; ++q) {
            const std::string query = random_query(rng);
            vex::exec::ExecStats row_stats;
            vex::exec::ExecStats vec_stats;
            const std::string row = vex::test::run_csv(query, data, Engine::Row, 1, &row_stats);
            const std::string vec = vex::test::run_csv(query, data, Engine::Vector, 1, &vec_stats);
            const bool full_scan = query.find("LIMIT") == std::string::npos;
            if (row != vec || (full_scan && (row_stats.matched != vec_stats.matched ||
                                             row_stats.records != vec_stats.records))) {
                CHECK_EQ(query, std::string("(engines disagree)"));
                CHECK_EQ(row, vec);
                return;
            }
        }
    }
}

TEST_CASE("engines: results do not depend on the thread count") {
    using vex::exec::Engine;
    std::mt19937 rng(777);
    for (int dataset = 0; dataset < 3; ++dataset) {
        const std::string data = make_random_jsonl(rng, 2500 + dataset * 900);
        for (int q = 0; q < 120; ++q) {
            const std::string query = random_query(rng);
            vex::exec::ExecStats base_stats;
            const std::string base = vex::test::run_csv(query, data, Engine::Row, 1, &base_stats);
            for (const unsigned threads : {2u, 3u, 7u}) {
                for (const Engine engine : {Engine::Row, Engine::Vector}) {
                    vex::exec::ExecStats stats;
                    const std::string got = vex::test::run_csv(query, data, engine, threads, &stats);
                    const bool full_scan = query.find("LIMIT") == std::string::npos;
                    if (got != base || (full_scan && (stats.matched != base_stats.matched ||
                                                      stats.records != base_stats.records))) {
                        CHECK_EQ(query + " threads=" + std::to_string(threads),
                                 std::string("(differs from single-threaded row engine)"));
                        CHECK_EQ(got, base);
                        return;
                    }
                }
            }
        }
    }
}

TEST_CASE("engines: split_lines makes line-aligned, covering chunks") {
    using vex::exec::split_lines;
    CHECK(split_lines("", 4).empty());
    std::mt19937 rng(1);
    for (int round = 0; round < 500; ++round) {
        std::string data;
        const int lines = static_cast<int>(rng() % 30);
        for (int i = 0; i < lines; ++i) {
            data += std::string(rng() % 9, 'x') + "\n";
        }
        if (rng() % 2) {
            data += "tail";
        }
        const std::size_t parts = rng() % 10 + 1;
        const auto chunks = split_lines(data, parts);
        std::string joined;
        for (std::size_t i = 0; i < chunks.size(); ++i) {
            CHECK(!chunks[i].empty());
            if (i + 1 < chunks.size()) {
                CHECK(chunks[i].back() == '\n');
            }
            joined += std::string(chunks[i]);
        }
        CHECK(chunks.size() <= parts);
        CHECK_EQ(joined, data);
    }
}

TEST_CASE("engines: candidate scanning counts every line") {
    using vex::exec::Engine;
    const std::string data = "{\"m\":\"a\"}\n{\"m\":\"hit\"}\r\n\n{\"m\":\"h\\u0069t\"}\n{\"m\":\"x\"}\n{\"m\":\"hit\"}";
    for (const char* q : {"SELECT COUNT(*) FROM 'x.jsonl' WHERE m = 'hit'",
                          "SELECT m FROM 'x.jsonl' WHERE m CONTAINS 'hi'",
                          "SELECT COUNT(*) FROM 'x.jsonl' WHERE _line CONTAINS 'x'"}) {
        vex::exec::ExecStats row;
        vex::exec::ExecStats vec;
        CHECK_EQ(vex::test::run_csv(q, data, Engine::Vector, 1, &vec),
                 vex::test::run_csv(q, data, Engine::Row, 1, &row));
        CHECK_EQ(vec.records, row.records);
        CHECK_EQ(vec.records, std::uint64_t{6});
    }
    CHECK_EQ(vex::test::run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE m = 'hit'", data, Engine::Vector),
             std::string("COUNT(*)\n3\n"));
}

TEST_CASE("engines: lines format and empty input") {
    using vex::exec::Engine;
    const std::string text = "GET /a 200\nPOST /b 500\n\nGET /c 404\r\nlast";
    for (const char* q : {"SELECT line FROM 'x.log' WHERE line =~ '[45]0[0-9]'",
                          "SELECT COUNT(*) FROM 'x.log' WHERE line CONTAINS 'GET'",
                          "SELECT line FROM 'x.log' ORDER BY line DESC LIMIT 2"}) {
        CHECK_EQ(vex::test::run_csv(q, text, Engine::Vector), vex::test::run_csv(q, text, Engine::Row));
        CHECK_EQ(vex::test::run_csv(q, "", Engine::Vector), vex::test::run_csv(q, "", Engine::Row));
    }
}
