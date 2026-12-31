#include "exec_helpers.hpp"
#include "temp_file.hpp"
#include "test.hpp"

#include "vex/exec/schema.hpp"
#include "vex/io/mapped_file.hpp"
#include "vex/query/error.hpp"

#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <random>
#include <string>

using namespace vex::exec;

namespace {

std::string schema_error(std::string_view text) {
    try {
        (void)parse_schema(text);
    } catch (const SchemaError& e) {
        return e.what();
    }
    return "";
}

template <typename T>
void put(std::string& out, T v) {
    char bytes[sizeof v];
    std::memcpy(bytes, &v, sizeof v);
    out.append(bytes, sizeof v);
}

// id u32, kind u8, delta i16, value f64, padding 1  -> 16 bytes
const char* kSchema = "# test schema\nid u32\nkind u8\ndelta i16\nvalue f64\nskip 1\n";

std::string record(std::uint32_t id, std::uint8_t kind, std::int16_t delta, double value) {
    std::string r;
    put(r, id);
    put(r, kind);
    put(r, delta);
    put(r, value);
    r += '\0';
    return r;
}

struct BinaryFixture {
    vex::test::TempFile data;
    std::string schema_path;

    explicit BinaryFixture(const std::string& bytes) : data(bytes), schema_path(data.path() + ".schema") {
        std::ofstream(schema_path) << kSchema;
    }
    ~BinaryFixture() { std::remove(schema_path.c_str()); }

    std::string query(const std::string& tail) const {
        return "SELECT " + tail.substr(0, tail.find(" FROM")) + " FROM '" + data.path() + "' FORMAT binary" +
               tail.substr(tail.find(" FROM") + 5);
    }
};

std::string run_file(const std::string& query, Engine engine, unsigned threads, ExecStats* stats = nullptr) {
    const auto plan = make_plan(vex::query::parse(query));
    const auto file = vex::io::MappedFile::open(plan.source);
    ExecOptions options;
    options.engine = engine;
    options.threads = threads;
    options.min_bytes_per_thread = 0;
    ExecStats s;
    const auto table = execute(plan, file.view(), options, s);
    if (stats != nullptr) {
        *stats = s;
    }
    return render(table, OutputFormat::Csv);
}

} // namespace

TEST_CASE("schema: parsing, offsets and sizes") {
    const auto s = parse_schema(kSchema);
    CHECK_EQ(s.fields.size(), std::size_t{4});
    CHECK_EQ(s.record_size, std::size_t{16});
    CHECK_EQ(s.fields[2].offset, std::size_t{5});
    CHECK_EQ(s.fields[3].offset, std::size_t{7});
    CHECK_EQ(parse_schema("a u8\nrecord 32\n").record_size, std::size_t{32});
    CHECK(schema_error("a u8\nb u128\n").find("line 2: unknown type 'u128'") != std::string::npos);
    CHECK(schema_error("a u8\na u16\n").find("duplicate field 'a'") != std::string::npos);
    CHECK(schema_error("record 1\na u32\n").find("smaller than the fields") != std::string::npos);
    CHECK(schema_error("# only comments\n").find("no fields") != std::string::npos);
    CHECK(schema_error("1x u8\n").find("invalid field name") != std::string::npos);
    CHECK(schema_error("a u8 extra\n").find("unexpected 'extra'") != std::string::npos);
    CHECK(schema_error("skip 0\na u8\n").find("invalid skip size") != std::string::npos);
}

TEST_CASE("binary: reads every integer and float type little-endian") {
    const auto s = parse_schema("a u8\nb i8\nc u16\nd i16\ne u32\nf i32\ng u64\nh i64\ni f32\nj f64\n");
    std::string r;
    put<std::uint8_t>(r, 250);
    put<std::int8_t>(r, -5);
    put<std::uint16_t>(r, 65000);
    put<std::int16_t>(r, -32000);
    put<std::uint32_t>(r, 4000000000u);
    put<std::int32_t>(r, -2000000000);
    put<std::uint64_t>(r, 9007199254740992ULL);
    put<std::int64_t>(r, -123456789012LL);
    put<float>(r, 1.5f);
    put<double>(r, -0.25);
    const double expected[] = {250, -5, 65000, -32000, 4000000000.0, -2000000000.0,
                               9007199254740992.0, -123456789012.0, 1.5, -0.25};
    for (std::size_t i = 0; i < 10; ++i) {
        CHECK_EQ(read_field(r.data(), s.fields[i]), expected[i]);
    }
    std::string nan_record;
    put<std::uint32_t>(nan_record, 1);
    put<std::uint8_t>(nan_record, 0);
    put<std::int16_t>(nan_record, 0);
    put<double>(nan_record, std::numeric_limits<double>::quiet_NaN());
    nan_record += '\0';
    CHECK(binary_value(nan_record.data(), parse_schema(kSchema).fields[3]).type == Type::Null);
}

TEST_CASE("binary: queries, partial record and engines agree") {
    std::string bytes;
    std::mt19937 rng(8);
    for (std::uint32_t i = 0; i < 5000; ++i) {
        const double v = (rng() % 7 == 0) ? std::numeric_limits<double>::quiet_NaN()
                                          : static_cast<double>(rng() % 100000) / 7.0;
        bytes += record(i, static_cast<std::uint8_t>(rng() % 4), static_cast<std::int16_t>(rng() % 200) - 100, v);
    }
    bytes += "xyz"; // trailing partial record
    BinaryFixture fx(bytes);

    ExecStats stats;
    const auto count = run_file(fx.query("COUNT(*), COUNT(value), MIN(delta), MAX(id) FROM"), Engine::Row, 1, &stats);
    CHECK_EQ(stats.records, std::uint64_t{5000});
    CHECK_EQ(stats.malformed, std::uint64_t{1});
    CHECK(count.find("5000,") != std::string::npos);
    CHECK(count.find(",4999\n") != std::string::npos);

    const char* queries[] = {
        "kind, COUNT(*), AVG(value), SUM(delta) FROM GROUP BY kind ORDER BY kind",
        "id, value FROM WHERE value > 9000 AND delta < 0 ORDER BY value DESC, id LIMIT 7",
        "COUNT(*) FROM WHERE value IS NULL OR NOT (kind = 2)",
        "* FROM WHERE id >= 4990",
        "id FROM WHERE delta = -100 LIMIT 3",
    };
    for (const char* q : queries) {
        const std::string query = fx.query(q);
        const std::string base = run_file(query, Engine::Row, 1);
        CHECK(!base.empty());
        for (const unsigned threads : {1u, 3u}) {
            for (const Engine engine : {Engine::Row, Engine::Vector}) {
                const std::string got = run_file(query, engine, threads);
                if (got != base) {
                    CHECK_EQ(query + " threads=" + std::to_string(threads), std::string("differs"));
                    CHECK_EQ(got, base);
                }
            }
        }
    }
    CHECK_EQ(run_file(fx.query("* FROM WHERE id = 3"), Engine::Vector, 1).substr(0, 21),
             std::string("id,kind,delta,value\n3"));
}

TEST_CASE("binary: planner errors") {
    BinaryFixture fx(record(1, 1, 1, 1.0));
    auto offset_of = [](const std::string& q) -> std::size_t {
        try {
            (void)make_plan(vex::query::parse(q));
        } catch (const vex::query::QueryError& e) {
            return e.offset();
        }
        return static_cast<std::size_t>(-1);
    };
    CHECK_EQ(offset_of(fx.query("nope FROM")), std::size_t{7});
    CHECK_EQ(offset_of(fx.query("_line FROM")), std::size_t{7});
    CHECK(offset_of("SELECT a FROM '" + vex::test::temp_dir() + "/vex_no_such_file.bin'") == 0);
}

TEST_CASE("binary: data that begins like a byte order mark is left alone") {
    for (const std::string& bytes : {std::string("\xEF\xBB\xBF\x01"), std::string("\xFF\xFE\x02\x03")}) {
        vex::test::TempFile data(bytes);
        vex::test::TempFile schema("a u16\n");
        const std::string query = "SELECT COUNT(*), MAX(a) FROM '" + data.path() +
                                  "' FORMAT binary SCHEMA '" + schema.path() + "'";
        const std::string max = bytes[0] == '\xEF' ? "48111" : "65279";
        for (const auto engine : {Engine::Row, Engine::Vector}) {
            CHECK_EQ(run_file(query, engine, 1), "COUNT(*),MAX(a)\n2," + max + "\n");
        }
    }
}
