#pragma once
// Kopfzeilen jedes Programms (Build + Hardware)

#include "sr/build_info.hpp"
#include "sr/system_info.hpp"

#include <cstdio>

namespace sr {

    // Ohne Optimierung zusätzlich Warnung
    inline void print_run_header(std::FILE* out, const char* program) {
        std::fprintf(out, "[%s] build:   %s\n", program, build::summary().c_str());
        std::fprintf(out, "[%s] machine: %s\n", program, sys::machine_summary().c_str());
        if (!build::optimized())
            std::fprintf(out, "[%s] WARNING: unoptimized build - timings are not meaningful\n", program);
    }

}  // namespace sr
