#include "ui_edit.h"

#include "key_codes.h"
#include "linux_ime.h"
#include "theme.h"
#include "ui.h"
#include "ui_ime.h"
#include "ui_kit.h"

#include <cstring>
#include <string>

namespace dictapp {

namespace ui_edit {

namespace {

bool g_open = false;
std::string g_text;
// 光标是 g_text 里的字节下标,永远落在 UTF-8 边界上 —— 左右按码点走、退格删一个
// 码点,所以不会是半个字。
int g_cursor = 0;
std::string g_hint;
std::function<void(bool, const std::string &)> g_done;

int screen_w() { return ui_screen_w(); }
int screen_h() { return ui_screen_h(); }

int next_boundary(const std::string &s, int i) {
    const int n = (int)s.size();
    if(i >= n) return n;
    ++i;
    // UTF-8 的续字节是 10xxxxxx,跳过它们就是下一个字的头。
    while(i < n && ((unsigned char)s[i] & 0xC0) == 0x80) ++i;
    return i;
}

int prev_boundary(const std::string &s, int i) {
    if(i <= 0) return 0;
    --i;
    while(i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) --i;
    return i;
}

int text_w(const std::string &s) {
    lv_font_t *f = ui_kit::font();
    if(f == nullptr || s.empty()) return 0;
    return (int)lv_text_get_width(s.c_str(), (uint32_t)s.size(), f, 0);
}

void insert(const std::string &s) {
    if(s.empty()) return;
    g_text.insert((size_t)g_cursor, s);
    g_cursor += (int)s.size();
}

void finish(bool ok) {
    const std::string text = g_text;
    std::function<void(bool, const std::string &)> done;
    done.swap(g_done);
    close();
    if(done) done(ok, text);
}

// 点候选 = 给输入法递一个数字键,和第 N 项前面那个编号对得上。
void pick_candidate(int idx) {
    LinuxIme &ime = ::g_linux_ime;
    if(!ime.composing() || idx < 0 || idx >= (int)ime.candidates().size()) return;
    std::string out;
    if(ime.handle_key('1' + idx, out)) insert(out);
}

// 底部单行输入面板。候选框是浮在面板上方的,面板本身不再随组字长高。
struct Panel {
    int top = 0;
    int text_y = 0;
    int line_h = 0;
};

Panel layout() {
    const int pad = ui_px(8);
    Panel p;
    p.line_h = ui_line_h();
    p.top = screen_h() - (pad + p.line_h + pad);
    p.text_y = p.top + pad;
    return p;
}

}  // namespace

void init() {}

bool active() { return g_open; }

void insert_text(const std::string &text) {
    if(!g_open) return;
    insert(text);
}

void close() {
    // 编码组到一半就收摊(关书、换屏)的话得清掉,不然下次开编辑器还挂着上一回那
    // 几个字母。
    if(::g_linux_ime.composing()) ::g_linux_ime.cancel_composition();
    g_open = false;
    g_text.clear();
    g_cursor = 0;
    g_hint.clear();
    g_done = nullptr;
}

void open(const std::string &hint, const std::string &initial,
          std::function<void(bool, const std::string &)> done) {
    g_open = true;
    g_hint = hint;
    g_text = initial;
    g_cursor = (int)g_text.size();
    g_done = std::move(done);
}

void draw(lv_obj_t *layer) {
    if(!g_open) return;

    LinuxIme &ime = ::g_linux_ime;
    // 这一行放不下的候选就不画了(编号不重排 —— 「按 3 选第 3 个」对 rime 照旧成立)。
    ime.set_display_width(screen_w() - ui_px(16));
    const bool ime_ready = true;
    const bool ime_on = ime.active();
    const bool composing = ime_on && ime.composing();

    const int w = screen_w();
    const int pad = ui_px(8);
    const Panel p = layout();

    // 整块不透明底 + 一条上沿。铺在最前面,顺带接住落在这一块上的点按 —— 正文那边
    // 的翻页命中区这时候本来就没注册,这层是双保险。
    ui_kit::box(layer, 0, p.top, w, screen_h() - p.top, g_theme.bg);
    ui_kit::box(layer, 0, p.top, w, 1, g_theme.muted);
    // 编辑器对点按也是模态的:整屏先铺一层吃掉的,免得面板上面那一大片点到书架上
    // 去 —— 那会变成「正改着名,底下顺手开了另一本书」。面板上的控件(候选)排在
    // 后面注册,命中表从后往前扫,它们照样赢。
    ui_kit::hit(0, 0, screen_w(), screen_h(), [] {});

    // 输入法状态:连上了才画。开着是「中」、关着是「英」—— 不画的话按了
    // Ctrl+Space 也看不出切没切。
    const int ind_w = ime_ready ? ui_px(46) : 0;
    if(ime_ready) {
        lv_obj_t *ind =
            ui_kit::label(layer, ime_on ? "中" : "英", ime_on ? g_theme.accent : g_theme.muted);
        lv_obj_align(ind, LV_ALIGN_TOP_RIGHT, -pad, p.text_y);
    }

    // 文字行。整行装在一个容器里、装不下就往左推着走 —— 容器会把超出去的字裁掉,
    // 光标因此始终留在看得见的地方(单行编辑器,不做真的横向滚动)。
    const int content_w = w - pad * 2 - ind_w;
    lv_obj_t *row = ui_kit::box(layer, pad, p.text_y, content_w, p.line_h, g_theme.bg);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    const std::string before = g_text.substr(0, (size_t)g_cursor);
    const std::string after = g_text.substr((size_t)g_cursor);
    const int cursor_w = ui_px(2);
    const int before_w = text_w(before);
    int shift = 0;
    if(before_w + cursor_w > content_w) shift = before_w + cursor_w - content_w;

    if(g_text.empty() && !composing && !g_hint.empty()) {
        lv_obj_t *hint = ui_kit::label(row, g_hint, g_theme.muted);
        lv_obj_set_pos(hint, -shift, 0);
    } else {
        lv_obj_t *a = ui_kit::label(row, before, g_theme.fg);
        lv_obj_set_pos(a, -shift, 0);
        ui_kit::box(row, before_w - shift, 0, cursor_w, p.line_h, g_theme.accent);
        lv_obj_t *b = ui_kit::label(row, after, g_theme.fg);
        lv_obj_set_pos(b, before_w + cursor_w - shift, 0);
    }

    if(!composing) return;

    // 候选框跟着光标走:面板贴着屏幕底边,下方放不下,自然翻到面板上方。
    ui_ime::draw_follow(layer, pad + before_w - shift, p.text_y + p.line_h, p.top,
                        [](int idx) { pick_candidate(idx); });
}

bool key(int key) {
    if(!g_open) return false;

    // 控制台这条路把回车送成 '\r'(raw 模式关了 ICRNL),而输入法的键表里只有
    // '\n' 是 Return:不归一化的话回车会落进「Ctrl+字母」那一支,组着字时被当成
    // Ctrl+M,rime 不理,于是掉到下面「回车=收下」上去了。
    const int k = key == '\r' ? '\n' : key;

    LinuxIme &ime = ::g_linux_ime;
    if(k == KEY_IME_TOGGLE) {
        ime.toggle();
        return true;
    }
    // 组着字时一律先递给输入法(它自己会把不要的键放回来:translate_app_key 认不出
    // 来的返回 0);没组字时只递可打印的 —— 不然回车、退格、方向键会被 rime 当成它
    // 的键收走,编辑器就永远收不到。
    if(ime.composing() || (k >= 0x20 && k < 0x7f)) {
        std::string out;
        if(ime.handle_key(k, out)) {
            insert(out);
            return true;
        }
    }

    switch(k) {
    case 27:  // Esc
        finish(false);
        return true;
    case '\n':
        finish(true);
        return true;
    case KEY_LEFT:
        g_cursor = prev_boundary(g_text, g_cursor);
        return true;
    case KEY_RIGHT:
        g_cursor = next_boundary(g_text, g_cursor);
        return true;
    case KEY_HOME:
        g_cursor = 0;
        return true;
    case KEY_END:
        g_cursor = (int)g_text.size();
        return true;
    case 8: {  // 退格:删光标前面那个码点
        const int at = prev_boundary(g_text, g_cursor);
        if(at < g_cursor) {
            g_text.erase((size_t)at, (size_t)(g_cursor - at));
            g_cursor = at;
        }
        return true;
    }
    case 127: {  // Delete:删光标后面那个码点
        const int at = next_boundary(g_text, g_cursor);
        if(at > g_cursor) g_text.erase((size_t)g_cursor, (size_t)(at - g_cursor));
        return true;
    }
    default:
        if(k >= 0x20 && k < 0x7f) {
            insert(std::string(1, (char)k));
            return true;
        }
        // 认不出来的也吃掉:编辑器是模态的,漏下去就会顺手把正文翻一页。
        return true;
    }
}

}  // namespace ui_edit

}  // namespace dictapp
