#include "vex/exec/value.hpp"

#include "vex/json/extract.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>

namespace vex::exec {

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

int three_way(double a, double b) noexcept { return a < b ? -1 : (a > b ? 1 : 0); }

int three_way(std::string_view a, std::string_view b) noexcept {
    const int c = a.compare(b);
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

int type_rank(const Value& v) noexcept {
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
    double x;
    double y;
    if (to_number(a, x) && to_number(b, y)) {
        order = three_way(x, y);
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
    switch (a.type) {
    case Type::Bool:
        return static_cast<int>(a.boolean) - static_cast<int>(b.boolean);
    case Type::Number:
        return three_way(a.number, b.number);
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

void append_text(const Value& v, std::string& out) {
    switch (v.type) {
    case Type::Null:
        break;
    case Type::Bool:
        out += v.boolean ? "true" : "false";
        break;
    case Type::Number:
        out += format_number(v.number);
        break;
    case Type::String:
        out.append(v.text);
        break;
    }
}

} // namespace vex::exec
