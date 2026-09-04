#pragma once

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace vex::exec {

class PatternError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// A compiled string predicate. matches() is const and safe to call from many threads.
class Pattern {
public:
    virtual ~Pattern() = default;
    virtual bool matches(std::string_view text) const = 0;
    // One-line description for `vex explain`.
    virtual std::string describe() const = 0;
    // Bytes that every matching text must contain (empty if unknown). Lets the
    // vectorized engine reject whole lines before parsing them.
    virtual std::string required_substring() const { return {}; }
};

// Regex with search semantics: true if the pattern matches anywhere in the text.
std::unique_ptr<Pattern> make_regex(std::string_view pattern);

// SQL LIKE: % matches any run, _ matches one byte, the whole text must match.
std::unique_ptr<Pattern> make_like(std::string_view like);

// Plain substring search.
std::unique_ptr<Pattern> make_contains(std::string_view needle);

// Converts a LIKE pattern into an anchored regex in vex syntax.
std::string like_to_regex(std::string_view like);

} // namespace vex::exec
