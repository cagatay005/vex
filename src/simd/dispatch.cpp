#include "vex/simd/newline.hpp"
#include "vex/util/platform.hpp"

#include <cstdlib>
#include <cstring>

namespace vex::simd {

namespace {

using CountFn = std::size_t (*)(const char*, std::size_t) noexcept;
using FindFn = const char* (*)(const char*, const char*) noexcept;

struct Kernels {
    Isa isa;
    CountFn count;
    FindFn find;
};

// glibc memchr is already vectorized, so it is the better scalar-path finder;
// kernels::find_newline_scalar stays as the plain reference for tests.
const char* find_newline_memchr(const char* begin, const char* end) noexcept {
    const void* hit = std::memchr(begin, '\n', static_cast<std::size_t>(end - begin));
    return hit != nullptr ? static_cast<const char*>(hit) : end;
}

Kernels kernels_for(Isa isa) noexcept {
    switch (isa) {
    case Isa::Avx2:
        return {Isa::Avx2, kernels::count_newlines_avx2, kernels::find_newline_avx2};
    case Isa::Sse2:
        return {Isa::Sse2, kernels::count_newlines_sse2, kernels::find_newline_sse2};
    case Isa::Scalar:
        break;
    }
    return {Isa::Scalar, kernels::count_newlines_scalar, find_newline_memchr};
}

bool parse_isa(const char* text, Isa& out) noexcept {
    if (std::strcmp(text, "scalar") == 0) {
        out = Isa::Scalar;
    } else if (std::strcmp(text, "sse2") == 0) {
        out = Isa::Sse2;
    } else if (std::strcmp(text, "avx2") == 0) {
        out = Isa::Avx2;
    } else {
        return false;
    }
    return true;
}

Isa clamp(Isa wanted) noexcept {
    const Isa best = detect_isa();
    return static_cast<int>(wanted) <= static_cast<int>(best) ? wanted : best;
}

Kernels initial_kernels() noexcept {
    Isa isa = detect_isa();
    if (const char* env = std::getenv("VEX_ISA"); env != nullptr) {
        Isa requested;
        if (parse_isa(env, requested)) {
            isa = clamp(requested);
        }
    }
    return kernels_for(isa);
}

Kernels& active() noexcept {
    static Kernels current = initial_kernels();
    return current;
}

} // namespace

const char* isa_name(Isa isa) noexcept {
    switch (isa) {
    case Isa::Avx2:
        return "avx2";
    case Isa::Sse2:
        return "sse2";
    case Isa::Scalar:
        break;
    }
    return "scalar";
}

Isa detect_isa() noexcept {
#if VEX_X86_64 && defined(_MSC_VER) && !defined(__clang__)
    // CPUID.7:EBX bit 5 = AVX2; also require OSXSAVE and the OS saving YMM state.
    int regs[4];
    __cpuid(regs, 1);
    const bool osxsave = (regs[2] & (1 << 27)) != 0;
    const bool avx = (regs[2] & (1 << 28)) != 0;
    __cpuidex(regs, 7, 0);
    const bool avx2 = (regs[1] & (1 << 5)) != 0;
    if (osxsave && avx && avx2 && (_xgetbv(0) & 0x6) == 0x6) {
        return Isa::Avx2;
    }
    return Isa::Sse2;
#elif VEX_X86_64
    // __builtin_cpu_supports also checks that the OS saves AVX state (XGETBV).
    __builtin_cpu_init();
    if (__builtin_cpu_supports("avx2")) {
        return Isa::Avx2;
    }
    return Isa::Sse2;
#else
    return Isa::Scalar;
#endif
}

Isa active_isa() noexcept { return active().isa; }

Isa set_active_isa(Isa isa) noexcept {
    active() = kernels_for(clamp(isa));
    return active().isa;
}

std::size_t count_newlines(const char* data, std::size_t size) noexcept {
    return active().count(data, size);
}

const char* find_newline(const char* begin, const char* end) noexcept {
    return active().find(begin, end);
}

} // namespace vex::simd
