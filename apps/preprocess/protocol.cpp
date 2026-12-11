#include "protocol.hpp"

#include "sr/system_info.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

namespace sr::prep {

    // Auf stdout und an text_ anhängen
    void Protocol::printf(const char* fmt, ...) {
        va_list args;
        va_start(args, fmt);
        va_list copy;
        va_copy(copy, args);
        const int n = std::vsnprintf(nullptr, 0, fmt, copy);
        va_end(copy);
        std::vector<char> buf(static_cast<size_t>(n > 0 ? n : 0) + 1);
        std::vsnprintf(buf.data(), buf.size(), fmt, args);
        va_end(args);
        std::fputs(buf.data(), stdout);
        std::fflush(stdout);
        text_ += buf.data();
    }

    void Protocol::stage(const char* name, double seconds, const StageCounts& c) {
        const auto m = sr::sys::memory();
        auto col = [](const char* label, const std::optional<uint64_t>& v, int width) {
            char buf[64];
            if (v) std::snprintf(buf, sizeof buf, "%s %*s  ", label, width, fmt_count(*v).c_str());
            else std::snprintf(buf, sizeof buf, "%*s  ", static_cast<int>(std::strlen(label)) + 1 + width, "");
            return std::string(buf);
        };
        printf("[stage] %-30s %s%s%s%7.1f s  peak working %6.0f MB, peak commit %6.0f MB\n", name,
               col("nodes", c.nodes, 12).c_str(), col("edges", c.edges, 12).c_str(), col("pois", c.pois, 11).c_str(),
               seconds, m.peak_working_set / 1048576.0, m.peak_commit / 1048576.0);
    }

    std::string fmt_count(uint64_t n) {
        std::string s = std::to_string(n);
        for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), " ");
        return s;
    }

}  // namespace sr::prep
