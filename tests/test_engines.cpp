// Differential tests: the vectorized (and, later, parallel) engines must produce
// exactly what the row-at-a-time reference engine produces.
#include "exec_helpers.hpp"
#include "test.hpp"

#include <chrono>
#include <random>
#include <stdexcept>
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
            switch (rng() % 7) {
            case 0:
                field("a", "null");
                break;
            case 6: { // integers that doubles cannot tell apart
                const char* big[] = {"9007199254740993", "9007199254740992", "-9007199254740993",
                                     "18446744073709551615", "18446744073709551616",
                                     "9007199254740993.0", "\"9007199254740993\""};
                field("a", big[rng() % 7]);
                break;
            }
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
    case 3: {
        // 2^53 is exact as a double; the others are not, or only just.
        const char* lits[] = {"TRUE", "TRUE", "TRUE", "9007199254740992", "9007199254740993",
                              "18446744073709551615"};
        return lits[rng() % 6];
    }
    default:
        return fields[rng() % 5];
    }
}

std::string random_condition(std::mt19937& rng, int depth) {
    if (rng() % 12 == 0) {
        const char* calls[] = {"lower(s) =~ 'err'", "upper(s) = 'ALPHA'", "length(s) > 5",
                               "substr(s, -5) IN ('imeout', 'reset', 'eset')", "lower(a) = 'true'",
                               "substr(_line, 3, 1) BETWEEN 'a' AND 'b'"};
        return calls[rng() % 6];
    }
    const int pick = static_cast<int>(rng() % (depth > 2 ? 8 : 12));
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
    case 6: {
        std::string list = random_operand(rng);
        for (unsigned i = rng() % 5; i > 0; --i) {
            list += ", " + (rng() % 9 == 0 ? std::string("NULL") : random_operand(rng));
        }
        return random_operand(rng) + (rng() % 3 == 0 ? " NOT IN (" : " IN (") + list + ")";
    }
    case 7:
        return std::string(fields[rng() % 5]) + (rng() % 3 == 0 ? " * 1" : "") +
               (rng() % 3 == 0 ? " NOT BETWEEN " : " BETWEEN ") + random_operand(rng) + " AND " +
               random_operand(rng);
    case 8:
        return "(" + random_condition(rng, depth + 1) + " AND " + random_condition(rng, depth + 1) + ")";
    case 9:
        return "(" + random_condition(rng, depth + 1) + " OR " + random_condition(rng, depth + 1) + ")";
    case 10:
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
    switch (rng() % 8) {
    case 7:
        return "SELECT lower(s), substr(s, 2, 3) AS p, length(a) FROM 'd.jsonl'" + where +
               " ORDER BY upper(s) DESC, p, a LIMIT 15 OFFSET " + std::to_string(rng() % 30);
    case 4:
        return "SELECT s, COUNT(DISTINCT a) AS d, COUNT(DISTINCT n.x), COUNT(DISTINCT b * 0) "
               "FROM 'd.jsonl'" + where + " GROUP BY s HAVING d > " + std::to_string(rng() % 9) +
               " OR COUNT(*) < 20 OR s IS NULL ORDER BY s";
    case 5: {
        const char* tails[] = {"", " ORDER BY a, s DESC", " ORDER BY s, a LIMIT 7", " LIMIT 9"};
        return "SELECT DISTINCT a, s, n.x > 2 AS big FROM 'd.jsonl'" + where + tails[rng() % 4];
    }
    case 6:
        return "SELECT DISTINCT COUNT(DISTINCT s), MIN(b) > 5 FROM 'd.jsonl'" + where +
               " GROUP BY a" + (rng() % 2 ? "" : " ORDER BY 1 DESC, 2 LIMIT 4");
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

TEST_CASE("engines: streamed rows equal the collected result") {
    using vex::exec::Engine;
    std::mt19937 rng(9091);
    for (int dataset = 0; dataset < 3; ++dataset) {
        const std::string data = make_random_jsonl(rng, 2000 + dataset * 1100);
        for (int q = 0; q < 120; ++q) {
            std::string query = "SELECT a, b + 1 AS c, s, _line FROM 'd.jsonl'";
            if (rng() % 6 != 0) {
                query += " WHERE " + random_condition(rng, 0);
            }
            if (rng() % 2 == 0) {
                query += " LIMIT " + std::to_string(rng() % 60);
            }
            vex::exec::ExecStats base_stats;
            const std::string base = vex::test::run_csv(query, data, Engine::Row, 1, &base_stats);
            for (const unsigned threads : {1u, 2u, 3u, 7u}) {
                for (const Engine engine : {Engine::Row, Engine::Vector}) {
                    vex::exec::ExecStats stats;
                    const std::string got =
                        vex::test::run_stream_csv(query, data, engine, threads, &stats);
                    const bool full_scan = query.find("LIMIT") == std::string::npos;
                    if (got != base || (full_scan && (stats.matched != base_stats.matched ||
                                                      stats.records != base_stats.records))) {
                        CHECK_EQ(query + " threads=" + std::to_string(threads),
                                 std::string("(stream differs from execute)"));
                        CHECK_EQ(got, base);
                        return;
                    }
                }
            }
        }
    }
}

TEST_CASE("engines: streaming stops when the sink says so or throws") {
    using vex::exec::Engine;
    std::string data;
    for (int i = 0; i < 20000; ++i) {
        data += "{\"i\":" + std::to_string(i) + "}\n";
    }
    const auto plan = vex::exec::make_plan(vex::query::parse("SELECT i FROM 'd.jsonl'"));
    for (const unsigned threads : {1u, 4u}) {
        vex::exec::ExecOptions options;
        options.threads = threads;
        options.min_bytes_per_thread = 0;
        vex::exec::ExecStats stats;
        int seen = 0;
        vex::exec::execute_stream(plan, data, options, stats, [&](std::vector<vex::exec::Cell>&& row) {
            CHECK_EQ(row[0].number, static_cast<double>(seen)); // input order
            return ++seen < 1234;
        });
        CHECK_EQ(seen, 1234);

        seen = 0;
        CHECK_THROWS(vex::exec::execute_stream(plan, data, options, stats,
                                               [&](std::vector<vex::exec::Cell>&&) -> bool {
                                                   if (++seen == 5000) {
                                                       throw std::runtime_error("disk full");
                                                   }
                                                   return true;
                                               }));
        CHECK_EQ(seen, 5000);
    }
}

TEST_CASE("engines: ORDER BY with LIMIT equals sorting everything") {
    // The row engine sorts every row; the vector engine and the chunk merge keep only
    // the best ones. Few distinct keys make many ties, which input order decides.
    using vex::exec::Engine;
    std::mt19937 rng(31337);
    const std::string data = make_random_jsonl(rng, 9000);
    const char* orders[] = {"a", "a DESC", "s, a DESC", "b", "n.x DESC, s", "missing", "a * 0",
                            "s DESC, b, a", "_line DESC"};
    for (const char* order : orders) {
        for (const int limit : {0, 1, 2, 10, 700, 3000, 100000}) {
            for (const char* where : {"", " WHERE b > 300"}) {
                const std::string query = std::string("SELECT _line, a FROM 'd.jsonl'") + where +
                                          " ORDER BY " + order + " LIMIT " + std::to_string(limit);
                const std::string base = vex::test::run_csv(query, data, Engine::Row, 1);
                for (const unsigned threads : {1u, 3u}) {
                    if (vex::test::run_csv(query, data, Engine::Vector, threads) != base) {
                        CHECK_EQ(query, std::string("(differs from sorting everything)"));
                    }
                }
            }
        }
    }
    // Every group is its own row: the cut also applies to aggregate results.
    std::string many;
    for (int i = 0; i < 5000; ++i) {
        many += "{\"k\":" + std::to_string(i * 7919 % 5000) + "}\n";
    }
    CHECK_EQ(vex::test::run_csv("SELECT k, COUNT(*) FROM 'd.jsonl' GROUP BY k ORDER BY k DESC LIMIT 2",
                                many, Engine::Vector, 2),
             std::string("k,COUNT(*)\n4999,1\n4998,1\n"));
    CHECK_EQ(vex::test::run_csv("SELECT k FROM 'd.jsonl' GROUP BY k ORDER BY COUNT(*) LIMIT 3", many,
                                Engine::Vector, 1),
             std::string("k\n0\n2919\n838\n"));
}

TEST_CASE("engines: ORDER BY with LIMIT keeps few rows in memory") {
    std::string data;
    for (int i = 0; i < 50000; ++i) {
        data += "{\"i\":" + std::to_string(i) + "}\n"; // ascending: DESC never rejects early
    }
    const auto plan = vex::exec::make_plan(
        vex::query::parse("SELECT i FROM 'd.jsonl' ORDER BY i DESC LIMIT 5"));
    vex::exec::Partial partial;
    vex::exec::scan_vector(plan, data, partial);
    CHECK(partial.rows.size() < 2000);
    CHECK_EQ(partial.stats.matched, std::uint64_t{50000});
}

TEST_CASE("engines: IN and BETWEEN equal their long forms") {
    using vex::exec::Engine;
    std::mt19937 rng(2024);
    const std::string data = make_random_jsonl(rng, 1200);
    for (int round = 0; round < 400; ++round) {
        const std::string value = random_operand(rng);
        std::vector<std::string> items;
        for (unsigned i = rng() % 6 + 1; i > 0; --i) {
            items.push_back(rng() % 8 == 0 ? "NULL" : random_operand(rng));
        }
        std::string list;
        std::string chain;
        for (const auto& item : items) {
            list += (list.empty() ? "" : ", ") + item;
            chain += (chain.empty() ? "" : " OR ") + value + " = " + item;
        }
        const std::string lo = random_operand(rng);
        const std::string hi = random_operand(rng);
        const std::string pairs[][2] = {
            {value + " IN (" + list + ")", chain},
            {value + " NOT IN (" + list + ")", "NOT (" + chain + ")"},
            {value + " BETWEEN " + lo + " AND " + hi,
             value + " >= " + lo + " AND " + value + " <= " + hi},
            {value + " NOT BETWEEN " + lo + " AND " + hi,
             "NOT (" + value + " >= " + lo + " AND " + value + " <= " + hi + ")"}};
        for (const auto& pair : pairs) {
            for (const Engine engine : {Engine::Row, Engine::Vector}) {
                // Selecting the condition itself also tells FALSE from NULL.
                const std::string got = vex::test::run_csv(
                    "SELECT (" + pair[0] + ") AS c FROM 'd.jsonl' WHERE (" + pair[0] + ") OR b > 500",
                    data, engine);
                const std::string want = vex::test::run_csv(
                    "SELECT (" + pair[1] + ") AS c FROM 'd.jsonl' WHERE (" + pair[1] + ") OR b > 500",
                    data, Engine::Row);
                if (got != want) {
                    CHECK_EQ(pair[0], std::string("(differs from ") + pair[1] + ")");
                    return;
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

TEST_CASE("engines: candidate scanning stays linear with many escaped lines") {
    // A rare literal plus many lines containing '\\' used to re-search the
    // literal from every escaped line to the end of the data: quadratic time.
    // 100k escaped lines (~4 MB) took tens of seconds; linear scanning takes
    // milliseconds, so a generous bound still catches the regression.
    using vex::exec::Engine;
    std::string data;
    for (int i = 0; i < 100000; ++i) {
        data += "{\"level\":\"INFO\",\"msg\":\"a\\tb\"}\n";
    }
    data += "{\"level\":\"FATAL\",\"msg\":\"x\"}\n";
    data += "{\"level\":\"F\\u0041TAL\",\"msg\":\"y\"}\n";
    const auto start = std::chrono::steady_clock::now();
    vex::exec::ExecStats stats;
    CHECK_EQ(vex::test::run_csv("SELECT COUNT(*) FROM 'x.jsonl' WHERE level = 'FATAL'", data,
                                Engine::Vector, 1, &stats),
             std::string("COUNT(*)\n2\n"));
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    CHECK(seconds < 5.0);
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

TEST_CASE("engines: a long OR chain gives the same answer as a range") {
    using vex::exec::Engine;
    std::string data;
    for (int i = 0; i < 3000; ++i) {
        data += "{\"a\":" + std::to_string(i % 700) +
                ",\"even\":" + (i % 700 % 2 == 0 ? "true" : "false") + "}\n";
    }
    std::string chain;
    for (int i = 0; i < 4000; i += 2) { // even numbers only
        chain += (i > 0 ? " OR " : "") + std::string("a = ") + std::to_string(i);
    }
    for (const auto engine : {Engine::Row, Engine::Vector}) {
        CHECK_EQ(vex::test::run_csv("SELECT COUNT(*) FROM 'd.jsonl' WHERE " + chain, data, engine, 2),
                 vex::test::run_csv("SELECT COUNT(*) FROM 'd.jsonl' WHERE even", data, engine, 1));
    }
}
