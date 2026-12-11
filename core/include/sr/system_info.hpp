#pragma once
// Hardware-, Speicher- und Zeitangaben für Messprotokolle

#include <chrono>
#include <cstdint>
#include <string>

namespace sr::sys {

    struct Machine {
        std::string cpu;
        unsigned hardware_threads;  // logische Kerne
        uint64_t total_ram_bytes;   // physischer RAM
        std::string os;
    };
    Machine machine();
    std::string machine_summary();

    // Speicher des eigenen Prozesses in Byte (0 = unbekannt)
    struct Memory {
        uint64_t working_set = 0;       // aktuell im RAM
        uint64_t peak_working_set = 0;  // Spitze
        uint64_t commit = 0;            // privat zugesagt
        uint64_t peak_commit = 0;       // Spitze
    };
    Memory memory();
    std::string memory_summary();

    // Prozess an einen Kern binden (ruhigere Messungen), Rückgabe leer = ok
    std::string pin_to_core(unsigned core);

    // Stoppuhr (steady_clock)
    class Timer {
    public:
        Timer() : start_(std::chrono::steady_clock::now()) {}
        void reset() { start_ = std::chrono::steady_clock::now(); }
        double seconds() const {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count();
        }
        double millis() const { return seconds() * 1e3; }
    private:
        std::chrono::steady_clock::time_point start_;
    };

}  // namespace sr::sys
