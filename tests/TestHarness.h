#pragma once

#include <cmath>
#include <cstdio>

namespace cytexyr::test {

inline int gFailures = 0;
inline int gChecks = 0;

inline void check(bool condition, const char* expr, const char* file, int line) {
    ++gChecks;
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s:%d: %s\n", file, line, expr);
        ++gFailures;
    }
}

inline bool near(double a, double b, double tol) {
    return std::fabs(a - b) <= tol;
}

inline int finish(const char* suite) {
    if (gFailures == 0) {
        std::printf("[PASS] %s: %d checks\n", suite, gChecks);
        return 0;
    }
    std::fprintf(stderr, "[FAIL] %s: %d of %d checks failed\n", suite, gFailures, gChecks);
    return 1;
}

} // namespace cytexyr::test

#define CYTEXYR_CHECK(expr) ::cytexyr::test::check((expr), #expr, __FILE__, __LINE__)
#define CYTEXYR_CHECK_NEAR(a, b, tol)                                                              \
    ::cytexyr::test::check(::cytexyr::test::near((a), (b), (tol)), #a " ~= " #b, __FILE__, __LINE__)
