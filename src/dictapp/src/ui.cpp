#include "ui.h"

#include "app.h"
#include "app_ui.h"
#include "backlight.h"
#include "dict/dictionary.h"
#include "font_manager.h"
#include "key_codes.h"
#include "linux_ime.h"
#include "settings.h"
#include "theme.h"
#include "ui_dict.h"
#include "ui_edit.h"
#include "ui_entry.h"
#include "ui_kit.h"
#include "ui_library.h"
#include "ui_search.h"
#include "ui_quick.h"
#include "ui_settings.h"
#include "file_util.h"

// pjournal 的全局设置(和词典自己的 g_settings 同名,用 :: 区分)。
#include "../../../include/settings.h"

#include <cstdio>
#include <cstdlib>
#include <string>

#include <lvgl.h>

// 顶层布局:
//
// g_root 是 pjournal 当前活动屏(lv_screen_active()),g_layer 是每帧现删现建的内容
// 层 —— 所有界面 chrome 都挂在它下面,重画就是把整层丢掉重来。点击不挂控件回调,靠
// ui_kit 里那张命中表反查 —— 控件每帧都被删掉重来,回调挂在上面容易悬空。
//
// 词条正文的画布是例外:它挂在 g_root 上(见 ui_entry::render),不跟着 layer 每帧
// 重建 —— 一屏正文重画一次是几十毫秒,不能每帧来一遍。

namespace dictapp {

static lv_obj_t *g_root = nullptr;
static lv_obj_t *g_layer = nullptr;
static lv_font_t *g_ui_font = nullptr;
static int g_ui_font_size = 34;
static UiScreen g_screen = UiScreen::Search;
static bool g_active = false;
static bool g_initialized = false;

void ui_go(UiScreen screen) {
    if(screen == g_screen) return;
    g_screen = screen;
    if(screen == UiScreen::Library) ui_library::reload();
    else if(screen == UiScreen::Settings) ui_settings::reset_to_root();
    app_invalidate();
}

UiScreen ui_screen() { return g_screen; }

bool ui_is_active() { return g_active; }

lv_font_t *ui_font() { return g_ui_font; }

namespace {

// 底部提示条。到点自己消失,不用调用方去清 —— 但那个「到点」是由 ui_tick 里的
// notice_expire() 主动重画一次兑现的,光靠 draw_notice() 那边不画不够:不触发
// 重绘,那行字会一直留在 framebuffer 上。
std::string g_notice_text;
uint32_t g_notice_until = 0;

// 背光条
lv_obj_t *g_bl_osd = nullptr;
lv_obj_t *g_bl_osd_fill = nullptr;
lv_obj_t *g_bl_osd_pct = nullptr;
uint32_t g_bl_osd_until = 0;

lv_color_t col(uint32_t hex) { return lv_color_hex(hex); }

// 和 pjournal / flomo 一致的背光档位。最低 5%:背光是 raw PWM,又没有独立亮度
// 键,调到全黑就再也摸不回来了。
const int kBacklightLevels[] = {5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
constexpr int kBacklightLevelCount =
    (int)(sizeof(kBacklightLevels) / sizeof(kBacklightLevels[0]));
constexpr uint32_t kBacklightOsdMs = 1500;

int backlight_display_percent() {
    int pct = ::g_settings.backlight_percent();
    if(pct > 0) return pct;
    int cur = backlight_current_percent();
    return cur > 0 ? cur : 100;
}

int backlight_level_index() {
    int cur = backlight_display_percent();
    int best = 0;
    for(int i = 0; i < kBacklightLevelCount; ++i) {
        int a = kBacklightLevels[i] - cur, b = kBacklightLevels[best] - cur;
        if(a < 0) a = -a;
        if(b < 0) b = -b;
        if(a < b) best = i;
    }
    return best;
}

void backlight_osd_apply(int idx) {
    if(idx < 0) idx = 0;
    if(idx >= kBacklightLevelCount) idx = kBacklightLevelCount - 1;
    const int level = kBacklightLevels[idx];
    if(::g_settings.backlight_percent() == level) return;
    ::g_settings.set("backlight", std::to_string(level));
    backlight_set_percent(level);
}

}  // namespace

// ===========================================================================
// 尺寸 / 字体
// ===========================================================================

// 基准字号 27:界面上写死的像素值是照这个字号量出来的,字号一改,纵向尺寸一律
// 过这里按同比例换算。横向不缩放 —— 屏宽是定死的,宽度跟着字号变只会把排版拉乱。
static constexpr int k_ui_ref_font = 27;

int ui_px(int base) { return (base * g_ui_font_size + k_ui_ref_font / 2) / k_ui_ref_font; }

int ui_line_h() { return g_ui_font ? lv_font_get_line_height(g_ui_font) : 0; }

int ui_screen_w() { return lv_display_get_horizontal_resolution(nullptr); }
int ui_screen_h() { return lv_display_get_vertical_resolution(nullptr); }

void ui_notice(const std::string &text) {
    app_post([text] {
        g_notice_text = text;
        g_notice_until = app_now_ms() + 3000;
        app_invalidate();
    });
}

// ===========================================================================
// 背光条
// ===========================================================================

namespace {

void backlight_osd_hide() {
    g_bl_osd_until = 0;
    if(g_bl_osd) {
        lv_obj_delete(g_bl_osd);
        g_bl_osd = nullptr;
        g_bl_osd_fill = nullptr;
        g_bl_osd_pct = nullptr;
    }
}

void backlight_osd_show() {
    backlight_osd_hide();
    if(!g_layer) return;
    const int w = ui_px(280);
    const int h = ui_px(56);
    const int x = (ui_screen_w() - w) / 2;
    const int y = ui_screen_h() - h - ui_px(80);
    g_bl_osd = ui_kit::box(g_layer, x, y, w, h, col(0x000000));
    lv_obj_set_style_border_width(g_bl_osd, 2, 0);
    lv_obj_set_style_border_color(g_bl_osd, g_theme.fg, 0);
    lv_obj_set_style_radius(g_bl_osd, ui_px(8), 0);

    const int pad = ui_px(16);
    const int bar_y = y + h - ui_px(16);
    const int bar_w = w - pad * 2;
    const int pct = backlight_display_percent();
    ui_kit::box(g_layer, x + pad, bar_y, bar_w, ui_px(6), g_theme.muted);
    g_bl_osd_fill =
        ui_kit::box(g_layer, x + pad, bar_y, bar_w * pct / 100, ui_px(6), g_theme.accent);

    char buf[32];
    snprintf(buf, sizeof(buf), "背光 %d%%", pct);
    lv_obj_t *label = ui_kit::label(g_layer, buf, col(0xffffff));
    lv_obj_set_pos(label, x + pad, y + ui_px(8));
    g_bl_osd_pct = label;
}

void backlight_step(int dir) {
    int idx = backlight_level_index() + (dir > 0 ? 1 : -1);
    backlight_osd_apply(idx);
    g_bl_osd_until = app_now_ms() + kBacklightOsdMs;
    backlight_osd_show();
    app_invalidate();
}

// ===========================================================================
// 提示条
// ===========================================================================

void draw_notice() {
    if(g_notice_text.empty() || (int32_t)(g_notice_until - app_now_ms()) <= 0) return;
    const int h = ui_line_h() + ui_px(16);
    const int y = ui_screen_h() - h;
    ui_kit::box(g_layer, 0, y, ui_screen_w(), h, g_theme.fg);
    lv_obj_t *label = ui_kit::label(g_layer, g_notice_text, g_theme.bg);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y + ui_px(8));
}

// 提示条到点要重画一遍才算真的下去。
void notice_expire() {
    if(g_notice_text.empty()) return;
    if((int32_t)(g_notice_until - app_now_ms()) > 0) return;
    g_notice_text.clear();
    app_invalidate();
}

}  // namespace

// ===========================================================================
// 生命周期
// ===========================================================================

void ui_reload() {
    g_ui_font_size = g_settings.ui_font_size();
    // 界面字体和启动器共用同一个设置键,换了这边那边一起变。设置里指的那支不在
    // 了(换了台机器、字体被删)就退回自己扫出来的那支,不然界面整片空着。
    std::string path = g_settings.ui_font_file();
    if(path.empty() || !file_exists(path)) path = g_fonts.default_font_path();
    g_ui_font = g_fonts.load(path, g_ui_font_size);
    if(!g_ui_font) {
        // 一支字体都没扫到时退回 LVGL 内置那支,界面至少还能看(中文是豆腐)。
        g_ui_font = (lv_font_t *)lv_font_default();
        g_ui_font_size = 27;
    }
    // 界面字号变了,词条屏标题栏的高度(按 ui_line_h() 算)也跟着变,画布的缓冲区
    // 得按新视口重建。
    ui_entry::refresh_geometry();
}

void ui_init() {
    if(g_initialized) return;
    g_fonts.scan_defaults();
    theme_reload();
    ui_reload();

    ui_library::reload();
    ui_search::init();
    ui_edit::init();

    // 开机就用上次选的那部(ui_library::reload 已经按 last_dict 落好光标)。没有
    // 词典就直接停在词典屏 —— 那一屏写着「词典要放哪儿」,比停在搜索屏更说明问题。
    const dict::Dictionary *d = ui_library::current();
    if(d != nullptr && d->ok()) {
        ui_entry::open_dict(*d);
        g_screen = UiScreen::Search;
    } else {
        g_screen = UiScreen::Library;
    }
    g_initialized = true;
}

void ui_render() {
    if(!g_active || !g_root) return;

    // 画布先挂(它要排在 layer 底下),并且只在词条屏露出来。
    ui_entry::set_visible(g_screen == UiScreen::Entry);
    ui_entry::render(g_root);

    // 内容层整层重来。背光条是挂在 layer 上的,跟着一起没,句柄得在这里统一置空。
    if(g_layer) lv_obj_delete(g_layer);
    g_bl_osd = nullptr;
    g_bl_osd_fill = nullptr;
    g_bl_osd_pct = nullptr;

    g_layer = lv_obj_create(g_root);
    lv_obj_remove_style_all(g_layer);
    lv_obj_set_pos(g_layer, 0, 0);
    lv_obj_set_size(g_layer, ui_screen_w(), ui_screen_h());
    lv_obj_clear_flag(g_layer, LV_OBJ_FLAG_SCROLLABLE);
    ui_kit::begin(g_layer, g_ui_font);

    switch(g_screen) {
    case UiScreen::Search: ui_search::draw(g_layer); break;
    case UiScreen::Entry: ui_entry::draw(g_layer); break;
    case UiScreen::Library: ui_library::draw(g_layer); break;
    case UiScreen::Settings: ui_settings::draw(g_layer); break;
    }

    if(g_bl_osd_until && (int32_t)(g_bl_osd_until - app_now_ms()) > 0)
        backlight_osd_show();
    else
        g_bl_osd_until = 0;

    // 内联编辑器压在所有界面之上,但压在提示条之下 —— 提示条是「给回执」的,
    // 不该被编辑器盖住。
    ui_edit::draw(g_layer);

    draw_notice();
}

void ui_tick() {
    if(g_bl_osd_until && (int32_t)(g_bl_osd_until - app_now_ms()) <= 0) {
        if(g_bl_osd) {
            lv_obj_delete(g_bl_osd);
            g_bl_osd = nullptr;
            g_bl_osd_fill = nullptr;
            g_bl_osd_pct = nullptr;
        }
        g_bl_osd_until = 0;
        app_invalidate();
    }
    notice_expire();
    ui_entry::ensure_viewport();
    ui_search::tick();
}

void ui_shutdown() { ui_dict::shutdown(); }

// ===========================================================================
// 输入
// ===========================================================================

void ui_handle_key(int key) {
    if(!g_active) return;
    if(key == KEY_BACKLIGHT_UP || key == KEY_BACKLIGHT_DOWN) {
        backlight_step(key == KEY_BACKLIGHT_UP ? 1 : -1);
        return;
    }
    // 背光浮层是非模态的:任意键先把它收掉,再照常处理;Esc 只收浮层不往下走。
    if(g_bl_osd_until) {
        backlight_osd_hide();
        app_invalidate();
        if(key == 27) return;
    }
    // Ctrl+Shift 轻点:只有 fcitx5 后端认(切 rime 方案)。
    if(key == KEY_IM_SWITCH) {
        if(g_linux_ime.switch_schema()) app_invalidate();
        return;
    }
    if(g_linux_ime.active()) {
        if(key == KEY_FULLWIDTH_TOGGLE) {
            g_linux_ime.toggle_fullwidth();
            app_invalidate();
            return;
        }
        if(key == KEY_TRAD_TOGGLE) {
            g_linux_ime.toggle_trad();
            app_invalidate();
            return;
        }
        if(key == KEY_LSHIFT_TAP) {
            g_linux_ime.toggle_english();
            app_invalidate();
            return;
        }
    }

    // 内联编辑器是模态的:开着的时候键都归它,连没认出来的也吃掉 —— 漏下去就会
    // 顺手切屏或者把列表选中项挪走。
    if(ui_edit::active()) {
        ui_edit::key(key);
        app_invalidate();
        return;
    }

    // Esc(设备上那个返回键就是它)一律往上一层退:词条屏回搜索,词典/设置回搜索;
    // 搜索屏已经是最外面了,再退就是回 pjournal 主界面。装载中不拦 —— 卡住时总得
    // 能出去。
    if(key == 27) {
        if(g_screen == UiScreen::Search) {
            ::app_ui_return_to_main();
            return;
        }
        ui_go(UiScreen::Search);
        return;
    }

    // F10(和终端的菜单键同一个)在三个 tab 屏之间顺次转。词条屏不占 tab 位,
    // 按它等于从搜索屏出发。
    if(key == KEY_FILE_BASE) {
        switch(g_screen) {
        case UiScreen::Search:
        case UiScreen::Entry: ui_go(UiScreen::Library); break;
        case UiScreen::Library: ui_go(UiScreen::Settings); break;
        case UiScreen::Settings: ui_go(UiScreen::Search); break;
        }
        return;
    }

    bool handled = false;
    switch(g_screen) {
    case UiScreen::Search: handled = ui_search::key(key); break;
    case UiScreen::Entry: handled = ui_entry::key(key); break;
    case UiScreen::Library: handled = ui_library::key(key); break;
    case UiScreen::Settings: handled = ui_settings::key(key); break;
    }
    if(handled) {
        app_invalidate();
        return;
    }

    // 1/2/3 直跳那三个 tab。放屏处理之后、且组字时不拦 —— 搜索屏的输入和
    // 输入法数字选候选都要先用这几个键。
    if(!g_linux_ime.composing() && key >= '1' && key <= '3') {
        static const UiScreen tabs[] = {UiScreen::Search, UiScreen::Library,
                                        UiScreen::Settings};
        ui_go(tabs[key - '1']);
        return;
    }
}

void ui_handle_tap(int x, int y) {
    if(!g_active) return;
    if(g_bl_osd_until) {
        backlight_osd_hide();
        app_invalidate();
    }
    if(ui_kit::dispatch(x, y)) app_invalidate();
}

void ui_handle_drag(int dy) {
    if(!g_active) return;
    if(ui_edit::active()) return;
    if(g_bl_osd_until) {
        backlight_osd_hide();
        app_invalidate();
    }
    switch(g_screen) {
    case UiScreen::Search: ui_search::drag(dy); break;
    case UiScreen::Entry: ui_entry::drag(dy); break;
    case UiScreen::Library: ui_library::drag(dy); break;
    case UiScreen::Settings: break;  // 设置屏只有三行,滚不动
    }
    app_invalidate();
}

bool ui_handle_long_press(int x, int y) {
    (void)x;
    (void)y;
    return false;
}

void ui_handle_select_move(int x, int y) {
    (void)x;
    (void)y;
}

void ui_handle_select_end() {}

// ===========================================================================
// pjournal 宿主接口(include/dict_screen.h)
// ===========================================================================

void create() {
    g_active = true;
    g_settings.begin();
    // pjournal 可能在同一个进程里改过共享主题/字体,每次进来重新读一遍。
    invalidate_shared_cache();
    theme_reload();

    g_root = lv_screen_active();
    if(g_root) {
        lv_obj_clean(g_root);
        lv_obj_remove_style_all(g_root);
        lv_obj_set_style_bg_color(g_root, g_theme.bg, 0);
        lv_obj_set_style_bg_opa(g_root, LV_OPA_COVER, 0);
        lv_obj_clear_flag(g_root, LV_OBJ_FLAG_SCROLLABLE);
    }
    g_layer = nullptr;
    g_bl_osd = nullptr;
    g_bl_osd_fill = nullptr;
    g_bl_osd_pct = nullptr;
    g_bl_osd_until = 0;

    ui_init();
    if(g_initialized && g_root) {
        ui_reload();
        ui_entry::ensure_viewport();
    }

    g_linux_ime.set_active(true);
    app_invalidate();
}

void render() {
    if(!g_active) return;
    ui_render();
}

void handle_key(int key) {
    if(!g_active) return;
    ui_handle_key(key);
}

void tick() {
    if(!g_active) {
        app_drain();
        ui_quick::tick();
        return;
    }
    ui_tick();
    app_tick();
}

void leave() {
    if(!g_active) return;
    g_active = false;
    if(ui_edit::active()) ui_edit::close();
    if(g_linux_ime.composing()) g_linux_ime.cancel_composition();
    g_linux_ime.set_active(false);
    ui_entry::release_canvas();
    if(lv_obj_t *scr = lv_screen_active()) lv_obj_clean(scr);
    g_root = nullptr;
    g_layer = nullptr;
    g_bl_osd = nullptr;
    g_bl_osd_fill = nullptr;
    g_bl_osd_pct = nullptr;
    g_bl_osd_until = 0;
    g_notice_text.clear();
    g_notice_until = 0;
}

void shutdown() { ui_shutdown(); }

void insert_utf8(const std::string &text) {
    if(!g_active || text.empty()) return;
    if(ui_edit::active()) {
        ui_edit::insert_text(text);
        app_invalidate();
        return;
    }
    if(g_screen == UiScreen::Search) {
        ui_search::insert_text(text);
        app_invalidate();
    }
}

bool paste_text(const std::string &text) {
    if(!g_active || text.empty()) return false;
    if(ui_edit::active()) {
        ui_edit::insert_text(text);
        app_invalidate();
        return true;
    }
    if(g_screen == UiScreen::Search) {
        ui_search::insert_text(text);
        app_invalidate();
        return true;
    }
    return false;
}

}  // namespace dictapp
