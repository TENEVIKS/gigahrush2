#include "app/app_prof_stats.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace giga::app {

bool skip_pass(const char* name) {
    if (!name || !*name) return false;
    static const std::string list = [] {
        const char* e = std::getenv("GIGA_SKIP");
        std::string s = e ? e : "";
        if (!s.empty())
            std::fprintf(stderr, "[skip] GIGA_SKIP=%s — measuring, not playing\n",
                         s.c_str());
        return s;
    }();
    return list.find(name) != std::string::npos;
}

float carve_ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<float, std::milli>(
               std::chrono::steady_clock::now() - t0)
        .count();
}

}
