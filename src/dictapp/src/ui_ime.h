#pragma once

#include <lvgl.h>

#include <functional>

// 光标跟随式输入法候选框。字典 app 的搜索框和内联编辑器共用:框贴着光标行
// 摆放,下方放不下就翻到上方,横向跟着光标并夹在屏幕内。
namespace dictapp {

namespace ui_ime {

// cursor_x 光标 x(屏幕坐标)。y_below 是放下面时的框顶候选,y_above_base 是
// 翻上去时框底要贴的行顶。pick(idx) 在点按第 idx 个候选时调用。
void draw_follow(lv_obj_t *layer, int cursor_x, int y_below, int y_above_base,
                 const std::function<void(int)> &pick);

}  // namespace ui_ime

}  // namespace dictapp
