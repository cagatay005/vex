// Compiled with -mavx2; see newline_avx2.cpp for why no std:: code lives here.
#include "vex/simd/memmem.hpp"
#include "vex/util/platform.hpp"

#include <cstdint>
#include <cstring>
#include <immintrin.h>

namespace vex::simd::kernels {

// "Generic SIMD" substring search (W. Muła): compare the needle's first and last
// bytes against 32 candidate positions at once; only positions where both match
// are verified with memcmp. Rare bytes make candidates rare, so most blocks are
// rejected with two compares and an AND.
const char* find_substring_avx2(const char* hay, std::size_t n, const char* needle,
                                std::size_t m) noexcept {
    if (m == 0) {
        return hay;
    }
    if (m > n) {
        return nullptr;
    }
    if (m == 1) {
        return static_cast<const char*>(std::memchr(hay, static_cast<unsigned char>(needle[0]), n));
    }
    const __m256i first = _mm256_set1_epi8(needle[0]);
    const __m256i last = _mm256_set1_epi8(needle[m - 1]);

    std::size_t i = 0;
    // Block at i needs bytes [i, i + 32 + m - 1) to be readable.
    for (; i + 32 + m - 1 <= n; i += 32) {
        const __m256i block_first = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(hay + i));
        const __m256i block_last =
            _mm256_loadu_si256(reinterpret_cast<const __m256i*>(hay + i + m - 1));
        const __m256i eq = _mm256_and_si256(_mm256_cmpeq_epi8(block_first, first),
                                            _mm256_cmpeq_epi8(block_last, last));
        auto mask = static_cast<std::uint32_t>(_mm256_movemask_epi8(eq));
        while (mask != 0) {
            const unsigned bit = static_cast<unsigned>(util::ctz32(mask));
            if (std::memcmp(hay + i + bit + 1, needle + 1, m - 2) == 0) {
                return hay + i + bit;
            }
            mask &= mask - 1;
        }
    }
    // Tail: plain search over the remaining start positions.
    for (; i + m <= n; ++i) {
        if (hay[i] == needle[0] && std::memcmp(hay + i + 1, needle + 1, m - 1) == 0) {
            return hay + i;
        }
    }
    return nullptr;
}

} // namespace vex::simd::kernels
