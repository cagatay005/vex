#pragma once

#include <cstddef>

namespace vex::simd {

// First occurrence of needle in haystack, or nullptr. An empty needle matches at
// the start. Uses the AVX2 kernel when the active ISA allows it.
const char* find_substring(const char* hay, std::size_t hay_size, const char* needle,
                           std::size_t needle_size) noexcept;

namespace kernels {
const char* find_substring_scalar(const char* hay, std::size_t hay_size, const char* needle,
                                  std::size_t needle_size) noexcept;
const char* find_substring_avx2(const char* hay, std::size_t hay_size, const char* needle,
                                std::size_t needle_size) noexcept;
} // namespace kernels

} // namespace vex::simd
