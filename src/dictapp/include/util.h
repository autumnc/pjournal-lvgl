#pragma once

#include <cstdint>
#include <string>

// 当前用户家目录。~/Books、~/.typix-reader 都从这里接出去,不写死 /root ——
// 那只有 root 进得去,换个用户跑就全线失效。
namespace dictapp {

std::string home_dir();

// 字节 → "12.3 MB" / "840 KB"。
std::string format_size(long long bytes);

// 秒 → "mm:ss" / "H:MM:SS"。负数是 0。
std::string format_duration(int seconds);

// 阅读时长 → "2 小时 13 分" / "47 分钟" / "不到 1 分钟"。统计页专用。
std::string format_reading_span(long long ms);

// epoch 毫秒 → "YYYY-MM-DD" 本地时间。0 或负数给空串。
std::string format_date_ms(int64_t ms);

// epoch 毫秒 → "MM-DD HH:MM" 本地时间。0 或负数给空串。
std::string format_time_ms(int64_t ms);

// 按 UTF-8 字符(不是字节)截到 n 个字符,超出补 "…"。
std::string utf8_truncate(const std::string &text, size_t chars);

// 删掉最后一个 UTF-8 字符。空串是空操作。
void utf8_pop_back(std::string &text);

// 数一下 UTF-8 字符数(不是字节数)。进度百分比/字数统计要用。
size_t utf8_count(const std::string &text);

}  // namespace dictapp
