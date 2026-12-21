#pragma once

#include <lvgl.h>

#include <string>

// 界面是哪一屏。搜索是起始屏(输入框 + 候选表);词条屏是它的下级(查一条出来看
// 正文);词典和设置是另外两个 tab,靠 F10 键在三个之间转。词条屏不占 tab 位 ——
// Esc 一律回搜索屏。
namespace dictapp {

enum class UiScreen {
    Search,
    Entry,
    Library,
    Settings,
};

void ui_go(UiScreen screen);
UiScreen ui_screen();

// 建根屏、扫字体、按共享设置挑主题和界面字号。main() 在 lv_init 之后调一次。
void ui_init();

// 设置里的主题/界面字号/字体改了之后重建 —— 字号变了所有间距都要跟着变,
// 所以是整屏重来一遍。
void ui_reload();

// 重画当前屏。app_tick() 在 dirty 时调,可重复调。
void ui_render();

// 主循环每圈调一次(不必等 dirty)。提示条到点自己消失要靠这里兑现。
void ui_tick();

// 键盘。浮层(电源菜单 / 背光条)先吃,没吃掉才轮到当前屏。
void ui_handle_key(int key);

// 触摸。命中的控件由界面自己维护的命中表决定。
void ui_handle_tap(int x, int y);

// 触摸拖动。转给当前屏的滚动 —— 这一屏没有可滚内容就当没发生。
void ui_handle_drag(int dy);

// 长按 / 选字拖动 / 松手(见 app.h 里那一组)。
bool ui_handle_long_press(int x, int y);
void ui_handle_select_move(int x, int y);
void ui_handle_select_end();

// 退出前收尾:该落盘的落盘。
void ui_shutdown();

// 底部提示条上的一句话,几秒后自己消失。任何线程都能调。
void ui_notice(const std::string &text);

// 界面 chrome 的像素缩放。基准字号是 27 —— 设备上的界面字默认 34,所以界面上
// 写死的纵向尺寸都要过这里,字号调大了才不会被正文盖住。
int ui_px(int base);

// 当前界面字号下的一行文字高度。
int ui_line_h();

// 屏幕尺寸。各屏排版都从这里取,不写死 1024×768。
int ui_screen_w();
int ui_screen_h();

// 当前是否正显示词典屏(pjournal 主界面里切走之后为 false)。
bool ui_is_active();

// 当前界面字体。浮窗查词挂在 pjournal 的 root 上,控件得自己带字体。
lv_font_t *ui_font();

}  // namespace dictapp
