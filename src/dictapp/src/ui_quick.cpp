#include "ui_quick.h"

#include "app.h"
#include "dict/dict_canvas.h"
#include "dict/dict_session.h"
#include "font_manager.h"
#include "key_codes.h"
#include "linux_ime.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include "ui_dict.h"
#include "ui_library.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace dictapp {

namespace ui_quick {

namespace {

constexpr size_t kMaxCandidates = 200;

struct State {
    bool active = false;
    bool entry = false;
    bool dirty = false;

    lv_obj_t *panel = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *status = nullptr;
    lv_obj_t *ta = nullptr;
    lv_obj_t *hint = nullptr;
    lv_obj_t *canvas = nullptr;
    lv_obj_t *msg_box = nullptr;
    lv_obj_t *msg1 = nullptr;
    lv_obj_t *msg2 = nullptr;
    std::vector<lv_obj_t *> cand_objs;
    std::vector<lv_obj_t *> hl_objs;

    int panel_x = 0, panel_y = 0, panel_w = 0, panel_h = 0;
    int body_x = 0, body_y = 0, body_w = 0, body_h = 0;
    int line_h = 0;
    int row_h = 0;
    int cand_rows = 1;

    std::string query;
    std::string cand_query;
    bool cand_fresh = false;
    std::vector<std::string> cands;
    int sel = 0;
    int cand_off = 0;

    int scroll = 0;
    int link_sel = -1;
    int painted_scroll = 0;
    bool painted_valid = false;
    bool need_full = true;
    uint8_t *pixels = nullptr;
    dict::Canvas buffer{};
    int stride = 0;

    std::string requested_dir;
    bool lookup_pending = false;
    std::string looked_key;
    bool fail = false;
    std::string fail_msg;

    bool saw_busy = false;
    bool saw_ready = false;
    bool saw_fonts = false;
};

State g;

lv_font_t *font() {
    lv_font_t *f = ui_font();
    return f ? f : (lv_font_t *)LV_FONT_DEFAULT;
}

int line_h() {
    int h = lv_font_get_line_height(font());
    return h < 12 ? 12 : h;
}

lv_obj_t *mk_label(lv_obj_t *parent, const std::string &text, lv_color_t color) {
    lv_obj_t *o = lv_label_create(parent);
    lv_label_set_text(o, text.c_str());
    lv_obj_set_style_text_font(o, font(), 0);
    lv_obj_set_style_text_color(o, color, 0);
    lv_obj_set_style_text_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

lv_obj_t *mk_box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t color,
                 lv_opa_t opa = LV_OPA_COVER) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, color, 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

void clear_candidates() {
    for(lv_obj_t *o : g.cand_objs) {
        if(o) lv_obj_delete(o);
    }
    g.cand_objs.clear();
}

void clear_link_hl() {
    for(lv_obj_t *o : g.hl_objs) {
        if(o) lv_obj_delete(o);
    }
    g.hl_objs.clear();
}

void show_msg(const std::string &title, const std::string &sub) {
    if(!g.msg_box) return;
    lv_label_set_text(g.msg1, title.c_str());
    lv_label_set_text(g.msg2, sub.c_str());
    if(sub.empty()) lv_obj_add_flag(g.msg2, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_clear_flag(g.msg2, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g.msg_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g.msg_box);
}

void hide_msg() {
    if(!g.msg_box) return;
    lv_obj_add_flag(g.msg_box, LV_OBJ_FLAG_HIDDEN);
}

void ensure_off() {
    const int n = (int)g.cands.size();
    const int rows = std::max(1, g.cand_rows);
    if(g.sel < g.cand_off) g.cand_off = g.sel;
    if(g.sel >= g.cand_off + rows) g.cand_off = g.sel - rows + 1;
    const int max_off = std::max(0, n - rows);
    if(g.cand_off > max_off) g.cand_off = max_off;
    if(g.cand_off < 0) g.cand_off = 0;
}

void sync_textarea() {
    if(!g.ta) return;
    lv_textarea_set_text(g.ta, g.query.c_str());
    lv_textarea_set_cursor_pos(g.ta, g.query.empty() ? 0 : LV_TEXTAREA_CURSOR_LAST);
}

void insert_query(const std::string &text) {
    std::string clean;
    clean.reserve(text.size());
    for(unsigned char c : text) {
        if(c == '\n' || c == '\r' || c == '\t') clean.push_back(' ');
        else if(c >= 0x20) clean.push_back((char)c);
    }
    if(clean.empty()) return;
    g.query += clean;
    sync_textarea();
    g.cand_fresh = false;
    g.sel = 0;
    g.cand_off = 0;
    g.dirty = true;
}

void erase_query_last() {
    if(g.query.empty()) return;
    size_t i = g.query.size();
    --i;
    while(i > 0 && ((unsigned char)g.query[i] & 0xC0) == 0x80) --i;
    g.query.erase(i);
    sync_textarea();
    g.cand_fresh = false;
    g.sel = 0;
    g.cand_off = 0;
    g.dirty = true;
}

void move_sel(int delta) {
    const int n = (int)g.cands.size();
    if(n <= 0) return;
    g.sel = std::max(0, std::min(g.sel + delta, n - 1));
    ensure_off();
    g.dirty = true;
}

void canvas_free() {
    if(g.canvas) {
        lv_obj_delete(g.canvas);
        g.canvas = nullptr;
    }
    std::free(g.pixels);
    g.pixels = nullptr;
    g.buffer = dict::Canvas{};
    g.stride = 0;
    g.painted_valid = false;
    g.need_full = true;
}

void reset_state() {
    clear_candidates();
    g.hl_objs.clear();
    g.link_sel = -1;
    g.panel = nullptr;
    g.title = nullptr;
    g.status = nullptr;
    g.ta = nullptr;
    g.hint = nullptr;
    g.canvas = nullptr;
    g.msg_box = nullptr;
    g.msg1 = nullptr;
    g.msg2 = nullptr;
    g.pixels = nullptr;
    g.buffer = dict::Canvas{};
    g.stride = 0;
    g.entry = false;
    g.dirty = false;
    g.query.clear();
    g.cand_query.clear();
    g.cand_fresh = false;
    g.cands.clear();
    g.sel = 0;
    g.cand_off = 0;
    g.scroll = 0;
    g.painted_scroll = 0;
    g.painted_valid = false;
    g.need_full = true;
    g.requested_dir.clear();
    g.lookup_pending = false;
    g.looked_key.clear();
    g.fail = false;
    g.fail_msg.clear();
    g.saw_busy = false;
    g.saw_ready = false;
    g.saw_fonts = false;
}

void flush_canvas() {
    if(!g.canvas) return;
    lv_image_cache_drop(lv_canvas_get_draw_buf(g.canvas));
    lv_obj_invalidate(g.canvas);
}

void ensure_session() {
    if(!g.active || ui_dict::busy()) return;
    const dict::Dictionary *d = ui_library::current();
    if(d == nullptr || !d->ok()) return;
    dict::Session *s = ui_dict::session();
    int fpx = g_settings.entry_font_size();
    if(fpx < 16) fpx = 16;
    if(fpx > 72) fpx = 72;
    if(s != nullptr && s->dict().dir == d->dir) {
        if(s->viewport_width() == g.body_w && s->viewport_height() == g.body_h &&
           s->font_px() == fpx)
            return;
        ui_dict::relayout(g.body_w, g.body_h, fpx);
        g.link_sel = -1;
        g.cand_fresh = false;
        g.dirty = true;
        return;
    }
    if(s == nullptr && !ui_dict::error().empty() && g.requested_dir == d->dir) return;
    g.requested_dir = d->dir;
    ui_dict::open(*d, g.body_w, g.body_h, fpx);
    g.cand_fresh = false;
    g.dirty = true;
}

void paint_entry() {
    if(!g.canvas || !g.pixels || g.buffer.width <= 0 || g.buffer.height <= 0) return;
    dict::Session *s = ui_dict::session();
    if(s == nullptr || ui_dict::busy() || !ui_dict::ready() || !ui_dict::fonts_ready())
        return;
    if(s->viewport_width() != g.buffer.width || s->viewport_height() != g.buffer.height)
        return;
    const dict::Rgba paper = dict::rgba(255, 255, 255);
    const int max = s->max_scroll();
    if(g.scroll < 0) g.scroll = 0;
    if(g.scroll > max) g.scroll = max;
    if(!g.need_full && g.painted_valid) {
        const int delta = g.scroll - g.painted_scroll;
        if(delta == 0) return;
        const int h = g.buffer.height;
        if(std::abs(delta) < h) {
            if(delta > 0) {
                std::memmove(g.pixels, g.pixels + (size_t)delta * (size_t)g.stride,
                             (size_t)(h - delta) * (size_t)g.stride);
                const int y0 = h - delta;
                dict::Canvas strip;
                strip.pixels = g.pixels + (size_t)y0 * (size_t)g.stride;
                strip.width = g.buffer.width;
                strip.height = delta;
                strip.stride = g.stride;
                dict::canvas_fill(strip, paper, dict::clip_viewport(strip));
                s->draw_region(strip, g.scroll + y0);
            } else {
                const int d = -delta;
                std::memmove(g.pixels + (size_t)d * (size_t)g.stride, g.pixels,
                             (size_t)(h - d) * (size_t)g.stride);
                dict::Canvas strip;
                strip.pixels = g.pixels;
                strip.width = g.buffer.width;
                strip.height = d;
                strip.stride = g.stride;
                dict::canvas_fill(strip, paper, dict::clip_viewport(strip));
                s->draw_region(strip, g.scroll);
            }
            g.painted_scroll = g.scroll;
            flush_canvas();
            return;
        }
    }
    g.need_full = false;
    dict::canvas_fill(g.buffer, paper, dict::clip_viewport(g.buffer));
    s->draw(g.buffer, g.scroll);
    g.painted_scroll = g.scroll;
    g.painted_valid = true;
    flush_canvas();
}

void build_ui(lv_obj_t *parent) {
    const int sw = ui_screen_w();
    const int sh = ui_screen_h();
    int pw = sw - ui_px(120);
    if(pw < ui_px(360)) pw = sw - ui_px(40);
    int ph = sh - ui_px(104);
    if(ph < ui_px(240)) ph = sh - ui_px(40);
    g.panel_x = (sw - pw) / 2;
    g.panel_y = (sh - ph) / 2;
    g.panel_w = pw;
    g.panel_h = ph;
    g.line_h = line_h();

    const int pad = ui_px(12);
    const int header_h = g.line_h + ui_px(10);
    const int ta_y = header_h;
    const int ta_h = g.line_h + ui_px(12);
    const int body_y = ta_y + ta_h + ui_px(8);
    const int hint_h = g.line_h + ui_px(10);
    g.body_x = pad;
    g.body_y = body_y;
    g.body_w = pw - pad * 2;
    g.body_h = ph - body_y - hint_h;
    if(g.body_h < ui_px(80)) g.body_h = ui_px(80);
    g.row_h = g.line_h + ui_px(8);
    g.cand_rows = std::max(1, g.body_h / g.row_h);

    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_set_pos(panel, g.panel_x, g.panel_y);
    lv_obj_set_size(panel, pw, ph);
    lv_obj_set_style_radius(panel, 0, 0);
    lv_obj_set_style_border_width(panel, 2, 0);
    lv_obj_set_style_border_color(panel, g_theme.fg, 0);
    lv_obj_set_style_border_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(panel, g_theme.bg, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_set_style_shadow_width(panel, 0, 0);
    lv_obj_set_style_outline_width(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    g.panel = panel;

    g.title = mk_label(panel, "查词典", g_theme.heading);
    lv_obj_set_pos(g.title, pad, ui_px(4));

    g.status = mk_label(panel, "", g_theme.muted);
    lv_obj_align(g.status, LV_ALIGN_TOP_RIGHT, -pad, ui_px(4));

    mk_box(panel, 0, header_h - 1, pw, 1, g_theme.muted);

    g.ta = lv_textarea_create(panel);
    lv_obj_set_pos(g.ta, pad, ta_y);
    lv_obj_set_size(g.ta, g.body_w, ta_h);
    lv_obj_set_style_bg_color(g.ta, g_theme.bg, 0);
    lv_obj_set_style_bg_opa(g.ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g.ta, g_theme.muted, 0);
    lv_obj_set_style_border_width(g.ta, 1, 0);
    lv_obj_set_style_border_opa(g.ta, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g.ta, 0, 0);
    lv_obj_set_style_pad_hor(g.ta, ui_px(8), 0);
    lv_obj_set_style_pad_ver(g.ta, ui_px(4), 0);
    lv_obj_set_style_text_font(g.ta, font(), 0);
    lv_obj_set_style_text_color(g.ta, g_theme.fg, 0);
    lv_obj_set_style_text_opa(g.ta, LV_OPA_COVER, 0);
    lv_obj_set_style_text_line_space(g.ta, 0, 0);
    lv_obj_set_style_outline_width(g.ta, 0, 0);
    lv_textarea_set_one_line(g.ta, true);
    lv_textarea_set_placeholder_text(g.ta, "输入词条…");
    lv_obj_add_state(g.ta, LV_STATE_FOCUSED);
    lv_group_focus_obj(g.ta);

    g.hint = mk_label(panel, "Enter 查询 · ↑↓ 选择 · Esc 返回", g_theme.muted);
    lv_obj_set_pos(g.hint, pad, ph - hint_h + ui_px(2));
    lv_obj_set_size(g.hint, g.body_w, g.line_h);
    lv_label_set_long_mode(g.hint, LV_LABEL_LONG_CLIP);

    g.stride = (int)lv_draw_buf_width_to_stride((uint32_t)g.body_w, LV_COLOR_FORMAT_ARGB8888);
    const size_t bytes = (size_t)g.stride * (size_t)g.body_h;
    g.pixels = (uint8_t *)std::malloc(bytes);
    if(g.pixels != nullptr && g.body_w > 0 && g.body_h > 0) {
        g.buffer.pixels = g.pixels;
        g.buffer.width = g.body_w;
        g.buffer.height = g.body_h;
        g.buffer.stride = g.stride;
        g.canvas = lv_canvas_create(panel);
        lv_obj_set_pos(g.canvas, g.body_x, g.body_y);
        lv_canvas_set_buffer(g.canvas, g.pixels, g.body_w, g.body_h,
                             LV_COLOR_FORMAT_ARGB8888);
        lv_obj_remove_flag(g.canvas, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(g.canvas, LV_OBJ_FLAG_HIDDEN);
    } else {
        std::free(g.pixels);
        g.pixels = nullptr;
    }

    g.msg_box = mk_box(panel, g.body_x, g.body_y, g.body_w, g.body_h, g_theme.bg);
    lv_obj_set_style_border_width(g.msg_box, 1, 0);
    lv_obj_set_style_border_color(g.msg_box, g_theme.muted, 0);
    lv_obj_set_style_border_opa(g.msg_box, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(g.msg_box, 0, 0);
    g.msg1 = mk_label(g.msg_box, "", g_theme.fg);
    lv_obj_set_pos(g.msg1, ui_px(20), ui_px(20));
    lv_obj_set_size(g.msg1, g.body_w - ui_px(40), g.line_h * 2);
    lv_label_set_long_mode(g.msg1, LV_LABEL_LONG_WRAP);
    g.msg2 = mk_label(g.msg_box, "", g_theme.muted);
    lv_obj_set_pos(g.msg2, ui_px(20), ui_px(20) + g.line_h + ui_px(8));
    lv_obj_set_size(g.msg2, g.body_w - ui_px(40), g.line_h * 3);
    lv_label_set_long_mode(g.msg2, LV_LABEL_LONG_WRAP);
    lv_obj_add_flag(g.msg_box, LV_OBJ_FLAG_HIDDEN);

    lv_obj_move_foreground(panel);
}

void update_candidates(dict::Session *s) {
    if(s == nullptr || !ui_dict::ready() || s == nullptr || g.query.empty()) {
        g.cands.clear();
        return;
    }
    if(!g.cand_fresh || g.cand_query != g.query) {
        g.cands = s->prefix(g.query, kMaxCandidates);
        g.cand_query = g.query;
        g.cand_fresh = true;
        g.sel = 0;
        g.cand_off = 0;
    }
    if(g.sel >= (int)g.cands.size()) g.sel = (int)g.cands.size() - 1;
    if(g.sel < 0) g.sel = 0;
    ensure_off();
}

void draw_candidates() {
    const int n = (int)g.cands.size();
    const int rows = std::max(1, g.cand_rows);
    const int top = g.cand_off;
    const int bottom = std::min(n, top + rows);
    for(int i = top; i < bottom; ++i) {
        const int ry = g.body_y + (i - top) * g.row_h;
        const bool sel = i == g.sel;
        const lv_color_t col = sel ? g_theme.bg : g_theme.fg;
        if(sel) {
            lv_obj_t *bg = mk_box(g.panel, g.body_x, ry, g.body_w, g.row_h - ui_px(4),
                                  g_theme.fg);
            g.cand_objs.push_back(bg);
            lv_obj_move_foreground(bg);
        }
        lv_obj_t *item = mk_label(g.panel, g.cands[(size_t)i], col);
        lv_obj_set_pos(item, g.body_x + ui_px(8), ry + ui_px(2));
        lv_obj_set_size(item, g.body_w - ui_px(16), g.line_h);
        lv_label_set_long_mode(item, LV_LABEL_LONG_DOT);
        g.cand_objs.push_back(item);
        lv_obj_move_foreground(item);
    }
}

void scroll_link_into_view(const dict::Session &s, const dict::EntryLink &link) {
    if(link.boxes.empty()) return;
    int top = link.boxes[0].y;
    int bottom = link.boxes[0].y + link.boxes[0].h;
    for(const auto &b : link.boxes) {
        top = std::min(top, b.y);
        bottom = std::max(bottom, b.y + b.h);
    }
    const int view = g.body_h;
    const int margin = ui_px(6);
    if(bottom - top + margin * 2 > view) g.scroll = top - margin;
    else if(top - margin < g.scroll) g.scroll = top - margin;
    else if(bottom + margin > g.scroll + view) g.scroll = bottom + margin - view;
    const int max = s.max_scroll();
    if(g.scroll < 0) g.scroll = 0;
    if(g.scroll > max) g.scroll = max;
}

void draw_link_highlight(const dict::Session &s) {
    if(!g.panel) return;
    const auto &links = s.links();
    if(g.link_sel < 0 || g.link_sel >= (int)links.size()) return;
    const lv_color_t col = lv_color_hex(0x3584e4);
    const int x_left = g.body_x;
    const int y_top = g.body_y;
    const int x_right = g.body_x + g.body_w;
    const int y_bottom = g.body_y + g.body_h;
    for(const auto &b : links[(size_t)g.link_sel].boxes) {
        const int x0 = std::max(x_left, g.body_x + b.x);
        const int y0 = std::max(y_top, g.body_y + b.y - g.scroll);
        const int x1 = std::min(x_right, g.body_x + b.x + b.w);
        const int y1 = std::min(y_bottom, g.body_y + b.y + b.h - g.scroll);
        if(x1 <= x0 || y1 <= y0) continue;
        lv_obj_t *hl = mk_box(g.panel, x0, y0, x1 - x0, y1 - y0, col, LV_OPA_30);
        lv_obj_set_style_border_color(hl, col, 0);
        lv_obj_set_style_border_width(hl, 2, 0);
        lv_obj_set_style_border_opa(hl, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(hl, 2, 0);
        g.hl_objs.push_back(hl);
        lv_obj_move_foreground(hl);
    }
}

void update_ui() {
    if(!g.active || !g.panel) return;
    g.dirty = false;
    clear_candidates();
    clear_link_hl();

    const bool busy = ui_dict::busy();
    const bool ready = ui_dict::ready();
    const bool fonts = ui_dict::fonts_ready();
    const dict::Dictionary *d = ui_library::current();
    dict::Session *s = ui_dict::session();

    if(!g.entry) {
        if(g.canvas) lv_obj_add_flag(g.canvas, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(g.title, "查词典");
        std::string right;
        if(d != nullptr && d->ok()) {
            right = d->name;
            if(ready && s != nullptr) {
                if(fonts) {
                    char buf[64];
                    snprintf(buf, sizeof(buf), " · %zu 条", s->entry_count());
                    right += buf;
                } else {
                    right += " · 内嵌字体装载中…";
                }
            }
        }
        lv_label_set_text(g.status, right.c_str());
        lv_label_set_text(g.hint, "Enter 查询 · ↑↓ 选择 · Esc 返回");

        if(d == nullptr || !d->ok()) {
            show_msg("没有找到词典", g_settings.library_dir() + " 里还没有词典");
            return;
        }
        if(!ready) {
            if(ui_dict::busy()) {
                const std::string stage = ui_dict::stage();
                show_msg("正在打开词典…", stage.empty() ? "" : stage + "…");
            } else if(!ui_dict::error().empty()) {
                show_msg("打不开这部词典", ui_dict::error());
            } else {
                show_msg("正在打开词典…", "");
            }
            return;
        }
        const bool can_prefix = !busy || !fonts;
        if(!can_prefix) {
            g.cands.clear();
            g.cand_fresh = false;
            show_msg("正在准备词典…", ui_dict::stage());
            return;
        }
        if(g.query.empty()) {
            g.cands.clear();
            show_msg("输入词条开头的一两个字", fonts ? "底下会列出候选 · Enter 查询"
                                                    : "内嵌字体装载中…");
            return;
        }
        update_candidates(s);
        if(g.cands.empty()) {
            show_msg("没有以「" + g.query + "」开头的词条",
                     "Enter 直接查询「" + g.query + "」");
            return;
        }
        hide_msg();
        draw_candidates();
        return;
    }

    // 词条模式
    std::string title = "查词典";
    if(g.fail) {
        if(d != nullptr && d->ok()) title = d->name + " · " + g.looked_key;
        else title = g.looked_key;
    } else if(g.lookup_pending) {
        title = "正在查「" + g.looked_key + "」";
    } else if(ready && !busy && s != nullptr) {
        title = s->title();
    } else if(!g.looked_key.empty()) {
        title = g.looked_key;
    }
    lv_label_set_text(g.title, title.c_str());

    std::string right;
    if(ready && !busy && s != nullptr && !g.fail && !g.lookup_pending) {
        char buf[96];
        const int max = s->max_scroll();
        if(max > 0)
            snprintf(buf, sizeof(buf), "卷 %d/%d · 字号 %d", std::min(g.scroll, max), max,
                     s->font_px());
        else snprintf(buf, sizeof(buf), "字号 %d", s->font_px());
        right = buf;
    }
    lv_label_set_text(g.status, right.c_str());
    lv_label_set_text(g.hint, "j/k 滚动 · Tab 选链接 · Enter 跳转 · F10 返回");

    if(g.lookup_pending || busy) {
        const std::string stage = ui_dict::stage();
        std::string sub = stage.empty() ? "" : stage + "…";
        show_msg("正在查「" + g.looked_key + "」…", sub);
        if(g.canvas) lv_obj_add_flag(g.canvas, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if(!ready) {
        show_msg("打不开这部词典", ui_dict::error());
        if(g.canvas) lv_obj_add_flag(g.canvas, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if(g.fail) {
        if(!g.fail_msg.empty())
            show_msg(g.fail_msg, "按 Esc 返回 · F10 回到搜索");
        else
            show_msg("没有「" + g.looked_key + "」这个词", "按 Esc 返回 · F10 回到搜索");
        if(g.canvas) lv_obj_add_flag(g.canvas, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if(!fonts || s == nullptr || s->viewport_width() != g.body_w ||
       s->viewport_height() != g.body_h) {
        show_msg("正在排版…", "");
        if(g.canvas) lv_obj_add_flag(g.canvas, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    hide_msg();
    if(g.canvas) {
        lv_obj_clear_flag(g.canvas, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(g.canvas);
        paint_entry();
        draw_link_highlight(*s);
    }
}

void finish_lookup_if_ready() {
    if(!g.lookup_pending || ui_dict::busy()) return;
    g.lookup_pending = false;
    if(ui_dict::ready()) {
        const bool found = ui_dict::lookup_found();
        g.fail = !found;
        g.fail_msg = found ? std::string() : ui_dict::lookup_error();
        g.scroll = 0;
        g.link_sel = -1;
        g.painted_valid = false;
        g.need_full = true;
    } else {
        g.fail = true;
        g.fail_msg = ui_dict::error();
    }
    g.dirty = true;
}

void start_lookup(const std::string &term) {
    if(term.empty() || !ui_dict::ready()) return;
    g.entry = true;
    g.looked_key = term;
    g.lookup_pending = true;
    g.fail = false;
    g.fail_msg.clear();
    g.scroll = 0;
    g.link_sel = -1;
    g.painted_valid = false;
    g.need_full = true;
    g.cands.clear();
    ui_dict::lookup(term);
    g.dirty = true;
}

void submit() {
    std::string term;
    if(!g.query.empty()) {
        if(!g.cands.empty() && g.sel >= 0 && g.sel < (int)g.cands.size())
            term = g.cands[(size_t)g.sel];
        else term = g.query;
    }
    if(term.empty()) return;
    start_lookup(term);
}

bool handle_search_key(int key) {
    LinuxIme &ime = ::g_linux_ime;
    const int k = key == '\r' ? '\n' : key;
    if(k == KEY_IME_TOGGLE) {
        ime.toggle();
        g.dirty = true;
        return true;
    }
    if(ime.composing() || (k >= 0x20 && k < 0x7f)) {
        std::string out;
        if(ime.handle_key(k, out)) {
            if(!out.empty()) insert_query(out);
            return true;
        }
    }
    if(ime.composing()) return true;
    switch(k) {
    case 27: return false;
    case 8:
    case 127: erase_query_last(); return true;
    case '\n': submit(); return true;
    case KEY_UP: move_sel(-1); return true;
    case KEY_DOWN: move_sel(1); return true;
    case KEY_PAGE_UP: move_sel(-g.cand_rows); return true;
    case KEY_PAGE_DOWN: move_sel(g.cand_rows); return true;
    case KEY_HOME: move_sel(-1000000); return true;
    case KEY_END: move_sel(1000000); return true;
    default:
        if(k >= 0x20 && k < 0x7f) {
            insert_query(std::string(1, (char)k));
            return true;
        }
        return true;
    }
}

bool handle_entry_key(int key) {
    LinuxIme &ime = ::g_linux_ime;
    const int k = key == '\r' ? '\n' : key;
    if(k == KEY_IME_TOGGLE) {
        ime.toggle();
        g.dirty = true;
        return true;
    }
    if(k == KEY_FILE_BASE) {
        g.entry = false;
        g.link_sel = -1;
        g.cands.clear();
        g.cand_fresh = false;
        g.dirty = true;
        if(g.ta) {
            lv_obj_add_state(g.ta, LV_STATE_FOCUSED);
            lv_group_focus_obj(g.ta);
        }
        return true;
    }
    if(k == 27) return false;
    if(g.lookup_pending || ui_dict::busy()) return true;
    dict::Session *s = ui_dict::session();
    if(s == nullptr) return true;
    if(k == '\t') {
        const auto &links = s->links();
        if(links.empty()) return true;
        g.link_sel = (g.link_sel + 1) % (int)links.size();
        scroll_link_into_view(*s, links[(size_t)g.link_sel]);
        g.dirty = true;
        return true;
    }
    if(k == '\n') {
        const auto &links = s->links();
        if(g.link_sel >= 0 && g.link_sel < (int)links.size()) {
            const std::string target =
                dict::resolve_link_target(links[(size_t)g.link_sel].href);
            if(!target.empty()) {
                start_lookup(target);
                return true;
            }
        }
        return true;
    }
    const int max = s->max_scroll();
    const int step = std::max(1, s->font_px() * 3 / 2);
    const int page = g.body_h - step;
    const int step_page = page > step ? page : step;
    int next = g.scroll;
    switch(k) {
    case 'k':
    case KEY_UP: next -= step; break;
    case 'j':
    case KEY_DOWN: next += step; break;
    case 'h':
    case KEY_PAGE_UP: next -= step_page; break;
    case 'l':
    case KEY_PAGE_DOWN: next += step_page; break;
    case KEY_HOME: next = 0; break;
    case KEY_END: next = max; break;
    default: return true;
    }
    if(next < 0) next = 0;
    if(next > max) next = max;
    if(next != g.scroll) {
        g.scroll = next;
        g.dirty = true;
    }
    return true;
}

}  // namespace

void open(lv_obj_t *parent) {
    if(g.active || parent == nullptr) return;
    g_settings.begin();
    invalidate_shared_cache();
    theme_reload();
    if(g_fonts.fonts().empty()) g_fonts.scan_defaults();
    ui_reload();
    ui_library::reload();
    reset_state();
    g.active = true;
    build_ui(parent);
    g.saw_busy = ui_dict::busy();
    g.saw_ready = ui_dict::ready();
    g.saw_fonts = ui_dict::fonts_ready();
    ensure_session();
    g.dirty = true;
    update_ui();
}

void close() {
    if(!g.active) return;
    g.active = false;
    clear_candidates();
    clear_link_hl();
    if(g.panel) {
        lv_obj_delete(g.panel);
    }
    g.panel = nullptr;
    g.title = nullptr;
    g.status = nullptr;
    g.ta = nullptr;
    g.hint = nullptr;
    g.canvas = nullptr;
    g.msg_box = nullptr;
    g.msg1 = nullptr;
    g.msg2 = nullptr;
    std::free(g.pixels);
    reset_state();
}

bool active() { return g.active; }

void tick() {
    if(!g.active) return;
    const bool busy = ui_dict::busy();
    const bool ready = ui_dict::ready();
    const bool fonts = ui_dict::fonts_ready();
    if(busy != g.saw_busy || ready != g.saw_ready || fonts != g.saw_fonts) {
        g.saw_busy = busy;
        g.saw_ready = ready;
        g.saw_fonts = fonts;
        g.cand_fresh = false;
        g.dirty = true;
    }
    finish_lookup_if_ready();
    if(!ui_dict::busy()) ensure_session();
    if(g.dirty) update_ui();
}

bool key(int key) {
    if(!g.active) return false;
    if(g.entry) return handle_entry_key(key);
    return handle_search_key(key);
}

bool insert_text(const std::string &text) {
    if(!g.active || g.entry || text.empty()) return false;
    insert_query(text);
    return true;
}

bool paste_text(const std::string &text) {
    return insert_text(text);
}

lv_obj_t *textarea() { return g.active ? g.ta : nullptr; }

}  // namespace ui_quick

bool quick_open(lv_obj_t *parent) {
    if(ui_quick::active()) return true;
    ui_quick::open(parent);
    return ui_quick::active();
}

bool quick_active() { return ui_quick::active(); }

void quick_close() { ui_quick::close(); }

bool quick_handle_key(int key) { return ui_quick::key(key); }

void quick_insert_utf8(const std::string &text) { ui_quick::insert_text(text); }

bool quick_paste_text(const std::string &text) { return ui_quick::paste_text(text); }

lv_obj_t *quick_textarea() { return ui_quick::textarea(); }

}  // namespace dictapp
