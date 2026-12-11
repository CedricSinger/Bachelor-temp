// Tests: Build-Angaben, Speicher, Zeitmessung

#include "test.hpp"

#include "sr/build_info.hpp"
#include "sr/system_info.hpp"

#include <string>
#include <vector>

TEST_CASE("build info is filled in") {
    CHECK(std::string(sr::build::version()).size() > 0);
    CHECK(std::string(sr::build::compiler()).size() > 0);
    CHECK(sr::build::summary().find(sr::build::build_type()) != std::string::npos);
}

// Release-Build muss optimiert sein und ohne assert laufen
TEST_CASE("release build is optimized and has no asserts") {
    if (std::string(sr::build::build_type()) == "Release") {
        CHECK(sr::build::optimized());
        CHECK(!sr::build::asserts_enabled());
    }
}

TEST_CASE("machine info reports threads and RAM") {
    const auto m = sr::sys::machine();
    CHECK(m.hardware_threads > 0);
    CHECK(m.total_ram_bytes > 0);
}

// Globale Senke gegen Wegoptimieren
char* volatile g_sink = nullptr;

// 64 MB beschreiben -> Speicherzähler müssen wachsen
TEST_CASE("memory counters grow with a touched 64 MB allocation") {
    const auto before = sr::sys::memory();
    std::vector<char> block(64u << 20);
    g_sink = block.data();
    for (size_t i = 0; i < block.size(); i += 4096) g_sink[i] = 1;   // jede Seite beschreiben
    const auto after = sr::sys::memory();
    CHECK(after.working_set > 0);
    CHECK(after.peak_working_set >= after.working_set);
    CHECK(after.working_set >= before.working_set + (48u << 20));
    CHECK(after.commit >= before.commit + (48u << 20));
    g_sink = nullptr;
}

TEST_CASE("timer is monotonic") {
    sr::sys::Timer t;
    volatile unsigned long long x = 0;
    for (int i = 0; i < 1000000; ++i) x = x + i;
    const double a = t.seconds();
    const double b = t.seconds();
    CHECK(a >= 0.0);
    CHECK(b >= a);
}
