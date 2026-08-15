// Internal data structures of the regex engine. Exposed for tests and the JIT.
#pragma once

#include "vex/jit/x64_emitter.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vex::regex::detail {

// 256-bit set of byte values.
struct ByteSet {
    std::array<std::uint64_t, 4> bits{};

    void add(unsigned char b) noexcept { bits[b >> 6] |= std::uint64_t{1} << (b & 63); }
    void add_range(unsigned char lo, unsigned char hi) noexcept {
        for (unsigned b = lo; b <= hi; ++b) {
            add(static_cast<unsigned char>(b));
        }
    }
    bool has(unsigned char b) const noexcept { return (bits[b >> 6] >> (b & 63)) & 1; }
    bool empty() const noexcept { return (bits[0] | bits[1] | bits[2] | bits[3]) == 0; }
    void merge(const ByteSet& o) noexcept {
        for (int i = 0; i < 4; ++i) {
            bits[i] |= o.bits[i];
        }
    }
    bool operator==(const ByteSet& o) const noexcept { return bits == o.bits; }
};

// A set of code points: ASCII bytes plus a description of the multi-byte part.
// Multi-byte "units" are well-formed-looking UTF-8 sequences (lead C0-F7 followed by
// the right number of 80-BF bytes) and stray bytes (80-BF, F8-FF) on their own.
struct CharClass {
    ByteSet ascii; // only bytes < 0x80
    enum class Multi { None, All, Only, AllExcept } multi = Multi::None;
    std::vector<std::string> sequences; // for Only / AllExcept

    void negate();
};

struct Ast {
    enum class Kind { Empty, Class, Concat, Alternate, Repeat } kind = Kind::Empty;
    CharClass cls;               // Class
    std::vector<Ast> children;   // Concat, Alternate, Repeat (one child)
    int min = 0;                 // Repeat
    int max = -1;                // Repeat, -1 = unbounded
};

struct TopAlternative {
    Ast ast;
    bool anchored_start = false;
    bool anchored_end = false;
};

struct ParsedRegex {
    std::vector<TopAlternative> alternatives;
    bool case_insensitive = false;
};

// Throws RegexError (see regex.hpp).
ParsedRegex parse(std::string_view pattern);

// Longest byte string that every match must contain (empty if none is known).
std::string required_literal(const ParsedRegex& parsed);

struct NfaState {
    enum class Kind : std::uint8_t { Byte, Split, MatchAny, MatchEnd } kind = Kind::Split;
    ByteSet set; // Byte
    int out = -1;
    int out2 = -1; // Split only; -1 = plain epsilon
};

struct Nfa {
    std::vector<NfaState> states;
    int start = -1;
};

// Builds an NFA with search semantics: unanchored alternatives may start anywhere.
Nfa build_nfa(const ParsedRegex& parsed, std::size_t max_states);

bool nfa_search(const Nfa& nfa, const unsigned char* p, std::size_t n);

struct Dfa {
    int classes = 0;
    std::array<std::uint8_t, 256> class_of{};
    std::vector<std::int32_t> next;      // [state * classes + class]
    std::vector<std::uint8_t> accept_now; // contains MatchAny: matched, stop
    std::vector<std::uint8_t> accept_end; // matches if the input ends here
    std::vector<std::uint8_t> dead;       // no match possible any more
    int start = 0;

    std::size_t size() const noexcept { return accept_now.size(); }
};

// Subset construction. Returns false if more than `max_states` states would be needed.
bool build_dfa(const Nfa& nfa, std::size_t max_states, Dfa& out);

inline bool dfa_search(const Dfa& dfa, const unsigned char* p, std::size_t n) noexcept {
    int s = dfa.start;
    if (dfa.accept_now[static_cast<std::size_t>(s)]) {
        return true;
    }
    const std::int32_t* next = dfa.next.data();
    const auto classes = static_cast<std::size_t>(dfa.classes);
    for (std::size_t i = 0; i < n; ++i) {
        s = next[static_cast<std::size_t>(s) * classes + dfa.class_of[p[i]]];
        if (dfa.accept_now[static_cast<std::size_t>(s)]) {
            return true;
        }
        if (dfa.dead[static_cast<std::size_t>(s)]) {
            return false;
        }
    }
    return dfa.accept_end[static_cast<std::size_t>(s)] != 0;
}

// Machine code for `int f(const unsigned char* p, const unsigned char* end)` that
// returns dfa_search's answer. Empty if the code would exceed `max_code` bytes.
std::vector<std::uint8_t> compile_dfa_x64(const Dfa& dfa, jit::CallingConvention cc,
                                          std::size_t max_code);

} // namespace vex::regex::detail
