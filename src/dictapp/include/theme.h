#pragma once

#include <lvgl.h>

#include <string>
#include <vector>

// 配色表和 typix-launcher / pjournal 的 app_ui.cpp 是同一份。三个程序读同一个
// ~/.pjournal-lvgl/settings/theme,主题一改必须一起变,所以这张表只能各抄一份 ——
// 这是本工程唯一刻意重复的东西。以后加主题,那边加这里也要跟着加。
namespace dictapp {

struct Theme {
    lv_color_t bg;
    lv_color_t fg;
    lv_color_t muted;
    lv_color_t accent;
    lv_color_t heading;
    // 正文和纸张。阅读页单独一对:多数主题里正文色比界面正文更软一点(长文
    // 全白背景全黑字看久了累),但 "contrast" 那种就是要它硬。
    lv_color_t paper;
    lv_color_t ink;
};

struct ThemeDef {
    const char *id;
    const char *label;
    uint32_t bg, fg, muted, accent, heading, paper, ink;
};

const ThemeDef *theme_def(const std::string &id);
const std::vector<ThemeDef> &theme_table();

// 按当前 g_settings.theme() 刷一遍 g_theme。
void theme_reload();

// 当前主题的原始定义。阅读页要把 paper/ink 交给不认 lv_color_t 的渲染层,
// 从颜色对象反推 0xRRGGBB 会受色深影响,不如直接拿这张表里的数。
const ThemeDef &theme_current();

// 当前配色。所有界面代码都读它,不直接写死颜色。
extern Theme g_theme;

}  // namespace dictapp
