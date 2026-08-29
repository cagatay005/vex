// Compiled with -mavx2; see newline_avx2.cpp for why no std:: code lives here.
#include "vex/exec/vector_kernels.hpp"

#include <immintrin.h>

namespace vex::exec::kernels {

namespace {

template <int Predicate>
void compare_block(const double* x, std::size_t n, double c, std::uint64_t* bits) noexcept {
    const __m256d constant = _mm256_set1_pd(c);
    const std::size_t words = (n + 63) / 64;
    for (std::size_t w = 0; w < words; ++w) {
        bits[w] = 0;
    }
    std::size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const __m256d v = _mm256_loadu_pd(x + i);
        const auto mask = static_cast<std::uint64_t>(
            _mm256_movemask_pd(_mm256_cmp_pd(v, constant, Predicate)));
        bits[i >> 6] |= mask << (i & 63); // i is a multiple of 4: never straddles a word
    }
    for (; i < n; ++i) {
        const __m128d v = _mm_set_sd(x[i]);
        const auto r = static_cast<std::uint64_t>(_mm_movemask_pd(_mm_cmp_sd(v, _mm_set_sd(c), Predicate)) & 1);
        bits[i >> 6] |= r << (i & 63);
    }
}

} // namespace

void compare_doubles_avx2(const double* x, std::size_t n, double c, CmpOp op,
                          std::uint64_t* bits) noexcept {
    switch (op) {
    case CmpOp::Eq:
        compare_block<_CMP_EQ_OQ>(x, n, c, bits);
        return;
    case CmpOp::Ne:
        compare_block<_CMP_NEQ_OQ>(x, n, c, bits);
        return;
    case CmpOp::Lt:
        compare_block<_CMP_LT_OQ>(x, n, c, bits);
        return;
    case CmpOp::Le:
        compare_block<_CMP_LE_OQ>(x, n, c, bits);
        return;
    case CmpOp::Gt:
        compare_block<_CMP_GT_OQ>(x, n, c, bits);
        return;
    case CmpOp::Ge:
        compare_block<_CMP_GE_OQ>(x, n, c, bits);
        return;
    }
}

} // namespace vex::exec::kernels
