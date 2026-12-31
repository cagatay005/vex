#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vex::query {

enum class ExprKind { Literal, Field, Unary, Binary, Aggregate, In, Between, Call };

enum class LiteralKind { Null, Bool, Number, String };

enum class UnaryOp { Not, Negate, IsNull, IsNotNull };

enum class BinaryOp {
    Add,
    Sub,
    Mul,
    Div,
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
    And,
    Or,
    Match,    // =~ regex
    NotMatch, // !~ regex
    Contains, // substring
    Like,     // SQL LIKE with % and _
};

enum class AggregateFunc { Count, Sum, Avg, Min, Max, CountDistinct };

enum class Function { Lower, Upper, Length, Substr };

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

struct Literal {
    LiteralKind kind = LiteralKind::Null;
    bool boolean = false;
    double number = 0.0;
    std::uint64_t wide = 0; // exact magnitude of an integer beyond 2^53 (see exec::Num)
    std::string text;
};

struct Expr {
    ExprKind kind = ExprKind::Literal;
    std::size_t offset = 0; // position in the query text, for errors

    Literal literal; // Literal

    std::vector<std::string> path; // Field: e.g. {"http", "status"}

    UnaryOp unary_op = UnaryOp::Not; // Unary
    BinaryOp binary_op = BinaryOp::Eq; // Binary
    // Unary operand, Binary left, Aggregate argument (null for COUNT(*)), the value
    // tested by In and Between
    ExprPtr lhs;
    ExprPtr rhs; // Binary right
    std::vector<ExprPtr> list; // In: the candidates; Between: {low, high}; Call: arguments
    Function function = Function::Lower; // Call

    AggregateFunc func = AggregateFunc::Count; // Aggregate

    std::uint32_t depth = 1; // height of this subtree (a leaf is 1); set by the builders

    std::string field_name() const; // dotted path
};

struct SelectItem {
    ExprPtr expr;
    std::string alias; // empty when not given
};

struct OrderItem {
    ExprPtr expr;
    bool descending = false;
};

struct Query {
    bool select_star = false;
    bool distinct = false; // SELECT DISTINCT
    std::vector<SelectItem> select;
    std::string source;            // FROM 'path'
    std::string format;            // optional FORMAT name (lower-case)
    std::string schema;            // optional SCHEMA 'path' for binary sources
    ExprPtr where;                 // may be null
    std::vector<ExprPtr> group_by;
    ExprPtr having; // may be null
    std::vector<OrderItem> order_by;
    std::optional<std::uint64_t> limit;
    std::uint64_t offset = 0; // rows to skip
};

// Builders used by the parser and by tests.
ExprPtr make_literal(Literal literal, std::size_t offset = 0);
ExprPtr make_number(double value, std::size_t offset = 0);
ExprPtr make_string(std::string text, std::size_t offset = 0);
ExprPtr make_field(std::vector<std::string> path, std::size_t offset = 0);
ExprPtr make_unary(UnaryOp op, ExprPtr operand, std::size_t offset = 0);
ExprPtr make_binary(BinaryOp op, ExprPtr lhs, ExprPtr rhs, std::size_t offset = 0);
ExprPtr make_in(ExprPtr value, std::vector<ExprPtr> candidates, std::size_t offset = 0);
ExprPtr make_between(ExprPtr value, ExprPtr low, ExprPtr high, std::size_t offset = 0);
ExprPtr make_call(Function function, std::vector<ExprPtr> arguments, std::size_t offset = 0);
ExprPtr make_aggregate(AggregateFunc func, ExprPtr arg, std::size_t offset = 0);

ExprPtr clone(const Expr& expr);

// SQL-like rendering, fully parenthesized for binary operators.
std::string to_string(const Expr& expr);
std::string to_string(const Query& query);

const char* binary_op_name(BinaryOp op) noexcept;
const char* function_name(Function function) noexcept;
const char* aggregate_name(AggregateFunc func) noexcept;

bool contains_aggregate(const Expr& expr) noexcept;

// Name shown in output headers: alias if present, else the expression text.
std::string display_name(const SelectItem& item);

} // namespace vex::query
