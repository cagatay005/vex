#include "exec_helpers.hpp"
#include "test.hpp"

#include "vex/exec/schema.hpp"
#include "vex/scan/encoding.hpp"

#include <string>
#include <string_view>

using vex::exec::Engine;
using vex::test::run_csv;
using vex::test::run_stream_csv;

namespace {

constexpr std::string_view kBom = "\xEF\xBB\xBF";

const std::string kRecords = R"({"level":"ERROR","n":1}
{"level":"INFO","n":2}
{"level":"ERROR","n":3}
)";

} // namespace

TEST_CASE("encoding: only a complete UTF-8 BOM at the start is dropped") {
    using vex::scan::skip_utf8_bom;
    CHECK_EQ(skip_utf8_bom("\xEF\xBB\xBF" "abc"), std::string_view("abc"));
    CHECK_EQ(skip_utf8_bom(kBom), std::string_view());
    CHECK_EQ(skip_utf8_bom(""), std::string_view());
    CHECK_EQ(skip_utf8_bom("\xEF\xBB"), std::string_view("\xEF\xBB"));
    CHECK_EQ(skip_utf8_bom("a\xEF\xBB\xBF"), std::string_view("a\xEF\xBB\xBF"));
    // A second mark is data (U+FEFF), not another signature.
    CHECK_EQ(skip_utf8_bom("\xEF\xBB\xBF\xEF\xBB\xBF"), kBom);
}

TEST_CASE("encoding: a UTF-8 BOM does not cost the first record") {
    const std::string with_bom = std::string(kBom) + kRecords;
    for (const auto engine : {Engine::Row, Engine::Vector}) {
        for (const unsigned threads : {1u, 2u, 3u, 7u}) {
            for (const char* query : {"SELECT COUNT(*), SUM(n) FROM 'x.jsonl'",
                                      "SELECT n FROM 'x.jsonl' WHERE level = 'ERROR'",
                                      "SELECT n FROM 'x.jsonl' ORDER BY n DESC LIMIT 2",
                                      "SELECT _line FROM 'x.jsonl'",
                                      "SELECT line FROM 'x.log' WHERE line =~ '^\\{'"}) {
                vex::exec::ExecStats stats;
                CHECK_EQ(run_csv(query, with_bom, engine, threads, &stats),
                         run_csv(query, kRecords, engine, threads));
                CHECK_EQ(stats.malformed, std::uint64_t{0});
            }
            CHECK_EQ(run_stream_csv("SELECT n FROM 'x.jsonl'", with_bom, engine, threads),
                     std::string("n\n1\n2\n3\n"));
        }
        CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.jsonl'", kBom, engine),
                 std::string("COUNT(*)\n0\n"));
    }
}

TEST_CASE("encoding: a binary schema file may start with a UTF-8 BOM") {
    const auto schema = vex::exec::parse_schema(std::string(kBom) + "ts u64\ntemp f32\n");
    CHECK_EQ(schema.fields.size(), std::size_t{2});
    CHECK_EQ(schema.fields[0].name, std::string("ts"));
}

TEST_CASE("encoding: UTF-16 input is an error, not an empty result") {
    using namespace std::string_view_literals;
    const std::string le("\xFF\xFE{\0}\0\n\0"sv);
    const std::string be("\xFE\xFF\0{\0}\0\n"sv);
    for (const auto& data : {le, be}) {
        for (const auto engine : {Engine::Row, Engine::Vector}) {
            CHECK_THROWS(run_csv("SELECT COUNT(*) FROM 'x.jsonl'", data, engine, 2));
            CHECK_THROWS(run_csv("SELECT COUNT(*) FROM 'x.log'", data, engine));
            CHECK_THROWS(run_stream_csv("SELECT n FROM 'x.jsonl'", data, engine, 2));
        }
        CHECK_THROWS(vex::exec::parse_schema(data));
    }
    // One byte of a mark is not a mark.
    CHECK_EQ(run_csv("SELECT COUNT(*) FROM 'x.log'", "\xFF"), std::string("COUNT(*)\n1\n"));
}
