#pragma once

#include <string>

bool linux_input_start(const std::string &device);
bool linux_input_start_console_modifiers();
bool linux_input_start_console();

// 阻塞最多 timeout_ms,直到有按键排队(或超时)。主循环用它替代固定 usleep:
// 平时可以睡久一点省电,按键由输入线程立刻唤醒。
void linux_input_wait(int timeout_ms);
