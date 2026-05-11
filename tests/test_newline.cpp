#include "test.hpp"

#include "vex/simd/newline.hpp"

#include <algorithm>
#include <random>
#include <string>
#include <vector>

namespace simd = vex::simd;
namespace k = vex::simd::kernels;

namespace {

std::size_t reference_count(const std::string& s, std::size_t offset, std::size_t size) {
    return static_cast<std::size_t>(std::count(s.begin() + static_cast<std::ptrdiff_t>(offset),
                                               s.begin() + static_cast<std::ptrdiff_t>(offset + size),
                                               '\n'));
}

std::vector<simd::Isa> supported_isas() {
    std::vector<simd::Isa> isas{simd::Isa::Scalar};
    if (simd::detect_isa() != simd::Isa::Scalar) {
        isas.push_back(simd::Isa::Sse2);
    }
    if (simd::detect_isa() == simd::Isa::Avx2) {
        isas.push_back(simd::Isa::Avx2);
    }
    return isas;
}

std::size_t count_with(simd::Isa isa, const char* p, std::size_t n) {
    switch (isa) {
    case simd::Isa::Avx2:
        return k::count_newlines_avx2(p, n);
    case simd::Isa::Sse2:
        return k::count_newlines_sse2(p, n);
    case simd::Isa::Scalar:
        break;
    }
    return k::count_newlines_scalar(p, n);
}

const char* find_with(simd::Isa isa, const char* b, const char* e) {
    switch (isa) {
    case simd::Isa::Avx2:
        return k::find_newline_avx2(b, e);
    case simd::Isa::Sse2:
        return k::find_newline_sse2(b, e);
    case simd::Isa::Scalar:
        break;
    }
    return k::find_newline_scalar(b, e);
}

std::string random_text(std::size_t size, double newline_ratio, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> coin(0.0, 1.0);
    std::uniform_int_distribution<int> byte(0, 255);
    std::string s(size, '\0');
    for (auto& c : s) {
        c = coin(rng) < newline_ratio ? '\n' : static_cast<char>(byte(rng));
    }
    return s;
}

} // namespace

TEST_CASE("newline: detect_isa reports a name") {
    const auto isa = simd::detect_isa();
    CHECK(std::string(simd::isa_name(isa)).size() > 0);
}

TEST_CASE("newline: count matches reference for all sizes and offsets") {
    const std::string text = random_text(1024, 0.1, 42);
    for (const auto isa : supported_isas()) {
        for (std::size_t offset = 0; offset < 33; ++offset) {
            for (std::size_t size = 0; offset + size <= 300; ++size) {
                const auto got = count_with(isa, text.data() + offset, size);
                if (got != reference_count(text, offset, size)) {
                    CHECK_EQ(got, reference_count(text, offset, size));
                    return;
                }
            }
        }
    }
}

TEST_CASE("newline: count survives byte-lane overflow (all newlines)") {
    // More than 255 * 64 bytes forces several accumulator flushes.
    const std::string text(255 * 64 * 3 + 77, '\n');
    for (const auto isa : supported_isas()) {
        CHECK_EQ(count_with(isa, text.data(), text.size()), text.size());
    }
}

TEST_CASE("newline: count with no newlines and 0x8A bytes") {
    // 0x8A differs from '\n' only in the top bit: catches sloppy SWAR masks.
    const std::string text(5000, static_cast<char>(0x8A));
    for (const auto isa : supported_isas()) {
        CHECK_EQ(count_with(isa, text.data(), text.size()), std::size_t{0});
    }
}

TEST_CASE("newline: large random buffers agree across kernels") {
    for (unsigned seed = 1; seed <= 5; ++seed) {
        const std::string text = random_text(1 << 20, 0.02 * seed, seed);
        const auto expected = reference_count(text, 0, text.size());
        for (const auto isa : supported_isas()) {
            CHECK_EQ(count_with(isa, text.data(), text.size()), expected);
        }
    }
}

TEST_CASE("newline: find locates a single newline at every position") {
    for (std::size_t size = 1; size <= 200; ++size) {
        for (std::size_t pos = 0; pos < size; ++pos) {
            std::string text(size, 'x');
            text[pos] = '\n';
            for (const auto isa : supported_isas()) {
                const char* hit = find_with(isa, text.data(), text.data() + size);
                if (hit != text.data() + pos) {
                    CHECK_EQ(static_cast<std::size_t>(hit - text.data()), pos);
                    return;
                }
            }
        }
    }
}

TEST_CASE("newline: find returns end when absent and the first of many") {
    const std::string none(130, 'a');
    std::string many(130, 'a');
    many[70] = '\n';
    many[71] = '\n';
    many[100] = '\n';
    for (const auto isa : supported_isas()) {
        CHECK(find_with(isa, none.data(), none.data() + none.size()) == none.data() + none.size());
        CHECK(find_with(isa, many.data(), many.data() + many.size()) == many.data() + 70);
        CHECK(find_with(isa, many.data(), many.data()) == many.data());
    }
}

TEST_CASE("newline: dispatch can be forced and clamps to supported") {
    const auto original = simd::active_isa();
    CHECK(simd::set_active_isa(simd::Isa::Scalar) == simd::Isa::Scalar);
    const std::string text = "a\nb\nc";
    CHECK_EQ(simd::count_newlines(text.data(), text.size()), std::size_t{2});
    CHECK(simd::find_newline(text.data(), text.data() + text.size()) == text.data() + 1);

    const auto got = simd::set_active_isa(simd::Isa::Avx2);
    CHECK(static_cast<int>(got) <= static_cast<int>(simd::detect_isa()));
    CHECK_EQ(simd::count_newlines(text.data(), text.size()), std::size_t{2});
    simd::set_active_isa(original);
}
