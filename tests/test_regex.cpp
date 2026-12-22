#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized" // false positive inside std::regex
#endif
#include "test.hpp"

#include "vex/regex/internal.hpp"
#include "vex/regex/regex.hpp"
#include "vex/simd/memmem.hpp"
#include "vex/simd/newline.hpp"

#include <random>
#include <regex>
#include <string>
#include <vector>

using vex::regex::CompileOptions;
using vex::regex::Regex;
using vex::regex::RegexError;

namespace {

// Checks every engine against the expected answer.
void expect(const std::string& pattern, const std::string& text, bool expected) {
    const Regex re = Regex::compile(pattern);
    const bool nfa = re.search_nfa(text);
    const bool any = re.search(text);
    if (nfa != expected || any != expected || (re.has_dfa() && re.search_dfa(text) != expected) ||
        (re.has_jit() && re.search_jit(text) != expected)) {
        CHECK_EQ(pattern + " on '" + text + "'", std::string(expected ? "match" : "no match"));
    }
}

std::size_t error_at(const std::string& pattern) {
    try {
        (void)Regex::compile(pattern);
    } catch (const RegexError& e) {
        return e.offset();
    }
    return static_cast<std::size_t>(-1);
}

// Random pattern over {a,b,c} built from the constructs both engines share.
std::string random_pattern(std::mt19937& rng, int depth) {
    const int pick = static_cast<int>(rng() % (depth > 2 ? 4 : 11));
    switch (pick) {
    case 0:
    case 1:
    case 2:
        return std::string(1, "abc"[rng() % 3]);
    case 3:
        return ".";
    case 4:
        return random_pattern(rng, depth + 1) + random_pattern(rng, depth + 1);
    case 5:
        return "(" + random_pattern(rng, depth + 1) + "|" + random_pattern(rng, depth + 1) + ")";
    case 6:
        return "(" + random_pattern(rng, depth + 1) + ")*";
    case 7:
        return "(?:" + random_pattern(rng, depth + 1) + ")+";
    case 8:
        return "(?:" + random_pattern(rng, depth + 1) + ")?";
    case 9:
        return rng() % 2 ? "[ab]" : "[^a]";
    default:
        return "(" + random_pattern(rng, depth + 1) + "){1,2}";
    }
}

} // namespace

TEST_CASE("regex: literals, classes and escapes") {
    expect("ERR_[0-9]+", "x ERR_502 y", true);
    expect("ERR_[0-9]+", "ERR_x", false);
    expect("a.c", "abc", true);
    expect("a\\.c", "abc", false);
    expect("a\\.c", "a.c", true);
    expect("\\d{3}-\\d{4}", "call 555-1234", true);
    expect("\\w+@\\w+\\.com", "mail bob@site.com now", true);
    expect("\\s", "nospace", false);
    expect("[^0-9a-z]", "abc123", false);
    expect("[^0-9a-z]", "abc-123", true);
    expect("[]x]", "]", true);
    expect("[a-]", "-", true);
    expect("\\x41", "A", true);
    expect("x{2,3}", "xx", true);
    expect("x{2,3}", "x x", false);
    expect("a{0}b", "b", true);
    expect("{", "a{b", true);
    expect("a{,2}", "a{,2}", true);
    expect("", "anything", true);
    expect("", "", true);
    expect("a|", "zzz", true);
    expect("(a|b)*c", "ababc", true);
    expect("(a*)*b", "aaaa", false);
    expect("(a*)*b", "aaab", true);
}

TEST_CASE("regex: anchors") {
    expect("^GET ", "GET /index", true);
    expect("^GET ", "xGET /index", false);
    expect("500$", "status 500", true);
    expect("500$", "500 status", false);
    expect("^abc$", "abc", true);
    expect("^abc$", "abcd", false);
    expect("^$", "", true);
    expect("^$", "x", false);
    expect("^a|b$", "ax", true);
    expect("^a|b$", "xb", true);
    expect("^a|b$", "xa b x", false);
    CHECK(error_at("a^b") == 1);
    CHECK(error_at("a$b") == 1);
    CHECK(error_at("(^a)") == 1);
}

TEST_CASE("regex: UTF-8 aware dot and classes") {
    expect("^.$", "ç", true);    // one code point, two bytes
    expect("^..$", "ç", false);
    expect("^.{3}$", "ağı", true);
    expect("^[çğ]+$", "ğçğ", true);
    expect("^[çğ]+$", "ğcğ", false);
    expect("^[^ç]$", "ğ", true);
    expect("^[^ç]$", "ç", false);
    expect("^[^ç]$", "c", true);
    expect("^ş+$", "şşş", true);
    expect("^[^a]$", "😀", true);  // four-byte sequence is one unit
    expect("İstanbul", "Hello İstanbul", true);
    expect("^\\w+$", "çay", false); // \w is ASCII only
    expect("^\\W$", "ç", true);
}

TEST_CASE("regex: case-insensitive flag") {
    expect("(?i)error", "An ERROR here", true);
    expect("(?i)[a-c]x", "BX", true);
    expect("(?i)[^a]", "A", false);
    expect("error", "ERROR", false);
}

TEST_CASE("regex: syntax errors carry offsets") {
    CHECK_EQ(error_at("(abc"), std::size_t{0});
    CHECK_EQ(error_at("abc)"), std::size_t{3});
    CHECK_EQ(error_at("[abc"), std::size_t{0});
    CHECK_EQ(error_at("*a"), std::size_t{0});
    CHECK_EQ(error_at("a**"), std::size_t{2});
    CHECK_EQ(error_at("a{5,2}"), std::size_t{1});
    CHECK_EQ(error_at("\\b"), std::size_t{0});
    CHECK_EQ(error_at("(?=x)"), std::size_t{1});
    CHECK_EQ(error_at("[z-a]"), std::size_t{4});
    CHECK_EQ(error_at("x{1001}"), std::size_t{1});
    CHECK_EQ(error_at("abc\\"), std::size_t{3});
    CHECK_EQ(error_at("[ç-ğ]"), std::size_t{3});
}

TEST_CASE("regex: required literal and engine choice") {
    CHECK_EQ(Regex::compile("ERR_[0-9]+").prefilter(), std::string("ERR_"));
    CHECK_EQ(Regex::compile("[a-z]+timeout(x|y)").prefilter(), std::string("timeout"));
    CHECK_EQ(Regex::compile("ab+cd").prefilter(), std::string("ab"));
    CHECK_EQ(Regex::compile("(?:abc){2}x").prefilter(), std::string("abcabcx"));
    CHECK_EQ(Regex::compile("a|b").prefilter(), std::string(""));
    CHECK_EQ(Regex::compile("(?i)abc").prefilter(), std::string(""));
    CHECK(Regex::compile("hello").describe().find("literal") != std::string::npos);
    CHECK(Regex::compile("ERR_[0-9]+").has_dfa());
    CompileOptions tiny;
    tiny.max_dfa_states = 3;
    const Regex big = Regex::compile("(a|b)*a(a|b)(a|b)(a|b)", tiny);
    CHECK(!big.has_dfa());
    CHECK(big.search("bbbabbb"));
    CHECK(!big.search("bbbbaaa"));
}

TEST_CASE("regex: differential fuzz against std::regex") {
    std::mt19937 rng(2026);
    int checked = 0;
    for (int round = 0; round < 1500; ++round) {
        std::string pattern = random_pattern(rng, 0);
        if (rng() % 5 == 0) {
            pattern = "^" + pattern;
        }
        if (rng() % 5 == 0) {
            pattern += "$";
        }
        std::regex oracle(pattern, std::regex::ECMAScript);
        const Regex re = Regex::compile(pattern);
        for (int t = 0; t < 12; ++t) {
            std::string text(rng() % 9, 'a');
            for (auto& c : text) {
                c = "abcd"[rng() % 4];
            }
            const bool want = std::regex_search(text, oracle);
            const bool nfa = re.search_nfa(text);
            const bool fast = re.search(text);
            const bool dfa = re.has_dfa() ? re.search_dfa(text) : want;
            if (nfa != want || fast != want || dfa != want) {
                CHECK_EQ(pattern + " on '" + text + "'", std::string(want ? "match" : "no match"));
                return;
            }
            ++checked;
        }
    }
    CHECK(checked > 10000);
}

TEST_CASE("memmem: AVX2 and scalar agree with std::string::find") {
    std::mt19937 rng(5);
    const auto original = vex::simd::active_isa();
    for (int round = 0; round < 3000; ++round) {
        std::string hay(rng() % 200, 'a');
        for (auto& c : hay) {
            c = "abc"[rng() % 3];
        }
        std::string needle(rng() % 6, 'a');
        for (auto& c : needle) {
            c = "abc"[rng() % 3];
        }
        // Exact-size heap copies so sanitizers catch overreads.
        std::vector<char> h(hay.begin(), hay.end());
        std::vector<char> n(needle.begin(), needle.end());
        const std::size_t pos = hay.find(needle);
        const char* want = pos == std::string::npos ? nullptr : h.data() + pos;
        const char* got_scalar = vex::simd::kernels::find_substring_scalar(h.data(), h.size(), n.data(), n.size());
        CHECK(got_scalar == want || (needle.empty() && got_scalar == h.data()));
        if (vex::simd::detect_isa() == vex::simd::Isa::Avx2) {
            const char* got = vex::simd::kernels::find_substring_avx2(h.data(), h.size(), n.data(), n.size());
            CHECK(got == want || (needle.empty() && got == h.data()));
        }
    }
    vex::simd::set_active_isa(original);
}

TEST_CASE("regex: deeply nested groups are rejected, not a stack overflow") {
    const auto nested = [](int n, const char* open) {
        std::string p;
        for (int i = 0; i < n; ++i) {
            p += open;
        }
        p += "a";
        for (int i = 0; i < n; ++i) {
            p += ")";
        }
        return p;
    };
    expect(nested(64, "("), "xax", true);
    CHECK_EQ(error_at(nested(65, "(")), std::size_t{64});
    CHECK_EQ(error_at(nested(100000, "(?:")), std::size_t{64 * 3});
    // Sequential groups are not nested: no limit applies.
    std::string flat;
    for (int i = 0; i < 2000; ++i) {
        flat += "(a)";
    }
    expect(flat, std::string(2000, 'a'), true);
}
