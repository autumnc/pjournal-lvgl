#pragma once

#include <lvgl.h>

#include <string>

// 词典屏。pjournal 主界面里排在浮墨笔记后面的那个入口,由 app_ui 转发
// 进入/绘制/按键/文字输入,词典自己的状态和 LVGL 对象都在 dictapp 里维护。
namespace dictapp {

// 进入词典屏:读共享设置,准备 root,首次进入时装载词典。
void create();

// 按当前状态重绘。
void render();

// 键盘按键。本屏吃掉所有键(含背光、输入法切换)。
void handle_key(int key);

// 主循环 tick:处理后台装载结果、提示条和背光浮层。离开词典屏时也要调用,
// 这样后台工作线程投回来的闭包不会堆着。
void tick();

// 离开词典屏:收画布、清 root、关输入法,并停止显示。
void leave();

// 退出前收尾:停掉后台工作线程队列。
void shutdown();

// 输入法上屏/外部注入文字。
void insert_utf8(const std::string &text);

// 剪贴板历史粘贴。返回 false 表示当前没有可输入的目标。
bool paste_text(const std::string &text);

// 编辑器里的浮窗查词(Alt+D)。浮窗挂在 parent 上,键全部归它;Esc 由宿主关闭。
bool quick_open(lv_obj_t *parent);
bool quick_active();
void quick_close();
bool quick_handle_key(int key);
void quick_insert_utf8(const std::string &text);
bool quick_paste_text(const std::string &text);
lv_obj_t *quick_textarea();

}  // namespace dictapp
