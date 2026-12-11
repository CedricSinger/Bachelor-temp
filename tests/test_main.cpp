// Führt alle registrierten Testfälle aus

#include "test.hpp"

#include "sr/run_header.hpp"

#include <cstdio>

int main() {
    sr::print_run_header(stdout, "tests");
    int failed_cases = 0;
    for (const auto& c : sr_test::registry()) {
        const int before = sr_test::failures();
        c.fn();
        const bool ok = sr_test::failures() == before;
        if (!ok) ++failed_cases;
        std::printf("%s %s\n", ok ? "[ ok ]" : "[FAIL]", c.name);
    }
    std::printf("%zu cases, %d failed, %d failed checks\n",
                sr_test::registry().size(), failed_cases, sr_test::failures());
    return failed_cases == 0 ? 0 : 1;
}
