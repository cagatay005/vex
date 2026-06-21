#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace vex::exec {

enum class Type : std::uint8_t { Null, Bool, Number, String };

const char* type_name(Type type) noexcept;

// Non-owning runtime value. String views point into the mapped file or into a
// scratch buffer that outlives the current row.
struct Value {
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string_view text;

    static Value null() noexcept { return {}; }
    static Value of_bool(bool b) noexcept {
        Value v;
        v.type = Type::Bool;
        v.boolean = b;
        return v;
    }
    static Value of_number(double n) noexcept {
        Value v;
        v.type = Type::Number;
        v.number = n;
        return v;
    }
    static Value of_string(std::string_view s) noexcept {
        Value v;
        v.type = Type::String;
        v.text = s;
        return v;
    }
};

// Owning value, used for group keys and result rows.
struct Cell {
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string text;

    static Cell from(const Value& v);
    Value view() const noexcept;
};

// Three-valued logic: NULL makes a condition Unknown, which WHERE treats as false.
enum class Truth { False, True, Unknown };

Truth truth(const Value& v) noexcept;

// Numbers are numbers; strings convert when the whole string is a JSON number
// ("500" -> 500). Bools and NULL do not convert.
bool to_number(const Value& v, double& out) noexcept;

// Comparison rules (documented in docs/QUERY.md):
//  * NULL on either side          -> not comparable (result NULL)
//  * both bool / both string      -> natural order (strings: byte-wise)
//  * both convertible to number   -> numeric order
//  * anything else                -> not comparable for <,<=,>,>=; never equal
// Returns -1/0/1 in `order`; false when not comparable.
bool compare(const Value& a, const Value& b, int& order) noexcept;

// Total order used by ORDER BY: false < true < numbers < strings < NULL.
// (ORDER BY additionally keeps NULLs last when sorting descending.)
int sort_compare(const Value& a, const Value& b) noexcept;

// Shortest text that reads back to the same double; integers print without ".0".
std::string format_number(double v);
// Rounded for humans: at most 6 decimals, trailing zeros removed.
std::string format_number_display(double v);

// Text form used by regex/LIKE/CONTAINS on non-string values. Appends to `out`.
void append_text(const Value& v, std::string& out);

} // namespace vex::exec
