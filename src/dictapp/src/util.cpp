#include "util.h"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <pwd.h>
#include <unistd.h>

namespace dictapp {

std::string home_dir() {
    const char *home = getenv("HOME");
    if(home && *home) return home;
    // HOME 没设时(从 runsvdir、cron 之类的地方起)按 uid 查真实家目录,
    // 查不到再退到根 —— 都好过硬编码 /root。
    if(struct passwd *pw = getpwuid(getuid())) return pw->pw_dir;
    return "/";
}

std::string format_size(long long bytes) {
    const char *unit = "B";
    double value = (double)bytes;
    if(bytes >= 1024LL * 1024 * 1024) {
        value = (double)bytes / (1024.0 * 1024 * 1024);
        unit = "GB";
    } else if(bytes >= 1024 * 1024) {
        value = (double)bytes / (1024.0 * 1024);
        unit = "MB";
    } else if(bytes >= 1024) {
        value = (double)bytes / 1024.0;
        unit = "KB";
    }
    char buf[32];
    snprintf(buf, sizeof(buf), value >= 100 ? "%.0f %s" : "%.1f %s", value, unit);
    return buf;
}

std::string format_duration(int seconds) {
    if(seconds < 0) seconds = 0;
    char buf[24];
    if(seconds >= 3600)
        snprintf(buf, sizeof(buf), "%d:%02d:%02d", seconds / 3600, (seconds / 60) % 60,
                 seconds % 60);
    else
        snprintf(buf, sizeof(buf), "%02d:%02d", seconds / 60, seconds % 60);
    return buf;
}

std::string format_reading_span(long long ms) {
    if(ms <= 0) return "0 分钟";
    const long long minutes = ms / 60000;
    if(minutes < 1) return "不到 1 分钟";
    if(minutes < 60) return std::to_string(minutes) + " 分钟";
    const long long hours = minutes / 60;
    const long long rest = minutes % 60;
    if(rest == 0) return std::to_string(hours) + " 小时";
    return std::to_string(hours) + " 小时 " + std::to_string(rest) + " 分";
}

static bool local_tm(int64_t ms, struct tm *out) {
    if(ms <= 0) return false;
    const time_t seconds = (time_t)(ms / 1000);
    return localtime_r(&seconds, out) != nullptr;
}

std::string format_date_ms(int64_t ms) {
    struct tm tm {};
    if(!local_tm(ms, &tm)) return "";
    char buf[16];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    return buf;
}

std::string format_time_ms(int64_t ms) {
    struct tm tm {};
    if(!local_tm(ms, &tm)) return "";
    char buf[24];
    snprintf(buf, sizeof(buf), "%02d-%02d %02d:%02d", tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
             tm.tm_min);
    return buf;
}

size_t utf8_count(const std::string &text) {
    size_t count = 0;
    for(unsigned char c : text) {
        if((c & 0xC0) != 0x80) count++;
    }
    return count;
}

std::string utf8_truncate(const std::string &text, size_t chars) {
    size_t count = 0;
    size_t i = 0;
    while(i < text.size() && count < chars) {
        const unsigned char c = (unsigned char)text[i];
        size_t len = 1;
        if((c & 0xE0) == 0xC0) len = 2;
        else if((c & 0xF0) == 0xE0) len = 3;
        else if((c & 0xF8) == 0xF0) len = 4;
        if(i + len > text.size()) break;
        i += len;
        count++;
    }
    if(i >= text.size()) return text;
    return text.substr(0, i) + "…";
}

void utf8_pop_back(std::string &text) {
    while(!text.empty()) {
        const unsigned char c = (unsigned char)text.back();
        text.pop_back();
        // 0b10xxxxxx 是续字节,一直删到起始字节为止(起始字节本身也删掉了)。
        if((c & 0xC0) != 0x80) return;
    }
}

}  // namespace dictapp
