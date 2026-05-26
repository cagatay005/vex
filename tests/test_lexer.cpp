#include "test.hpp"

#include "vex/query/error.hpp"
#include "vex/query/lexer.hpp"

#include <string>
#include <vector>

using namespace vex::query;

namespace {

std::vector<TokenKind> kinds(std::string_view q) {
    std::vector<TokenKind> out;
    for (const auto& t : tokenize(q)) {
        out.push_back(t.kind);
    }
    return out;
}

} // namespace

TEST_CASE("lexer: keywords are case-insensitive and upper-cased") {
    const auto tokens = tokenize("select Level from 'a.jsonl'");
    CHECK_EQ(tokens.size(), std::size_t{5});
    CHECK(tokens[0].kind == TokenKind::Keyword);
    CHECK_EQ(tokens[0].text, std::string("SELECT"));
    CHECK(tokens[1].kind == TokenKind::Identifier);
    CHECK_EQ(tokens[1].text, std::string("Level"));
    CHECK(tokens[3].kind == TokenKind::String);
    CHECK_EQ(tokens[3].text, std::string("a.jsonl"));
    CHECK(tokens[4].kind == TokenKind::End);
}

TEST_CASE("lexer: operators") {
    const auto k = kinds("= == != <> < <= > >= =~ !~ + - * / , . ( )");
    const std::vector<TokenKind> expected = {
        TokenKind::Eq,     TokenKind::Eq,       TokenKind::Ne,    TokenKind::Ne,
        TokenKind::Lt,     TokenKind::Le,       TokenKind::Gt,    TokenKind::Ge,
        TokenKind::Match,  TokenKind::NotMatch, TokenKind::Plus,  TokenKind::Minus,
        TokenKind::Star,   TokenKind::Slash,    TokenKind::Comma, TokenKind::Dot,
        TokenKind::LParen, TokenKind::RParen,   TokenKind::End};
    CHECK(k == expected);
}

TEST_CASE("lexer: numbers") {
    const auto tokens = tokenize("42 3.5 .25 1e3 2.5E-2");
    CHECK_EQ(tokens[0].text, std::string("42"));
    CHECK_EQ(tokens[1].text, std::string("3.5"));
    CHECK_EQ(tokens[2].text, std::string(".25"));
    CHECK_EQ(tokens[3].text, std::string("1e3"));
    CHECK_EQ(tokens[4].text, std::string("2.5E-2"));
    CHECK_THROWS(tokenize("12abc"));
}

TEST_CASE("lexer: strings keep regex escapes") {
    const auto tokens = tokenize(R"('ERR_\d+' "say \"hi\"" 'it''s' 'a\\b' 'tab\t')");
    CHECK_EQ(tokens[0].text, std::string(R"(ERR_\d+)"));
    CHECK_EQ(tokens[1].text, std::string(R"(say "hi")"));
    CHECK_EQ(tokens[2].text, std::string("it's"));
    CHECK_EQ(tokens[3].text, std::string(R"(a\b)"));
    CHECK_EQ(tokens[4].text, std::string("tab\t"));
}

TEST_CASE("lexer: quoted identifiers and comments") {
    const auto tokens = tokenize("`weird key` -- trailing comment\n x");
    CHECK(tokens[0].kind == TokenKind::Identifier);
    CHECK_EQ(tokens[0].text, std::string("weird key"));
    CHECK_EQ(tokens[1].text, std::string("x"));
}

TEST_CASE("lexer: errors carry offsets") {
    try {
        tokenize("SELECT a # b");
        CHECK(false);
    } catch (const QueryError& e) {
        CHECK_EQ(e.offset(), std::size_t{9});
        const std::string msg = format_error("SELECT a # b", e);
        CHECK(msg.find("unexpected character '#'") != std::string::npos);
        CHECK(msg.find("\n           ^") != std::string::npos);
    }
    CHECK_THROWS(tokenize("'open"));
}

TEST_CASE("lexer: format_error picks the right line") {
    const std::string q = "SELECT a\nFROM 'x'\nWHERE ?";
    try {
        tokenize(q);
        CHECK(false);
    } catch (const QueryError& e) {
        const std::string msg = format_error(q, e);
        CHECK(msg.find("  WHERE ?\n        ^") != std::string::npos);
    }
}
