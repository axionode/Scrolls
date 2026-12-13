#pragma once
// Minimal test runner (ADR-0019). Writes test-results.txt next to the binary.
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <vector>

namespace sctest {
inline int g_fail = 0, g_checks = 0;
inline FILE* g_log = nullptr;
inline void logf(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    va_end(a);
    if (g_log) { va_start(a, fmt); std::vfprintf(g_log, fmt, a); va_end(a); std::fflush(g_log); }
}
inline std::vector<std::pair<const char*, std::function<void()>>>& registry() {
    static std::vector<std::pair<const char*, std::function<void()>>> r;
    return r;
}
struct Reg { Reg(const char* n, std::function<void()> f) { registry().emplace_back(n, std::move(f)); } };
}  // namespace sctest

#define TEST(name) static void name(); static sctest::Reg reg_##name(#name, name); static void name()
#define CHECK(...) do { ++sctest::g_checks; if (!(__VA_ARGS__)) { ++sctest::g_fail; sctest::logf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #__VA_ARGS__); } } while (0)
