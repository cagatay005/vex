#include "test.hpp"

#include "vex/json/extract.hpp"
#include "vex/simd/newline.hpp"

#include <charconv>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace vex::json;

namespace {

struct Extracted {
    LineStatus status;
    std::vector<RawValue> values;
};

Extracted run(std::string_view line, const std::vector<std::vector<std::string>>& paths) {
    FieldSet fields(paths);
    Extractor extractor(fields);
    Extracted e;
    e.values.resize(fields.size());
    e.status = extractor.extract(line, e.values.data());
    return e;
}

std::string str(const RawValue& v) { return std::string(v.raw); }

} // namespace

TEST_CASE("json scan: AVX2 and scalar scanners agree") {
    if (vex::simd::detect_isa() != vex::simd::Isa::Avx2) {
        return;
    }
    std::mt19937 rng(3);
    const std::string alphabet = "abc \"\\{}[]:,xyz0123";
    for (int round = 0; round < 300; ++round) {
        std::string s(static_cast<std::size_t>(rng() % 200), 'a');
        for (auto& c : s) {
            c = rng() % 4 == 0 ? alphabet[rng() % alphabet.size()] : 'q';
        }
        const char* b = s.data();
        const char* e = s.data() + s.size();
        for (std::size_t off = 0; off <= s.size(); off += 7) {
            CHECK(scan::quote_or_backslash_avx2(b + off, e) ==
                  scan::quote_or_backslash_scalar(b + off, e));
            CHECK(scan::structural_avx2(b + off, e) == scan::structural_scalar(b + off, e));
        }
    }
}

TEST_CASE("json: extracts top-level fields of every type") {
    const auto e = run(R"({"s":"hi","n":-12.5e1,"t":true,"f":false,"z":null,"o":{"a":1},"a":[1,{"b":2}]})",
                       {{"s"}, {"n"}, {"t"}, {"f"}, {"z"}, {"o"}, {"a"}, {"missing"}});
    CHECK(e.status == LineStatus::Ok);
    CHECK(e.values[0].type == ValueType::String);
    CHECK_EQ(str(e.values[0]), std::string("hi"));
    CHECK(e.values[1].type == ValueType::Number);
    CHECK_EQ(str(e.values[1]), std::string("-12.5e1"));
    CHECK(e.values[2].type == ValueType::Bool);
    CHECK_EQ(str(e.values[3]), std::string("false"));
    CHECK(e.values[4].type == ValueType::Null);
    CHECK(e.values[5].type == ValueType::Object);
    CHECK_EQ(str(e.values[5]), std::string(R"({"a":1})"));
    CHECK(e.values[6].type == ValueType::Array);
    CHECK_EQ(str(e.values[6]), std::string(R"([1,{"b":2}])"));
    CHECK(e.values[7].type == ValueType::Missing);
}

TEST_CASE("json: nested paths and prefix paths") {
    const auto e = run(R"({"http":{"req":{"path":"/a","status":404},"ms":3},"x":1})",
                       {{"http", "req", "status"}, {"http", "ms"}, {"http", "req"}, {"http", "nope"}});
    CHECK(e.status == LineStatus::Ok);
    CHECK_EQ(str(e.values[0]), std::string("404"));
    CHECK_EQ(str(e.values[1]), std::string("3"));
    CHECK_EQ(str(e.values[2]), std::string(R"({"path":"/a","status":404})"));
    CHECK(e.values[3].type == ValueType::Missing);

    const auto not_object = run(R"({"http":"plain"})", {{"http", "req"}});
    CHECK(not_object.values[0].type == ValueType::Missing);
}

TEST_CASE("json: skips tricky strings and containers") {
    const std::string line =
        R"({"a":"brace } [ \" inside","b":{"c":"]}\\","d":[[],{}]},"e":[ "x\"]" ],"want":7})";
    const auto e = run(line, {{"want"}, {"a"}});
    CHECK(e.status == LineStatus::Ok);
    CHECK_EQ(str(e.values[0]), std::string("7"));
    CHECK(e.values[1].escaped);
    CHECK_EQ(str(e.values[1]), std::string(R"(brace } [ \" inside)"));
}

TEST_CASE("json: whitespace, escaped keys, duplicates") {
    const auto e = run(" { \"k\" :  1 , \"a\\u0062\" : \"v\" , \"k\" : 2 }\r", {{"k"}, {"ab"}});
    CHECK(e.status == LineStatus::Ok);
    CHECK_EQ(str(e.values[0]), std::string("1"));
    CHECK_EQ(str(e.values[1]), std::string("v"));
}

TEST_CASE("json: lazy stop ignores garbage after the last wanted field") {
    const auto e = run(R"({"level":"INFO","rest": this is not json)", {{"level"}});
    CHECK(e.status == LineStatus::Ok);
    CHECK_EQ(str(e.values[0]), std::string("INFO"));
}

TEST_CASE("json: malformed and empty lines") {
    CHECK(run("", {{"a"}}).status == LineStatus::Empty);
    CHECK(run("   \r", {{"a"}}).status == LineStatus::Empty);
    CHECK(run("[1,2]", {{"a"}}).status == LineStatus::Malformed);
    CHECK(run("plain text", {{"a"}}).status == LineStatus::Malformed);
    CHECK(run(R"({"a" 1})", {{"a"}}).status == LineStatus::Malformed);
    CHECK(run(R"({"b":"unterminated)", {{"a"}}).status == LineStatus::Malformed);
    CHECK(run(R"({"b":{"c":1)", {{"a"}}).status == LineStatus::Malformed);
    CHECK(run(R"({"b":tru})", {{"a"}}).status == LineStatus::Malformed);
    CHECK(run(R"({"b":1})", {{"a"}}).status == LineStatus::Ok);
    CHECK(run("{}", {{"a"}}).status == LineStatus::Ok);
}

TEST_CASE("json: scalar and AVX2 extraction agree") {
    const std::string line =
        R"({"ts":"2026-12-21T08:00:00Z","meta":{"tags":["a","b\"c"],"k":{"x":[{"y":"}"}]}},"level":"WARN","msg":"long message with \\ and \" quotes repeated many times to exceed thirty two bytes"})";
    const auto original = vex::simd::active_isa();
    vex::simd::set_active_isa(vex::simd::Isa::Scalar);
    const auto a = run(line, {{"level"}, {"msg"}, {"meta", "k"}});
    vex::simd::set_active_isa(original);
    const auto b = run(line, {{"level"}, {"msg"}, {"meta", "k"}});
    CHECK(a.status == LineStatus::Ok);
    CHECK(b.status == LineStatus::Ok);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK_EQ(str(a.values[i]), str(b.values[i]));
    }
    CHECK_EQ(str(b.values[0]), std::string("WARN"));
}

TEST_CASE("json: unescape") {
    std::string out;
    CHECK(unescape(R"(a\"b\\c\/d\n\t)", out));
    CHECK_EQ(out, std::string("a\"b\\c/d\n\t"));
    out.clear();
    CHECK(unescape(R"(\u00e7\u0131 \ud83d\ude00)", out));
    CHECK_EQ(out, std::string("\xc3\xa7\xc4\xb1 \xf0\x9f\x98\x80"));
    out.clear();
    CHECK(!unescape(R"(\x)", out));
    CHECK(!unescape(R"(\u12)", out));
    CHECK(!unescape(R"(\ud83d)", out));
    CHECK(!unescape("tail\\", out));
}

TEST_CASE("json: parse_number matches from_chars exactly") {
    const char* samples[] = {"0",      "-0",    "1",       "42",     "-17",        "3.25",
                             "0.1",    "123.456", "1e3",   "2.5E-3", "-1.5e+10",   "9007199254740993",
                             "12345678901234567890", "0.000000000000000000000001", "812.07"};
    for (const char* s : samples) {
        double fast = 0;
        double slow = 0;
        CHECK(parse_number(s, fast));
        std::from_chars(s, s + std::char_traits<char>::length(s), slow);
        CHECK_EQ(fast, slow);
    }
    std::mt19937_64 rng(11);
    for (int i = 0; i < 20000; ++i) {
        char buf[64];
        const int len = std::snprintf(buf, sizeof buf, "%llu.%0*llu",
                                      static_cast<unsigned long long>(rng() % 100000000),
                                      static_cast<int>(rng() % 8 + 1),
                                      static_cast<unsigned long long>(rng() % 10000000));
        double fast = 0;
        double slow = 0;
        CHECK(parse_number(std::string_view(buf, static_cast<std::size_t>(len)), fast));
        std::from_chars(buf, buf + len, slow);
        if (fast != slow) {
            CHECK_EQ(std::string(buf), std::string("exact"));
            break;
        }
    }
    double v;
    CHECK(!parse_number("", v));
    CHECK(!parse_number("-", v));
    CHECK(!parse_number("1.", v));
    CHECK(!parse_number("abc", v));
    CHECK(!parse_number("1x", v));
    CHECK(!parse_number("nan", v));
    CHECK(!parse_number("-inf", v));
    CHECK(!parse_number("infinity", v));
    CHECK(!parse_number("1e999", v));
    CHECK(!parse_number("1e", v));
    CHECK(!parse_number("+1", v));
    CHECK(!parse_number("12345678901234567890x", v));
    CHECK(parse_number("12345678901234567890e-5", v));
}

TEST_CASE("json: random mutations never read out of bounds") {
    // Run under -DVEX_SANITIZE=ON to make this meaningful.
    const std::string base =
        R"({"ts":"x","a":{"b":[1,2,{"c":"d\"e"}]},"level":"INFO","n":12.5,"msg":"hello \u00e7"})";
    const std::string alphabet = "\"\\{}[]:, abc0-.e";
    std::mt19937 rng(99);
    FieldSet fields({{"level"}, {"a", "b"}, {"n"}, {"msg"}, {"zz"}});
    Extractor extractor(fields);
    std::vector<RawValue> out(fields.size());
    for (int round = 0; round < 20000; ++round) {
        std::string s = base;
        const int edits = static_cast<int>(rng() % 4) + 1;
        for (int k = 0; k < edits; ++k) {
            const std::size_t at = rng() % s.size();
            switch (rng() % 3) {
            case 0:
                s[at] = alphabet[rng() % alphabet.size()];
                break;
            case 1:
                s.erase(at, 1);
                break;
            default:
                s.resize(at);
                break;
            }
            if (s.empty()) {
                break;
            }
        }
        // Copy into an exact-size heap buffer so ASan catches any overread.
        std::vector<char> exact(s.begin(), s.end());
        const auto status = extractor.extract(std::string_view(exact.data(), exact.size()), out.data());
        for (const auto& v : out) {
            if (v.type != ValueType::Missing) {
                CHECK(v.raw.data() >= exact.data());
                CHECK(v.raw.data() + v.raw.size() <= exact.data() + exact.size());
            }
        }
        (void)status;
    }
}
