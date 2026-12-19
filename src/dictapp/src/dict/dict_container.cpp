#include "dict/dict_container.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "dict/css_fontface.h"
#include "dict/dict_font_set.h"
#include "dict/dict_log.h"
#include "dict/image_cache.h"
#include "dict/mdx_dict.h"
#include "dict/resource_name.h"

namespace dictapp {

namespace dict {

namespace {

using litehtml::background_layer;
using litehtml::border_style_none;
using litehtml::border_style_hidden;
using litehtml::pixel_t;
using litehtml::position;
using litehtml::web_color;

constexpr int kBaselineNum = 10;  // 排版里没有真 x-height 时按 ascent 的比例凑

// ——— 几何 ———

struct Rect {
    int x, y, w, h;
};

Rect to_rect(position p) {
    p.round();
    return Rect{(int)p.x, (int)p.y, (int)p.width, (int)p.height};
}

Clip rect_clip(position p) {
    const Rect r = to_rect(p);
    const int x1 = std::max(r.x, r.x + r.w);
    const int y1 = std::max(r.y, r.y + r.h);
    return Clip{r.x, r.y, x1, y1};
}

Radii to_radii(const litehtml::border_radiuses &br) {
    Radii r;
    r.tl_x = (int)br.top_left_x;
    r.tl_y = (int)br.top_left_y;
    r.tr_x = (int)br.top_right_x;
    r.tr_y = (int)br.top_right_y;
    r.br_x = (int)br.bottom_right_x;
    r.br_y = (int)br.bottom_right_y;
    r.bl_x = (int)br.bottom_left_x;
    r.bl_y = (int)br.bottom_left_y;
    return r;
}

bool any_radius(const Radii &r) {
    return r.tl_x > 0 || r.tl_y > 0 || r.tr_x > 0 || r.tr_y > 0 || r.br_x > 0 || r.br_y > 0 ||
           r.bl_x > 0 || r.bl_y > 0;
}

Rgba to_rgba(const web_color &c) {
    // currentColor 由 litehtml 在调用前解析掉;万一漏了就按黑走,别画成透明。
    if(c.is_current_color) return rgba(0, 0, 0, 255);
    return rgba(c.red, c.green, c.blue, c.alpha);
}

BorderSide to_side(const litehtml::border &b) {
    BorderSide s;
    s.width = (int)b.width;
    s.color = to_rgba(b.color);
    // `hidden` 按 CSS 是不画,而 `none` 是不画且不计厚度。这里两者都不画。
    s.visible = b.style != border_style_none && b.style != border_style_hidden && s.width > 0;
    return s;
}

// ——— UTF-8 ———

// 解一个 UTF-8 字符。cp 收码点,返回吃掉的字节数;坏字节按 U+FFFD 算一个字节。
size_t decode_utf8(const char *p, size_t len, uint32_t &cp) {
    const unsigned char c = (unsigned char)p[0];
    if(c < 0x80) {
        cp = c;
        return 1;
    }
    size_t n = 1;
    uint32_t v = 0;
    if((c & 0xE0) == 0xC0) {
        n = 2;
        v = c & 0x1F;
    } else if((c & 0xF0) == 0xE0) {
        n = 3;
        v = c & 0x0F;
    } else if((c & 0xF8) == 0xF0) {
        n = 4;
        v = c & 0x07;
    } else {
        cp = 0xFFFD;
        return 1;
    }
    if(len < n) {
        cp = 0xFFFD;
        return 1;
    }
    for(size_t i = 1; i < n; ++i) {
        const unsigned char cc = (unsigned char)p[i];
        if((cc & 0xC0) != 0x80) {
            cp = 0xFFFD;
            return 1;
        }
        v = (v << 6) | (cc & 0x3F);
    }
    cp = v;
    return n;
}

// 能不能在这个码点处断行。litehtml 默认只认 U+4E00–9FCC,于是扩展 B/G 平面的汉字
// (万象指掌主打的那批)整段成了一条不可断的「词」—— 行宽一超就往右溢出。
// 这里把 CJK 各个区连同私用区一起认下来。
bool breaks_line(uint32_t c) {
    if(c < 0x2E80) return false;  // 拉丁字母/数字/西文标点:按词断
    if(c >= 0x2E80 && c <= 0x2EFF) return true;    // CJK 部首
    if(c >= 0x2F00 && c <= 0x2FDF) return true;    // 康熙部首
    if(c >= 0x3000 && c <= 0x303F) return true;    // CJK 符号与标点
    if(c >= 0x3100 && c <= 0x312F) return true;    // 注音符号
    if(c >= 0x3400 && c <= 0x4DBF) return true;    // 扩展 A
    if(c >= 0x4E00 && c <= 0x9FFF) return true;    // 基本区(含 litehtml 没覆盖的 9FCC 之后)
    if(c >= 0xA000 && c <= 0xA4CF) return true;    // 彝文
    if(c >= 0xE000 && c <= 0xF8FF) return true;    // 私用区(词典的 PUA 标签就在这)
    if(c >= 0xF900 && c <= 0xFAFF) return true;    // 兼容汉字
    if(c >= 0xFE30 && c <= 0xFE4F) return true;    // CJK 兼容形式
    if(c >= 0xFF00 && c <= 0xFFEF) return true;    // 全角/半角形式
    if(c >= 0x20000 && c <= 0x3FFFF) return true;  // 扩展 B–H
    if(c >= 0xF0000 && c <= 0x10FFFD) return true;  // 私用区平面 15/16
    return false;
}

// ——— 顶点渐变 ———

struct GradStop {
    float off;
    float r, g, b, a;  // 已预乘 alpha
};

// 顶点渐变。litehtml 把 color_points 的 offset 归一化到了 0..1(沿 start→end 的
// 比例),所以这里只要按像素到渐变的投影求 t、在相邻两站之间插值。
//
// **必须按预乘 alpha 插值**:sienna → transparent 这种 stops,rgb 和 alpha 直接各插各
// 的,中间会插出一片灰褐色的「脏边」(alpha 掉到 0 之前 rgb 已经先掉到黑)。CSS 规范
// 也是这么规定的。
void draw_gradient_line(const Canvas &canvas, const Clip &clip, const Rect &box,
                        const std::vector<GradStop> &stops, float sx, float sy, float ex,
                        float ey) {
    if(stops.size() < 2) return;
    const float dx = ex - sx, dy = ey - sy;
    const float len2 = dx * dx + dy * dy;
    if(len2 <= 0.0f) return;

    const int x0 = std::max(clip.x0, box.x);
    const int x1 = std::min(clip.x1, box.x + box.w);
    const int y0 = std::max(clip.y0, box.y);
    const int y1 = std::min(clip.y1, box.y + box.h);
    if(x0 >= x1 || y0 >= y1) return;

    for(int y = y0; y < y1; ++y) {
        uint8_t *dst = canvas.pixels + (size_t)y * canvas.stride + (size_t)x0 * 4;
        for(int x = x0; x < x1; ++x, dst += 4) {
            const float px = (float)x + 0.5f - sx, py = (float)y + 0.5f - sy;
            float t = (px * dx + py * dy) / len2;
            t = std::min(std::max(t, 0.0f), 1.0f);
            size_t i = 0;
            while(i + 2 < stops.size() && stops[i + 1].off < t) ++i;
            const GradStop &a = stops[i];
            const GradStop &b = stops[i + 1];
            const float span = b.off - a.off;
            const float u = span > 0.0f ? (t - a.off) / span : 0.0f;
            const float pa = a.a + (b.a - a.a) * u;
            if(pa <= 0.0f) continue;
            // 预乘插值 → 再解回来。
            const float pr = a.r + (b.r - a.r) * u;
            const float pg = a.g + (b.g - a.g) * u;
            const float pb = a.b + (b.b - a.b) * u;
            const int ca = (int)(pa * 255.0f + 0.5f);
            const int cr = (int)(pr / pa * 255.0f + 0.5f);
            const int cg = (int)(pg / pa * 255.0f + 0.5f);
            const int cb = (int)(pb / pa * 255.0f + 0.5f);
            canvas_blend_px(dst, rgba((uint8_t)std::min(cr, 255), (uint8_t)std::min(cg, 255),
                               (uint8_t)std::min(cb, 255), (uint8_t)std::min(ca, 255)),
                     255);
        }
    }
}

}  // namespace

DictContainer::DictContainer() = default;
DictContainer::~DictContainer() = default;

void DictContainer::set_fonts(DictFontSet *fonts) {
    fonts_ = fonts;
    if(fonts_ != nullptr) fonts_->set_default_family(default_family_);
}

void DictContainer::set_default_family(const std::string &f) {
    default_family_ = f;
    if(fonts_ != nullptr) fonts_->set_default_family(f);
}

const DictContainer::FontSlot *DictContainer::slot_of(litehtml::uint_ptr hFont) const {
    const auto it = fonts_by_handle_.find(hFont);
    return it == fonts_by_handle_.end() ? nullptr : it->second.get();
}

Clip DictContainer::current_clip(const Canvas &canvas) const {
    return clips_.empty() ? clip_viewport(canvas) : clips_.back();
}

void DictContainer::begin_frame() {
    clips_.clear();
    last_anchor_.clear();
}

void DictContainer::draw_document(const litehtml::document::ptr &doc, const Canvas &canvas,
                                  int scroll_y) {
    if(!doc) return;
    begin_frame();
    const position viewport(0, 0, canvas.width, canvas.height);
    // 布局坐标 = 文档坐标;y 传 -scroll_y 就是把文档往上卷。litehtml 会把 x/y 加到每个
    // 元素的坐标上,再拿 clip 把不相交的子树整棵剪掉。
    doc->draw(reinterpret_cast<litehtml::uint_ptr>(&canvas), 0, -scroll_y, &viewport);
}

// ——— 字体 ———

litehtml::uint_ptr DictContainer::create_font(const litehtml::font_description &descr,
                                              const litehtml::document *doc,
                                              litehtml::font_metrics *fm) {
    if(fonts_ == nullptr) return 0;
    auto slot = std::make_unique<FontSlot>();
    // descr.family 是整串逗号列表(litehtml 不拆),链按这串建、按这串缓存。
    slot->chain = &fonts_->chain_for(descr.family.empty() ? default_family_ : descr.family);
    slot->px = (int)descr.size;
    if(slot->px <= 0) slot->px = font_px_;
    slot->style = 0;
    if(descr.weight >= 700) slot->style |= freeink::book::StyleBold;
    if(descr.style == litehtml::font_style_italic) slot->style |= freeink::book::StyleItalic;

    if(fm != nullptr) {
        const uint16_t px = (uint16_t)slot->px;
        const int16_t ascent = slot->chain->ascent(px);
        const int16_t height = slot->chain->lineHeight(px);
        fm->font_size = slot->px;
        fm->height = height > 0 ? height : slot->px;
        fm->ascent = ascent;
        fm->descent = fm->height - fm->ascent;
        fm->x_height = ascent * kBaselineNum / 20;
        fm->ch_width = slot->chain->advance('0', px, slot->style);
        fm->draw_spaces = true;
        fm->sub_shift = slot->px / 5;
        fm->super_shift = slot->px / 3;
    }

    auto *raw = slot.get();
    fonts_by_handle_.emplace(reinterpret_cast<litehtml::uint_ptr>(raw), std::move(slot));
    return reinterpret_cast<litehtml::uint_ptr>(raw);
}

void DictContainer::delete_font(litehtml::uint_ptr hFont) {
    // 0 是 litehtml 自己的空句柄占位(document::add_font 命中已有 key 时会返回 0)。
    if(hFont == 0) return;
    fonts_by_handle_.erase(hFont);
}

litehtml::pixel_t DictContainer::text_width(const char *text, litehtml::uint_ptr hFont) {
    const FontSlot *slot = slot_of(hFont);
    if(slot == nullptr || slot->chain == nullptr || text == nullptr) return 0;
    // 与 draw_text 用同一套 advance —— 量宽度和落墨必须一致,否则整页错位。
    const uint16_t px = (uint16_t)slot->px;
    const size_t len = std::strlen(text);
    int width = 0;
    for(size_t i = 0; i < len;) {
        uint32_t cp = 0;
        i += decode_utf8(text + i, len - i, cp);
        width += slot->chain->advance(cp, px, slot->style);
    }
    return width;
}

void DictContainer::draw_text(litehtml::uint_ptr hdc, const char *text, litehtml::uint_ptr hFont,
                              litehtml::web_color color, const litehtml::position &pos) {
    const Canvas *canvas = reinterpret_cast<const Canvas *>(hdc);
    const FontSlot *slot = slot_of(hFont);
    if(canvas == nullptr || canvas->pixels == nullptr || slot == nullptr ||
       slot->chain == nullptr || text == nullptr)
        return;

    const Clip clip = current_clip(*canvas);
    const Rgba ink = to_rgba(color);
    const uint16_t px = (uint16_t)slot->px;
    // litehtml 里 pos.y 是行盒顶,基线 = 顶 + ascent(它算 baseline 用的是
    // fm.height - fm.base_line(),而我们把 ascent 报成 fm.height - descent)。
    const int baseline = (int)pos.y + slot->chain->ascent(px);
    int pen = (int)pos.x;

    const size_t len = std::strlen(text);
    for(size_t i = 0; i < len;) {
        uint32_t cp = 0;
        i += decode_utf8(text + i, len - i, cp);

        uint8_t face_flags = 0;
        freeink::book::RenderFont *face = slot->chain->fontFor(cp, slot->style, &face_flags);
        const freeink::book::GlyphBitmap *glyph =
            face != nullptr ? face->rasterize(cp, px) : nullptr;

        if(glyph != nullptr && glyph->pixels != nullptr) {
            // 有真粗体 face 就用它;没有就双次描边 +1px 合成一个,和 reader 的
            // PageRenderer 一致 —— 宽度不变,还是排版量出来的那个。
            const bool synth_bold =
                (slot->style & freeink::book::StyleBold) != 0 &&
                (face_flags & freeink::book::StyleBold) == 0;
            const int strikes = synth_bold ? 2 : 1;
            for(int s = 0; s < strikes; ++s) {
                canvas_glyph(*canvas, glyph->pixels, glyph->width, glyph->height,
                             pen + glyph->xoff + s, baseline + glyph->yoff, ink, clip);
            }
        } else if(!slot->chain->covers(cp)) {
            // 「这一支画不出来」不等于「缺字」:全角空格 U+3000 有 advance 没有位图,
            // 链上任何一支都画不出墨,但它不是豆腐。真正的判据是链上有没有哪支认得
            // 这个码点 —— covers() 逐支探 hasGlyph、不退回第一支,正是这个严格问题。
            // 只说个数没用,得知道是哪个字 —— 掉的都是同一类码点时就该去补一支字体,
            // 零散几个通常就是词典里混进来的符号(❶、注音符号之类)。
            log_verbose("缺字形 U+%04X(字号 %d)", (unsigned)cp, (int)px);
            ++missing_glyphs_;
        }
        pen += slot->chain->advance(cp, px, slot->style);
    }
}

litehtml::pixel_t DictContainer::pt_to_px(float pt) const { return pt * 4.0f / 3.0f; }

litehtml::pixel_t DictContainer::get_default_font_size() const { return font_px_; }

const char *DictContainer::get_default_font_name() const { return default_family_.c_str(); }

// ——— 列表符号 ———

void DictContainer::draw_list_marker(litehtml::uint_ptr hdc, const litehtml::list_marker &marker) {
    const Canvas *canvas = reinterpret_cast<const Canvas *>(hdc);
    if(canvas == nullptr || canvas->pixels == nullptr) return;
    // 只有 disc / circle / square 是画出来的符号;数字、罗马数字那些 litehtml 会自己
    // 生成文本再走 draw_text,不会走到这儿。
    if(marker.marker_type != litehtml::list_style_type_disc &&
       marker.marker_type != litehtml::list_style_type_circle &&
       marker.marker_type != litehtml::list_style_type_square)
        return;
    const Rect r = to_rect(marker.pos);
    if(r.w <= 0 || r.h <= 0) return;
    const Clip clip = current_clip(*canvas);
    const Rgba col = to_rgba(marker.color);
    // 符号画成方还是圆:disc 和 square 都按实心方,circle 按空心。方块的圆角按
    // 「边长的一半」收,方的是方、圆的就圆。
    const bool round = marker.marker_type != litehtml::list_style_type_square;
    if(round) {
        Radii rd;
        const int rr = std::min(r.w, r.h) / 2;
        rd.tl_x = rd.tl_y = rd.tr_x = rd.tr_y = rd.br_x = rd.br_y = rd.bl_x = rd.bl_y = rr;
        canvas_fill_round(*canvas, r.x, r.y, r.w, r.h, rd, col, clip);
    } else {
        canvas_fill_rect(*canvas, r.x, r.y, r.w, r.h, col, clip);
    }
}

// ——— 图像 ———

void DictContainer::load_image(const char *src, const char *baseurl, bool redraw_on_ready) {
    // 我们是同步解码:litehtml 紧接着会问 get_image_size,那一问就把图取出来缓存了。
    // 这里什么都不做 —— 也**不能**在这里解,因为这会儿还不知道最终尺寸要不要用。
    (void)src;
    (void)baseurl;
    (void)redraw_on_ready;
}

void DictContainer::get_image_size(const char *src, const char *baseurl, litehtml::size &sz) {
    (void)baseurl;
    sz.width = 0;
    sz.height = 0;
    if(images_ == nullptr || src == nullptr) return;
    const ImageCache::Image *img = images_->get(src);
    if(img == nullptr) {
        ++missing_images_;
        return;
    }
    sz.width = img->width;
    sz.height = img->height;
}

void DictContainer::draw_image(litehtml::uint_ptr hdc, const background_layer &layer,
                               const std::string &url, const std::string &base_url) {
    (void)base_url;
    const Canvas *canvas = reinterpret_cast<const Canvas *>(hdc);
    if(canvas == nullptr || canvas->pixels == nullptr || images_ == nullptr) return;
    const ImageCache::Image *img = images_->get(url);
    if(img == nullptr) {
        ++missing_images_;
        return;
    }

    const Rect box = to_rect(layer.border_box);
    const Rect ob = to_rect(layer.origin_box);
    if(ob.w <= 0 || ob.h <= 0) return;

    // 先按 border_box / clip_box 收一遍,再跟 litehtml 的 clip 栈求交。litehtml 的约定是
    // 「只能画在 border_box 里」,clip_box 是它额外要求的裁剪。
    const Clip box_clip = rect_clip(layer.border_box);
    Clip limit = clip_intersect(box_clip, rect_clip(layer.clip_box));
    limit = clip_intersect(limit, current_clip(*canvas));
    if(limit.x0 >= limit.x1 || limit.y0 >= limit.y1) return;

    const Radii rd = to_radii(layer.border_radius);
    const bool rounded = any_radius(rd);

    // 平铺。origin_box 是「第一个格子」的位置和尺寸(背景图已经被 background-size /
    // background-position 折进去了),repeat 决定往两个方向复制多少个。
    const bool rep_x = layer.repeat == litehtml::background_repeat_repeat ||
                       layer.repeat == litehtml::background_repeat_repeat_x;
    const bool rep_y = layer.repeat == litehtml::background_repeat_repeat ||
                       layer.repeat == litehtml::background_repeat_repeat_y;

    int first_x = ob.x;
    while(rep_x && first_x > box.x) first_x -= ob.w;
    int first_y = ob.y;
    while(rep_y && first_y > box.y) first_y -= ob.h;

    for(int ty = first_y; ty < box.y + box.h; ty += rep_y ? ob.h : (box.h + 1)) {
        if(!rep_y && ty != ob.y) break;
        for(int tx = first_x; tx < box.x + box.w; tx += rep_x ? ob.w : (box.w + 1)) {
            if(!rep_x && tx != ob.x) break;
            if(tx + ob.w <= box.x || tx >= box.x + box.w) continue;
            if(ty + ob.h <= box.y || ty >= box.y + box.h) continue;
            canvas_image(*canvas, img->pixels.data(), img->width, img->height, tx, ty, ob.w, ob.h,
                         limit, rounded ? &rd : nullptr, rounded ? &box_clip : nullptr);
            if(!rep_x) break;
        }
        if(!rep_y) break;
    }
}

// ——— 底色 / 边框 / 渐变 ———

void DictContainer::draw_solid_fill(litehtml::uint_ptr hdc, const background_layer &layer,
                                    const litehtml::web_color &color) {
    const Canvas *canvas = reinterpret_cast<const Canvas *>(hdc);
    if(canvas == nullptr || canvas->pixels == nullptr) return;
    const Rgba col = to_rgba(color);
    if(((col >> 24) & 0xFF) == 0) return;
    // 底色铺满 border_box(background-clip 默认就是这个),圆角跟着 border-radius 收。
    Clip clip = clip_intersect(rect_clip(layer.clip_box), current_clip(*canvas));
    const Rect box = to_rect(layer.border_box);
    canvas_fill_round(*canvas, box.x, box.y, box.w, box.h, to_radii(layer.border_radius), col,
                      clip);
}

void DictContainer::draw_linear_gradient(
    litehtml::uint_ptr hdc, const background_layer &layer,
    const litehtml::background_layer::linear_gradient &gradient) {
    const Canvas *canvas = reinterpret_cast<const Canvas *>(hdc);
    if(canvas == nullptr || canvas->pixels == nullptr) return;
    std::vector<GradStop> stops;
    stops.reserve(gradient.color_points.size());
    for(const auto &cp : gradient.color_points) {
        const float a = (float)cp.color.alpha / 255.0f;
        stops.push_back(GradStop{cp.offset, (float)cp.color.red / 255.0f * a,
                                 (float)cp.color.green / 255.0f * a,
                                 (float)cp.color.blue / 255.0f * a, a});
    }
    if(stops.size() < 2) return;
    std::stable_sort(stops.begin(), stops.end(),
                     [](const GradStop &l, const GradStop &r) { return l.off < r.off; });
    const Clip clip = clip_intersect(rect_clip(layer.clip_box), current_clip(*canvas));
    const Rect box = to_rect(layer.border_box);
    draw_gradient_line(*canvas, clip, box, stops, gradient.start.x, gradient.start.y,
                       gradient.end.x, gradient.end.y);
}

void DictContainer::draw_radial_gradient(
    litehtml::uint_ptr hdc, const background_layer &layer,
    const litehtml::background_layer::radial_gradient &gradient) {
    (void)hdc;
    (void)layer;
    (void)gradient;
    // 万象指掌的 CSS 里没有径向/角度渐变。真要用到时再补 —— 现在静默忽略,
    // 效果是那块没有底色,不影响文字。
}

void DictContainer::draw_conic_gradient(
    litehtml::uint_ptr hdc, const background_layer &layer,
    const litehtml::background_layer::conic_gradient &gradient) {
    (void)hdc;
    (void)layer;
    (void)gradient;
}

void DictContainer::draw_borders(litehtml::uint_ptr hdc, const litehtml::borders &borders,
                                 const litehtml::position &draw_pos, bool root) {
    (void)root;
    const Canvas *canvas = reinterpret_cast<const Canvas *>(hdc);
    if(canvas == nullptr || canvas->pixels == nullptr) return;
    BorderSides bs;
    bs.top = to_side(borders.top);
    bs.right = to_side(borders.right);
    bs.bottom = to_side(borders.bottom);
    bs.left = to_side(borders.left);
    bs.radii = to_radii(borders.radius);
    const Rect box = to_rect(draw_pos);
    canvas_border(*canvas, box.x, box.y, box.w, box.h, bs, current_clip(*canvas));
}

// ——— 别的一堆没用的回调 ———

void DictContainer::set_caption(const char *caption) { (void)caption; }

void DictContainer::set_base_url(const char *base_url) { base_url_ = base_url != nullptr ? base_url : ""; }

void DictContainer::link(const std::shared_ptr<litehtml::document> &doc,
                         const litehtml::element::ptr &el) {
    (void)doc;
    (void)el;
}

void DictContainer::on_anchor_click(const char *url, const litehtml::element::ptr &el) {
    (void)el;
    // v1 只记下来(词条视图可以拿它做「同页锚点跳转」;跨词条跳转是 v2)。
    last_anchor_ = url != nullptr ? url : "";
    log_verbose("点了链接:%s", last_anchor_.c_str());
}

void DictContainer::on_mouse_event(const litehtml::element::ptr &el, litehtml::mouse_event event) {
    (void)el;
    (void)event;
}

void DictContainer::set_cursor(const char *cursor) { (void)cursor; }

void DictContainer::transform_text(std::string &text, litehtml::text_transform tt) {
    if(tt == litehtml::text_transform_none) return;
    // 只动 ASCII。中文没有大小写,全角字母 css 也不会让我们变 —— 严格照 CSS 应该
    // 连全角一起处理,但词典正文里那几处 text-transform 都盖在西文上。
    std::string out;
    out.reserve(text.size());
    const size_t len = text.size();
    bool word_start = true;
    for(size_t i = 0; i < len;) {
        uint32_t cp = 0;
        const size_t n = decode_utf8(text.c_str() + i, len - i, cp);
        unsigned char bytes[4] = {0, 0, 0, 0};
        std::memcpy(bytes, text.c_str() + i, n);
        if(cp < 0x80) {
            unsigned char c = bytes[0];
            if(tt == litehtml::text_transform_uppercase) c = (unsigned char)std::toupper(c);
            else if(tt == litehtml::text_transform_lowercase) c = (unsigned char)std::tolower(c);
            else if(tt == litehtml::text_transform_capitalize && word_start)
                c = (unsigned char)std::toupper(c);
            bytes[0] = c;
            word_start = !std::isalnum(c);
        } else {
            word_start = false;
        }
        out.append(reinterpret_cast<const char *>(bytes), n);
        i += n;
    }
    text.swap(out);
}

void DictContainer::import_css(std::string &text, const std::string &url, std::string &baseurl) {
    text.clear();
    baseurl.clear();
    if(url.empty()) return;
    // 词条正文里的 <link href="Style0001.css"> 走的就是这条 —— 内容是词典目录下那个
    // 独立的 .css 文件。也有词典把 css 塞在 mdd 里,那就再试一遍 mdd。
    if(!base_dir_.empty()) {
        std::string path = base_dir_;
        if(path.back() != '/') path += '/';
        path += url;
        if(FILE *f = std::fopen(path.c_str(), "rb")) {
            char buf[8192];
            size_t n = 0;
            while((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
            std::fclose(f);
        }
    }
    if(text.empty() && mdd_ != nullptr) {
        std::string raw;
        for(const std::string &cand : resource_candidates(url)) {
            if(mdd_->resource(cand, raw) && !raw.empty()) {
                text = raw;
                break;
            }
        }
    }
    if(text.empty()) log_verbose("import_css 没找到:%s", url.c_str());
    // 空 baseurl:样式表里的 url('./x.png') 会原样交到 draw_image,那边自己按
    // mdd 的资源名规则解析,不靠 baseurl 拼。
    //
    // 词典自带的 CSS 常有漏 '}' 的笔误,一个漏括号就能把后半个文件吞掉(见
    // repair_css_braces 的注释)。剥 @font-face 之前先补平。
    if(const size_t n = repair_css_braces(text)) log_verbose("import_css %s 补了 %zu 个 '}'",
                                                             url.c_str(), n);
}

void DictContainer::set_clip(const litehtml::position &pos,
                             const litehtml::border_radiuses &bdr_radius) {
    (void)bdr_radius;  // overflow:hidden 配圆角时理论上要按圆角裁,这里按矩形裁近似
    const Clip want = rect_clip(pos);
    const Clip prev = clips_.empty() ? Clip{INT32_MIN / 2, INT32_MIN / 2, INT32_MAX / 2,
                                            INT32_MAX / 2}
                                     : clips_.back();
    clips_.push_back(clip_intersect(want, prev));
}

void DictContainer::del_clip() {
    if(!clips_.empty()) clips_.pop_back();
}

void DictContainer::get_viewport(litehtml::position &viewport) const {
    viewport.x = 0;
    viewport.y = 0;
    viewport.width = width_;
    viewport.height = height_;
}

litehtml::element::ptr DictContainer::create_element(const char *tag_name,
                                                      const litehtml::string_map &attributes,
                                                      const std::shared_ptr<litehtml::document> &doc) {
    // 一律交给 litehtml 的默认实现(未知标签落成 html_tag)。词典的自定义标签
    // (PUA / reg / syn / entry / hw / def / ci / yin …)就是这么被 CSS 选中的 ——
    // 我们自己造一个 el_xxx 反而会走不到那些选择器。
    (void)tag_name;
    (void)attributes;
    (void)doc;
    return nullptr;
}

void DictContainer::get_media_features(litehtml::media_features &media) const {
    media.type = litehtml::media_type_screen;
    media.width = width_;
    media.height = height_;
    media.device_width = width_;
    media.device_height = height_;
    media.color = 8;
    media.color_index = 0;
    media.monochrome = 0;
    media.resolution = 96;
}

void DictContainer::get_language(std::string &language, std::string &culture) const {
    language = "zh";
    culture = "CN";
}

void DictContainer::split_text(const char *text,
                               const std::function<void(const char *)> &on_word,
                               const std::function<void(const char *)> &on_space) {
    if(text == nullptr) return;
    const size_t len = std::strlen(text);
    std::string run;
    char buf[8];
    for(size_t i = 0; i < len;) {
        const size_t start = i;
        uint32_t cp = 0;
        i += decode_utf8(text + i, len - i, cp);
        const bool is_space = cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f';
        if(is_space) {
            if(!run.empty()) {
                on_word(run.c_str());
                run.clear();
            }
            // 空格单独交出去(它要按空格的宽度算,不是字宽)。
            std::memcpy(buf, text + start, i - start);
            buf[i - start] = '\0';
            on_space(buf);
        } else if(breaks_line(cp)) {
            // CJK 表意文字/标点每个字都是独立的断点:先把攒着的西文词组交出去,
            // 再把这一个字单独交出去。
            if(!run.empty()) {
                on_word(run.c_str());
                run.clear();
            }
            std::memcpy(buf, text + start, i - start);
            buf[i - start] = '\0';
            on_word(buf);
        } else {
            run.append(text + start, i - start);
        }
    }
    if(!run.empty()) on_word(run.c_str());
}

}  // namespace dict

}  // namespace dictapp
