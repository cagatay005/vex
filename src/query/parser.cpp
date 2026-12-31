#include "vex/query/parser.hpp"

#include "vex/json/extract.hpp"

#include "vex/query/error.hpp"
#include "vex/query/lexer.hpp"

#include <cctype>
#include <cmath>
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

bool function_from_name(std::string_view name, Function& out) noexcept {
    if (iequals(name, "LOWER")) {
        out = Function::Lower;
    } else if (iequals(name, "UPPER")) {
        out = Function::Upper;
    } else if (iequals(name, "LENGTH")) {
        out = Function::Length;
    } else if (iequals(name, "SUBSTR") || iequals(name, "SUBSTRING")) {
        out = Function::Substr;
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
        q.distinct = accept_distinct();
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
        q.source = expect(TokenKind::String, "file path string").raw;
        if (accept_keyword("FORMAT")) {
            std::string name = expect_name("format name");
            for (auto& c : name) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            q.format = std::move(name);
        }
        if (accept_keyword("SCHEMA")) {
            q.schema = expect(TokenKind::String, "schema path string").raw;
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
        if (peek_word("HAVING")) {
            advance();
            q.having = expression();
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
            q.limit = row_count("LIMIT");
        }
        if (peek_word("OFFSET")) {
            advance();
            q.offset = row_count("OFFSET");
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
    // Expression trees are walked recursively (here, by the planner, by both
    // engines and by the destructor), so their size on the stack is bounded:
    // nested parentheses / NOT / unary minus by kMaxNesting, the height of a tree
    // by kMaxDepth. Both leave a wide margin even on a 1 MiB thread stack in debug
    // builds. Chains of AND or OR are built balanced (they are associative), so
    // `a = 1 OR a = 2 OR ...` with thousands of terms stays shallow.
    static constexpr int kMaxNesting = 64;
    static constexpr std::uint32_t kMaxDepth = 256;

    struct Nest {
        Parser& p;
        Nest(Parser& parser, std::size_t at) : p(parser) {
            if (++p.nesting_ > kMaxNesting) {
                throw QueryError("expression is nested too deeply (more than " +
                                     std::to_string(kMaxNesting) + " levels)",
                                 at);
            }
        }
        ~Nest() { --p.nesting_; }
        Nest(const Nest&) = delete;
        Nest& operator=(const Nest&) = delete;
    };

    ExprPtr limit_depth(ExprPtr e) {
        if (e->depth > kMaxDepth) {
            throw QueryError("expression is too deep (more than " + std::to_string(kMaxDepth) +
                                 " levels); split it or use fewer nested operators",
                             e->offset);
        }
        return e;
    }

    std::uint64_t row_count(const std::string& clause) {
        const Token& t = expect(TokenKind::Number, "row count");
        std::uint64_t value = 0;
        const auto res = std::from_chars(t.text.data(), t.text.data() + t.text.size(), value);
        if (res.ec != std::errc{} || res.ptr != t.text.data() + t.text.size()) {
            throw QueryError(clause + " needs a non-negative integer", t.offset);
        }
        return value;
    }

    ExprPtr call(Function function, std::size_t at) {
        expect(TokenKind::LParen, "'('");
        std::vector<ExprPtr> arguments;
        if (peek().kind != TokenKind::RParen) {
            do {
                arguments.push_back(expression());
            } while (accept(TokenKind::Comma));
        }
        expect(TokenKind::RParen, "',' or ')'");
        const std::size_t n = arguments.size();
        if (function == Function::Substr ? n != 2 && n != 3 : n != 1) {
            throw QueryError(std::string(function_name(function)) +
                                 (function == Function::Substr
                                      ? " takes a text, a start and optionally a length"
                                      : " takes one argument"),
                             at);
        }
        return limit_depth(make_call(function, std::move(arguments), at));
    }

    ExprPtr unary_node(UnaryOp op, ExprPtr operand, std::size_t at) {
        return limit_depth(make_unary(op, std::move(operand), at));
    }

    ExprPtr binary_node(BinaryOp op, ExprPtr lhs, ExprPtr rhs, std::size_t at) {
        return limit_depth(make_binary(op, std::move(lhs), std::move(rhs), at));
    }

    ExprPtr expression() {
        const Nest nest(*this, peek().offset);
        return or_expr();
    }

    // operands[i] OP operands[i+1] with the operator at ops[i], as a balanced tree.
    ExprPtr balanced(BinaryOp op, std::vector<ExprPtr>& operands, const std::vector<std::size_t>& ops,
                     std::size_t lo, std::size_t hi) {
        if (hi - lo == 1) {
            return std::move(operands[lo]);
        }
        const std::size_t mid = lo + (hi - lo) / 2;
        ExprPtr left = balanced(op, operands, ops, lo, mid);
        ExprPtr right = balanced(op, operands, ops, mid, hi);
        return binary_node(op, std::move(left), std::move(right), ops[mid - 1]);
    }

    template <typename Next>
    ExprPtr chain(const char* keyword, BinaryOp op, Next next) {
        std::vector<ExprPtr> operands;
        std::vector<std::size_t> ops;
        operands.push_back((this->*next)());
        while (peek_keyword(keyword)) {
            ops.push_back(advance().offset);
            operands.push_back((this->*next)());
        }
        return balanced(op, operands, ops, 0, operands.size());
    }

    ExprPtr or_expr() { return chain("OR", BinaryOp::Or, &Parser::and_expr); }

    ExprPtr and_expr() { return chain("AND", BinaryOp::And, &Parser::not_expr); }

    ExprPtr not_expr() {
        if (peek_keyword("NOT")) {
            const std::size_t at = advance().offset;
            const Nest nest(*this, at);
            return unary_node(UnaryOp::Not, not_expr(), at);
        }
        return comparison();
    }

    ExprPtr comparison() {
        ExprPtr lhs = additive();
        const Token& t = peek();
        const std::size_t at = t.offset;

        BinaryOp op;
        const bool negated_list =
            peek_keyword("NOT") && (peek_word("IN", 1) || peek_word("BETWEEN", 1));
        if (negated_list || peek_word("IN") || peek_word("BETWEEN")) {
            if (negated_list) {
                advance();
            }
            ExprPtr e = peek_word("IN") ? in_list(std::move(lhs)) : between(std::move(lhs));
            return negated_list ? unary_node(UnaryOp::Not, std::move(e), at) : std::move(e);
        }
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
                return binary_node(BinaryOp::Contains, std::move(lhs), additive(), at);
            }
            if (t.text == "LIKE") {
                advance();
                return binary_node(BinaryOp::Like, std::move(lhs), additive(), at);
            }
            if (t.text == "NOT" && peek(1).kind == TokenKind::Keyword &&
                (peek(1).text == "LIKE" || peek(1).text == "CONTAINS")) {
                advance();
                const BinaryOp inner = advance().text == "LIKE" ? BinaryOp::Like : BinaryOp::Contains;
                return unary_node(UnaryOp::Not,
                                  binary_node(inner, std::move(lhs), additive(), at), at);
            }
            if (t.text == "IS") {
                advance();
                const bool negated = accept_keyword("NOT");
                expect_keyword("NULL");
                return unary_node(negated ? UnaryOp::IsNotNull : UnaryOp::IsNull, std::move(lhs),
                                  at);
            }
            return lhs;
        default:
            return lhs;
        }
        advance();
        return binary_node(op, std::move(lhs), additive(), at);
    }

    ExprPtr in_list(ExprPtr value) {
        const std::size_t at = advance().offset;
        expect(TokenKind::LParen, "'(' after IN");
        std::vector<ExprPtr> candidates;
        do {
            candidates.push_back(expression());
        } while (accept(TokenKind::Comma));
        expect(TokenKind::RParen, "',' or ')'");
        return limit_depth(make_in(std::move(value), std::move(candidates), at));
    }

    ExprPtr between(ExprPtr value) {
        const std::size_t at = advance().offset;
        ExprPtr low = additive();
        expect_keyword("AND");
        ExprPtr high = additive();
        return limit_depth(make_between(std::move(value), std::move(low), std::move(high), at));
    }

    ExprPtr additive() {
        ExprPtr lhs = multiplicative();
        while (peek().kind == TokenKind::Plus || peek().kind == TokenKind::Minus) {
            const Token& t = advance();
            const BinaryOp op = t.kind == TokenKind::Plus ? BinaryOp::Add : BinaryOp::Sub;
            lhs = binary_node(op, std::move(lhs), multiplicative(), t.offset);
        }
        return lhs;
    }

    ExprPtr multiplicative() {
        ExprPtr lhs = unary();
        while (peek().kind == TokenKind::Star || peek().kind == TokenKind::Slash) {
            const Token& t = advance();
            const BinaryOp op = t.kind == TokenKind::Star ? BinaryOp::Mul : BinaryOp::Div;
            lhs = binary_node(op, std::move(lhs), unary(), t.offset);
        }
        return lhs;
    }

    ExprPtr unary() {
        if (peek().kind == TokenKind::Minus) {
            const std::size_t at = advance().offset;
            const Nest nest(*this, at);
            ExprPtr operand = unary();
            if (operand->kind == ExprKind::Literal && operand->literal.kind == LiteralKind::Number) {
                operand->literal.number = -operand->literal.number;
                operand->offset = at;
                return operand;
            }
            return unary_node(UnaryOp::Negate, std::move(operand), at);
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
            ExprPtr e = make_number(v, t.offset);
            // Integers beyond 2^53 keep their exact magnitude (64-bit IDs).
            const double m = std::fabs(v);
            bool negative = false;
            std::uint64_t magnitude = 0;
            if (m >= 9007199254740992.0 && json::parse_integer(t.text, negative, magnitude) &&
                magnitude > (std::uint64_t{1} << 53)) {
                e->literal.wide = magnitude;
            } else if (m > 9007199254740992.0 && m < 18446744073709551616.0) {
                e->literal.wide = static_cast<std::uint64_t>(m);
            }
            return e;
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
                if (accept_distinct()) {
                    if (func != AggregateFunc::Count) {
                        throw QueryError("DISTINCT is only supported in COUNT", first.offset);
                    }
                    func = AggregateFunc::CountDistinct;
                }
                arg = expression();
            }
            expect(TokenKind::RParen, "')'");
            if (arg && contains_aggregate(*arg)) {
                throw QueryError("aggregates cannot be nested", arg->offset);
            }
            return limit_depth(make_aggregate(func, std::move(arg), first.offset));
        }
        if (peek().kind == TokenKind::LParen) {
            Function function;
            if (function_from_name(first.text, function)) {
                return call(function, first.offset);
            }
            throw QueryError("unknown function '" + first.text +
                                 "' (available: COUNT, SUM, AVG, MIN, MAX, LOWER, UPPER, LENGTH, "
                                 "SUBSTR)",
                             first.offset);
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

    // Words that are not reserved, so that fields may have these names.
    bool peek_word(std::string_view word, std::size_t ahead = 0) const {
        return peek(ahead).kind == TokenKind::Identifier && iequals(peek(ahead).text, word);
    }

    // DISTINCT, unless the token after it shows that it is a field of that name, as
    // in `SELECT distinct, x`, `SELECT distinct FROM` or `SELECT distinct + 1`.
    bool accept_distinct() {
        if (!peek_word("DISTINCT")) {
            return false;
        }
        const Token& next = peek(1);
        switch (next.kind) {
        case TokenKind::Identifier: // `distinct IN (...)` tests a field
            if (peek_word("IN", 1) && peek(2).kind == TokenKind::LParen) {
                return false;
            }
            break;
        case TokenKind::Number:
        case TokenKind::String:
        case TokenKind::LParen:
            break;
        case TokenKind::Star:
            if (peek(2).kind != TokenKind::Keyword || peek(2).text != "FROM") {
                return false;
            }
            break;
        case TokenKind::Keyword:
            if (next.text == "NOT") {
                // `distinct NOT LIKE ...` tests a field
                if (peek_word("IN", 2) || peek_word("BETWEEN", 2) ||
                    (peek(2).kind == TokenKind::Keyword &&
                     (peek(2).text == "LIKE" || peek(2).text == "CONTAINS"))) {
                    return false;
                }
            } else if (next.text != "TRUE" && next.text != "FALSE" && next.text != "NULL") {
                return false;
            }
            break;
        default:
            return false;
        }
        advance();
        return true;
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
    int nesting_ = 0;
};

} // namespace

Query parse(std::string_view text) { return Parser(text).query(); }

ExprPtr parse_expression(std::string_view text) { return Parser(text).standalone_expression(); }

} // namespace vex::query
