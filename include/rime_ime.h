#pragma once

#include <lvgl.h>

#include <cstdint>
#include <string>
#include <vector>

struct rime_api_t;

// 直接嵌 librime 的输入法后端。和 fcitx5_ime 的对外契约一致,区别是这里不走
// D-Bus,而是在进程内调 RimeApi:词库、方案、候选都在自己进程里。
//
// 按键只发「按下 + 抬起」一对:控制台通路本来只有按下,而 rime 的 lua 守卫
// (如万象的退格限制)靠抬起复位,补一条 release 事件才能正常走。
class RimeIme {
public:
    using WidthFn = int (*)(const char *text);

    bool begin();
    void pump();

    bool connected() const { return _api && _session; }
    bool active() const { return _active && connected(); }
    bool composing() const { return !_preedit.empty() || !_cands.empty(); }
    void toggle() { set_active(!_active); }
    void set_active(bool on);
    bool handle_key(int key, std::string &out);

    std::string composition() const { return _preedit; }
    const std::vector<std::string> &candidates() const { return _visible; }
    // 当前方案显示名(雾凇拼音)。拿不到返回 schema id。
    std::string schema_name() const;
    int current_page() const { return _page; }
    // rime 的 menu 给 page_no + is_last_page,总页数只能按「不是最后一页就还有」
    // 估一页,和 fcitx5 客户端 UI 那个近似一致。
    int total_pages() const { return _page + (_is_last ? 0 : 1); }
    int total_candidates() const { return (int)_cands.size(); }
    int page_size() const { return _page_size; }
    // 分页权在 rime 的 menu/page_size,运行期改不了(要改得改配置重新部署)。
    void set_page_size(int) {}
    int highlight_index() const { return _highlight; }

    bool fullwidth() const { return _fullwidth; }
    bool trad() const { return _trad; }
    bool english() const { return _english; }
    void toggle_fullwidth();
    void toggle_trad();
    void toggle_english();

    void set_display_width(int px);
    void set_width_fn(WidthFn fn);

    bool switch_schema();
    void cancel_composition();
    // 退出前收尾:销毁 session,让用户词库落盘。
    void flush_user_dict();

private:
    static void on_timer_trampoline(lv_timer_t *);

    bool init_api();
    bool ensure_session();
    bool send_key(uint32_t sym, uint32_t state);
    void refresh();
    void warm_engine();
    void rebuild_visible();
    void prev_page();
    void next_page();

    rime_api_t *_api = nullptr;
    uintptr_t _session = 0;
    lv_timer_t *_timer = nullptr;
    std::string _user_dir;
    std::string _shared_dir;

    std::string _preedit;
    std::vector<std::string> _cands;    // rime 这一页的全部候选
    std::vector<std::string> _visible;  // 按像素裁过、真正画出来的那一截
    int _budget = 0;                    // 候选区可用像素宽(0 = 不裁)
    WidthFn _width_fn = nullptr;
    int _highlight = -1;
    int _page = 1;
    int _page_size = 5;
    bool _is_last = true;
    std::string _schema;
    std::string _schema_name;
    std::string _pending_commit;

    bool _active = false;
    bool _fullwidth = false;
    bool _trad = false;
    bool _english = false;
};

RimeIme &rime_ime();
