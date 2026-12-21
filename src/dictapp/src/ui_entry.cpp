#include "ui_entry.h"

#include "app.h"
#include "dict/dict_canvas.h"
#include "dict/dict_session.h"
#include "key_codes.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include "ui_dict.h"
#include "ui_kit.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>

namespace dictapp {

namespace ui_entry {

namespace {

lv_obj_t *g_canvas = nullptr;
uint8_t *g_pixels = nullptr;
dict::Canvas g_buffer{};
int g_pixel_stride = 0;
int g_pixel_h = 0;

// 画布的字节是我们自己写进去的,LVGL 那份图像缓存不知道这事 —— 所以要自己记
// 「这一版脏了没有」,并且每次画完把它的缓存丢掉(见 paint)。
bool g_dirty = false;
bool g_visible = false;
int g_scroll = 0;
// 画布上现在是按哪个滚动偏移画出来的;滚动时只需要把旧内容整体挪一下,再补画
// 新露出来的那一条(见 paint)。
int g_painted_scroll = 0;
bool g_painted_valid = false;
bool g_need_full = true;
std::string g_key;

// 上一帧看到的忙/就绪状态。这两个一变就得重画画布:忙起来要把上一版清掉(那一版
// 的字体链可能正在被工作线程换掉,留着就是花屏),忙完要把新词条画上去。
bool g_saw_busy = false;
bool g_saw_ready = false;

// 查不到或者读不出来那个词的时候要留句话,不能只是空白画布。fail_key 是「正在
// 为哪个词显示失败」,fail_msg 是「为什么」—— 后者非空表示这不是「没有这个词」,
// 而是「这一条读不出来」(LZO 正文、加密、@@@LINK 成环…),得照原样念给用户。
std::string g_fail_key;
std::string g_fail_msg;

// Tab 选中的链接下标;-1 表示还没选。换词条/重排就清掉。
int g_link_sel = -1;

int bar_h() { return ui_line_h() + ui_px(12); }

int view_h() {
    const int h = ui_screen_h() - bar_h();
    return h > 0 ? h : 0;
}

int entry_font_px() { return g_settings.entry_font_size(); }

void set_entry_font_px(int px) {
    if(px < 16) px = 16;
    if(px > 72) px = 72;
    g_settings.set_own("entry_font_size", std::to_string(px));
}

void canvas_release() {
    if(g_canvas != nullptr) {
        lv_obj_delete(g_canvas);
        g_canvas = nullptr;
    }
    std::free(g_pixels);
    g_pixels = nullptr;
    g_buffer = dict::Canvas{};
    g_pixel_stride = 0;
    g_pixel_h = 0;
    g_painted_valid = false;
}

// 缓冲区尺寸跟视口走。视口变了(改字号把标题栏顶高了、屏幕转了)就整块重建 ——
// lv_canvas 的缓冲区尺寸是建的时候定死的,改不了。
void canvas_ensure(lv_obj_t *root) {
    const int w = ui_screen_w();
    const int h = view_h();
    if(g_canvas != nullptr && (w != g_buffer.width || h != g_buffer.height))
        canvas_release();
    if(g_canvas == nullptr) {
        if(w <= 0 || h <= 0) return;
        g_pixel_stride =
            (int)lv_draw_buf_width_to_stride((uint32_t)w, LV_COLOR_FORMAT_ARGB8888);
        const size_t bytes = (size_t)g_pixel_stride * (size_t)h;
        g_pixels = (uint8_t *)std::malloc(bytes);
        if(g_pixels == nullptr) {
            g_pixel_stride = 0;
            return;
        }
        g_pixel_h = h;
        g_buffer.pixels = g_pixels;
        g_buffer.width = w;
        g_buffer.height = h;
        g_buffer.stride = g_pixel_stride;
        g_canvas = lv_canvas_create(root);
        lv_canvas_set_buffer(g_canvas, g_pixels, w, h, LV_COLOR_FORMAT_ARGB8888);
        lv_obj_remove_flag(g_canvas, LV_OBJ_FLAG_SCROLLABLE);
        g_dirty = true;
        g_need_full = true;
    }
    if(lv_obj_get_parent(g_canvas) != root) lv_obj_set_parent(g_canvas, root);
    lv_obj_set_pos(g_canvas, 0, bar_h());
    // 正文永远在最底下:标题栏、加载态、提示条都画在它上面。
    lv_obj_move_to_index(g_canvas, 0);
}

dict::Canvas strip_canvas(int y0, int h) {
    dict::Canvas c;
    c.pixels = g_pixels + (size_t)y0 * (size_t)g_pixel_stride;
    c.width = g_buffer.width;
    c.height = h;
    c.stride = g_buffer.stride;
    return c;
}

void flush_canvas() {
    // 缓冲区的字节是我们直接写的,LVGL 那份缓存不知道 —— 先让它丢掉旧副本再重画
    // (和 lv_qrcode 更新画布一个套路)。
    lv_image_cache_drop(lv_canvas_get_draw_buf(g_canvas));
    lv_obj_invalidate(g_canvas);
    g_dirty = false;
}

// 底色铺白:万象指掌整套配色是照着浅色纸面调的(内嵌字体、深棕正文、淡粉标签),
// 而它的 body 没写 background —— 不铺白的话画布是黑的,正文等于没有。
void paint() {
    if(g_canvas == nullptr || g_pixels == nullptr) return;
    const dict::Rgba paper = dict::rgba(255, 255, 255);
    // 忙的时候不能碰 session:工作线程正在里面换字体链、重建文档。铺个白的就够了,
    // 加载态会盖在上面。
    dict::Session *s = ui_dict::session();
    if(s != nullptr && !ui_dict::busy()) {
        const int clamped = std::max(0, std::min(g_scroll, s->max_scroll()));
        if(clamped != g_scroll) {
            g_scroll = clamped;
            g_need_full = true;
        }
        // 只在滚动时更新画布:把旧像素整体挪 delta 行,新露出来的那一条(底边或顶边)
        // 按文档坐标局部重画。整屏重排 + 逐字栅格化只留在这条路走不通的时候。
        const int delta = g_scroll - g_painted_scroll;
        if(!g_need_full && g_painted_valid) {
            if(delta == 0) {
                g_dirty = false;
                return;
            }
            const int h = g_buffer.height;
            if(std::abs(delta) < h) {
                if(delta > 0) {
                    // 向下滚:内容上移,新露出来的是底边一条。
                    std::memmove(g_pixels, g_pixels + (size_t)delta * (size_t)g_pixel_stride,
                                 (size_t)(h - delta) * (size_t)g_pixel_stride);
                    const int y0 = h - delta;
                    dict::Canvas strip = strip_canvas(y0, delta);
                    dict::canvas_fill(strip, paper, dict::clip_viewport(strip));
                    s->draw_region(strip, g_scroll + y0);
                } else {
                    // 向上滚:内容下移,新露出来的是顶边一条。
                    const int d = -delta;
                    std::memmove(g_pixels + (size_t)d * (size_t)g_pixel_stride, g_pixels,
                                 (size_t)(h - d) * (size_t)g_pixel_stride);
                    dict::Canvas strip = strip_canvas(0, d);
                    dict::canvas_fill(strip, paper, dict::clip_viewport(strip));
                    s->draw_region(strip, g_scroll);
                }
                g_painted_scroll = g_scroll;
                flush_canvas();
                return;
            }
        }
        g_need_full = false;
        dict::canvas_fill(g_buffer, paper, dict::clip_viewport(g_buffer));
        s->draw(g_buffer, g_scroll);
        g_painted_scroll = g_scroll;
        g_painted_valid = true;
        flush_canvas();
        return;
    }
    g_need_full = false;
    g_painted_valid = false;
    dict::canvas_fill(g_buffer, paper, dict::clip_viewport(g_buffer));
    flush_canvas();
}

void scroll_link_into_view(const dict::Session &s, const dict::EntryLink &link) {
    if(link.boxes.empty()) return;
    int top = link.boxes[0].y;
    int bottom = link.boxes[0].y + link.boxes[0].h;
    for(const auto &b : link.boxes) {
        top = std::min(top, b.y);
        bottom = std::max(bottom, b.y + b.h);
    }
    const int view = view_h();
    const int margin = ui_px(6);
    if(bottom - top + margin * 2 > view) {
        g_scroll = top - margin;
    } else if(top - margin < g_scroll) {
        g_scroll = top - margin;
    } else if(bottom + margin > g_scroll + view) {
        g_scroll = bottom + margin - view;
    }
    const int max = s.max_scroll();
    if(g_scroll < 0) g_scroll = 0;
    if(g_scroll > max) g_scroll = max;
}

// 选中的链接在正文画布上盖一层半透明蓝框。正文永远是白纸底,所以用固定的蓝色,
// 不跟界面主题(深色主题的 accent 是白的,在白纸上看不见)。
void draw_link_highlight(lv_obj_t *layer, const dict::Session &s) {
    const auto &links = s.links();
    if(g_link_sel < 0 || g_link_sel >= (int)links.size()) return;
    const lv_color_t col = lv_color_hex(0x3584e4);
    const int top = bar_h();
    const int bottom = top + view_h();
    const int sw = ui_screen_w();
    for(const auto &b : links[(size_t)g_link_sel].boxes) {
        const int x0 = std::max(0, b.x);
        const int y0 = std::max(top, top + b.y - g_scroll);
        const int x1 = std::min(sw, b.x + b.w);
        const int y1 = std::min(bottom, top + b.y + b.h - g_scroll);
        if(x1 <= x0 || y1 <= y0) continue;
        lv_obj_t *hl = ui_kit::box(layer, x0, y0, x1 - x0, y1 - y0, col, LV_OPA_30);
        lv_obj_set_style_border_color(hl, col, 0);
        lv_obj_set_style_border_width(hl, 2, 0);
        lv_obj_set_style_border_opa(hl, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(hl, 2, 0);
    }
}

// 报错面板。正文那块画布铺的是纸面底色(万象指掌这套是浅色纸、正文是深棕),而界面
// 配色是给黑底配的 —— 直接往画布上写字就是白底白字,等于没写。所以和加载态一样,
// 先铺一块界面底色的面板再往上写。
void draw_failure(lv_obj_t *layer, const std::string &head, const std::string &sub) {
    const int w = ui_screen_w();
    const int box_w = ui_px(440);
    const int box_h = ui_px(140);
    const int x = w / 2 - box_w / 2;
    const int y = bar_h() + (view_h() - box_h) / 2;
    const int pad = ui_px(28);

    ui_kit::box(layer, x, y, box_w, box_h, g_theme.bg);
    ui_kit::box(layer, x, y, box_w, 1, g_theme.muted);

    lv_obj_t *l1 = ui_kit::label(layer, head, g_theme.fg);
    lv_obj_set_pos(l1, x + pad, y + pad);
    if(!sub.empty()) {
        lv_obj_t *l2 = ui_kit::label(layer, sub, g_theme.muted);
        lv_obj_set_pos(l2, x + pad, y + pad + ui_line_h() + ui_px(10));
    }
}

}  // namespace

void release_canvas() {
    canvas_release();
    g_dirty = true;
    g_need_full = true;
}

void open_dict(const dict::Dictionary &d) {
    ui_dict::open(d, ui_screen_w(), view_h(), entry_font_px());
    g_key.clear();
    g_fail_key.clear();
    g_fail_msg.clear();
    g_scroll = 0;
    g_link_sel = -1;
    g_dirty = true;
    g_need_full = true;
}

void lookup(const std::string &key) {
    g_key = key;
    g_fail_key.clear();
    g_fail_msg.clear();
    g_scroll = 0;
    g_link_sel = -1;
    g_dirty = true;
    g_need_full = true;
    ui_dict::lookup(key);
}

void relayout() {
    ui_dict::relayout(ui_screen_w(), view_h(), entry_font_px());
    g_link_sel = -1;
    g_dirty = true;
    g_need_full = true;
    app_invalidate();
}

void ensure_viewport() {
    if(ui_dict::busy()) return;
    dict::Session *s = ui_dict::session();
    if(s == nullptr) return;
    if(s->viewport_width() == ui_screen_w() && s->viewport_height() == view_h() &&
       s->font_px() == entry_font_px())
        return;
    ui_dict::relayout(ui_screen_w(), view_h(), entry_font_px());
    g_link_sel = -1;
    g_dirty = true;
    g_need_full = true;
    g_painted_valid = false;
    app_invalidate();
}

void refresh_geometry() {
    // 标题栏高度随界面字号变,所以画布要重新量一遍。canvas_ensure 会自己发现尺寸
    // 变了并重建缓冲区。
    g_dirty = true;
    g_need_full = true;
}

void render(lv_obj_t *root) {
    // 忙/就绪状态一变就重画:忙起来清屏(那一版的字体链可能正被工作线程换掉,留着
    // 就是花屏),忙完把新的一版画上去。
    const bool busy = ui_dict::busy();
    const bool ready = ui_dict::ready();
    if(busy != g_saw_busy || ready != g_saw_ready) {
        g_saw_busy = busy;
        g_saw_ready = ready;
        g_dirty = true;
        g_need_full = true;
        // 查完了:这一次到底查到没有由 ui_dict 说了算 —— 判据不能是「名字对上没
        // 对上」,open 完那一下 session 里的 key 本来就是空的。读不出来(LZO/加密/
        // 成环)另有一条原因,那种情况不能说成「没有这个词」。
        if(ready && !busy) {
            const bool found = ui_dict::lookup_found();
            g_fail_msg = found ? std::string() : ui_dict::lookup_error();
            g_fail_key = found ? std::string() : g_key;
            g_link_sel = -1;
        }
    }

    if(g_visible && g_canvas == nullptr) canvas_ensure(root);
    if(!g_visible) {
        if(g_canvas != nullptr) lv_obj_add_flag(g_canvas, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if(g_canvas != nullptr) lv_obj_remove_flag(g_canvas, LV_OBJ_FLAG_HIDDEN);
    if(g_dirty && !ui_dict::busy()) paint();
}

void draw(lv_obj_t *layer) {
    const int w = ui_screen_w();
    const int top = bar_h();

    // 标题栏:左边「词典名 · 词条名」,右边版面信息(诊断,但也是「这一屏有多长」
    // 的唯一提示)。
    //
    // 忙的时候不能从 session 上读 —— 工作线程正在里面查词、换字体链。退回镜像里的
    // 名字,那正是屏幕上那个加载态正在等的词。
    dict::Session *s = (ui_dict::ready() && !ui_dict::busy()) ? ui_dict::session() : nullptr;
    std::string title = "词典";
    if(s != nullptr) {
        title = s->title();
        // 查不到那个词时 session 里留着的是上一条的正文,title() 照抄就成了「万象指掌
        // · 一」配着下面那句「没有『zzzzzz』这个词」。标题得跟着换成正在说的那个词。
        if(!g_fail_key.empty() && !s->dict().name.empty())
            title = s->dict().name + " · " + g_fail_key;
    } else if(ui_dict::busy()) {
        const std::string &pending = ui_dict::pending_key();
        if(!pending.empty()) title = pending;
    }
    lv_obj_t *head = ui_kit::label(layer, title, g_theme.heading);
    lv_obj_set_pos(head, ui_px(20), ui_px(5));

    if(s != nullptr) {
        char buf[96];
        const int max = s->max_scroll();
        if(max > 0)
            snprintf(buf, sizeof(buf), "卷 %d/%d · 字号 %d", std::min(g_scroll, max), max,
                     s->font_px());
        else snprintf(buf, sizeof(buf), "字号 %d", s->font_px());
        lv_obj_t *right = ui_kit::label(layer, buf, g_theme.muted);
        lv_obj_align(right, LV_ALIGN_TOP_RIGHT, -ui_px(20), ui_px(5));
    }
    ui_kit::box(layer, 0, top - ui_px(2), w, 1, g_theme.muted);

    if(ui_dict::busy()) return;
    if(!ui_dict::ready()) {
        draw_failure(layer, "打不开这部词典", ui_dict::error());
        return;
    }
    if(!g_fail_key.empty()) {
        // 有原因就念原因(读不出来),没有就是普通的「没这个词」。
        if(!g_fail_msg.empty()) draw_failure(layer, g_fail_msg, "按 Esc 回搜索屏换一个");
        else draw_failure(layer, "没有「" + g_fail_key + "」这个词", "按 Esc 回搜索屏换一个");
        return;
    }
    if(s != nullptr) draw_link_highlight(layer, *s);
}

bool key(int key) {
    if(ui_dict::busy()) return false;  // 加载中不认滚动,免得卷出界
    // 正在显示「没有这个词」/「读不出来」的面板:底下那版正文是上一条的,滚它只会
    // 让面板周围的花字动起来,没意义。
    if(!g_fail_key.empty()) return false;
    dict::Session *s = ui_dict::session();
    if(s == nullptr) return false;

    const int max = s->max_scroll();
    const int step = s->font_px() * 3 / 2;
    const int page = view_h() - step;

    switch(key) {
    case '\t': {
        const auto &links = s->links();
        if(links.empty()) return true;
        g_link_sel = (g_link_sel + 1) % (int)links.size();
        scroll_link_into_view(*s, links[(size_t)g_link_sel]);
        g_dirty = true;
        app_invalidate();
        return true;
    }
    case '\r':
    case '\n': {
        const auto &links = s->links();
        if(g_link_sel < 0 || g_link_sel >= (int)links.size()) return true;
        const std::string target =
            dict::resolve_link_target(links[(size_t)g_link_sel].href);
        if(target.empty()) return true;
        lookup(target);
        app_invalidate();
        return true;
    }
    case 'k':
    case KEY_UP:
        g_scroll -= step;
        break;
    case 'j':
    case KEY_DOWN:
        g_scroll += step;
        break;
    case 'h':
    case KEY_PAGE_UP:
        g_scroll -= page > step ? page : step;
        break;
    case 'l':
    case KEY_PAGE_DOWN:
        g_scroll += page > step ? page : step;
        break;
    case KEY_HOME:
        g_scroll = 0;
        break;
    case KEY_END:
        g_scroll = max;
        break;
    // 「+」「-」:主键盘上 + 是 Shift+=,小键盘上是它自己,两个键值都认。改完字号
    // 把版面清零重排 —— 字号是烘进布局的,重排等于把文档整篇重建一遍。
    case '=':
    case '+':
        set_entry_font_px(entry_font_px() + 2);
        relayout();
        return true;
    case '-':
    case '_':
        set_entry_font_px(entry_font_px() - 2);
        relayout();
        return true;
    default:
        return false;
    }
    if(g_scroll < 0) g_scroll = 0;
    if(g_scroll > max) g_scroll = max;
    g_dirty = true;
    app_invalidate();
    return true;
}

void drag(int dy) {
    if(ui_dict::busy() || !ui_dict::ready()) return;
    if(!g_fail_key.empty()) return;  // 同上:面板底下不是这一条的正文
    dict::Session *s = ui_dict::session();
    if(s == nullptr) return;
    const int max = s->max_scroll();
    g_scroll -= dy;
    if(g_scroll < 0) g_scroll = 0;
    if(g_scroll > max) g_scroll = max;
    g_dirty = true;
    app_invalidate();
}

void set_visible(bool visible) {
    g_visible = visible;
    if(g_canvas == nullptr) return;
    if(visible) lv_obj_remove_flag(g_canvas, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(g_canvas, LV_OBJ_FLAG_HIDDEN);
}

const std::string &current_key() { return g_key; }

}  // namespace ui_entry

}  // namespace dictapp
