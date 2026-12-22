#include "test.hpp"

#include "vex/exec/output.hpp"
#include "vex/util/platform.hpp"

#include <cstdio>
#include <string>

using namespace vex::exec;

namespace {

Cell num(double v) {
    Cell c;
    c.type = Type::Number;
    c.number = v;
    return c;
}

Cell str(std::string s) {
    Cell c;
    c.type = Type::String;
    c.text = std::move(s);
    return c;
}

ResultTable sample() {
    ResultTable t;
    t.columns = {"name", "value"};
    t.rows.push_back({str("çağ"), num(1.5)});
    t.rows.push_back({str("a,\"b\"\nc"), num(12345678)});
    t.rows.push_back({Cell{}, num(1.0 / 3.0)});
    return t;
}

} // namespace

TEST_CASE("output: csv quoting and full precision") {
    CHECK_EQ(render(sample(), OutputFormat::Csv),
             std::string("name,value\nçağ,1.5\n\"a,\"\"b\"\"\nc\",12345678\n,0.3333333333333333\n"));
}

TEST_CASE("output: json escaping and nulls") {
    CHECK_EQ(render(sample(), OutputFormat::Jsonl),
             std::string("{\"name\":\"çağ\",\"value\":1.5}\n"
                         "{\"name\":\"a,\\\"b\\\"\\nc\",\"value\":12345678}\n"
                         "{\"name\":null,\"value\":0.3333333333333333}\n"));
    CHECK_EQ(render(ResultTable{{"x"}, {}}, OutputFormat::Json), std::string("[]\n"));
}

TEST_CASE("output: ResultWriter writes exactly what render produces") {
    for (const auto format : {OutputFormat::Table, OutputFormat::Csv, OutputFormat::Json,
                              OutputFormat::Jsonl}) {
        for (int copies : {0, 1, 5000}) { // 5000 rows cross the internal flush size
            ResultTable t;
            t.columns = sample().columns;
            for (int i = 0; i < copies; ++i) {
                for (auto& row : sample().rows) {
                    t.rows.push_back(row);
                }
            }
            std::FILE* f = std::tmpfile();
            CHECK(f != nullptr);
            if (f == nullptr) {
                return;
            }
            write_result(t, format, f);
            std::string got(static_cast<std::size_t>(std::ftell(f)), '\0');
            std::rewind(f);
            CHECK_EQ(std::fread(got.data(), 1, got.size(), f), got.size());
            std::fclose(f);
            CHECK_EQ(got, render(t, format));
        }
    }
}

#if !VEX_WINDOWS
TEST_CASE("output: a failed write throws instead of passing silently") {
    std::FILE* full = std::fopen("/dev/full", "w");
    if (full == nullptr) {
        return; // no /dev/full on this system
    }
    for (const auto format : {OutputFormat::Table, OutputFormat::Csv, OutputFormat::Jsonl}) {
        CHECK_THROWS(write_result(sample(), format, full));
        std::clearerr(full);
    }
    std::fclose(full);
}
#endif

TEST_CASE("output: table aligns by display width") {
    CHECK_EQ(render(sample(), OutputFormat::Table),
             std::string("name        value\n"
                         "-------  --------\n"
                         "çağ           1.5\n"
                         "a,\"b\" c  12345678\n"
                         "NULL     0.333333\n"
                         "(3 rows)\n"));
}

TEST_CASE("output: display width counts code points") {
    CHECK_EQ(display_width("abc"), std::size_t{3});
    CHECK_EQ(display_width("çağrı"), std::size_t{5});
    CHECK_EQ(display_width(""), std::size_t{0});
}

TEST_CASE("value: formatting and comparisons") {
    CHECK_EQ(format_number(3), std::string("3"));
    CHECK_EQ(format_number(-0.5), std::string("-0.5"));
    CHECK_EQ(format_number(0.1 + 0.2), std::string("0.30000000000000004"));
    CHECK_EQ(format_number_display(0.1 + 0.2), std::string("0.3"));
    CHECK_EQ(format_number_display(-0.0000001), std::string("-1e-07"));
    int order = 0;
    CHECK(compare(Value::of_string("10"), Value::of_number(9), order) && order > 0);
    CHECK(compare(Value::of_string("10"), Value::of_string("9"), order) && order < 0);
    CHECK(!compare(Value::of_string("abc"), Value::of_number(1), order));
    CHECK(!compare(Value::of_bool(true), Value::of_number(1), order));
    CHECK(!compare(Value::null(), Value::null(), order));
    CHECK(sort_compare(Value::of_number(5), Value::of_string("a")) < 0);
    CHECK(sort_compare(Value::null(), Value::of_string("z")) > 0);
}
