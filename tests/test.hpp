// Minimal dependency-free test harness.
#pragma once

#include <cstdio>
#include <exception>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace vex::test {

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

inline int& failures() {
    static int count = 0;
    return count;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) {
        registry().push_back({name, std::move(fn)});
    }
};

inline void report_failure(const char* file, int line, const std::string& message) {
    std::fprintf(stderr, "  FAIL %s:%d: %s\n", file, line, message.c_str());
    ++failures();
}

template <typename A, typename B>
void check_eq(const A& a, const B& b, const char* expr_a, const char* expr_b, const char* file,
              int line) {
    if (!(a == b)) {
        std::ostringstream out;
        out << expr_a << " == " << expr_b << "  (" << a << " vs " << b << ")";
        report_failure(file, line, out.str());
    }
}

inline int run_all() {
    int failed_tests = 0;
    for (const auto& test : registry()) {
        const int before = failures();
        try {
            test.fn();
        } catch (const std::exception& e) {
            report_failure(test.name, 0, std::string("unexpected exception: ") + e.what());
        }
        const bool ok = failures() == before;
        std::printf("[%s] %s\n", ok ? " OK " : "FAIL", test.name);
        if (!ok) {
            ++failed_tests;
        }
    }
    std::printf("\n%zu tests, %d failed\n", registry().size(), failed_tests);
    return failed_tests == 0 ? 0 : 1;
}

} // namespace vex::test

#define VEX_CONCAT_INNER(a, b) a##b
#define VEX_CONCAT(a, b) VEX_CONCAT_INNER(a, b)

#define TEST_CASE(name)                                                                            \
    static void VEX_CONCAT(test_fn_, __LINE__)();                                                  \
    static ::vex::test::Registrar VEX_CONCAT(test_reg_, __LINE__)(name,                            \
                                                                  VEX_CONCAT(test_fn_, __LINE__)); \
    static void VEX_CONCAT(test_fn_, __LINE__)()

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            ::vex::test::report_failure(__FILE__, __LINE__, #expr);                                \
    } while (0)

#define CHECK_EQ(a, b) ::vex::test::check_eq((a), (b), #a, #b, __FILE__, __LINE__)

#define CHECK_THROWS(expr)                                                                         \
    do {                                                                                           \
        bool threw_ = false;                                                                       \
        try {                                                                                      \
            (void)(expr);                                                                          \
        } catch (...) {                                                                            \
            threw_ = true;                                                                         \
        }                                                                                          \
        if (!threw_)                                                                               \
            ::vex::test::report_failure(__FILE__, __LINE__, "expected exception: " #expr);         \
    } while (0)
