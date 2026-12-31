#include "vex/io/file_pattern.hpp"

#include "vex/util/platform.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <stdexcept>
#include <system_error>

namespace vex::io {

namespace fs = std::filesystem;

namespace {

bool is_separator(char c) noexcept { return c == '/' || (VEX_WINDOWS && c == '\\'); }

// Paths are UTF-8 everywhere in vex, also on Windows.
fs::path to_path(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

std::string to_utf8(const fs::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

char fold(char c) noexcept {
    return VEX_WINDOWS && c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// Length of the UTF-8 character at text[i].
std::size_t character_length(std::string_view text, std::size_t i) noexcept {
    std::size_t n = 1;
    while (i + n < text.size() && (static_cast<unsigned char>(text[i + n]) & 0xC0) == 0x80) {
        ++n;
    }
    return n;
}

// Appends the files below `base` that match pattern[pos..]. `base` ends with a
// separator, or is empty for the current directory.
void expand(const std::string& base, std::string_view pattern, std::size_t pos,
            std::vector<std::string>& out) {
    std::size_t end = pos;
    while (end < pattern.size() && !is_separator(pattern[end])) {
        ++end;
    }
    std::size_t next = end;
    while (next < pattern.size() && is_separator(pattern[next])) {
        ++next;
    }
    const std::string_view part = pattern.substr(pos, end - pos);
    const std::string separators(pattern.substr(end, next - end));
    const bool last = end == pattern.size();

    std::error_code ec;
    if (!has_wildcard(part)) {
        const std::string path = base + std::string(part) + separators;
        if (!last) {
            expand(path, pattern, next, out);
        } else if (fs::is_regular_file(to_path(path), ec)) {
            out.push_back(path);
        }
        return;
    }

    fs::directory_iterator it(to_path(base.empty() ? "." : base), ec);
    if (ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory) {
        return;
    }
    // Any other failure must not pass as "no such files": the answer would be wrong.
    const std::string shown = base.empty() ? "." : base;
    if (ec) {
        throw std::system_error(ec, "cannot read directory '" + shown + "'");
    }
    while (it != fs::directory_iterator()) {
        const std::string name = to_utf8(it->path().filename());
        if (matches_name(part, name)) {
            std::error_code ignored;
            if (last) {
                if (it->is_regular_file(ignored)) {
                    out.push_back(base + name);
                }
            } else if (it->is_directory(ignored)) {
                expand(base + name + separators, pattern, next, out);
            }
        }
        it.increment(ec);
        if (ec) {
            throw std::system_error(ec, "cannot read directory '" + shown + "'");
        }
    }
}

} // namespace

bool has_wildcard(std::string_view path) noexcept {
    return path.find_first_of("*?") != std::string_view::npos;
}

bool matches_name(std::string_view pattern, std::string_view name) noexcept {
    if (!name.empty() && name[0] == '.' && (pattern.empty() || pattern[0] != '.')) {
        return false;
    }
    // On a mismatch only the last '*' has to be retried with one more character.
    std::size_t p = 0;
    std::size_t n = 0;
    std::size_t star = std::string_view::npos;
    std::size_t resume = 0;
    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            resume = n;
        } else if (p < pattern.size() && pattern[p] == '?') {
            ++p;
            n += character_length(name, n);
        } else if (p < pattern.size() && fold(pattern[p]) == fold(name[n])) {
            ++p;
            ++n;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            resume += character_length(name, resume);
            n = resume;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

std::vector<std::string> expand_path(const std::string& path) {
    std::error_code ec;
    if (!has_wildcard(path) || fs::exists(to_path(path), ec)) {
        return {path};
    }
    std::vector<std::string> files;
    std::size_t root = 0; // leading separators: an absolute path
    while (root < path.size() && is_separator(path[root])) {
        ++root;
    }
    expand(path.substr(0, root), path, root, files);
    if (files.empty()) {
        throw std::runtime_error("no files match '" + path + "'");
    }
    std::sort(files.begin(), files.end());
    return files;
}

} // namespace vex::io
