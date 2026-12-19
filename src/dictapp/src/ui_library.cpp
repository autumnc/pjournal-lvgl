#include "ui_library.h"

#include "app.h"
#include "file_util.h"
#include "key_codes.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include "ui_entry.h"
#include "ui_kit.h"
#include "ui_search.h"
#include "util.h"

#include <algorithm>
#include <string>
#include <vector>

namespace dictapp {

namespace ui_library {

namespace {

std::vector<dict::Dictionary> g_dicts;
int g_sel = 0;
int g_offset = 0;  // 列表顶部被推上去了多少像素(滚动位置)

// 一行两部分:词典名 + 一行灰字(体积、有没有 mdd/css)。两行文字的高度加起来
// 再留点上下白。
int row_h() { return ui_line_h() * 2 + ui_px(18); }
int bar_h() { return ui_line_h() + ui_px(10); }
int list_top() { return bar_h() + ui_px(8); }
int list_bottom() { return ui_screen_h() - ui_px(16); }
int view_h() { return list_bottom() - list_top(); }

// 光标那一行整行落在可视区里。滚过头再夹回来,不让人把列表推成一片空白。
void ensure_visible() {
    const int vh = view_h();
    if(vh <= 0) return;
    const int rh = row_h();
    if(g_sel * rh < g_offset) g_offset = g_sel * rh;
    if((g_sel + 1) * rh > g_offset + vh) g_offset = (g_sel + 1) * rh - vh;
    const int max_off = std::max(0, (int)g_dicts.size() * rh - vh);
    g_offset = std::max(0, std::min(g_offset, max_off));
}

void select(int idx) {
    if(g_dicts.empty()) return;
    if(idx < 0 || idx >= (int)g_dicts.size()) return;
    g_sel = idx;
    const dict::Dictionary &d = g_dicts[idx];
    g_settings.set_last_dict(d.name);
    // 换词典 = 重新 open(内嵌字体整个换一批)。上次查的那个词在新词典里重查一遍,
    // 这样从词条屏回来看的就不是上一部的正文了;搜索框也跟着回到那个词。
    const std::string previous = ui_entry::current_key();
    ui_entry::open_dict(d);
    if(!previous.empty()) {
        ui_entry::lookup(previous);
        ui_search::set_query(previous);
    }
    // 切完就回搜索屏 —— 装载的进度、候选项都在那边看得见,留在这一屏只有一句提示。
    ui_go(UiScreen::Search);
    ui_notice("正在装载 " + d.name + "…");
}

std::string subtitle(const dict::Dictionary &d) {
    std::string s = format_size(d.total_bytes());
    if(d.mdd_path.empty()) s += "  ·  无资源";
    if(d.css_path.empty()) s += "  ·  无样式";
    return s;
}

}  // namespace

const dict::Dictionary *current() {
    if(g_sel < 0 || g_sel >= (int)g_dicts.size()) return nullptr;
    return &g_dicts[(size_t)g_sel];
}

void reload() {
    g_dicts = dict::scan_dictionaries(g_settings.library_dir());
    // 光标落回上次用的那部 —— 列表是按名字排的,位置得按名字找回来。
    const std::string last = g_settings.last_dict();
    g_sel = 0;
    g_offset = 0;
    for(size_t i = 0; i < g_dicts.size(); ++i) {
        if(!last.empty() && g_dicts[i].name == last) {
            g_sel = (int)i;
            break;
        }
    }
    ensure_visible();
}

void reset_to_root() {
    g_sel = 0;
    g_offset = 0;
}

bool key(int key) {
    if(g_dicts.empty()) return false;
    switch(key) {
    case 'k':
    case KEY_UP:
        if(g_sel > 0) --g_sel;
        ensure_visible();
        return true;
    case 'j':
    case KEY_DOWN:
        if(g_sel + 1 < (int)g_dicts.size()) ++g_sel;
        ensure_visible();
        return true;
    case KEY_HOME:
        g_sel = 0;
        ensure_visible();
        return true;
    case KEY_END:
        g_sel = (int)g_dicts.size() - 1;
        ensure_visible();
        return true;
    case 'h':
    case 'l':
    case KEY_PAGE_UP:
    case KEY_PAGE_DOWN: {
        const int rows = std::max(1, view_h() / row_h());
        g_sel += (key == KEY_PAGE_DOWN || key == 'l' ? rows : -rows);
        g_sel = std::max(0, std::min(g_sel, (int)g_dicts.size() - 1));
        ensure_visible();
        return true;
    }
    case '\n':
    case '\r':
    case KEY_LSHIFT_TAP:
        select(g_sel);
        return true;
    default:
        return false;
    }
}

void drag(int dy) {
    if(g_dicts.empty()) return;
    const int max_off = std::max(0, (int)g_dicts.size() * row_h() - view_h());
    g_offset = std::max(0, std::min(g_offset - dy, max_off));
    // 拖到底之后光标跟着走到看得见的范围里,不然再按上下键会从看不见的地方开始。
    const int top_row = g_offset / row_h();
    const int bottom_row = (g_offset + view_h()) / row_h();
    if(g_sel < top_row) g_sel = top_row;
    if(g_sel > bottom_row) g_sel = bottom_row;
    if(g_sel >= (int)g_dicts.size()) g_sel = (int)g_dicts.size() - 1;
}

void draw(lv_obj_t *layer) {
    const int w = ui_screen_w();

    // 标题栏。右边那行是「第几部 / 共几部」,列表长了不至于不知道光标在哪。
    lv_obj_t *title = ui_kit::label(layer, "词典", g_theme.heading);
    lv_obj_set_pos(title, ui_px(20), ui_px(5));
    if(!g_dicts.empty()) {
        char buf[48];
        snprintf(buf, sizeof(buf), "%d / %d", g_sel + 1, (int)g_dicts.size());
        lv_obj_t *right = ui_kit::label(layer, buf, g_theme.muted);
        lv_obj_align(right, LV_ALIGN_TOP_RIGHT, -ui_px(20), ui_px(5));
    }
    ui_kit::box(layer, 0, bar_h(), w, 1, g_theme.muted);

    if(g_dicts.empty()) {
        // 「没有词典」不是错。告诉人去哪儿放,比一句「加载失败」有用。
        const std::string dir = g_settings.library_dir();
        lv_obj_t *l1 = ui_kit::label(layer, "没有找到词典", g_theme.fg);
        lv_obj_set_pos(l1, ui_px(24), list_top() + ui_px(24));
        lv_obj_t *l2 = ui_kit::label(
            layer, dir_exists(dir) ? dir + " 里还没有词典" : dir + " 不存在", g_theme.muted);
        lv_obj_set_pos(l2, ui_px(24), list_top() + ui_px(24) + ui_line_h() + ui_px(8));
        lv_obj_t *l3 =
            ui_kit::label(layer, "把 .mdx 放在这里,或放进一个子目录", g_theme.muted);
        lv_obj_set_pos(l3, ui_px(24),
                       list_top() + ui_px(24) + (ui_line_h() + ui_px(8)) * 2);
        return;
    }

    const int top = list_top();
    const int bottom = list_bottom();
    const int rh = row_h();
    for(int i = 0; i < (int)g_dicts.size(); ++i) {
        const int ry = top + i * rh - g_offset;
        if(ry + rh <= top) continue;  // 被标题栏盖住的那几行不画
        if(ry >= bottom) break;
        const dict::Dictionary &d = g_dicts[i];
        const bool sel = i == g_sel;
        if(sel) ui_kit::box(layer, ui_px(12), ry, w - ui_px(24), rh - ui_px(6), g_theme.fg);

        const lv_color_t name_col = sel ? g_theme.bg : g_theme.fg;
        const lv_color_t sub_col = sel ? g_theme.bg : g_theme.muted;
        lv_obj_t *name = ui_kit::label(layer, d.name, name_col);
        lv_obj_set_pos(name, ui_px(24), ry + ui_px(6));
        lv_obj_t *sub = ui_kit::label(layer, subtitle(d), sub_col);
        lv_obj_set_pos(sub, ui_px(24), ry + ui_px(6) + ui_line_h() + ui_px(2));

        const int idx = i;
        ui_kit::hit(ui_px(12), ry, w - ui_px(12), ry + rh - ui_px(6), [idx] {
            // 点哪部选哪部,不依赖当前光标在哪。
            select(idx);
        });
    }
}

}  // namespace ui_library

}  // namespace dictapp
