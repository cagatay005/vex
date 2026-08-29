#include "vex/exec/vector_kernels.hpp"

#include "vex/simd/newline.hpp"

namespace vex::exec::kernels {

void compare_doubles_scalar(const double* x, std::size_t n, double c, CmpOp op,
                            std::uint64_t* bits) noexcept {
    const std::size_t words = (n + 63) / 64;
    for (std::size_t w = 0; w < words; ++w) {
        bits[w] = 0;
    }
    for (std::size_t i = 0; i < n; ++i) {
        bool r = false;
        switch (op) {
        case CmpOp::Eq:
            r = x[i] == c;
            break;
        case CmpOp::Ne:
            r = x[i] != c;
            break;
        case CmpOp::Lt:
            r = x[i] < c;
            break;
        case CmpOp::Le:
            r = x[i] <= c;
            break;
        case CmpOp::Gt:
            r = x[i] > c;
            break;
        case CmpOp::Ge:
            r = x[i] >= c;
            break;
        }
        bits[i >> 6] |= static_cast<std::uint64_t>(r) << (i & 63);
    }
}

void compare_doubles(const double* x, std::size_t n, double c, CmpOp op, std::uint64_t* bits) noexcept {
    if (simd::active_isa() == simd::Isa::Avx2) {
        compare_doubles_avx2(x, n, c, op, bits);
    } else {
        compare_doubles_scalar(x, n, c, op, bits);
    }
}

} // namespace vex::exec::kernels
