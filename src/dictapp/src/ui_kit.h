#pragma once

#include <lvgl.h>

#include <functional>
#include <string>

// 界面小工具,所有屏共用。控件一律不带回调 —— 点击落在哪由这里的命中表决定,
// 反查时从后往前扫(后画的在上面)。界面每次重画都整片重建,回调跟着控件一起埋,
// 留着反而容易悬空。
namespace dictapp {

namespace ui_kit {

// 每帧开头调一次:记住当前内容层和界面字体,清空命中表。
void begin(lv_obj_t *layer, lv_font_t *font);
lv_font_t *font();
lv_obj_t *layer();

lv_obj_t *label(lv_obj_t *parent, const std::string &text, lv_color_t color);
lv_obj_t *label(lv_obj_t *parent, const std::string &text, lv_font_t *f, lv_color_t color);

// 实心矩形(选中态底、分隔线、进度条槽)。opa 换个半透明的值就是一层能透出底下
// 正文的蒙色 —— 阅读页拖动中的选区要的就是这个:盖住一层颜色,字还得看得见。
lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t color,
              lv_opa_t opa = LV_OPA_COVER);

void hit(int x0, int y0, int x1, int y1, std::function<void()> action);

// 命中表的纵向偏移。控件画在「整体平移过的容器」里时,视觉位置和屏幕坐标差了这么
// 多,但控件是挂在容器上的、位置只能按容器算 —— 画之前把偏移设成平移量(通常是个
// 负数),这一段的 hit() 就都自动换算回屏幕坐标。begin() 会清成 0。
void set_hit_offset_y(int dy);

bool dispatch(int x, int y);

}  // namespace ui_kit

}  // namespace dictapp
