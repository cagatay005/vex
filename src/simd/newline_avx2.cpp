// Compiled with -mavx2. Keep this file free of std:: templates and inline library
// code: an AVX2-compiled copy of a shared inline function could be picked by the
// linker and then run on a CPU without AVX2.
#include "vex/simd/newline.hpp"
#include "vex/util/platform.hpp"

#include <cstdint>
#include <immintrin.h>

namespace vex::simd::kernels {

namespace {

inline std::size_t horizontal_sum(__m256i acc) noexcept {
    const __m256i sums = _mm256_sad_epu8(acc, _mm256_setzero_si256());
    return static_cast<std::size_t>(_mm256_extract_epi64(sums, 0)) +
           static_cast<std::size_t>(_mm256_extract_epi64(sums, 1)) +
           static_cast<std::size_t>(_mm256_extract_epi64(sums, 2)) +
           static_cast<std::size_t>(_mm256_extract_epi64(sums, 3));
}

inline __m256i load(const char* p) noexcept {
    return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
}

} // namespace

std::size_t count_newlines_avx2(const char* data, std::size_t size) noexcept {
    const __m256i newline = _mm256_set1_epi8('\n');
    std::size_t count = 0;
    std::size_t i = 0;

    // 64 bytes per round into two independent accumulators, flushed every 255 rounds.
    while (i + 64 <= size) {
        __m256i acc0 = _mm256_setzero_si256();
        __m256i acc1 = _mm256_setzero_si256();
        std::size_t rounds = (size - i) / 64;
        if (rounds > 255) {
            rounds = 255;
        }
        for (std::size_t r = 0; r < rounds; ++r, i += 64) {
            acc0 = _mm256_sub_epi8(acc0, _mm256_cmpeq_epi8(load(data + i), newline));
            acc1 = _mm256_sub_epi8(acc1, _mm256_cmpeq_epi8(load(data + i + 32), newline));
        }
        count += horizontal_sum(acc0) + horizontal_sum(acc1);
    }
    if (i + 32 <= size) {
        const auto mask =
            static_cast<std::uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(load(data + i), newline)));
        count += static_cast<std::size_t>(util::popcount32(mask));
        i += 32;
    }
    for (; i < size; ++i) {
        count += data[i] == '\n';
    }
    return count;
}

const char* find_newline_avx2(const char* begin, const char* end) noexcept {
    const __m256i newline = _mm256_set1_epi8('\n');
    const char* p = begin;

    for (; end - p >= 64; p += 64) {
        const __m256i lo = _mm256_cmpeq_epi8(load(p), newline);
        const __m256i hi = _mm256_cmpeq_epi8(load(p + 32), newline);
        if (!_mm256_testz_si256(_mm256_or_si256(lo, hi), _mm256_or_si256(lo, hi))) {
            const auto mask_lo = static_cast<std::uint32_t>(_mm256_movemask_epi8(lo));
            const auto mask_hi = static_cast<std::uint32_t>(_mm256_movemask_epi8(hi));
            const std::uint64_t mask = (static_cast<std::uint64_t>(mask_hi) << 32) | mask_lo;
            return p + util::ctz64(mask);
        }
    }
    if (end - p >= 32) {
        const auto mask =
            static_cast<std::uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(load(p), newline)));
        if (mask != 0) {
            return p + util::ctz32(mask);
        }
        p += 32;
    }
    for (; p < end; ++p) {
        if (*p == '\n') {
            return p;
        }
    }
    return end;
}

} // namespace vex::simd::kernels
