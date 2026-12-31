#include "vex/query/ast.hpp"

#include <algorithm>

#include <charconv>
#include <cmath>

namespace vex::query {

std::string Expr::field_name() const {
    std::string name;
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (i > 0) {
            name += '.';
        }
        name += path[i];
    }
    return name;
}

ExprPtr make_literal(Literal literal, std::size_t offset) {
    auto e = std::make_unique<Expr>();
    e->kind = ExprKind::Literal;
    e->literal = std::move(literal);
    e->offset = offset;
    return e;
}

ExprPtr make_number(double value, std::size_t offset) {
    Literal lit;
    lit.kind = LiteralKind::Number;
    lit.number = value;
    return make_literal(std::move(lit), offset);
}

ExprPtr make_string(std::string text, std::size_t offset) {
    Literal lit;
    lit.kind = LiteralKind::String;
    lit.text = std::move(text);
    return make_literal(std::move(lit), offset);
}

ExprPtr make_field(std::vector<std::string> path, std::size_t offset) {
    auto e = std::make_unique<Expr>();
    e->kind = ExprKind::Field;
    e->path = std::move(path);
    e->offset = offset;
    return e;
}

ExprPtr make_unary(UnaryOp op, ExprPtr operand, std::size_t offset) {
    auto e = std::make_unique<Expr>();
    e->kind = ExprKind::Unary;
    e->unary_op = op;
    e->lhs = std::move(operand);
    e->offset = offset;
    e->depth = e->lhs->depth + 1;
    return e;
}

ExprPtr make_binary(BinaryOp op, ExprPtr lhs, ExprPtr rhs, std::size_t offset) {
    auto e = std::make_unique<Expr>();
    e->kind = ExprKind::Binary;
    e->binary_op = op;
    e->lhs = std::move(lhs);
    e->rhs = std::move(rhs);
    e->offset = offset;
    e->depth = std::max(e->lhs->depth, e->rhs->depth) + 1;
    return e;
}

namespace {

ExprPtr make_list_expr(ExprKind kind, ExprPtr value, std::vector<ExprPtr> list, std::size_t offset) {
    auto e = std::make_unique<Expr>();
    e->kind = kind;
    e->lhs = std::move(value);
    e->list = std::move(list);
    e->offset = offset;
    e->depth = e->lhs ? e->lhs->depth : 0;
    for (const auto& item : e->list) {
        e->depth = std::max(e->depth, item->depth);
    }
    ++e->depth;
    return e;
}

} // namespace

ExprPtr make_in(ExprPtr value, std::vector<ExprPtr> candidates, std::size_t offset) {
    return make_list_expr(ExprKind::In, std::move(value), std::move(candidates), offset);
}

ExprPtr make_between(ExprPtr value, ExprPtr low, ExprPtr high, std::size_t offset) {
    std::vector<ExprPtr> bounds;
    bounds.push_back(std::move(low));
    bounds.push_back(std::move(high));
    return make_list_expr(ExprKind::Between, std::move(value), std::move(bounds), offset);
}

ExprPtr make_call(Function function, std::vector<ExprPtr> arguments, std::size_t offset) {
    ExprPtr e = make_list_expr(ExprKind::Call, nullptr, std::move(arguments), offset);
    e->function = function;
    return e;
}

ExprPtr make_aggregate(AggregateFunc func, ExprPtr arg, std::size_t offset) {
    auto e = std::make_unique<Expr>();
    e->kind = ExprKind::Aggregate;
    e->func = func;
    e->lhs = std::move(arg);
    e->offset = offset;
    e->depth = e->lhs ? e->lhs->depth + 1 : 1;
    return e;
}

ExprPtr clone(const Expr& expr) {
    auto e = std::make_unique<Expr>();
    e->kind = expr.kind;
    e->offset = expr.offset;
    e->literal = expr.literal;
    e->path = expr.path;
    e->unary_op = expr.unary_op;
    e->binary_op = expr.binary_op;
    e->func = expr.func;
    e->function = expr.function;
    e->depth = expr.depth;
    if (expr.lhs) {
        e->lhs = clone(*expr.lhs);
    }
    if (expr.rhs) {
        e->rhs = clone(*expr.rhs);
    }
    for (const auto& item : expr.list) {
        e->list.push_back(clone(*item));
    }
    return e;
}

const char* binary_op_name(BinaryOp op) noexcept {
    switch (op) {
    case BinaryOp::Add:
        return "+";
    case BinaryOp::Sub:
        return "-";
    case BinaryOp::Mul:
        return "*";
    case BinaryOp::Div:
        return "/";
    case BinaryOp::Eq:
        return "=";
    case BinaryOp::Ne:
        return "!=";
    case BinaryOp::Lt:
        return "<";
    case BinaryOp::Le:
        return "<=";
    case BinaryOp::Gt:
        return ">";
    case BinaryOp::Ge:
        return ">=";
    case BinaryOp::And:
        return "AND";
    case BinaryOp::Or:
        return "OR";
    case BinaryOp::Match:
        return "=~";
    case BinaryOp::NotMatch:
        return "!~";
    case BinaryOp::Contains:
        return "CONTAINS";
    case BinaryOp::Like:
        return "LIKE";
    }
    return "?";
}

const char* function_name(Function function) noexcept {
    switch (function) {
    case Function::Lower:
        return "LOWER";
    case Function::Upper:
        return "UPPER";
    case Function::Length:
        return "LENGTH";
    case Function::Substr:
        return "SUBSTR";
    }
    return "?";
}

const char* aggregate_name(AggregateFunc func) noexcept {
    switch (func) {
    case AggregateFunc::Count:
    case AggregateFunc::CountDistinct:
        return "COUNT";
    case AggregateFunc::Sum:
        return "SUM";
    case AggregateFunc::Avg:
        return "AVG";
    case AggregateFunc::Min:
        return "MIN";
    case AggregateFunc::Max:
        return "MAX";
    }
    return "?";
}

namespace {

std::string number_text(double v, std::uint64_t wide) {
    if (wide != 0) {
        return (v < 0 ? "-" : "") + std::to_string(wide);
    }
    if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 1e15) {
        return std::to_string(static_cast<long long>(v));
    }
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof buf, v);
    return std::string(buf, res.ptr);
}

std::string quote(const std::string& text) {
    std::string out = "'";
    for (char c : text) {
        if (c == '\'') {
            out += "''";
        } else {
            out += c;
        }
    }
    return out + "'";
}

bool needs_backticks(const std::string& part) {
    if (part.empty()) {
        return true;
    }
    for (char c : part) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return true;
        }
    }
    return part[0] >= '0' && part[0] <= '9';
}

} // namespace

std::string to_string(const Expr& expr) {
    switch (expr.kind) {
    case ExprKind::Literal:
        switch (expr.literal.kind) {
        case LiteralKind::Null:
            return "NULL";
        case LiteralKind::Bool:
            return expr.literal.boolean ? "TRUE" : "FALSE";
        case LiteralKind::Number:
            return number_text(expr.literal.number, expr.literal.wide);
        case LiteralKind::String:
            return quote(expr.literal.text);
        }
        break;
    case ExprKind::Field: {
        std::string out;
        for (std::size_t i = 0; i < expr.path.size(); ++i) {
            if (i > 0) {
                out += '.';
            }
            out += needs_backticks(expr.path[i]) ? "`" + expr.path[i] + "`" : expr.path[i];
        }
        return out;
    }
    case ExprKind::Unary:
        switch (expr.unary_op) {
        case UnaryOp::Not:
            return "(NOT " + to_string(*expr.lhs) + ")";
        case UnaryOp::Negate:
            return "(-" + to_string(*expr.lhs) + ")";
        case UnaryOp::IsNull:
            return "(" + to_string(*expr.lhs) + " IS NULL)";
        case UnaryOp::IsNotNull:
            return "(" + to_string(*expr.lhs) + " IS NOT NULL)";
        }
        break;
    case ExprKind::Binary:
        return "(" + to_string(*expr.lhs) + " " + binary_op_name(expr.binary_op) + " " +
               to_string(*expr.rhs) + ")";
    case ExprKind::Aggregate:
        return std::string(aggregate_name(expr.func)) + "(" +
               (expr.func == AggregateFunc::CountDistinct ? "DISTINCT " : "") +
               (expr.lhs ? to_string(*expr.lhs) : std::string("*")) + ")";
    case ExprKind::In: {
        std::string out = "(" + to_string(*expr.lhs) + " IN (";
        for (std::size_t i = 0; i < expr.list.size(); ++i) {
            out += (i > 0 ? ", " : "") + to_string(*expr.list[i]);
        }
        return out + "))";
    }
    case ExprKind::Call: {
        std::string out = std::string(function_name(expr.function)) + "(";
        for (std::size_t i = 0; i < expr.list.size(); ++i) {
            out += (i > 0 ? ", " : "") + to_string(*expr.list[i]);
        }
        return out + ")";
    }
    case ExprKind::Between:
        return "(" + to_string(*expr.lhs) + " BETWEEN " + to_string(*expr.list[0]) + " AND " +
               to_string(*expr.list[1]) + ")";
    }
    return "?";
}

std::string display_name(const SelectItem& item) {
    if (!item.alias.empty()) {
        return item.alias;
    }
    std::string text = to_string(*item.expr);
    // Drop the outermost parentheses of a binary expression for readability.
    const ExprKind kind = item.expr->kind;
    if ((kind == ExprKind::Binary || kind == ExprKind::In || kind == ExprKind::Between) &&
        text.size() >= 2) {
        text = text.substr(1, text.size() - 2);
    }
    return text;
}

std::string to_string(const Query& query) {
    std::string out = query.distinct ? "SELECT DISTINCT " : "SELECT ";
    if (query.select_star) {
        out += "*";
    }
    for (std::size_t i = 0; i < query.select.size(); ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += to_string(*query.select[i].expr);
        if (!query.select[i].alias.empty()) {
            out += " AS " + query.select[i].alias;
        }
    }
    out += " FROM " + quote(query.source);
    if (!query.format.empty()) {
        out += " FORMAT " + query.format;
    }
    if (!query.schema.empty()) {
        out += " SCHEMA " + quote(query.schema);
    }
    if (query.where) {
        out += " WHERE " + to_string(*query.where);
    }
    if (!query.group_by.empty()) {
        out += " GROUP BY ";
        for (std::size_t i = 0; i < query.group_by.size(); ++i) {
            out += (i > 0 ? ", " : "") + to_string(*query.group_by[i]);
        }
    }
    if (query.having) {
        out += " HAVING " + to_string(*query.having);
    }
    if (!query.order_by.empty()) {
        out += " ORDER BY ";
        for (std::size_t i = 0; i < query.order_by.size(); ++i) {
            out += (i > 0 ? ", " : "") + to_string(*query.order_by[i].expr) +
                   (query.order_by[i].descending ? " DESC" : "");
        }
    }
    if (query.limit) {
        out += " LIMIT " + std::to_string(*query.limit);
    }
    if (query.offset > 0) {
        out += " OFFSET " + std::to_string(query.offset);
    }
    return out;
}

bool contains_aggregate(const Expr& expr) noexcept {
    if (expr.kind == ExprKind::Aggregate) {
        return true;
    }
    for (const auto& item : expr.list) {
        if (contains_aggregate(*item)) {
            return true;
        }
    }
    return (expr.lhs && contains_aggregate(*expr.lhs)) ||
           (expr.rhs && contains_aggregate(*expr.rhs));
}

} // namespace vex::query
