#include "vex/simd/newline.hpp"
#include "vex/util/platform.hpp"

#include <cstdint>
#include <cstring>

namespace vex::simd::kernels {

namespace {

constexpr std::uint64_t kNewlines = 0x0A0A0A0A0A0A0A0AULL;
constexpr std::uint64_t kLow7 = 0x7F7F7F7F7F7F7F7FULL;

// Exact count of zero bytes in a 64-bit word (no false positives from borrows):
// a byte's high bit survives in `marks` only if all 8 bits of the byte were zero.
inline unsigned zero_bytes(std::uint64_t x) noexcept {
    const std::uint64_t marks = ~(((x & kLow7) + kLow7) | x | kLow7);
    return static_cast<unsigned>(util::popcount64(marks));
}

} // namespace

// SWAR: eight bytes per step without SIMD registers.
std::size_t count_newlines_scalar(const char* data, std::size_t size) noexcept {
    std::size_t count = 0;
    std::size_t i = 0;
    for (; i + 8 <= size; i += 8) {
        std::uint64_t word;
        std::memcpy(&word, data + i, sizeof word);
        count += zero_bytes(word ^ kNewlines);
    }
    for (; i < size; ++i) {
        count += data[i] == '\n';
    }
    return count;
}

const char* find_newline_scalar(const char* begin, const char* end) noexcept {
    for (const char* p = begin; p < end; ++p) {
        if (*p == '\n') {
            return p;
        }
    }
    return end;
}

} // namespace vex::simd::kernels
