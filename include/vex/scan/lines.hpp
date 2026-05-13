#pragma once

#include "vex/simd/newline.hpp"

#include <cstddef>
#include <string_view>

namespace vex::scan {

// Number of lines, counting a final line without a trailing '\n'.
// Unlike `wc -l`, "a\nb" has 2 lines.
inline std::size_t count_lines(std::string_view text) noexcept {
    if (text.empty()) {
        return 0;
    }
    const std::size_t newlines = simd::count_newlines(text.data(), text.size());
    return newlines + (text.back() != '\n' ? 1 : 0);
}

// Walks lines without copying. Each line excludes its '\n' and a trailing '\r'.
class LineReader {
public:
    explicit LineReader(std::string_view text) noexcept
        : pos_(text.data()), end_(text.data() + text.size()) {}

    bool next(std::string_view& line) noexcept {
        if (pos_ >= end_) {
            return false;
        }
        const char* nl = simd::find_newline(pos_, end_);
        const char* stop = nl;
        if (stop > pos_ && stop[-1] == '\r') {
            --stop;
        }
        line = std::string_view(pos_, static_cast<std::size_t>(stop - pos_));
        pos_ = nl < end_ ? nl + 1 : end_;
        return true;
    }

    // Position of the next unread byte.
    const char* position() const noexcept { return pos_; }

private:
    const char* pos_;
    const char* end_;
};

} // namespace vex::scan
