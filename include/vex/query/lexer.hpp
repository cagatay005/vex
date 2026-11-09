#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace vex::query {

enum class TokenKind {
    End,
    Identifier,
    Keyword,
    Number,
    String,
    Comma,
    Dot,
    LParen,
    RParen,
    Star,
    Plus,
    Minus,
    Slash,
    Eq,       // =
    Ne,       // != or <>
    Lt,       // <
    Le,       // <=
    Gt,       // >
    Ge,       // >=
    Match,    // =~
    NotMatch, // !~
};

const char* token_kind_name(TokenKind kind) noexcept;

struct Token {
    TokenKind kind = TokenKind::End;
    // Identifier: name as written. Keyword: upper-cased. String: unescaped text.
    // Number: source spelling.
    std::string text;
    // String only: the text between the quotes with backslashes kept as written
    // (only a doubled quote collapses). Used for file paths, so that
    // 'C:\logs\new.jsonl' keeps its "\n".
    std::string raw;
    std::size_t offset = 0;
};

bool is_keyword(std::string_view upper) noexcept;

// Splits a query into tokens; the last token is always End. Throws QueryError.
std::vector<Token> tokenize(std::string_view query);

} // namespace vex::query
