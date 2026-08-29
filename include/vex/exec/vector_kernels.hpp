#pragma once

#include <cstddef>
#include <cstdint>

namespace vex::exec::kernels {

enum class CmpOp : std::uint8_t { Eq, Ne, Lt, Le, Gt, Ge };

// Sets bit i of `bits` to (x[i] op c) for i < n, clears the rest of the words
// touched. `bits` must hold ceil(n / 64) words. Inputs are never NaN.
void compare_doubles(const double* x, std::size_t n, double c, CmpOp op, std::uint64_t* bits) noexcept;

void compare_doubles_scalar(const double* x, std::size_t n, double c, CmpOp op,
                            std::uint64_t* bits) noexcept;
void compare_doubles_avx2(const double* x, std::size_t n, double c, CmpOp op,
                          std::uint64_t* bits) noexcept;

} // namespace vex::exec::kernels
