#include "vex/query/lexer.hpp"

#include "vex/query/error.hpp"

#include <algorithm>
#include <array>
#include <cctype>

namespace vex::query {

namespace {

constexpr std::array<std::string_view, 21> kKeywords = {
    "SELECT", "FROM", "WHERE", "GROUP",    "BY",   "ORDER", "ASC",  "DESC",  "LIMIT", "AND", "OR",
    "NOT",    "AS",   "IS",    "NULL",     "TRUE", "FALSE", "LIKE", "FORMAT", "SCHEMA", "CONTAINS",
};

bool is_ident_start(char c) noexcept {
    return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool is_ident_char(char c) noexcept {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

std::string to_upper(std::string_view s) {
    std::string out(s);
    for (auto& c : out) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

class Lexer {
public:
    explicit Lexer(std::string_view q) : q_(q) {}

    std::vector<Token> run() {
        std::vector<Token> tokens;
        while (true) {
            skip_space_and_comments();
            if (pos_ >= q_.size()) {
                tokens.push_back({TokenKind::End, "", "", pos_});
                return tokens;
            }
            tokens.push_back(next());
        }
    }

private:
    void skip_space_and_comments() {
        while (pos_ < q_.size()) {
            const char c = q_[pos_];
            if (std::isspace(static_cast<unsigned char>(c)) != 0) {
                ++pos_;
            } else if (c == '-' && pos_ + 1 < q_.size() && q_[pos_ + 1] == '-') {
                while (pos_ < q_.size() && q_[pos_] != '\n') {
                    ++pos_;
                }
            } else {
                return;
            }
        }
    }

    Token next() {
        const std::size_t start = pos_;
        const char c = q_[pos_];

        if (is_ident_start(c)) {
            while (pos_ < q_.size() && is_ident_char(q_[pos_])) {
                ++pos_;
            }
            const std::string_view word = q_.substr(start, pos_ - start);
            std::string upper = to_upper(word);
            if (is_keyword(upper)) {
                return {TokenKind::Keyword, std::move(upper), "", start};
            }
            return {TokenKind::Identifier, std::string(word), "", start};
        }
        if (is_digit(c) || (c == '.' && pos_ + 1 < q_.size() && is_digit(q_[pos_ + 1]))) {
            return number(start);
        }
        if (c == '\'' || c == '"') {
            return string_literal(start, c);
        }
        if (c == '`') {
            return quoted_identifier(start);
        }

        ++pos_;
        auto peek_is = [&](char expected) {
            if (pos_ < q_.size() && q_[pos_] == expected) {
                ++pos_;
                return true;
            }
            return false;
        };
        switch (c) {
        case ',':
            return {TokenKind::Comma, ",", "", start};
        case '.':
            return {TokenKind::Dot, ".", "", start};
        case '(':
            return {TokenKind::LParen, "(", "", start};
        case ')':
            return {TokenKind::RParen, ")", "", start};
        case '*':
            return {TokenKind::Star, "*", "", start};
        case '+':
            return {TokenKind::Plus, "+", "", start};
        case '-':
            return {TokenKind::Minus, "-", "", start};
        case '/':
            return {TokenKind::Slash, "/", "", start};
        case '=':
            if (peek_is('~')) {
                return {TokenKind::Match, "=~", "", start};
            }
            peek_is('='); // accept == as =
            return {TokenKind::Eq, "=", "", start};
        case '!':
            if (peek_is('=')) {
                return {TokenKind::Ne, "!=", "", start};
            }
            if (peek_is('~')) {
                return {TokenKind::NotMatch, "!~", "", start};
            }
            break;
        case '<':
            if (peek_is('=')) {
                return {TokenKind::Le, "<=", "", start};
            }
            if (peek_is('>')) {
                return {TokenKind::Ne, "<>", "", start};
            }
            return {TokenKind::Lt, "<", "", start};
        case '>':
            if (peek_is('=')) {
                return {TokenKind::Ge, ">=", "", start};
            }
            return {TokenKind::Gt, ">", "", start};
        default:
            break;
        }
        throw QueryError(std::string("unexpected character '") + c + "'", start);
    }

    Token number(std::size_t start) {
        while (pos_ < q_.size() && is_digit(q_[pos_])) {
            ++pos_;
        }
        if (pos_ < q_.size() && q_[pos_] == '.') {
            ++pos_;
            while (pos_ < q_.size() && is_digit(q_[pos_])) {
                ++pos_;
            }
        }
        if (pos_ < q_.size() && (q_[pos_] == 'e' || q_[pos_] == 'E')) {
            std::size_t p = pos_ + 1;
            if (p < q_.size() && (q_[p] == '+' || q_[p] == '-')) {
                ++p;
            }
            if (p < q_.size() && is_digit(q_[p])) {
                pos_ = p;
                while (pos_ < q_.size() && is_digit(q_[pos_])) {
                    ++pos_;
                }
            }
        }
        if (pos_ < q_.size() && is_ident_start(q_[pos_])) {
            throw QueryError("invalid number", start);
        }
        return {TokenKind::Number, std::string(q_.substr(start, pos_ - start)), "", start};
    }

    // Backslash before the quote character or another backslash is removed;
    // \n and \t become control characters; any other escape is kept verbatim
    // so regex escapes such as '\d+' survive unchanged.
    Token string_literal(std::size_t start, char quote) {
        ++pos_;
        std::string text;
        std::string raw;
        while (true) {
            if (pos_ >= q_.size()) {
                throw QueryError("unterminated string", start);
            }
            const char c = q_[pos_++];
            if (c == quote) {
                if (pos_ < q_.size() && q_[pos_] == quote) { // SQL-style '' escape
                    text += quote;
                    raw += quote;
                    ++pos_;
                    continue;
                }
                Token t{TokenKind::String, std::move(text), std::move(raw), start};
                return t;
            }
            if (c == '\\' && pos_ < q_.size()) {
                const char e = q_[pos_];
                if (e == quote || e == '\\') {
                    text += e;
                    raw += c;
                    raw += e;
                    ++pos_;
                    continue;
                }
                if (e == 'n' || e == 't') {
                    text += e == 'n' ? '\n' : '\t';
                    raw += c;
                    raw += e;
                    ++pos_;
                    continue;
                }
            }
            text += c;
            raw += c;
        }
    }

    Token quoted_identifier(std::size_t start) {
        ++pos_;
        const std::size_t begin = pos_;
        while (pos_ < q_.size() && q_[pos_] != '`') {
            ++pos_;
        }
        if (pos_ >= q_.size()) {
            throw QueryError("unterminated quoted identifier", start);
        }
        std::string name(q_.substr(begin, pos_ - begin));
        ++pos_;
        if (name.empty()) {
            throw QueryError("empty quoted identifier", start);
        }
        return {TokenKind::Identifier, std::move(name), "", start};
    }

    std::string_view q_;
    std::size_t pos_ = 0;
};

} // namespace

const char* token_kind_name(TokenKind kind) noexcept {
    switch (kind) {
    case TokenKind::End:
        return "end of query";
    case TokenKind::Identifier:
        return "identifier";
    case TokenKind::Keyword:
        return "keyword";
    case TokenKind::Number:
        return "number";
    case TokenKind::String:
        return "string";
    case TokenKind::Comma:
        return "','";
    case TokenKind::Dot:
        return "'.'";
    case TokenKind::LParen:
        return "'('";
    case TokenKind::RParen:
        return "')'";
    case TokenKind::Star:
        return "'*'";
    case TokenKind::Plus:
        return "'+'";
    case TokenKind::Minus:
        return "'-'";
    case TokenKind::Slash:
        return "'/'";
    case TokenKind::Eq:
        return "'='";
    case TokenKind::Ne:
        return "'!='";
    case TokenKind::Lt:
        return "'<'";
    case TokenKind::Le:
        return "'<='";
    case TokenKind::Gt:
        return "'>'";
    case TokenKind::Ge:
        return "'>='";
    case TokenKind::Match:
        return "'=~'";
    case TokenKind::NotMatch:
        return "'!~'";
    }
    return "token";
}

bool is_keyword(std::string_view upper) noexcept {
    return std::find(kKeywords.begin(), kKeywords.end(), upper) != kKeywords.end();
}

std::vector<Token> tokenize(std::string_view query) { return Lexer(query).run(); }

} // namespace vex::query
