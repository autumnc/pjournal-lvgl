#include "dict/dict_log.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace dictapp {

namespace dict {

bool log_enabled() {
    static const bool on = [] {
        const char *v = std::getenv("TYPIX_DICT_VERBOSE");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}

void log_verbose(const char *fmt, ...) {
    if(!log_enabled()) return;
    va_list ap;
    va_start(ap, fmt);
    std::fputs("[dict] ", stderr);
    std::vfprintf(stderr, fmt, ap);
    std::fputc('\n', stderr);
    va_end(ap);
}

}  // namespace dict

}  // namespace dictapp
