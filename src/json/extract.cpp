#include "vex/json/extract.hpp"

#include "vex/simd/newline.hpp"

#include <charconv>
#include <cstring>

namespace vex::json {

const char* value_type_name(ValueType type) noexcept {
    switch (type) {
    case ValueType::Missing:
        return "missing";
    case ValueType::Null:
        return "null";
    case ValueType::Bool:
        return "bool";
    case ValueType::Number:
        return "number";
    case ValueType::String:
        return "string";
    case ValueType::Object:
        return "object";
    case ValueType::Array:
        return "array";
    }
    return "?";
}

// ---------------------------------------------------------------- scanners

namespace scan {

const char* quote_or_backslash_scalar(const char* p, const char* end) noexcept {
    for (; p < end; ++p) {
        if (*p == '"' || *p == '\\') {
            return p;
        }
    }
    return end;
}

const char* structural_scalar(const char* p, const char* end) noexcept {
    for (; p < end; ++p) {
        const char c = *p;
        if (c == '"' || c == '{' || c == '}' || c == '[' || c == ']') {
            return p;
        }
    }
    return end;
}

const char* quote_or_backslash(const char* p, const char* end) noexcept {
    return simd::active_isa() == simd::Isa::Avx2 ? quote_or_backslash_avx2(p, end)
                                                 : quote_or_backslash_scalar(p, end);
}

const char* structural(const char* p, const char* end) noexcept {
    return simd::active_isa() == simd::Isa::Avx2 ? structural_avx2(p, end)
                                                 : structural_scalar(p, end);
}

} // namespace scan

// ---------------------------------------------------------------- field set

FieldSet::FieldSet(const std::vector<std::vector<std::string>>& paths) {
    nodes_.emplace_back(); // root
    for (std::size_t i = 0; i < paths.size(); ++i) {
        std::uint32_t node = 0;
        for (const auto& part : paths[i]) {
            std::uint32_t next = 0;
            for (const std::uint32_t child : nodes_[node].children) {
                if (nodes_[child].name == part) {
                    next = child;
                    break;
                }
            }
            if (next == 0) {
                next = static_cast<std::uint32_t>(nodes_.size());
                Node created;
                created.name = part;
                nodes_.push_back(std::move(created));
                nodes_[node].children.push_back(next);
            }
            node = next;
        }
        nodes_[node].slot = static_cast<int>(i);
    }
    slot_count_ = paths.size();
}

// ---------------------------------------------------------------- extractor

namespace {

using ScanFn = const char* (*)(const char*, const char*) noexcept;

inline bool is_space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

inline const char* skip_space(const char* p, const char* end) noexcept {
    while (p < end && is_space(*p)) {
        ++p;
    }
    return p;
}

inline bool is_delimiter(char c) noexcept { return c == ',' || c == '}' || c == ']' || is_space(c); }

class LineParser {
public:
    LineParser(const FieldSet& fields, RawValue* out, std::string& scratch, ScanFn quote_scan,
               ScanFn structural_scan)
        : nodes_(fields.nodes()), out_(out), scratch_(scratch), remaining_(fields.size()),
          quote_scan_(quote_scan), structural_scan_(structural_scan) {}

    LineStatus run(std::string_view line) {
        const char* end = line.data() + line.size();
        const char* p = skip_space(line.data(), end);
        if (p == end) {
            return LineStatus::Empty;
        }
        if (*p != '{') {
            return LineStatus::Malformed;
        }
        if (remaining_ == 0) {
            return LineStatus::Ok;
        }
        return parse_object(p, end, 0) != nullptr ? LineStatus::Ok : LineStatus::Malformed;
    }

private:
    // p points at the opening quote; returns the closing quote or nullptr.
    const char* string_end(const char* p, const char* end, bool& escaped) const noexcept {
        ++p;
        escaped = false;
        while (true) {
            const char* q = quote_scan_(p, end);
            if (q == end) {
                return nullptr;
            }
            if (*q == '"') {
                return q;
            }
            escaped = true;
            if (end - q < 2) {
                return nullptr; // backslash is the last byte
            }
            p = q + 2; // skip the escaped character
        }
    }

    // p points at '{' or '['; returns one past the matching bracket or nullptr.
    const char* skip_container(const char* p, const char* end) const noexcept {
        int depth = 0;
        while (true) {
            const char* q = structural_scan_(p, end);
            if (q == end) {
                return nullptr;
            }
            const char c = *q;
            if (c == '"') {
                bool escaped;
                const char* close = string_end(q, end, escaped);
                if (close == nullptr) {
                    return nullptr;
                }
                p = close + 1;
                continue;
            }
            depth += (c == '{' || c == '[') ? 1 : -1;
            p = q + 1;
            if (depth == 0) {
                return p;
            }
            if (depth < 0) {
                return nullptr;
            }
        }
    }

    const char* scalar_end(const char* p, const char* end) const noexcept {
        while (p < end && !is_delimiter(*p)) {
            ++p;
        }
        return p;
    }

    static bool literal_at(const char* p, const char* end, const char* word, std::size_t n) {
        return static_cast<std::size_t>(end - p) >= n && std::memcmp(p, word, n) == 0 &&
               (p + n == end || is_delimiter(p[n]));
    }

    // Reads (or skips) the value at p. If `node` has children and the value is an
    // object, descends into it. Returns one past the value or nullptr.
    const char* value(const char* p, const char* end, int node, RawValue& v) {
        switch (*p) {
        case '"': {
            const char* close = string_end(p, end, v.escaped);
            if (close == nullptr) {
                return nullptr;
            }
            v.type = ValueType::String;
            v.raw = std::string_view(p + 1, static_cast<std::size_t>(close - p - 1));
            return close + 1;
        }
        case '{': {
            const char* after = (node >= 0 && !nodes_[static_cast<std::size_t>(node)].children.empty())
                                    ? parse_object(p, end, static_cast<std::size_t>(node))
                                    : skip_container(p, end);
            if (after == nullptr) {
                return nullptr;
            }
            v.type = ValueType::Object;
            v.raw = std::string_view(p, static_cast<std::size_t>(after - p));
            return after;
        }
        case '[': {
            const char* after = skip_container(p, end);
            if (after == nullptr) {
                return nullptr;
            }
            v.type = ValueType::Array;
            v.raw = std::string_view(p, static_cast<std::size_t>(after - p));
            return after;
        }
        case 't':
        case 'f':
            if (literal_at(p, end, "true", 4) || literal_at(p, end, "false", 5)) {
                const std::size_t n = *p == 't' ? 4 : 5;
                v.type = ValueType::Bool;
                v.raw = std::string_view(p, n);
                return p + n;
            }
            return nullptr;
        case 'n':
            if (literal_at(p, end, "null", 4)) {
                v.type = ValueType::Null;
                v.raw = std::string_view(p, 4);
                return p + 4;
            }
            return nullptr;
        default: {
            const char* after = scalar_end(p, end);
            if (after == p) {
                return nullptr;
            }
            v.type = ValueType::Number;
            v.raw = std::string_view(p, static_cast<std::size_t>(after - p));
            return after;
        }
        }
    }

    int find_child(std::size_t node, std::string_view key, bool escaped) {
        const auto& children = nodes_[node].children;
        if (children.empty()) {
            return -1;
        }
        if (escaped) {
            scratch_.clear();
            if (!unescape(key, scratch_)) {
                return -1;
            }
            key = scratch_;
        }
        for (const std::uint32_t child : children) {
            if (nodes_[child].name == key) {
                return static_cast<int>(child);
            }
        }
        return -1;
    }

    // p points at '{'. Returns one past the closing '}' (or the stop position once
    // all fields were found), nullptr if malformed.
    const char* parse_object(const char* p, const char* end, std::size_t node) {
        p = skip_space(p + 1, end);
        if (p < end && *p == '}') {
            return p + 1;
        }
        while (true) {
            if (p >= end || *p != '"') {
                return nullptr;
            }
            bool key_escaped;
            const char* key_close = string_end(p, end, key_escaped);
            if (key_close == nullptr) {
                return nullptr;
            }
            const std::string_view key(p + 1, static_cast<std::size_t>(key_close - p - 1));
            p = skip_space(key_close + 1, end);
            if (p >= end || *p != ':') {
                return nullptr;
            }
            p = skip_space(p + 1, end);
            if (p >= end) {
                return nullptr;
            }

            const int child = find_child(node, key, key_escaped);
            RawValue v;
            p = value(p, end, child, v);
            if (p == nullptr) {
                return nullptr;
            }
            if (remaining_ == 0) {
                return p; // finished inside a nested object
            }
            if (child >= 0) {
                const int slot = nodes_[static_cast<std::size_t>(child)].slot;
                if (slot >= 0 && out_[slot].type == ValueType::Missing) {
                    out_[slot] = v;
                    if (--remaining_ == 0) {
                        return p; // lazy: stop as soon as everything was found
                    }
                }
            }

            p = skip_space(p, end);
            if (p >= end) {
                return nullptr;
            }
            if (*p == '}') {
                return p + 1;
            }
            if (*p != ',') {
                return nullptr;
            }
            p = skip_space(p + 1, end);
        }
    }

    const std::vector<FieldSet::Node>& nodes_;
    RawValue* out_;
    std::string& scratch_;
    std::size_t remaining_;
    ScanFn quote_scan_;
    ScanFn structural_scan_;
};

} // namespace

Extractor::Extractor(const FieldSet& fields) : fields_(fields) {}

LineStatus Extractor::extract(std::string_view line, RawValue* out) {
    for (std::size_t i = 0; i < fields_.size(); ++i) {
        out[i] = RawValue{};
    }
    const bool avx2 = simd::active_isa() == simd::Isa::Avx2;
    LineParser parser(fields_, out, key_scratch_,
                      avx2 ? scan::quote_or_backslash_avx2 : scan::quote_or_backslash_scalar,
                      avx2 ? scan::structural_avx2 : scan::structural_scalar);
    return parser.run(line);
}

// ---------------------------------------------------------------- strings

namespace {

int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool read_hex4(std::string_view s, std::size_t at, unsigned& out) noexcept {
    if (at + 4 > s.size()) {
        return false;
    }
    out = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const int h = hex_value(s[at + i]);
        if (h < 0) {
            return false;
        }
        out = out * 16 + static_cast<unsigned>(h);
    }
    return true;
}

void append_utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

} // namespace

bool unescape(std::string_view s, std::string& out) {
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c != '\\') {
            out += c;
            continue;
        }
        if (++i >= s.size()) {
            return false;
        }
        switch (s[i]) {
        case '"':
            out += '"';
            break;
        case '\\':
            out += '\\';
            break;
        case '/':
            out += '/';
            break;
        case 'b':
            out += '\b';
            break;
        case 'f':
            out += '\f';
            break;
        case 'n':
            out += '\n';
            break;
        case 'r':
            out += '\r';
            break;
        case 't':
            out += '\t';
            break;
        case 'u': {
            unsigned cp;
            if (!read_hex4(s, i + 1, cp)) {
                return false;
            }
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF) { // high surrogate, expect \uDC00-\uDFFF
                unsigned low;
                if (i + 2 < s.size() && s[i + 1] == '\\' && s[i + 2] == 'u' &&
                    read_hex4(s, i + 3, low) && low >= 0xDC00 && low <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    i += 6;
                } else {
                    return false;
                }
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                return false;
            }
            append_utf8(out, cp);
            break;
        }
        default:
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------- numbers

namespace {

constexpr double kPow10[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                             1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                             1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

// Validates the JSON number grammar first: from_chars alone would also accept
// "nan", "inf" and "1.", which are not JSON numbers.
bool is_json_number(std::string_view t) noexcept {
    std::size_t i = 0;
    const std::size_t n = t.size();
    auto digits = [&] {
        const std::size_t start = i;
        while (i < n && t[i] >= '0' && t[i] <= '9') {
            ++i;
        }
        return i > start;
    };
    if (i < n && t[i] == '-') {
        ++i;
    }
    if (!digits()) {
        return false;
    }
    if (i < n && t[i] == '.') {
        ++i;
        if (!digits()) {
            return false;
        }
    }
    if (i < n && (t[i] == 'e' || t[i] == 'E')) {
        ++i;
        if (i < n && (t[i] == '+' || t[i] == '-')) {
            ++i;
        }
        if (!digits()) {
            return false;
        }
    }
    return i == n;
}

bool parse_number_slow(std::string_view text, double& out) noexcept {
    if (!is_json_number(text)) {
        return false;
    }
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto res = std::from_chars(begin, end, out); // out of range (1e999) fails
    return res.ec == std::errc{} && res.ptr == end;
}

} // namespace

// Clinger's fast path: a decimal with at most 19 digits whose integer mantissa fits
// in 53 bits and whose power of ten is at most 22 is converted exactly by a single
// multiplication or division, because both operands are exact doubles.
bool parse_number(std::string_view text, double& out) noexcept {
    const char* p = text.data();
    const char* end = p + text.size();
    if (p == end) {
        return false;
    }
    const bool negative = *p == '-';
    if (negative && ++p == end) {
        return false;
    }

    std::uint64_t mantissa = 0;
    int digits = 0;
    int exponent = 0;
    const char* digits_start = p;
    while (p < end && *p >= '0' && *p <= '9') {
        mantissa = mantissa * 10 + static_cast<std::uint64_t>(*p - '0');
        ++digits;
        ++p;
    }
    if (p == digits_start) {
        return false;
    }
    if (p < end && *p == '.') {
        ++p;
        const char* frac_start = p;
        while (p < end && *p >= '0' && *p <= '9') {
            mantissa = mantissa * 10 + static_cast<std::uint64_t>(*p - '0');
            ++digits;
            --exponent;
            ++p;
        }
        if (p == frac_start) {
            return false;
        }
    }
    if (p != end || digits > 19 || mantissa > (std::uint64_t{1} << 53) || exponent < -22) {
        return parse_number_slow(text, out); // exponents, long numbers, junk
    }
    double value = static_cast<double>(mantissa);
    if (exponent < 0) {
        value /= kPow10[-exponent];
    }
    out = negative ? -value : value;
    return true;
}

bool parse_integer(std::string_view text, bool& negative, std::uint64_t& magnitude) noexcept {
    if (!is_json_number(text)) {
        return false;
    }
    std::size_t i = 0;
    negative = text[0] == '-';
    i += negative ? 1 : 0;
    // Significant digits (integer and fraction part), then the power of ten.
    std::string_view int_part;
    std::string_view frac_part;
    const std::size_t int_start = i;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
        ++i;
    }
    int_part = text.substr(int_start, i - int_start);
    if (i < text.size() && text[i] == '.') {
        const std::size_t frac_start = ++i;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            ++i;
        }
        frac_part = text.substr(frac_start, i - frac_start);
    }
    long long exponent = 0;
    if (i < text.size()) { // 'e' or 'E'
        ++i;
        const bool exp_negative = text[i] == '-';
        if (text[i] == '+' || text[i] == '-') {
            ++i;
        }
        for (; i < text.size(); ++i) {
            if (exponent < 100000) { // larger exponents cannot give a 64-bit integer
                exponent = exponent * 10 + (text[i] - '0');
            }
        }
        exponent = exp_negative ? -exponent : exponent;
    }
    exponent -= static_cast<long long>(frac_part.size());

    // Value = digits * 10^exponent. Leading zeros do not count; trailing zeros
    // move into the exponent so that "1500e-2" is recognised as 15.
    std::size_t total = int_part.size() + frac_part.size();
    auto digit_at = [&](std::size_t k) {
        return k < int_part.size() ? int_part[k] : frac_part[k - int_part.size()];
    };
    while (total > 0 && digit_at(total - 1) == '0' && exponent < 0) {
        --total;
        ++exponent;
    }
    if (exponent < 0) {
        // A non-zero digit remains below the decimal point: not an integer,
        // unless every digit is zero (the value is 0).
        for (std::size_t k = 0; k < total; ++k) {
            if (digit_at(k) != '0') {
                return false;
            }
        }
        magnitude = 0;
        return true;
    }
    constexpr std::uint64_t kMax = ~std::uint64_t{0};
    std::uint64_t v = 0;
    for (std::size_t k = 0; k < total; ++k) {
        const auto d = static_cast<std::uint64_t>(digit_at(k) - '0');
        if (v > (kMax - d) / 10) {
            return false;
        }
        v = v * 10 + d;
    }
    for (long long e = 0; e < exponent && v != 0; ++e) {
        if (v > kMax / 10) {
            return false;
        }
        v *= 10;
    }
    magnitude = v;
    return true;
}

} // namespace vex::json
