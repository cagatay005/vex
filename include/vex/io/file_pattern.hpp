#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace vex::io {

// True if `path` contains '*' or '?'.
bool has_wildcard(std::string_view path) noexcept;

// Matches one file or directory name: '*' is any run of characters, '?' one UTF-8
// character. A leading '.' must be matched explicitly. On Windows ASCII letters
// match in either case, as in the file system.
bool matches_name(std::string_view pattern, std::string_view name) noexcept;

// The files a path stands for. A path without wildcards, or one that exists exactly
// as written, is returned unchanged. Otherwise every matching regular file, sorted by
// path (byte order); wildcards may appear in any component, but never cross a
// directory separator. Throws std::runtime_error if nothing matches and
// std::system_error if a directory cannot be read.
std::vector<std::string> expand_path(const std::string& path);

} // namespace vex::io
