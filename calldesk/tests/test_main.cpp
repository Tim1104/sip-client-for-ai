// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstring>

#include "test_harness.h"

int main() {
    int passed = 0;
    int failed_cases = 0;
    for (const auto& tc : testfw::registry()) {
        testfw::current_failed() = false;
        const int before_checks = testfw::checks();
        tc.fn();
        const bool ok = !testfw::current_failed();
        if (ok) {
            ++passed;
        } else {
            ++failed_cases;
            std::fprintf(stderr, "FAILED test: %s\n", tc.name);
        }
        (void)before_checks;
    }
    std::printf("ALL TESTS: %d passed, %d failed, %d assertions\n", passed, failed_cases,
                testfw::checks());
    return failed_cases == 0 ? 0 : 1;
}
