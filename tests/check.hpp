#pragma once

#include <cstdio>
#include <print>

namespace vst2comp::test {
inline int failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

inline void report_failure(const char* file, int line, const char* expr) noexcept {
    try {
        std::println(stderr, "{}:{}: CHECK failed: {}", file, line, expr);
    } catch (...) {
        (void)std::fputs("CHECK failed\n", stderr);
    }
    ++failures;
}
} // namespace vst2comp::test

#define CHECK(expr)                                                                            \
    do {                                                                                       \
        if (const bool vst2comp_check_ok_ = static_cast<bool>(expr); !vst2comp_check_ok_) {    \
            vst2comp::test::report_failure(__FILE__, __LINE__, #expr);                         \
        }                                                                                      \
    } while (0)
