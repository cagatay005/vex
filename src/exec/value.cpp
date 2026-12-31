#include "vex/exec/value.hpp"

#include "vex/json/extract.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>

namespace vex::exec {

namespace {

constexpr double kTwo53 = 9007199254740992.0;
constexpr double kTwo64 = 18446744073709551616.0;

} // namespace

Num Num::of_double(double d) noexcept {
    Num n;
    n.value = d;
    const double m = std::fabs(d);
    // Every double above 2^52 is an integer, so no fractional check is needed.
    if (m > kTwo53 && m < kTwo64) {
        n.wide = static_cast<std::uint64_t>(m);
    }
    return n;
}

Num Num::of_integer(bool negative, std::uint64_t magnitude) noexcept {
    Num n;
    const double m = static_cast<double>(magnitude);
    n.value = negative ? -m : m;
    if (magnitude > (std::uint64_t{1} << 53)) {
        n.wide = magnitude;
    }
    return n;
}

int compare_num(const Num& a, const Num& b) noexcept {
    if (a.wide == 0 && b.wide == 0) {
        return a.value < b.value ? -1 : (a.value > b.value ? 1 : 0);
    }
    if (a.wide != 0 && b.wide != 0) {
        const bool na = a.value < 0;
        const bool nb = b.value < 0;
        if (na != nb) {
            return na ? -1 : 1;
        }
        const int c = a.wide < b.wide ? -1 : (a.wide > b.wide ? 1 : 0);
        return na ? -c : c;
    }
    // Exactly one side is a wide integer, with magnitude in (2^53, 2^64). By the
    // invariant the other side's magnitude is at most 2^53 or at least 2^64.
    const Num& w = a.wide != 0 ? a : b;
    const Num& o = a.wide != 0 ? b : a;
    int c; // order of w relative to o
    if (std::fabs(o.value) >= kTwo64) {
        c = o.value > 0 ? -1 : 1;
    } else if (std::isnan(o.value)) {
        c = 0;
    } else {
        c = w.value > 0 ? 1 : -1;
    }
    return a.wide != 0 ? c : -c;
}

bool parse_num(std::string_view text, Num& out) noexcept {
    double d;
    if (!json::parse_number(text, d)) {
        return false;
    }
    bool negative = false;
    std::uint64_t magnitude = 0;
    if (std::fabs(d) >= kTwo53 && json::parse_integer(text, negative, magnitude) &&
        magnitude > (std::uint64_t{1} << 53)) {
        out = Num::of_integer(negative, magnitude);
    } else {
        out = Num::of_double(d);
    }
    return true;
}

const char* type_name(Type type) noexcept {
    switch (type) {
    case Type::Null:
        return "null";
    case Type::Bool:
        return "bool";
    case Type::Number:
        return "number";
    case Type::String:
        return "string";
    }
    return "?";
}

Cell Cell::from(const Value& v) {
    Cell c;
    c.type = v.type;
    c.boolean = v.boolean;
    c.number = v.number;
    c.wide = v.wide;
    if (v.type == Type::String) {
        c.text.assign(v.text);
    }
    return c;
}

Value Cell::view() const noexcept {
    Value v;
    v.type = type;
    v.boolean = boolean;
    v.number = number;
    v.wide = wide;
    if (type == Type::String) {
        v.text = text;
    }
    return v;
}

Truth truth(const Value& v) noexcept {
    switch (v.type) {
    case Type::Null:
        return Truth::Unknown;
    case Type::Bool:
        return v.boolean ? Truth::True : Truth::False;
    case Type::Number:
        return v.number != 0.0 ? Truth::True : Truth::False;
    case Type::String:
        return v.text.empty() ? Truth::False : Truth::True;
    }
    return Truth::Unknown;
}

bool to_num(const Value& v, Num& out) noexcept {
    if (v.type == Type::Number) {
        out = v.num();
        return true;
    }
    if (v.type == Type::String) {
        return parse_num(v.text, out);
    }
    return false;
}

bool to_number(const Value& v, double& out) noexcept {
    if (v.type == Type::Number) {
        out = v.number;
        return true;
    }
    if (v.type == Type::String) {
        return json::parse_number(v.text, out);
    }
    return false;
}

namespace {

int three_way(std::string_view a, std::string_view b) noexcept {
    const int c = a.compare(b);
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

int type_rank(const Value& v) noexcept {
    if (v.sorts_as_number()) {
        return 1;
    }
    switch (v.type) {
    case Type::Bool:
        return 0;
    case Type::Number:
        return 1;
    case Type::String:
        return 2;
    case Type::Null:
        break;
    }
    return 3;
}

} // namespace

bool compare(const Value& a, const Value& b, int& order) noexcept {
    if (a.type == Type::Null || b.type == Type::Null) {
        return false;
    }
    if (a.type == Type::Bool || b.type == Type::Bool) {
        if (a.type != b.type) {
            return false;
        }
        order = static_cast<int>(a.boolean) - static_cast<int>(b.boolean);
        return true;
    }
    if (a.type == Type::String && b.type == Type::String) {
        order = three_way(a.text, b.text);
        return true;
    }
    Num x;
    Num y;
    if (to_num(a, x) && to_num(b, y)) {
        order = compare_num(x, y);
        return true;
    }
    return false;
}

int sort_compare(const Value& a, const Value& b) noexcept {
    const int ra = type_rank(a);
    const int rb = type_rank(b);
    if (ra != rb) {
        return ra < rb ? -1 : 1;
    }
    if (a.sorts_as_number()) {
        return compare_num(a.num(), b.num());
    }
    switch (a.type) {
    case Type::Bool:
        return static_cast<int>(a.boolean) - static_cast<int>(b.boolean);
    case Type::Number:
        return compare_num(a.num(), b.num());
    case Type::String:
        return three_way(a.text, b.text);
    case Type::Null:
        break;
    }
    return 0;
}

std::string format_number(double v) {
    if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 1e15) {
        char buf[32];
        const auto res = std::to_chars(buf, buf + sizeof buf, static_cast<long long>(v));
        return std::string(buf, res.ptr);
    }
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof buf, v);
    return std::string(buf, res.ptr);
}

std::string format_number_display(double v) {
    if (!std::isfinite(v) || std::fabs(v) >= 1e15 || (v != 0 && std::fabs(v) < 1e-6)) {
        return format_number(v);
    }
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.6f", v);
    std::string s = buf;
    while (!s.empty() && s.back() == '0') {
        s.pop_back();
    }
    if (!s.empty() && s.back() == '.') {
        s.pop_back();
    }
    if (s == "-0") {
        s = "0";
    }
    return s;
}

std::string format_num(const Num& n) {
    if (n.wide == 0) {
        return format_number(n.value);
    }
    char buf[32];
    const auto res = std::to_chars(buf, buf + sizeof buf, n.wide);
    return (n.value < 0 ? "-" : "") + std::string(buf, res.ptr);
}

std::string format_num_display(const Num& n) {
    return n.wide == 0 ? format_number_display(n.value) : format_num(n);
}

void append_text(const Value& v, std::string& out) {
    switch (v.type) {
    case Type::Null:
        break;
    case Type::Bool:
        out += v.boolean ? "true" : "false";
        break;
    case Type::Number:
        out += format_num(v.num());
        break;
    case Type::String:
        out.append(v.text);
        break;
    }
}

} // namespace vex::exec
