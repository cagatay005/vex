#include "vex/simd/memmem.hpp"

#include "vex/simd/newline.hpp"

#include <cstring>

namespace vex::simd {

namespace kernels {

// memchr for the first byte, then compare the rest.
const char* find_substring_scalar(const char* hay, std::size_t n, const char* needle,
                                  std::size_t m) noexcept {
    if (m == 0) {
        return hay;
    }
    if (m > n) {
        return nullptr;
    }
    const char* p = hay;
    const char* last = hay + (n - m);
    while (p <= last) {
        const void* hit = std::memchr(p, static_cast<unsigned char>(needle[0]),
                                      static_cast<std::size_t>(last - p) + 1);
        if (hit == nullptr) {
            return nullptr;
        }
        p = static_cast<const char*>(hit);
        if (std::memcmp(p + 1, needle + 1, m - 1) == 0) {
            return p;
        }
        ++p;
    }
    return nullptr;
}

} // namespace kernels

const char* find_substring(const char* hay, std::size_t n, const char* needle,
                           std::size_t m) noexcept {
    if (active_isa() == Isa::Avx2) {
        return kernels::find_substring_avx2(hay, n, needle, m);
    }
    return kernels::find_substring_scalar(hay, n, needle, m);
}

} // namespace vex::simd
