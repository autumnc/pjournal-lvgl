#pragma once

#include <lvgl.h>

#include "dict/dictionary.h"

// 词典列表屏:词典库目录下扫出来的一级子目录,一个一行。
//
// P0 阶段这一屏就是整个界面 —— 选中的词典记进设置里,下次开机还是它。搜索屏
// (ui_search) 和词条屏 (ui_entry) 接上之后,它退成「换词典」那一屏。
namespace dictapp {

namespace ui_library {

// 重扫词典目录。目录读不出来(不存在)是空表,不是错误。
void reload();

// 光标回到第一项,并把滚动位置带回去。
void reset_to_root();

// 光标底下那一部。表空返回 ok() 为 false 的。
const dict::Dictionary *current();

// 键盘。收下了返回 true。
bool key(int key);

// 触摸拖动。dy 是这一步相对上一步的纵向位移(手指往下拖为正)。
void drag(int dy);

// 画到 layer 上。命中表已经 begin() 过。
void draw(lv_obj_t *layer);

}  // namespace ui_library

}  // namespace dictapp
