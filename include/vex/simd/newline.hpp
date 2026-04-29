#pragma once

#include <cstddef>

namespace vex::simd {

enum class Isa { Scalar, Sse2, Avx2 };

const char* isa_name(Isa isa) noexcept;

// Best instruction set supported by this CPU and OS.
Isa detect_isa() noexcept;

// Kernels used by count_newlines / find_newline. Defaults to detect_isa(),
// or to the VEX_ISA environment variable (scalar|sse2|avx2) if set.
Isa active_isa() noexcept;

// Switches kernels; an unsupported ISA is clamped down to the best supported one.
// Returns the ISA actually selected. Not thread-safe; call before scanning.
Isa set_active_isa(Isa isa) noexcept;

// Number of '\n' bytes in [data, data + size).
std::size_t count_newlines(const char* data, std::size_t size) noexcept;

// First '\n' in [begin, end), or end if there is none.
const char* find_newline(const char* begin, const char* end) noexcept;

// Individual kernels, exposed for tests and benchmarks.
namespace kernels {
std::size_t count_newlines_scalar(const char* data, std::size_t size) noexcept;
std::size_t count_newlines_sse2(const char* data, std::size_t size) noexcept;
std::size_t count_newlines_avx2(const char* data, std::size_t size) noexcept;

const char* find_newline_scalar(const char* begin, const char* end) noexcept;
const char* find_newline_sse2(const char* begin, const char* end) noexcept;
const char* find_newline_avx2(const char* begin, const char* end) noexcept;
} // namespace kernels

} // namespace vex::simd
