#include "vex/exec/eval.hpp"

#include "vex/exec/text.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vex::exec {

namespace {

Value from_truth(Truth t) {
    return t == Truth::Unknown ? Value::null() : Value::of_bool(t == Truth::True);
}

// Text of a non-null value for pattern operators; numbers and bools are formatted.
std::string_view text_of(const Value& v, std::string& scratch) {
    if (v.type == Type::String) {
        return v.text;
    }
    scratch.clear();
    append_text(v, scratch);
    return scratch;
}

Value arithmetic(Op op, const Value& a, const Value& b) {
    double x;
    double y;
    if (!to_number(a, x) || !to_number(b, y)) {
        return Value::null();
    }
    switch (op) {
    case Op::Add:
        return Value::of_number(x + y);
    case Op::Sub:
        return Value::of_number(x - y);
    case Op::Mul:
        return Value::of_number(x * y);
    case Op::Div:
        return y == 0.0 ? Value::null() : Value::of_number(x / y);
    default:
        return Value::null();
    }
}

Value comparison(Op op, const Value& a, const Value& b) {
    if (a.type == Type::Null || b.type == Type::Null) {
        return Value::null();
    }
    int order = 0;
    const bool comparable = compare(a, b, order);
    switch (op) {
    case Op::Eq:
        return Value::of_bool(comparable && order == 0);
    case Op::Ne:
        return Value::of_bool(!comparable || order != 0);
    case Op::Lt:
        return comparable ? Value::of_bool(order < 0) : Value::null();
    case Op::Le:
        return comparable ? Value::of_bool(order <= 0) : Value::null();
    case Op::Gt:
        return comparable ? Value::of_bool(order > 0) : Value::null();
    case Op::Ge:
        return comparable ? Value::of_bool(order >= 0) : Value::null();
    default:
        return Value::null();
    }
}

// A position or length argument, rounded towards zero; false for non-numbers.
bool to_count(const Value& v, std::int64_t& out) noexcept {
    double x;
    if (!to_number(v, x) || std::isnan(x)) {
        return false;
    }
    constexpr double kHuge = 1e18; // far beyond any text, safely inside int64
    out = static_cast<std::int64_t>(std::clamp(x, -kHuge, kHuge));
    return true;
}

Value call(const Node& n, EvalContext& ctx) {
    const Value a = eval(*n.list[0], ctx);
    if (a.type == Type::Null) {
        return Value::null();
    }
    std::string_view text = a.text;
    if (a.type != Type::String) {
        std::string& formatted = ctx.make_string();
        append_text(a, formatted);
        text = formatted;
    }
    switch (n.function) {
    case query::Function::Lower:
    case query::Function::Upper: {
        std::string& out = ctx.make_string();
        n.function == query::Function::Lower ? append_lower(text, out) : append_upper(text, out);
        return Value::of_string(out);
    }
    case query::Function::Length:
        return Value::of_number(static_cast<double>(count_characters(text)));
    case query::Function::Substr: {
        std::int64_t start = 0;
        std::int64_t length = std::int64_t{1} << 62;
        if (!to_count(eval(*n.list[1], ctx), start) ||
            (n.list.size() > 2 && !to_count(eval(*n.list[2], ctx), length))) {
            return Value::null();
        }
        return Value::of_string(substring(text, start, length));
    }
    }
    return Value::null();
}

Truth any_equal(const Value& a, const Node& n, EvalContext& ctx) {
    bool unknown = false;
    for (const auto& item : n.list) {
        const Truth t = truth(comparison(Op::Eq, a, eval(*item, ctx)));
        if (t == Truth::True) {
            return t;
        }
        unknown = unknown || t == Truth::Unknown;
    }
    return unknown ? Truth::Unknown : Truth::False;
}

bool num_less(const Num& a, const Num& b) noexcept { return compare_num(a, b) < 0; }

bool has_num(const std::vector<Num>& sorted, const Num& x) noexcept {
    return std::binary_search(sorted.begin(), sorted.end(), x, num_less);
}

} // namespace

void InSet::add(const Value& literal) {
    ++size;
    switch (literal.type) {
    case Type::Null:
        has_null = true;
        break;
    case Type::Bool:
        (literal.boolean ? has_true : has_false) = true;
        break;
    case Type::Number:
        numbers.push_back(literal.num());
        break;
    case Type::String: {
        strings.emplace_back(literal.text);
        Num x;
        if (to_num(literal, x)) {
            numeric_strings.push_back(x);
        }
        break;
    }
    }
}

void InSet::finish() {
    std::sort(numbers.begin(), numbers.end(), num_less);
    std::sort(numeric_strings.begin(), numeric_strings.end(), num_less);
    std::sort(strings.begin(), strings.end());
}

Truth InSet::contains(const Value& v) const noexcept {
    bool found = false;
    switch (v.type) {
    case Type::Null:
        return Truth::Unknown;
    case Type::Bool:
        found = v.boolean ? has_true : has_false;
        break;
    case Type::Number:
        found = has_num(numbers, v.num()) || has_num(numeric_strings, v.num());
        break;
    case Type::String: {
        found = std::binary_search(strings.begin(), strings.end(), v.text, std::less<>());
        Num x;
        if (!found && !numbers.empty() && to_num(v, x)) {
            found = has_num(numbers, x);
        }
        break;
    }
    }
    if (found) {
        return Truth::True;
    }
    return has_null ? Truth::Unknown : Truth::False;
}

Value eval(const Node& n, EvalContext& ctx) {
    switch (n.op) {
    case Op::Literal:
        return n.literal.view();
    case Op::Field:
        return ctx.fields[n.index];
    case Op::RawLine:
        return Value::of_string(ctx.line);
    case Op::GroupKey:
        return ctx.keys[n.index];
    case Op::AggResult:
        return ctx.aggs[n.index];
    case Op::Not: {
        const Truth t = truth(eval(*n.a, ctx));
        return t == Truth::Unknown ? Value::null() : Value::of_bool(t == Truth::False);
    }
    case Op::Negate: {
        Num x; // exact: negating a 64-bit ID keeps every digit
        if (!to_num(eval(*n.a, ctx), x)) {
            return Value::null();
        }
        x.value = -x.value;
        return Value::of_num(x);
    }
    case Op::IsNull:
        return Value::of_bool(eval(*n.a, ctx).type == Type::Null);
    case Op::IsNotNull:
        return Value::of_bool(eval(*n.a, ctx).type != Type::Null);
    case Op::Add:
    case Op::Sub:
    case Op::Mul:
    case Op::Div: {
        const Value a = eval(*n.a, ctx);
        const Value b = eval(*n.b, ctx);
        return arithmetic(n.op, a, b);
    }
    case Op::Eq:
    case Op::Ne:
    case Op::Lt:
    case Op::Le:
    case Op::Gt:
    case Op::Ge: {
        const Value a = eval(*n.a, ctx);
        const Value b = eval(*n.b, ctx);
        return comparison(n.op, a, b);
    }
    case Op::And: {
        const Truth a = truth(eval(*n.a, ctx));
        if (a == Truth::False) {
            return Value::of_bool(false);
        }
        const Truth b = truth(eval(*n.b, ctx));
        if (b == Truth::False) {
            return Value::of_bool(false);
        }
        return from_truth(a == Truth::True && b == Truth::True ? Truth::True : Truth::Unknown);
    }
    case Op::Or: {
        const Truth a = truth(eval(*n.a, ctx));
        if (a == Truth::True) {
            return Value::of_bool(true);
        }
        const Truth b = truth(eval(*n.b, ctx));
        if (b == Truth::True) {
            return Value::of_bool(true);
        }
        return from_truth(a == Truth::False && b == Truth::False ? Truth::False : Truth::Unknown);
    }
    case Op::In: {
        const Value a = eval(*n.a, ctx);
        return from_truth(n.set ? n.set->contains(a) : any_equal(a, n, ctx));
    }
    case Op::Between: {
        const Value a = eval(*n.a, ctx);
        const Truth low = truth(comparison(Op::Ge, a, eval(*n.list[0], ctx)));
        const Truth high = truth(comparison(Op::Le, a, eval(*n.list[1], ctx)));
        if (low == Truth::False || high == Truth::False) {
            return Value::of_bool(false);
        }
        return from_truth(low == Truth::True && high == Truth::True ? Truth::True
                                                                    : Truth::Unknown);
    }
    case Op::Call:
        return call(n, ctx);
    case Op::Match:
    case Op::NotMatch:
    case Op::Like: {
        const Value a = eval(*n.a, ctx);
        if (a.type == Type::Null) {
            return Value::null();
        }
        const bool hit = n.pattern->matches(text_of(a, ctx.scratch_a));
        return Value::of_bool(n.op == Op::NotMatch ? !hit : hit);
    }
    case Op::Contains: {
        const Value a = eval(*n.a, ctx);
        if (a.type == Type::Null) {
            return Value::null();
        }
        if (n.pattern) {
            return Value::of_bool(n.pattern->matches(text_of(a, ctx.scratch_a)));
        }
        const Value b = eval(*n.b, ctx);
        if (b.type == Type::Null) {
            return Value::null();
        }
        const std::string_view hay = text_of(a, ctx.scratch_a);
        const std::string_view needle = text_of(b, ctx.scratch_b);
        return Value::of_bool(hay.find(needle) != std::string_view::npos);
    }
    }
    return Value::null();
}

} // namespace vex::exec
