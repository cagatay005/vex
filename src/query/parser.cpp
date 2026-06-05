#include "vex/query/parser.hpp"

#include "vex/query/error.hpp"
#include "vex/query/lexer.hpp"

#include <cctype>
#include <charconv>
#include <cstdlib>

namespace vex::query {

namespace {

bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::toupper(static_cast<unsigned char>(a[i])) !=
            std::toupper(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool aggregate_from_name(std::string_view name, AggregateFunc& out) noexcept {
    if (iequals(name, "COUNT")) {
        out = AggregateFunc::Count;
    } else if (iequals(name, "SUM")) {
        out = AggregateFunc::Sum;
    } else if (iequals(name, "AVG")) {
        out = AggregateFunc::Avg;
    } else if (iequals(name, "MIN")) {
        out = AggregateFunc::Min;
    } else if (iequals(name, "MAX")) {
        out = AggregateFunc::Max;
    } else {
        return false;
    }
    return true;
}

class Parser {
public:
    explicit Parser(std::string_view text) : tokens_(tokenize(text)) {}

    Query query() {
        Query q;
        expect_keyword("SELECT");
        if (accept(TokenKind::Star)) {
            q.select_star = true;
        } else {
            do {
                SelectItem item;
                item.expr = expression();
                if (accept_keyword("AS")) {
                    item.alias = expect_name("alias");
                }
                q.select.push_back(std::move(item));
            } while (accept(TokenKind::Comma));
        }

        expect_keyword("FROM");
        q.source = expect(TokenKind::String, "file path string").text;
        if (accept_keyword("FORMAT")) {
            std::string name = expect_name("format name");
            for (auto& c : name) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            q.format = std::move(name);
        }
        if (accept_keyword("SCHEMA")) {
            q.schema = expect(TokenKind::String, "schema path string").text;
        }
        if (accept_keyword("WHERE")) {
            q.where = expression();
        }
        if (accept_keyword("GROUP")) {
            expect_keyword("BY");
            do {
                q.group_by.push_back(expression());
            } while (accept(TokenKind::Comma));
        }
        if (accept_keyword("ORDER")) {
            expect_keyword("BY");
            do {
                OrderItem item;
                item.expr = expression();
                if (accept_keyword("DESC")) {
                    item.descending = true;
                } else {
                    accept_keyword("ASC");
                }
                q.order_by.push_back(std::move(item));
            } while (accept(TokenKind::Comma));
        }
        if (accept_keyword("LIMIT")) {
            const Token& t = expect(TokenKind::Number, "row count");
            std::uint64_t value = 0;
            const auto res = std::from_chars(t.text.data(), t.text.data() + t.text.size(), value);
            if (res.ec != std::errc{} || res.ptr != t.text.data() + t.text.size()) {
                throw QueryError("LIMIT needs a non-negative integer", t.offset);
            }
            q.limit = value;
        }
        expect_end();
        return q;
    }

    ExprPtr standalone_expression() {
        ExprPtr e = expression();
        expect_end();
        return e;
    }

private:
    ExprPtr expression() { return or_expr(); }

    ExprPtr or_expr() {
        ExprPtr lhs = and_expr();
        while (peek_keyword("OR")) {
            const std::size_t at = advance().offset;
            lhs = make_binary(BinaryOp::Or, std::move(lhs), and_expr(), at);
        }
        return lhs;
    }

    ExprPtr and_expr() {
        ExprPtr lhs = not_expr();
        while (peek_keyword("AND")) {
            const std::size_t at = advance().offset;
            lhs = make_binary(BinaryOp::And, std::move(lhs), not_expr(), at);
        }
        return lhs;
    }

    ExprPtr not_expr() {
        if (peek_keyword("NOT")) {
            const std::size_t at = advance().offset;
            return make_unary(UnaryOp::Not, not_expr(), at);
        }
        return comparison();
    }

    ExprPtr comparison() {
        ExprPtr lhs = additive();
        const Token& t = peek();
        const std::size_t at = t.offset;

        BinaryOp op;
        switch (t.kind) {
        case TokenKind::Eq:
            op = BinaryOp::Eq;
            break;
        case TokenKind::Ne:
            op = BinaryOp::Ne;
            break;
        case TokenKind::Lt:
            op = BinaryOp::Lt;
            break;
        case TokenKind::Le:
            op = BinaryOp::Le;
            break;
        case TokenKind::Gt:
            op = BinaryOp::Gt;
            break;
        case TokenKind::Ge:
            op = BinaryOp::Ge;
            break;
        case TokenKind::Match:
            op = BinaryOp::Match;
            break;
        case TokenKind::NotMatch:
            op = BinaryOp::NotMatch;
            break;
        case TokenKind::Keyword:
            if (t.text == "CONTAINS") {
                advance();
                return make_binary(BinaryOp::Contains, std::move(lhs), additive(), at);
            }
            if (t.text == "LIKE") {
                advance();
                return make_binary(BinaryOp::Like, std::move(lhs), additive(), at);
            }
            if (t.text == "NOT" && peek(1).kind == TokenKind::Keyword &&
                (peek(1).text == "LIKE" || peek(1).text == "CONTAINS")) {
                advance();
                const BinaryOp inner = advance().text == "LIKE" ? BinaryOp::Like : BinaryOp::Contains;
                return make_unary(UnaryOp::Not,
                                  make_binary(inner, std::move(lhs), additive(), at), at);
            }
            if (t.text == "IS") {
                advance();
                const bool negated = accept_keyword("NOT");
                expect_keyword("NULL");
                return make_unary(negated ? UnaryOp::IsNotNull : UnaryOp::IsNull, std::move(lhs),
                                  at);
            }
            return lhs;
        default:
            return lhs;
        }
        advance();
        return make_binary(op, std::move(lhs), additive(), at);
    }

    ExprPtr additive() {
        ExprPtr lhs = multiplicative();
        while (peek().kind == TokenKind::Plus || peek().kind == TokenKind::Minus) {
            const Token& t = advance();
            const BinaryOp op = t.kind == TokenKind::Plus ? BinaryOp::Add : BinaryOp::Sub;
            lhs = make_binary(op, std::move(lhs), multiplicative(), t.offset);
        }
        return lhs;
    }

    ExprPtr multiplicative() {
        ExprPtr lhs = unary();
        while (peek().kind == TokenKind::Star || peek().kind == TokenKind::Slash) {
            const Token& t = advance();
            const BinaryOp op = t.kind == TokenKind::Star ? BinaryOp::Mul : BinaryOp::Div;
            lhs = make_binary(op, std::move(lhs), unary(), t.offset);
        }
        return lhs;
    }

    ExprPtr unary() {
        if (peek().kind == TokenKind::Minus) {
            const std::size_t at = advance().offset;
            ExprPtr operand = unary();
            if (operand->kind == ExprKind::Literal && operand->literal.kind == LiteralKind::Number) {
                operand->literal.number = -operand->literal.number;
                operand->offset = at;
                return operand;
            }
            return make_unary(UnaryOp::Negate, std::move(operand), at);
        }
        return primary();
    }

    ExprPtr primary() {
        const Token& t = peek();
        switch (t.kind) {
        case TokenKind::Number: {
            advance();
            char* end = nullptr;
            const double v = std::strtod(t.text.c_str(), &end);
            return make_number(v, t.offset);
        }
        case TokenKind::String:
            advance();
            return make_string(t.text, t.offset);
        case TokenKind::Keyword: {
            Literal lit;
            if (t.text == "TRUE" || t.text == "FALSE") {
                lit.kind = LiteralKind::Bool;
                lit.boolean = t.text == "TRUE";
            } else if (t.text == "NULL") {
                lit.kind = LiteralKind::Null;
            } else {
                throw QueryError("expected an expression, found keyword " + t.text, t.offset);
            }
            advance();
            return make_literal(std::move(lit), t.offset);
        }
        case TokenKind::LParen: {
            advance();
            ExprPtr inner = expression();
            expect(TokenKind::RParen, "')'");
            return inner;
        }
        case TokenKind::Identifier:
            return identifier();
        default:
            throw QueryError(std::string("expected an expression, found ") +
                                 token_kind_name(t.kind),
                             t.offset);
        }
    }

    ExprPtr identifier() {
        const Token& first = advance();
        AggregateFunc func;
        if (peek().kind == TokenKind::LParen && aggregate_from_name(first.text, func)) {
            advance();
            ExprPtr arg;
            if (accept(TokenKind::Star)) {
                if (func != AggregateFunc::Count) {
                    throw QueryError(std::string(aggregate_name(func)) + "(*) is not allowed",
                                     first.offset);
                }
            } else {
                arg = expression();
            }
            expect(TokenKind::RParen, "')'");
            if (arg && contains_aggregate(*arg)) {
                throw QueryError("aggregates cannot be nested", arg->offset);
            }
            return make_aggregate(func, std::move(arg), first.offset);
        }
        if (peek().kind == TokenKind::LParen) {
            throw QueryError("unknown function '" + first.text + "'", first.offset);
        }
        std::vector<std::string> path{first.text};
        while (accept(TokenKind::Dot)) {
            path.push_back(expect(TokenKind::Identifier, "field name after '.'").text);
        }
        return make_field(std::move(path), first.offset);
    }

    // --- token helpers ---

    const Token& peek(std::size_t ahead = 0) const {
        const std::size_t i = pos_ + ahead;
        return i < tokens_.size() ? tokens_[i] : tokens_.back();
    }

    const Token& advance() {
        const Token& t = tokens_[pos_];
        if (pos_ + 1 < tokens_.size()) {
            ++pos_;
        }
        return t;
    }

    bool accept(TokenKind kind) {
        if (peek().kind == kind) {
            advance();
            return true;
        }
        return false;
    }

    bool peek_keyword(std::string_view word) const {
        return peek().kind == TokenKind::Keyword && peek().text == word;
    }

    bool accept_keyword(std::string_view word) {
        if (peek_keyword(word)) {
            advance();
            return true;
        }
        return false;
    }

    [[noreturn]] void fail_expected(const std::string& what) const {
        const Token& t = peek();
        std::string found = token_kind_name(t.kind);
        if (t.kind == TokenKind::Keyword || t.kind == TokenKind::Identifier) {
            found += " '" + t.text + "'";
        }
        throw QueryError("expected " + what + ", found " + found, t.offset);
    }

    const Token& expect(TokenKind kind, const std::string& what) {
        if (peek().kind != kind) {
            fail_expected(what);
        }
        return advance();
    }

    void expect_keyword(std::string_view word) {
        if (!accept_keyword(word)) {
            fail_expected(std::string(word));
        }
    }

    std::string expect_name(const std::string& what) {
        if (peek().kind == TokenKind::Identifier) {
            return advance().text;
        }
        fail_expected(what);
    }

    void expect_end() {
        if (peek().kind != TokenKind::End) {
            fail_expected("end of query");
        }
    }

    std::vector<Token> tokens_;
    std::size_t pos_ = 0;
};

} // namespace

Query parse(std::string_view text) { return Parser(text).query(); }

ExprPtr parse_expression(std::string_view text) { return Parser(text).standalone_expression(); }

} // namespace vex::query
