#pragma once
// Build-Angaben für jede Messausgabe

#include <string>

namespace sr::build {

    const char* version();
    const char* build_type();
    const char* compiler();
    const char* flags();          // Flags des Build-Typs
    const char* git_revision();   // "-dirty" bei lokalen Änderungen

    // Tatsächlich wirksame Eigenschaften (vom Compiler)
    bool optimized();
    bool asserts_enabled();

    // Eine Zeile
    std::string summary();

}  // namespace sr::build
