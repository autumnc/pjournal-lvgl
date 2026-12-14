#include "rime_ime.h"

#include "key_codes.h"

#include <rime_api.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace {

// librime 内部 key_table.h 的 kReleaseMask。公开头文件没导出,但 process_key 的
// mask 参数原样传进 KeyEvent,补上这一位就是一次抬起。
constexpr uint32_t kReleaseMask = 1u << 30;

constexpr uint32_t kStateShift = 1u << 0;
constexpr uint32_t kStateCtrl = 1u << 2;

constexpr uint32_t XK_space = 0x0020;
constexpr uint32_t XK_BackSpace = 0xff08;
constexpr uint32_t XK_Tab = 0xff09;
constexpr uint32_t XK_Return = 0xff0d;
constexpr uint32_t XK_Escape = 0xff1b;
constexpr uint32_t XK_Delete = 0xffff;
constexpr uint32_t XK_Left = 0xff51;
constexpr uint32_t XK_Up = 0xff52;
constexpr uint32_t XK_Right = 0xff53;
constexpr uint32_t XK_Down = 0xff54;

struct KeySymState {
    uint32_t sym;
    uint32_t state;
};

// 和 fcitx5_ime.cpp 同一套翻译:控制台拿到的是最终字符,字母还原成「小写基本键 +
// Shift」,可打印符号原样发,控制字符单独挑出来。
KeySymState translate_app_key(int key, const std::string &preedit) {
    switch(key) {
    case '\n': return {XK_Return, 0};
    case '\t': return {XK_Tab, 0};
    case 8: return {XK_BackSpace, 0};
    case 27: return {XK_Escape, 0};
    case 127: return {XK_Delete, 0};
    default: break;
    }
    if(key >= 'A' && key <= 'Z') {
        // uU 是 rime 的拆字/Unicode 前缀,rime 的 speller 只认小写键。
        if(key == 'U' && preedit == "u") return {(uint32_t)'U', 0};
        return {(uint32_t)(key - 'A' + 'a'), kStateShift};
    }
    if(key >= 0x20 && key <= 0x7e) return {(uint32_t)key, 0};
    if(key >= 0x01 && key <= 0x1a) return {(uint32_t)('a' + key - 1), kStateCtrl};

    switch(key) {
    case KEY_UP: return {XK_Up, 0};
    case KEY_DOWN: return {XK_Down, 0};
    case KEY_LEFT: return {XK_Left, 0};
    case KEY_RIGHT: return {XK_Right, 0};
    case KEY_SHIFT_UP: return {XK_Up, kStateShift};
    case KEY_SHIFT_DOWN: return {XK_Down, kStateShift};
    case KEY_SHIFT_LEFT: return {XK_Left, kStateShift};
    case KEY_SHIFT_RIGHT: return {XK_Right, kStateShift};
    case KEY_CTRL_ENTER: return {XK_Return, kStateCtrl};
    case KEY_CTRL_I: return {(uint32_t)'i', kStateCtrl};
    case KEY_SEARCH: return {(uint32_t)'/', kStateCtrl};
    case KEY_HELP: return {(uint32_t)'/', kStateCtrl | kStateShift};
    case KEY_REDO: return {(uint32_t)'z', kStateCtrl | kStateShift};
    default: return {0, 0};
    }
}

void rime_notification(void *, RimeSessionId, const char *type, const char *value) {
    if(type && strcmp(type, "deploy") == 0)
        fprintf(stderr, "rime: deploy %s\n", value ? value : "");
}

} // namespace

RimeIme &rime_ime() {
    static RimeIme inst;
    return inst;
}

bool RimeIme::init_api() {
    if(_api) return true;

    RimeApi *api = rime_get_api();
    if(!api) {
        fprintf(stderr, "rime: rime_get_api 返回空\n");
        return false;
    }

    const char *home = getenv("HOME");
    if(!home || !*home) home = "/root";
    const char *user_override = getenv("PJOURNAL_RIME_USER_DIR");
    const char *shared_override = getenv("PJOURNAL_RIME_SHARED_DIR");
    _user_dir = user_override && *user_override ? user_override
                                                : std::string(home) + "/.local/share/rime";
    _shared_dir = shared_override && *shared_override ? shared_override : "/usr/share/rime-data";

    std::error_code ec;
    std::filesystem::create_directories(_user_dir, ec);

    RIME_STRUCT(RimeTraits, traits);
    traits.shared_data_dir = _shared_dir.c_str();
    traits.user_data_dir = _user_dir.c_str();
    traits.distribution_name = "pjournal-lvgl";
    traits.distribution_code_name = "pjournal-lvgl";
    traits.distribution_version = "1.0";
    traits.app_name = "rime.pjournal";
    traits.min_log_level = 2;
    // "" = 只写 stderr,不落日志文件
    traits.log_dir = "";

    api->setup(&traits);
    api->initialize(&traits);
    api->set_notification_handler(&rime_notification, nullptr);
    // 异步部署:弱 CPU 上首次建 build/ 要一会儿,别把 UI 线程压在这。
    api->start_maintenance(False);

    _api = api;
    return true;
}

bool RimeIme::ensure_session() {
    if(_session) return true;
    if(!_api) return false;
    if(_api->is_maintenance_mode()) return false;

    _session = _api->create_session();
    if(!_session) return false;
    _api->set_option(_session, "ascii_mode", _english ? True : False);
    refresh();
    warm_engine();
    return true;
}

// 方案的表是第一次真正 process_key 时才装进引擎的,弱 CPU 上要一百多毫秒。
// 先空打一个字母再把组字清掉,把这段一次性开销从「用户按下的第一个键」挪到
// 会话建立的时候;没有上屏就没有用户词库写入。
void RimeIme::warm_engine() {
    if(!_session) return;
    send_key((uint32_t)'a', 0);
    _pending_commit.clear();
    _api->clear_composition(_session);
    refresh();
}

bool RimeIme::begin() {
    // 部署没完成时 begin 会反复返回 false,兜底定时器负责重试。
    if(!_timer) _timer = lv_timer_create(&RimeIme::on_timer_trampoline, 1000, nullptr);
    if(connected()) return true;
    if(!_api && !init_api()) return false;
    return ensure_session();
}

void RimeIme::on_timer_trampoline(lv_timer_t *) {
    rime_ime().pump();
}

void RimeIme::pump() {
    if(connected()) {
        if(_timer) lv_timer_set_period(_timer, 60000);
        return;
    }
    if(begin() && _timer) lv_timer_set_period(_timer, 60000);
}

void RimeIme::set_active(bool on) {
    if(_active == on) return;
    _active = on;
    if(!_session) return;
    // rime 没有 focus 概念,切走时把未上屏的编码丢掉即可。
    _api->clear_composition(_session);
    refresh();
}

bool RimeIme::send_key(uint32_t sym, uint32_t state) {
    if(!_session) return false;
    bool handled = _api->process_key(_session, (int)sym, (int)state) != 0;
    // 控制台只有按下事件;补一条抬起让靠 release 复位的 lua 守卫能正常工作。
    _api->process_key(_session, (int)sym, (int)(state | kReleaseMask));
    return handled;
}

void RimeIme::refresh() {
    if(!_session) return;

    RIME_STRUCT(RimeCommit, commit);
    if(_api->get_commit(_session, &commit)) {
        if(commit.text) _pending_commit += commit.text;
        _api->free_commit(&commit);
    }

    RIME_STRUCT(RimeContext, ctx);
    if(_api->get_context(_session, &ctx)) {
        _preedit = ctx.composition.preedit ? ctx.composition.preedit : "";
        _cands.clear();
        for(int i = 0; i < ctx.menu.num_candidates; ++i) {
            const char *t = ctx.menu.candidates ? ctx.menu.candidates[i].text : nullptr;
            _cands.emplace_back(t ? t : "");
        }
        _highlight = ctx.menu.highlighted_candidate_index;
        _page = ctx.menu.page_no + 1;
        _is_last = ctx.menu.is_last_page != 0;
        if(ctx.menu.page_size > 0) _page_size = ctx.menu.page_size;
        _api->free_context(&ctx);
    } else {
        _preedit.clear();
        _cands.clear();
        _highlight = -1;
        _page = 1;
        _is_last = true;
    }

    RIME_STRUCT(RimeStatus, status);
    if(_api->get_status(_session, &status)) {
        _schema = status.schema_id ? status.schema_id : "";
        _schema_name = status.schema_name ? status.schema_name : "";
        _fullwidth = status.is_full_shape != 0;
        // RimeStatus.is_traditional 查的是旧开关名 "traditional",雾凇用的是
        // "traditionalization",所以直接问方案里的那个开关,别信 status。
        _trad = (_api->get_option ? _api->get_option(_session, "traditionalization")
                                  : status.is_traditional) != 0;
        _english = status.is_ascii_mode != 0;
        _api->free_status(&status);
    }

    rebuild_visible();
}

void RimeIme::rebuild_visible() {
    _visible.clear();
    if(_budget <= 0 || !_width_fn) {
        _visible = _cands;
        return;
    }
    int used = 0;
    for(size_t i = 0; i < _cands.size(); ++i) {
        std::string part = " " + std::to_string((int)i + 1) + "." + _cands[i];
        int w = _width_fn(part.c_str());
        if(i > 0 && used + w > _budget) break;
        used += w;
        _visible.push_back(_cands[i]);
    }
}

void RimeIme::set_display_width(int px) {
    _budget = px;
    rebuild_visible();
}

void RimeIme::set_width_fn(WidthFn fn) {
    _width_fn = fn;
    rebuild_visible();
}

// '-' / '=' 由 rime 的 key_binder 在引擎内转成 Page_Up/Page_Down。
// 直接发 Page_Up/Page_Down 反而不行:这套方案没绑那两个键。
void RimeIme::prev_page() {
    if(_page <= 1) return;
    send_key((uint32_t)'-', 0);
    refresh();
}

void RimeIme::next_page() {
    if(_is_last) return;
    send_key((uint32_t)'=', 0);
    refresh();
}

bool RimeIme::handle_key(int key, std::string &out) {
    out.clear();
    if(!active()) return false;

    // 没组字时的退格交回编辑器,别让 rime 吃正文。
    if(key == 8 && !composing()) return false;
    if(composing()) {
        if(key == KEY_HOME) {
            prev_page();
            return true;
        }
        if(key == KEY_END) {
            next_page();
            return true;
        }
    }

    KeySymState ks = translate_app_key(key, _preedit);
    if(ks.sym == 0) return false;

    _pending_commit.clear();
    bool handled = send_key(ks.sym, ks.state);
    refresh();
    if(!_pending_commit.empty()) {
        out = _pending_commit;
        _pending_commit.clear();
    }
    return handled || !out.empty();
}

void RimeIme::toggle_fullwidth() {
    if(!_session) return;
    _api->set_option(_session, "full_shape", _fullwidth ? False : True);
    refresh();
}

void RimeIme::toggle_trad() {
    if(!_session) return;
    const Bool cur = _api->get_option ? _api->get_option(_session, "traditionalization")
                                      : (_trad ? True : False);
    _api->set_option(_session, "traditionalization", cur ? False : True);
    refresh();
}

void RimeIme::toggle_english() {
    if(!_session) return;
    _api->set_option(_session, "ascii_mode", _english ? False : True);
    refresh();
}

std::string RimeIme::schema_name() const {
    return _schema_name.empty() ? _schema : _schema_name;
}

bool RimeIme::switch_schema() {
    if(!_session) return false;

    RimeSchemaList list = {};
    if(!_api->get_schema_list(&list)) return false;
    if(list.size < 2) {
        _api->free_schema_list(&list);
        return false;
    }

    std::string cur = _schema;
    if(cur.empty()) {
        char buf[256] = {};
        if(_api->get_current_schema(_session, buf, sizeof buf)) cur = buf;
    }

    size_t next = 0;
    for(size_t i = 0; i < list.size; ++i) {
        if(list.list[i].schema_id && cur == list.list[i].schema_id) {
            next = (i + 1) % list.size;
            break;
        }
    }
    bool ok = list.list[next].schema_id &&
              _api->select_schema(_session, list.list[next].schema_id) != 0;
    _api->free_schema_list(&list);

    if(ok) {
        _api->clear_composition(_session);
        refresh();
        warm_engine();
    }
    return ok;
}

void RimeIme::cancel_composition() {
    if(!_session) return;
    _api->clear_composition(_session);
    refresh();
}

void RimeIme::flush_user_dict() {
    if(!_api || !_session) return;
    // session 销毁时 librime 会收尾用户词库。
    _api->destroy_session(_session);
    _session = 0;
}
