// Small portability layer. The functions are `static inline` on purpose: each
// translation unit gets its own copy, so the copy compiled into an AVX2 file can
// never be picked by the linker for code that runs on older CPUs.
#pragma once

#include <cstdint>

#if defined(__x86_64__) || defined(_M_X64)
#define VEX_X86_64 1
#else
#define VEX_X86_64 0
#endif

#if defined(_WIN32)
#define VEX_WINDOWS 1
#else
#define VEX_WINDOWS 0
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

// Clang's -fsanitize=function (part of -fsanitize=undefined) checks every call
// through a function pointer by reading a type signature stored just before the
// callee. JIT-generated code has no such signature and starts at a page boundary,
// so the check would read unmapped memory. Calls into JIT code opt out of it.
#if defined(__clang__)
#define VEX_NO_SANITIZE_FUNCTION __attribute__((no_sanitize("function")))
#else
#define VEX_NO_SANITIZE_FUNCTION
#endif

namespace vex::util {

static inline int popcount64(std::uint64_t x) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    return static_cast<int>(__popcnt64(x));
#else
    return __builtin_popcountll(x);
#endif
}

static inline int popcount32(std::uint32_t x) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    return static_cast<int>(__popcnt(x));
#else
    return __builtin_popcount(x);
#endif
}

// Index of the lowest set bit; x must not be zero.
static inline int ctz32(std::uint32_t x) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long i;
    _BitScanForward(&i, x);
    return static_cast<int>(i);
#else
    return __builtin_ctz(x);
#endif
}

static inline int ctz64(std::uint64_t x) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long i;
    _BitScanForward64(&i, x);
    return static_cast<int>(i);
#else
    return __builtin_ctzll(x);
#endif
}

} // namespace vex::util
