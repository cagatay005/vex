// Compiled with -mavx2; see newline_avx2.cpp for why no std:: code lives here.
#include "vex/json/extract.hpp"
#include "vex/util/platform.hpp"

#include <cstdint>
#include <immintrin.h>

namespace vex::json::scan {

namespace {

inline __m256i load(const char* p) noexcept {
    return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
}

inline bool is_quote_or_backslash(char c) noexcept { return c == '"' || c == '\\'; }

inline bool is_structural(char c) noexcept {
    return c == '"' || c == '{' || c == '}' || c == '[' || c == ']';
}

} // namespace

const char* quote_or_backslash_avx2(const char* p, const char* end) noexcept {
    const __m256i quote = _mm256_set1_epi8('"');
    const __m256i backslash = _mm256_set1_epi8('\\');
    for (; end - p >= 32; p += 32) {
        const __m256i v = load(p);
        const __m256i hits =
            _mm256_or_si256(_mm256_cmpeq_epi8(v, quote), _mm256_cmpeq_epi8(v, backslash));
        const auto mask = static_cast<std::uint32_t>(_mm256_movemask_epi8(hits));
        if (mask != 0) {
            return p + util::ctz32(mask);
        }
    }
    for (; p < end; ++p) {
        if (is_quote_or_backslash(*p)) {
            return p;
        }
    }
    return end;
}

// '{' (0x7B) and '[' (0x5B) differ only in bit 5, as do '}' (0x7D) and ']' (0x5D):
// clearing bit 5 folds each pair into one comparison.
const char* structural_avx2(const char* p, const char* end) noexcept {
    const __m256i fold = _mm256_set1_epi8(static_cast<char>(~0x20));
    const __m256i open_bracket = _mm256_set1_epi8('[');
    const __m256i close_bracket = _mm256_set1_epi8(']');
    const __m256i quote = _mm256_set1_epi8('"');
    for (; end - p >= 32; p += 32) {
        const __m256i v = load(p);
        const __m256i folded = _mm256_and_si256(v, fold);
        const __m256i hits = _mm256_or_si256(
            _mm256_cmpeq_epi8(v, quote),
            _mm256_or_si256(_mm256_cmpeq_epi8(folded, open_bracket), _mm256_cmpeq_epi8(folded, close_bracket)));
        const auto mask = static_cast<std::uint32_t>(_mm256_movemask_epi8(hits));
        if (mask != 0) {
            return p + util::ctz32(mask);
        }
    }
    for (; p < end; ++p) {
        if (is_structural(*p)) {
            return p;
        }
    }
    return end;
}

} // namespace vex::json::scan
