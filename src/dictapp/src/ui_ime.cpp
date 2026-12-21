#include "ui_ime.h"

#include "linux_ime.h"
#include "theme.h"
#include "ui.h"
#include "ui_kit.h"

#include <algorithm>
#include <string>
#include <vector>

namespace dictapp {

namespace ui_ime {

namespace {

int text_w(const std::string &s) {
    lv_font_t *f = ui_kit::font();
    if(f == nullptr || s.empty()) return 0;
    return (int)lv_text_get_width(s.c_str(), (uint32_t)s.size(), f, 0);
}

}  // namespace

void draw_follow(lv_obj_t *layer, int cursor_x, int y_below, int y_above_base,
                 const std::function<void(int)> &pick) {
    LinuxIme &ime = ::g_linux_ime;
    const std::string head = ime.composition();
    const std::vector<std::string> &cands = ime.candidates();
    const int hi = ime.highlight_index();

    const int pad = ui_px(6);
    const int rule_gap = ui_px(2);
    const int rule_h = 1;
    const int lh = ui_line_h();
    const int space_w = text_w(" ");
    const int border = 1;

    const int max_box_w = ui_screen_w() - ui_px(16);
    const int content_max = max_box_w - pad * 2 - border * 2;

    std::vector<int> xs, pws;
    std::vector<std::string> parts;
    int x = 0;
    for(size_t i = 0; i < cands.size(); ++i) {
        const std::string part = std::to_string((int)i + 1) + "." + cands[i];
        const int pw = text_w(part);
        const int nx = (i == 0) ? 0 : x + space_w;
        if(i > 0 && nx + pw > content_max) break;
        const int pw_draw = std::max(0, std::min(pw, content_max - nx));
        xs.push_back(nx);
        pws.push_back(pw_draw);
        parts.push_back(part);
        x = nx + pw_draw;
        if(i == 0 && pw > content_max) break;
    }

    const int content_w = std::max({text_w(head), x, 0});
    const int box_w = std::max(content_w + pad * 2 + border * 2, ui_px(120));
    const int box_h = pad * 2 + border * 2 + lh * 2 + rule_gap * 2 + rule_h;

    const int bottom_limit = ui_screen_h() - ui_px(8);
    int bx = cursor_x;
    if(bx + box_w > ui_screen_w() - ui_px(8)) bx = ui_screen_w() - ui_px(8) - box_w;
    if(bx < ui_px(8)) bx = ui_px(8);
    int by = (y_below + box_h <= bottom_limit) ? y_below : y_above_base - box_h;
    if(by + box_h > bottom_limit) by = bottom_limit - box_h;
    if(by < ui_px(8)) by = ui_px(8);

    lv_obj_t *box = lv_obj_create(layer);
    lv_obj_remove_style_all(box);
    lv_obj_set_pos(box, bx, by);
    lv_obj_set_size(box, box_w, box_h);
    lv_obj_set_style_bg_color(box, g_theme.bg, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(box, g_theme.fg, 0);
    lv_obj_set_style_border_width(box, border, 0);
    lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, ui_px(6), 0);
    lv_obj_set_style_pad_all(box, pad, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    const int cw = box_w - pad * 2 - border * 2;
    lv_obj_t *head_lbl = ui_kit::label(box, head, g_theme.muted);
    lv_obj_set_pos(head_lbl, 0, 0);
    lv_obj_set_size(head_lbl, cw, lh);
    lv_label_set_long_mode(head_lbl, LV_LABEL_LONG_CLIP);

    const int rule_y = lh + rule_gap;
    ui_kit::box(box, 0, rule_y, cw, rule_h, g_theme.muted);

    const int cand_y = rule_y + rule_h + rule_gap;
    const int origin_x = bx + border + pad;
    const int origin_y = by + border + pad + cand_y;
    for(size_t i = 0; i < parts.size(); ++i) {
        const int idx = (int)i;
        const int px = xs[i];
        const int pw = pws[i];
        if(idx == hi) {
            const int hw = std::min(pw + ui_px(4), cw - px);
            ui_kit::box(box, px, cand_y, hw, lh, g_theme.accent);
        }
        lv_obj_t *item =
            ui_kit::label(box, parts[i], idx == hi ? g_theme.bg : g_theme.fg);
        lv_obj_set_pos(item, px, cand_y);
        lv_obj_set_size(item, pw, lh);
        lv_label_set_long_mode(item, LV_LABEL_LONG_CLIP);
        const int hit_x = origin_x + px;
        ui_kit::hit(hit_x, origin_y, hit_x + pw + space_w, origin_y + lh,
                    [pick, idx] { if(pick) pick(idx); });
    }
}

}  // namespace ui_ime

}  // namespace dictapp
