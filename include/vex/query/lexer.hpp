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
    std::size_t offset = 0;
};

bool is_keyword(std::string_view upper) noexcept;

// Splits a query into tokens; the last token is always End. Throws QueryError.
std::vector<Token> tokenize(std::string_view query);

} // namespace vex::query
