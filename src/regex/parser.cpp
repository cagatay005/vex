#include "vex/regex/internal.hpp"
#include "vex/util/platform.hpp"
#include "vex/regex/regex.hpp"

#include <algorithm>

namespace vex::regex::detail {

void CharClass::negate() {
    for (int i = 0; i < 2; ++i) { // bytes 0x00-0x7F live in the first two words
        ascii.bits[static_cast<std::size_t>(i)] = ~ascii.bits[static_cast<std::size_t>(i)];
    }
    ascii.bits[2] = 0;
    ascii.bits[3] = 0;
    switch (multi) {
    case Multi::None:
        multi = Multi::All;
        break;
    case Multi::All:
        multi = Multi::None;
        break;
    case Multi::Only:
        multi = Multi::AllExcept;
        break;
    case Multi::AllExcept:
        multi = Multi::Only;
        break;
    }
}

namespace {

constexpr int kMaxRepeat = 1000;

Ast make_class(const CharClass& cls) {
    Ast a;
    a.kind = Ast::Kind::Class;
    a.cls = cls;
    return a;
}

std::size_t utf8_length(unsigned char lead) noexcept {
    if (lead < 0x80) {
        return 1;
    }
    if (lead >= 0xC0 && lead <= 0xDF) {
        return 2;
    }
    if (lead >= 0xE0 && lead <= 0xEF) {
        return 3;
    }
    if (lead >= 0xF0 && lead <= 0xF7) {
        return 4;
    }
    return 1; // stray continuation or invalid byte: a unit on its own
}

void fold_case(ByteSet& set) {
    for (unsigned c = 'a'; c <= 'z'; ++c) {
        const auto lo = static_cast<unsigned char>(c);
        const auto up = static_cast<unsigned char>(c - 32);
        if (set.has(lo) || set.has(up)) {
            set.add(lo);
            set.add(up);
        }
    }
}

ByteSet digit_set() {
    ByteSet s;
    s.add_range('0', '9');
    return s;
}

ByteSet word_set() {
    ByteSet s;
    s.add_range('a', 'z');
    s.add_range('A', 'Z');
    s.add_range('0', '9');
    s.add('_');
    return s;
}

ByteSet space_set() {
    ByteSet s;
    for (const char c : {' ', '\t', '\n', '\r', '\f', '\v'}) {
        s.add(static_cast<unsigned char>(c));
    }
    return s;
}

class Parser {
public:
    explicit Parser(std::string_view p) : p_(p) {}

    ParsedRegex run() {
        ParsedRegex out;
        if (p_.substr(0, 4) == "(?i)") {
            out.case_insensitive = true;
            ci_ = true;
            pos_ = 4;
        }
        while (true) {
            TopAlternative alt;
            if (peek() == '^') {
                alt.anchored_start = true;
                ++pos_;
            }
            alt.ast = sequence(true, alt.anchored_end);
            out.alternatives.push_back(std::move(alt));
            if (at_end()) {
                break;
            }
            if (peek() == '|') {
                ++pos_;
                continue;
            }
            if (peek() == ')') {
                fail("unmatched ')'");
            }
            fail("unexpected character");
        }
        return out;
    }

private:
    bool at_end() const noexcept { return pos_ >= p_.size(); }
    char peek() const noexcept { return at_end() ? '\0' : p_[pos_]; }

    [[noreturn]] void fail(const std::string& message) const { throw RegexError(message, pos_); }

    static constexpr int kMaxGroupNesting = 64;
    int groups_ = 0; // currently open groups

    // Concatenation up to '|', ')' or the end. At top level a '$' may end it.
    Ast sequence(bool top_level, bool& anchored_end) {
        Ast seq;
        seq.kind = Ast::Kind::Concat;
        while (!at_end() && peek() != '|' && peek() != ')') {
            if (peek() == '$') {
                const bool last = pos_ + 1 == p_.size() || p_[pos_ + 1] == '|' ||
                                  (p_[pos_ + 1] == ')' && !top_level);
                if (!top_level || !last) {
                    fail("'$' is only supported at the end of the pattern or of a top-level "
                         "alternative");
                }
                anchored_end = true;
                ++pos_;
                break;
            }
            if (peek() == '^') {
                fail("'^' is only supported at the start of the pattern or of a top-level "
                     "alternative");
            }
            seq.children.push_back(repeat());
        }
        if (seq.children.size() == 1) {
            return std::move(seq.children[0]);
        }
        if (seq.children.empty()) {
            return Ast{};
        }
        return seq;
    }

    Ast alternation() {
        Ast alt;
        alt.kind = Ast::Kind::Alternate;
        bool unused = false;
        alt.children.push_back(sequence(false, unused));
        while (peek() == '|') {
            ++pos_;
            alt.children.push_back(sequence(false, unused));
        }
        return alt.children.size() == 1 ? std::move(alt.children[0]) : alt;
    }

    bool parse_int(int& out) {
        const std::size_t start = pos_;
        long v = 0;
        while (!at_end() && peek() >= '0' && peek() <= '9') {
            v = v * 10 + (peek() - '0');
            if (v > 100000) {
                v = 100000;
            }
            ++pos_;
        }
        out = static_cast<int>(v);
        return pos_ > start;
    }

    // Tries to read {n}, {n,} or {n,m}; restores the position if it is not one.
    bool counted(int& min, int& max) {
        const std::size_t save = pos_;
        ++pos_; // '{'
        if (!parse_int(min)) {
            pos_ = save;
            return false;
        }
        max = min;
        if (peek() == ',') {
            ++pos_;
            if (!parse_int(max)) {
                max = -1;
            }
        }
        if (peek() != '}') {
            pos_ = save;
            return false;
        }
        ++pos_;
        if (min > kMaxRepeat || max > kMaxRepeat) {
            pos_ = save;
            fail("repetition count above 1000");
        }
        if (max >= 0 && max < min) {
            pos_ = save;
            fail("invalid repetition range");
        }
        return true;
    }

    Ast repeat() {
        Ast atom_ast = atom();
        bool quantified = false;
        while (!at_end()) {
            int min = 0;
            int max = -1;
            const char c = peek();
            if (c == '*') {
                ++pos_;
            } else if (c == '+') {
                min = 1;
                ++pos_;
            } else if (c == '?') {
                max = 1;
                ++pos_;
            } else if (c == '{' && counted(min, max)) {
                // parsed
            } else {
                break;
            }
            if (quantified) {
                --pos_;
                fail("nothing to repeat");
            }
            quantified = true;
            if (peek() == '?') {
                ++pos_; // lazy quantifier: same yes/no answer
            }
            Ast r;
            r.kind = Ast::Kind::Repeat;
            r.min = min;
            r.max = max;
            r.children.push_back(std::move(atom_ast));
            atom_ast = std::move(r);
        }
        return atom_ast;
    }

    CharClass literal_byte(unsigned char b) const {
        CharClass cls;
        if (b < 0x80) {
            cls.ascii.add(b);
            if (ci_) {
                fold_case(cls.ascii);
            }
        } else {
            cls.multi = CharClass::Multi::Only;
            cls.sequences.emplace_back(1, static_cast<char>(b));
        }
        return cls;
    }

    Ast atom() {
        const std::size_t start = pos_;
        const char c = peek();
        switch (c) {
        case '(': {
            // Every later pass walks the AST recursively: bound the nesting.
            if (++groups_ > kMaxGroupNesting) {
                fail("groups are nested too deeply (more than " + std::to_string(kMaxGroupNesting) +
                     " levels)");
            }
            ++pos_;
            if (peek() == '?') {
                if (p_.substr(pos_, 2) != "?:") {
                    fail("unsupported group syntax (only (?: ) and a leading (?i))");
                }
                pos_ += 2;
            }
            Ast inner = alternation();
            if (peek() != ')') {
                pos_ = start;
                fail("missing ')'");
            }
            ++pos_;
            --groups_;
            return inner;
        }
        case '[':
            return make_class(bracket());
        case '.': {
            ++pos_;
            CharClass any;
            any.negate(); // everything
            return make_class(any);
        }
        case '\\':
            return make_class(escape(false));
        case '*':
        case '+':
        case '?':
            fail("nothing to repeat");
        default:
            break;
        }
        // Literal byte or a whole UTF-8 sequence, so a quantifier applies to the code point.
        const auto lead = static_cast<unsigned char>(c);
        const std::size_t len = utf8_length(lead);
        if (len > 1 && pos_ + len <= p_.size()) {
            bool valid = true;
            for (std::size_t i = 1; i < len; ++i) {
                const auto b = static_cast<unsigned char>(p_[pos_ + i]);
                valid = valid && (b & 0xC0) == 0x80;
            }
            if (valid) {
                CharClass cls;
                cls.multi = CharClass::Multi::Only;
                cls.sequences.emplace_back(p_.substr(pos_, len));
                pos_ += len;
                return make_class(cls);
            }
        }
        ++pos_;
        return make_class(literal_byte(lead));
    }

    int hex_digit(char h) const {
        if (h >= '0' && h <= '9') {
            return h - '0';
        }
        if (h >= 'a' && h <= 'f') {
            return h - 'a' + 10;
        }
        if (h >= 'A' && h <= 'F') {
            return h - 'A' + 10;
        }
        return -1;
    }

    // Parses an escape at '\\'. Inside brackets the caller merges the result.
    CharClass escape(bool in_class) {
        const std::size_t start = pos_;
        ++pos_;
        if (at_end()) {
            pos_ = start;
            fail("trailing backslash");
        }
        const char e = p_[pos_++];
        CharClass cls;
        switch (e) {
        case 'd':
            cls.ascii = digit_set();
            return cls;
        case 'w':
            cls.ascii = word_set();
            return cls;
        case 's':
            cls.ascii = space_set();
            return cls;
        case 'D':
        case 'W':
        case 'S':
            cls.ascii = e == 'D' ? digit_set() : (e == 'W' ? word_set() : space_set());
            cls.negate();
            return cls;
        case 't':
            return literal_byte('\t');
        case 'n':
            return literal_byte('\n');
        case 'r':
            return literal_byte('\r');
        case 'f':
            return literal_byte('\f');
        case 'v':
            return literal_byte('\v');
        case 'x': {
            const int hi = pos_ < p_.size() ? hex_digit(p_[pos_]) : -1;
            const int lo = pos_ + 1 < p_.size() ? hex_digit(p_[pos_ + 1]) : -1;
            if (hi < 0 || lo < 0) {
                pos_ = start;
                fail("\\x needs two hex digits");
            }
            pos_ += 2;
            return literal_byte(static_cast<unsigned char>(hi * 16 + lo));
        }
        default:
            break;
        }
        const auto u = static_cast<unsigned char>(e);
        const bool punctuation = u < 0x80 && !(e >= 'a' && e <= 'z') && !(e >= 'A' && e <= 'Z') &&
                                 !(e >= '0' && e <= '9');
        if (!punctuation) {
            pos_ = start;
            fail(std::string("unsupported escape \\") + e);
        }
        (void)in_class;
        return literal_byte(u);
    }

    static void merge(CharClass& into, const CharClass& from) {
        into.ascii.merge(from.ascii);
        using M = CharClass::Multi;
        if (from.multi == M::None) {
            return;
        }
        if (into.multi == M::All || from.multi == M::All) {
            into.multi = M::All;
            into.sequences.clear();
            return;
        }
        if (from.multi == M::Only && (into.multi == M::None || into.multi == M::Only)) {
            into.multi = M::Only;
            into.sequences.insert(into.sequences.end(), from.sequences.begin(), from.sequences.end());
            return;
        }
        // Mixing an exclusion list into a class (e.g. [\Dç]) is not needed by any
        // supported escape, since \D, \W, \S exclude only ASCII.
        into.multi = M::All;
        into.sequences.clear();
    }

    CharClass bracket() {
        const std::size_t start = pos_;
        ++pos_; // '['
        bool negated = false;
        if (peek() == '^') {
            negated = true;
            ++pos_;
        }
        CharClass cls;
        bool first = true;
        while (true) {
            if (at_end()) {
                pos_ = start;
                fail("missing ']'");
            }
            const char c = peek();
            if (c == ']' && !first) {
                ++pos_;
                break;
            }
            first = false;

            // One item: escape, UTF-8 literal or ASCII byte (possibly a range start).
            int lo = -1;
            if (c == '\\') {
                const std::size_t esc_at = pos_;
                CharClass item = escape(true);
                const bool single_ascii =
                    item.multi == CharClass::Multi::None && count(item.ascii) == 1;
                if (single_ascii && peek() == '-' && pos_ + 1 < p_.size() && p_[pos_ + 1] != ']') {
                    lo = first_byte(item.ascii);
                } else {
                    (void)esc_at;
                    merge(cls, item);
                    continue;
                }
            } else {
                const auto u = static_cast<unsigned char>(c);
                const std::size_t len = utf8_length(u);
                if (len > 1) {
                    if (pos_ + len > p_.size()) {
                        fail("truncated UTF-8 sequence in class");
                    }
                    CharClass item;
                    item.multi = CharClass::Multi::Only;
                    item.sequences.emplace_back(p_.substr(pos_, len));
                    pos_ += len;
                    if (peek() == '-' && pos_ + 1 < p_.size() && p_[pos_ + 1] != ']') {
                        fail("ranges must be between ASCII characters");
                    }
                    merge(cls, item);
                    continue;
                }
                ++pos_;
                if (u >= 0x80) {
                    merge(cls, literal_byte(u));
                    continue;
                }
                lo = u;
            }

            if (peek() == '-' && pos_ + 1 < p_.size() && p_[pos_ + 1] != ']') {
                ++pos_;
                int hi;
                if (peek() == '\\') {
                    CharClass item = escape(true);
                    if (item.multi != CharClass::Multi::None || count(item.ascii) != 1) {
                        fail("invalid range end");
                    }
                    hi = first_byte(item.ascii);
                } else {
                    hi = static_cast<unsigned char>(peek());
                    if (hi >= 0x80) {
                        fail("ranges must be between ASCII characters");
                    }
                    ++pos_;
                }
                if (hi < lo) {
                    fail("invalid range");
                }
                cls.ascii.add_range(static_cast<unsigned char>(lo), static_cast<unsigned char>(hi));
            } else {
                cls.ascii.add(static_cast<unsigned char>(lo));
            }
        }
        if (ci_) {
            fold_case(cls.ascii);
        }
        if (negated) {
            cls.negate();
        }
        return cls;
    }

    static int count(const ByteSet& s) {
        int n = 0;
        for (const auto w : s.bits) {
            n += util::popcount64(w);
        }
        return n;
    }

    static int first_byte(const ByteSet& s) {
        for (int b = 0; b < 256; ++b) {
            if (s.has(static_cast<unsigned char>(b))) {
                return b;
            }
        }
        return -1;
    }

    std::string_view p_;
    std::size_t pos_ = 0;
    bool ci_ = false;
};

} // namespace

ParsedRegex parse(std::string_view pattern) { return Parser(pattern).run(); }

} // namespace vex::regex::detail
