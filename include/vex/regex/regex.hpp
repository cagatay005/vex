#pragma once

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace vex::regex {

class RegexError : public std::runtime_error {
public:
    RegexError(const std::string& message, std::size_t offset)
        : std::runtime_error(message), offset_(offset) {}
    std::size_t offset() const noexcept { return offset_; }

private:
    std::size_t offset_;
};

struct CompileOptions {
    bool use_dfa = true;
    bool use_jit = true;
    bool use_prefilter = true;
    std::size_t max_dfa_states = 4096;
    std::size_t max_nfa_states = 200000;
};

// Byte-oriented regular expressions with search semantics (does the pattern occur
// anywhere in the text?). Syntax:
//   literals, escapes  \. \\ \t \n \r \xHH \d \D \w \W \s \S
//   .                  any UTF-8 code point
//   [abc] [^a-z]       classes; may hold non-ASCII literals such as [çğ]
//   ( ) (?: )          grouping
//   |                  alternation
//   * + ? {n} {n,} {n,m}  (a trailing ? for laziness is accepted and ignored)
//   ^ $                only at the start / end of a top-level alternative
//   (?i)               at the very start: ASCII case-insensitive
//
// Engines, fastest available first: x86-64 JIT of the DFA, table-driven DFA, and a
// Thompson NFA simulation as the always-correct fallback. A literal that every
// match must contain is searched first with SIMD to reject most texts early.
class Regex {
public:
    static Regex compile(std::string_view pattern, const CompileOptions& options = {});

    bool search(std::string_view text) const;

    // Individual engines, for tests and benchmarks.
    bool search_nfa(std::string_view text) const;
    bool search_dfa(std::string_view text) const; // requires has_dfa()
    bool search_jit(std::string_view text) const; // requires has_jit()

    bool has_dfa() const noexcept;
    bool has_jit() const noexcept;
    std::size_t dfa_states() const noexcept;
    const std::string& prefilter() const noexcept;
    std::string describe() const;

    struct Impl;

private:
    std::shared_ptr<const Impl> impl_;
};

} // namespace vex::regex
