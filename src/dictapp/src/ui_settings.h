#pragma once

#include <lvgl.h>

// 设置屏:正文字号、词典目录、默认词典、清缓存。都是词典自己的事(存在
// ~/.typix-dict/settings 下),不动和启动器共用的那份。
namespace dictapp {

namespace ui_settings {

// 光标回到第一项。
void reset_to_root();

// 画到 layer 上。命中表已经 begin() 过。
void draw(lv_obj_t *layer);

// 键盘。收下了返回 true。
bool key(int key);

}  // namespace ui_settings

}  // namespace dictapp
