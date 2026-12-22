// Integers beyond 2^53 (64-bit IDs, nanosecond timestamps) must stay exact:
// as doubles, distinct values would collapse into one group or compare equal.
#include "exec_helpers.hpp"
#include "temp_file.hpp"
#include "test.hpp"

#include "vex/io/mapped_file.hpp"
#include "vex/json/extract.hpp"

#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <random>
#include <string>

using namespace vex::exec;

namespace {

bool integer(std::string_view text, bool& negative, std::uint64_t& magnitude) {
    return vex::json::parse_integer(text, negative, magnitude);
}

// Values 2^53 + 1 and 2^53 round to the same double.
const char* kIds = R"({"id":9007199254740993,"v":1}
{"id":9007199254740992,"v":2}
{"id":18446744073709551615,"v":3}
{"id":-9007199254740993,"v":4}
{"id":"9007199254740993","v":5}
{"id":9007199254740993.0,"v":6}
{"id":18446744073709551616,"v":7}
)";

} // namespace

TEST_CASE("bigint: parse_integer reads integers exactly") {
    bool neg = false;
    std::uint64_t m = 0;
    CHECK(integer("18446744073709551615", neg, m));
    CHECK(!neg);
    CHECK_EQ(m, std::numeric_limits<std::uint64_t>::max());
    CHECK(integer("-9007199254740993", neg, m));
    CHECK(neg);
    CHECK_EQ(m, std::uint64_t{9007199254740993u});
    CHECK(integer("1.5e3", neg, m));
    CHECK_EQ(m, std::uint64_t{1500});
    CHECK(integer("2000e-1", neg, m));
    CHECK_EQ(m, std::uint64_t{200});
    CHECK(integer("9007199254740993.000", neg, m));
    CHECK_EQ(m, std::uint64_t{9007199254740993u});
    CHECK(integer("1e19", neg, m));
    CHECK_EQ(m, std::uint64_t{10000000000000000000u});
    CHECK(integer("0.000e5", neg, m));
    CHECK_EQ(m, std::uint64_t{0});
    CHECK(integer("0e999999999", neg, m));
    CHECK_EQ(m, std::uint64_t{0});
    CHECK(!integer("18446744073709551616", neg, m)); // 2^64
    CHECK(!integer("1e20", neg, m));
    CHECK(!integer("1.5", neg, m));
    CHECK(!integer("15e-1", neg, m));
    CHECK(!integer("1e999999999", neg, m));
    CHECK(!integer("", neg, m));
    CHECK(!integer("12x", neg, m));
    CHECK(!integer("+1", neg, m));
}

TEST_CASE("bigint: parse_num keeps wide integers and the invariant") {
    Num n;
    CHECK(parse_num("9007199254740993", n));
    CHECK_EQ(n.wide, std::uint64_t{9007199254740993u});
    CHECK(parse_num("9007199254740992", n));
    CHECK_EQ(n.wide, std::uint64_t{0}); // exact as a double
    CHECK(parse_num("1.5", n));
    CHECK_EQ(n.wide, std::uint64_t{0});
    // A computed double that is an integer beyond 2^53 gets `wide` too.
    CHECK_EQ(Num::of_double(9007199254740994.0).wide, std::uint64_t{9007199254740994u});
    CHECK_EQ(Num::of_double(1e30).wide, std::uint64_t{0});
    CHECK_EQ(format_num(Num::of_integer(true, 18446744073709551615u)),
             std::string("-18446744073709551615"));
    CHECK_EQ(format_num(Num::of_double(2.5)), std::string("2.5"));
}

#if defined(__SIZEOF_INT128__)
__extension__ typedef __int128 I128; // GCC/Clang extension, test reference only

TEST_CASE("bigint: compare_num matches exact 128-bit arithmetic") {
    // Reference: value * 4 as a 128-bit integer (every test value is a multiple
    // of 1/4, so the scaling is exact).
    struct Sample {
        Num n;
        I128 x4;
    };
    std::mt19937_64 rng(53);
    auto sample = [&]() -> Sample {
        const bool negative = rng() % 2 == 0;
        switch (rng() % 5) {
        case 0: { // wide integer
            std::uint64_t m = (std::uint64_t{1} << 53) + 1 + rng() % 1000;
            if (rng() % 2) {
                m = std::numeric_limits<std::uint64_t>::max() - rng() % 1000;
            } else if (rng() % 2) {
                m = rng() | (std::uint64_t{1} << 60);
            }
            const I128 v = static_cast<I128>(m);
            return {Num::of_integer(negative, m), (negative ? -v : v) * 4};
        }
        case 1: { // integer near 2^53 that a double holds exactly
            const std::uint64_t m = (std::uint64_t{1} << 53) - rng() % 1000;
            const I128 v = static_cast<I128>(m);
            return {Num::of_integer(negative, m), (negative ? -v : v) * 4};
        }
        case 2: { // small fraction
            const double d = static_cast<double>(static_cast<std::int64_t>(rng() % 4000) - 2000) / 4.0;
            return {Num::of_double(d), static_cast<I128>(d * 4.0)};
        }
        case 3: { // a double at or beyond 2^64
            const double d = std::ldexp(1.0 + static_cast<double>(rng() % 1024) / 1024.0,
                                        64 + static_cast<int>(rng() % 20));
            const I128 v = static_cast<I128>(d);
            return {Num::of_double(negative ? -d : d), (negative ? -v : v) * 4};
        }
        default: { // a computed double in the wide range
            const double d = std::ldexp(1.0 + static_cast<double>(rng() % 4096) / 4096.0,
                                        54 + static_cast<int>(rng() % 9));
            const I128 v = static_cast<I128>(d);
            return {Num::of_double(negative ? -d : d), (negative ? -v : v) * 4};
        }
        }
    };
    for (int i = 0; i < 200000; ++i) {
        const Sample a = sample();
        const Sample b = i % 7 == 0 ? a : sample();
        const int expected = a.x4 < b.x4 ? -1 : (a.x4 > b.x4 ? 1 : 0);
        const int got = compare_num(a.n, b.n);
        if (got != expected) {
            CHECK_EQ(format_num(a.n) + " vs " + format_num(b.n) + ": " + std::to_string(got),
                     std::string("expected ") + std::to_string(expected));
            return;
        }
        CHECK_EQ(a.n == b.n, expected == 0);
    }
}
#endif

TEST_CASE("bigint: grouping, filtering and output keep every digit") {
    for (const auto engine : {Engine::Row, Engine::Vector}) {
        for (const unsigned threads : {1u, 3u}) {
            CHECK_EQ(vex::test::run_csv("SELECT id, COUNT(*) AS n, SUM(v) FROM 'x.jsonl' GROUP BY id",
                                        kIds, engine, threads),
                     std::string("id,n,SUM(v)\n"
                                 "9007199254740993,2,7\n" // v=1 and 9007199254740993.0 (v=6)
                                 "9007199254740992,1,2\n"
                                 "18446744073709551615,1,3\n"
                                 "-9007199254740993,1,4\n"
                                 "9007199254740993,1,5\n" // a string is its own group
                                 "18446744073709551616,1,7\n"));
            CHECK_EQ(vex::test::run_csv("SELECT v FROM 'x.jsonl' WHERE id = 9007199254740993", kIds,
                                        engine, threads),
                     std::string("v\n1\n5\n6\n"));
            CHECK_EQ(vex::test::run_csv("SELECT v FROM 'x.jsonl' WHERE 9007199254740992 < id AND "
                                        "id <= 18446744073709551615",
                                        kIds, engine, threads),
                     std::string("v\n1\n3\n5\n6\n"));
            CHECK_EQ(vex::test::run_csv("SELECT v FROM 'x.jsonl' WHERE id > 18446744073709551615", kIds,
                                        engine, threads),
                     std::string("v\n7\n"));
            CHECK_EQ(vex::test::run_csv("SELECT v FROM 'x.jsonl' WHERE -id = -9007199254740993", kIds,
                                        engine, threads),
                     std::string("v\n1\n5\n6\n"));
            CHECK_EQ(vex::test::run_csv("SELECT MIN(id), MAX(id) FROM 'x.jsonl' WHERE v < 5", kIds,
                                        engine, threads),
                     std::string("MIN(id),MAX(id)\n-9007199254740993,18446744073709551615\n"));
            // The exact sum fits in 64 bits: every digit survives.
            CHECK_EQ(vex::test::run_csv("SELECT SUM(id) FROM 'x.jsonl' WHERE v = 3 OR v = 4", kIds,
                                        engine, threads),
                     std::string("SUM(id)\n18437736874454810622\n"));
            CHECK_EQ(vex::test::run_csv("SELECT id FROM 'x.jsonl' WHERE v <= 3 ORDER BY id DESC", kIds,
                                        engine, threads),
                     std::string("id\n18446744073709551615\n9007199254740993\n9007199254740992\n"));
            CHECK_EQ(vex::test::run_csv("SELECT v FROM 'x.jsonl' WHERE id =~ '^900719925474099[3]$'", kIds,
                                        engine, threads),
                     std::string("v\n1\n5\n6\n"));
        }
    }
}

TEST_CASE("bigint: json and table output print every digit") {
    ResultTable t;
    t.columns = {"id"};
    t.rows.push_back({Cell::from(Value::of_num(Num::of_integer(false, 18446744073709551615u)))});
    CHECK_EQ(render(t, OutputFormat::Jsonl), std::string("{\"id\":18446744073709551615}\n"));
    CHECK(render(t, OutputFormat::Table).find("18446744073709551615") != std::string::npos);
}

TEST_CASE("bigint: binary u64 and i64 fields are exact") {
    std::string bytes;
    auto put = [&](auto v) {
        char b[sizeof v];
        std::memcpy(b, &v, sizeof v);
        bytes.append(b, sizeof v);
    };
    put(std::numeric_limits<std::uint64_t>::max());
    put(std::numeric_limits<std::int64_t>::min());
    put(std::uint64_t{9007199254740993u});
    put(std::int64_t{-9007199254740993});
    vex::test::TempFile data(bytes);
    const std::string schema = data.path() + ".schema";
    std::ofstream(schema) << "u u64\ni i64\n";
    const auto plan = make_plan(vex::query::parse(
        "SELECT u, i, COUNT(*) FROM '" + data.path() + "' FORMAT binary GROUP BY u, i"));
    const auto file = vex::io::MappedFile::open(plan.source);
    for (const auto engine : {Engine::Row, Engine::Vector}) {
        ExecOptions options;
        options.engine = engine;
        ExecStats stats;
        CHECK_EQ(render(execute(plan, file.view(), options, stats), OutputFormat::Csv),
                 std::string("u,i,COUNT(*)\n"
                             "18446744073709551615,-9223372036854775808,1\n"
                             "9007199254740993,-9007199254740993,1\n"));
    }
    std::remove(schema.c_str());
}
