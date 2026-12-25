// SPDX-License-Identifier: GPL-3.0-or-later
// 极简单测框架（零依赖）：TEST(name) 注册，CHECK/CHECK_EQ 断言，main 统一汇总
#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace testfw {

struct TestCase {
    const char* name;
    void (*fn)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

inline int& checks() {
    static int n = 0;
    return n;
}

inline int& failures() {
    static int n = 0;
    return n;
}

inline bool& current_failed() {
    static bool f = false;
    return f;
}

struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

inline void report_fail(const char* file, int line, const std::string& expr) {
    ++failures();
    current_failed() = true;
    std::fprintf(stderr, "  FAIL %s:%d: %s\n", file, line, expr.c_str());
}

}  // namespace testfw

#define TEST(name)                                                          \
    static void test_##name();                                              \
    static ::testfw::Registrar reg_##name(#name, test_##name);              \
    static void test_##name()

#define CHECK(cond)                                                         \
    do {                                                                    \
        ++::testfw::checks();                                               \
        if (!(cond)) ::testfw::report_fail(__FILE__, __LINE__, #cond);      \
    } while (0)

#define CHECK_EQ(a, b)                                                      \
    do {                                                                    \
        ++::testfw::checks();                                               \
        auto&& _a = (a);                                                    \
        auto&& _b = (b);                                                    \
        if (!(_a == _b)) {                                                  \
            ::testfw::report_fail(__FILE__, __LINE__, #a " == " #b);        \
        }                                                                   \
    } while (0)
