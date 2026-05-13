#include "test.hpp"

#include "vex/scan/lines.hpp"

#include <string>
#include <vector>

using vex::scan::count_lines;
using vex::scan::LineReader;

namespace {

std::vector<std::string> read_all(std::string_view text) {
    std::vector<std::string> lines;
    LineReader reader(text);
    std::string_view line;
    while (reader.next(line)) {
        lines.emplace_back(line);
    }
    return lines;
}

} // namespace

TEST_CASE("lines: count_lines edge cases") {
    CHECK_EQ(count_lines(""), std::size_t{0});
    CHECK_EQ(count_lines("a"), std::size_t{1});
    CHECK_EQ(count_lines("a\n"), std::size_t{1});
    CHECK_EQ(count_lines("a\nb"), std::size_t{2});
    CHECK_EQ(count_lines("\n\n\n"), std::size_t{3});
}

TEST_CASE("lines: reader splits and strips CRLF") {
    const auto lines = read_all("first\r\nsecond\n\nlast");
    CHECK_EQ(lines.size(), std::size_t{4});
    CHECK_EQ(lines[0], std::string("first"));
    CHECK_EQ(lines[1], std::string("second"));
    CHECK_EQ(lines[2], std::string(""));
    CHECK_EQ(lines[3], std::string("last"));
}

TEST_CASE("lines: reader agrees with count_lines on long input") {
    std::string text;
    for (int i = 0; i < 5000; ++i) {
        text += std::string(static_cast<std::size_t>(i % 97), 'x');
        text += (i % 3 == 0) ? "\r\n" : "\n";
    }
    text += "tail";
    const auto lines = read_all(text);
    CHECK_EQ(lines.size(), count_lines(text));
    CHECK_EQ(lines.back(), std::string("tail"));
    CHECK_EQ(lines[96].size(), std::size_t{96});
}

TEST_CASE("lines: lone carriage return line becomes empty") {
    const auto lines = read_all("\r\n");
    CHECK_EQ(lines.size(), std::size_t{1});
    CHECK_EQ(lines[0], std::string(""));
}
