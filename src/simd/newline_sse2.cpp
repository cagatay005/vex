// SSE2 is part of the x86-64 baseline, so this file needs no extra flags.
#include "vex/simd/newline.hpp"
#include "vex/util/platform.hpp"

#include <cstdint>
#include <emmintrin.h>

namespace vex::simd::kernels {

std::size_t count_newlines_sse2(const char* data, std::size_t size) noexcept {
    const __m128i newline = _mm_set1_epi8('\n');
    const __m128i zero = _mm_setzero_si128();
    std::size_t count = 0;
    std::size_t i = 0;

    // cmpeq yields 0xFF (== -1) per match; subtracting it adds 1 to a byte lane.
    // A lane can take at most 255 increments before it wraps, then we flush.
    while (i + 16 <= size) {
        __m128i acc = zero;
        std::size_t rounds = (size - i) / 16;
        if (rounds > 255) {
            rounds = 255;
        }
        for (std::size_t r = 0; r < rounds; ++r, i += 16) {
            const __m128i chunk = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + i));
            acc = _mm_sub_epi8(acc, _mm_cmpeq_epi8(chunk, newline));
        }
        const __m128i sums = _mm_sad_epu8(acc, zero); // two 64-bit partial sums
        count += static_cast<std::size_t>(_mm_cvtsi128_si64(sums)) +
                 static_cast<std::size_t>(_mm_extract_epi16(sums, 4));
    }
    for (; i < size; ++i) {
        count += data[i] == '\n';
    }
    return count;
}

const char* find_newline_sse2(const char* begin, const char* end) noexcept {
    const __m128i newline = _mm_set1_epi8('\n');
    const char* p = begin;
    for (; end - p >= 16; p += 16) {
        const __m128i chunk = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
        const auto mask =
            static_cast<std::uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(chunk, newline)));
        if (mask != 0) {
            return p + util::ctz32(mask);
        }
    }
    for (; p < end; ++p) {
        if (*p == '\n') {
            return p;
        }
    }
    return end;
}

} // namespace vex::simd::kernels
