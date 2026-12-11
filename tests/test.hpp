#pragma once
// Minimales Test-Framework: TEST_CASE registriert Fall, CHECK zählt Fehler ohne abzubrechen

#include <cstdio>
#include <functional>
#include <vector>

namespace sr_test {

    struct Case {
        const char* name;
        std::function<void()> fn;
    };

    // Liste aller Testfälle
    inline std::vector<Case>& registry() {
        static std::vector<Case> cases;
        return cases;
    }

    inline int& failures() {
        static int n = 0;
        return n;
    }

    struct Registrar {
        Registrar(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
    };

}  // namespace sr_test

#define SR_TEST_CAT2(a, b) a##b
#define SR_TEST_CAT(a, b) SR_TEST_CAT2(a, b)

#define TEST_CASE(name)                                                                   \
    static void SR_TEST_CAT(sr_test_fn_, __LINE__)();                                     \
    static ::sr_test::Registrar SR_TEST_CAT(sr_test_reg_, __LINE__)(name, &SR_TEST_CAT(sr_test_fn_, __LINE__)); \
    static void SR_TEST_CAT(sr_test_fn_, __LINE__)()

#define CHECK(expr)                                                                       \
    do {                                                                                  \
        if (!(expr)) {                                                                    \
            ++::sr_test::failures();                                                      \
            std::fprintf(stderr, "  FAILED %s:%d: %s\n", __FILE__, __LINE__, #expr);      \
        }                                                                                 \
    } while (0)
