#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// Text functions of the query language; all of them work on UTF-8 characters. Bytes
// that are not valid UTF-8 are passed through.
namespace vex::exec {

// Appends `text` with every letter in lower or upper case: ASCII, Latin, Greek and
// Cyrillic. The mapping does not depend on a language: I <-> i as in English, and the
// Turkish letters without a pair there become plain ones (İ -> i, ı -> I).
void append_lower(std::string_view text, std::string& out);
void append_upper(std::string_view text, std::string& out);

std::size_t count_characters(std::string_view text) noexcept;

// The characters at positions [start, start + length) that exist, counted from 1. A
// negative start counts from the end: -1 is the last character. The arguments may be up
// to 2^62 in magnitude.
std::string_view substring(std::string_view text, std::int64_t start, std::int64_t length) noexcept;

} // namespace vex::exec
