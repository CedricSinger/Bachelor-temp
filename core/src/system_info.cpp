// Betriebssystemabhängige Teile (Windows, Linux)

#include "sr/system_info.hpp"

#include <cstdio>
#include <cstring>
#include <thread>

#if defined(_WIN32)
// sonst Makros min/max
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <psapi.h>
#elif defined(__linux__)
#  include <fstream>
#  include <sched.h>
#  include <unistd.h>
#endif

#if defined(__x86_64__) || defined(__i386__)
#  include <cpuid.h>
#endif

namespace sr::sys {

    namespace {

        // Prozessorname über CPUID
        std::string cpu_brand() {
#if defined(__x86_64__) || defined(__i386__)
            unsigned regs[12] = {};
            unsigned max_ext = __get_cpuid_max(0x80000000u, nullptr);
            if (max_ext < 0x80000004u) return "unknown";
            for (unsigned i = 0; i < 3; ++i)
                __get_cpuid(0x80000002u + i, &regs[4 * i], &regs[4 * i + 1], &regs[4 * i + 2], &regs[4 * i + 3]);
            char brand[49] = {};
            std::memcpy(brand, regs, 48);
            std::string s(brand);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
            size_t first = s.find_first_not_of(' ');
            return first == std::string::npos ? "unknown" : s.substr(first);
#else
            return "unknown";
#endif
        }

        // Physischer Arbeitsspeicher in Byte
        uint64_t total_ram() {
#if defined(_WIN32)
            MEMORYSTATUSEX st{};
            st.dwLength = sizeof(st);
            return GlobalMemoryStatusEx(&st) ? st.ullTotalPhys : 0;
#elif defined(__linux__)
            long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGE_SIZE);
            return pages > 0 && page > 0 ? uint64_t(pages) * uint64_t(page) : 0;
#else
            return 0;
#endif
        }

        std::string mb(uint64_t bytes) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.0f MB", double(bytes) / (1024.0 * 1024.0));
            return buf;
        }

    }  // namespace

    Machine machine() {
        Machine m;
        m.cpu = cpu_brand();
        m.hardware_threads = std::thread::hardware_concurrency();   // logische Kerne
        m.total_ram_bytes = total_ram();
#if defined(_WIN32)
        m.os = "Windows";
#elif defined(__linux__)
        m.os = "Linux";
#else
        m.os = "unknown";
#endif
        return m;
    }

    std::string machine_summary() {
        Machine m = machine();
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%s | %u threads | %.1f GB RAM | %s",
                      m.cpu.c_str(), m.hardware_threads,
                      double(m.total_ram_bytes) / (1024.0 * 1024.0 * 1024.0), m.os.c_str());
        return buf;
    }

    // Working Set und Commit mit Spitzenwerten (Linux: VmRSS, VmHWM)
    Memory memory() {
        Memory r;
#if defined(_WIN32)
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(GetCurrentProcess(),
                                 reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            r.working_set = pmc.WorkingSetSize;
            r.peak_working_set = pmc.PeakWorkingSetSize;
            r.commit = pmc.PrivateUsage;
            r.peak_commit = pmc.PeakPagefileUsage;
        }
#elif defined(__linux__)
        std::ifstream in("/proc/self/status");
        std::string key;
        uint64_t kb;
        std::string unit;
        while (in >> key) {
            if (key == "VmRSS:" && in >> kb >> unit) r.working_set = kb * 1024;
            else if (key == "VmHWM:" && in >> kb >> unit) r.peak_working_set = kb * 1024;
            // VmData: private Daten (Heap, anonyme Mappings) ~ Commit/Private Bytes unter Windows;
            // eine Spitze dafür gibt es unter Linux nicht, peak_commit bleibt 0
            else if (key == "VmData:" && in >> kb >> unit) r.commit = kb * 1024;
            else in.ignore(4096, '\n');
        }
#endif
        return r;
    }

    std::string memory_summary() {
        Memory m = memory();
        return "working " + mb(m.working_set) + " (peak " + mb(m.peak_working_set) + "), commit " +
               mb(m.commit) + (m.peak_commit ? " (peak " + mb(m.peak_commit) + ")" : "");
    }

    std::string pin_to_core(unsigned core) {
        if (core >= 64) return "core " + std::to_string(core) + " not supported (max 63)";
#if defined(_WIN32)
        // Nur auf Kern core laufen, hohe Priorität
        std::string r;
        if (!SetProcessAffinityMask(GetCurrentProcess(), DWORD_PTR(1) << core))
            r += "affinity failed (error " + std::to_string(GetLastError()) + ") ";
        if (!SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS))
            r += "priority failed (error " + std::to_string(GetLastError()) + ")";
        return r;
#elif defined(__linux__)
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(core, &set);
        if (sched_setaffinity(0, sizeof(set), &set) != 0) return "affinity failed";
        return "";   // Linux: Priorität bleibt
#else
        return "not supported on this system";
#endif
    }

}  // namespace sr::sys
