#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace vex::exec {

enum class Type : std::uint8_t { Null, Bool, Number, String };

const char* type_name(Type type) noexcept;

// A number. Doubles hold every integer up to 2^53 exactly; beyond that, distinct
// integers such as 64-bit IDs would collapse into one double. So an integer whose
// magnitude is above 2^53 and below 2^64 also keeps its exact magnitude in `wide`
// (the sign is the sign of `value`, which holds the nearest double). `wide` is 0
// for every other number.
//
// Invariant: every number that is an integer in that range has `wide` set, however
// it was made (read exactly from the input, or computed as a double). Two numbers
// are therefore equal exactly when both `value` and `wide` are equal.
struct Num {
    double value = 0.0;
    std::uint64_t wide = 0;

    static Num of_double(double d) noexcept;                             // keeps the invariant
    static Num of_integer(bool negative, std::uint64_t magnitude) noexcept; // exact
    bool operator==(const Num& o) const noexcept { return value == o.value && wide == o.wide; }
};

// Exact three-way comparison (-1/0/1). NaN compares equal to everything.
int compare_num(const Num& a, const Num& b) noexcept;

// Parses a JSON number exactly: integers below 2^64 in magnitude keep every digit.
bool parse_num(std::string_view text, Num& out) noexcept;

// Non-owning runtime value. String views point into the mapped file or into a
// scratch buffer that outlives the current row.
struct Value {
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::uint64_t wide = 0; // see Num
    std::string_view text;

    static Value null() noexcept { return {}; }
    static Value of_bool(bool b) noexcept {
        Value v;
        v.type = Type::Bool;
        v.boolean = b;
        return v;
    }
    static Value of_number(double n) noexcept { return of_num(Num::of_double(n)); }
    static Value of_num(const Num& n) noexcept {
        Value v;
        v.type = Type::Number;
        v.number = n.value;
        v.wide = n.wide;
        return v;
    }
    Num num() const noexcept { return Num{number, wide}; }
    static Value of_string(std::string_view s) noexcept {
        Value v;
        v.type = Type::String;
        v.text = s;
        return v;
    }
    // Text such as 007 in a CSV column, where 10 is a number: it stays text, but
    // ORDER BY has to place it among the numbers. For strings `boolean` marks this and
    // `number`/`wide` hold the value; Cell keeps them.
    static Value of_padded_number(std::string_view s, const Num& n) noexcept {
        Value v = of_num(n);
        v.type = Type::String;
        v.boolean = true;
        v.text = s;
        return v;
    }
    bool sorts_as_number() const noexcept {
        return type == Type::Number || (type == Type::String && boolean);
    }
};

// Owning value, used for group keys and result rows.
struct Cell {
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::uint64_t wide = 0; // see Num
    std::string text;

    static Cell from(const Value& v);
    Value view() const noexcept;
    Num num() const noexcept { return Num{number, wide}; }
};

// Three-valued logic: NULL makes a condition Unknown, which WHERE treats as false.
enum class Truth { False, True, Unknown };

Truth truth(const Value& v) noexcept;

// Numbers are numbers; strings convert when the whole string is a JSON number, also
// one with leading zeros ("500" -> 500, "08" -> 8). Bools and NULL do not convert. to_num keeps large integers exact;
// to_number gives the double used for arithmetic.
bool to_num(const Value& v, Num& out) noexcept;
bool to_number(const Value& v, double& out) noexcept;

// Comparison rules (documented in docs/QUERY.md):
//  * NULL on either side          -> not comparable (result NULL)
//  * both bool / both string      -> natural order (strings: byte-wise)
//  * both convertible to number   -> numeric order
//  * anything else                -> not comparable for <,<=,>,>=; never equal
// Returns -1/0/1 in `order`; false when not comparable.
bool compare(const Value& a, const Value& b, int& order) noexcept;

// Total order used by ORDER BY: false < true < numbers < strings < NULL. Zero-padded
// CSV values (Value::of_padded_number) count as numbers here.
// (ORDER BY additionally keeps NULLs last when sorting descending.)
int sort_compare(const Value& a, const Value& b) noexcept;

// Shortest text that reads back to the same double; integers print without ".0".
std::string format_number(double v);
// Rounded for humans: at most 6 decimals, trailing zeros removed.
std::string format_number_display(double v);
// The same, but integers beyond 2^53 print every digit.
std::string format_num(const Num& n);
std::string format_num_display(const Num& n);

// Text form used by regex/LIKE/CONTAINS on non-string values. Appends to `out`.
void append_text(const Value& v, std::string& out);

} // namespace vex::exec
