#pragma once

// 诊断日志。设备上跑的时候「某支 woff 解不开」「某张图没找到」这类话是纯噪音,
// 但主机侧查「扩展区为什么掉豆腐」时它们就是唯一的线索 —— 所以默认闭嘴,靠
// TYPIX_DICT_VERBOSE=1 打开。一次性读环境变量,不做锁。
namespace dictapp {

namespace dict {

bool log_enabled();

void log_verbose(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

}  // namespace dict

}  // namespace dictapp
