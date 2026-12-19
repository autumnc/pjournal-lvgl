#include "ui_kit.h"

#include <cstddef>
#include <vector>

namespace dictapp {

namespace ui_kit {

namespace {

struct Hit {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::function<void()> action;
};

std::vector<Hit> g_hits;
lv_obj_t *g_layer = nullptr;
lv_font_t *g_font = nullptr;
int g_hit_offset_y = 0;

}  // namespace

void begin(lv_obj_t *layer, lv_font_t *font) {
    g_layer = layer;
    g_font = font;
    g_hits.clear();
    g_hit_offset_y = 0;
}

lv_font_t *font() { return g_font; }
lv_obj_t *layer() { return g_layer; }

lv_obj_t *label(lv_obj_t *parent, const std::string &text, lv_color_t color) {
    return label(parent, text, g_font, color);
}

lv_obj_t *label(lv_obj_t *parent, const std::string &text, lv_font_t *f, lv_color_t color) {
    lv_obj_t *obj = lv_label_create(parent);
    lv_label_set_text(obj, text.c_str());
    lv_obj_set_style_text_font(obj, f ? f : g_font, 0);
    lv_obj_set_style_text_color(obj, color, 0);
    return obj;
}

lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t color, lv_opa_t opa) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, color, 0);
    lv_obj_set_style_bg_opa(obj, opa, 0);
    return obj;
}

void hit(int x0, int y0, int x1, int y1, std::function<void()> action) {
    g_hits.push_back({x0, y0 + g_hit_offset_y, x1, y1 + g_hit_offset_y, std::move(action)});
}

void set_hit_offset_y(int dy) { g_hit_offset_y = dy; }

bool dispatch(int x, int y) {
    for(size_t i = g_hits.size(); i-- > 0;) {
        const Hit &h = g_hits[i];
        if(x >= h.x0 && x < h.x1 && y >= h.y0 && y < h.y1) {
            if(h.action) h.action();
            return true;
        }
    }
    return false;
}

}  // namespace ui_kit

}  // namespace dictapp
