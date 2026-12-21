#include "ui_settings.h"

#include "app.h"
#include "dict/dict_session.h"
#include "file_util.h"
#include "key_codes.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include "ui_dict.h"
#include "ui_edit.h"
#include "ui_entry.h"
#include "ui_kit.h"
#include "ui_library.h"
#include "util.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>

namespace dictapp {

namespace ui_settings {

namespace {

enum Row { RowFont = 0, RowDir, RowDict, RowCache, RowCount };

int g_row = RowFont;

int bar_h() { return ui_line_h() + ui_px(12); }
// 只有名字那一行的高度,以及名字下面再带一行灰字说明时的高度。两者不一样,所以
// 排版时高度要一行一行累加,不能拿「第几行 × 一个固定行高」去算。
int row_h() { return ui_line_h() + ui_px(14); }
int row_h_hint() { return ui_line_h() * 2 + ui_px(18); }
int list_top() { return bar_h() + ui_px(12); }

// 正文字号的档位。1px 一档太碎,设备上按一次要等重排(整篇重建文档),4px 一档
// 三下就能看出明显变化。
constexpr int kFontStep = 4;

void bump_font(int delta) {
    const int px = g_settings.entry_font_size() + delta * kFontStep;
    const int clamped = std::max(16, std::min(72, px));
    if(clamped == g_settings.entry_font_size()) {
        ui_notice("已经到头了");
        return;
    }
    g_settings.set_own("entry_font_size", std::to_string(clamped));
    if(!ui_dict::ready()) {
        // 还没装载完:字号写进设置了,下一次 open/查词会带着它走。这会儿没有文档
        // 可重排。
        ui_notice("词典装载完生效");
        return;
    }
    ui_entry::relayout();
    ui_notice("正文字号 " + std::to_string(clamped) + "px");
}

std::string trim_space(const std::string &s) {
    size_t lo = 0, hi = s.size();
    while(lo < hi && (s[lo] == ' ' || s[lo] == '\t' || s[lo] == '\r' || s[lo] == '\n')) ++lo;
    while(hi > lo && (s[hi - 1] == ' ' || s[hi - 1] == '\t' || s[hi - 1] == '\r' ||
                      s[hi - 1] == '\n'))
        --hi;
    return s.substr(lo, hi - lo);
}

// 手打的路径宽松一点:剥掉首尾空白,认 ~,相对路径当作家目录下面,再做一次
// 规范化(去重复斜杠、. 和 ..)。空串表示输入不可用。
std::string normalize_dir_input(const std::string &raw) {
    std::string s = trim_space(raw);
    if(s.empty()) return {};
    if(s == "~")
        s = home_dir();
    else if(s.size() >= 2 && s[0] == '~' && s[1] == '/')
        s = home_dir() + s.substr(1);
    if(!is_absolute(s)) s = path_join(home_dir(), s);
    return path_normalize(s);
}

void open_dir_editor() {
    ui_edit::open("词典库目录", g_settings.library_dir(),
                  [](bool ok, const std::string &text) {
                      if(!ok) return;
                      const std::string path = normalize_dir_input(text);
                      if(path.empty()) {
                          ui_notice("目录不能为空");
                          return;
                      }
                      g_settings.set_library_dir(path);
                      ui_library::reload();
                      if(!dir_exists(path))
                          ui_notice("目录不存在,请检查:" + path);
                      else
                          ui_notice("词典目录已更新");
                      app_invalidate();
                  });
}

std::string human_bytes(size_t bytes) {
    char buf[48];
    if(bytes >= 1024u * 1024u)
        snprintf(buf, sizeof(buf), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else if(bytes >= 1024u) snprintf(buf, sizeof(buf), "%.0f KB", (double)bytes / 1024.0);
    else snprintf(buf, sizeof(buf), "%zu B", bytes);
    return buf;
}

// 一行设置项:左边名字(有说明时下面再跟一行灰字)、右边当前值。y 是绝对位置,返回
// 这一行占掉的高度 —— 有说明的那几行更高,按「第几行 × 固定行高」排会互相压住。
int draw_row(lv_obj_t *layer, int idx, int y, const std::string &name,
             const std::string &value, const std::string &hint, std::function<void()> action,
             const std::function<void(int, int, int, int)> &extra_hits = nullptr) {
    const int w = ui_screen_w();
    const bool sel = idx == g_row;
    const int h = hint.empty() ? row_h() : row_h_hint();
    if(sel) ui_kit::box(layer, ui_px(12), y, w - ui_px(24), h - ui_px(6), g_theme.fg);

    lv_obj_t *l = ui_kit::label(layer, name, sel ? g_theme.bg : g_theme.fg);
    lv_obj_set_pos(l, ui_px(24), y + ui_px(6));
    lv_obj_t *v = ui_kit::label(layer, value, sel ? g_theme.bg : g_theme.muted);
    lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -ui_px(24), y + ui_px(6));
    if(!hint.empty()) {
        // 选中时底色是 fg,说明行也得跟着换成 bg,不然白底白字。
        lv_obj_t *h_lab = ui_kit::label(layer, hint, sel ? g_theme.bg : g_theme.muted);
        lv_obj_set_pos(h_lab, ui_px(24), y + ui_px(6) + ui_line_h() + ui_px(2));
    }
    if(extra_hits) extra_hits(y, y + h - ui_px(6), ui_px(24), w - ui_px(24));
    else ui_kit::hit(ui_px(12), y, w - ui_px(12), y + h - ui_px(6), std::move(action));
    return h;
}

// 缓存和那几行诊断都要读 Session 里的数。这些数只有两段装载都落地了才算数:字体
// 那一段工作线程正在写 font_faces_ / font_bytes_(所以 busy() 也是真的),再往前
// 索引都没建好。这里统一收口成一个判据,免得每处各写一遍还写漏。
bool stats_ready() { return ui_dict::ready() && !ui_dict::busy(); }

// 「还不能读」时那句话该说什么 —— 分的越细越帮得上忙(字体那十几秒最容易让人
// 以为卡住了)。索引先就绪,所以这里说的是「字体还在装」那一段。
std::string stats_pending_note() {
    if(!ui_dict::ready()) return "词典还没装载完";
    const std::string &stage = ui_dict::stage();
    return stage.empty() ? "词典装载中" : stage + "中";
}

void clear_cache() {
    dict::Session *s = stats_ready() ? ui_dict::session() : nullptr;
    if(s == nullptr) return;
    const size_t before = s->image_bytes();
    if(before == 0) {
        ui_notice("图片缓存本来就是空的");
        return;
    }
    s->clear_images();
    ui_notice("清掉了 " + human_bytes(before) + " 图片缓存");
    app_invalidate();
}

}  // namespace

void reset_to_root() { g_row = RowFont; }

void draw(lv_obj_t *layer) {
    const int w = ui_screen_w();

    lv_obj_t *title = ui_kit::label(layer, "设置", g_theme.heading);
    lv_obj_set_pos(title, ui_px(20), ui_px(5));
    ui_kit::box(layer, 0, bar_h(), w, 1, g_theme.muted);

    // 正文字号。左右键改,屏幕上直接看到档位;改完会触发重排,所以不是「即时」的
    // 那种顺滑,而是按一下等一下。
    int y = list_top();
    const std::string font_value = std::to_string(g_settings.entry_font_size()) + " px";
    y += draw_row(layer, RowFont, y, "正文字号", font_value, "左右键改", [] {},
                  [](int y0, int y1, int, int) {
                      // 值那一半点一下加,名字那一半点一下减 —— 触屏也能改。
                      ui_kit::hit(ui_px(12), y0, ui_screen_w() * 2 / 3, y1,
                                  [] { bump_font(-1); });
                      ui_kit::hit(ui_screen_w() * 2 / 3, y0, ui_screen_w() - ui_px(12), y1,
                                  [] { bump_font(+1); });
                  });

    // 词典库目录。回车/点按打开底部输入面板,存完立刻重扫词典库。
    y += draw_row(layer, RowDir, y, "词典目录", g_settings.library_dir(), "回车编辑目录",
                  [] { open_dir_editor(); });

    // 默认词典 = 上次在词典屏里选的那部,开机就用它。这里只指路,选还是去词典屏选
    // (列表在那儿,两边各摆一份只会让「默认」和「当前」对不上)。
    y += draw_row(layer, RowDict, y, "默认词典",
                  g_settings.last_dict().empty() ? "(没选过)" : g_settings.last_dict(),
                  "回车去词典屏挑一部", [] { ui_go(UiScreen::Library); });

    const bool stats = stats_ready();
    dict::Session *s = stats ? ui_dict::session() : nullptr;
    const size_t img = s != nullptr ? s->image_bytes() : 0;
    y += draw_row(layer, RowCache, y, "清缓存", s != nullptr ? human_bytes(img) : "—",
                  s != nullptr ? "图片解码缓存(重新查词会再解一遍)" : "词典装载完才能清",
                  [] { clear_cache(); });

    // 诊断。这几行是「内存和首屏到底花了多少」的唯一窗口 —— 设备上没有别的观测
    // 手段,所以留着。
    y += ui_px(16);
    char buf[128];
    auto line = [&](const std::string &text) {
        lv_obj_t *l = ui_kit::label(layer, text, g_theme.muted);
        lv_obj_set_pos(l, ui_px(24), y);
        y += ui_line_h() + ui_px(4);
    };
    if(s == nullptr) {
        line(stats_pending_note());
        return;
    }
    snprintf(buf, sizeof(buf), "词条 %zu 条;内嵌字体 %zu 支 %s", s->entry_count(),
             s->font_faces(), human_bytes(s->font_bytes()).c_str());
    line(buf);
    snprintf(buf, sizeof(buf), "索引 %.0f ms;字体 %.0f ms;排版 %.0f ms", s->open_ms(),
             s->font_ms(), s->layout_ms());
    line(buf);
    snprintf(buf, sizeof(buf), "版面 %d×%d;字号 %d", s->doc_height(), s->viewport_height(),
             s->font_px());
    line(buf);
    snprintf(buf, sizeof(buf), "上次那一版掉字 %zu,缺图 %zu", s->missing_glyphs(),
             s->missing_images());
    line(buf);
}

bool key(int key) {
    switch(key) {
    // F10 是切屏键(在 ui.cpp 里先截走了),Tab 这里没有用,直接放走。
    case '\t':
        return false;
    case KEY_UP:
        g_row = (g_row + RowCount - 1) % RowCount;
        return true;
    case KEY_DOWN:
        g_row = (g_row + 1) % RowCount;
        return true;
    case KEY_LEFT:
        if(g_row == RowFont) {
            bump_font(-1);
            return true;
        }
        return false;
    case KEY_RIGHT:
        if(g_row == RowFont) {
            bump_font(+1);
            return true;
        }
        return false;
    case '\n':
    case '\r':
        if(g_row == RowDir) open_dir_editor();
        else if(g_row == RowDict) ui_go(UiScreen::Library);
        else if(g_row == RowCache) clear_cache();
        else bump_font(+1);
        return true;
    default:
        return false;
    }
}

}  // namespace ui_settings

}  // namespace dictapp
