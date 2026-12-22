#include "vex/exec/eval.hpp"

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

} // namespace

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
