#include "ui_search.h"

#include "app.h"
#include "dict/dict_session.h"
#include "file_util.h"
#include "key_codes.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include "ui_dict.h"
#include "ui_entry.h"
#include "ui_kit.h"
#include "linux_ime.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace dictapp {

namespace ui_search {

namespace {

constexpr size_t kMaxCandidates = 200;
constexpr size_t kMaxHistory = 20;

std::string g_query;
// 光标是 g_query 里的字节下标,永远落在 UTF-8 边界上 —— 左右按码点走、退格删一个
// 码点,所以不会是半个字。
int g_cursor = 0;
// 上一次拿去问过前缀的那串。变了才重新问 —— 问一次是对整张 key 表二分,很便宜,
// 但也没必要每帧都问。
std::string g_scanned;
std::vector<std::string> g_cands;
std::vector<std::string> g_history;
int g_sel = 0;
int g_offset = 0;  // 列表顶部被推上去了多少像素

// 词典装载完的那一刻要把候选补上:装载期间 session() 是空的,问不出东西来。
bool g_saw_ready = false;

int bar_h() { return ui_line_h() + ui_px(12); }
int input_h() { return ui_line_h() + ui_px(10); }
int input_y() { return bar_h() + ui_px(8); }
int list_top() { return input_y() + input_h() + ui_px(8); }
int list_bottom() { return ui_screen_h() - ui_px(12); }
int row_h() { return ui_line_h() + ui_px(8); }
int section_h() { return ui_line_h() + ui_px(6); }

bool history_mode() { return g_query.empty() && !g_history.empty(); }
const std::vector<std::string> &shown_items() {
    return g_query.empty() ? g_history : g_cands;
}
int item_count() { return (int)shown_items().size(); }
int items_top() { return history_mode() ? list_top() + section_h() : list_top(); }
int items_view_h() { return std::max(0, list_bottom() - items_top()); }
int rows_per_page() { return std::max(1, items_view_h() / row_h()); }

std::string history_path() { return g_settings.data_dir() + "/search_history"; }

void load_history() {
    g_history.clear();
    const std::string text = read_whole_file(history_path());
    size_t start = 0;
    while(start < text.size() && g_history.size() < kMaxHistory) {
        size_t end = text.find('\n', start);
        if(end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        while(!line.empty() && line.back() == '\r') line.pop_back();
        if(!line.empty() &&
           std::find(g_history.begin(), g_history.end(), line) == g_history.end())
            g_history.push_back(std::move(line));
        start = end + 1;
    }
}

void save_history() {
    std::string text;
    for(const std::string &item : g_history) {
        text += one_line(item);
        text += '\n';
    }
    safe_write_file(history_path(), text);
}

void remember(const std::string &term) {
    if(term.empty()) return;
    const std::string stored = one_line(term);
    if(stored.empty()) return;
    g_history.erase(std::remove(g_history.begin(), g_history.end(), stored), g_history.end());
    g_history.insert(g_history.begin(), stored);
    if(g_history.size() > kMaxHistory) g_history.resize(kMaxHistory);
    save_history();
    if(g_query.empty()) {
        g_sel = 0;
        g_offset = 0;
    }
}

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

void ensure_visible_forward() {
    const int vh = items_view_h();
    if(vh <= 0) return;
    const int rh = row_h();
    if(g_sel * rh < g_offset) g_offset = g_sel * rh;
    if((g_sel + 1) * rh > g_offset + vh) g_offset = (g_sel + 1) * rh - vh;
    const int max_off = std::max(0, item_count() * rh - vh);
    g_offset = std::max(0, std::min(g_offset, max_off));
}

// 重新问一遍前缀。索引还没建好时问不出来(那会儿 session() 是空的),留着等
// tick() 发现索引好了再问 —— 内嵌字体还在装不妨碍这里,session() 已经给了。
void rescan() {
    g_scanned = g_query;
    g_cands.clear();
    g_offset = 0;
    dict::Session *s = ui_dict::session();
    if(s == nullptr || g_query.empty()) {
        g_sel = 0;
        ensure_visible_forward();
        return;
    }
    g_cands = s->prefix(g_query, kMaxCandidates);
    g_sel = 0;
    ensure_visible_forward();
}

void insert(const std::string &s) {
    if(s.empty()) return;
    g_query.insert((size_t)g_cursor, s);
    g_cursor += (int)s.size();
    rescan();
}

void erase_before_cursor() {
    const int at = prev_boundary(g_query, g_cursor);
    if(at >= g_cursor) return;
    g_query.erase((size_t)at, (size_t)(g_cursor - at));
    g_cursor = at;
    rescan();
}

void erase_after_cursor() {
    const int at = next_boundary(g_query, g_cursor);
    if(at <= g_cursor) return;
    g_query.erase((size_t)g_cursor, (size_t)(at - g_cursor));
    rescan();
}

void move_sel(int delta) {
    const int n = item_count();
    if(n <= 0) return;
    g_sel += delta;
    g_sel = std::max(0, std::min(g_sel, n - 1));
    ensure_visible_forward();
}

void choose(int idx) {
    if(idx < 0 || idx >= (int)g_cands.size()) return;
    g_sel = idx;
    const std::string term = g_cands[(size_t)idx];
    remember(term);
    ui_entry::lookup(term);
    ui_go(UiScreen::Entry);
}

void choose_history(int idx) {
    if(idx < 0 || idx >= (int)g_history.size()) return;
    const std::string term = g_history[(size_t)idx];
    remember(term);
    ui_entry::lookup(term);
    ui_go(UiScreen::Entry);
}

// 回车:光标停在哪条就查哪条。列表空(输入还没匹配上任何一个词)就什么都不做 ——
// 界面上会显示「没有以…开头的词条」。
void choose_selected() {
    if(g_cands.empty()) return;
    choose(g_sel);
}

void pick_candidate(int idx) {
    LinuxIme &ime = ::g_linux_ime;
    if(!ime.composing() || idx < 0 || idx >= (int)ime.candidates().size()) return;
    std::string out;
    if(ime.handle_key('1' + idx, out)) insert(out);
}

}  // namespace

void init() {
    g_query.clear();
    g_cursor = 0;
    g_scanned.clear();
    g_cands.clear();
    g_sel = 0;
    g_offset = 0;
    load_history();
}

void tick() {
    // 索引还没建好时打字:那会儿问不出候选,建好了得补上。空输入不用管(没候选可显示)。
    const bool ready = ui_dict::ready();
    if(ready != g_saw_ready) {
        g_saw_ready = ready;
        if(ready && !g_query.empty()) rescan();
        app_invalidate();
    }
}

const std::string &query() { return g_query; }

void insert_text(const std::string &text) {
    insert(text);
    app_invalidate();
}

void set_query(const std::string &text) {
    g_query = text;
    g_cursor = (int)g_query.size();
    rescan();
    app_invalidate();
}

const std::string &selected() {
    static const std::string empty;
    const std::vector<std::string> &items = shown_items();
    if(g_sel < 0 || g_sel >= (int)items.size()) return empty;
    return items[(size_t)g_sel];
}

void draw(lv_obj_t *layer) {
    const int w = ui_screen_w();

    LinuxIme &ime = ::g_linux_ime;
    // 这一行放不下的候选就不画了(编号不重排 —— 「按 3 选第 3 个」对 rime 照旧成立)。
    ime.set_display_width(w - ui_px(16));
    const bool ime_ready = true;
    const bool ime_on = ime.active();
    const bool composing = ime_on && ime.composing();
    // 组字期间还没上屏的拼音。要画在输入框里光标前面 —— 搜索框是最常见的「一进来
    // 就打字」的地方,框里空着、只有底下候选条在动的话,根本看不出打到哪了。
    std::string preedit;
    if(composing) preedit = ime.composition();

    // 标题栏:左边「搜索」,右边词典名 + 词条总数。
    //
    // 这里不拦 busy():索引一好 session() 就能读,哪怕后面那十几秒还在装字体 ——
    // dict() / entry_count() 只碰 mdx,跟装字体那段不相交(见 dict_session.h 那条
    // 「让路」约定)。这正是「装字体时搜索屏照常能用」的意思。
    lv_obj_t *title = ui_kit::label(layer, "搜索", g_theme.heading);
    lv_obj_set_pos(title, ui_px(20), ui_px(5));
    dict::Session *s = ui_dict::session();
    if(s != nullptr) {
        char buf[96];
        if(ui_dict::fonts_ready()) {
            snprintf(buf, sizeof(buf), "%s · %zu 条", s->dict().name.c_str(), s->entry_count());
        } else {
            // 词条数这会儿还不该抢位置 —— 该说的是「再等一下才能查词」。
            snprintf(buf, sizeof(buf), "%s · 内嵌字体装载中…", s->dict().name.c_str());
        }
        lv_obj_t *right = ui_kit::label(layer, buf, g_theme.muted);
        lv_obj_align(right, LV_ALIGN_TOP_RIGHT, -ui_px(20), ui_px(5));
    }
    ui_kit::box(layer, 0, bar_h(), w, 1, g_theme.muted);

    // ——— 输入框 ———
    const int ind_w = ime_ready ? ui_px(46) : 0;
    const int iy = input_y();
    const int ih = input_h();
    ui_kit::box(layer, ui_px(12), iy, w - ui_px(24) - ind_w, ih, g_theme.muted, LV_OPA_20);
    if(ime_ready) {
        lv_obj_t *ind =
            ui_kit::label(layer, ime_on ? "中" : "英", ime_on ? g_theme.accent : g_theme.muted);
        lv_obj_align(ind, LV_ALIGN_TOP_RIGHT, -ui_px(16), iy);
    }

    // 输入框里的文字整行装在一个容器里、装不下就往左推着走 —— 容器把超出去的字
    // 裁掉,光标因此始终留在看得见的地方(单行框,不做横向滚动)。
    const int pad = ui_px(10);
    const int content_w = w - ui_px(24) - ind_w - pad * 2;
    const int text_y = iy + (ih - ui_line_h()) / 2;
    lv_obj_t *row = ui_kit::box(layer, ui_px(12) + pad, text_y, content_w, ui_line_h(),
                                g_theme.bg, LV_OPA_TRANSP);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    const std::string before = g_query.substr(0, (size_t)g_cursor);
    const std::string after = g_query.substr((size_t)g_cursor);
    const int cursor_w = ui_px(2);
    const int before_w = text_w(before);
    const int pre_w = text_w(preedit);
    int shift = 0;
    if(before_w + pre_w + cursor_w > content_w) shift = before_w + pre_w + cursor_w - content_w;

    if(g_query.empty() && preedit.empty()) {
        lv_obj_t *hint = ui_kit::label(row, "输入词条…", g_theme.muted);
        lv_obj_set_pos(hint, -shift, 0);
    } else {
        int x = -shift;
        lv_obj_t *a = ui_kit::label(row, before, g_theme.fg);
        lv_obj_set_pos(a, x, 0);
        x += before_w;
        // 未上屏那段用强调色,和已经收下的正文区分开。
        if(!preedit.empty()) {
            lv_obj_t *p = ui_kit::label(row, preedit, g_theme.accent);
            lv_obj_set_pos(p, x, 0);
            x += pre_w;
        }
        ui_kit::box(row, x, 0, cursor_w, ui_line_h(), g_theme.accent);
        x += cursor_w;
        lv_obj_t *b = ui_kit::label(row, after, g_theme.fg);
        lv_obj_set_pos(b, x, 0);
    }

    // ——— 候选表 ———
    const int top = list_top();
    const int bottom = list_bottom();
    const int rh = row_h();

    // 门控看 ready()(索引好了没有),**不**看 busy()。装载拆成两段之后,busy() 在
    // 「索引好了、字体还在装」那一段里也是真的,而这一段搜索屏必须能用 —— 打字、
    // 看候选都只碰 mdx,和装字体不相交。真正查词进词条屏才需要字体。
    //
    // 这几支写成 if/else 而不是各自 return:底下那条输入法候选条**不管走的哪一支**
    // 都得画。以前是 early return,于是「输入框还空着就开始打拼音」——最常见的那个
    // 场景 —— 连候选条都出不来。
    if(!ui_dict::ready()) {
        if(ui_dict::busy()) {
            const std::string stage = ui_dict::stage();
            lv_obj_t *l = ui_kit::label(layer, stage.empty() ? "装载中…" : stage + "…",
                                        g_theme.muted);
            lv_obj_set_pos(l, ui_px(24), top + ui_px(16));
        } else {
            lv_obj_t *l1 = ui_kit::label(layer, "打不开这部词典", g_theme.fg);
            lv_obj_set_pos(l1, ui_px(24), top + ui_px(16));
            lv_obj_t *l2 = ui_kit::label(layer, ui_dict::error(), g_theme.muted);
            lv_obj_set_pos(l2, ui_px(24), top + ui_px(16) + ui_line_h() + ui_px(8));
        }
    } else if(g_query.empty()) {
        if(!g_history.empty()) {
            lv_obj_t *head = ui_kit::label(layer, "搜索历史", g_theme.muted);
            lv_obj_set_pos(head, ui_px(24), top + ui_px(2));
            const int htop = top + section_h();
            for(int i = 0; i < (int)g_history.size(); ++i) {
                const int ry = htop + i * rh - g_offset;
                if(ry + rh <= htop) continue;
                if(ry >= bottom) break;
                const bool sel = i == g_sel;
                if(sel)
                    ui_kit::box(layer, ui_px(12), ry, w - ui_px(24), rh - ui_px(4), g_theme.fg);
                lv_obj_t *item =
                    ui_kit::label(layer, g_history[(size_t)i], sel ? g_theme.bg : g_theme.fg);
                lv_obj_set_pos(item, ui_px(24), ry + ui_px(2));
                const int idx = i;
                ui_kit::hit(ui_px(12), ry, w - ui_px(12), ry + rh - ui_px(4),
                            [idx] { choose_history(idx); });
            }
        } else {
            const int y = top + ui_px(16);
            lv_obj_t *l =
                ui_kit::label(layer, "输入词条开头的一两个字,底下就列出候选", g_theme.muted);
            lv_obj_set_pos(l, ui_px(24), y);
            // 起始屏就这一处能写字,把按键说明挂在这儿 —— 别处都挤满了。
            lv_obj_t *k1 = ui_kit::label(layer, "Tab 切到词典 / 设置", g_theme.muted);
            lv_obj_set_pos(k1, ui_px(24), y + (ui_line_h() + ui_px(8)) * 2);
            lv_obj_t *k2 = ui_kit::label(layer, "Ctrl+Space 中英文", g_theme.muted);
            lv_obj_set_pos(k2, ui_px(24), y + (ui_line_h() + ui_px(8)) * 3);
        }
    } else if(g_cands.empty()) {
        lv_obj_t *l = ui_kit::label(layer, "没有以「" + g_query + "」开头的词条", g_theme.fg);
        lv_obj_set_pos(l, ui_px(24), top + ui_px(16));
    } else {
        for(int i = 0; i < (int)g_cands.size(); ++i) {
            const int ry = top + i * rh - g_offset;
            if(ry + rh <= top) continue;  // 被输入框盖住的那几行不画
            if(ry >= bottom) break;
            const bool sel = i == g_sel;
            if(sel) ui_kit::box(layer, ui_px(12), ry, w - ui_px(24), rh - ui_px(4), g_theme.fg);
            lv_obj_t *item = ui_kit::label(layer, g_cands[i], sel ? g_theme.bg : g_theme.fg);
            lv_obj_set_pos(item, ui_px(24), ry + ui_px(2));
            const int idx = i;
            ui_kit::hit(ui_px(12), ry, w - ui_px(12), ry + rh - ui_px(4), [idx] { choose(idx); });
        }
    }

    // 输入法组着字时,候选条压在列表最底下 —— 和 reader 的编辑器同一套摆法。
    if(!composing) return;
    const int cy = bottom - ui_line_h();
    ui_kit::box(layer, 0, cy - ui_px(6), w, 1, g_theme.muted);
    lv_obj_t *head = ui_kit::label(layer, ime.composition(), g_theme.muted);
    lv_obj_set_pos(head, ui_px(16), cy - ui_px(6) - ui_line_h());
    lv_obj_set_width(head, w - ui_px(32));
    lv_label_set_long_mode(head, LV_LABEL_LONG_CLIP);

    const std::vector<std::string> &cands = ime.candidates();
    const int hi = ime.highlight_index();
    const int space_w = text_w(" ");
    int x = ui_px(16);
    for(size_t i = 0; i < cands.size(); ++i) {
        const int idx = (int)i;
        const std::string part = std::to_string(idx + 1) + "." + cands[i];
        const int pw = text_w(part);
        if(x + pw > w - ui_px(16)) break;
        if(idx == hi)
            ui_kit::box(layer, x - ui_px(2), cy, pw + ui_px(4), ui_line_h(), g_theme.accent);
        lv_obj_t *item = ui_kit::label(layer, part, idx == hi ? g_theme.bg : g_theme.fg);
        lv_obj_set_pos(item, x, cy);
        ui_kit::hit(x, cy, x + pw + space_w, cy + ui_line_h(),
                    [i2 = idx] { pick_candidate(i2); });
        x += pw + space_w;
    }
}

bool key(int key) {
    // 控制台那条路把回车送成 '\r'(raw 模式关了 ICRNL),而输入法的键表里只有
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
    // 的键收走,搜索框就永远收不到。
    if(ime.composing() || (k >= 0x20 && k < 0x7f)) {
        std::string out;
        if(ime.handle_key(k, out)) {
            insert(out);
            return true;
        }
    }
    // 组着字的时候上下键归输入法翻页(上面 handle_key 认不出时会放回来),放回来了
    // 就不再动候选表 —— 那会让两组候选互相打架。
    const bool composing = ime.composing();

    switch(k) {
    case '\n':
        if(g_query.empty()) choose_history(g_sel);
        else choose_selected();
        return true;
    case KEY_LEFT:
        g_cursor = prev_boundary(g_query, g_cursor);
        return true;
    case KEY_RIGHT:
        g_cursor = next_boundary(g_query, g_cursor);
        return true;
    case KEY_HOME:
        if(item_count() > 0 && !composing) move_sel(-item_count());
        else g_cursor = 0;
        return true;
    case KEY_END:
        if(item_count() > 0 && !composing) move_sel(item_count());
        else g_cursor = (int)g_query.size();
        return true;
    case 8:  // 退格:删光标前面那个码点
        erase_before_cursor();
        return true;
    case 127:  // Delete:删光标后面那个码点
        erase_after_cursor();
        return true;
    default:
        break;
    }

    if(composing) return false;
    switch(k) {
    case KEY_UP:
        move_sel(-1);
        return true;
    case KEY_DOWN:
        move_sel(+1);
        return true;
    case KEY_PAGE_UP:
        move_sel(-rows_per_page());
        return true;
    case KEY_PAGE_DOWN:
        move_sel(rows_per_page());
        return true;
    default:
        break;
    }
    // 没认出来的可打印字符照收:输入法关着的时候,拉丁字母就是字面字母(用来搜
    // 拉丁词条);开着的时候上面已经进 rime 了。
    if(k >= 0x20 && k < 0x7f) {
        insert(std::string(1, (char)k));
        return true;
    }
    // 认不出来的也吃掉:搜索屏是起始屏,漏下去没有别的屏接着,而且漏给 ui.cpp 会
    // 被当成切屏热键。
    return true;
}

void drag(int dy) {
    const int n = item_count();
    if(n == 0) return;
    const int vh = items_view_h();
    const int max_off = std::max(0, n * row_h() - vh);
    g_offset = std::max(0, std::min(g_offset - dy, max_off));
    // 拖到底之后光标跟着走到看得见的范围里,不然再按上下键会从看不见的地方开始。
    const int top_row = g_offset / row_h();
    const int bottom_row = (g_offset + vh) / row_h();
    if(g_sel < top_row) g_sel = top_row;
    if(g_sel > bottom_row) g_sel = bottom_row;
    if(g_sel >= n) g_sel = n - 1;
}

}  // namespace ui_search

}  // namespace dictapp
