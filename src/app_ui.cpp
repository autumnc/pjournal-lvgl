#include "app_ui.h"

#include "backlight.h"
#include "clip_history.h"
#include "clip_web.h"
#include "dict_screen.h"
#include "file_manager_server.h"
#include "flomo_http.h"
#include "flomo_screen.h"
#include "font_manager.h"
#include "hash_utils.h"
#include "journal_storage.h"
#include "journal_template.h"
#include "key_codes.h"
#include "linux_ime.h"
#include "markdown.h"
#include "outline_model.h"
#include "process_utils.h"
#include "safe_file.h"
#include "settings.h"
#include "terminal_screen.h"
#include "text_utils.h"
#include "update_check.h"
#include "vertical_layout.h"
#include "webdav_sync.h"
#include "weather_client.h"
#include "wifi_manager.h"

#include "IME.h"
#include "builtin_prompts.h"
#include "json_utils.h"
#include "json_parser.h"

#include <lvgl.h>
#include <src/misc/lv_text.h>
#include <src/misc/lv_text_private.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <dirent.h>
#include <fcntl.h>
#include <functional>
#include <linux/fb.h>
#include <map>
#include <memory>
#include <mutex>
#include <net/if.h>
#include <set>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <sys/wait.h>
#include <vector>

enum class Screen {
    Main,
    Editor,
    Browser,
    Viewer,
    History,
    Gtd,
    Outline,
    Flomo,
    DictApp,
    Terminal,
    Sync,
    SettingText,
    Settings,
    SoftwareUpdate,
    Wifi,
    Inspiration,
    Dict,
    FileMgr,
    Help,
    AiChat,
};

#ifndef PJOURNAL_VERSION
#define PJOURNAL_VERSION "1.5.5"
#endif
#ifndef PJOURNAL_DICT_VERSION
#define PJOURNAL_DICT_VERSION PJOURNAL_VERSION
#endif

// 程序自己的真实路径要在第一次替换前记下来:更新时先 rename 旧程序再放进新的,
// 之后 /proc/self/exe 会变成 "… (deleted)",再照着 exec 就起不来了。
static std::string g_exe_path;
const std::string &app_ui_exe_path() {
    if(g_exe_path.empty()) {
        char buf[4096] = {};
        const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if(n > 0) g_exe_path.assign(buf, (size_t)n);
    }
    return g_exe_path;
}

struct Theme {
    lv_color_t bg;
    lv_color_t fg;
    lv_color_t muted;
    lv_color_t accent;     // 光标、选区高亮
    lv_color_t heading;    // markdown 标题(1-2 级)
    lv_color_t heading2;   // markdown 标题(3-4 级)
    lv_color_t heading3;   // markdown 标题(5-6 级)
    lv_color_t code_bg;    // 行内代码底色
    lv_color_t code_fg;    // 行内代码文字
    lv_color_t link;       // 链接
    lv_color_t quote;      // 引用块
    lv_color_t marker;     // 列表/序号前缀
    lv_color_t deco;       // 着重号、波浪线、上下标装饰
};

// 主题表。bg/fg 是底色与正文,muted 是次要文字(行号、提示、被压暗的行),
// accent 是光标与选区;其后是 markdown 排版用的配色,都按主题配好、换主题一起变。
//
// id 会被写进设置文件,已经发布出去的 dark/light 不能改名;认不出的 id 一律退回
// 黑底白字,免得用户存了个已删主题后界面没配色。
struct ThemeDef {
    const char *id;
    const char *label;
    uint32_t bg, fg, muted, accent, heading;
    uint32_t heading2, heading3, code_bg, code_fg, link, quote, marker, deco;
};

static const ThemeDef k_themes[] = {
    {"dark", "黑底白字", 0x000000, 0xffffff, 0xaaaaaa, 0xffffff, 0x7fb4ff,
     0x8be9fd, 0xbd93f9, 0xe6c07b, 0x000000, 0x58a6ff, 0x9aa7b8, 0xf5a97f, 0xff79c6},
    {"light", "白底黑字", 0xffffff, 0x000000, 0x555555, 0x111111, 0x1f4e79,
     0x00695c, 0x6a1b9a, 0x455a64, 0xffffff, 0x1565c0, 0x5f6368, 0xb45309, 0xc2185b},
    {"sepia", "纸质 Sepia", 0xf4ecd8, 0x4a3f35, 0x9c8b70, 0x8a6b3f, 0x6b4a24,
     0x8a4b2a, 0x4f6b52, 0xd9c7a0, 0x3a2f25, 0x2f6b8a, 0x857154, 0xb0652a, 0xb03a48},
    {"solarized_dark", "Solarized 暗", 0x002b36, 0x839496, 0x586e75, 0x268bd2, 0x2aa198,
     0x6c71c4, 0xb58900, 0xb58900, 0x002b36, 0x268bd2, 0x93a1a1, 0xcb4b16, 0xd33682},
    {"solarized_light", "Solarized 亮", 0xfdf6e3, 0x657b83, 0x93a1a1, 0x268bd2, 0x268bd2,
     0x2aa198, 0x6c71c4, 0xd9d1b8, 0x3f4f55, 0x268bd2, 0x6c858a, 0xcb4b16, 0xd33682},
    {"gruvbox_dark", "Gruvbox 暗", 0x282828, 0xebdbb2, 0x928374, 0xfe8019, 0x83a598,
     0xd3869b, 0xfabd2f, 0xfabd2f, 0x282828, 0x7daea3, 0xa89984, 0xfe8019, 0xfb4934},
    {"gruvbox_light", "Gruvbox 亮", 0xfbf1c7, 0x3c3836, 0x928374, 0xaf3a03, 0x076678,
     0x427b58, 0x8f3f71, 0xd8cc9e, 0x3c3836, 0x076678, 0x7c6f64, 0xaf3a03, 0x9d0006},
    {"nord", "Nord", 0x2e3440, 0xd8dee9, 0x6c7a96, 0x88c0d0, 0x81a1c1,
     0xb48ead, 0xa3be8c, 0xebcb8b, 0x2e3440, 0x88c0d0, 0x8f9ab0, 0xd08770, 0xbf616a},
    {"dracula", "Dracula", 0x282a36, 0xf8f8f2, 0x6272a4, 0xbd93f9, 0xff79c6,
     0x8be9fd, 0x50fa7b, 0xf1fa8c, 0x282a36, 0x8be9fd, 0x9aa5ce, 0xffb86c, 0xff5555},
    {"monokai", "Monokai", 0x272822, 0xf8f8f2, 0x75715e, 0xf92672, 0xa6e22e,
     0x66d9ef, 0xfd971f, 0x3e3d32, 0xf8f8f2, 0x66d9ef, 0xae81ff, 0xfd971f, 0xf92672},
    {"onedark", "One Dark", 0x282c34, 0xabb2bf, 0x6c7380, 0x61afef, 0x61afef,
     0xc678dd, 0xe5c07b, 0x353b45, 0xd7dae0, 0x56b6c2, 0x8b929f, 0xe5c07b, 0xe06c75},
    {"dark_plus", "Dark+", 0x1e1e1e, 0xd4d4d4, 0x858585, 0x569cd6, 0x569cd6,
     0x4ec9b0, 0xdcdcaa, 0x2d2d2d, 0xd4d4d4, 0x4fc1ff, 0x9a9a9a, 0xce9178, 0xc586c0},
    {"tokyo_night", "Tokyo Night", 0x1a1b26, 0xc0caf5, 0x6c7396, 0x7aa2f7, 0x7aa2f7,
     0xbb9af7, 0x7dcfff, 0x292e42, 0xc0caf5, 0x2ac3de, 0x9aa5ce, 0xff9e64, 0xf7768e},
    {"nightfox", "Nightfox", 0x192330, 0xcdcecf, 0x738091, 0x719cd6, 0x86abdc,
     0x9d79d6, 0xdbc074, 0x29394f, 0xcdcecf, 0x719cd6, 0xaeafb0, 0xf4a261, 0xd67ad2},
    {"dayfox", "Dayfox", 0xf6f2ee, 0x3d2b5a, 0x837a72, 0x2848a9, 0x4863b6,
     0x6e33ce, 0xac5402, 0xd3c7bb, 0x3d2b5a, 0x2848a9, 0x643f61, 0x955f61, 0xa440b5},
    {"dawnfox", "Dawnfox", 0xfaf4ed, 0x575279, 0x9893a5, 0x286983, 0x2d81a3,
     0x907aa9, 0xea9d34, 0xebdfe4, 0x575279, 0x286983, 0x625c87, 0xd7827e, 0xd685af},
    {"duskfox", "Duskfox", 0x232136, 0xe0def4, 0x817c9c, 0x569fba, 0x65b1cd,
     0xc4a7e7, 0xf6c177, 0x373354, 0xe0def4, 0x569fba, 0xcdcbe0, 0xea9a97, 0xeb98c3},
    {"nordfox", "Nordfox", 0x2e3440, 0xcdcecf, 0x60728a, 0x81a1c1, 0x8cafd2,
     0xb48ead, 0xebcb8b, 0x444c5e, 0xcdcecf, 0x81a1c1, 0xabb1bb, 0xc9826b, 0xbf88bc},
    {"terafox", "Terafox", 0x152528, 0xe6eaea, 0x6d7f8b, 0x5a93aa, 0x73a3b7,
     0xad5c7c, 0xfda47f, 0x254147, 0xe6eaea, 0x5a93aa, 0xcbd9d8, 0xff8349, 0xcb7985},
    {"carbonfox", "Carbonfox", 0x161616, 0xf2f4f8, 0x6e6f70, 0x78a9ff, 0x8cb6ff,
     0xbe95ff, 0x08bdba, 0x343434, 0xf2f4f8, 0x78a9ff, 0xb8b9bc, 0x3ddbd9, 0xff7eb6},
};

static const ThemeDef *theme_def(const std::string &id) {
    for(const ThemeDef &t : k_themes)
        if(id == t.id) return &t;
    return &k_themes[0];
}

struct Action {
    char key;
    const char *title;
    const char *symbol;
    Screen screen;
};

static const Action k_actions[] = {
    {'p', "提示写作", "\xF3\xB0\x8C\xB5", Screen::Editor},      // U+F0335 灯泡
    {'f', "自由写作", LV_SYMBOL_KEYBOARD, Screen::Editor},
    {'m', "模板日记", "\xF3\xB0\xA0\xAE", Screen::Editor},      // U+F082E 笔记本
    {'v', "查看过往日记", "\xEF\x80\xAD", Screen::Browser},      // U+F02D 书
    {'w', "同步WebDAV", LV_SYMBOL_UPLOAD, Screen::Sync},
    {'t', "写作计划", "\xEE\x9A\x9C", Screen::Gtd},             // U+E69C 勾选框
    {'o', "大纲写作", "\xF3\xB0\x88\x9A", Screen::Outline},      // U+F021A 便签
    {'a', "ai对话", "\xF3\xB1\xAB\xB4", Screen::AiChat},    // U+F1AF4
    {'n', "浮墨笔记", "\xF3\xB1\xAB\xB1", Screen::Flomo},   // U+F1AF1
    {'d', "词典", "\xF3\xB0\xBA\x84", Screen::DictApp},    // U+F0E84
    {'c', "终端", "\xEE\x9E\x95", Screen::Terminal},        // U+E795
    {'s', "设置", LV_SYMBOL_SETTINGS, Screen::Settings},
    {'?', "使用说明", "\xF3\xB0\x9E\x8B", Screen::Help},      // U+F078B
};

static Theme g_theme;
static lv_style_t g_style;
static lv_obj_t *g_root = nullptr;
static lv_obj_t *g_status = nullptr;
static lv_obj_t *g_status_right = nullptr;  // 状态栏右侧靠右对齐的那半
// 输入线程(eveb 那条路)会读它判断「现在是不是主页」,主线程天天在写,用原子量。
static std::atomic<Screen> g_screen{Screen::Main};
static Screen g_prev_screen = Screen::Main;
// 进设置界面之前是哪个界面。设置下面挂着一串子界面(文本编辑框、WiFi、词库、文件管理),
// 它们退回设置时也走 goto_screen(Settings),不能用 g_prev_screen 记,否则会被顶成那个
// 子界面。设置里改完东西按 Esc 要回到这里。
static Screen g_settings_return = Screen::Main;
static int g_main_sel = 0;
// 主菜单图标放不下一屏时,第一个可见项的索引(横向滚动窗口)。g_main_sel 是
// main_action_indices() 里的下标,不是 k_actions 的下标。
static int g_main_top = 0;
static int g_history_sel = 0;
static int g_history_scroll = 0;
static int g_history_preview_scroll = 0;
enum class GtdMode {
    List,
    Add,
    Detail,
    EditField,
    Filter,
    Rename,
    Confirm,
    AddProject,
    RenameProject,
    Picker,
    Calendar,
    Help,
    Note,
    ContextMgr,
    TagMgr,
    AddContext,
    AddTag,
    RenameContext,
    RenameTag,
    Summary,
    Archive,
};

enum class GtdConfirm { None, Task, Tasks, Project, Context, Tag, ArchiveMonth };

// GTD 的全部界面状态。数据本身放在 data(与 ESP32 的 gtd.json 同构)。
struct GtdState {
    int view = 0;
    int sel = 0;
    int scroll = 0;
    GtdMode mode = GtdMode::List;
    GtdMode helpPrev = GtdMode::List;
    GtdMode summaryPrev = GtdMode::List;
    GtdConfirm confirm = GtdConfirm::None;
    GtdMode confirmReturn = GtdMode::List;
    JsonValue data;
    std::vector<int> filtered;    // 可见任务的 tasks 数组下标(按显示顺序)
    std::vector<int> depth;       // 与 filtered 平行:树深
    std::vector<int> visPos;      // 与 filtered 平行:在 treeOrder 中的位置
    std::vector<int> treeOrder;   // 完整树的任务下标
    std::vector<int> treeDepth;   // 完整树的深度
    std::set<int> folded;         // 折叠的 treeOrder 位置
    int detailIdx = -1;           // tasks 数组下标
    int detailField = 0;
    int insertAfter = -1;
    std::string pendingParent;
    std::string pendingProject;
    std::string filterText;
    std::string filterContext;
    std::vector<std::string> filterTags;
    std::set<std::string> multiSel;  // 选中的任务 id
    int multiAnchor = -1;
    std::vector<std::string> projectList;
    int projectDrill = -1;
    std::vector<std::pair<std::string, std::string>> pickerOpts;  // value, 显示文本
    int pickerSel = 0;
    int pickerScroll = 0;
    int pickerField = -1;
    std::set<int> pickerToggled;
    int calYear = 2026;
    int calMonth = 1;
    int calSelDay = 1;
    std::vector<std::string> contextList;
    std::vector<std::string> tagList;
    int ctxSel = 0;
    int tagSel = 0;
    int helpScroll = 0;
    int summaryScroll = 0;
    std::vector<std::string> archiveMonths;
    std::vector<int> archiveCounts;
    int archiveSel = 0;
    bool archiveBrowsing = false;
    std::string archiveViewMonth;
    std::vector<JsonValue> archiveTasks;
    int archiveViewSel = 0;
    std::string renameTarget;  // 被重命名的 context/tag/project
    std::string confirmTitle;
    std::string confirmAction;
    lv_obj_t *input = nullptr;  // 文本输入模式共用的 textarea
    std::string notice;         // 一次性状态提示
};
static GtdState g_gtd;
static int g_settings_sel = 0;
static int g_settings_scroll = 0;
static int g_wifi_sel = 0;
static int g_wifi_saved_sel = 0;
static std::vector<JournalEntry> g_entries;

// 过往日记的筛选/搜索状态。列表先读进 g_entries,view 是当前可见项的下标
// (按日期筛选和搜索词过滤之后),选中项、查看/编辑/删除都按 view 取。
struct BrowserState {
    int sel = 0;
    int scroll = 0;
    std::vector<int> view;
    std::string filterDate;   // 空 = 不按日期筛选
    bool calOpen = false;
    int calYear = 1970;
    int calMonth = 1;
    int calDay = 1;
    bool searchOpen = false;
    std::string query;
    bool rescanAfterReload = false;
    // Enter 触发的全文结果:用条目数/首尾文件名/内容修订号校验是否仍有效
    bool fullTextActive = false;
    std::vector<int> fullTextIdx;
    std::string fullTextQuery;
    std::string fullTextDate;
    size_t fullTextEntryCount = 0;
    std::string fullTextFirstFile;
    std::string fullTextLastFile;
    uint32_t fullTextRevision = 0;
    // 增量扫描:每个空闲节拍处理一小批,扫描期间界面和按键仍可用
    bool scanActive = false;
    int scanNext = 0;
    int scanTotal = 0;
    int scanDone = 0;
    uint32_t scanNextTick = 0;
    std::string scanQuery;
    std::string scanQueryLower;
    std::string scanDate;
    uint32_t scanRevision = 0;
};
static BrowserState g_browser;
// 过往日记列表只在进入该屏/删除后重读。以前每次按键渲染都全量读盘,翻列表会一顿一顿的。
static bool g_browser_needs_reload = true;
// 删除日记不可恢复(d 键很容易误碰),先弹框确认
static bool g_browser_confirm_delete = false;
static std::vector<JournalHistoryVersion> g_history_versions;
static std::vector<WifiNetwork> g_wifi_entries;
static std::vector<WifiSavedNetwork> g_wifi_saved_entries;
static std::string g_view_file;
static std::string g_history_file;
static std::string g_edit_file;
static std::string g_file_edit_path;
static std::string g_prompt;
static int g_quick_slot = -1;
static std::string g_clipboard;
static bool g_clipboard_linewise = false;

// 模板日记会话:进入后正文来自 ~/Templates,Alt+W 取天气填 {{weather}}。
static bool g_template_journal = false;
static std::string g_template_content;
static uint32_t g_template_gen = 0;
static bool g_template_auto_weather_pending = false;

// 天气后台请求:单飞行任务 + 代际号,结果回主线程再应用。
static std::atomic<bool> g_weather_busy{false};
static std::atomic<bool> g_weather_ready{false};
static std::mutex g_weather_mutex;
static WeatherResult g_weather_result;
static uint32_t g_weather_gen = 0;
static bool g_weather_auto = false;

// 离开模板日记会话:清上下文并把代际号推进,让还在飞的天气结果作废。
static void clear_template_session() {
    g_template_journal = false;
    g_template_content.clear();
    g_template_auto_weather_pending = false;
    ++g_template_gen;
}

// ── 过往日记:筛选/搜索 ──────────────────────────────────────────────
static constexpr size_t kBrowserMaxSearchBytes = 128;
static constexpr int kBrowserFullTextBatch = 16;

static std::string ascii_lower_copy(const std::string &s) {
    std::string out = s;
    for(char &c : out)
        if(c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
    return out;
}

// ASCII 大小写不敏感的子串匹配;中文按字节精确匹配。
static bool browser_text_contains(const std::string &hay, const std::string &needle_lower) {
    const size_t n = needle_lower.size();
    if(n == 0) return true;
    if(hay.size() < n) return false;
    for(size_t i = 0; i + n <= hay.size(); ++i) {
        size_t j = 0;
        while(j < n) {
            char c = hay[i + j];
            if(c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
            if(c != needle_lower[j]) break;
            ++j;
        }
        if(j == n) return true;
    }
    return false;
}

// 实时过滤只匹配日期/标题/首行预览(不读文件)
static bool browser_entry_matches_query(const JournalEntry &e, const std::string &q_lower) {
    return browser_text_contains(e.date, q_lower) ||
           browser_text_contains(e.title, q_lower) ||
           browser_text_contains(e.preview, q_lower);
}

// 删除最后一个 UTF-8 码点(避免退格截断多字节汉字)
static void browser_pop_utf8(std::string &s) {
    if(s.empty()) return;
    size_t i = s.size() - 1;
    while(i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) --i;
    s.erase(i);
}

static void browser_invalidate_full_text() {
    g_browser.fullTextActive = false;
    g_browser.fullTextIdx.clear();
    g_browser.fullTextQuery.clear();
    g_browser.fullTextDate.clear();
    g_browser.fullTextEntryCount = 0;
    g_browser.fullTextFirstFile.clear();
    g_browser.fullTextLastFile.clear();
    g_browser.fullTextRevision = 0;
}

// 中止增量扫描。已完成的全文结果(fullTextActive)不动:调用方重读列表后
// 仍可凭指纹复用;扫描期攒的半截下标在 rebuild_view 里会被指纹判废清掉。
static void browser_cancel_scan() {
    g_browser.scanActive = false;
    g_browser.scanNext = 0;
    g_browser.scanTotal = 0;
    g_browser.scanDone = 0;
    g_browser.scanNextTick = 0;
    g_browser.scanQuery.clear();
    g_browser.scanQueryLower.clear();
    g_browser.scanDate.clear();
    g_browser.scanRevision = 0;
}

static void browser_rebuild_view();
static void browser_step_full_text_scan();

// Enter 触发:开始逐篇分块搜索正文。扫描不一次跑完,而是由主循环的空闲节拍
// 分批推进,期间任何按键都会中止扫描,避免长列表把界面堵死。
static void browser_start_full_text_scan() {
    browser_cancel_scan();
    browser_invalidate_full_text();
    if(g_browser.query.empty()) {
        browser_rebuild_view();
        return;
    }
    g_browser.scanQuery = g_browser.query;
    g_browser.scanQueryLower = ascii_lower_copy(g_browser.query);
    g_browser.scanDate = g_browser.filterDate;
    // 记录扫描起点的修订号:扫描期间正文若有改动,结果直接作废
    g_browser.scanRevision = g_journal.content_revision();
    for(const auto &e : g_entries)
        if(g_browser.scanDate.empty() || e.date == g_browser.scanDate) ++g_browser.scanTotal;
    g_browser.scanNext = 0;
    g_browser.scanDone = 0;
    g_browser.scanNextTick = 0;
    g_browser.sel = g_browser.scroll = 0;
    g_browser.scanActive = true;
    browser_step_full_text_scan();  // 先跑一批:短列表当场出结果
}

static void browser_step_full_text_scan() {
    if(!g_browser.scanActive) return;
    const auto &entries = g_entries;

    uint32_t started = lv_tick_get();
    int processed = 0;
    while(g_browser.scanNext < (int)entries.size() && processed < kBrowserFullTextBatch) {
        int i = g_browser.scanNext++;
        const auto &e = entries[i];
        if(!g_browser.scanDate.empty() && e.date != g_browser.scanDate) continue;
        ++processed;
        ++g_browser.scanDone;

        bool matched = browser_entry_matches_query(e, g_browser.scanQueryLower);
        if(!matched) matched = g_journal.search_entry_content(e.filename, g_browser.scanQueryLower);
        if(matched) g_browser.fullTextIdx.push_back(i);
        // 单个节拍别占太久:长文件按块读,一批 16 篇已经够快
        if(processed > 1 && (uint32_t)(lv_tick_get() - started) > 25) break;
    }
    if(g_browser.scanNext < (int)entries.size()) return;

    // 扫描完成:固定结果与指纹,条目列表未变时后续直接复用
    g_browser.scanActive = false;
    g_browser.fullTextActive = true;
    g_browser.fullTextQuery = g_browser.scanQuery;
    g_browser.fullTextDate = g_browser.scanDate;
    g_browser.fullTextEntryCount = entries.size();
    g_browser.fullTextRevision = g_browser.scanRevision;
    if(!entries.empty()) {
        g_browser.fullTextFirstFile = entries.front().filename;
        g_browser.fullTextLastFile = entries.back().filename;
    }
    g_browser.scanQuery.clear();
    g_browser.scanQueryLower.clear();
    g_browser.scanDate.clear();
    g_browser.sel = g_browser.scroll = 0;
    browser_rebuild_view();
}

// 按日期筛选与搜索词重建可见列表;不重复读盘。
static void browser_rebuild_view() {
    g_browser.view.clear();
    const auto &entries = g_entries;
    std::string q = ascii_lower_copy(g_browser.query);
    // 全文结果只在条目列表未变化时沿用,避免外部增删/改写后下标或正文错位
    bool use_full = g_browser.fullTextActive &&
                    g_browser.fullTextQuery == g_browser.query &&
                    g_browser.fullTextDate == g_browser.filterDate &&
                    g_browser.fullTextEntryCount == entries.size() &&
                    g_browser.fullTextRevision == g_journal.content_revision() &&
                    (entries.empty() ||
                     (g_browser.fullTextFirstFile == entries.front().filename &&
                      g_browser.fullTextLastFile == entries.back().filename));
    // 结果已过期就退回首行/标题实时过滤,并释放可能很大的下标表
    if(!use_full) {
        g_browser.fullTextActive = false;
        std::vector<int>().swap(g_browser.fullTextIdx);
    }
    for(int i = 0; i < (int)entries.size(); ++i) {
        if(!g_browser.filterDate.empty() && entries[i].date != g_browser.filterDate) continue;
        if(use_full) {
            if(!std::binary_search(g_browser.fullTextIdx.begin(), g_browser.fullTextIdx.end(), i))
                continue;
        } else if(!q.empty() && !browser_entry_matches_query(entries[i], q)) {
            continue;
        }
        g_browser.view.push_back(i);
    }
    if(g_browser.sel >= (int)g_browser.view.size()) g_browser.sel = (int)g_browser.view.size() - 1;
    if(g_browser.sel < 0) g_browser.sel = 0;
    if(g_browser.scroll > g_browser.sel) g_browser.scroll = g_browser.sel;
}

static const JournalEntry *browser_selected_entry() {
    if(g_browser.sel < 0 || g_browser.sel >= (int)g_browser.view.size()) return nullptr;
    int idx = g_browser.view[g_browser.sel];
    if(idx < 0 || idx >= (int)g_entries.size()) return nullptr;
    return &g_entries[idx];
}

static bool browser_has_entry_date(const std::string &date) {
    for(const auto &e : g_entries)
        if(e.date == date) return true;
    return false;
}

static void browser_refresh_cache() {
    g_entries = g_journal.list_entries();
    browser_rebuild_view();
}

// 所有「复制」统一走这里:更新当前剪贴板,同时记账到剪贴板历史。
// record=false 用于从历史里选一条粘贴(那次不算新的复制,不重排历史)。
static void clipboard_set(const std::string &text, bool linewise = false, bool record = true) {
    g_clipboard = text;
    g_clipboard_linewise = linewise;
    if(record) cliphist_record(text, linewise);
}
static std::vector<std::string> g_undo_stack;
static std::vector<std::string> g_redo_stack;
static std::string g_recovery_meta;
static size_t g_last_recovery_hash = 0;
static uint32_t g_next_recovery_ms = 0;
static bool g_recovery_checked = false;
static lv_obj_t *g_editor = nullptr;
static lv_obj_t *g_prompt_label = nullptr;  // 横排编辑区顶部的提示文字
static lv_obj_t *g_file_panel = nullptr;
static lv_obj_t *g_setting_text = nullptr;
static lv_obj_t *g_wifi_password = nullptr;
static lv_obj_t *g_inspiration_text = nullptr;
static lv_obj_t *g_ime_bar = nullptr;    // 候选框本体(容器)
static lv_obj_t *g_ime_mode = nullptr;   // 编码行前的模式前缀([联]/[两]/[删])
static lv_obj_t *g_ime_head = nullptr;   // 编码行
static lv_obj_t *g_ime_rule = nullptr;   // 编码行与候选行之间的分隔线
static lv_obj_t *g_ime_cands = nullptr;  // 候选行(横排一行;竖排一列)
static lv_obj_t *g_search_panel = nullptr;
static lv_obj_t *g_search_input = nullptr;
static lv_obj_t *g_search_replace = nullptr;
static bool g_search_focus_rep = false;     // Tab 切到的字段
static std::vector<std::pair<int,int>> g_search_matches;  // 全文匹配(字节区间)
static int g_search_cur = -1;
static std::string g_search_last_term, g_search_last_text;
static lv_obj_t *g_polish_panel = nullptr;   // AI 润色模态面板
static lv_obj_t *g_polish_preview = nullptr; // 结果预览(只读)
static lv_obj_t *g_polish_instr = nullptr;   // 补充指令输入框
static bool g_polish_instr_mode = false;     // 面板当前是「改指令」还是「看结果」
static std::string g_polish_source;          // 送润色的原文(选区或整篇)
static std::string g_polish_result;          // 润色结果
static std::string g_polish_instr_text;      // 用户补充的优化指令
static bool g_polish_is_sel = false;         // 是否润色选区

// AI 聊天(Alt+C / 主界面 a):多会话 + 后台请求。会话常驻内存,关窗/切屏都不丢,
// 但进程退出即清空(暂不落盘)。
struct AiChatTurn {
    std::string role;  // "user" / "assistant"
    std::string content;
};
struct AiChatSession {
    std::vector<AiChatTurn> turns;  // 发给 API 的历史(上限 20 轮)
    std::vector<AiChatTurn> msgs;   // 显示用消息(含出错提示)
    std::string title;              // 取自首条用户消息,空会话显示"新会话"
};
static std::vector<AiChatSession> g_ai_sessions;
static int g_ai_cur = 0;                 // 当前查看/对话的会话下标
static bool g_ai_show_sessions = false;  // 左侧会话列表是否展开(Ctrl+H)
static bool g_ai_focus_list = false;     // 焦点是否在会话列表(Tab 切换)
static int g_ai_sel = 0;                 // 会话列表里的光标
static int g_ai_pending_idx = -1;        // 在途请求属于哪个会话,-1 表示没有

// 当前会话;越界时夹回 0。空列表按需建一个。
static AiChatSession &ai_cur() {
    if(g_ai_sessions.empty()) g_ai_sessions.emplace_back();
    if(g_ai_cur < 0 || g_ai_cur >= (int)g_ai_sessions.size()) g_ai_cur = 0;
    return g_ai_sessions[g_ai_cur];
}

struct AiChatState {
    bool open = false;
    bool pending = false;       // 已发出请求,等后台线程回话
    bool fullscreen = false;    // 主界面进入时为整屏,编辑器 Alt+C 为浮窗
    bool ime_saved = false;
    std::string context;        // 打开时抓的选区/正文,作为 system 上下文
    std::string context_label;  // "选区" / "全文" / 空
    lv_obj_t *panel = nullptr;
    lv_obj_t *side = nullptr;     // 左侧会话列表(展开时才有)
    lv_obj_t *view = nullptr;     // 可滚动的会话区
    lv_obj_t *input = nullptr;
    lv_obj_t *hint = nullptr;     // 浮窗底部提示行(不占编辑器状态栏)
    // 会话区内容层与 Markdown 排版资源,重建时整体换掉
    lv_obj_t *content = nullptr;
    std::vector<lv_obj_t *> labels;
    std::vector<lv_obj_t *> rules;
    std::vector<lv_area_t> boxes;  // 反白底块(`code`/链接)
    std::vector<lv_area_t> dots;   // 着重号
    std::vector<lv_area_t> waves;  // 书名波浪线
    // 会话区基准几何(不含左侧列表),Ctrl+H 折叠列表时据此重排
    lv_obj_t *io_parent = nullptr;
    int area_x = 8, area_y = 44, area_w = 888, view_h = 352;
    int input_y = 404, input_h = 48;
};
static AiChatState g_ai_chat;
// 后台线程只碰这两个原子量 + 结果结构,LVGL 对象一律留在主线程动。
static std::atomic<bool> g_ai_req_busy{false};
static std::atomic<bool> g_ai_req_ready{false};
static std::mutex g_ai_req_mutex;
static std::string g_ai_req_text;
static std::string g_ai_req_error;

static lv_obj_t *g_md_view = nullptr;     // Markdown 叠加层的视口
static lv_obj_t *g_md_content = nullptr;  // 叠加层内容(负责滚动)
static lv_obj_t *g_md_caret = nullptr;    // 叠加层自己画的光标
static std::vector<lv_obj_t *> g_md_labels;
static std::vector<lv_obj_t *> g_md_rules;
static std::set<int> g_md_folded;         // 被折叠的标题所在逻辑行
static int g_md_max_w = 0;                // 编辑器正文宽度(排版用)
static int g_md_view_h = 0;
static std::vector<lv_area_t> g_md_sel_rects;  // 选区高亮块(每帧由 refresh 重算)
static std::vector<lv_area_t> g_md_box_rects;  // 反白底色块(`code` / 链接)
static std::vector<lv_area_t> g_md_dot_rects;  // 着重号小方点(==高亮==)
static lv_obj_t *g_focus_dim[2] = {nullptr, nullptr};  // 聚焦模式:光标行上下的压暗罩
static lv_area_t g_md_focus_band {};                   // 聚焦模式:当前行的亮带(内容层坐标)
static bool g_md_focus_band_on = false;
// 叠加层光标那一行的屏幕几何,给候选条定位用。叠加层的光标是自己画的一个小方块,位置
// 要等下一次排版才反映到 coords 上(见下面暗罩那段注释),事后再去量会差一次排版;更要命
// 的是打字机模式:叠加层把光标行钉在正中,底下那个 textarea 只做「滚进可视区」,两者滚动量
// 完全不是一回事 —— 按 textarea 量出来的行在屏幕上方老远,候选条就跟着飘上去了。所以在
// editor_md_refresh() 排版的时候顺手记下来(那时行坐标和滚动量都是现成的)。
// top < 0 表示这一帧没有可跟的光标,调用方回退到原来的 textarea 那条路。
static int g_md_caret_line_x = 0;      // 光标行的行首(屏幕 x)
static int g_md_caret_line_top = -1;   // 光标行的行顶(屏幕 y)
static int g_md_caret_line_pitch = 0;  // 行距 = 行高 + line_space

// 大纲目录浮层(Alt+O)。打开时快照标题行号/级别;浮层打开期间正文不可编辑。
struct TocState {
    bool active = false;
    std::vector<int> lines;   // 标题所在逻辑行
    std::vector<int> levels;  // 对应标题级别(1..6)
    int sel = 0;
    int scroll = 0;
    lv_obj_t *layer = nullptr;
};
static TocState g_toc;

static std::string meta_value(const std::string &meta, const char *key) {
    std::string prefix = std::string(key) + "=";
    size_t pos = meta.find(prefix);
    if(pos == std::string::npos) return "";
    pos += prefix.size();
    size_t end = meta.find('\n', pos);
    return meta.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
}

static bool journal_filename_ok(const std::string &fn) {
    if(fn.empty() || fn[0] == '.' || fn.find('/') != std::string::npos || fn.find("..") != std::string::npos) return false;
    size_t dot = fn.rfind('.');
    if(dot == std::string::npos) return false;
    std::string ext = fn.substr(dot);
    return ext == ".txt" || ext == ".md";
}
static std::vector<lv_area_t> g_md_wave_rects;  // 书名波浪线(《书名》)

struct FilePanelState {
    bool active = false;
    bool prompt = false;
    bool rename = false;
    bool confirmDelete = false;
    int sel = 0;
    int scroll = 0;
    std::vector<std::string> entries;
    std::string input;
    std::string message;
};
static FilePanelState g_file_panel_state;

// 只读渲染(阅读视图 / 历史预览):与编辑器叠加层共用行级排版,但没有光标/选区/折叠。
// 定义在编辑器模块里,这里先声明给上面的 render_viewer / render_history 用。
static lv_obj_t *g_ro_view = nullptr;
static lv_obj_t *g_ro_content = nullptr;
static std::vector<lv_obj_t *> g_ro_labels;
static std::vector<lv_obj_t *> g_ro_rules;
static std::vector<int> g_viewer_line_y;  // 阅读视图每个源行的 y(按行滚动)
static int g_viewer_scroll = 0;           // 阅读视图首行行号
static void md_readonly_create(int x, int y, int w, int h);
static void md_render_readonly(const std::string &text, int content_w, int line_space,
                               std::vector<int> *line_y_out);
static void md_readonly_refresh_visible();

// 只读视图的整篇几何缓存:行拆好、每行 y/高度算好;真正创建 label 只针对视口里
// 看得见的行,滚动时按需重铺可见区,长文不会为每一行都建一个 LVGL 对象。
struct RoGeom {
    int y = 0;
    int h = 0;
};
struct RoCache {
    bool valid = false;
    MdDoc doc;
    std::vector<char> in_code;
    std::vector<RoGeom> geom;
    int content_w = 0;
    int line_space = 0;
    bool first_line_indent = false;
    int total_h = 0;
};
static RoCache g_ro_cache;

// Markdown 编辑器叠加层的行几何缓存。只编辑某一行时其余行的 md_build_line /
// md_layout_line 可以直接命中,大文档每键少做大量折行与字形测量。
struct MdGeomEntry {
    size_t hash = 0;
    int rows = 0;
    bool rule = false;
};
struct MdGeomSig {
    int max_w = -1;
    int letter_space = -1;
    int line_space = -1;
    bool indent = false;
    const lv_font_t *font = nullptr;
    bool operator==(const MdGeomSig &o) const {
        return max_w == o.max_w && letter_space == o.letter_space && line_space == o.line_space &&
               indent == o.indent && font == o.font;
    }
};
static std::vector<MdGeomEntry> g_md_geom_cache;
static MdGeomSig g_md_geom_sig;

static bool text_exceeds_limit(size_t bytes) {
    size_t limit = (size_t)g_settings.max_text_kb() * 1024u;
    return limit > 0 && bytes > limit;
}

// 竖排编辑器(文字方向 = 竖排)叠加层。和 Markdown 叠加层一样,lv_textarea
// 依旧是唯一数据源,这一层只负责按「格」重排并自绘光标/选区/参考线。
static lv_obj_t *g_vt_view = nullptr;
static lv_obj_t *g_vt_caret = nullptr;
// 参考线预渲染成一张 A8 图垫在字下面;逐帧逐个 1px 矩形画会把一次重绘撑到两三千个
// draw task(实测单帧 180ms),按键就明显跟不上。
static lv_obj_t *g_vt_guides = nullptr;
static uint8_t *g_vt_guide_buf = nullptr;
static int g_vt_guide_w = 0, g_vt_guide_h = 0, g_vt_guide_col = 0, g_vt_guide_style = -1;
static lv_color_t g_vt_guide_color {};
static std::vector<lv_obj_t *> g_vt_cols;   // 每列一个标签(字符以 \n 竖排)
static std::vector<lv_obj_t *> g_vt_marks;  // 选区高亮块(池化复用)
static std::vector<lv_obj_t *> g_vt_cells;  // 带样式的列改用逐格标签
static std::vector<lv_obj_t *> g_vt_prompt_cols;  // 竖排提示词自己的列标签
// 上一次写进每个标签的文字。lv_label_set_text 每次都整段重新量宽并让整块失效,
// 内容没变的列/格跳过它,重绘就只落在真正动过的列上。
static std::vector<std::string> g_vt_col_txt;
static std::vector<std::string> g_vt_cell_txt;
static std::vector<std::string> g_vt_prompt_txt;
static int g_ed_sel_anchor = -1;            // 编辑器选区锚点(字节),-1 = 无选区;横排/竖排共用
static bool g_ed_text_dirty = true;         // 正文自上次重排后改过字
static int g_vt_scroll = 0;                 // 首列列号
static VerticalLayoutMetrics g_vt_m;        // 当前排版度量
static VerticalData g_vt_data;              // 上一帧的格数据(导航复用)
static MdDoc g_vt_doc;                      // 上一帧的行拆分(导航复用)
static int g_vt_h = 0;
static std::vector<lv_area_t> g_vt_box_rects;  // 反白格底色块
static std::vector<lv_area_t> g_vt_deco_rects;  // 竖排下划线/删除线/着重号
static size_t g_editor_clean_hash = 0;      // 上次保存/载入时正文的哈希
static bool g_editor_exit_asking = false;   // 退出询问框是否显示
static int g_editor_exit_target = 0;        // 0=主面板 1=大纲 2=快捷编辑(设置)
static bool g_editor_blocked = false;       // 当前文件超过大文件上限,只显示提示不载入编辑
static size_t g_editor_blocked_size = 0;
// 竖排要按字符建格,超过这个大小就退回横排渲染,免得每键重排整篇格数据卡死。
static constexpr size_t kVerticalVtMaxBytes = 256u * 1024u;
static lv_obj_t *g_editor_exit_dlg = nullptr;
static bool g_quit_asking = false;          // Ctrl+Q 退出 app 的确认框是否显示
static lv_obj_t *g_quit_dlg = nullptr;
static uint32_t g_bl_osd_until = 0;
static lv_obj_t *g_bl_osd = nullptr;
static lv_obj_t *g_bl_osd_fill = nullptr;
static lv_obj_t *g_bl_osd_pct = nullptr;
static int g_bl_osd_track_w = 0;
static int g_bl_osd_bar_h = 0;
static Screen g_history_return = Screen::Browser;
static bool g_history_preview = false;
static bool g_history_confirm_restore = false;
static bool g_history_confirm_delete = false;
static std::string g_setting_key;
static std::string g_setting_title;
enum class OutlineMode {
    Projects,      // 项目列表
    Browse,        // 大纲树
    Detail,        // 节点详情面板
    AddProject,
    AddHeading,
    AddSub,
    EditText,      // 编辑标题/关键词/备注(单行)
    Filter,        // 筛选输入(以字符串为准,每次按键重绘)
    Summary,       // 摘要浮层
    Help,
    BookmarkMgr,
    Confirm,
    TagMgr,
    AddTag,
    RenameTag,
    Picker,        // 状态/标签选择浮层
};

struct OutlineState {
    OutlineMode mode = OutlineMode::Projects;
    OutlineMode helpPrev = OutlineMode::Browse;
    int sel = 0;        // Projects:项目下标;Browse:filtered 下标
    int scroll = 0;
    std::vector<std::string> projects;
    std::string project;      // 当前项目名(空 = 在项目列表)
    JsonValue data;           // { nodes, bookmarks, tags }
    std::vector<int> filtered;  // 可见节点在 nodes 中的下标
    std::set<int> folded;
    std::string filterText;
    std::vector<std::string> filterTags;

    lv_obj_t *input = nullptr;   // 文本输入模式共用的 textarea
    std::string editBuf;         // Filter 模式的输入缓冲(无 textarea)
    int editIdx = -1;            // EditText 作用的节点下标
    bool editingTitle = false;
    bool editingKeyword = false;
    int pendingLevel = 0;
    int insertAfter = -1;

    int detailIdx = -1;
    int detailField = 0;
    int summaryIdx = -1;
    int summaryScroll = 0;
    int helpScroll = 0;
    int bmSel = 0;
    std::vector<std::string> tagList;
    int tagSel = 0;
    std::string renameTag;

    std::vector<std::string> pickerVal;   // value
    std::vector<std::string> pickerDisp;  // 显示文本
    int pickerSel = 0;
    int pickerField = -1;
    std::set<int> pickerToggled;

    std::string confirmMsg;
    int confirmAction = 0;   // 1=删标题 2=删项目 3=清除文件关联
    int confirmIdx = -1;
    std::string editPath;    // 大纲正文文件的绝对路径(交给编辑器时设置)
};
static OutlineState g_ol;
static bool g_wifi_saved_mode = false;
enum class InspirationMode { List, EditContent, EditKeywords, Search };
static JsonValue g_inspiration_data;
static std::vector<int> g_inspiration_filtered;
static InspirationMode g_inspiration_mode = InspirationMode::List;
static int g_inspiration_sel = 0;
static int g_inspiration_scroll = 0;
static int g_inspiration_edit_idx = -1;
static std::string g_inspiration_query;
enum class DictMode { Choose, List, Search, Add };
static DictMode g_dict_mode = DictMode::Choose;
static int g_dict_kind = IME::FIXED_DICT;
static int g_dict_sel = 0;
static int g_dict_scroll = 0;
static std::set<int> g_dict_selected;
static std::string g_dict_query;
static std::vector<int> g_dict_filtered;
static std::vector<IME::UserEntryView> g_dict_entries;
static lv_obj_t *g_dict_text = nullptr;
// 一次性后台任务:网络请求放线程里跑,结果由主线程 tick 取回,避免 UI 被 curl 卡住。
struct AsyncOp {
    std::atomic<bool> busy{false};
    std::atomic<bool> ready{false};
    std::mutex mutex;
    bool ok = false;
    std::string value;
    std::string error;
};

static void async_op_start(AsyncOp &op, std::function<void(bool &, std::string &, std::string &)> fn) {
    op.ready.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(op.mutex);
        op.ok = false;
        op.value.clear();
        op.error.clear();
    }
    op.busy.store(true, std::memory_order_release);
    try {
        std::thread([&op, fn = std::move(fn)]() {
            bool ok = false;
            std::string value, error;
            try {
                fn(ok, value, error);
            } catch(const std::exception &e) {
                error = e.what() && *e.what() ? e.what() : "内部错误";
            } catch(...) {
                error = "内部错误";
            }
            try {
                std::lock_guard<std::mutex> lk(op.mutex);
                op.ok = ok;
                op.value = std::move(value);
                op.error = std::move(error);
            } catch(...) {
            }
            op.ready.store(true, std::memory_order_release);
            op.busy.store(false, std::memory_order_release);
        }).detach();
    } catch(...) {
        try {
            std::lock_guard<std::mutex> lk(op.mutex);
            op.ok = false;
            op.error = "无法启动后台任务";
        } catch(...) {
        }
        op.ready.store(true, std::memory_order_release);
        op.busy.store(false, std::memory_order_release);
    }
}

static bool async_op_take(AsyncOp &op, bool &ok, std::string &value, std::string &error) {
    if(!op.ready.load(std::memory_order_acquire)) return false;
    op.ready.store(false, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(op.mutex);
    ok = op.ok;
    value = std::move(op.value);
    error = std::move(op.error);
    op.value.clear();
    op.error.clear();
    return true;
}

// WiFi 管理页/电源开关:wpa_cli 和 dhcpcd 都可能卡十几秒到 45 秒,不能放在 UI
// 线程上。管理页同一时刻只跑一个后台任务,结果由 wifi_poll 取回。
struct WifiAsyncResult {
    bool ok = false;
    bool powered = false;
    bool has_snapshot = false;
    bool has_status = false;
    bool has_scan = false;
    bool has_saved = false;
    WifiStatus status;
    std::vector<WifiNetwork> scan;
    std::vector<WifiSavedNetwork> saved;
    std::string message;
    std::string error;
};
static std::atomic<bool> g_wifi_task_busy{false};
static std::atomic<bool> g_wifi_task_ready{false};
static std::mutex g_wifi_task_mutex;
static WifiAsyncResult g_wifi_task_result;
static std::string g_wifi_task_hint;
static WifiStatus g_wifi_status_cache;
static AsyncOp g_wifi_power_op;
static bool g_wifi_power_want_on = false;

static void wifi_worker_snapshot(WifiAsyncResult &r, bool want_scan, bool want_saved) {
    r.has_snapshot = true;
    r.powered = g_wifi.powered();
    if(!r.powered) {
        if(want_scan) r.has_scan = true;
        if(want_saved) r.has_saved = true;
        return;
    }
    if(want_scan) {
        r.scan = g_wifi.scan();
        r.has_scan = true;
    }
    if(want_saved) {
        r.saved = g_wifi.list_networks();
        r.has_saved = true;
    }
    r.status = g_wifi.status();
    r.has_status = true;
}

static bool wifi_task_start(std::function<void(WifiAsyncResult &)> fn) {
    // ready 还没被 wifi_poll 取走时别开新任务,否则会覆盖上一份结果
    if(g_wifi_task_busy.load() || g_wifi_task_ready.load()) return false;
    if(g_wifi_task_busy.exchange(true, std::memory_order_acq_rel)) return false;
    g_wifi_task_ready.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(g_wifi_task_mutex);
        g_wifi_task_result = WifiAsyncResult{};
    }
    try {
        std::thread([fn = std::move(fn)]() {
            WifiAsyncResult r;
            try {
                fn(r);
            } catch(const std::exception &e) {
                r.ok = false;
                r.error = e.what() && *e.what() ? e.what() : "内部错误";
            } catch(...) {
                r.ok = false;
                r.error = "内部错误";
            }
            try {
                std::lock_guard<std::mutex> lk(g_wifi_task_mutex);
                g_wifi_task_result = std::move(r);
            } catch(...) {
            }
            g_wifi_task_ready.store(true, std::memory_order_release);
            g_wifi_task_busy.store(false, std::memory_order_release);
        }).detach();
    } catch(...) {
        try {
            std::lock_guard<std::mutex> lk(g_wifi_task_mutex);
            g_wifi_task_result = WifiAsyncResult{};
            g_wifi_task_result.error = "无法启动后台任务";
        } catch(...) {
        }
        g_wifi_task_hint.clear();
        g_wifi_task_ready.store(true, std::memory_order_release);
        g_wifi_task_busy.store(false, std::memory_order_release);
    }
    return true;
}

static bool wifi_refresh_start(bool saved) {
    if(g_wifi_task_busy.load() || g_wifi_task_ready.load()) return false;
    g_wifi_task_hint = saved ? "读取已保存网络..." : "扫描网络中...";
    bool started = wifi_task_start([saved](WifiAsyncResult &r) {
        wifi_worker_snapshot(r, !saved, saved);
        r.ok = true;
    });
    if(!started) g_wifi_task_hint.clear();
    return started;
}

static bool wifi_action_start(std::function<bool(std::string &)> act, bool refresh_saved, bool refresh_scan) {
    bool started = wifi_task_start([act = std::move(act), refresh_saved, refresh_scan](WifiAsyncResult &r) {
        std::string msg;
        r.ok = act(msg);
        r.message = msg;
        if(!r.ok && r.error.empty()) r.error = msg;
        wifi_worker_snapshot(r, refresh_scan, refresh_saved);
    });
    return started;
}

static bool wifi_power_start(bool on) {
    if(g_wifi_power_op.busy.load() || g_wifi_power_op.ready.load()) return false;
    g_wifi_power_want_on = on;
    async_op_start(g_wifi_power_op, [on](bool &ok, std::string &value, std::string &error) {
        std::string m;
        ok = g_wifi.set_power(on, m);
        if(ok) value = m.empty() ? (on ? std::string("WiFi 已开启") : std::string("WiFi 已关闭")) : m;
        else error = m.empty() ? "WiFi 电源切换失败" : m;
    });
    return true;
}

static void wifi_disconnect_async() {
    try {
        std::thread([]() {
            try {
                std::string msg;
                g_wifi.disconnect(msg);
            } catch(...) {
            }
        }).detach();
    } catch(...) {
    }
}

static std::string g_sync_message;
static bool g_sync_done = false;
static AsyncOp g_sync_op;
static AsyncOp g_polish_op;
static AsyncOp g_flomo_send_op;
static AsyncOp g_prompt_op;
static AsyncOp g_flomo_token_op;
static bool g_polish_waiting = false;
static uint32_t g_prompt_gen = 0;
static uint32_t g_prompt_req_gen = 0;
// 输入线程里按 Q 会直接写它,主循环每 5ms 读一次,必须是原子量
static std::atomic<bool> g_should_quit{false};
static std::atomic<bool> g_reload_requested{false};
static lv_font_t *g_ui_font = nullptr;
static lv_font_t *g_icon_font = nullptr;
static lv_font_t *g_term_icon_font = nullptr;  // 终端图标字形偏小,单独放大一档
static lv_font_t *g_cal_font = nullptr;static lv_font_t *g_editor_font = nullptr;
static lv_font_t *g_editor_bold_font = nullptr;    // 真粗体字体;未配置为 nullptr(改用描两遍)
static lv_font_t *g_editor_italic_font = nullptr;  // 真斜体字体;未配置为 nullptr
static lv_font_t *g_editor_faux_italic = nullptr;  // 正文路径 + FreeType 斜切,伪斜体免费
static lv_font_t *g_ime_font = nullptr;  // 候选条字号独立于正文,由设置里的输入法字号决定
static const lv_font_t *g_current_font = nullptr;

// 浮墨图标(U+F1AF1)在用户更新的 Nerd Font 里;万一设备上还是旧字体,回退到
// U+F249(便签),再回退 LV_SYMBOL_FILE,主菜单上不留豆腐块。
static const char *flomo_menu_icon() {
    const lv_font_t *font = g_icon_font ? g_icon_font : LV_FONT_DEFAULT;
    lv_font_glyph_dsc_t dsc {};
    if(lv_font_get_glyph_dsc(font, &dsc, 0xF1AF1, 0)) return "\xF3\xB1\xAB\xB1";
    if(lv_font_get_glyph_dsc(font, &dsc, 0xF249, 0)) return "\xef\x89\x89";
    return LV_SYMBOL_FILE;
}

// 终端图标 U+E795;设备上的旧字体缺这个字形时退回便签,再退回键盘,主菜单上
// 不留豆腐块。
static const char *terminal_menu_icon() {
    const lv_font_t *font = g_icon_font ? g_icon_font : LV_FONT_DEFAULT;
    lv_font_glyph_dsc_t dsc {};
    if(lv_font_get_glyph_dsc(font, &dsc, 0xE795, 0)) return "\xEE\x9E\x95";
    if(lv_font_get_glyph_dsc(font, &dsc, 0xF249, 0)) return "\xef\x89\x89";
    return LV_SYMBOL_KEYBOARD;
}

// 模板日记图标 U+F082E(笔记本);旧字体缺字形时退回便签/文件图标。
static const char *template_menu_icon() {
    const lv_font_t *font = g_icon_font ? g_icon_font : LV_FONT_DEFAULT;
    lv_font_glyph_dsc_t dsc {};
    if(lv_font_get_glyph_dsc(font, &dsc, 0xF082E, 0)) return "\xF3\xB0\xA0\xAE";
    if(lv_font_get_glyph_dsc(font, &dsc, 0xF249, 0)) return "\xef\x89\x89";
    return LV_SYMBOL_FILE;
}

// 词典图标 U+F0E84;旧字体缺字形时退回 U+F02E 打开的书。
static const char *dict_menu_icon() {
    const lv_font_t *font = g_icon_font ? g_icon_font : LV_FONT_DEFAULT;
    lv_font_glyph_dsc_t dsc {};
    if(lv_font_get_glyph_dsc(font, &dsc, 0xF0E84, 0)) return "\xF3\xB0\xBA\x84";
    if(lv_font_get_glyph_dsc(font, &dsc, 0xF02E, 0)) return "\xEF\x80\xAE";
    return LV_SYMBOL_FILE;
}

static const char *action_menu_icon(const Action &a) {
    if(a.screen == Screen::Flomo) return flomo_menu_icon();
    if(a.screen == Screen::DictApp) return dict_menu_icon();
    if(a.screen == Screen::Terminal) return terminal_menu_icon();
    if(a.screen == Screen::Editor && a.key == 'm') return template_menu_icon();
    return a.symbol;
}

// 主菜单当前该显示的 k_actions 下标。「查看过往日记」在没有日记时跳过,
// 模板日记在模板选择「无」时跳过。
static std::vector<int> main_action_indices(bool has_entries) {
    std::vector<int> idx;
    const bool template_enabled = journal_template_enabled();
    const int n = (int)(sizeof(k_actions) / sizeof(k_actions[0]));
    for(int i = 0; i < n; ++i) {
        if(k_actions[i].key == 'v' && !has_entries) continue;
        if(k_actions[i].key == 'm' && !template_enabled) continue;
        idx.push_back(i);
    }
    return idx;
}

// 默认正文行距。着重号画在字脚下面,行挨太紧会蹭到下一行,必须留出余量。
static constexpr int k_md_line_space_default = 6;

// 段落之间的空行比普通行多留半行,不然两段挨在一起分不出界。
// 代码块里的空行只是代码的一部分,不加。
static bool md_blank_line(const std::string &raw) {
    for(unsigned char c : raw)
        if(c != ' ' && c != '\t' && c != '\r') return false;
    return true;
}

// md_build_line 会把这样的行当成分隔线,排版时单独 y += line_h、不加段距。
static bool md_rule_like(const std::string &raw, bool in_code) {
    if(in_code) return false;
    size_t lead = 0;
    while(lead < raw.size() && raw[lead] == ' ') lead++;
    std::string t = raw.substr(lead);
    return t.rfind("```", 0) == 0 || t.rfind("~~~", 0) == 0 || md_is_rule(t);
}

// 段距:一行一段的写法(回车分段)靠行尾加半行;空行本身已经是一整行白,
// 它前面的段落就不再重复加,免得空行两侧双倍拉开。但半行要算在空行前面:
// 光标停在空行上时,行顶才对得上输入文字后的位置,不会一打字整行往下跳。
static int md_para_extra(const std::vector<std::string> &lines, size_t i,
                         const std::vector<char> &in_code, int line_h) {
    if(in_code[i]) return 0;
    if(md_blank_line(lines[i])) {
        // 连续空行里只有后续空行还留半行(首行空行前那半行已由上一行承担),
        // 总高度和以前一致;文档开头、代码行、分隔线之后没有上一行承担。
        if(i == 0 || in_code[i - 1] || md_blank_line(lines[i - 1]) ||
           md_rule_like(lines[i - 1], in_code[i - 1] != 0))
            return line_h / 2;
        return 0;
    }
    return line_h / 2;
}

static void render();
static void goto_screen(Screen s);
static void save_editor_text();
static void draw_confirm_overlay(const std::string &title, const std::string &action);
static void editor_follow_cursor();
static void editor_prompt_refresh();
static void editor_md_refresh();
static void editor_md_create(int x, int y, int w, int h, int content_w);
static void editor_record_undo();
static void editor_vt_refresh();
static void vt_guides_release();
static void obj_show(lv_obj_t *o);
static void editor_vt_create(int x, int y, int w, int h);
static bool editor_vertical();
static void editor_sel_style_plain();
// 运行时即时开关 Markdown 渲染(不重建 textarea)与大纲目录浮层(Alt+O)
static void editor_md_toggle_live();
static void editor_toc_open();
static void editor_toc_handle(int key);
static void start_weather_fetch(bool auto_mode);
static void weather_poll();
static void ai_chat_open(bool fullscreen);
static bool ai_chat_key(int key);
static void ai_chat_status(const std::string &text);
static void render_ai_chat();
static void quick_dict_open();
static void quick_dict_close();
static void quick_dict_handle_key(int key);
static bool g_quick_dict_ime_saved = false;

// 编辑模式四选一:正常 / 打字机 / 聚焦 / 打字机聚焦。聚焦那两种只是在打字机之上多盖一层
// 暗化罩,所以拆成两个谓词,typing 相关的代码照旧只问 editor_typewriter()。
static bool editor_typewriter() {
    const std::string m = g_settings.editor_mode();
    return m == "typewriter" || m == "typewriter_focus";
}
static bool editor_focus() {
    const std::string m = g_settings.editor_mode();
    return m == "focus" || m == "typewriter_focus";
}
static std::string editor_mode_label() {
    const std::string m = g_settings.editor_mode();
    if(m == "typewriter") return "打字机";
    if(m == "focus") return "聚焦";
    if(m == "typewriter_focus") return "打字机聚焦";
    return "正常";
}

static std::string time_label(time_t t) {
    tm local {};
    localtime_r(&t, &local);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &local);
    return buf;
}

static std::string trim_copy(std::string s) {
    while(!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t start = 0;
    while(start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\n' || s[start] == '\r')) ++start;
    return start ? s.substr(start) : s;
}

// 沿用 tmux 状态栏 /root/bin/batt.sh 的 Nerd Font 电池图标:
// F702(满)…F70B(空)是电量格,F701 闪电表示充电、F700 表示放电。
static const char *k_bat_level[10] = {
    "\xef\x9c\x8b", "\xef\x9c\x8a", "\xef\x9c\x89", "\xef\x9c\x88", "\xef\x9c\x87",
    "\xef\x9c\x86", "\xef\x9c\x85", "\xef\x9c\x84", "\xef\x9c\x83", "\xef\x9c\x82",
};

static std::string battery_percent_label() {
    // 逐键刷新状态栏时会反复调用,读的是几个小文件,缓存 5 秒和状态栏刷新同步
    static std::string cache;
    static uint32_t next_ms = 0;
    uint32_t now = lv_tick_get();
    if(!cache.empty() && (int32_t)(now - next_ms) < 0) return cache;

    const char *base = "/sys/class/power_supply";
    DIR *d = opendir(base);
    if(!d) return cache = std::string(k_bat_level[0]) + "\xef\x9c\x80--%";
    std::string cap, status;
    dirent *de = nullptr;
    while((de = readdir(d)) != nullptr) {
        std::string name = de->d_name;
        if(name == "." || name == "..") continue;
        std::string dir = std::string(base) + "/" + name;
        std::string c = trim_copy(read_whole_file(dir + "/capacity"));
        if(c.empty()) continue;
        std::string type = trim_copy(read_whole_file(dir + "/type"));
        if(type == "Mains" || type == "USB" || type == "USB_C") continue;
        cap = c;
        status = trim_copy(read_whole_file(dir + "/status"));
        if(type == "Battery") break;
    }
    closedir(d);
    int pct = cap.empty() ? -1 : atoi(cap.c_str());
    int level = pct < 0 ? 0 : (pct - 5) / 10;
    if(level < 0) level = 0;
    if(level > 9) level = 9;
    const char *sign = status == "Charging" ? "\xef\x9c\x81" : "\xef\x9c\x80";
    cache = (pct < 0 ? std::string(k_bat_level[0]) : std::string(k_bat_level[level])) + sign +
            (pct < 0 ? "--" : std::to_string(pct)) + "%";
    next_ms = now + 5000;
    return cache;
}

// 状态栏 WiFi 图标,字形沿用 tmux 那套 Nerd 码位:
// U+3237 满格 = 已连接,U+F1EB 线框 = 接口在但没连上,U+3239 斜杠 = WiFi 关闭。
static std::string wifi_status_label() {
    // 逐键刷新状态栏时要读 sysfs + fork wpa_cli,缓存 5 秒
    static std::string cache;
    static uint32_t next_ms = 0;
    uint32_t now = lv_tick_get();
    if(!cache.empty() && (int32_t)(now - next_ms) < 0) return cache;

    // 关 WiFi 后 wifi_switch 会 ip link down 甚至卸载驱动,所以先看链路:
    // 目录没了或 IFF_UP 没置位都算关闭,这时也不用去打 wpa_cli。
    std::string sys = "/sys/class/net/" + g_settings.wlan_interface();
    struct stat st {};
    bool link_up = false;
    if(stat(sys.c_str(), &st) == 0) {
        std::string flags = trim_copy(read_whole_file(sys + "/flags"));
        link_up = (strtoul(flags.c_str(), nullptr, 0) & IFF_UP) != 0;
    }
    if(!link_up) cache = "\xe3\x88\xb9";
    else if(g_wifi.status().connected) cache = "\xe3\x88\xb7";
    else cache = "\xef\x87\xab";
    next_ms = now + 5000;
    return cache;
}

static std::string clock_label() {
    time_t now = time(nullptr);
    tm local {};
    localtime_r(&now, &local);
    char buf[48];
    strftime(buf, sizeof(buf), "%H:%M", &local);
    return buf;
}

// 状态栏右侧统一顺序:时间 [输入法状态] WiFi 电池,主面板没有输入框所以省掉中括号那段
static std::string main_status_text() {
    return clock_label() + " " + wifi_status_label() + " " + battery_percent_label();
}

static std::string history_filename_label(const std::string &fn) {
    if(fn.size() >= 17) {
        std::string s = fn.substr(0, 10) + " " + fn.substr(11, 2) + ":" + fn.substr(13, 2) + ":" + fn.substr(15, 2);
        return s;
    }
    return fn;
}

static std::string gtd_dir() {
    return home_dir() + "/.pjournal-lvgl/gtd";
}

static std::string quick_dir() {
    return g_settings.journal_dir() + "/quick";
}

static std::string quick_file(int slot) {
    return quick_dir() + "/" + std::to_string(slot) + ".txt";
}

static std::string file_edit_dir() {
    return g_settings.journal_dir() + "/files";
}

static std::string file_edit_clean_name(std::string name) {
    std::string out;
    for(unsigned char c : name) {
        if(c == '/' || c == '\\' || c == ':' || c < 0x20) continue;
        out.push_back((char)c);
    }
    size_t s = out.find_first_not_of(" \t\r\n");
    size_t e = out.find_last_not_of(" \t\r\n");
    if(s == std::string::npos) out.clear();
    else out = out.substr(s, e - s + 1);
    if(out.empty()) out = "notes.txt";
    if(out.find('.') == std::string::npos) out += ".txt";
    return out;
}

static std::string file_edit_path_for(const std::string &name) {
    return file_edit_dir() + "/" + file_edit_clean_name(name);
}

// 按字符退格:输入法提交的是 UTF-8 多字节,直接 pop_back 会把一个汉字切成半个,存成文件名坏掉
static void utf8_pop_back(std::string &s) {
    if(s.empty()) return;
    size_t n = s.size();
    while(n > 0 && ((unsigned char)s[n - 1] & 0xC0) == 0x80) --n;  // 跳过续字节
    if(n > 0) --n;                                                 // 再吃掉首字节
    s.erase(n);
}

static bool path_is_file(const std::string &path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

static std::vector<std::string> file_edit_entries() {
    ensure_dir_path(file_edit_dir());
    std::vector<std::string> v;
    DIR *d = opendir(file_edit_dir().c_str());
    if(!d) return v;
    dirent *de = nullptr;
    while((de = readdir(d)) != nullptr) {
        std::string n = de->d_name;
        if(n.empty() || n[0] == '.') continue;
        if(n.size() >= 4 && (n.substr(n.size() - 4) == ".tmp" || n.substr(n.size() - 4) == ".bak")) continue;
        if(path_is_file(file_edit_dir() + "/" + n)) v.push_back(n);
    }
    closedir(d);
    std::sort(v.begin(), v.end());
    return v;
}

static std::string file_edit_last_name() {
    std::string n = file_edit_clean_name(g_settings.get("file_edit_last", "notes.txt"));
    if(!path_is_file(file_edit_path_for(n))) {
        auto entries = file_edit_entries();
        if(!entries.empty()) n = entries.front();
    }
    return n;
}

static void file_edit_set_last(const std::string &name) {
    g_settings.set("file_edit_last", file_edit_clean_name(name));
}

static void file_edit_ensure_default() {
    ensure_dir_path(file_edit_dir());
    std::string n = file_edit_last_name();
    if(!path_is_file(file_edit_path_for(n))) safe_write_file(file_edit_path_for(n), "");
    file_edit_set_last(n);
}

static std::string gtd_file() {
    return gtd_dir() + "/gtd.json";
}

static std::string gtd_archive_dir() {
    return gtd_dir() + "/archive";
}

static const char *k_gtd_views[] = {"收集箱", "下一步", "等待", "项目", "已完成"};
static const char *k_gtd_status[] = {"todo", "doing", "done", "waiting"};
static const char *k_gtd_status_disp[] = {"待办", "进行中", "已完成", "等待中"};
static const char *k_gtd_priority[] = {"A", "B", "C"};
static const char *k_gtd_priority_disp[] = {"A 高", "B 中", "C 低"};

// 详情页字段。type: s 文本 p 优先级 t 状态 j 项目 d 日期 c 情境 g 标签 n 数字 m 备注
struct GtdField {
    const char *label;
    const char *key;
    char type;
};

static const GtdField k_gtd_fields[] = {
    {"标题", "title", 's'},      {"优先级", "priority", 'p'}, {"状态", "status", 't'},
    {"项目", "project", 'j'},    {"截止日期", "due", 'd'},     {"情境", "context", 'c'},
    {"标签", "tags", 'g'},       {"进度", "progress", 'n'},    {"备注", "note", 'm'},
};
static const int k_gtd_field_count = (int)(sizeof(k_gtd_fields) / sizeof(k_gtd_fields[0]));

static const char *k_gtd_help[] = {
    "── 列表 ──",
    "↑↓     上下移动",
    "j/k    上移/下移任务",
    "h/l    提/降层级",
    "z/Z    折叠/展开 · 全部折叠展开",
    "a/i    添加任务/子任务",
    "r      重命名",
    "Enter  详情",
    "Space  切换状态",
    "Shift+↑↓ 多选",
    "d      删除(多选时批量)",
    "←/→    切换视图",
    "1-5    切换视图",
    "/      筛选",
    "c/t    情境/标签管理",
    "s      摘要",
    "A      归档管理",
    "n      新建项目  r 重命名项目",
    "?      本帮助",
    "",
    "── 详情 ──",
    "↑↓     上下字段",
    "Enter  编辑字段",
    "Space  切换状态/优先级",
    "s      摘要",
    "Esc    返回",
    "",
    "── 通用 ──",
    "Esc/q  返回/取消",
    "?      帮助",
};

static std::string today_string() {
    time_t now = time(nullptr);
    tm local {};
    localtime_r(&now, &local);
    char buf[16];
    strftime(buf, sizeof(buf), "%Y-%m-%d", &local);
    return buf;
}

static std::string make_id() {
    time_t now = time(nullptr);
    return std::to_string((long long)now) + "_" + std::to_string(rand() % 10000);
}

static std::string random_builtin_prompt() {
    if(BUILTIN_PROMPT_COUNT <= 0) return "今天发生了什么？";
    return BUILTIN_PROMPTS[rand() % BUILTIN_PROMPT_COUNT];
}

static std::string extract_deepseek_content(const std::string &response) {
    size_t p = response.find("\"content\":\"");
    if(p == std::string::npos) return "";
    p += 11;
    std::string out;
    bool esc = false;
    for(size_t i = p; i < response.size(); ++i) {
        char c = response[i];
        if(esc) {
            switch(c) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u':
                if(i + 4 < response.size()) i += 4;
                out += '?';
                break;
            default: out += c; break;
            }
            esc = false;
        } else if(c == '\\') {
            esc = true;
        } else if(c == '"') {
            break;
        } else {
            out += c;
        }
    }
    return out;
}

static bool deepseek_chat(const std::string &body, std::string &out, std::string &err) {
    std::string key = g_settings.get("deepseek_key", "");
    if(key.empty()) {
        err = "请先在设置中配置Deepseek Key";
        return false;
    }
    if(!process::command_exists("curl")) {
        err = "未找到 curl";
        return false;
    }
    std::string path = "/tmp/pjournal-deepseek-" + std::to_string((long long)time(nullptr)) + "-" + std::to_string(rand() % 10000) + ".json";
    if(!safe_write_file(path, body)) {
        err = "无法写入请求文件";
        return false;
    }
    std::string response = process::run_capture({
        "curl", "-sS", "-m", "45",
        "-H", "Content-Type: application/json",
        "-H", "Authorization: Bearer " + key,
        "--data-binary", "@" + path,
        "https://api.deepseek.com/chat/completions",
    }, 60000);
    remove(path.c_str());
    out = extract_deepseek_content(response);
    if(out.empty()) {
        err = response.empty() ? "Deepseek 无响应" : "Deepseek 响应解析失败";
        return false;
    }
    return true;
}

static bool deepseek_generate_prompt(std::string &prompt, std::string &err) {
    std::string ctx;
    std::string exp = g_settings.get("personal_exp", "");
    std::string hob = g_settings.get("personal_hob", "");
    if(!exp.empty()) ctx += "我的经历:" + exp + ";";
    if(!hob.empty()) ctx += "我的爱好:" + hob + ";";
    if(ctx.empty()) ctx = "一个普通用户";
    std::string body = "{\"model\":\"deepseek-chat\",\"messages\":["
        "{\"role\":\"system\",\"content\":\"你是一个日记写作助手。根据用户的背景和爱好，生成一个富有洞见和启发性的日记写作提示，不超过56字，只输出提示。\"},"
        "{\"role\":\"user\",\"content\":\"我的背景：" + json_escape(ctx) + "。请生成一个写作提示。\"}],"
        "\"max_tokens\":100,\"temperature\":0.9}";
    return deepseek_chat(body, prompt, err);
}

static bool deepseek_polish_text(const std::string &text, const std::string &custom_instr,
                                 std::string &polished, std::string &err) {
    if(text.empty()) {
        err = "文本为空";
        return false;
    }
    if(text.size() > 8192) {
        err = "文本过长，请分段润色";
        return false;
    }
    static const char *default_system =
        "你是一个中文文本润色助手。请轻度润色用户文本，修正不通顺和断句问题，保留原文风格、事实和段落结构。只输出润色后的文本。";
    std::string system = g_settings.get("polish_prompt", "");
    if(system.empty()) system = default_system;
    if(!custom_instr.empty()) system += "。另外，用户额外要求：" + custom_instr;
    std::string body = "{\"model\":\"deepseek-chat\",\"messages\":["
        "{\"role\":\"system\",\"content\":\"" + json_escape(system) + "\"},"
        "{\"role\":\"user\",\"content\":\"" + json_escape(text) + "\"}],"
        "\"max_tokens\":2000,\"temperature\":0.3}";
    return deepseek_chat(body, polished, err);
}

static std::string html_escape(const std::string &s) {
    std::string out;
    for(char c : s) {
        if(c == '&') out += "&amp;";
        else if(c == '<') out += "&lt;";
        else if(c == '>') out += "&gt;";
        else if(c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

static std::string text_to_flomo_html(const std::string &text) {
    std::string out;
    size_t pos = 0;
    while(pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = nl == std::string::npos ? text.substr(pos) : text.substr(pos, nl - pos);
        if(line.empty()) out += "<p><br></p>";
        else out += "<p>" + html_escape(line) + "</p>";
        if(nl == std::string::npos) break;
        pos = nl + 1;
    }
    return out;
}

static bool flomo_sign(const std::string &params, std::string &sign, std::string &err) {
    std::string raw = params + "dbbc3dd73364b4084c3a69346e0ce2b2";
    sign = hash::md5_hex(raw);
    if(sign.empty()) {
        err = "Flomo签名失败";
        return false;
    }
    return true;
}

static bool flomo_send_text(const std::string &text, std::string &msg) {
    std::string token = g_settings.get("flomo_token", "");
    if(token.empty()) {
        msg = "请先在设置中配置Flomo Token";
        return false;
    }
    if(text.empty()) {
        msg = "正文为空";
        return false;
    }
    if(!process::command_exists("curl")) {
        msg = "未找到 curl";
        return false;
    }
    std::string html = text_to_flomo_html(text) + "\n\n<p>#日记</p>";
    time_t now = time(nullptr);
    std::string ts = std::to_string((long long)now);
    std::string params = "api_key=flomo_web&app_version=4.1&content=" + html +
                         "&platform=web&source=web&timestamp=" + ts + "&tz=8:0&webp=1";
    std::string sign;
    if(!flomo_sign(params, sign, msg)) return false;
    std::string body = "{\"timestamp\":\"" + ts + "\",\"api_key\":\"flomo_web\",\"app_version\":\"4.1\","
        "\"platform\":\"web\",\"webp\":\"1\",\"content\":\"" + json_escape(html) + "\","
        "\"source\":\"web\",\"tz\":\"8:0\",\"sign\":\"" + sign + "\"}";
    std::string path = "/tmp/pjournal-flomo-" + ts + "-" + std::to_string(rand() % 10000) + ".json";
    if(!safe_write_file(path, body)) {
        msg = "无法写入Flomo请求";
        return false;
    }
    std::string response = process::run_capture({
        "curl", "-sS", "-m", "45", "-X", "PUT",
        "-H", "Content-Type: application/json",
        "-H", "Authorization: Bearer " + token,
        "--data-binary", "@" + path,
        "https://flomoapp.com/api/v1/memo",
    }, 60000);
    remove(path.c_str());
    if(response.find("\"code\":0") != std::string::npos) {
        msg = "已发送到Flomo";
        return true;
    }
    msg = response.empty() ? "Flomo无响应" : "Flomo发送失败";
    return false;
}

// 邮箱+密码登录换取 access_token,与 ESP32 的 login_by_email 同一套签名与请求体。
static bool flomo_generate_token(std::string &msg) {
    std::string email = g_settings.get("flomo_email", "");
    std::string pass = g_settings.get("flomo_pass", "");
    if(email.empty() || pass.empty()) {
        msg = "请先设置Flomo邮箱和密码";
        return false;
    }
    if(!process::command_exists("curl")) {
        msg = "未找到 curl";
        return false;
    }
    time_t now = time(nullptr);
    std::string ts = std::to_string((long long)now);
    std::string params = "api_key=flomo_web&app_version=4.1&email=" + email + "&password=" + pass +
                         "&platform=web&timestamp=" + ts + "&webp=1";
    std::string sign;
    if(!flomo_sign(params, sign, msg)) return false;
    std::string body = "{\"email\":\"" + json_escape(email) + "\",\"password\":\"" + json_escape(pass) +
                       "\",\"wechat_union_id\":\"\",\"wechat_oa_open_id\":\"\",\"timestamp\":\"" + ts +
                       "\",\"api_key\":\"flomo_web\",\"app_version\":\"4.1\",\"platform\":\"web\","
                       "\"webp\":\"1\",\"sign\":\"" + sign + "\"}";
    std::string path = "/tmp/pjournal-flomo-login-" + ts + ".json";
    if(!safe_write_file(path, body)) {
        msg = "无法写入Flomo请求";
        return false;
    }
    std::string response = process::run_capture({
        "curl", "-sS", "-m", "30", "-X", "POST",
        "-H", "Content-Type: application/json",
        "--data-binary", "@" + path,
        "https://flomoapp.com/api/v1/user/login_by_email",
    }, 45000);
    remove(path.c_str());
    // {"code":0,"data":{"access_token":"..."}}
    std::string token;
    size_t dp = response.find("\"data\"");
    size_t tp = dp == std::string::npos ? std::string::npos : response.find("\"access_token\"", dp);
    if(tp == std::string::npos) tp = response.find("\"access_token\"");
    if(tp != std::string::npos) {
        size_t vs = response.find('"', tp + 14);
        if(vs != std::string::npos) {
            size_t ve = response.find('"', vs + 1);
            if(ve != std::string::npos) token = response.substr(vs + 1, ve - vs - 1);
        }
    }
    if(token.empty()) {
        msg = response.empty() ? "Flomo无响应" : "生成失败：邮箱或密码不正确";
        return false;
    }
    g_settings.set("flomo_token", token);
    msg = "已生成Flomo Token";
    return true;
}

static void gtd_save() {
    ensure_dir_path(gtd_dir());
    JsonValue::saveToFile(gtd_file(), g_gtd.data);
}

static bool gtd_match_view(const JsonValue &task, int view) {
    std::string status = task["status"].asString("todo");
    if(view == 0) return status == "todo";
    if(view == 1) return status == "doing";
    if(view == 2) return status == "waiting";
    if(view == 3) return !task["project"].asString().empty();
    if(view == 4) return status == "done";
    return false;
}

static JsonValue gtd_new_task(const std::string &title, const std::string &status,
                              const std::string &parent, const std::string &project) {
    JsonValue t = JsonValue::object();
    t.set("id", make_id());
    t.set("title", title);
    t.set("priority", "B");
    t.set("status", status);
    t.set("due", "");
    t.set("progress", 0);
    t.set("note", "");
    t.set("context", "");
    t.set("tags", JsonValue::array());
    t.set("project", project);
    t.set("parent", parent);
    t.set("created", today_string());
    t.set("completed", "");
    return t;
}

static void gtd_push_unique(std::vector<std::string> &dst, const std::string &v) {
    if(v.empty()) return;
    for(auto &x : dst)
        if(x == v) return;
    dst.push_back(v);
}

static void gtd_build_project_list() {
    g_gtd.projectList.clear();
    auto &projs = g_gtd.data["projects"];
    if(projs.isArray())
        for(int i = 0; i < (int)projs.size(); ++i) gtd_push_unique(g_gtd.projectList, projs[i].asString());
    auto &tasks = g_gtd.data["tasks"];
    if(tasks.isArray())
        for(int i = 0; i < (int)tasks.size(); ++i)
            gtd_push_unique(g_gtd.projectList, tasks[i]["project"].asString());
}

static void gtd_build_context_list() {
    g_gtd.contextList.clear();
    auto &arr = g_gtd.data["contexts"];
    if(arr.isArray())
        for(int i = 0; i < (int)arr.size(); ++i) gtd_push_unique(g_gtd.contextList, arr[i].asString());
    auto &tasks = g_gtd.data["tasks"];
    if(tasks.isArray())
        for(int i = 0; i < (int)tasks.size(); ++i)
            gtd_push_unique(g_gtd.contextList, tasks[i]["context"].asString());
}

static void gtd_build_tag_list() {
    g_gtd.tagList.clear();
    auto &arr = g_gtd.data["tags"];
    if(arr.isArray())
        for(int i = 0; i < (int)arr.size(); ++i) gtd_push_unique(g_gtd.tagList, arr[i].asString());
    auto &tasks = g_gtd.data["tasks"];
    if(tasks.isArray()) {
        for(int i = 0; i < (int)tasks.size(); ++i) {
            auto &tt = tasks[i]["tags"];
            if(!tt.isArray()) continue;
            for(int j = 0; j < (int)tt.size(); ++j) gtd_push_unique(g_gtd.tagList, tt[j].asString());
        }
    }
}

static void gtd_tree_walk(const std::vector<int> &scope, std::set<int> &used, int pos, int depth) {
    used.insert(pos);
    g_gtd.treeOrder.push_back(scope[pos]);
    g_gtd.treeDepth.push_back(depth);
    auto &tasks = g_gtd.data["tasks"];
    std::string pid = tasks[scope[pos]]["id"].asString();
    for(int ci = 0; ci < (int)scope.size(); ++ci) {
        if(used.count(ci)) continue;
        if(tasks[scope[ci]]["parent"].asString() != pid) continue;
        gtd_tree_walk(scope, used, ci, depth + 1);
    }
}

static void gtd_build_tree(const std::vector<int> &scope) {
    g_gtd.treeOrder.clear();
    g_gtd.treeDepth.clear();
    auto &tasks = g_gtd.data["tasks"];
    std::set<std::string> ids;
    for(int fi : scope) ids.insert(tasks[fi]["id"].asString());
    std::set<int> used;
    for(int i = 0; i < (int)scope.size(); ++i) {
        std::string pid = tasks[scope[i]]["parent"].asString();
        if(!pid.empty() && ids.count(pid)) continue;
        gtd_tree_walk(scope, used, i, 0);
    }
    // 父 id 成环或指向 scope 外的孤立节点兜底
    for(int i = 0; i < (int)scope.size(); ++i)
        if(!used.count(i)) gtd_tree_walk(scope, used, i, 0);
}

// 按 folded 把完整树压成可见列表
static void gtd_rebuild_visible() {
    g_gtd.filtered.clear();
    g_gtd.depth.clear();
    g_gtd.visPos.clear();
    int skipDepth = -1;
    for(int i = 0; i < (int)g_gtd.treeOrder.size(); ++i) {
        int d = g_gtd.treeDepth[i];
        if(skipDepth >= 0) {
            if(d > skipDepth) continue;
            skipDepth = -1;
        }
        g_gtd.filtered.push_back(g_gtd.treeOrder[i]);
        g_gtd.depth.push_back(d);
        g_gtd.visPos.push_back(i);
        if(g_gtd.folded.count(i)) skipDepth = d;
    }
}

static bool gtd_in_project_drill() {
    return g_gtd.view == 3 && g_gtd.projectDrill >= 0 &&
           g_gtd.projectDrill < (int)g_gtd.projectList.size();
}

static void gtd_clamp_sel() {
    if(g_gtd.sel >= (int)g_gtd.filtered.size()) g_gtd.sel = (int)g_gtd.filtered.size() - 1;
    if(g_gtd.sel < 0) g_gtd.sel = 0;
}

// 升降层级会挪动任务在树里的位置,而 sel 是 filtered 的下标。改完 parent 后
// 按 id 把光标拣回同一个任务上,不然连按 l 会一级一级作用到别人身上。
static void gtd_reselect(const std::string &id) {
    auto &tasks = g_gtd.data["tasks"];
    for(int i = 0; i < (int)g_gtd.filtered.size(); ++i)
        if(tasks[g_gtd.filtered[i]]["id"].asString() == id) {
            g_gtd.sel = i;
            return;
        }
}

static void gtd_rebuild() {
    if(g_gtd.data.isNull() || !g_gtd.data.has("tasks") || !g_gtd.data["tasks"].isArray()) {
        g_gtd.data = JsonValue::object();
        g_gtd.data.set("tasks", JsonValue::array());
        g_gtd.data.set("projects", JsonValue::array());
        g_gtd.data.set("contexts", JsonValue::array());
        g_gtd.data.set("tags", JsonValue::array());
    }
    if(g_gtd.view == 3) gtd_build_project_list();
    bool drilled = gtd_in_project_drill();
    auto &tasks = g_gtd.data["tasks"];
    std::string proj = drilled ? g_gtd.projectList[g_gtd.projectDrill] : std::string();
    std::vector<int> scope;
    for(int i = 0; i < (int)tasks.size(); ++i) {
        auto &t = tasks[i];
        if(t.isNull() || !gtd_match_view(t, g_gtd.view)) continue;
        if(drilled && t["project"].asString() != proj) continue;
        if(!g_gtd.filterText.empty()) {
            if(t["title"].asString().find(g_gtd.filterText) == std::string::npos &&
               t["note"].asString().find(g_gtd.filterText) == std::string::npos)
                continue;
        }
        if(!g_gtd.filterContext.empty() && t["context"].asString() != g_gtd.filterContext) continue;
        if(!g_gtd.filterTags.empty()) {
            auto &tt = t["tags"];
            bool all = true;
            for(auto &ft : g_gtd.filterTags) {
                bool found = false;
                if(tt.isArray())
                    for(int j = 0; j < (int)tt.size(); ++j)
                        if(tt[j].asString() == ft) { found = true; break; }
                if(!found) { all = false; break; }
            }
            if(!all) continue;
        }
        scope.push_back(i);
    }
    if(drilled) {
        gtd_build_tree(scope);
    } else {
        g_gtd.treeOrder = scope;
        g_gtd.treeDepth.assign(scope.size(), 0);
        g_gtd.folded.clear();
    }
    gtd_rebuild_visible();
    if(!(g_gtd.view == 3 && g_gtd.projectDrill < 0)) gtd_clamp_sel();
}

static void gtd_load() {
    ensure_dir_path(gtd_dir());
    JsonValue v = JsonValue::loadFromFile(gtd_file());
    if(v.isNull() || !v.has("tasks") || !v["tasks"].isArray()) {
        g_gtd.data = JsonValue::object();
        g_gtd.data.set("tasks", JsonValue::array());
    } else {
        g_gtd.data = v;
        // 清掉历史上损坏产生的 null 项
        auto &tasks = g_gtd.data["tasks"];
        int w = 0;
        for(int i = 0; i < (int)tasks.size(); ++i)
            if(!tasks[i].isNull()) tasks.elements[w++] = tasks[i];
        tasks.elements.resize(w);
    }
    if(!g_gtd.data.has("projects") || !g_gtd.data["projects"].isArray())
        g_gtd.data.set("projects", JsonValue::array());
    if(!g_gtd.data.has("contexts") || !g_gtd.data["contexts"].isArray())
        g_gtd.data.set("contexts", JsonValue::array());
    if(!g_gtd.data.has("tags") || !g_gtd.data["tags"].isArray())
        g_gtd.data.set("tags", JsonValue::array());
    g_gtd.view = 0;
    g_gtd.sel = 0;
    g_gtd.scroll = 0;
    g_gtd.mode = GtdMode::List;
    g_gtd.projectDrill = -1;
    g_gtd.detailIdx = -1;
    g_gtd.folded.clear();
    g_gtd.multiSel.clear();
    g_gtd.multiAnchor = -1;
    g_gtd.filterText.clear();
    g_gtd.filterContext.clear();
    g_gtd.filterTags.clear();
    gtd_rebuild();
}

// ── 归档 ─────────────────────────────────────────────────────────────────

static std::string gtd_current_month() {
    time_t now = time(nullptr);
    tm local {};
    localtime_r(&now, &local);
    char buf[16];
    strftime(buf, sizeof(buf), "%Y-%m", &local);
    return buf;
}

static void gtd_auto_archive() {
    std::string cur = gtd_current_month();
    if(g_gtd.data["lastArchive"].asString() == cur) return;
    ensure_dir_path(gtd_archive_dir());
    auto &tasks = g_gtd.data["tasks"];
    std::map<std::string, std::vector<int>> byMonth;
    for(int i = 0; i < (int)tasks.size(); ++i) {
        if(tasks[i]["status"].asString("todo") != "done") continue;
        std::string completed = tasks[i]["completed"].asString();
        if(completed.size() < 7) continue;
        std::string month = completed.substr(0, 7);
        if(month >= cur) continue;
        byMonth[month].push_back(i);
    }
    bool any = false;
    std::vector<int> removeIdx;
    for(auto &kv : byMonth) {
        std::string path = gtd_archive_dir() + "/" + kv.first + ".json";
        JsonValue arc = JsonValue::loadFromFile(path);
        if(arc.isNull() || !arc.has("tasks") || !arc["tasks"].isArray()) {
            arc = JsonValue::object();
            arc.set("tasks", JsonValue::array());
            arc.set("archiveDate", kv.first);
        }
        for(int idx : kv.second) arc["tasks"].pushBack(tasks[idx]);
        JsonValue::saveToFile(path, arc);
        for(int idx : kv.second) removeIdx.push_back(idx);
        any = true;
    }
    std::sort(removeIdx.rbegin(), removeIdx.rend());
    for(int idx : removeIdx)
        if(idx >= 0 && idx < (int)tasks.elements.size())
            tasks.elements.erase(tasks.elements.begin() + idx);
    g_gtd.data.set("lastArchive", cur);
    if(any) gtd_save();
}

static void gtd_load_archive_months() {
    g_gtd.archiveMonths.clear();
    g_gtd.archiveCounts.clear();
    ensure_dir_path(gtd_archive_dir());
    DIR *d = opendir(gtd_archive_dir().c_str());
    if(!d) return;
    struct dirent *e;
    while((e = readdir(d)) != nullptr) {
        std::string name = e->d_name;
        if(name.size() != 12 || name.substr(7) != ".json") continue;
        if(name[4] != '-') continue;
        JsonValue arc = JsonValue::loadFromFile(gtd_archive_dir() + "/" + name);
        int n = 0;
        if(!arc.isNull() && arc["tasks"].isArray()) n = (int)arc["tasks"].size();
        g_gtd.archiveMonths.push_back(name.substr(0, 7));
        g_gtd.archiveCounts.push_back(n);
    }
    closedir(d);
    // 文件名形如 YYYY-MM,按月份降序(新的在前)
    for(size_t i = 0; i + 1 < g_gtd.archiveMonths.size(); ++i)
        for(size_t j = i + 1; j < g_gtd.archiveMonths.size(); ++j)
            if(g_gtd.archiveMonths[j] > g_gtd.archiveMonths[i]) {
                std::swap(g_gtd.archiveMonths[i], g_gtd.archiveMonths[j]);
                std::swap(g_gtd.archiveCounts[i], g_gtd.archiveCounts[j]);
            }
}

static void gtd_load_archive_month(const std::string &month) {
    g_gtd.archiveTasks.clear();
    JsonValue arc = JsonValue::loadFromFile(gtd_archive_dir() + "/" + month + ".json");
    if(arc.isNull() || !arc["tasks"].isArray()) return;
    for(int i = 0; i < (int)arc["tasks"].size(); ++i) g_gtd.archiveTasks.push_back(arc["tasks"][i]);
}

static std::string gtd_export_md() {
    std::string md = "# 写作计划\n\n";
    auto &tasks = g_gtd.data["tasks"];
    if(!tasks.isArray()) return md;
    for(int i = 0; i < (int)tasks.size(); ++i) {
        auto &t = tasks[i];
        std::string status = t["status"].asString("todo");
        std::string pri = t["priority"].asString();
        const char *mark = "[ ]";
        if(status == "doing") mark = "[>]";
        else if(status == "done") mark = "[x]";
        else if(status == "waiting") mark = "[~]";
        md += "- " + std::string(mark) + " " + t["title"].asString();
        if(!pri.empty()) md += " **" + pri + "**";
        md += "\n";
    }
    return md;
}

static std::string outline_dir() {
    return home_dir() + "/.pjournal-lvgl/outline";
}

static std::string inspiration_file() {
    return outline_dir() + "/inspiration.json";
}

static void inspiration_normalize() {
    if(g_inspiration_data.isNull() || !g_inspiration_data.has("items") || !g_inspiration_data["items"].isArray()) {
        g_inspiration_data = JsonValue::object();
        g_inspiration_data.set("items", JsonValue::array());
    }
}

static void inspiration_save() {
    ensure_dir_path(outline_dir());
    JsonValue::saveToFile(inspiration_file(), g_inspiration_data);
}

static std::string ascii_lower(std::string s) {
    for(char &c : s) if(c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return s;
}

static void inspiration_rebuild() {
    inspiration_normalize();
    g_inspiration_filtered.clear();
    auto &items = g_inspiration_data["items"];
    std::string q = ascii_lower(g_inspiration_query);
    for(int i = 0; i < (int)items.size(); ++i) {
        if(q.empty()) {
            g_inspiration_filtered.push_back(i);
            continue;
        }
        std::string text = ascii_lower(items[i]["content"].asString() + " " + items[i]["keywords"].asString());
        if(text.find(q) != std::string::npos) g_inspiration_filtered.push_back(i);
    }
    if(g_inspiration_sel >= (int)g_inspiration_filtered.size()) g_inspiration_sel = (int)g_inspiration_filtered.size() - 1;
    if(g_inspiration_sel < 0) g_inspiration_sel = 0;
}

static void inspiration_load() {
    ensure_dir_path(outline_dir());
    g_inspiration_data = JsonValue::loadFromFile(inspiration_file());
    inspiration_rebuild();
}

static int inspiration_selected_item_index() {
    if(g_inspiration_filtered.empty()) return -1;
    if(g_inspiration_sel < 0 || g_inspiration_sel >= (int)g_inspiration_filtered.size()) return -1;
    return g_inspiration_filtered[g_inspiration_sel];
}

static std::string utf8_preview(const std::string &s, int max_chars) {
    size_t pos = 0;
    int chars = 0;
    while(pos < s.size() && chars < max_chars) {
        unsigned char c = (unsigned char)s[pos];
        size_t n = 1;
        if((c & 0xE0) == 0xC0) n = 2;
        else if((c & 0xF0) == 0xE0) n = 3;
        else if((c & 0xF8) == 0xF0) n = 4;
        if(pos + n > s.size()) break;
        pos += n;
        ++chars;
    }
    std::string out = s.substr(0, pos);
    if(pos < s.size()) out += "...";
    return out;
}

// UTF-8 串的第一个字符。状态栏里输入法名只要头一个字:雾凇拼音 → 雾、永码 → 永。
static std::string utf8_first_char(const std::string &s) {
    if(s.empty()) return std::string();
    unsigned char c = (unsigned char)s[0];
    size_t n = 1;
    if((c & 0xE0) == 0xC0) n = 2;
    else if((c & 0xF0) == 0xE0) n = 3;
    else if((c & 0xF8) == 0xF0) n = 4;
    if(n > s.size()) n = 1;
    return s.substr(0, n);
}

static std::string outline_project_dir(const std::string &name) {
    return outline_dir() + "/" + name;
}

static std::string outline_project_file(const std::string &name) {
    return outline_project_dir(name) + "/project.json";
}

static bool safe_project_name(const std::string &name) {
    return !name.empty() && name.find('/') == std::string::npos && name.find("..") == std::string::npos;
}

static void outline_list_projects() {
    ensure_dir_path(outline_dir());
    g_ol.projects.clear();
    DIR *d = opendir(outline_dir().c_str());
    if(!d) return;
    dirent *de = nullptr;
    while((de = readdir(d)) != nullptr) {
        std::string name = de->d_name;
        if(name == "." || name == ".." || !safe_project_name(name)) continue;
        if(file_exists(outline_project_file(name))) g_ol.projects.push_back(name);
    }
    closedir(d);
    std::sort(g_ol.projects.begin(), g_ol.projects.end());
    if(g_ol.sel >= (int)g_ol.projects.size()) g_ol.sel = (int)g_ol.projects.size() - 1;
    if(g_ol.sel < 0) g_ol.sel = 0;
}

static void outline_normalize() {
    outline_normalize_data(g_ol.data);
}

static void outline_load_project(const std::string &name) {
    g_ol.project = name;
    g_ol.data = JsonValue::loadFromFile(outline_project_file(name));
    outline_normalize();
}

static void outline_save() {
    if(g_ol.project.empty()) return;
    ensure_dir_path(outline_project_dir(g_ol.project));
    JsonValue::saveToFile(outline_project_file(g_ol.project), g_ol.data);
}

static JsonValue &outline_nodes() { return g_ol.data["nodes"]; }

static bool outline_has_children(int idx) {
    return outline_has_children(outline_nodes(), idx);
}

static std::string outline_tree_prefix(int idx) {
    return outline_tree_prefix(outline_nodes(), idx);
}

// 折叠 + 标签筛选 + 文本筛选后的可见节点下标。
static void outline_rebuild_filter() {
    g_ol.filtered = outline_filter_nodes(outline_nodes(), g_ol.folded, g_ol.filterTags, g_ol.filterText);
    if(g_ol.sel >= (int)g_ol.filtered.size()) g_ol.sel = (int)g_ol.filtered.size() - 1;
    if(g_ol.sel < 0) g_ol.sel = 0;
}

static int outline_cur_node() {
    if(g_ol.sel < 0 || g_ol.sel >= (int)g_ol.filtered.size()) return -1;
    return g_ol.filtered[g_ol.sel];
}

static void outline_build_tags() {
    g_ol.tagList.clear();
    auto add = [](const std::string &t) {
        if(t.empty()) return;
        for(auto &x : g_ol.tagList)
            if(x == t) return;
        g_ol.tagList.push_back(t);
    };
    if(g_ol.data.has("tags") && g_ol.data["tags"].isArray()) {
        auto &a = g_ol.data["tags"];
        for(int i = 0; i < (int)a.size(); ++i) add(a[i].asString());
    }
    auto &n = outline_nodes();
    for(int i = 0; i < (int)n.size(); ++i) {
        if(!n[i].has("tags")) continue;
        auto &tt = n[i]["tags"];
        if(tt.isArray())
            for(int j = 0; j < (int)tt.size(); ++j) add(tt[j].asString());
    }
    std::sort(g_ol.tagList.begin(), g_ol.tagList.end());
}

static std::string outline_content_path(const std::string &file) {
    return outline_project_dir(g_ol.project) + "/" + file;
}

static std::string outline_ensure_content_file(const std::string &file) {
    ensure_dir_path(outline_project_dir(g_ol.project));
    std::string p = outline_content_path(file);
    FILE *f = fopen(p.c_str(), "rb");
    if(f) fclose(f);
    else { f = fopen(p.c_str(), "w"); if(f) fclose(f); }
    return p;
}

static std::string outline_read_file(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if(!f) return "";
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if(sz <= 0) { fclose(f); return ""; }
    if(sz > 256 * 1024) sz = 256 * 1024;
    std::string c((size_t)sz, '\0');
    size_t rd = fread(&c[0], 1, (size_t)sz, f);
    fclose(f);
    c.resize(rd);
    return c;
}

static const char *k_outline_status[] = {"draft", "active", "done", "revise"};
static const char *k_outline_status_disp[] = {"草稿", "进行中", "已完成", "待修改"};
static const char *k_outline_status_sym[] = {"○", "◐", "●", "✎"};
static const int k_outline_status_count = 4;

static int outline_status_index(const std::string &s) {
    for(int i = 0; i < k_outline_status_count; ++i)
        if(s == k_outline_status[i]) return i;
    return 0;
}

static bool outline_is_bookmarked(const std::string &id) {
    auto &bm = g_ol.data["bookmarks"];
    if(!bm.isArray()) return false;
    for(int i = 0; i < (int)bm.size(); ++i)
        if(bm[i]["id"].asString() == id) return true;
    return false;
}

static std::string outline_export_md() {
    if(g_ol.project.empty()) return "# 大纲\n";
    std::string md = "# " + g_ol.project + "\n\n";
    auto &n = outline_nodes();
    for(int i = 0; i < (int)n.size(); ++i) {
        int lvl = n[i]["level"].asInt(0);
        std::string prefix;
        for(int j = 0; j <= lvl && j < 6; ++j) prefix += "#";
        md += prefix + " " + n[i]["title"].asString() + "\n";
        std::string file = n[i]["file"].asString();
        if(!file.empty()) {
            std::string content = outline_read_file(outline_content_path(file));
            if(!content.empty()) md += "\n" + content + "\n\n";
        }
    }
    return md;
}

static void outline_delete_project_dir(const std::string &name) {
    std::string dir = outline_project_dir(name);
    DIR *d = opendir(dir.c_str());
    if(d) {
        dirent *de = nullptr;
        while((de = readdir(d)) != nullptr) {
            std::string fn = de->d_name;
            if(fn == "." || fn == "..") continue;
            remove((dir + "/" + fn).c_str());
        }
        closedir(d);
    }
    remove(dir.c_str());
}

static void outline_remove_file(const std::string &project, const std::string &file) {
    if(file.empty() || project.empty()) return;
    remove((outline_project_dir(project) + "/" + file).c_str());
}

static void apply_theme_values() {
    const ThemeDef &t = *theme_def(g_settings.theme());
    g_theme = {lv_color_hex(t.bg),    lv_color_hex(t.fg),       lv_color_hex(t.muted),
               lv_color_hex(t.accent), lv_color_hex(t.heading), lv_color_hex(t.heading2),
               lv_color_hex(t.heading3), lv_color_hex(t.code_bg), lv_color_hex(t.code_fg),
               lv_color_hex(t.link), lv_color_hex(t.quote),   lv_color_hex(t.marker),
               lv_color_hex(t.deco)};
}

static void base_style(lv_obj_t *obj) {
    lv_obj_set_style_bg_color(obj, g_theme.bg, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(obj, g_theme.fg, 0);
    lv_obj_set_style_border_color(obj, g_theme.fg, 0);
    lv_obj_set_style_outline_width(obj, 0, 0);
}

// root 的界面字体只挂在 g_style 上。词典/浮墨等屏会清掉 root 的样式,
// 回到主界面重绘时得把 g_style 重新挂上,否则标签继承不到字体,中文变豆腐块。
static void apply_root_style() {
    if(!g_root) return;
    lv_obj_remove_style_all(g_root);
    lv_obj_add_style(g_root, &g_style, 0);
}

static constexpr int k_ui_ref_font = 27;

static int ui_px(int v) {
    if(v == 0 || v == LV_SIZE_CONTENT) return v;
    int n = v * g_settings.ui_font_size();
    return v > 0 ? (n + k_ui_ref_font / 2) / k_ui_ref_font
                 : (n - k_ui_ref_font / 2) / k_ui_ref_font;
}

static int ui_line_h() {
    int lh = lv_font_get_line_height(g_ui_font ? g_ui_font : LV_FONT_DEFAULT);
    return lh < 12 ? 12 : lh;
}

static lv_obj_t *label_raw(lv_obj_t *parent, const std::string &text, int x, int y,
                           int w = LV_SIZE_CONTENT, int h = LV_SIZE_CONTENT) {
    lv_obj_t *obj = lv_label_create(parent);
    lv_label_set_text(obj, text.c_str());
    lv_label_set_long_mode(obj, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(obj, x, y);
    if(h != LV_SIZE_CONTENT) {
        int min_h = ui_line_h() + 2;
        if(h < min_h) h = min_h;
    }
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_text_color(obj, g_theme.fg, 0);
    // 内容比框略高时 LVGL 默认会在右/下画滚动条,这里一律不要
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, const std::string &text, int x, int y,
                       int w = LV_SIZE_CONTENT, int h = LV_SIZE_CONTENT) {
    if(h != LV_SIZE_CONTENT) h = ui_px(h);
    return label_raw(parent, text, x, ui_px(y), w, h);
}

static int screen_w() {
    lv_display_t *disp = lv_display_get_default();
    return disp ? lv_display_get_horizontal_resolution(disp) : 1024;
}

static int screen_h() {
    lv_display_t *disp = lv_display_get_default();
    return disp ? lv_display_get_vertical_resolution(disp) : 600;
}

static lv_obj_t *box_raw(lv_obj_t *parent, int x, int y, int w, int h, bool selected = false) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, 0, 0);
    lv_obj_set_style_border_width(obj, selected ? 3 : 1, 0);
    lv_obj_set_style_border_color(obj, g_theme.fg, 0);
    lv_obj_set_style_bg_color(obj, selected ? g_theme.fg : g_theme.bg, 0);
    lv_obj_set_style_text_color(obj, selected ? g_theme.bg : g_theme.fg, 0);
    lv_obj_set_style_pad_all(obj, 4, 0);
    // 子控件比内容区略大是常态,不要让 LVGL 画出右/下滚动条
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, bool selected = false) {
    return box_raw(parent, x, ui_px(y), w, ui_px(h), selected);
}

// 图标字体(Nerd Font)的 PUA 字形在字宽里基本靠左,照字宽居中会让墨迹整体偏右;
// 有些字形(如键盘)的墨迹还比字宽宽,按内容自适应尺寸会被 LVGL 裁掉一截。
// 所以标签铺满整个图标框、文字居中,再按字形墨迹盒(ofs_x/box_w)补一次偏移。
static void center_ink(lv_obj_t *lbl, const char *txt) {
    int dx = 0;
    const lv_font_t *f = lv_obj_get_style_text_font(lbl, LV_PART_MAIN);
    if(f && txt && *txt) {
        uint32_t idx = 0;
        uint32_t cp = lv_text_encoded_next(txt, &idx);
        lv_font_glyph_dsc_t dsc {};
        if(lv_font_get_glyph_dsc(f, &dsc, cp, 0) && dsc.box_w)
            dx = (int)dsc.adv_w / 2 - dsc.ofs_x - dsc.box_w / 2;
    }
    lv_obj_align(lbl, LV_ALIGN_CENTER, dx, 0);
}

static void set_status(const std::string &left, const std::string &right = "") {
    if(!g_status) return;
    lv_label_set_text(g_status, left.c_str());
    // 右侧是输入法/电池这类常驻内容,单独传 right 时才覆盖,免得临时提示把它抹掉
    if(g_status_right && !right.empty()) lv_label_set_text(g_status_right, right.c_str());
}

// 状态栏高度跟着 UI 字体走,换字号也不会把字的下半截切掉
static int status_bar_h() {
    int lh = lv_font_get_line_height(g_ui_font ? g_ui_font : LV_FONT_DEFAULT);
    if(lh < 16) lh = 16;
    return lh + 8;
}
static int status_bar_y() { return screen_h() - 4 - status_bar_h(); }
// 正文能占到的最下边(状态栏上方再留一点空白)
static int chrome_bottom() { return status_bar_y() - 4; }

static int visible_rows_from(int top_y, int row_h, int min_rows = 1) {
    int rows = (chrome_bottom() - ui_px(top_y)) / ui_px(row_h);
    return rows < min_rows ? min_rows : rows;
}

struct DlgLine {
    std::string text;
    bool muted;
};

static lv_obj_t *dialog_box(const std::vector<DlgLine> &lines) {
    int w = ui_px(400);
    if(w < 400) w = 400;
    if(w > screen_w() - ui_px(40)) w = screen_w() - ui_px(40);
    int lh = ui_line_h();
    int gap = ui_px(6);
    int pad = ui_px(10);
    int h = pad * 2 + (int)lines.size() * (lh + gap);
    lv_obj_t *dlg = box_raw(g_root, (screen_w() - w) / 2, (chrome_bottom() - h) / 2, w, h, false);
    lv_obj_set_style_bg_color(dlg, g_theme.bg, 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    for(size_t i = 0; i < lines.size(); ++i) {
        lv_obj_t *t = label_raw(dlg, lines[i].text, ui_px(8), pad + (int)i * (lh + gap),
                                w - ui_px(16), lh + 2);
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
        if(lines[i].muted) lv_obj_set_style_text_color(t, g_theme.muted, 0);
    }
    lv_obj_move_foreground(dlg);
    return dlg;
}

// The UI chrome keeps one fixed face so menus, status bar and calendar stay
// visually stable; the 字体 setting only swaps the editor's text font.
static const char *k_ui_font_name = "Go-LavaPropo-NF-R.ttf";

static std::string ui_font_path() {
    std::string p = home_dir() + "/.fonts/" + k_ui_font_name;
    if(g_fonts.supports_cjk(p)) return p;
    for(const auto &f : g_fonts.fonts()) {
        if(f.name == k_ui_font_name) return f.path;
    }
    return std::string();
}

struct MainChrome {
    int stats_y;
    int sep_y;
    int icon_y;
    int icon_h;
    int hint_y;
};

static int main_icon_h() {
    int h = ui_px(76);
    int cap = screen_h() / 8;
    return h > cap ? cap : h;
}

static int main_icon_font_size() {
    int n = main_icon_h() - ui_px(16);
    return n < 20 ? 20 : n;
}

static MainChrome main_chrome() {
    MainChrome c {};
    c.icon_h = main_icon_h();
    int hint_h = ui_px(34);
    int stats_h = ui_px(32);
    c.hint_y = chrome_bottom() - hint_h;
    c.icon_y = c.hint_y - ui_px(10) - c.icon_h;
    c.sep_y = c.icon_y - ui_px(10);
    c.stats_y = c.sep_y - ui_px(8) - stats_h;
    return c;
}

static void main_cal_band(int &top, int &bot) {
    top = ui_px(62);
    bot = main_chrome().stats_y - ui_px(12);
}

static int calendar_font_size() {
    int top = 0, bot = 0;
    main_cal_band(top, bot);
    int size = (bot - top) / 7 - 3;
    int cap = g_settings.ui_font_size();
    if(size > cap) size = cap;
    if(size < 12) size = 12;
    return size;
}

void app_ui_reload_font() {
    std::string ui_path = ui_font_path();
    if(!g_fonts.supports_cjk(ui_path)) ui_path = g_fonts.default_font_path();
    g_ui_font = g_fonts.load(ui_path, g_settings.ui_font_size());
    g_icon_font = g_fonts.load(ui_path, main_icon_font_size());
    g_term_icon_font = g_fonts.load(ui_path, main_icon_font_size() * 5 / 4);
    g_cal_font = g_fonts.load(ui_path, calendar_font_size());
    g_ime_font = g_fonts.load(ui_path, g_settings.ime_font_size());
    // 候选分页是按字形宽度算好的,字号一换就得作废重排
    g_linux_ime.set_display_width(0);

    std::string editor_path = g_settings.font_file();
    if(editor_path.empty() || !g_fonts.supports_cjk(editor_path)) editor_path = g_fonts.default_font_path();
    int esize = g_settings.font_size();
    g_editor_font = g_fonts.load(editor_path, esize);
    // 粗体/斜体各自可指一个真字体;留空就用伪粗体/伪斜体。
    std::string bold_path = g_settings.font_bold_file();
    std::string italic_path = g_settings.font_italic_file();
    g_editor_bold_font = bold_path.empty() ? nullptr : g_fonts.load_styled(bold_path, esize, FontStyle::Bold);
    // 指定了斜体字体就原样用该字面,不再叠加斜切;只有没指定时才合成伪斜体。
    g_editor_italic_font = italic_path.empty() ? nullptr : g_fonts.load_styled(italic_path, esize, FontStyle::Normal);
    g_editor_faux_italic = g_editor_italic_font ? nullptr : g_fonts.load_styled(editor_path, esize, FontStyle::Italic);
    // 粗体/斜体多半是拉丁字体,不含中日韩,缺字得往下回退,否则混排里的中文变成豆腐块。
    // 有真斜体字体时缺字退回正文字体(不再用伪斜体);伪粗体没有对应的字体对象
    // (靠描两遍实现),粗体只能退回正文字体,中文不加粗。
    // 两者的下一跳都是 FontManager 挂的符号回退,整条链不断。
    if(g_editor_font) {
        if(g_editor_bold_font && g_editor_bold_font != g_editor_font)
            g_editor_bold_font->fallback = g_editor_font;
        if(g_editor_italic_font && g_editor_italic_font != g_editor_font)
            g_editor_italic_font->fallback = g_editor_font;
    }

    lv_font_t *font = g_ui_font ? g_ui_font : g_editor_font;
    g_current_font = font;
    lv_style_reset(&g_style);
    lv_style_init(&g_style);
    lv_style_set_bg_color(&g_style, g_theme.bg);
    lv_style_set_bg_opa(&g_style, LV_OPA_COVER);
    lv_style_set_text_color(&g_style, g_theme.fg);
    if(font) lv_style_set_text_font(&g_style, font);
    // 浮墨屏自己管 root 样式,别在这时候抢过去。
    if(g_screen != Screen::Flomo) apply_root_style();
}

void app_ui_reload_theme() {
    apply_theme_values();
    app_ui_reload_font();
    render();
}

static void clear_root() {
    if(dictapp::quick_active()) {
        dictapp::quick_close();
        g_linux_ime.set_active(g_quick_dict_ime_saved);
    }
    lv_obj_clean(g_root);
    g_status = nullptr;
    g_status_right = nullptr;
    g_editor = nullptr;
    g_prompt_label = nullptr;
    g_file_panel = nullptr;
    g_setting_text = nullptr;
    g_gtd.input = nullptr;
    g_ol.input = nullptr;
    g_wifi_password = nullptr;
    g_inspiration_text = nullptr;
    g_dict_text = nullptr;
    g_ime_bar = nullptr;
    g_ime_mode = nullptr;
    g_ime_head = nullptr;
    g_ime_rule = nullptr;
    g_ime_cands = nullptr;
    g_search_panel = nullptr;
    g_search_input = nullptr;
    g_search_replace = nullptr;
    g_search_focus_rep = false;
    g_search_matches.clear();
    g_search_cur = -1;
    g_search_last_term.clear();
    g_search_last_text.clear();
    g_polish_panel = nullptr;
    g_polish_preview = nullptr;
    g_polish_instr = nullptr;
    g_polish_instr_mode = false;
    g_polish_waiting = false;
    g_ai_chat.panel = nullptr;
    g_ai_chat.side = nullptr;
    g_ai_chat.view = nullptr;
    g_ai_chat.input = nullptr;
    g_ai_chat.hint = nullptr;
    g_ai_chat.content = nullptr;
    g_ai_chat.io_parent = nullptr;
    g_ai_chat.labels.clear();
    g_ai_chat.rules.clear();
    g_ai_chat.boxes.clear();
    g_ai_chat.dots.clear();
    g_ai_chat.waves.clear();
    g_ai_chat.open = false;
    g_ai_chat.pending = false;
    g_ai_chat.fullscreen = false;
    g_md_view = nullptr;
    g_md_content = nullptr;
    g_md_caret = nullptr;
    g_focus_dim[0] = nullptr;
    g_focus_dim[1] = nullptr;
    g_md_focus_band_on = false;
    g_md_caret_line_top = -1;
    g_md_caret_line_pitch = 0;
    g_md_labels.clear();
    g_md_rules.clear();
    g_md_sel_rects.clear();
    g_md_box_rects.clear();
    g_md_dot_rects.clear();
    g_md_wave_rects.clear();
    g_ro_view = nullptr;
    g_ro_content = nullptr;
    g_ro_labels.clear();
    g_ro_rules.clear();
    g_viewer_line_y.clear();
    g_vt_view = nullptr;
    g_vt_caret = nullptr;
    vt_guides_release();
    g_editor_exit_dlg = nullptr;
    g_quit_dlg = nullptr;
    g_quit_asking = false;
    g_bl_osd = nullptr;
    g_bl_osd_fill = nullptr;
    g_bl_osd_pct = nullptr;
    g_vt_cols.clear();
    g_vt_marks.clear();
    g_vt_cells.clear();
    g_vt_prompt_cols.clear();
    g_vt_col_txt.clear();
    g_vt_cell_txt.clear();
    g_vt_prompt_txt.clear();
    g_vt_box_rects.clear();
    g_vt_deco_rects.clear();
    // 离屏重建时把长文缓存和池容量真正还回去,别让大文档留下的缓冲常驻。
    std::vector<std::string>().swap(g_vt_col_txt);
    std::vector<std::string>().swap(g_vt_cell_txt);
    std::vector<std::string>().swap(g_vt_prompt_txt);
    std::vector<lv_area_t>().swap(g_vt_box_rects);
    std::vector<lv_area_t>().swap(g_vt_deco_rects);
    g_vt_data = VerticalData{};
    g_vt_doc = MdDoc{};
    g_ro_cache = RoCache{};
    std::vector<int>().swap(g_viewer_line_y);
    g_ed_sel_anchor = -1;
    apply_root_style();
    base_style(g_root);
}

// right 非空时在状态栏右侧另起一个靠右对齐的标签(如输入法状态 + 电池)
static void draw_status_bar(const std::string &left = "", bool align_right = false,
                            const std::string &right = "") {
    int y = status_bar_y();
    int h = status_bar_h();
    g_status = label_raw(g_root, left, 8, y, screen_w() - 16, h);
    lv_obj_set_style_text_align(g_status, align_right ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_border_width(g_status, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(g_status, LV_BORDER_SIDE_TOP, LV_PART_MAIN);
    lv_obj_set_style_pad_top(g_status, 4, 0);
    g_status_right = nullptr;
    if(!right.empty()) {
        g_status_right = label_raw(g_root, right, 8, y, screen_w() - 16, h);
        lv_obj_set_style_text_align(g_status_right, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_pad_top(g_status_right, 4, 0);
    }
}

static lv_obj_t *active_textarea() {
    if(dictapp::quick_active()) {
        if(lv_obj_t *qta = dictapp::quick_textarea()) return qta;
    }
    if(g_ai_chat.input) return g_ai_chat.input;
    if(g_polish_instr) return g_polish_instr;
    if(g_search_input) return g_search_input;
    if(g_gtd.input) return g_gtd.input;
    if(g_ol.input) return g_ol.input;
    if(g_inspiration_text) return g_inspiration_text;
    if(g_dict_text) return g_dict_text;
    if(g_setting_text) return g_setting_text;
    if(g_wifi_password) return g_wifi_password;
    if(g_editor) return g_editor;
    return nullptr;
}

static const lv_font_t *active_text_font(lv_obj_t *ta) {
    if(ta && ta == g_editor && g_editor_font) return g_editor_font;
    if(g_ui_font) return g_ui_font;
    if(g_current_font) return g_current_font;
    return LV_FONT_DEFAULT;
}

static const lv_font_t *ime_font() {
    if(g_ime_font) return g_ime_font;
    if(g_ui_font) return g_ui_font;
    return LV_FONT_DEFAULT;
}

// 候选条按像素宽度分页要好 IME 自己知道每个候选用当前字体占多宽
static int ime_measure_width(const char *text) {
    if(!text) return 0;
    return (int)lv_text_get_width(text, (uint32_t)strlen(text), ime_font(), 0);
}

// 横排一页固定 5 个候选,和 fcitx5+rime 的策略一致(rime 的 menu/page_size);
// 内置输入法和 yong 也按这个数分页,不再按像素宽度自己裁。
static constexpr int kImeCandPerPage = 5;
static constexpr int kImePad = 6;        // 框内边距,和 create_ime_bar 的 pad_all 一致
static constexpr int kImeRuleGap = 3;    // 分隔线上下各留的空隙
static constexpr int kImeRuleH = 1;
static constexpr int kImeHeadGap = 6;    // 模式前缀与编码之间的空隙

// 候选条行高跟着输入法字号走,字号调大也不会切掉下半截
static int ime_line_h() {
    int lh = lv_font_get_line_height(ime_font());
    return lh < 12 ? 12 : lh;
}

// 候选行高: 比编码行略高一点,给圆角高亮底色上下留余量
static int ime_cand_row_h() { return ime_line_h() + 4; }

// 框高 = 内边距 + 编码行 + 分隔线 + 候选块(cand_h 像素,横排一行、竖排满页)
static int ime_bar_h(int cand_h = 0) {
    if(cand_h <= 0) cand_h = ime_cand_row_h();
    return kImePad * 2 + ime_line_h() + kImeRuleGap * 2 + kImeRuleH + cand_h;
}

// 候选框是「编码一行、分隔线、候选一行」三块拼的,这里造齐三块,后面只改尺寸和文本。
static void create_ime_bar() {
    if(g_ime_bar) return;
    int h = ime_bar_h();
    g_ime_bar = box_raw(g_root, 8, chrome_bottom() - h, 120, h);
    lv_obj_set_style_radius(g_ime_bar, 10, 0);
    lv_obj_set_style_pad_all(g_ime_bar, kImePad, 0);
    // code_bg 在暗色主题里是亮黄色(配合黑色 code_fg),直接当候选框底色会让白字看不清;
    // 改用 bg 混一点 fg,各主题下都保持和正文同级的高对比,又比纯底色亮一层。
    lv_obj_set_style_bg_color(g_ime_bar, lv_color_mix(g_theme.fg, g_theme.bg, 24), 0);
    lv_obj_set_style_border_color(g_ime_bar, g_theme.muted, 0);
    lv_obj_set_style_border_opa(g_ime_bar, LV_OPA_60, 0);
    lv_obj_set_style_shadow_width(g_ime_bar, 10, 0);
    lv_obj_set_style_shadow_color(g_ime_bar, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_opa(g_ime_bar, LV_OPA_50, 0);
    lv_obj_set_style_shadow_ofs_y(g_ime_bar, 2, 0);

    g_ime_mode = lv_label_create(g_ime_bar);
    g_ime_head = lv_label_create(g_ime_bar);
    for(lv_obj_t *l : {g_ime_mode, g_ime_head}) {
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_font(l, ime_font(), 0);
        lv_obj_set_style_text_letter_space(l, 0, 0);
        lv_obj_set_style_text_line_space(l, 0, 0);
        lv_obj_set_style_pad_all(l, 0, 0);
        lv_obj_remove_flag(l, LV_OBJ_FLAG_SCROLLABLE);
    }
    lv_obj_set_style_text_color(g_ime_mode, g_theme.muted, 0);
    lv_obj_set_style_text_color(g_ime_head, g_theme.accent, 0);
    // 候选块是透明容器,每次排版往里放候选标签: 当前候选要套圆角矩形底色,
    // 单个 label 画不出来,得按候选拆成子对象。
    g_ime_cands = lv_obj_create(g_ime_bar);
    lv_obj_set_style_bg_opa(g_ime_cands, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_ime_cands, 0, 0);
    lv_obj_set_style_radius(g_ime_cands, 0, 0);
    lv_obj_set_style_pad_all(g_ime_cands, 0, 0);
    lv_obj_remove_flag(g_ime_cands, LV_OBJ_FLAG_SCROLLABLE);

    g_ime_rule = lv_obj_create(g_ime_bar);
    lv_obj_set_style_radius(g_ime_rule, 0, 0);
    lv_obj_set_style_border_width(g_ime_rule, 0, 0);
    lv_obj_set_style_pad_all(g_ime_rule, 0, 0);
    lv_obj_set_style_bg_color(g_ime_rule, g_theme.muted, 0);
    lv_obj_set_style_bg_opa(g_ime_rule, LV_OPA_50, 0);
    lv_obj_remove_flag(g_ime_rule, LV_OBJ_FLAG_SCROLLABLE);
}

// 三块的摆放:编码行贴顶、分隔线接着、候选块占下面 cand_h 像素。坐标相对框的内容区
// (内边距之内),所以从 0 起。mode_w 是模式前缀实际占的宽度,为 0 时前缀藏起来。
static void ime_bar_place(int content_w, int cand_h, int mode_w) {
    int lh = ime_line_h();
    if(mode_w > 0) {
        lv_obj_clear_flag(g_ime_mode, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(g_ime_mode, 0, 0);
        lv_obj_set_size(g_ime_mode, mode_w, lh);
    } else {
        lv_obj_add_flag(g_ime_mode, LV_OBJ_FLAG_HIDDEN);
    }
    int head_x = mode_w > 0 ? mode_w + kImeHeadGap : 0;
    lv_obj_set_pos(g_ime_head, head_x, 0);
    lv_obj_set_size(g_ime_head, content_w > head_x ? content_w - head_x : 0, lh);
    int ry = lh + kImeRuleGap;
    lv_obj_set_pos(g_ime_rule, 0, ry);
    lv_obj_set_size(g_ime_rule, content_w, kImeRuleH);
    lv_obj_set_pos(g_ime_cands, 0, ry + kImeRuleH + kImeRuleGap);
    lv_obj_set_size(g_ime_cands, content_w, cand_h);
}

static constexpr int kImeCandGap = 10;    // 横排候选之间的空隙(像素)
static constexpr int kImeHiPadX = 4;      // 当前候选高亮底色的左右内边距
static constexpr int kImeHiRadius = 6;    // 当前候选高亮底色的圆角半径

// 候选容器里放一条候选(占满 row_h 高的行);hi 时套 accent 圆角矩形底色,文字用主题底色
static void ime_cand_item(lv_obj_t *parent, const std::string &text, int x, int y,
                          int w, int row_h, bool hi) {
    const int lh = ime_line_h();
    const int ly = y + (row_h - lh) / 2;
    lv_obj_t *l;
    if(hi) {
        lv_obj_t *pill = lv_obj_create(parent);
        lv_obj_set_pos(pill, x, y);
        lv_obj_set_size(pill, w, row_h);
        lv_obj_set_style_radius(pill, kImeHiRadius, 0);
        lv_obj_set_style_border_width(pill, 0, 0);
        lv_obj_set_style_bg_color(pill, g_theme.accent, 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_all(pill, 0, 0);
        lv_obj_remove_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
        l = lv_label_create(pill);
        lv_obj_set_pos(l, kImeHiPadX, (row_h - lh) / 2);
        lv_label_set_text(l, text.c_str());
        lv_obj_set_size(l, w - kImeHiPadX * 2, lh);
        lv_obj_set_style_text_color(l, g_theme.bg, 0);
    } else {
        l = lv_label_create(parent);
        lv_obj_set_pos(l, x, ly);
        lv_label_set_text(l, text.c_str());
        lv_obj_set_size(l, w, lh);
        lv_obj_set_style_text_color(l, g_theme.fg, 0);
    }
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(l, ime_font(), 0);
    lv_obj_set_style_text_letter_space(l, 0, 0);
    lv_obj_set_style_text_line_space(l, 0, 0);
    lv_obj_set_style_pad_all(l, 0, 0);
    lv_obj_remove_flag(l, LV_OBJ_FLAG_SCROLLABLE);
}

static std::string editor_status_text() {
    std::string mode;
    if(g_quick_slot >= 0) mode = "快捷编辑 " + std::to_string(g_quick_slot) + ".txt";
    else if(!g_file_edit_path.empty()) {
        size_t slash = g_file_edit_path.find_last_of('/');
        mode = "文件 " + (slash == std::string::npos ? g_file_edit_path : g_file_edit_path.substr(slash + 1));
    }
    else if(!g_ol.editPath.empty()) mode = "大纲文件 " + g_ol.project;
    else if(g_template_journal && g_edit_file.empty()) mode = "模板日记";
    else if(g_edit_file.empty()) mode = g_prompt.empty() ? "自由写作" : "提示写作";
    else mode = "编辑 " + g_edit_file;
    return mode;
}

static void file_panel_reload(const std::string &prefer = "") {
    auto &p = g_file_panel_state;
    p.entries = file_edit_entries();
    if(p.entries.empty()) {
        file_edit_ensure_default();
        p.entries = file_edit_entries();
    }
    std::string wanted = prefer;
    if(wanted.empty() && !g_file_edit_path.empty()) {
        size_t slash = g_file_edit_path.find_last_of('/');
        wanted = slash == std::string::npos ? g_file_edit_path : g_file_edit_path.substr(slash + 1);
    }
    for(int i = 0; i < (int)p.entries.size(); ++i)
        if(p.entries[i] == wanted) { p.sel = i; break; }
    if(p.sel < 0) p.sel = 0;
    if(p.sel >= (int)p.entries.size()) p.sel = (int)p.entries.size() - 1;
    if(p.sel < 0) p.sel = 0;
}

// 文件管理面板的宽度。候选条定位(update_ime_bar)也按它推算,所以放这儿共用一个值。
static const int kFilePanelW = 420;

static void draw_file_panel() {
    if(!g_file_panel_state.active) {
        if(g_file_panel) { lv_obj_delete(g_file_panel); g_file_panel = nullptr; }
        return;
    }
    if(g_file_panel) { lv_obj_delete(g_file_panel); g_file_panel = nullptr; }
    auto &p = g_file_panel_state;
    const int panel_w = kFilePanelW;
    g_file_panel = box_raw(g_root, 0, 0, panel_w, screen_h(), false);
    lv_obj_set_style_bg_color(g_file_panel, g_theme.bg, 0);
    lv_obj_set_style_bg_opa(g_file_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_file_panel, 2, 0);
    label(g_file_panel, "文件", 8, 8, panel_w - 16, 34);
    int visible = 10;
    if(p.sel < p.scroll) p.scroll = p.sel;
    if(p.sel >= p.scroll + visible) p.scroll = p.sel - visible + 1;
    if(p.scroll < 0) p.scroll = 0;
    for(int i = 0; i < visible && p.scroll + i < (int)p.entries.size(); ++i) {
        int idx = p.scroll + i;
        lv_obj_t *r = box(g_file_panel, 8, 54 + i * 42, panel_w - 16, 38, idx == p.sel);
        lv_obj_set_style_border_width(r, 0, 0);
        lv_obj_t *l = label(r, p.entries[idx], 6, 5, panel_w - 28, 28);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        if(idx == p.sel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
    }
    if(p.prompt) {
        std::string title = p.rename ? "改名: " : "新建: ";
        lv_obj_t *l = label_raw(g_file_panel, title + p.input, 8, screen_h() - 100, panel_w - 16, 30);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    } else if(!p.message.empty()) {
        label_raw(g_file_panel, p.message, 8, screen_h() - 100, panel_w - 16, 30);
    }
    // 组字时候选条占着提示行那一格,这一行就撤掉;a新建/d删除那排键位提示在打字途中
    // 只会抢地方,也没有用
    if(!p.prompt) {
        lv_obj_t *hint = label_raw(g_file_panel,
                               p.confirmDelete ? "Enter确认删除 Esc取消" : "a新建 d删除 r改名 Enter编辑",
                               8, screen_h() - 52, panel_w - 16, 28);
        lv_label_set_long_mode(hint, LV_LABEL_LONG_CLIP);
    }
    lv_obj_move_foreground(g_file_panel);
    // 面板是不透明的整高方块,候选条就摆在它里面(左下提示行下面)。不把候选条再抬一次
    // 的话,面板盖在候选条上,LVGL 认定候选条被完全遮住就不画它了,组字时看不到候选。
    if(g_ime_bar && !lv_obj_has_flag(g_ime_bar, LV_OBJ_FLAG_HIDDEN)) lv_obj_move_foreground(g_ime_bar);
}

static std::string editor_ime_text() {
    if(!g_linux_ime.active()) return "EN";
    if(g_linux_ime.delete_mode()) return "[删]";
    if(g_linux_ime.english()) return "[英]";
    // [输入法名首字]:雾凇拼音 → [雾]、yong 的永码 → [永]。内置输入法没有方案概念
    // (schema_name() 空串),退回原来的 [中]。
    std::string name = utf8_first_char(g_linux_ime.schema_name());
    if(name.empty()) name = "中";
    return "[" + name + "]" + (g_linux_ime.fullwidth() ? "●" : "◐") +
           (g_linux_ime.trad() ? "繁" : "简");
}

// 状态栏右侧:时间 + 输入法状态 + WiFi + 电池,顺序与主面板一致
static std::string editor_right_text() {
    return clock_label() + " " + editor_ime_text() + " " + wifi_status_label() + " " +
           battery_percent_label();
}

static void refresh_ime_status() {
    if(g_screen != Screen::Editor || !g_status_right) return;
    // 组字时每键都会走到这里,但输入法状态几分钟才变一次;文本没变就别碰标签
    // —— lv_label_set_text 会无条件把整条状态栏(约 1021x45)标脏重画。
    std::string s = editor_right_text();
    const char *cur = lv_label_get_text(g_status_right);
    if(cur && s == cur) return;
    lv_label_set_text(g_status_right, s.c_str());
}

// 横排候选框:上行编码、中间分隔线、下行候选。分页固定 5 个交给后端,这里不再回喂
// set_display_width()——框宽按两行里宽的那行收缩,长句时跟着变长,再把 x 往左挪到整个
// 框落在屏内,候选不会被框边裁掉。
static void ime_bar_layout_horizontal(int x, int y, int max_w) {
    const lv_font_t *f = ime_font();
    g_linux_ime.set_display_width(0);            // 0 = 让后端把整页候选都交出来
    g_linux_ime.set_page_size(kImeCandPerPage);

    std::string head = g_linux_ime.composition();
    std::string mode = g_linux_ime.mode_label();   // [删]/[联]/[两]
    const auto &c = g_linux_ime.candidates();
    int hi = g_linux_ime.highlight_index();
    // 字母选字待选时序号画成 q./w./e. …(只认前 9 条,画什么就得按什么)
    bool letter_sel = g_linux_ime.letter_select_armed();
    std::string sel_keys = letter_sel ? g_linux_ime.letter_sel_keys() : std::string();
    const int row_h = ime_cand_row_h();
    std::vector<std::string> parts;
    std::vector<int> widths;
    int cand_w = 0;
    for(size_t i = 0; i < c.size(); ++i) {
        std::string part = (letter_sel && i < sel_keys.size()) ? std::string(1, sel_keys[i]) + "." + c[i]
                                                               : std::to_string((int)i + 1) + "." + c[i];
        int pw = (f ? (int)lv_text_get_width(part.c_str(), (uint32_t)part.size(), f, 0) : 0) +
                 ((int)i == hi ? kImeHiPadX * 2 : 0);
        parts.push_back(part);
        widths.push_back(pw);
        if(i > 0) cand_w += kImeCandGap;
        cand_w += pw;
    }

    int mode_w = f ? (int)lv_text_get_width(mode.c_str(), (uint32_t)mode.size(), f, 0) : 0;
    int comp_w = f ? (int)lv_text_get_width(head.c_str(), (uint32_t)head.size(), f, 0) : 0;
    int head_w = mode_w + (mode_w > 0 && comp_w > 0 ? kImeHeadGap : 0) + comp_w;
    int box_w = (head_w > cand_w ? head_w : cand_w) + kImePad * 2 + 2;  // 2 = 左右边框
    if(box_w < 120) box_w = 120;
    if(box_w > max_w) box_w = max_w;
    if(box_w < 120) box_w = 120;
    int right_edge = screen_w() - 8;
    if(x + box_w > right_edge) x = right_edge - box_w;   // 往左挪,别顶出屏幕
    if(x < 8) x = 8;

    lv_label_set_text(g_ime_mode, mode.c_str());
    lv_label_set_text(g_ime_head, head.c_str());
    lv_obj_clean(g_ime_cands);
    int cx = 0;
    for(size_t i = 0; i < parts.size(); ++i) {
        ime_cand_item(g_ime_cands, parts[i], cx, 0, widths[i], row_h, (int)i == hi);
        cx += widths[i] + kImeCandGap;
    }
    ime_bar_place(box_w - kImePad * 2 - 2, row_h, mode_w);
    lv_obj_set_pos(g_ime_bar, x, y);
    lv_obj_set_size(g_ime_bar, box_w, ime_bar_h());
}

// 竖排:正文是一列列竖着的字,候选条排在光标那一列旁边竖着铺开,一行一个候选。
// 框顶按满页 9 行的高度在竖直方向固定居中,不跟着光标上下跑——否则每敲一个字框
// 就跳一下,反而看不清候选;框高则按实际候选数缩底边,rime 每页 5 个就只画 5 行。
static void ime_bar_layout_vertical() {
    const lv_font_t *f = ime_font();
    int cand_h = ime_cand_row_h();
    int row_h = cand_h + 2;
    static constexpr int kRows = 9;

    lv_obj_update_layout(g_vt_view);
    lv_area_t va {};
    lv_obj_get_coords(g_vt_view, &va);
    bool caret_on = g_vt_caret && !lv_obj_has_flag(g_vt_caret, LV_OBJ_FLAG_HIDDEN);
    lv_area_t cc {};
    if(caret_on) lv_obj_get_coords(g_vt_caret, &cc);

    g_linux_ime.set_display_width(0);  // 竖排按行数分页,不走像素宽度那条路
    g_linux_ime.set_page_size(kRows);

    std::string head = g_linux_ime.composition();
    std::string mode = g_linux_ime.mode_label();   // [删]/[联]/[两]
    const auto &c = g_linux_ime.candidates();
    int hi = g_linux_ime.highlight_index();
    bool letter_sel = g_linux_ime.letter_select_armed();
    std::string sel_keys = letter_sel ? g_linux_ime.letter_sel_keys() : std::string();
    int mode_w = f ? (int)lv_text_get_width(mode.c_str(), (uint32_t)mode.size(), f, 0) : 0;
    int comp_w = f ? (int)lv_text_get_width(head.c_str(), (uint32_t)head.size(), f, 0) : 0;
    int wmax = mode_w + (mode_w > 0 && comp_w > 0 ? kImeHeadGap : 0) + comp_w;
    std::vector<std::string> parts;
    std::vector<int> widths;
    for(size_t i = 0; i < c.size(); ++i) {
        std::string part = (letter_sel && i < sel_keys.size()) ? std::string(1, sel_keys[i]) + "." + c[i]
                                                               : std::to_string((int)i + 1) + "." + c[i];
        int pw = (f ? (int)lv_text_get_width(part.c_str(), (uint32_t)part.size(), f, 0) : 0) +
                 ((int)i == hi ? kImeHiPadX * 2 : 0);
        parts.push_back(part);
        widths.push_back(pw);
        if(pw > wmax) wmax = pw;
    }

    int box_w = wmax + kImePad * 2 + 2;
    if(box_w < 120) box_w = 120;
    if(box_w > 320) box_w = 320;
    // 框高按这次真正拿到的候选数定。rime 的分页是方案里定死的(雾凇 5 个),
    // 按满页 9 行留空会每键白画四行空框;定位仍按满页高度算,候选少时只缩底边,
    // 框顶不跟着上下跳。
    int rows = c.empty() ? 1 : (int)c.size();
    int full_h = ime_bar_h(kRows * row_h);
    int box_h = ime_bar_h(rows * row_h);
    int x = caret_on ? cc.x1 - box_w - 6 : va.x1 + 6;  // 左右仍贴着光标那一列
    if(x < 8) x = (caret_on ? cc.x2 + 6 : va.x1 + 6);
    int right_edge = screen_w() - 8;
    if(x + box_w > right_edge) x = right_edge - box_w;
    if(x < 8) x = 8;
    int y = va.y1 + (va.y2 - va.y1 + 1 - full_h) / 2;
    if(y + full_h > chrome_bottom()) y = chrome_bottom() - full_h;
    if(y < 8) y = 8;

    lv_label_set_text(g_ime_mode, mode.c_str());
    lv_label_set_text(g_ime_head, head.c_str());
    lv_obj_clean(g_ime_cands);
    for(size_t i = 0; i < parts.size(); ++i)
        ime_cand_item(g_ime_cands, parts[i], 0, (int)i * row_h, widths[i], cand_h, (int)i == hi);
    ime_bar_place(box_w - kImePad * 2 - 2, rows * row_h, mode_w);
    lv_obj_set_pos(g_ime_bar, x, y);
    lv_obj_set_size(g_ime_bar, box_w, box_h);
}

// LVGL 的 textarea 把「把光标滚进可视区」整个做成了 LV_ANIM_ON(见 lv_textarea.c 的
// lv_textarea_set_cursor_pos,纵向那两条 lv_obj_scroll_to_y(..., LV_ANIM_ON)),要一百多
// 毫秒才走完。而候选条的位置是紧接着按键处理算的,这时读到的 label 坐标还是**滚动之前**
// 的 —— 「下面还放不放得下」就是在旧位置上判断的:框会挑错边,还会咬进光标行里。
// 这里照 LVGL 那两条纵向判断把滚动一次性钉到终点(LV_ANIM_OFF 会顺手删掉在飞的那条滚动
// 动画),量出来的才是光标行的最终位置。只做纵向,横向不影响候选条。
static void textarea_snap_cursor_scroll(lv_obj_t *ta) {
    lv_obj_t *label = lv_textarea_get_label(ta);
    if(!label) return;
    lv_point_t p {};
    lv_label_get_letter_pos(label, lv_textarea_get_cursor_pos(ta), &p);
    const lv_font_t *f = lv_obj_get_style_text_font(ta, LV_PART_MAIN);
    int fh = f ? lv_font_get_line_height(f) : 0;
    int content_h = (int)lv_obj_get_content_height(ta);
    if(p.y < (int)lv_obj_get_scroll_top(ta)) {
        lv_obj_scroll_to_y(ta, p.y, LV_ANIM_OFF);
    }
    if(p.y + fh - (int)lv_obj_get_scroll_top(ta) > content_h) {
        lv_obj_scroll_to_y(ta, p.y - content_h + fh, LV_ANIM_OFF);
    }
}

static void update_ime_bar() {
    create_ime_bar();
    if(!g_ime_bar) return;
    // 输入法状态交给状态栏右侧显示,这里只在组字时弹候选条
    if(!g_linux_ime.active() || !g_linux_ime.composing()) {
        lv_obj_add_flag(g_ime_bar, LV_OBJ_FLAG_HIDDEN);
        refresh_ime_status();
        return;
    }
    lv_obj_clear_flag(g_ime_bar, LV_OBJ_FLAG_HIDDEN);

    // 文件管理面板的新建/改名:候选条摆在面板左下的提示行下面。不单独判这一支的话会
    // 走下面的 active_textarea(),拿到背后的编辑器,候选条就飘到编辑器光标那儿去了。
    // 宽度不受面板限制:面板只占屏幕三分之一,挤在里面一页摆不下几个候选。候选条本身
    // 在窗口最上层,伸到面板右边盖住编辑区没关系。
    if(g_file_panel_state.active && g_file_panel_state.prompt) {
        int y = screen_h() - 66;
        if(y + ime_bar_h() > chrome_bottom()) y = chrome_bottom() - ime_bar_h();
        ime_bar_layout_horizontal(8, y, screen_w() - 24);
        lv_obj_move_foreground(g_ime_bar);
        refresh_ime_status();
        return;
    }

    if(editor_vertical() && g_vt_view && g_vt_caret) {
        ime_bar_layout_vertical();
        lv_obj_move_foreground(g_ime_bar);
        refresh_ime_status();
        return;
    }

    int x = 12;
    int y = 500;
    // 光标那一行的行顶/行底(屏幕坐标)和行距。候选条只按这几个数定位。
    int line_top = -1;
    int line_pitch = 0;
    lv_obj_t *ta = active_textarea();
    if(ta == g_editor && g_md_view && !g_search_panel && g_md_caret_line_top >= 0) {
        // Markdown 叠加层:可见的正文是叠加层自己排的,底下那个 textarea 是盖住的,只
        // 用来存文本。打字机模式把光标行钉在正中,textarea 那边只做「滚进可视区」,两者
        // 的滚动量根本不是一回事 —— 按 textarea 量出来的行在屏幕上方老远,候选条就飘上
        // 去了。这里直接用 editor_md_refresh() 排版时记下的光标行几何(见它的注释)。
        x = g_md_caret_line_x;
        line_top = g_md_caret_line_top;
        line_pitch = g_md_caret_line_pitch;
    } else {
        // 打字机模式下编辑器的滚动由 editor_follow_cursor() 用 LV_ANIM_OFF 自己管,而且它
        // 是在 update_ime_bar() 之后才跑的 —— 这里别去动它。
        if(ta && !(ta == g_editor && editor_typewriter())) textarea_snap_cursor_scroll(ta);
        if(ta) {
            lv_obj_t *ta_label = lv_textarea_get_label(ta);
            if(ta_label) {
                // 必须用 lv_obj_get_coords() 的**绝对**坐标,不能用 lv_obj_get_y()。
                // lv_obj_get_y() 会把自己父对象的滚动量加回去(见 lv_obj_pos.c),把滚动
                // 抵消掉,量出来的是「文档坐标」——正文滚到第 40 行时光标那一行算出 1368,
                // 早跑到屏幕外面去了。lv_obj_get_coords() 拿到的是加上滚动之后的屏幕坐标
                // (滚到底时 label 的 y1 是负的),和 editor_follow_cursor() 用的是同一套。
                lv_area_t ta_area {}, la_area {};
                lv_obj_get_coords(ta, &ta_area);
                lv_obj_get_coords(ta_label, &la_area);
                lv_point_t p {};
                lv_label_get_letter_pos(ta_label, lv_textarea_get_cursor_pos(ta), &p);
                x = la_area.x1 + p.x;
                line_top = la_area.y1 + p.y;
                const lv_font_t *af = active_text_font(ta);
                int fh = af ? lv_font_get_line_height(af) : g_settings.font_size();
                line_pitch = fh + (int)lv_obj_get_style_text_line_space(ta, 0);
            }
        }
    }
    if(x < 8) x = 8;
    if(x > 360) x = 360;

    const int bh = ime_bar_h();
    const int cb = chrome_bottom();
    if(line_top >= 0 && line_pitch > 0) {
        // 按整行摆,不按像素微调:下方放得下就让框顶对齐**下一行的行顶**,放不下
        // (光标已经压到正文可视区底边)就整条翻上去,让框底对齐**光标行的行顶**。
        // 两种情况都不许咬进光标行 —— 差几像素的 gap 在不同字号下就会变成「压掉
        // 四分之一行」,所以这里用行距而不是常数。
        int below = line_top + line_pitch;
        if(below + bh <= cb) {
            y = below;
        } else {
            y = line_top - bh;
            if(y < 8) y = 8;  // 可视区窄到两头都放不下时的兜底,正常轮不到
        }
    } else {
        // 没有光标可跟(面板、非编辑器界面),维持老位置,别越过 chrome_bottom
        // —— 越过去就被状态栏盖住,等于没有。
        if(y + bh > cb) y = cb - bh;
        if(y < 8) y = 8;
    }

    // 框宽不预设上限,由 ime_bar_layout_horizontal 按内容算完再把 x 往左挪到屏内
    ime_bar_layout_horizontal(x, y, screen_w() - 24);
    lv_obj_move_foreground(g_ime_bar);
    refresh_ime_status();
}

static void quick_dict_open() {
    if(dictapp::quick_active() || !g_editor) return;
    g_linux_ime.cancel_composition();
    g_quick_dict_ime_saved = g_linux_ime.active();
    g_linux_ime.set_active(true);
    if(!dictapp::quick_open(g_root)) {
        g_linux_ime.set_active(g_quick_dict_ime_saved);
        return;
    }
    update_ime_bar();
}

static void quick_dict_close() {
    if(!dictapp::quick_active()) return;
    if(g_linux_ime.composing()) g_linux_ime.cancel_composition();
    dictapp::quick_close();
    g_linux_ime.set_active(g_quick_dict_ime_saved);
    if(g_editor) lv_group_focus_obj(g_editor);
    update_ime_bar();
    set_status(editor_status_text());
}

static void quick_dict_handle_key(int key) {
    if(!dictapp::quick_active()) return;
    if(key == 27 && g_linux_ime.composing()) {
        g_linux_ime.cancel_composition();
        update_ime_bar();
        return;
    }
    if(key == 27 || key == KEY_ALT_D) {
        quick_dict_close();
        return;
    }
    dictapp::quick_handle_key(key);
    update_ime_bar();
}

static int g_main_ymd = 0;

static int local_ymd() {
    time_t now = time(nullptr);
    tm local {};
    localtime_r(&now, &local);
    return (local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday;
}

static void render_main() {
    clear_root();
    time_t now = time(nullptr);
    tm local {};
    localtime_r(&now, &local);
    g_main_ymd = local_ymd();
    char ym[64];
    strftime(ym, sizeof(ym), "%Y年%m月", &local);
    lv_obj_t *title = label(g_root, ym, 0, 12, screen_w(), 34);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *line = box(g_root, 390, 54, 244, 2);
    lv_obj_set_style_border_width(line, 0, 0);

    const char *days[7] = {"一", "二", "三", "四", "五", "六", "日"};
    int col_w = screen_w() / 7;
    bool month_view = g_settings.home_view() == "month";
    int band_top = 0, band_bot = 0;
    main_cal_band(band_top, band_bot);
    const lv_font_t *calf = g_cal_font ? g_cal_font : g_ui_font;
    int cal_lh = lv_font_get_line_height(calf ? calf : LV_FONT_DEFAULT);
    // 整屏只扫一次目录:落笔标记、总计、今日、连续都从这份快照里取
    const JournalStats jstats = g_journal.stats();
    auto has_day = [&jstats](const char *ds) {
        return std::binary_search(jstats.dates.begin(), jstats.dates.end(), std::string(ds));
    };
    auto cal_label = [&](const std::string &s, int x, int y, int w) {
        lv_obj_t *o = label_raw(g_root, s, x, y, w, cal_lh);
        lv_obj_set_style_text_font(o, calf, 0);
        lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_height(o, cal_lh);
        return o;
    };

    if(month_view) {
        for(int i = 0; i < 7; ++i) cal_label(days[i], i * col_w, band_top, col_w);

        tm first = local;
        first.tm_mday = 1;
        first.tm_hour = 12;
        time_t first_t = mktime(&first);
        tm first_local {};
        localtime_r(&first_t, &first_local);
        int lead = first_local.tm_wday == 0 ? 6 : first_local.tm_wday - 1;
        tm next = first;
        next.tm_mon += 1;
        time_t next_t = mktime(&next);
        int dim = (int)((next_t - first_t) / 86400);
        int grid_top = band_top + cal_lh + ui_px(2);
        int row_h = (band_bot - grid_top) / 6;
        if(row_h < cal_lh) row_h = cal_lh;
        for(int day = 1; day <= dim; ++day) {
            int idx = lead + day - 1;
            int row = idx / 7;
            int col = idx % 7;
            time_t day_t = first_t + (day - 1) * 86400;
            tm day_tm {};
            localtime_r(&day_t, &day_tm);
            char ds[16];
            strftime(ds, sizeof(ds), "%Y-%m-%d", &day_tm);
            bool has = has_day(ds);
            bool today = day == local.tm_mday;
            std::string cell = std::to_string(day);
            // 标记位始终占一个字符,否则居中时无标记的日期会比有标记的偏右
            cell += has ? "✓" : (day_t <= now ? "·" : " ");
            int cy = grid_top + row * row_h;
            lv_obj_t *txt = cal_label(cell, col * col_w, cy, col_w);
            if(today) {
                int fw = col_w - ui_px(8);
                lv_obj_t *frame = box_raw(g_root, col * col_w + (col_w - fw) / 2, cy - ui_px(2),
                                          fw, cal_lh + ui_px(4), false);
                lv_obj_set_style_bg_opa(frame, LV_OPA_TRANSP, 0);
                lv_obj_set_style_pad_all(frame, 0, 0);
                lv_obj_move_foreground(txt);
            }
        }
    } else {
        int gap = (band_bot - band_top - 3 * cal_lh) / 4;
        if(gap < 0) gap = 0;
        int y1 = band_top + gap;
        int y2 = y1 + cal_lh + gap;
        int y3 = y2 + cal_lh + gap;
        int since_mon = local.tm_wday == 0 ? 6 : local.tm_wday - 1;
        time_t monday = now - (time_t)since_mon * 86400;
        for(int i = 0; i < 7; ++i) {
            time_t d = monday + i * 86400;
            tm dtm {};
            localtime_r(&d, &dtm);
            char ds[16], md[16];
            strftime(ds, sizeof(ds), "%Y-%m-%d", &dtm);
            strftime(md, sizeof(md), "%m-%d", &dtm);
            bool is_today = i == since_mon;
            bool has = has_day(ds);
            const char *mark = has ? "✓" : (d <= now ? "·" : "");
            int cx = i * col_w;
            if(is_today) {
                int fw = col_w - ui_px(8);
                lv_obj_t *frame = box_raw(g_root, cx + (col_w - fw) / 2, band_top, fw,
                                          y3 + cal_lh - band_top, false);
                lv_obj_set_style_bg_opa(frame, LV_OPA_TRANSP, 0);
                lv_obj_set_style_pad_all(frame, 0, 0);
            }
            lv_obj_t *dn = cal_label(days[i], cx, y1, col_w);
            lv_obj_t *dd = cal_label(md, cx, y2, col_w);
            lv_obj_t *mk = cal_label(mark, cx, y3, col_w);
            for(lv_obj_t *o : {dn, dd, mk}) lv_obj_move_foreground(o);
            lv_obj_set_style_text_color(dd, g_theme.muted, 0);
        }
    }

    MainChrome mc = main_chrome();
    int total = jstats.total;
    int today_count = jstats.today;
    lv_obj_t *stats = label_raw(g_root, "连续:" + std::to_string(jstats.streak) + "天 总计:" + std::to_string(total) + "篇 今日:" + std::to_string(today_count) + "篇",
                                0, mc.stats_y, screen_w(), ui_px(32));
    lv_obj_set_style_text_align(stats, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *sep = box_raw(g_root, 40, mc.sep_y, screen_w() - 80, 2);
    lv_obj_set_style_border_width(sep, 0, 0);
    std::vector<int> acts = main_action_indices(total > 0);
    const int count = (int)acts.size();
    if(g_main_sel >= count) g_main_sel = count - 1;
    if(g_main_sel < 0) g_main_sel = 0;

    // 一屏放得下几个:按图标宽 + 间距算,两侧各留一条提示箭头的位置。
    // 10 个入口在 1024 宽下要放得下,图标带宽从 84 收到 76、间距 16 收到 12。
    int icon_w = ui_px(76);
    int gap = ui_px(12);
    int chev_w = ui_px(28);
    int side = chev_w + ui_px(8);
    int per = (screen_w() - 2 * side) / (icon_w + gap);
    if(per < 1) per = 1;
    if(per > count) per = count;
    // 选中项始终滚在窗口内
    if(g_main_sel < g_main_top) g_main_top = g_main_sel;
    if(g_main_sel >= g_main_top + per) g_main_top = g_main_sel - per + 1;
    if(g_main_top > count - per) g_main_top = count - per;
    if(g_main_top < 0) g_main_top = 0;

    const int shown = per < count ? per : count;
    int row_w = shown * icon_w + (shown - 1) * gap;
    int start_x = (screen_w() - row_w) / 2;
    for(int i = 0; i < shown; ++i) {
        const int sel_i = g_main_top + i;
        const Action &a = k_actions[acts[sel_i]];
        const char *sym_txt = action_menu_icon(a);
        int cx = start_x + i * (icon_w + gap) + icon_w / 2;
        lv_obj_t *icon = box_raw(g_root, cx - icon_w / 2, mc.icon_y, icon_w, mc.icon_h, sel_i == g_main_sel);
        lv_obj_set_style_border_width(icon, 0, 0);
        lv_obj_set_style_pad_all(icon, 0, 0);
        // 图标字号大,PUA 字形在字宽里靠左、墨迹还可能比字宽宽,得铺满框再按墨迹居中
        lv_obj_t *sym = label_raw(icon, sym_txt, 0, 0, icon_w);
        if(g_icon_font) lv_obj_set_style_text_font(sym, g_icon_font, 0);
        if(a.screen == Screen::Terminal && g_term_icon_font)
            lv_obj_set_style_text_font(sym, g_term_icon_font, 0);
        lv_obj_set_style_text_align(sym, LV_TEXT_ALIGN_CENTER, 0);
        center_ink(sym, sym_txt);
        if(sel_i == g_main_sel) lv_obj_set_style_text_color(sym, g_theme.bg, 0);
    }
    // 两侧的「还有内容」提示。箭头本身用界面字体,垂直居中在图标带里。
    if(per < count) {
        int lh = lv_font_get_line_height(g_ui_font ? g_ui_font : LV_FONT_DEFAULT);
        int cy = mc.icon_y + (mc.icon_h - lh) / 2;
        if(g_main_top > 0) {
            lv_obj_t *l = label_raw(g_root, LV_SYMBOL_LEFT, ui_px(4), cy, chev_w, lh);
            lv_obj_set_style_text_color(l, g_theme.muted, 0);
        }
        if(g_main_top + per < count) {
            lv_obj_t *r = label_raw(g_root, LV_SYMBOL_RIGHT, screen_w() - chev_w - ui_px(4), cy, chev_w, lh);
            lv_obj_set_style_text_color(r, g_theme.muted, 0);
        }
    }
    const Action &sel_action = k_actions[acts[g_main_sel]];
    lv_obj_t *hint = label_raw(g_root, std::string("[") + sel_action.key + "] " + sel_action.title,
                               0, mc.hint_y, screen_w(), ui_px(34));
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    draw_status_bar(main_status_text(), true);
}

// FNV-1a。64 位主机用 64 位参数,32 位设备用 32 位参数(截断 64 位初值反而更差)。
static size_t fnv1a_init() {
    return sizeof(size_t) == 8 ? (size_t)0xcbf29ce484222325ULL : (size_t)0x811c9dc5u;
}
static size_t fnv1a_append(size_t h, const char *data, size_t len) {
    const size_t prime = sizeof(size_t) == 8 ? (size_t)0x100000001b3ULL : (size_t)0x01000193u;
    for(size_t i = 0; i < len; ++i) {
        h ^= (unsigned char)data[i];
        h *= prime;
    }
    return h;
}

// 正文和上次保存/载入时是否一致。直接比哈希,不依赖 LVGL 的文本变更事件。
// 直接在 C 串上算,省掉 std::hash<std::string> 隐式构造临时串的整篇正文拷贝。
static size_t editor_text_hash() {
    const char *t = g_editor ? lv_textarea_get_text(g_editor) : nullptr;
    if(!t) t = "";
    return fnv1a_append(fnv1a_init(), t, strlen(t));
}

static void editor_mark_clean() {
    g_editor_clean_hash = editor_text_hash();
}

static bool editor_dirty() {
    return g_editor && editor_text_hash() != g_editor_clean_hash;
}

static void editor_leave() {
    if(g_editor_exit_target == 1) goto_screen(Screen::Outline);
    // 快捷/文件编辑模式下 Esc 是进设置调参数。这里保留 g_quick_slot / g_file_edit_path,
    // 从设置退出时才能回到同一个模式同一个文件(见 settings_leave),所以不能提前清掉。
    else if(g_editor_exit_target == 2) goto_screen(Screen::Settings);
    else if(g_editor_exit_target == 3) {
        g_file_panel_state.active = false;
        goto_screen(Screen::Settings);
    } else goto_screen(Screen::Main);
}

static void editor_exit_target_from_state() {
    if(!g_ol.editPath.empty()) g_editor_exit_target = 1;
    else if(g_quick_slot >= 0) g_editor_exit_target = 2;
    else if(!g_file_edit_path.empty()) g_editor_exit_target = 3;
    else g_editor_exit_target = 0;
}

// 有未保存改动时按返回弹出的询问框
static void draw_editor_exit_confirm() {
    g_editor_exit_dlg = dialog_box({{"有未保存的修改", false},
                                    {"Enter 保存并返回", false},
                                    {"N 不保存返回", false},
                                    {"Esc 取消", true}});
}

// Ctrl+Q 退出 app 的确认框。三种工作模式都用它退出——尤其 file/quick 模式下根本到不了
// 主面板,没有这个键就只能去 kill 进程。
static void draw_quit_confirm() {
    g_quit_dlg = dialog_box({{"退出日记?", false},
                             {"Enter 退出", false},
                             {"Esc 取消", true}});
}

static void quit_begin() {
    if(g_quit_asking) return;
    g_quit_asking = true;
    draw_quit_confirm();
}

// 退出确认框是模态的:所有按键都进这里。Enter 走人(顺手把编辑器的改动落盘,免得丢字),
// Esc/N 撤掉框子。
static void quit_confirm_key(int key) {
    if(key == '\n' || key == '\r') {
        g_quit_asking = false;
        if(g_screen == Screen::Editor && g_editor && editor_dirty()) save_editor_text();
        g_should_quit = true;
        return;
    }
    if(key == 27 || key == 'n' || key == 'N' || key == 'q' || key == 'Q' || key == 0x11) {
        g_quit_asking = false;
        if(g_quit_dlg) {
            lv_obj_delete(g_quit_dlg);
            g_quit_dlg = nullptr;
        }
    }
}

// 正文只在真正增删/替换时发 VALUE_CHANGED。竖排每键整篇重排很贵,靠这个脏位
// 让组字、翻页、选候选这些没动字的按键不再白重排一遍。
static void editor_text_changed_cb(lv_event_t *) { g_ed_text_dirty = true; }

static void render_editor() {
    clear_root();
    int editor_y = ui_px(8);
    int editor_h = chrome_bottom() - editor_y;
    // 竖排的提示词排在正文右侧的竖列里(见 editor_vt_refresh),不占顶部横条
    if(!editor_vertical() && g_quick_slot < 0 && g_file_edit_path.empty() && g_edit_file.empty() && !g_prompt.empty()) {
        g_prompt_label = label(g_root, "提示: " + g_prompt, 8, 8, 1008);
        lv_obj_set_style_text_color(g_prompt_label, g_theme.muted, 0);
        lv_obj_update_layout(g_prompt_label);
        editor_y = lv_obj_get_y(g_prompt_label) + lv_obj_get_height(g_prompt_label) + ui_px(6);
        editor_h = chrome_bottom() - editor_y;
    }
    g_editor = lv_textarea_create(g_root);
    lv_obj_set_pos(g_editor, 8, editor_y);
    lv_obj_set_size(g_editor, 1008, editor_h);
    base_style(g_editor);
    if(g_editor_font) lv_obj_set_style_text_font(g_editor, g_editor_font, 0);
    lv_obj_set_style_text_line_space(g_editor, g_settings.line_spacing(), 0);
    lv_obj_set_style_border_width(g_editor, 0, 0);
    lv_obj_set_style_pad_all(g_editor, 0, 0);
    lv_textarea_set_one_line(g_editor, false);
    lv_textarea_set_cursor_click_pos(g_editor, true);
    lv_obj_add_event_cb(g_editor, editor_text_changed_cb, LV_EVENT_VALUE_CHANGED, nullptr);
    std::string initial;
    if(!g_file_edit_path.empty()) initial = read_whole_file(g_file_edit_path);
    if(!g_ol.editPath.empty()) initial = outline_read_file(g_ol.editPath);
    if(g_quick_slot >= 0) {
        ensure_dir_path(quick_dir());
        initial = read_whole_file(quick_file(g_quick_slot));
    }
    if(initial.empty() && !g_recovery_checked && g_edit_file.empty() && g_quick_slot < 0 && g_file_edit_path.empty() && g_ol.editPath.empty()) {
        g_recovery_checked = true;
        if(!g_settings.recovery_draft()) {
            g_journal.clear_recovery_draft();
        } else {
            std::string content, meta;
            if(g_journal.load_recovery_draft(content, meta) && !content.empty()) {
                std::string mode = meta_value(meta, "mode");
                if(mode.empty() || mode == "journal") {
                    initial = content;
                    std::string fn = meta_value(meta, "filename");
                    g_edit_file = journal_filename_ok(fn) ? fn : "";
                    g_prompt = meta_value(meta, "prompt");
                    g_recovery_meta = meta;
                }
            }
        }
    }
    if(initial.empty() && !g_edit_file.empty() && g_quick_slot < 0 && g_file_edit_path.empty()) {
        std::string full = g_journal.read_entry(g_edit_file);
        initial = extract_body(full);
        // 打开已有日记时把「提示词」一并带回,否则保存时头部会被改写成「自由写作」
        g_prompt = journal_prompt(full);
    }
    bool template_initialized = false;
    if(initial.empty() && g_template_journal && g_edit_file.empty() && g_quick_slot < 0 &&
       g_file_edit_path.empty() && g_ol.editPath.empty() && !g_template_content.empty()) {
        initial = g_template_content;
        template_initialized = true;
    }
    const size_t loaded_size = initial.size();
    g_editor_blocked = text_exceeds_limit(loaded_size);
    g_editor_blocked_size = g_editor_blocked ? loaded_size : 0;
    if(g_editor_blocked) {
        initial.clear();
        template_initialized = false;
    }
    if(!initial.empty()) lv_textarea_set_text(g_editor, initial.c_str());
    if(template_initialized) {
        // 模板第一行通常是标题位,光标直接落在行末方便接着写
        size_t nl = initial.find('\n');
        std::string first_line = initial.substr(0, nl == std::string::npos ? initial.size() : nl);
        lv_textarea_set_cursor_pos(g_editor, utf8_char_count(first_line));
    }
    lv_obj_add_state(g_editor, LV_STATE_FOCUSED);
    lv_group_focus_obj(g_editor);
    if(g_editor_blocked) {
        std::string msg = "文件过大，无法打开编辑\n大小 " +
                          std::to_string((g_editor_blocked_size + 1023) / 1024) + " KB，上限 " +
                          std::to_string(g_settings.max_text_kb()) + " KB\n可在 设置 → 大文件上限 调整\nEsc 返回";
        lv_obj_t *lbl = label_raw(g_root, msg, 40, editor_y + editor_h / 2 - 90, 944, 180);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(lbl, g_theme.muted, 0);
    } else if(editor_vertical() && loaded_size <= kVerticalVtMaxBytes) {
        lv_obj_update_layout(g_editor);
        editor_vt_create(8, editor_y, 1008, editor_h);
        editor_vt_refresh();
    } else if(g_settings.markdown_render()) {
        // 正文宽度要等 textarea 排完版才准,叠加层必须和它对齐才不会错位
        lv_obj_update_layout(g_editor);
        editor_md_create(8, editor_y, 1008, editor_h, lv_obj_get_content_width(g_editor));
        editor_md_refresh();
    } else {
        editor_sel_style_plain();
    }
    // 刚才的初始渲染已经把正文排好了,后面按键按脏位判断即可。
    g_ed_text_dirty = false;
    create_ime_bar();
    update_ime_bar();
    if(g_editor_blocked) {
        draw_status_bar("文件过大  Esc返回");
    } else {
        draw_status_bar(!g_recovery_meta.empty() ? ("已恢复草稿  " + editor_status_text()) : editor_status_text(),
                        false, editor_right_text());
        if(editor_vertical() && loaded_size > kVerticalVtMaxBytes)
            set_status("竖排正文过大，已切换为横排");
    }
    draw_file_panel();
    // 候选条建好之后状态栏等兄弟节点又压了上来,这里趁本帧整屏重绘把它提回最上层。
    // 留到首次组字才 move 的话,lv_obj_move_to_index() 会把父对象(整屏)标脏,
    // 白白多画一整屏。
    if(g_ime_bar) lv_obj_move_foreground(g_ime_bar);
    // 重新载入的正文就是"干净"的基准,之后的改动才算未保存
    editor_mark_clean();
    if(g_editor_exit_asking) draw_editor_exit_confirm();
    editor_follow_cursor();
    if(g_template_auto_weather_pending) {
        g_template_auto_weather_pending = false;
        // 恢复草稿顶掉了模板的话,正文里没有数据段,不必发请求
        if(template_initialized) start_weather_fetch(true);
    }
}

static int byte_to_char_pos(const std::string &s, size_t byte_pos) {
    if(byte_pos > s.size()) byte_pos = s.size();
    return utf8_char_count(s.substr(0, byte_pos));
}

// ---------------------------------------------------------------------------
// 查找/替换:整篇文本里扫出所有匹配(字节区间),再按索引逐处跳转/替换。
// 查找框与替换框用 Tab 切换焦点。
// ---------------------------------------------------------------------------

static std::string search_field_text(lv_obj_t *f) {
    return f ? lv_textarea_get_text(f) : "";
}

static std::vector<std::pair<int,int>> search_scan(const std::string &text, const std::string &term) {
    std::vector<std::pair<int,int>> out;
    if(term.empty()) return out;
    size_t pos = 0;
    while(pos < text.size()) {
        size_t f = text.find(term, pos);
        if(f == std::string::npos) break;
        out.push_back({(int)f, (int)(f + term.size())});
        pos = f + term.size();
    }
    return out;
}

static int editor_caret_byte() {
    const char *t = g_editor ? lv_textarea_get_text(g_editor) : nullptr;
    return (int)lv_text_encoded_get_byte_id(t ? t : "", lv_textarea_get_cursor_pos(g_editor));
}

// 喂给输入法的"文档上下文":光标之前的正文尾部,最多 640 字节(约 200 个汉字)。
// 只取光标之前的内容 —— 后面还没写的不算上下文;截断点回退到 UTF-8 字边界。
static std::string editor_ime_context_text() {
    if(!g_editor) return std::string();
    const char *t = lv_textarea_get_text(g_editor);
    if(!t) return std::string();
    size_t len = strlen(t);
    size_t end = (size_t)editor_caret_byte();
    if(end > len) end = len;
    size_t start = end > 640 ? end - 640 : 0;
    while(start < end && ((unsigned char)t[start] & 0xC0) == 0x80) ++start;
    return std::string(t + start, end - start);
}

// 词或正文变了就重算;匹配表失效后 g_search_cur 归 -1,由下一步按光标重新落点。
static void search_sync(const std::string &text, const std::string &term) {
    if(term == g_search_last_term && text == g_search_last_text) return;
    g_search_last_term = term;
    g_search_last_text = text;
    g_search_matches = search_scan(text, term);
    g_search_cur = -1;
}

static void search_step(bool forward) {
    if(!g_editor) return;
    std::string term = search_field_text(g_search_input);
    if(term.empty()) { set_status("请输入查找内容"); return; }
    std::string text = lv_textarea_get_text(g_editor);
    search_sync(text, term);
    int n = (int)g_search_matches.size();
    if(n == 0) { set_status("未找到"); return; }
    int cur;
    if(g_search_cur < 0) {
        int caret = editor_caret_byte();
        cur = -1;
        if(forward) {
            for(int i = 0; i < n; ++i) if(g_search_matches[i].first >= caret) { cur = i; break; }
            if(cur < 0) cur = 0;
        } else {
            for(int i = n - 1; i >= 0; --i) if(g_search_matches[i].first < caret) { cur = i; break; }
            if(cur < 0) cur = n - 1;
        }
    } else {
        cur = forward ? (g_search_cur + 1) % n : (g_search_cur + n - 1) % n;
    }
    g_search_cur = cur;
    lv_textarea_set_cursor_pos(g_editor, byte_to_char_pos(text, g_search_matches[cur].first));
    set_status("匹配 " + std::to_string(cur + 1) + "/" + std::to_string(n));
    update_ime_bar();
}

static void search_replace_current() {
    if(!g_editor) return;
    std::string term = search_field_text(g_search_input);
    if(term.empty()) { set_status("请输入查找内容"); return; }
    std::string text = lv_textarea_get_text(g_editor);
    auto ms = search_scan(text, term);
    if(ms.empty()) { set_status("未找到"); return; }
    int caret = editor_caret_byte();
    int idx = 0;
    for(int i = 0; i < (int)ms.size(); ++i) if(ms[i].first >= caret) { idx = i; break; }
    std::string rep = search_field_text(g_search_replace);
    std::string nt = text.substr(0, ms[idx].first) + rep + text.substr(ms[idx].second);
    editor_record_undo();
    lv_textarea_set_text(g_editor, nt.c_str());
    lv_textarea_set_cursor_pos(g_editor, byte_to_char_pos(nt, ms[idx].first + (int)rep.size()));
    g_search_last_text.clear();  // 正文已变,下次重算
    set_status("已替换");
    update_ime_bar();
}

static void search_replace_all() {
    if(!g_editor) return;
    std::string term = search_field_text(g_search_input);
    if(term.empty()) { set_status("请输入查找内容"); return; }
    std::string text = lv_textarea_get_text(g_editor);
    auto ms = search_scan(text, term);
    if(ms.empty()) { set_status("未找到匹配"); return; }
    std::string rep = search_field_text(g_search_replace);
    std::string out;
    out.reserve(text.size());
    int pos = 0;
    for(auto &m : ms) {
        out.append(text, pos, m.first - pos);
        out += rep;
        pos = m.second;
    }
    out.append(text, pos, std::string::npos);
    editor_record_undo();
    lv_textarea_set_text(g_editor, out.c_str());
    g_search_last_text.clear();
    set_status("已替换 " + std::to_string((int)ms.size()) + " 处");
    update_ime_bar();
}

static void close_search_panel() {
    if(g_search_panel) lv_obj_delete(g_search_panel);
    g_search_panel = nullptr;
    g_search_input = nullptr;
    g_search_replace = nullptr;
    g_search_focus_rep = false;
    g_search_matches.clear();
    g_search_cur = -1;
    g_search_last_term.clear();
    g_search_last_text.clear();
    if(g_editor) lv_group_focus_obj(g_editor);
}

static void open_search_panel() {
    if(g_search_panel) {
        lv_group_focus_obj(g_search_focus_rep ? g_search_replace : g_search_input);
        return;
    }
    g_search_focus_rep = false;
    g_search_cur = -1;
    g_search_last_term.clear();
    g_search_last_text.clear();
    int panel_h = ui_px(132);
    int panel_y = (ui_px(8) + chrome_bottom()) / 2 - panel_h / 2;
    g_search_panel = box_raw(g_root, 180, panel_y, 664, panel_h, false);
    lv_obj_set_style_bg_color(g_search_panel, g_theme.bg, 0);
    lv_obj_set_style_border_width(g_search_panel, 2, 0);
    label(g_search_panel, "查找", 8, 14, 70, 32);
    g_search_input = lv_textarea_create(g_search_panel);
    lv_obj_set_pos(g_search_input, 82, ui_px(8));
    lv_obj_set_size(g_search_input, 568, ui_px(48));
    base_style(g_search_input);
    lv_textarea_set_one_line(g_search_input, true);
    lv_textarea_set_placeholder_text(g_search_input, "输入后 Enter 下一处");
    label(g_search_panel, "替换", 8, 78, 70, 32);
    g_search_replace = lv_textarea_create(g_search_panel);
    lv_obj_set_pos(g_search_replace, 82, ui_px(72));
    lv_obj_set_size(g_search_replace, 568, ui_px(48));
    base_style(g_search_replace);
    lv_textarea_set_one_line(g_search_replace, true);
    lv_textarea_set_placeholder_text(g_search_replace, "替换为");
    lv_obj_add_state(g_search_input, LV_STATE_FOCUSED);
    lv_group_focus_obj(g_search_input);
    create_ime_bar();
    lv_obj_move_foreground(g_search_panel);
    update_ime_bar();
    set_status("Tab 切字段 · Ctrl+R 替换 · Ctrl+A 全部替换 · Esc 关闭");
}

static int cal_days_in_month(int year, int month) {
    static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if(month < 1 || month > 12) return 30;
    if(month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) return 29;
    return d[month - 1];
}

static int cal_weekday(int year, int month, int day) {
    tm t {};
    t.tm_year = year - 1900;
    t.tm_mon = month - 1;
    t.tm_mday = day;
    t.tm_hour = 12;
    mktime(&t);
    return t.tm_wday;  // 0 = 周日
}

// 过往日记的浮动月历:有日记的日期带 ✓,今天用细框标出。
static void render_browser_calendar() {
    int w = 620, h = 430;
    int x = (screen_w() - w) / 2;
    int y = (chrome_bottom() - h) / 2;
    if(y < 8) y = 8;
    lv_obj_t *dlg = box_raw(g_root, x, y, w, h, false);
    lv_obj_set_style_bg_color(dlg, g_theme.bg, 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    lv_obj_t *title = label(dlg, std::to_string(g_browser.calYear) + "年" +
                                    std::to_string(g_browser.calMonth) + "月",
                            0, 10, w - 16, 32);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);

    const char *wd[] = {"日", "一", "二", "三", "四", "五", "六"};
    for(int i = 0; i < 7; ++i) label(dlg, wd[i], 16 + i * 84, 50, 76, 26);
    const int days = cal_days_in_month(g_browser.calYear, g_browser.calMonth);
    const int first = cal_weekday(g_browser.calYear, g_browser.calMonth, 1);
    time_t now = time(nullptr);
    tm today {};
    localtime_r(&now, &today);
    const bool this_month = today.tm_year + 1900 == g_browser.calYear &&
                            today.tm_mon + 1 == g_browser.calMonth;
    for(int d = 1; d <= days; ++d) {
        int cell = first + d - 1;
        int row = cell / 7, col = cell % 7;
        int cx = 16 + col * 84;
        int cy = 84 + row * 52;
        bool on = d == g_browser.calDay;
        bool is_today = this_month && d == today.tm_mday;
        char date[32];
        snprintf(date, sizeof(date), "%04d-%02d-%02d", g_browser.calYear, g_browser.calMonth, d);
        bool has = browser_has_entry_date(date);
        lv_obj_t *r = box(dlg, cx, cy, 76, 46, on);
        if(on) {
            // 选中的格子用实心反白,和列表选中行一致
            lv_obj_set_style_pad_all(r, 0, 0);
        }
        lv_obj_t *l = label(r, std::to_string(d) + (has ? "✓" : ""), 0, 8, 76, 28);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        if(on) lv_obj_set_style_text_color(l, g_theme.bg, 0);
        if(is_today && !on) {
            // 今天:在格子外面套一层透明细框,不抢选中格的反白
            lv_obj_t *frame = box(dlg, cx, cy, 76, 46, false);
            lv_obj_set_style_bg_opa(frame, LV_OPA_TRANSP, 0);
            lv_obj_set_style_pad_all(frame, 0, 0);
        }
    }
    label(dlg, "方向键选日期 Enter筛选 c清除 Esc关闭 h/l换月", 8, h - 42, w - 32, 28);
    lv_obj_move_foreground(dlg);
}

static void render_browser() {
    clear_root();
    if(g_browser_needs_reload) {
        browser_refresh_cache();
        g_browser_needs_reload = false;
        // 从编辑器保存后回来,或外部改动过日记:过期的全文结果已降级成首行
        // 过滤,这里自动重新增量扫描,恢复正文命中。
        if(g_browser.rescanAfterReload) {
            g_browser.rescanAfterReload = false;
            if(!g_browser.query.empty() && !g_browser.fullTextActive)
                browser_start_full_text_scan();
        }
    }
    if(g_browser_confirm_delete && g_browser.view.empty()) g_browser_confirm_delete = false;

    label(g_root, "过往日记", 8, 8, 1008, 32);
    // 右上角:日期筛选(高亮)或快捷键提示
    const bool filtered = !g_browser.filterDate.empty();
    std::string hint = filtered ? g_browser.filterDate : "t日历  /搜索";
    lv_obj_t *hl = label(g_root, hint, 8, 8, screen_w() - 24, 32);
    lv_obj_set_style_text_align(hl, LV_TEXT_ALIGN_RIGHT, 0);
    if(!filtered) lv_obj_set_style_text_color(hl, g_theme.muted, 0);

    int y = 52;
    int row_h = 52;
    int visible = visible_rows_from(y, row_h);
    int total = (int)g_browser.view.size();
    if(g_browser.sel < g_browser.scroll) g_browser.scroll = g_browser.sel;
    if(g_browser.sel >= g_browser.scroll + visible) g_browser.scroll = g_browser.sel - visible + 1;
    if(g_browser.scroll < 0) g_browser.scroll = 0;
    for(int i = 0; i < visible && g_browser.scroll + i < total; ++i) {
        int vi = g_browser.scroll + i;
        const auto &e = g_entries[g_browser.view[vi]];
        lv_obj_t *r = box(g_root, 8, y + i * row_h, 1008, row_h - 4, vi == g_browser.sel);
        lv_obj_t *t = label(r, e.date + "  " + e.title + "  " + e.preview, 4, 8, 990, 32);
        lv_label_set_long_mode(t, LV_LABEL_LONG_CLIP);
        if(vi == g_browser.sel) lv_obj_set_style_text_color(t, g_theme.bg, 0);
    }
    if(total == 0) {
        const char *empty = !g_browser.query.empty() ? "无匹配日记"
                            : filtered ? "该日期无日记" : "暂无日记";
        lv_obj_t *l = label_raw(g_root, empty, 0, screen_h() / 2 - 20, screen_w(), 40);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(l, g_theme.muted, 0);
    }

    std::string st;
    if(g_browser.scanActive) {
        st = "全文搜索 " + std::to_string(g_browser.scanDone) + "/" +
             std::to_string(g_browser.scanTotal) + "  Esc取消";
    } else if(g_browser.searchOpen) {
        st = "搜索: " + (g_browser.query.empty() ? "输入关键词" : g_browser.query) +
             "  Enter全文  Esc取消";
    } else if(!g_browser.query.empty()) {
        st = (g_browser.fullTextActive ? "全文搜索: " : "搜索: ") + g_browser.query + "  Esc清除";
    } else if(filtered) {
        st = "日期: " + g_browser.filterDate + "  Esc清除";
    } else {
        st = "过往日记  " + std::to_string(total) + "篇  t日历  /搜索";
    }
    draw_status_bar(st);

    if(g_browser.calOpen) render_browser_calendar();
    if(g_browser_confirm_delete) {
        const JournalEntry *sel = browser_selected_entry();
        if(sel)
            draw_confirm_overlay("删除「" + sel->date + " " + sel->title + "」?", "Enter删除");
    }
    if(g_browser.searchOpen) update_ime_bar();
}

static void draw_too_large_note(size_t size, const char *hint) {
    std::string msg = "文件过大，无法预览\n大小 " +
                      std::to_string((size + 1023) / 1024) + " KB，上限 " +
                      std::to_string(g_settings.max_text_kb()) + " KB\n" +
                      "可在 设置 → 大文件上限 调整\n" + hint;
    int y = ui_px(48) + (chrome_bottom() - ui_px(48)) / 2 - 90;
    lv_obj_t *lbl = label_raw(g_root, msg, 40, y, 944, 180);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(lbl, g_theme.muted, 0);
}

static void render_viewer() {
    clear_root();
    label(g_root, g_view_file, 8, 8, 1008, 32);
    std::string text = g_journal.read_entry(g_view_file);
    if(text_exceeds_limit(text.size())) {
        draw_too_large_note(text.size(), "q 返回");
        draw_status_bar("文件过大  q返回");
        return;
    }
    md_readonly_create(8, ui_px(48), 1008, chrome_bottom() - ui_px(48));
    md_render_readonly(text, 1008, g_settings.line_spacing(), &g_viewer_line_y);
    if(g_viewer_scroll >= (int)g_viewer_line_y.size()) g_viewer_scroll = (int)g_viewer_line_y.size() - 1;
    if(g_viewer_scroll < 0) g_viewer_scroll = 0;
    if(!g_viewer_line_y.empty()) {
        lv_obj_scroll_to_y(g_ro_view, g_viewer_line_y[g_viewer_scroll], LV_ANIM_OFF);
        lv_obj_update_layout(g_ro_view);
        md_readonly_refresh_visible();
    }
    draw_status_bar("阅读");
}

// 阅读时只滚视口,不重排整篇:render_viewer 会重新读盘并把整篇 markdown 再排一遍,
// 长文按一下 j 卡一下。
static void viewer_scroll_by(int delta) {
    int n = (int)g_viewer_line_y.size();
    g_viewer_scroll += delta;
    if(n <= 0) g_viewer_scroll = 0;
    else if(g_viewer_scroll >= n) g_viewer_scroll = n - 1;
    else if(g_viewer_scroll < 0) g_viewer_scroll = 0;
    if(g_ro_view && n > 0) {
        lv_obj_scroll_to_y(g_ro_view, g_viewer_line_y[g_viewer_scroll], LV_ANIM_OFF);
        lv_obj_update_layout(g_ro_view);
        md_readonly_refresh_visible();
    }
}

static void draw_confirm_overlay(const std::string &title, const std::string &action) {
    dialog_box({{title, false}, {action, false}, {"Esc/q取消", true}});
}

static void render_history() {
    clear_root();
    if(g_history_versions.empty() || !g_history_preview) {
        g_history_versions = g_journal.list_history_versions(g_history_file);
    }
    if(g_history_sel >= (int)g_history_versions.size()) g_history_sel = (int)g_history_versions.size() - 1;
    if(g_history_sel < 0) g_history_sel = 0;

    if(g_history_preview && !g_history_versions.empty()) {
        const auto &v = g_history_versions[g_history_sel];
        label(g_root, "历史 " + history_filename_label(v.filename), 8, 8, 1008, 32);
        std::string text = g_journal.read_history_version(g_history_file, v.filename);
        if(text_exceeds_limit(text.size())) {
            draw_too_large_note(text.size(), "q 返回");
            draw_status_bar("历史预览 文件过大");
        } else {
            md_readonly_create(8, ui_px(48), 1008, chrome_bottom() - ui_px(48));
            md_render_readonly(text, 1008, g_settings.line_spacing(), &g_viewer_line_y);
            int idx = g_history_preview_scroll;
            if(idx >= (int)g_viewer_line_y.size()) idx = (int)g_viewer_line_y.size() - 1;
            if(idx < 0) idx = 0;
            if(!g_viewer_line_y.empty()) {
                lv_obj_scroll_to_y(g_ro_view, g_viewer_line_y[idx], LV_ANIM_OFF);
                lv_obj_update_layout(g_ro_view);
                md_readonly_refresh_visible();
            }
            draw_status_bar("历史预览");
        }
    } else {
        label(g_root, "历史版本  " + g_history_file, 8, 8, 1008, 32);
        int total = (int)g_history_versions.size();
        int visible = visible_rows_from(54, 54);
        if(g_history_sel < g_history_scroll) g_history_scroll = g_history_sel;
        if(g_history_sel >= g_history_scroll + visible) g_history_scroll = g_history_sel - visible + 1;
        if(g_history_scroll < 0) g_history_scroll = 0;
        if(total == 0) {
            lv_obj_t *empty = label_raw(g_root, "暂无历史版本。保存同一篇日记的修改后会自动生成历史。", 0, screen_h() / 2 - 20, screen_w(), 40);
            lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        }
        for(int i = 0; i < visible && g_history_scroll + i < total; ++i) {
            int idx = g_history_scroll + i;
            const auto &v = g_history_versions[idx];
            lv_obj_t *r = box(g_root, 8, 54 + i * 54, 1008, 48, idx == g_history_sel);
            std::string row = history_filename_label(v.filename) + "  " + std::to_string((unsigned)v.size) + "B  " + time_label(v.mtime);
            lv_obj_t *l = label(r, row, 6, 8, 988, 30);
            lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
            if(idx == g_history_sel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
        }
        draw_status_bar("历史版本");
    }

    if(g_history_confirm_restore) draw_confirm_overlay("恢复此历史版本？", "Enter恢复");
    if(g_history_confirm_delete) draw_confirm_overlay("删除此历史版本？", "Enter删除");
}

static const char *gtd_status_mark(const std::string &s) {
    if(s == "done") return "[x]";
    if(s == "doing") return "[>]";
    if(s == "waiting") return "[~]";
    return "[ ]";
}

static bool gtd_task_selected(int taskIdx) {
    if(g_gtd.multiSel.empty()) return false;
    return g_gtd.multiSel.count(g_gtd.data["tasks"][taskIdx]["id"].asString()) > 0;
}

static bool gtd_has_children(int treePos) {
    return treePos + 1 < (int)g_gtd.treeDepth.size() &&
           g_gtd.treeDepth[treePos + 1] > g_gtd.treeDepth[treePos];
}

static std::string gtd_row_text(int taskIdx, int depth, int treePos, bool drilled) {
    auto &task = g_gtd.data["tasks"][taskIdx];
    std::string row((size_t)(depth > 6 ? 6 : depth) * 2, ' ');
    if(gtd_task_selected(taskIdx)) {
        row += "[*] ";
    } else if(drilled) {
        if(gtd_has_children(treePos))
            row += g_gtd.folded.count(treePos) ? "[+] " : "[-] ";
        else
            row += "    ";
    }
    row += gtd_status_mark(task["status"].asString("todo"));
    row += " ";
    std::string pri = task["priority"].asString("B");
    if(!pri.empty()) row += pri + " ";
    row += task["title"].asString();
    std::string project = task["project"].asString();
    if(!project.empty()) row += "  @" + project;
    std::string ctx = task["context"].asString();
    if(!ctx.empty()) row += "  @" + ctx;
    auto &tags = task["tags"];
    if(tags.isArray())
        for(int i = 0; i < (int)tags.size(); ++i) row += " #" + tags[i].asString();
    std::string due = task["due"].asString();
    if(!due.empty()) row += "  截止 " + due;
    int prog = task["progress"].asInt(0);
    if(prog > 0) row += "  " + std::to_string(prog) + "%";
    return row;
}

static int gtd_visible_rows() {
    switch(g_gtd.mode) {
        case GtdMode::Add:
        case GtdMode::Filter:
        case GtdMode::Rename:
        case GtdMode::AddProject:
        case GtdMode::RenameProject:
        case GtdMode::AddContext:
        case GtdMode::AddTag:
        case GtdMode::RenameContext:
        case GtdMode::RenameTag: return 7;
        default: return 9;
    }
}

static void gtd_center_panel(int w, int h, int &x, int &y) {
    x = (screen_w() - w) / 2;
    y = (chrome_bottom() - h) / 2;
    if(y < 8) y = 8;
}

static lv_obj_t *gtd_dialog(const std::string &title, int w, int h) {
    int x = 0, y = 0;
    gtd_center_panel(w, h, x, y);
    lv_obj_t *dlg = box_raw(g_root, x, y, w, h, false);
    lv_obj_set_style_bg_color(dlg, g_theme.bg, 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    lv_obj_t *t = label(dlg, title, 0, 10, w - 16, 32);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_move_foreground(dlg);
    return dlg;
}

// 底部文本输入行 + 输入法候选条
static void gtd_text_input(int y, int h, const std::string &hint, const std::string &initial, bool multiline = false) {
    g_gtd.input = lv_textarea_create(g_root);
    lv_obj_set_pos(g_gtd.input, 8, y);
    lv_obj_set_size(g_gtd.input, screen_w() - 16, h);
    base_style(g_gtd.input);
    if(!multiline) lv_textarea_set_one_line(g_gtd.input, true);
    if(!hint.empty()) lv_textarea_set_placeholder_text(g_gtd.input, hint.c_str());
    if(!initial.empty()) lv_textarea_set_text(g_gtd.input, initial.c_str());
    lv_obj_add_state(g_gtd.input, LV_STATE_FOCUSED);
    lv_group_focus_obj(g_gtd.input);
    create_ime_bar();
    lv_obj_move_foreground(g_ime_bar);
    update_ime_bar();
}

// 文本输入模式的公共按键处理。返回 true 表示已消费。
static bool gtd_input_key(int key) {
    if(!g_gtd.input) return false;
    if(key == KEY_IME_TOGGLE) {
        g_linux_ime.toggle();
        update_ime_bar();
        return true;
    }
    std::string ime_out;
    if(g_linux_ime.handle_key(key, ime_out)) {
        if(!ime_out.empty()) lv_textarea_add_text(g_gtd.input, ime_out.c_str());
        update_ime_bar();
        return true;
    }
    bool multiline = g_gtd.mode == GtdMode::Note;
    if(key == KEY_LEFT) { lv_textarea_cursor_left(g_gtd.input); return true; }
    if(key == KEY_RIGHT) { lv_textarea_cursor_right(g_gtd.input); return true; }
    if(key == KEY_UP) { if(multiline) lv_textarea_cursor_up(g_gtd.input); return true; }
    if(key == KEY_DOWN) { if(multiline) lv_textarea_cursor_down(g_gtd.input); return true; }
    if(key == KEY_HOME) { lv_textarea_set_cursor_pos(g_gtd.input, 0); return true; }
    if(key == KEY_END) { lv_textarea_set_cursor_pos(g_gtd.input, LV_TEXTAREA_CURSOR_LAST); return true; }
    if(key == 8) { lv_textarea_delete_char(g_gtd.input); return true; }
    if(key == 127) { lv_textarea_delete_char_forward(g_gtd.input); return true; }
    if(key == '\n' || key == '\r') {
        if(multiline) { lv_textarea_add_char(g_gtd.input, '\n'); return true; }
        return false;
    }
    if(key >= 32 && key < 127) {
        lv_textarea_add_char(g_gtd.input, (uint32_t)key);
        return true;
    }
    return false;
}

static void render_gtd_tabs() {
    for(int i = 0; i < 5; ++i) {
        lv_obj_t *tab = box(g_root, 8 + i * 202, 8, 196, 38, i == g_gtd.view);
        lv_obj_set_style_border_width(tab, 0, 0);
        lv_obj_set_style_pad_all(tab, 0, 0);
        lv_obj_t *t = label(tab, std::string(i == g_gtd.view ? "● " : "") + k_gtd_views[i], 4, 6, 184, 26);
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
        if(i == g_gtd.view) lv_obj_set_style_text_color(t, g_theme.bg, 0);
    }
}

static void render_gtd_project_list() {
    label(g_root, "项目", 8, 8, 1008, 32);
    if(g_gtd.projectList.empty()) {
        lv_obj_t *empty = label_raw(g_root, "暂无项目。按 n 新建。", 0, screen_h() / 2 - 20, screen_w(), 40);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    if(g_gtd.sel >= (int)g_gtd.projectList.size()) g_gtd.sel = (int)g_gtd.projectList.size() - 1;
    if(g_gtd.sel < 0) g_gtd.sel = 0;
    int visible = gtd_visible_rows();
    if(g_gtd.sel < g_gtd.scroll) g_gtd.scroll = g_gtd.sel;
    if(g_gtd.sel >= g_gtd.scroll + visible) g_gtd.scroll = g_gtd.sel - visible + 1;
    if(g_gtd.scroll < 0) g_gtd.scroll = 0;
    auto &tasks = g_gtd.data["tasks"];
    for(int i = 0; i < visible && g_gtd.scroll + i < (int)g_gtd.projectList.size(); ++i) {
        int idx = g_gtd.scroll + i;
        const std::string &name = g_gtd.projectList[idx];
        int total = 0, done = 0;
        for(int t = 0; t < (int)tasks.size(); ++t) {
            if(tasks[t]["project"].asString() != name) continue;
            total++;
            if(tasks[t]["status"].asString("todo") == "done") done++;
        }
        std::string row = name + "   " + std::to_string(done) + "/" + std::to_string(total);
        lv_obj_t *r = box(g_root, 8, 58 + i * 50, 1008, 46, idx == g_gtd.sel);
        lv_obj_t *l = label(r, row, 6, 7, 988, 30);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        if(idx == g_gtd.sel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
    }
}

static void render_gtd_list() {
    render_gtd_tabs();
    int visible = gtd_visible_rows();
    if(g_gtd.sel < g_gtd.scroll) g_gtd.scroll = g_gtd.sel;
    if(g_gtd.sel >= g_gtd.scroll + visible) g_gtd.scroll = g_gtd.sel - visible + 1;
    if(g_gtd.scroll < 0) g_gtd.scroll = 0;
    bool drilled = gtd_in_project_drill();
    if(g_gtd.filtered.empty()) {
        lv_obj_t *empty = label_raw(g_root, "暂无任务。按 a 添加。", 0, screen_h() / 2 - 20, screen_w(), 40);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
    }
    for(int i = 0; i < visible && g_gtd.scroll + i < (int)g_gtd.filtered.size(); ++i) {
        int display_idx = g_gtd.scroll + i;
        int task_idx = g_gtd.filtered[display_idx];
        int depth = display_idx < (int)g_gtd.depth.size() ? g_gtd.depth[display_idx] : 0;
        int treePos = display_idx < (int)g_gtd.visPos.size() ? g_gtd.visPos[display_idx] : 0;
        std::string row = gtd_row_text(task_idx, depth, treePos, drilled);
        lv_obj_t *r = box(g_root, 8, 58 + i * 50, 1008, 46, display_idx == g_gtd.sel);
        lv_obj_t *l = label(r, row, 6, 7, 988, 30);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        if(display_idx == g_gtd.sel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
    }
}

static void render_gtd_detail() {
    auto &tasks = g_gtd.data["tasks"];
    if(g_gtd.detailIdx < 0 || g_gtd.detailIdx >= (int)tasks.size()) {
        g_gtd.mode = GtdMode::List;
        render_gtd_list();
        return;
    }
    auto &task = tasks[g_gtd.detailIdx];
    std::string head = std::string(gtd_status_mark(task["status"].asString("todo"))) + " " +
                       task["priority"].asString("B") + "  " + task["title"].asString();
    label(g_root, "详情  " + head, 8, 6, 1008, 34);
    for(int i = 0; i < k_gtd_field_count; ++i) {
        const GtdField &f = k_gtd_fields[i];
        std::string value;
        if(f.type == 'p') {
            std::string p = task["priority"].asString("B");
            value = p;
            for(int k = 0; k < 3; ++k)
                if(std::string(k_gtd_priority[k]) == p) value = k_gtd_priority_disp[k];
        } else if(f.type == 't') {
            std::string s = task["status"].asString("todo");
            value = s;
            for(int k = 0; k < 4; ++k)
                if(std::string(k_gtd_status[k]) == s) value = k_gtd_status_disp[k];
        } else if(f.type == 'c') {
            std::string c = task["context"].asString();
            value = c.empty() ? "(无)" : "@" + c;
        } else if(f.type == 'g') {
            auto &tt = task["tags"];
            if(tt.isArray())
                for(int j = 0; j < (int)tt.size(); ++j)
                    value += (value.empty() ? "" : " ") + std::string("#") + tt[j].asString();
            if(value.empty()) value = "(无)";
        } else if(f.type == 'n') {
            value = std::to_string(task["progress"].asInt(0)) + "%";
        } else if(f.type == 'm') {
            std::string note = task["note"].asString();
            size_t nl = note.find('\n');
            value = nl == std::string::npos ? note : note.substr(0, nl) + " …";
            if(value.empty()) value = "(空)";
        } else {
            value = task[f.key].asString();
            if(value.empty()) value = "(无)";
        }
        lv_obj_t *r = box(g_root, 8, 50 + i * 54, 1008, 50, i == g_gtd.detailField);
        lv_obj_t *a = label(r, f.label, 6, 9, 180, 30);
        lv_obj_t *b = label(r, value, 196, 9, 800, 30);
        lv_label_set_long_mode(b, LV_LABEL_LONG_CLIP);
        if(i == g_gtd.detailField) {
            lv_obj_set_style_text_color(a, g_theme.bg, 0);
            lv_obj_set_style_text_color(b, g_theme.bg, 0);
        }
    }
}

static void render_gtd_picker() {
    int n = (int)g_gtd.pickerOpts.size();
    int h = std::min(430, 70 + n * 42);
    int w = 520;
    lv_obj_t *dlg = gtd_dialog(k_gtd_fields[g_gtd.pickerField].label, w, h);
    int visible = (h - 60) / 42;
    if(g_gtd.pickerSel < g_gtd.pickerScroll) g_gtd.pickerScroll = g_gtd.pickerSel;
    if(g_gtd.pickerSel >= g_gtd.pickerScroll + visible) g_gtd.pickerScroll = g_gtd.pickerSel - visible + 1;
    if(g_gtd.pickerScroll < 0) g_gtd.pickerScroll = 0;
    for(int i = 0; i < visible && g_gtd.pickerScroll + i < n; ++i) {
        int idx = g_gtd.pickerScroll + i;
        bool on = idx == g_gtd.pickerSel;
        bool ticked = g_gtd.pickerToggled.count(idx) > 0;
        lv_obj_t *r = box(dlg, 8, 48 + i * 42, w - 32, 38, on);
        std::string text = g_gtd.pickerOpts[idx].second;
        if(k_gtd_fields[g_gtd.pickerField].type == 'g') text = std::string(ticked ? "[x] " : "[ ] ") + text;
        lv_obj_t *l = label(r, text, 6, 5, w - 52, 28);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        if(on) lv_obj_set_style_text_color(l, g_theme.bg, 0);
    }
}

static int gtd_days_in_month(int year, int month) {
    static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if(month < 1 || month > 12) return 30;
    if(month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) return 29;
    return d[month - 1];
}

static int gtd_weekday(int year, int month, int day) {
    tm t {};
    t.tm_year = year - 1900;
    t.tm_mon = month - 1;
    t.tm_mday = day;
    t.tm_hour = 12;
    mktime(&t);
    return t.tm_wday;
}

static void render_gtd_calendar() {
    int w = 620, h = 430;
    lv_obj_t *dlg = gtd_dialog(std::to_string(g_gtd.calYear) + "年" + std::to_string(g_gtd.calMonth) + "月", w, h);
    const char *wd[] = {"日", "一", "二", "三", "四", "五", "六"};
    for(int i = 0; i < 7; ++i) label(dlg, wd[i], 16 + i * 84, 50, 76, 26);
    int days = gtd_days_in_month(g_gtd.calYear, g_gtd.calMonth);
    int first = gtd_weekday(g_gtd.calYear, g_gtd.calMonth, 1);
    for(int d = 1; d <= days; ++d) {
        int cell = first + d - 1;
        int row = cell / 7, col = cell % 7;
        bool on = d == g_gtd.calSelDay;
        lv_obj_t *r = box(dlg, 16 + col * 84, 84 + row * 52, 76, 46, on);
        lv_obj_t *l = label(r, std::to_string(d), 0, 8, 76, 28);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        if(on) lv_obj_set_style_text_color(l, g_theme.bg, 0);
    }
    label(dlg, "方向键选日期 Enter确定 c清除 Esc取消 ←→换月", 8, h - 42, w - 32, 28);
}

static void render_gtd_context_mgr(bool is_ctx) {
    const auto &list = is_ctx ? g_gtd.contextList : g_gtd.tagList;
    int &sel = is_ctx ? g_gtd.ctxSel : g_gtd.tagSel;
    std::string title = is_ctx ? "情境管理" : "标签管理";
    label(g_root, title + "  " + std::to_string(list.size()) + "项", 8, 8, 1008, 32);
    if(list.empty()) {
        lv_obj_t *empty = label_raw(g_root, is_ctx ? "暂无情境。按 a 添加。" : "暂无标签。按 a 添加。",
                                0, screen_h() / 2 - 20, screen_w(), 40);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    if(sel >= (int)list.size()) sel = (int)list.size() - 1;
    if(sel < 0) sel = 0;
    int visible = gtd_visible_rows();
    if(sel < g_gtd.scroll) g_gtd.scroll = sel;
    if(sel >= g_gtd.scroll + visible) g_gtd.scroll = sel - visible + 1;
    if(g_gtd.scroll < 0) g_gtd.scroll = 0;
    auto &tasks = g_gtd.data["tasks"];
    for(int i = 0; i < visible && g_gtd.scroll + i < (int)list.size(); ++i) {
        int idx = g_gtd.scroll + i;
        int used = 0;
        for(int t = 0; t < (int)tasks.size(); ++t) {
            if(is_ctx) {
                if(tasks[t]["context"].asString() == list[idx]) used++;
            } else {
                auto &tt = tasks[t]["tags"];
                if(!tt.isArray()) continue;
                for(int j = 0; j < (int)tt.size(); ++j)
                    if(tt[j].asString() == list[idx]) { used++; break; }
            }
        }
        std::string row = (is_ctx ? "@" : "#") + list[idx] + "   " + std::to_string(used) + "项";
        lv_obj_t *r = box(g_root, 8, 58 + i * 50, 1008, 46, idx == sel);
        lv_obj_t *l = label(r, row, 6, 7, 988, 30);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        if(idx == sel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
    }
}

static void render_gtd_summary() {
    auto &tasks = g_gtd.data["tasks"];
    int total = (int)tasks.size();
    int byStatus[4] = {0, 0, 0, 0};
    int byPri[3] = {0, 0, 0};
    int overdue = 0;
    std::string today = today_string();
    for(int i = 0; i < (int)tasks.size(); ++i) {
        auto &t = tasks[i];
        std::string s = t["status"].asString("todo");
        for(int k = 0; k < 4; ++k)
            if(s == k_gtd_status[k]) byStatus[k]++;
        std::string p = t["priority"].asString("B");
        for(int k = 0; k < 3; ++k)
            if(p == k_gtd_priority[k]) byPri[k]++;
        std::string due = t["due"].asString();
        if(!due.empty() && s != "done" && due < today) overdue++;
    }
    int w = 560, h = 420;
    lv_obj_t *dlg = gtd_dialog("任务摘要", w, h);
    std::vector<std::string> lines = {
        "总计        " + std::to_string(total),
        "待办        " + std::to_string(byStatus[0]),
        "进行中      " + std::to_string(byStatus[1]),
        "已完成      " + std::to_string(byStatus[2]),
        "等待中      " + std::to_string(byStatus[3]),
        "",
        "优先级 A    " + std::to_string(byPri[0]),
        "优先级 B    " + std::to_string(byPri[1]),
        "优先级 C    " + std::to_string(byPri[2]),
        "",
        "已逾期      " + std::to_string(overdue),
        "项目数      " + std::to_string((int)g_gtd.projectList.size()),
    };
    for(int i = 0; i < (int)lines.size(); ++i) label(dlg, lines[i], 24, 52 + i * 28, w - 48, 26);
}

static void render_gtd_archive() {
    if(g_gtd.archiveBrowsing) {
        label(g_root, "归档 " + g_gtd.archiveViewMonth + "  " +
                          std::to_string((int)g_gtd.archiveTasks.size()) + "项", 8, 8, 1008, 32);
        int visible = 9;
        if(g_gtd.archiveViewSel >= (int)g_gtd.archiveTasks.size())
            g_gtd.archiveViewSel = (int)g_gtd.archiveTasks.size() - 1;
        if(g_gtd.archiveViewSel < 0) g_gtd.archiveViewSel = 0;
        int scroll = std::max(0, g_gtd.archiveViewSel - visible + 1);
        for(int i = 0; i < visible && scroll + i < (int)g_gtd.archiveTasks.size(); ++i) {
            auto &t = g_gtd.archiveTasks[scroll + i];
            std::string row = std::string(gtd_status_mark(t["status"].asString("done"))) + " " +
                              t["priority"].asString("B") + "  " + t["title"].asString();
            std::string completed = t["completed"].asString();
            if(!completed.empty()) row += "  " + completed;
            lv_obj_t *r = box(g_root, 8, 58 + i * 50, 1008, 46, scroll + i == g_gtd.archiveViewSel);
            lv_obj_t *l = label(r, row, 6, 7, 988, 30);
            lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
            if(scroll + i == g_gtd.archiveViewSel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
        }
        return;
    }
    label(g_root, "归档管理  " + std::to_string((int)g_gtd.archiveMonths.size()) + "个月", 8, 8, 1008, 32);
    if(g_gtd.archiveMonths.empty()) {
        lv_obj_t *empty = label_raw(g_root, "暂无归档。完成的任务会在次月自动归档。",
                                0, screen_h() / 2 - 20, screen_w(), 40);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    if(g_gtd.archiveSel >= (int)g_gtd.archiveMonths.size()) g_gtd.archiveSel = (int)g_gtd.archiveMonths.size() - 1;
    if(g_gtd.archiveSel < 0) g_gtd.archiveSel = 0;
    for(int i = 0; i < 9 && i < (int)g_gtd.archiveMonths.size(); ++i) {
        std::string row = g_gtd.archiveMonths[i] + "   " +
                          std::to_string(i < (int)g_gtd.archiveCounts.size() ? g_gtd.archiveCounts[i] : 0) + "项";
        lv_obj_t *r = box(g_root, 8, 58 + i * 50, 1008, 46, i == g_gtd.archiveSel);
        lv_obj_t *l = label(r, row, 6, 7, 988, 30);
        if(i == g_gtd.archiveSel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
    }
}

static void render_gtd_help() {
    lv_obj_t *dlg = box(g_root, 200, 30, 624, 510, false);
    lv_obj_set_style_bg_color(dlg, g_theme.bg, 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    lv_obj_move_foreground(dlg);
    label(dlg, "写作计划快捷键", 0, 10, 608, 32);
    int n = (int)(sizeof(k_gtd_help) / sizeof(k_gtd_help[0]));
    int visible = 14;
    if(g_gtd.helpScroll > n - visible) g_gtd.helpScroll = std::max(0, n - visible);
    if(g_gtd.helpScroll < 0) g_gtd.helpScroll = 0;
    for(int i = 0; i < visible && g_gtd.helpScroll + i < n; ++i)
        label(dlg, k_gtd_help[g_gtd.helpScroll + i], 16, 48 + i * 32, 588, 30);
}

// 弹窗类模式下,先画好背后那一层界面
static void render_gtd_underlay(GtdMode prev) {
    switch(prev) {
        case GtdMode::Detail: render_gtd_detail(); break;
        case GtdMode::Archive: render_gtd_archive(); break;
        case GtdMode::ContextMgr:
        case GtdMode::TagMgr: render_gtd_context_mgr(prev == GtdMode::ContextMgr); break;
        case GtdMode::AddProject:
        case GtdMode::RenameProject: render_gtd_project_list(); break;
        default:
            if(g_gtd.view == 3 && g_gtd.projectDrill < 0) render_gtd_project_list();
            else render_gtd_list();
            break;
    }
}

static void render_gtd() {
    clear_root();
    gtd_rebuild();
    if(g_gtd.mode == GtdMode::Picker) {
        render_gtd_underlay(GtdMode::Detail);
        render_gtd_picker();
        draw_status_bar("写作计划选择  空格切换 Enter确定 Esc取消");
        return;
    }
    if(g_gtd.mode == GtdMode::Calendar) {
        render_gtd_underlay(GtdMode::Detail);
        render_gtd_calendar();
        draw_status_bar("写作计划日期选择");
        return;
    }
    if(g_gtd.mode == GtdMode::Summary) {
        render_gtd_underlay(g_gtd.summaryPrev);
        render_gtd_summary();
        draw_status_bar("写作计划摘要  ↑↓滚动 Esc关闭");
        return;
    }
    if(g_gtd.mode == GtdMode::Help) {
        render_gtd_underlay(g_gtd.helpPrev);
        render_gtd_help();
        draw_status_bar("写作计划帮助  ↑↓滚动 Esc关闭");
        return;
    }
    if(g_gtd.mode == GtdMode::Detail || g_gtd.mode == GtdMode::Note) {
        render_gtd_detail();
        if(g_gtd.mode == GtdMode::Note) {
            std::string note = g_gtd.detailIdx >= 0 &&
                                       g_gtd.detailIdx < (int)g_gtd.data["tasks"].size()
                                   ? g_gtd.data["tasks"][g_gtd.detailIdx]["note"].asString()
                                   : "";
            gtd_text_input(48, 480, "备注内容,可多行", note, true);
            draw_status_bar("写作计划备注  Ctrl+Enter保存 Esc取消");
        } else {
            draw_status_bar("写作计划详情  ↑↓字段 Enter编辑 空格切换 Esc返回 ?帮助");
        }
        return;
    }
    if(g_gtd.mode == GtdMode::ContextMgr || g_gtd.mode == GtdMode::TagMgr) {
        render_gtd_context_mgr(g_gtd.mode == GtdMode::ContextMgr);
        draw_status_bar(g_gtd.mode == GtdMode::ContextMgr ? "写作计划情境  a添加 r重命名 d删除 Esc返回"
                                                          : "写作计划标签  a添加 r重命名 d删除 Esc返回");
        return;
    }
    if(g_gtd.mode == GtdMode::Archive) {
        render_gtd_archive();
        draw_status_bar(g_gtd.archiveBrowsing ? "写作计划归档浏览  ↑↓选择 Esc返回"
                                              : "写作计划归档  ↑↓选择 Enter浏览 d删除 Esc返回");
        return;
    }
    if(g_gtd.mode == GtdMode::Add || g_gtd.mode == GtdMode::AddProject ||
       g_gtd.mode == GtdMode::AddContext || g_gtd.mode == GtdMode::AddTag) {
        render_gtd_underlay(g_gtd.mode);
        std::string hint;
        if(g_gtd.mode == GtdMode::AddProject) hint = "新项目名称";
        else if(g_gtd.mode == GtdMode::AddContext) hint = "新情境名称(不含@)";
        else if(g_gtd.mode == GtdMode::AddTag) hint = "新标签名称(不含#)";
        else if(!g_gtd.pendingParent.empty()) hint = "子任务标题";
        else hint = "新任务标题";
        label(g_root, hint + (g_gtd.pendingProject.empty() ? "" : "  (@" + g_gtd.pendingProject + ")"),
              8, 440, 1008, 26);
        gtd_text_input(470, 58, hint, "", false);
        draw_status_bar("写作计划输入  Enter确认 Esc取消 Ctrl+Space输入法");
        return;
    }
    if(g_gtd.mode == GtdMode::Filter) {
        render_gtd_underlay(GtdMode::List);
        std::string cur = g_gtd.filterText;
        if(!g_gtd.filterContext.empty()) cur += " @" + g_gtd.filterContext;
        for(auto &t : g_gtd.filterTags) cur += " #" + t;
        label(g_root, "筛选: " + (cur.empty() ? "(无)" : cur), 8, 440, 1008, 26);
        gtd_text_input(470, 58, "关键词(匹配标题/备注),Enter确认", g_gtd.filterText, false);
        draw_status_bar("写作计划筛选  Enter确认 Esc清除并返回");
        return;
    }
    if(g_gtd.mode == GtdMode::Rename || g_gtd.mode == GtdMode::RenameProject ||
       g_gtd.mode == GtdMode::RenameContext || g_gtd.mode == GtdMode::RenameTag) {
        render_gtd_underlay(g_gtd.mode);
        label(g_root, "重命名: " + g_gtd.renameTarget, 8, 440, 1008, 26);
        gtd_text_input(470, 58, "新名称", g_gtd.renameTarget, false);
        draw_status_bar("写作计划重命名  Enter确认 Esc取消");
        return;
    }
    if(g_gtd.mode == GtdMode::Confirm) {
        render_gtd_underlay(g_gtd.confirmReturn);
        draw_confirm_overlay(g_gtd.confirmTitle, g_gtd.confirmAction);
        draw_status_bar("写作计划确认  Enter执行 Esc取消");
        return;
    }

    if(g_gtd.view == 3 && g_gtd.projectDrill < 0) {
        render_gtd_project_list();
        draw_status_bar("写作计划项目  " + std::to_string((int)g_gtd.projectList.size()) +
                        "个  Enter打开 n新建 r重命名 d删除 Esc返回");
        return;
    }
    render_gtd_list();
    if(!g_gtd.notice.empty()) {
        draw_status_bar(g_gtd.notice);
        g_gtd.notice.clear();
        return;
    }
    std::string left = std::string("写作计划") + k_gtd_views[g_gtd.view];
    if(gtd_in_project_drill()) left += " @" + g_gtd.projectList[g_gtd.projectDrill];
    left += "  " + std::to_string((int)g_gtd.filtered.size()) + "项";
    if(!g_gtd.multiSel.empty()) left += "  已选" + std::to_string((int)g_gtd.multiSel.size());
    if(!g_gtd.filterText.empty() || !g_gtd.filterContext.empty() || !g_gtd.filterTags.empty())
        left += "  [筛选中]";
    draw_status_bar(left);
}

// ── 大纲写作 ─────────────────────────────────────────────────────────────
static const int k_ol_row_y = 58;
static const int k_ol_row_h = 46;
static const int k_ol_row_pitch = 50;

static void outline_scroll_into(int &sel, int &scroll, int total, int visible) {
    if(sel < 0) sel = 0;
    if(total > 0 && sel >= total) sel = total - 1;
    if(sel < scroll) scroll = sel;
    if(sel >= scroll + visible) scroll = sel - visible + 1;
    if(scroll > total - visible) scroll = total - visible;
    if(scroll < 0) scroll = 0;
}

static void outline_row_colors(lv_obj_t *obj, bool selected) {
    lv_obj_set_style_text_color(obj, selected ? g_theme.bg : g_theme.fg, 0);
}

static lv_obj_t *outline_hint(const std::string &text) {
    lv_obj_t *e = label_raw(g_root, text, 0, screen_h() / 2 - 20, screen_w(), 40);
    lv_obj_set_style_text_align(e, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(e, g_theme.muted, 0);
    return e;
}

static lv_obj_t *outline_panel(int x, int y, int w, int h) {
    lv_obj_t *o = lv_obj_create(g_root);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_bg_color(o, g_theme.bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 2, 0);
    lv_obj_set_style_border_color(o, g_theme.fg, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_move_foreground(o);
    return o;
}

static void render_outline_projects() {
    label(g_root, "大纲项目", 8, 8, 1008, 32);
    int total = (int)g_ol.projects.size();
    outline_scroll_into(g_ol.sel, g_ol.scroll, total, 9);
    if(total == 0) outline_hint("暂无项目 — 按 n 新建");
    for(int i = 0; i < 9 && g_ol.scroll + i < total; ++i) {
        int pi = g_ol.scroll + i;
        bool sel = (pi == g_ol.sel);
        lv_obj_t *r = box(g_root, 8, k_ol_row_y + i * k_ol_row_pitch, 1008, k_ol_row_h, sel);
        lv_obj_t *l = label(r, LV_SYMBOL_DIRECTORY "  " + g_ol.projects[pi], 6, 7, 988, 30);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        outline_row_colors(l, sel);
    }
    draw_status_bar("n:新建 Enter:打开 d:删除 ?:帮助 Esc:返回");
}

// 行尾指示:书签 / 状态 / 备注 / 关联文件
static std::string outline_row_right(JsonValue &node) {
    std::string right;
    if(outline_is_bookmarked(node["id"].asString())) right += "★ ";
    right += k_outline_status_sym[outline_status_index(node["status"].asString("draft"))];
    if(!node["note"].asString().empty()) right += " [M]";
    if(!node["file"].asString().empty()) right += " " LV_SYMBOL_FILE;
    return right;
}

static void render_outline_browse(bool overlay) {
    label(g_root, g_ol.project.empty() ? "大纲" : g_ol.project, 8, 8, 1008, 32);
    outline_rebuild_filter();
    auto &n = outline_nodes();
    int total = (int)g_ol.filtered.size();
    outline_scroll_into(g_ol.sel, g_ol.scroll, total, 9);
    if(total == 0) outline_hint((int)n.size() == 0 ? "空项目 — 按 a 添加标题" : "无匹配标题");
    for(int i = 0; i < 9 && g_ol.scroll + i < total; ++i) {
        int fi = g_ol.scroll + i;
        int ni = g_ol.filtered[fi];
        auto &node = n[ni];
        bool sel = (fi == g_ol.sel);
        std::string prefix = g_ol.filterText.empty()
            ? outline_tree_prefix(ni)
            : std::string((size_t)node["level"].asInt(0) * 2, ' ');
        if(outline_has_children(ni)) prefix += g_ol.folded.count(ni) ? "▸ " : "▾ ";
        lv_obj_t *r = box(g_root, 8, k_ol_row_y + i * k_ol_row_pitch, 1008, k_ol_row_h, sel);
        lv_obj_t *l = label(r, prefix + node["title"].asString(), 6, 7, 738, 30);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        lv_obj_t *rr = label(r, outline_row_right(node), 752, 7, 238, 30);
        lv_obj_set_style_text_align(rr, LV_TEXT_ALIGN_RIGHT, 0);
        outline_row_colors(l, sel);
        outline_row_colors(rr, sel);
    }
    if(overlay) return;
    std::string st;
    if(!g_ol.filterText.empty()) st = "筛选: " + g_ol.filterText + "   Esc 清除";
    else if(!g_ol.filterTags.empty()) {
        st = "标签:";
        for(auto &t : g_ol.filterTags) st += " #" + t;
        st += "   Esc 清除";
    } else st = "?:帮助 a:标题 i:子项 Ent:详情 f:文件 /:筛选 t:标签 b:书签";
    draw_status_bar(st);
}

static std::string outline_field_value(JsonValue &node, int field) {
    switch(field) {
    case 1:
        return k_outline_status_disp[outline_status_index(node["status"].asString("draft"))];
    case 2: {
        std::string s = node["keywords"].asString();
        return s.empty() ? "(空)" : s;
    }
    case 3: {
        std::string s = node["note"].asString();
        if(s.empty()) return "(空)";
        size_t nl = s.find('\n');
        if(nl != std::string::npos) s = s.substr(0, nl) + "…";
        return s;
    }
    case 4: {
        auto &tt = node["tags"];
        if(!tt.isArray() || tt.size() == 0) return "(无)";
        std::string v = "#" + tt[0].asString();
        for(int j = 1; j < (int)tt.size(); ++j) v += " #" + tt[j].asString();
        return v;
    }
    default: {
        std::string s = node["title"].asString();
        return s.empty() ? "(空)" : s;
    }
    }
}

static void render_outline_detail(bool overlay) {
    auto &n = outline_nodes();
    auto &node = n[g_ol.detailIdx];
    label(g_root, node["title"].asString(), 8, 8, 1008, 32);
    static const char *k_fields[] = {"标题", "状态", "关键词", "备注", "标签"};
    for(int i = 0; i < 5; ++i) {
        bool sel = (i == g_ol.detailField);
        lv_obj_t *r = box(g_root, 8, k_ol_row_y + i * k_ol_row_pitch, 1008, k_ol_row_h, sel);
        lv_obj_t *l = label(r, std::string(k_fields[i]) + ": " + outline_field_value(node, i), 6, 7, 988, 30);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        outline_row_colors(l, sel);
    }
    std::string file = node["file"].asString();
    if(!file.empty()) {
        lv_obj_t *l = label(g_root, "文件: " + file, 14, k_ol_row_y + 5 * k_ol_row_pitch + 8, 988, 30);
        lv_obj_set_style_text_color(l, g_theme.muted, 0);
    }
    if(overlay) return;
    draw_status_bar("Enter:编辑 ↑↓:字段 s:摘要 f:关联文件 ?:帮助 Esc:返回");
}

static void render_outline_input(const std::string &title, bool multiline) {
    label(g_root, title, 8, 8, 1008, 32);
    g_ol.input = lv_textarea_create(g_root);
    lv_obj_set_pos(g_ol.input, 8, multiline ? 96 : 240);
    lv_obj_set_size(g_ol.input, 1008, multiline ? 424 : 58);
    base_style(g_ol.input);
    lv_textarea_set_one_line(g_ol.input, !multiline);
    lv_textarea_set_text(g_ol.input, g_ol.editBuf.c_str());
    lv_textarea_set_cursor_pos(g_ol.input, LV_TEXTAREA_CURSOR_LAST);
    lv_obj_add_state(g_ol.input, LV_STATE_FOCUSED);
    lv_group_focus_obj(g_ol.input);
    create_ime_bar();
    update_ime_bar();
    draw_status_bar(multiline ? "Enter换行 Esc保存返回" : "Enter确定 Esc取消");
}

static void render_outline_summary() {
    render_outline_browse(true);
    auto &n = outline_nodes();
    if(g_ol.summaryIdx < 0 || g_ol.summaryIdx >= (int)n.size()) return;
    auto &node = n[g_ol.summaryIdx];
    lv_obj_t *p = outline_panel(92, 100, 840, 380);
    lv_obj_t *t = label(p, "摘要", 14, 10, 812, 32);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *sl = label(p, "", 14, 46, 812, 2);
    lv_obj_set_style_bg_color(sl, g_theme.fg, 0);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, 0);

    auto &tt = node["tags"];
    std::string tags;
    if(tt.isArray())
        for(int j = 0; j < (int)tt.size(); ++j) {
            if(j) tags += " ";
            tags += "#" + tt[j].asString();
        }
    std::string kw = node["keywords"].asString();
    std::string note = node["note"].asString();
    for(char &c : note)
        if(c == '\n') c = ' ';
    std::string body;
    body += "状态: " + outline_field_value(node, 1) + "\n";
    body += "关键词: " + (kw.empty() ? "(无)" : kw) + "\n";
    body += "标签: " + (tags.empty() ? "(无)" : tags) + "\n";
    body += "备注: " + (note.empty() ? "(无)" : note);
    lv_obj_t *l = label(p, body, 14, 58 - g_ol.summaryScroll * 30, 812, 312);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    draw_status_bar("↑↓滚动 Esc返回");
}

static const char *k_outline_help[] = {
    "── 项目列表 ──",
    "↑↓ 选择",
    "Enter 打开项目",
    "n 新建项目",
    "d 删除项目",
    "Esc 返回",
    "",
    "── 大纲列表 ──",
    "↑↓ 选择标题",
    "a 添加标题",
    "i 添加子标题",
    "r 重命名标题",
    "Enter 详情面板",
    "f 关联文件并编辑",
    "s 摘要",
    "d 删除标题",
    "c 清除文件关联",
    "Tab 切换项目",
    "/ 筛选标题",
    "t 标签管理",
    "b 书签管理",
    "m 加/去书签",
    "z 折叠  Z 全部折叠",
    "j/k 上/下移动",
    "h/l 提升/降低层级",
    "Ctrl+E 导出 Markdown",
    "Esc 返回项目列表",
    "",
    "── 详情面板 ──",
    "↑↓ 选择字段",
    "Enter 编辑字段",
    "s 摘要  f 关联文件",
    "Esc 返回",
    "",
    "── 通用 ──",
    "? 显示帮助",
};

static void render_outline_help() {
    if(g_ol.helpPrev == OutlineMode::Projects) render_outline_projects();
    else if(g_ol.helpPrev == OutlineMode::Detail) render_outline_detail(true);
    else render_outline_browse(true);
    const int count = (int)(sizeof(k_outline_help) / sizeof(k_outline_help[0]));
    const int visible = 12;
    lv_obj_t *p = outline_panel(212, 90, 600, 420);
    lv_obj_t *t = label(p, "快捷键帮助", 14, 10, 572, 32);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    if(g_ol.helpScroll > count - visible) g_ol.helpScroll = count - visible;
    if(g_ol.helpScroll < 0) g_ol.helpScroll = 0;
    for(int i = 0; i < visible && g_ol.helpScroll + i < count; ++i) {
        const char *line = k_outline_help[g_ol.helpScroll + i];
        lv_obj_t *l = label(p, line, 20, 52 + i * 30, 560, 28);
        if((unsigned char)line[0] == 0xE2) lv_obj_set_style_text_color(l, g_theme.muted, 0);
    }
    draw_status_bar("↑↓滚动 Esc返回");
}

static void render_outline_bookmarks() {
    label(g_root, "书签管理", 8, 8, 1008, 32);
    auto &bm = g_ol.data["bookmarks"];
    int total = bm.isArray() ? (int)bm.size() : 0;
    outline_scroll_into(g_ol.bmSel, g_ol.scroll, total, 9);
    if(total == 0) outline_hint("暂无书签 — 在大纲中按 m 添加");
    for(int i = 0; i < 9 && g_ol.scroll + i < total; ++i) {
        int bi = g_ol.scroll + i;
        bool sel = (bi == g_ol.bmSel);
        lv_obj_t *r = box(g_root, 8, k_ol_row_y + i * k_ol_row_pitch, 1008, k_ol_row_h, sel);
        lv_obj_t *l = label(r, bm[bi]["title"].asString(), 6, 7, 988, 30);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        outline_row_colors(l, sel);
    }
    draw_status_bar("Enter:跳转 d:删除 Esc:返回  共 " + std::to_string(total) + " 项");
}

static void render_outline_tagmgr() {
    label(g_root, "标签管理", 8, 8, 1008, 32);
    int total = (int)g_ol.tagList.size();
    outline_scroll_into(g_ol.tagSel, g_ol.scroll, total, 9);
    if(total == 0) outline_hint("暂无标签 — 按 a 添加");
    for(int i = 0; i < 9 && g_ol.scroll + i < total; ++i) {
        int ti = g_ol.scroll + i;
        bool sel = (ti == g_ol.tagSel);
        lv_obj_t *r = box(g_root, 8, k_ol_row_y + i * k_ol_row_pitch, 1008, k_ol_row_h, sel);
        lv_obj_t *l = label(r, "#" + g_ol.tagList[ti], 6, 7, 900, 30);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        outline_row_colors(l, sel);
        bool active = false;
        for(auto &ft : g_ol.filterTags)
            if(ft == g_ol.tagList[ti]) { active = true; break; }
        if(active) {
            lv_obj_t *m = label(r, "●", 928, 7, 60, 30);
            lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_RIGHT, 0);
            outline_row_colors(m, sel);
        }
    }
    draw_status_bar("a:添加 d:删除 r:重命名 Enter:筛选 Esc:返回");
}

static void render_outline_confirm() {
    lv_obj_t *p = outline_panel(212, 218, 600, 164);
    lv_obj_t *m = label(p, g_ol.confirmMsg, 14, 30, 572, 60);
    lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(m, LV_LABEL_LONG_WRAP);
    lv_obj_t *h = label(p, "Enter 确认    Esc 取消", 14, 104, 572, 34);
    lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
    draw_status_bar("");
}

static void render_outline_picker() {
    render_outline_detail(true);
    int total = (int)g_ol.pickerVal.size();
    if(total == 0) return;
    const int maxVis = 6;
    int vis = total > maxVis ? maxVis : total;
    int boxH = vis * 40 + 20;
    lv_obj_t *p = outline_panel((screen_w() - 520) / 2, (chrome_bottom() - boxH) / 2, 520, boxH);
    int scroll = 0;
    if(total > maxVis) {
        scroll = g_ol.pickerSel - maxVis / 2;
        if(scroll < 0) scroll = 0;
        if(scroll + maxVis > total) scroll = total - maxVis;
    }
    bool isTags = (g_ol.pickerField == 4);
    for(int i = 0; i < vis; ++i) {
        int oi = scroll + i;
        bool sel = (oi == g_ol.pickerSel);
        std::string disp = isTags ? (g_ol.pickerToggled.count(oi) ? "[x] " : "[ ] ") : "";
        disp += g_ol.pickerDisp[oi];
        lv_obj_t *r = box(p, 8, 10 + i * 40, 504, 36, sel);
        lv_obj_t *l = label(r, disp, 6, 5, 488, 26);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        outline_row_colors(l, sel);
    }
}

static void render_outline() {
    clear_root();
    outline_normalize();
    if((g_ol.mode == OutlineMode::Detail || g_ol.mode == OutlineMode::Picker) &&
       (g_ol.detailIdx < 0 || g_ol.detailIdx >= (int)outline_nodes().size()))
        g_ol.mode = OutlineMode::Browse;
    switch(g_ol.mode) {
    case OutlineMode::Projects: render_outline_projects(); break;
    case OutlineMode::Browse: render_outline_browse(false); break;
    case OutlineMode::Detail: render_outline_detail(false); break;
    case OutlineMode::AddProject: render_outline_input("新建项目", false); break;
    case OutlineMode::AddHeading: render_outline_input("添加标题", false); break;
    case OutlineMode::AddSub: render_outline_input("添加子标题", false); break;
    case OutlineMode::EditText:
        render_outline_input(g_ol.editingTitle ? "编辑标题" : (g_ol.editingKeyword ? "编辑关键词" : "编辑备注"), false);
        break;
    case OutlineMode::Filter:
        render_outline_browse(true);
        create_ime_bar();
        update_ime_bar();
        draw_status_bar(g_ol.filterText.empty() ? "输入关键词筛选标题"
                                                : ("筛选: " + g_ol.filterText + "   Esc 清除"));
        break;
    case OutlineMode::Summary: render_outline_summary(); break;
    case OutlineMode::Help: render_outline_help(); break;
    case OutlineMode::BookmarkMgr: render_outline_bookmarks(); break;
    case OutlineMode::TagMgr: render_outline_tagmgr(); break;
    case OutlineMode::AddTag: render_outline_input("添加标签", false); break;
    case OutlineMode::RenameTag: render_outline_input("重命名标签", false); break;
    case OutlineMode::Confirm: render_outline_confirm(); break;
    case OutlineMode::Picker: render_outline_picker(); break;
    }
}

enum SetGroup {
    SG_MODE, SG_EDITOR, SG_IME, SG_FILE, SG_CONNECT, SG_ACCOUNT, SG_PERSONAL, SG_UPDATE, SG_COUNT
};

static const char *setting_group_label(SetGroup g) {
    switch(g) {
    case SG_MODE: return "系统设置";
    case SG_EDITOR: return "文本编辑器";
    case SG_IME: return "输入法设置";
    case SG_FILE: return "文件管理";
    case SG_CONNECT: return "连接管理";
    case SG_ACCOUNT: return "账号相关";
    case SG_PERSONAL: return "个人信息";
    case SG_UPDATE: return "软件更新";
    default: return "";
    }
}

struct SetItem {
    std::string key;  // 设置键;文本字段直接对应 g_settings 的键
    std::string label;
    std::string value;
    SetGroup group;
};

// 浏览列表的行模型: 每个分组前插一行可折叠的组标题, 默认全部折叠。
struct SetRow {
    bool header;
    SetGroup group;
    int item;  // SetItem 下标, 组标题为 -1
};
static bool g_setting_group_open[SG_COUNT];

static std::vector<SetRow> setting_rows(const std::vector<SetItem> &items) {
    std::vector<SetRow> rows;
    for(int g = 0; g < SG_COUNT; ++g) {
        bool has = false;
        for(const SetItem &it : items)
            if((int)it.group == g) { has = true; break; }
        if(!has) continue;
        rows.push_back({true, (SetGroup)g, -1});
        if(!g_setting_group_open[g]) continue;
        for(int i = 0; i < (int)items.size(); ++i)
            if((int)items[i].group == g) rows.push_back({false, (SetGroup)g, i});
    }
    return rows;
}

// 背光档位。最低 5%:这台机器的背光是 raw PWM,dm250 上又没有独立亮度键,
// 调到全黑就再也摸不回来了,所以不留 0% 这一档。
static const int kBacklightLevels[] = {5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};

// 把任意百分比对齐到最近的档位,免得打开列表时光标停在一个跟屏幕对不上的档上
static int backlight_nearest_level(int percent) {
    int best = kBacklightLevels[0];
    int best_dist = -1;
    for(int lv : kBacklightLevels) {
        int d = lv > percent ? lv - percent : percent - lv;
        if(best_dist < 0 || d < best_dist) {
            best_dist = d;
            best = lv;
        }
    }
    return best;
}

// 列表里显示的当前亮度:设过就用设置里的,没设过就现读硬件
static int backlight_display_percent() {
    int pct = g_settings.backlight_percent();
    if(pct > 0) return pct;
    int cur = backlight_current_percent();
    return cur > 0 ? cur : 100;
}

static int backlight_level_index() {
    int cur = backlight_display_percent();
    int best = 0;
    int best_dist = 101;
    for(int i = 0; i < (int)(sizeof(kBacklightLevels) / sizeof(kBacklightLevels[0])); ++i) {
        int d = std::abs(kBacklightLevels[i] - cur);
        if(d < best_dist) { best = i; best_dist = d; }
    }
    return best;
}

static void backlight_osd_apply(int idx) {
    int n = (int)(sizeof(kBacklightLevels) / sizeof(kBacklightLevels[0]));
    if(idx < 0) idx = 0;
    if(idx >= n) idx = n - 1;
    if(g_settings.backlight_percent() == kBacklightLevels[idx]) return;
    g_settings.set("backlight", std::to_string(kBacklightLevels[idx]));
    backlight_set_percent(kBacklightLevels[idx]);
}

static void backlight_osd_hide() {
    g_bl_osd_until = 0;
    if(g_bl_osd) {
        lv_obj_delete(g_bl_osd);
        g_bl_osd = nullptr;
        g_bl_osd_fill = nullptr;
        g_bl_osd_pct = nullptr;
    }
}

static void draw_backlight_osd() {
    if(!backlight_available()) return;
    g_bl_osd_until = lv_tick_get() + 1500;
    if(!g_bl_osd) {
        int w = ui_px(420);
        if(w < 320) w = 320;
        if(w > screen_w() - ui_px(40)) w = screen_w() - ui_px(40);
        int h = ui_px(86);
        int x = (screen_w() - w) / 2;
        int y = ui_px(24);
        g_bl_osd = box_raw(g_root, x, y, w, h, false);
        lv_obj_set_style_bg_color(g_bl_osd, g_theme.bg, 0);
        lv_obj_set_style_bg_opa(g_bl_osd, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(g_bl_osd, 2, 0);
        lv_obj_move_foreground(g_bl_osd);
        label_raw(g_bl_osd, "背光", ui_px(12), ui_px(10), w - ui_px(24), ui_line_h() + 2);
        int track_x = ui_px(12);
        int track_y = ui_px(48);
        g_bl_osd_track_w = w - ui_px(112);
        g_bl_osd_bar_h = ui_px(12);
        lv_obj_t *track = box_raw(g_bl_osd, track_x, track_y, g_bl_osd_track_w, g_bl_osd_bar_h, false);
        lv_obj_set_style_border_width(track, 1, 0);
        lv_obj_set_style_pad_all(track, 0, 0);
        g_bl_osd_fill = box_raw(g_bl_osd, track_x, track_y, 1, g_bl_osd_bar_h, false);
        lv_obj_set_style_border_width(g_bl_osd_fill, 0, 0);
        lv_obj_set_style_bg_color(g_bl_osd_fill, g_theme.fg, 0);
        g_bl_osd_pct = label_raw(g_bl_osd, "", w - ui_px(88), ui_px(42), ui_px(76), ui_line_h() + 2);
        lv_obj_set_style_text_align(g_bl_osd_pct, LV_TEXT_ALIGN_RIGHT, 0);
    }
    int pct = backlight_display_percent();
    int fill = g_bl_osd_track_w * pct / 100;
    if(fill < 1) fill = 1;
    lv_obj_set_width(g_bl_osd_fill, fill);
    if(g_bl_osd_pct) lv_label_set_text(g_bl_osd_pct, (std::to_string(pct) + "%").c_str());
    lv_obj_move_foreground(g_bl_osd);
}

static void backlight_osd_step(int dir) {
    int idx = backlight_level_index() + (dir > 0 ? 1 : -1);
    backlight_osd_apply(idx);
    draw_backlight_osd();
}

static const char *const kUsbModePath = "/sys/bus/platform/drivers/usb20_otg/force_usb_mode";

static bool usb_kbd_control_available() {
    return access("/usr/local/bin/usb-kbd", X_OK) == 0 &&
           access("/usr/local/bin/usb-kbd-on", X_OK) == 0 &&
           access("/usr/local/bin/usb-kbd-off", X_OK) == 0;
}

static bool usb_mode_control_available() {
    return access(kUsbModePath, W_OK) == 0 &&
           access("/usr/local/bin/mtp-on", X_OK) == 0 &&
           access("/usr/local/bin/mtp-off", X_OK) == 0;
}

// 直接读 OTG 驱动当前模式,别信设置文件:手动跑过脚本或开机服务都会改它
static std::string usb_mode_current() {
    std::string v = read_whole_file(kUsbModePath);
    while(!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
    if(v != "2") return "host";
    std::string fns = read_whole_file("/sys/class/android_usb/android0/functions");
    if(fns.find("ffs") != std::string::npos) return "kbd";
    return "mtp";
}

static const char *const kBtBondPath = "/root/.pjournal-lvgl/settings/bt_bond";

// 按 type 找蓝牙 rfkill,不假定编号
static std::string bt_rfkill_state_path() {
    for(int i = 0; i < 8; ++i) {
        std::string dir = "/sys/class/rfkill/rfkill" + std::to_string(i);
        std::string t = read_whole_file(dir + "/type");
        while(!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ')) t.pop_back();
        if(t == "bluetooth") return dir + "/state";
    }
    return "/sys/class/rfkill/rfkill0/state";
}

static bool bt_control_available() {
    std::string rfkill = bt_rfkill_state_path();
    return access(rfkill.c_str(), R_OK | W_OK) == 0 &&
           access("/usr/local/bin/bt-on", X_OK) == 0 &&
           access("/usr/local/bin/bt-off", X_OK) == 0 &&
           access("/usr/local/bin/bt-reset", X_OK) == 0 &&
           access("/usr/local/bin/ble-kbd", X_OK) == 0;
}

// 直接读 rfkill 状态:脚本和开机服务都会改它,设置文件里那份可能已过时
static std::string bt_power_current() {
    std::string v = read_whole_file(bt_rfkill_state_path());
    while(!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
    return v == "1" ? "1" : "0";
}

static bool bt_bond_exists() { return access(kBtBondPath, F_OK) == 0; }

// 长按半角/全角 1.5 秒:本地模式进入 USB 键盘模式,已在 USB 键盘模式则退出。
// 设置文件先写,脚本本身也会写一份(供开机 usb_host 服务读取)。
static void usb_kbd_toggle_from_key() {
    if(!usb_kbd_control_available()) return;
    bool exit_kbd = usb_mode_current() == "kbd";
    g_settings.set("usb_mode", exit_kbd ? "host" : "kbd");
    process::run_capture({exit_kbd ? "/usr/local/bin/usb-kbd-off"
                                   : "/usr/local/bin/usb-kbd-on"},
                         5000);
    if(g_screen == Screen::Settings) render();
}

// 枚举型设置的候选值 (存值, 显示名)。空表示非选项字段(文本编辑或跳转)。
static std::vector<std::pair<std::string, std::string>> setting_options(const std::string &k) {
    if(k == "theme") {
        std::vector<std::pair<std::string, std::string>> o;
        for(const ThemeDef &t : k_themes) o.push_back({t.id, t.label});
        return o;
    }
    if(k == "backlight") {
        std::vector<std::pair<std::string, std::string>> o;
        for(int n : kBacklightLevels) o.push_back({std::to_string(n), std::to_string(n) + "%"});
        return o;
    }
    if(k == "idle_dim_sec" || k == "idle_sleep_sec" || k == "lid_sleep_sec") {
        return {{"5", "5秒"}, {"10", "10秒"}, {"30", "30秒"}, {"60", "1分钟"},
                {"300", "5分钟"}, {"600", "10分钟"}, {"1200", "20分钟"},
                {"1800", "30分钟"}, {"3600", "1小时"}, {"0", "永不"}};
    }
    if(k == "app_mode") return {{"journal", "个人日记"}, {"quick", "快捷编辑"}, {"file", "文件编辑"}};
    if(k == "usb_mode") {
        std::vector<std::pair<std::string, std::string>> v = {{"host", "主机"}, {"mtp", "MTP设备"}};
        if(usb_kbd_control_available()) v.push_back({"kbd", "USB键盘"});
        return v;
    }
    if(k == "bt_mode") return {{"ble", "BLE键盘"}};
    if(k == "home_view") return {{"week", "周视图"}, {"month", "月视图"}};
    if(k == "input_mode") {
        std::vector<std::pair<std::string, std::string>> v = {{"builtin", "内置"}};
#ifdef PJOURNAL_HAS_RIME
        v.push_back({"rime", "rime+雾凇"});
#endif
#ifdef PJOURNAL_HAS_YONG
        v.push_back({"yong", "yong"});
#endif
        return v;
    }
    if(k == "editor_orientation") return {{"horizontal", "横排"}, {"vertical", "竖排"}};
    if(k == "journal_template") {
        // 「无」关闭模板日记;其余是 ~/Templates 下的 Markdown 文件
        std::vector<std::pair<std::string, std::string>> o = {{"__none__", "无"}};
        for(const std::string &f : journal_template_list())
            o.push_back({f, journal_template_display_name(f)});
        return o;
    }
    if(k == "editor_mode")
        return {{"normal", "正常"},
                {"typewriter", "打字机"},
                {"focus", "聚焦"},
                {"typewriter_focus", "打字机聚焦"}};
    if(k == "vertical_ref_line_style")
        return {{"solid", "实线"}, {"dash", "虚线"}, {"dot", "点状虚线"}};
    // 内置输入法选项。值与键名和 ESP32 版一致(见 Settings::imeFuzzy 等)。
    if(k == "ime_fuzzy")
        return {{"zcs", "z/zh c/ch s/sh"},
                {"zcs,nl", "+ n/l"},
                {"zcs,eneng,ining", "+ 前后鼻音"},
                {"all", "全部"},
                {"off", "关闭"}};
    if(k == "ime_predict_mode") return {{"always", "总是"}, {"space", "空格后"}, {"off", "关闭"}};
    if(k == "letter_sel_key")
        return {{"tab", "Tab键"}, {"lctrl", "左Ctrl"}, {"lwin", "左Win"}, {"lalt", "左Alt"},
                {"ralt", "右Alt"}, {"rwin", "右Win"}, {"rctrl", "右Ctrl"}, {"off", "关闭"}};
    if(k == "md_render" || k == "first_line_indent" || k == "version_history" ||
       k == "auto_save" || k == "recovery_draft" || k == "vertical_ref_line" ||
       k == "ime_sentence" || k == "ime_doc_context" || k == "ime_candidate_highlight" ||
       k == "wifi_power" || k == "bt_power" || k == "idle_screenoff")
        return {{"1", "开"}, {"0", "关"}};
    if(k == "font_size" || k == "ime_font_size" || k == "ui_font_size") {
        std::vector<std::pair<std::string, std::string>> o;
        if(k == "ui_font_size") {
            for(int n : {24, 27, 30, 34, 38, 42, 48, 54, 60}) o.push_back({std::to_string(n), std::to_string(n)});
        } else {
            for(int n : {16, 18, 20, 22, 24, 28, 32, 36, 48}) o.push_back({std::to_string(n), std::to_string(n)});
        }
        return o;
    }
    if(k == "line_spacing") {
        std::vector<std::pair<std::string, std::string>> o;
        for(int n : {0, 2, 4, 6, 8, 10, 12, 16, 20, 24})
            o.push_back({std::to_string(n),
                         std::to_string(n) + " px" + (n == k_md_line_space_default ? "（默认）" : "")});
        return o;
    }
    if(k == "font_file") {
        std::vector<std::pair<std::string, std::string>> o;
        for(const auto &f : g_fonts.fonts()) o.push_back({f.path, f.path});
        if(o.empty()) o.push_back({g_fonts.default_font_path(), g_fonts.default_font_path()});
        return o;
    }
    if(k == "font_bold_file" || k == "font_italic_file") {
        // 空值代表不指定真字体,用描两遍/斜切凑出效果
        std::vector<std::pair<std::string, std::string>> o{
            {"", k == "font_bold_file" ? "(伪粗体)" : "(伪斜体)"}};
        for(const auto &f : g_fonts.fonts()) o.push_back({f.path, f.path});
        return o;
    }
    return {};
}

// 枚举值 → 显示名(设置列表里那一列用)。找不到就原样显示存值。
static std::string setting_option_label(const std::string &k, const std::string &v) {
    for(const auto &o : setting_options(k))
        if(o.first == v) return o.second;
    return v;
}

static std::string setting_current_value(const std::string &k) {
    if(k == "theme") return g_settings.theme();
    if(k == "backlight") return std::to_string(backlight_nearest_level(backlight_display_percent()));
    if(k == "idle_dim_sec") return std::to_string(g_settings.idle_dim_sec());
    if(k == "idle_screenoff") return g_settings.idle_screenoff() ? "1" : "0";
    if(k == "idle_sleep_sec") return std::to_string(g_settings.idle_sleep_sec());
    if(k == "lid_sleep_sec") return std::to_string(g_settings.lid_sleep_sec());
    if(k == "app_mode") return g_settings.app_mode();
    if(k == "home_view") return g_settings.home_view();
    if(k == "font_size") return std::to_string(g_settings.font_size());
    if(k == "ime_font_size") return std::to_string(g_settings.ime_font_size());
    if(k == "ui_font_size") return std::to_string(g_settings.ui_font_size());
    if(k == "line_spacing") return std::to_string(g_settings.line_spacing());
    if(k == "max_text_kb") return std::to_string(g_settings.max_text_kb());
    if(k == "font_file") return g_settings.font_file().empty() ? g_fonts.default_font_path() : g_settings.font_file();
    if(k == "font_bold_file") return g_settings.font_bold_file();
    if(k == "font_italic_file") return g_settings.font_italic_file();
    if(k == "input_mode") return g_settings.input_mode();
    if(k == "ime_fuzzy") return g_settings.imeFuzzy();
    if(k == "ime_predict_mode") return g_settings.imePredictMode();
    if(k == "letter_sel_key") return g_settings.letterSelKey();
    if(k == "ime_sentence") return g_settings.imeSentence() ? "1" : "0";
    if(k == "ime_doc_context") return g_settings.imeDocContext() ? "1" : "0";
    if(k == "ime_candidate_highlight") return g_settings.imeCandidateHighlight() ? "1" : "0";
    if(k == "editor_orientation") return editor_vertical() ? "vertical" : "horizontal";
    if(k == "journal_template") {
        // 空值/失效值都按「加载行为」显示列表里第一个模板
        std::string sel = journal_template_selected();
        auto list = journal_template_list();
        if(sel == "__none__") return sel;
        if(!sel.empty() && std::find(list.begin(), list.end(), sel) != list.end()) return sel;
        return list.empty() ? "__none__" : list.front();
    }
    if(k == "weather_city") return g_settings.get("weather_city", "");
    if(k == "editor_mode") return g_settings.editor_mode();
    if(k == "vertical_ref_line_style") return g_settings.vertical_reference_line_style();
    if(k == "md_render") return g_settings.markdown_render() ? "1" : "0";
    if(k == "first_line_indent") return g_settings.first_line_indent() ? "1" : "0";
    if(k == "version_history") return g_settings.version_history() ? "1" : "0";
    if(k == "auto_save") return g_settings.auto_save() ? "1" : "0";
    if(k == "recovery_draft") return g_settings.recovery_draft() ? "1" : "0";
    if(k == "vertical_ref_line") return g_settings.vertical_reference_line() ? "1" : "0";
    if(k == "wifi_power") return g_wifi.powered() ? "1" : "0";
    if(k == "usb_mode") return usb_mode_current();
    if(k == "bt_power") return bt_power_current();
    if(k == "bt_mode") {
        std::string m = g_settings.get("bt_mode", "ble");
        return m == "ble" ? m : "ble";
    }
    return "";
}

static uint32_t g_idle_last_input_ms = 0;

static void setting_apply(const std::string &k, const std::string &v) {
    g_settings.set(k, v);
    if(k == "font_file") g_fonts.reset_fallbacks();
    if(k == "font_file" || k == "font_bold_file" || k == "font_italic_file" ||
       k == "font_size" || k == "ime_font_size" || k == "ui_font_size")
        app_ui_reload_font();
    if(k == "backlight") backlight_set_percent(atoi(v.c_str()));
    if(k == "idle_dim_sec" || k == "idle_sleep_sec" || k == "idle_screenoff") g_idle_last_input_ms = 0;
    if(k == "wifi_power") {
        // 真正给射频断电/上电;列表里的开/关读的是驱动实际状态
        wifi_power_start(v == "1");
    }
    if(k == "usb_mode") {
        // 脚本会切 OTG 角色并拉起/停掉对应守护进程,列表显示随后现读 sysfs
        std::string script;
        if(v == "mtp") script = "/usr/local/bin/mtp-on";
        else if(v == "kbd") script = "/usr/local/bin/usb-kbd-on";
        else script = usb_mode_current() == "kbd" ? "/usr/local/bin/usb-kbd-off" : "/usr/local/bin/mtp-off";
        process::run_capture({script}, 5000);
    }
    if(k == "bt_power") {
        process::run_capture({v == "1" ? "/usr/local/bin/bt-on" : "/usr/local/bin/bt-off"}, 5000);
    }
    // 输入法设置改了要立即生效,不能让用户重启(模糊音缓存/整句等快照都在 IME 里)
    g_linux_ime.reload_settings();
    app_ui_reload_theme();
}

static bool g_setting_pick_active = false;
static bool g_setting_confirm_reset = false;
static int g_setting_pick_sel = 0;
static std::string g_setting_pick_key, g_setting_pick_label, g_setting_pick_orig;
static std::vector<std::pair<std::string, std::string>> g_setting_pick_opts;

static void open_setting_pick(const SetItem &it) {
    std::vector<std::pair<std::string, std::string>> opts = setting_options(it.key);
    if(opts.empty()) return;
    g_setting_pick_active = true;
    g_setting_pick_key = it.key;
    g_setting_pick_label = it.label;
    g_setting_pick_opts = std::move(opts);
    g_setting_pick_sel = 0;
    std::string cur = setting_current_value(it.key);
    g_setting_pick_orig = cur;
    for(size_t i = 0; i < g_setting_pick_opts.size(); ++i)
        if(g_setting_pick_opts[i].first == cur) { g_setting_pick_sel = (int)i; break; }
    render();
}

static std::string vertical_style_label() {
    std::string s = g_settings.vertical_reference_line_style();
    if(s == "dash") return "虚线";
    if(s == "dot") return "点状虚线";
    return "实线";
}

// 设置页只拿 WiFi 状态当显示值,不必每次重画都 fork 两次 wpa_cli。
static const WifiStatus &settings_wifi_status() {
    static WifiStatus st;
    static uint32_t next_ms = 0;
    static bool last_powered = false;
    uint32_t now = lv_tick_get();
    const bool powered = g_wifi.powered();
    if(powered != last_powered) {
        last_powered = powered;
        next_ms = 0;  // 电源刚切换过,别等 5 秒才刷新
    }
    if(next_ms == 0 || (int32_t)(now - next_ms) >= 0) {
        // 射频断电时 wpa_cli 只会空转,不必每 5 秒 fork 两次
        st = powered ? g_wifi.status() : WifiStatus{};
        next_ms = now + 5000;
    }
    return st;
}

enum class UpdateKind { Journal, Dict };
enum class UpdatePhase { Idle, Checking, Latest, Downloading, Installing, Failed };

struct UpdateCheckResult {
    uint32_t gen = 0;
    bool ok = false;
    std::string value;  // 远程版本\n下载地址
    std::string error;
};

struct UpdateState {
    UpdateKind kind = UpdateKind::Journal;
    UpdatePhase phase = UpdatePhase::Idle;
    std::string current_version;
    std::string remote_version;
    std::string download_url;
    std::string error;
    std::atomic<int64_t> downloaded{0};
    std::atomic<int64_t> total{0};
    std::atomic<bool> download_done{false};
    std::atomic<bool> download_ok{false};
    std::mutex mutex;
    std::string download_error;
    uint32_t next_progress_render_ms = 0;
};

static UpdateState g_update;
static std::atomic<uint32_t> g_update_gen{0};
static std::mutex g_update_check_mutex;
static std::shared_ptr<UpdateCheckResult> g_update_check_result;

static std::string format_bytes(int64_t bytes) {
    if(bytes < 0) bytes = 0;
    char buf[64];
    if(bytes >= 1024LL * 1024 * 1024)
        snprintf(buf, sizeof(buf), "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    else if(bytes >= 1024LL * 1024)
        snprintf(buf, sizeof(buf), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else if(bytes >= 1024)
        snprintf(buf, sizeof(buf), "%.1f KB", (double)bytes / 1024.0);
    else
        snprintf(buf, sizeof(buf), "%lld B", (long long)bytes);
    return buf;
}

static std::string update_target_path(UpdateKind kind) {
    if(kind == UpdateKind::Dict) {
        const char *override_path = getenv("PJOURNAL_DICT_BIN");
        if(override_path && *override_path) return override_path;
        const std::string exe = app_ui_exe_path();
        if(exe.empty()) return std::string();
        const size_t slash = exe.rfind('/');
        const std::string dir = slash == std::string::npos ? std::string(".") : exe.substr(0, slash);
        return dir + "/pjournal-dict";
    }
    return app_ui_exe_path();
}

static std::string update_status_text() {
    switch(g_update.phase) {
    case UpdatePhase::Idle:
    case UpdatePhase::Checking: return "正在检查更新...";
    case UpdatePhase::Latest: return "当前版本已是最新版本";
    case UpdatePhase::Downloading:
    case UpdatePhase::Installing: return "有更新";
    case UpdatePhase::Failed: return "更新失败";
    }
    return "";
}

static void update_start_check(UpdateKind kind) {
    const uint32_t gen = ++g_update_gen;
    g_update.kind = kind;
    g_update.phase = UpdatePhase::Checking;
    g_update.current_version =
        kind == UpdateKind::Journal ? std::string(PJOURNAL_VERSION) : std::string(PJOURNAL_DICT_VERSION);
    g_update.remote_version.clear();
    g_update.download_url.clear();
    g_update.error.clear();
    g_update.downloaded.store(0);
    g_update.total.store(0);
    g_update.download_done.store(false);
    g_update.download_ok.store(false);
    g_update.next_progress_render_ms = 0;
    {
        std::lock_guard<std::mutex> lk(g_update_check_mutex);
        g_update_check_result.reset();
    }
    const std::string prefix = kind == UpdateKind::Journal ? "pjournal-lvgl-" : "pjournal-dict-";
    try {
        std::thread([gen, prefix]() {
            UpdateCheckResult res;
            res.gen = gen;
            try {
                HttpResult h = http_request(
                    "GET", "https://api.github.com/repos/autumnc/pjournal-lvgl/releases/latest",
                    {"Accept: application/vnd.github+json", "User-Agent: pjournal-lvgl"}, "", 15000);
                if(!h.ok) {
                    res.ok = false;
                    res.error = h.error.empty() ? "网络请求失败" : h.error;
                } else if(h.status != 200) {
                    res.ok = false;
                    res.error = "HTTP " + std::to_string(h.status);
                } else {
                    std::string rv, url, err;
                    if(parse_release_asset(h.body, prefix, rv, url, err)) {
                        res.ok = true;
                        res.value = rv + "\n" + url;
                    } else {
                        res.ok = false;
                        res.error = err.empty() ? "发布信息解析失败" : err;
                    }
                }
            } catch(...) {
                res.ok = false;
                res.error = "检查更新失败";
            }
            std::lock_guard<std::mutex> lk(g_update_check_mutex);
            if(gen == g_update_gen.load(std::memory_order_acquire))
                g_update_check_result = std::make_shared<UpdateCheckResult>(res);
        }).detach();
    } catch(...) {
        if(gen == g_update_gen.load()) {
            g_update.phase = UpdatePhase::Failed;
            g_update.error = "无法启动检查任务";
        }
    }
}

static void update_start_download() {
    const std::string url = g_update.download_url;
    const std::string target = update_target_path(g_update.kind);
    if(url.empty() || target.empty()) {
        g_update.phase = UpdatePhase::Failed;
        g_update.error = "无法确定更新文件位置";
        return;
    }
    const uint32_t gen = g_update_gen.load();
    g_update.phase = UpdatePhase::Downloading;
    g_update.downloaded.store(0);
    g_update.total.store(0);
    g_update.download_done.store(false);
    g_update.download_ok.store(false);
    g_update.next_progress_render_ms = 0;
    {
        std::lock_guard<std::mutex> lk(g_update.mutex);
        g_update.download_error.clear();
    }
    try {
        std::thread([url, target, gen]() {
            const std::string tmp = target + ".download";
            std::string err;
            bool ok = false;
            try {
                ok = download_to_file(url, tmp, g_update.downloaded, g_update.total, err);
            } catch(...) {
                ok = false;
                err = "下载失败";
            }
            if(gen != g_update_gen.load(std::memory_order_acquire)) return;
            {
                std::lock_guard<std::mutex> lk(g_update.mutex);
                g_update.download_error = ok ? std::string() : (err.empty() ? "下载失败" : err);
            }
            g_update.download_ok.store(ok, std::memory_order_release);
            g_update.download_done.store(true, std::memory_order_release);
        }).detach();
    } catch(...) {
        g_update.phase = UpdatePhase::Failed;
        g_update.error = "无法启动下载任务";
    }
}

static void update_poll() {
    UpdateCheckResult res;
    bool has_result = false;
    {
        std::lock_guard<std::mutex> lk(g_update_check_mutex);
        if(g_update_check_result && g_update_check_result->gen == g_update_gen.load()) {
            res = *g_update_check_result;
            g_update_check_result.reset();
            has_result = true;
        }
    }
    if(has_result) {
        if(res.ok) {
            const size_t nl = res.value.find('\n');
            const std::string rv = nl == std::string::npos ? res.value : res.value.substr(0, nl);
            const std::string url = nl == std::string::npos ? std::string() : res.value.substr(nl + 1);
            g_update.remote_version = rv;
            g_update.download_url = url;
            if(!rv.empty() && !url.empty() &&
               compare_versions(rv, g_update.current_version) > 0) {
                update_start_download();
            } else {
                g_update.phase = UpdatePhase::Latest;
            }
        } else {
            g_update.phase = UpdatePhase::Failed;
            g_update.error = res.error.empty() ? "检查更新失败" : res.error;
        }
        if(g_screen == Screen::SoftwareUpdate) render();
    }

    if(g_update.phase == UpdatePhase::Downloading &&
       g_update.download_done.load(std::memory_order_acquire)) {
        const bool ok = g_update.download_ok.load(std::memory_order_relaxed);
        std::string err;
        {
            std::lock_guard<std::mutex> lk(g_update.mutex);
            err = g_update.download_error;
        }
        g_update.download_done.store(false, std::memory_order_relaxed);
        if(!ok) {
            g_update.phase = UpdatePhase::Failed;
            g_update.error = err.empty() ? "下载失败" : err;
            if(g_screen == Screen::SoftwareUpdate) render();
        } else {
            g_update.phase = UpdatePhase::Installing;
            const std::string target = update_target_path(g_update.kind);
            const std::string tmp = target + ".download";
            std::string replace_error;
            if(target.empty() || !replace_executable(target, tmp, replace_error)) {
                g_update.phase = UpdatePhase::Failed;
                g_update.error = replace_error.empty() ? "替换程序失败" : replace_error;
                if(!tmp.empty()) unlink(tmp.c_str());
                if(g_screen == Screen::SoftwareUpdate) render();
            } else {
                app_ui_request_reload();
                return;
            }
        }
    }

    if(g_update.phase == UpdatePhase::Downloading && g_screen == Screen::SoftwareUpdate) {
        const uint32_t now = lv_tick_get();
        if(g_update.next_progress_render_ms == 0 ||
           (int32_t)(now - g_update.next_progress_render_ms) >= 0) {
            g_update.next_progress_render_ms = now + 100;
            render();
        }
    }
}

static void update_open(UpdateKind kind) {
    if(g_update.phase == UpdatePhase::Downloading ||
       g_update.phase == UpdatePhase::Installing) {
        goto_screen(Screen::SoftwareUpdate);
        return;
    }
    goto_screen(Screen::SoftwareUpdate);
    update_start_check(kind);
    render();
}

static void render_update() {
    clear_root();
    const bool is_dict = g_update.kind == UpdateKind::Dict;
    label(g_root, is_dict ? "词典更新" : "日记软件更新", 8, 8, 1008, 32);
    auto row = [](const std::string &key, const std::string &value, int y) {
        lv_obj_t *r = box(g_root, 8, y, 1008, 56, false);
        label(r, key + ": " + value, 6, 10, 988, 34);
    };
    row("当前版本", g_update.current_version.empty() ? "未知" : g_update.current_version, 72);
    row("远程版本",
        g_update.phase == UpdatePhase::Checking || g_update.phase == UpdatePhase::Idle
            ? "获取中..."
            : (g_update.remote_version.empty() ? "未知" : g_update.remote_version),
        140);
    row("更新状态", update_status_text(), 208);

    if(g_update.phase == UpdatePhase::Downloading ||
       g_update.phase == UpdatePhase::Installing) {
        const int64_t downloaded = g_update.downloaded.load();
        const int64_t total = g_update.total.load();
        int pct = 0;
        if(total > 0) {
            pct = (int)(downloaded * 100 / total);
            if(pct < 0) pct = 0;
            if(pct > 100) pct = 100;
        }
        lv_obj_t *bar = box(g_root, 8, 296, 1008, 36, false);
        if(pct > 0) {
            lv_obj_t *fill = lv_obj_create(bar);
            lv_obj_remove_style_all(fill);
            lv_obj_set_pos(fill, 0, 0);
            lv_obj_set_size(fill, lv_obj_get_content_width(bar) * pct / 100,
                            lv_obj_get_content_height(bar));
            lv_obj_set_style_bg_color(fill, g_theme.accent, 0);
            lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
            lv_obj_remove_flag(fill, LV_OBJ_FLAG_SCROLLABLE);
        }
        std::string info;
        if(g_update.phase == UpdatePhase::Installing) {
            info = "下载完成，正在替换程序...";
        } else {
            info = "正在下载 " + format_bytes(downloaded);
            if(total > 0)
                info += " / " + format_bytes(total) + " (" + std::to_string(pct) + "%)";
        }
        label(g_root, info, 8, 344, 1008, 34);
    }
    if(!g_update.error.empty()) {
        lv_obj_t *e = label(g_root, "错误: " + g_update.error, 8, 396, 1008, 68);
        lv_obj_set_style_text_color(e, g_theme.muted, 0);
    }
    draw_status_bar("Esc返回  r重新检查  更新中请勿断电");
}

static void handle_update(int key) {
    if(key == 27 || key == 'q' || key == 'Q') {
        goto_screen(Screen::Settings);
        return;
    }
    if(key == 'r' || key == 'R') {
        if(g_update.phase == UpdatePhase::Downloading ||
           g_update.phase == UpdatePhase::Installing) {
            set_status("正在更新，请稍候");
            return;
        }
        if(g_update.phase == UpdatePhase::Checking) {
            set_status("正在检查更新...");
            return;
        }
        update_start_check(g_update.kind);
        render();
        return;
    }
    render();
}

static std::vector<SetItem> settings_items() {
    std::string im = g_settings.input_mode();
    std::string input = im == "rime" ? "rime+雾凇"
                        : im == "yong" ? "yong"
                                       : "内置";
    std::string appModeLabel = "个人日记";
    if(g_settings.app_mode() == "quick") appModeLabel = "快捷编辑";
    else if(g_settings.app_mode() == "file") appModeLabel = "文件编辑";
    IME &ime = IME::getInstance();
    ime.ensureUserDictLoaded();
    const WifiStatus &wst = settings_wifi_status();
    std::vector<SetItem> v = {
        // 系统设置
        {"theme", "主题", theme_def(g_settings.theme())->label, SG_MODE},
        {"app_mode", "工作模式", appModeLabel, SG_MODE},
        {"home_view", "主页视图", g_settings.home_view() == "month" ? "月视图" : "周视图", SG_MODE},
        {"ui_font_size", "界面字号", std::to_string(g_settings.ui_font_size()), SG_MODE},
        {"journal_template", "模板日记",
         setting_option_label("journal_template", setting_current_value("journal_template")), SG_MODE},
        {"lid_sleep_sec", "合盖休眠时间",
         setting_option_label("lid_sleep_sec", setting_current_value("lid_sleep_sec")), SG_MODE},
        {"idle_dim_sec", "空闲自动暗屏",
         setting_option_label("idle_dim_sec", setting_current_value("idle_dim_sec")), SG_MODE},
        {"idle_screenoff", "空闲自动关屏", g_settings.idle_screenoff() ? "开" : "关", SG_MODE},
        {"idle_sleep_sec", "空闲自动休眠",
         setting_option_label("idle_sleep_sec", setting_current_value("idle_sleep_sec")), SG_MODE},
        {"reload", "重新加载", "应用输入法等更改", SG_MODE},
        // 文本编辑器
        {"editor_orientation", "文字方向", editor_vertical() ? "竖排" : "横排", SG_EDITOR},
        {"editor_mode", "编辑模式", editor_mode_label(), SG_EDITOR},
        {"font_size", "文字编辑字号", std::to_string(g_settings.font_size()), SG_EDITOR},
        {"font_file", "正文字体", g_settings.font_file().empty() ? g_fonts.default_font_path() : g_settings.font_file(), SG_EDITOR},
        {"font_bold_file", "粗体字体",
         g_settings.font_bold_file().empty() ? "(伪粗体)" : g_settings.font_bold_file(), SG_EDITOR},
        {"font_italic_file", "斜体字体",
         g_settings.font_italic_file().empty() ? "(伪斜体)" : g_settings.font_italic_file(), SG_EDITOR},
        {"line_spacing", "行距", setting_option_label("line_spacing", std::to_string(g_settings.line_spacing())), SG_EDITOR},
        {"max_text_kb", "大文件上限",
         g_settings.max_text_kb() == 0 ? "不限" : (std::to_string(g_settings.max_text_kb()) + " KB"), SG_EDITOR},
        {"md_render", "Markdown渲染", g_settings.markdown_render() ? "开" : "关", SG_EDITOR},
        {"first_line_indent", "首行缩进", g_settings.first_line_indent() ? "开" : "关", SG_EDITOR},
        {"auto_save", "自动保存", g_settings.auto_save() ? "开" : "关", SG_EDITOR},
        {"recovery_draft", "恢复草稿", g_settings.recovery_draft() ? "开" : "关", SG_EDITOR},
        {"version_history", "历史版本", g_settings.version_history() ? "开" : "关", SG_EDITOR},
        // 输入法设置
        {"input_mode", "输入法", input, SG_IME},
        {"ime_font_size", "输入法字号", std::to_string(g_settings.ime_font_size()), SG_IME},
        {"ime_fuzzy", "拼音模糊音", setting_option_label("ime_fuzzy", g_settings.imeFuzzy()), SG_IME},
        {"ime_predict_mode", "联想候选", setting_option_label("ime_predict_mode", g_settings.imePredictMode()), SG_IME},
        {"ime_sentence", "整句候选", g_settings.imeSentence() ? "开" : "关", SG_IME},
        {"ime_doc_context", "正文词优先", g_settings.imeDocContext() ? "开" : "关", SG_IME},
        {"ime_candidate_highlight", "候选高亮", g_settings.imeCandidateHighlight() ? "开" : "关", SG_IME},
        {"letter_sel_key", "字母选字按键", setting_option_label("letter_sel_key", g_settings.letterSelKey()), SG_IME},
        {"dict", "词库管理",
         "固定 " + std::to_string(ime.userDictSize(IME::FIXED_DICT)) + " / 动态 " +
             std::to_string(ime.userDictSize(IME::DYNAMIC_DICT)) + " / 联想 " +
             std::to_string(ime.userDictSize(IME::PREDICT_DICT)), SG_IME},
        // 文件管理
        {"journal_dir", "保存位置", g_settings.journal_dir(), SG_FILE},
        {"file_mgr", "文件管理",
         file_manager_server_running() ? ("运行中 :" + std::to_string(file_manager_server_get_port()))
                                       : "已停止", SG_FILE},
        {"file_mgr_token", "文件管理密码", g_settings.get("file_mgr_token", "").empty() ? "" : "******", SG_FILE},
        // 连接管理
        {"wifi_power", "WiFi开关", g_wifi.powered() ? "开" : "关", SG_CONNECT},
        {"wifi", "WiFi管理",
         !g_wifi.powered() ? "已关闭"
                           : (wst.connected ? ("已连接 " + wst.ssid + " " + wst.ip) : "未连接"),
         SG_CONNECT},
        {"usb_mode", "USB模式", setting_option_label("usb_mode", setting_current_value("usb_mode")),
         SG_CONNECT},
        {"bt_power", "蓝牙开关", bt_power_current() == "1" ? "开" : "关", SG_CONNECT},
        {"bt_mode", "蓝牙模式", setting_option_label("bt_mode", setting_current_value("bt_mode")),
         SG_CONNECT},
        {"bt_pair_reset", "配对重置", bt_bond_exists() ? "已配对" : "未配对", SG_CONNECT},
        // 账号相关
        {"deepseek_key", "Deepseek Key", g_settings.get("deepseek_key", "").empty() ? "" : "******", SG_ACCOUNT},
        {"polish_prompt", "润色提示词", g_settings.get("polish_prompt", "").empty() ? "(未设置)" : "(已设置)", SG_ACCOUNT},
        {"flomo_email", "Flomo 邮箱", g_settings.get("flomo_email", ""), SG_ACCOUNT},
        {"flomo_pass", "Flomo 密码", g_settings.get("flomo_pass", "").empty() ? "" : "******", SG_ACCOUNT},
        {"flomo_token", "Flomo Token", g_settings.get("flomo_token", "").empty() ? "未生成" : "已生成", SG_ACCOUNT},
        {"webdav_url", "WebDAV URL", g_settings.get("webdav_url", ""), SG_ACCOUNT},
        {"webdav_user", "WebDAV 用户", g_settings.get("webdav_user", ""), SG_ACCOUNT},
        {"webdav_pass", "WebDAV 密码", g_settings.get("webdav_pass", "").empty() ? "" : "******", SG_ACCOUNT},
        {"webdav_dir", "远程目录",
         g_settings.get("webdav_dir", "").empty() ? "(默认 journal)" : g_settings.get("webdav_dir", ""), SG_ACCOUNT},
        // 个人信息
        {"personal_exp", "个人经历", g_settings.get("personal_exp", "").empty() ? "(未设置)" : "(已设置)", SG_PERSONAL},
        {"personal_hob", "个人爱好", g_settings.get("personal_hob", "").empty() ? "(未设置)" : "(已设置)", SG_PERSONAL},
        // 软件更新
        {"update_journal", "日记软件更新", std::string("当前 ") + PJOURNAL_VERSION, SG_UPDATE},
        {"update_dict", "词典更新", std::string("当前 ") + PJOURNAL_DICT_VERSION, SG_UPDATE},
    };
    // 模板日记关闭时天气地区没有意义,整项隐藏
    if(journal_template_enabled()) {
        auto tpl = std::find_if(v.begin(), v.end(),
                                [](const SetItem &it) { return it.key == "journal_template"; });
        v.insert(tpl + 1, {"weather_city", "天气地区", g_settings.get("weather_city", ""), SG_MODE});
    }
    // 机器上没有 rkwifi 控制口(开发机)就不显示电源开关,免得留一个按了没反应的项
    if(!g_wifi.power_control_available())
        for(auto it = v.begin(); it != v.end(); ++it)
            if(it->key == "wifi_power") { v.erase(it); break; }
    // 没有 OTG 模式节点或 MTP 脚本的机器(开发机)不显示 USB 模式
    if(!usb_mode_control_available())
        for(auto it = v.begin(); it != v.end(); ++it)
            if(it->key == "usb_mode") { v.erase(it); break; }
    if(!bt_control_available()) {
        v.erase(std::remove_if(v.begin(), v.end(), [](const SetItem &it) {
                    return it.key == "bt_power" || it.key == "bt_mode" ||
                           it.key == "bt_pair_reset";
                }),
                v.end());
    }
    // 机器上没有背光设备就没有这一项(x86 上跑时整项消失,不留一个按了没反应的死项)
    if(backlight_available())
        v.insert(v.begin() + 1, {"backlight", "背光亮度", std::to_string(backlight_display_percent()) + "%", SG_MODE});
    // 竖排专属两项只在竖排时出现,与 ESP32 版一致
    if(editor_vertical()) {
        v.push_back({"vertical_ref_line", "竖排参考线", g_settings.vertical_reference_line() ? "开" : "关", SG_EDITOR});
        if(g_settings.vertical_reference_line())
            v.push_back({"vertical_ref_line_style", "参考线样式", vertical_style_label(), SG_EDITOR});
    }
    return v;
}

static void render_setting_pick();

static void render_settings() {
    clear_root();
    label(g_root, "设置", 8, 8, 1008, 32);
    auto items = settings_items();
    auto rows = setting_rows(items);
    if(g_settings_sel >= (int)rows.size()) g_settings_sel = (int)rows.size() - 1;
    if(g_settings_sel < 0) g_settings_sel = 0;
    int visible = 8;
    if(g_settings_sel < g_settings_scroll) g_settings_scroll = g_settings_sel;
    if(g_settings_sel >= g_settings_scroll + visible) g_settings_scroll = g_settings_sel - visible + 1;
    if(g_settings_scroll < 0) g_settings_scroll = 0;
    if(g_settings_scroll > (int)rows.size() - visible)
        g_settings_scroll = (int)rows.size() > visible ? (int)rows.size() - visible : 0;
    for(int i = 0; i < visible && g_settings_scroll + i < (int)rows.size(); ++i) {
        int idx = g_settings_scroll + i;
        const SetRow &row = rows[idx];
        lv_obj_t *r = box(g_root, 8, 54 + i * 64, 1008, 56, idx == g_settings_sel);
        std::string text = row.header
                               ? std::string(g_setting_group_open[row.group] ? "▼ " : "+ ") +
                                     setting_group_label(row.group)
                               : items[row.item].label + ": " + items[row.item].value;
        lv_obj_t *l = label(r, text, 6, 10, 988, 34);
        if(idx == g_settings_sel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
    }
    draw_status_bar("设置  " + std::to_string(g_settings_sel + 1) + "/" + std::to_string((int)rows.size()) +
                    "   Enter 展开/选择");
    if(g_setting_pick_active) render_setting_pick();
    if(g_setting_confirm_reset) draw_confirm_overlay("清除配对信息？", "Enter清除");
}

static void render_setting_pick() {
    int total = (int)g_setting_pick_opts.size();
    if(total == 0) return;
    const int maxVis = 8;
    int vis = total > maxVis ? maxVis : total;
    const int boxW = 640;
    int boxH = vis * 44 + 56;
    lv_obj_t *p = box_raw(g_root, (screen_w() - boxW) / 2, (chrome_bottom() - boxH) / 2, boxW, boxH, false);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_t *t = label(p, g_setting_pick_label, 6, 8, boxW - 12, 30);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    int scroll = 0;
    if(total > maxVis) {
        scroll = g_setting_pick_sel - maxVis / 2;
        if(scroll < 0) scroll = 0;
        if(scroll + maxVis > total) scroll = total - maxVis;
    }
    for(int i = 0; i < vis; ++i) {
        int oi = scroll + i;
        bool sel = oi == g_setting_pick_sel;
        lv_obj_t *r = box(p, 10, 46 + i * 44, boxW - 20, 40, sel);
        lv_obj_t *l = label(r, g_setting_pick_opts[oi].second, 8, 5, boxW - 36, 30);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        if(sel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
    }
    lv_obj_move_foreground(p);
}

static void render_setting_text() {
    clear_root();
    label(g_root, g_setting_title, 8, 8, 1008, 32);
    g_setting_text = lv_textarea_create(g_root);
    lv_obj_set_pos(g_setting_text, 8, 72);
    bool multiline = g_setting_key == "polish_prompt" || g_setting_key == "personal_exp" || g_setting_key == "personal_hob";
    lv_obj_set_size(g_setting_text, 1008, multiline ? 300 : 58);
    base_style(g_setting_text);
    lv_textarea_set_one_line(g_setting_text, !multiline);
    lv_textarea_set_cursor_click_pos(g_setting_text, true);
    std::string value = g_setting_key == "journal_dir" ? g_settings.journal_dir()
                        : g_setting_key == "max_text_kb" ? std::to_string(g_settings.max_text_kb())
                                                         : g_settings.get(g_setting_key, "");
    lv_textarea_set_text(g_setting_text, value.c_str());
    lv_obj_add_state(g_setting_text, LV_STATE_FOCUSED);
    lv_group_focus_obj(g_setting_text);
    create_ime_bar();
    update_ime_bar();
    std::string hint = g_setting_key == "journal_dir" ? "输入完整路径。保存位置会立即用于新的日记列表、保存和历史版本。"
                       : g_setting_key == "max_text_kb" ? "单位 KB（0 表示不限制）。超过上限的文件无法在编辑器中打开。"
                                                         : "输入内容后按 Enter/Ctrl+S 保存，Esc 取消。";
    label(g_root, hint, 8, multiline ? 392 : 156, 1008, 34);
    draw_status_bar("Enter/Ctrl+S保存  Esc取消");
}

static void render_wifi() {
    clear_root();
    const bool powered = g_wifi.powered();
    const WifiStatus st = powered ? g_wifi_status_cache : WifiStatus{};
    std::string title = "WiFi管理  ";
    if(!powered) title += "已关闭";
    else
        title += std::string(g_wifi_saved_mode ? "已保存" : "扫描") + "  " +
                 (st.connected ? ("已连接 " + st.ssid + " " + st.ip) : st.state);
    if(!g_wifi_task_hint.empty()) title += "  " + g_wifi_task_hint;
    label(g_root, title, 8, 8, 1008, 32);
    lv_obj_t *scan_tab = box(g_root, 8, 44, 170, 34, !g_wifi_saved_mode);
    lv_obj_t *scan_txt = label(scan_tab, "扫描网络", 0, 4, 162, 24);
    lv_obj_set_style_text_align(scan_txt, LV_TEXT_ALIGN_CENTER, 0);
    if(!g_wifi_saved_mode) lv_obj_set_style_text_color(scan_txt, g_theme.bg, 0);
    lv_obj_t *saved_tab = box(g_root, 186, 44, 170, 34, g_wifi_saved_mode);
    lv_obj_t *saved_txt = label(saved_tab, "已保存", 0, 4, 162, 24);
    lv_obj_set_style_text_align(saved_txt, LV_TEXT_ALIGN_CENTER, 0);
    if(g_wifi_saved_mode) lv_obj_set_style_text_color(saved_txt, g_theme.bg, 0);

    if(g_wifi_saved_mode) {
        if(g_wifi_saved_sel >= (int)g_wifi_saved_entries.size()) g_wifi_saved_sel = (int)g_wifi_saved_entries.size() - 1;
        if(g_wifi_saved_sel < 0) g_wifi_saved_sel = 0;
        int start = std::max(0, g_wifi_saved_sel - 6);
        for(int i = 0; i < 7 && start + i < (int)g_wifi_saved_entries.size(); ++i) {
            int idx = start + i;
            const auto &n = g_wifi_saved_entries[idx];
            lv_obj_t *r = box(g_root, 8, 88 + i * 50, 1008, 46, idx == g_wifi_saved_sel);
            lv_obj_t *l = label(r, n.id + "  " + n.ssid + "  " + n.flags, 6, 7, 988, 30);
            if(idx == g_wifi_saved_sel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
        }
        if(g_wifi_saved_entries.empty()) {
            std::string tip = g_wifi_task_busy.load() ? (g_wifi_task_hint.empty() ? std::string("请稍候...") : g_wifi_task_hint)
                                                      : (powered ? std::string("暂无已保存网络") : std::string("WiFi 电源已关闭"));
            lv_obj_t *m = label_raw(g_root, tip, 0, 220, screen_w(), 40);
            lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_CENTER, 0);
        }
    } else {
        if(g_wifi_sel >= (int)g_wifi_entries.size()) g_wifi_sel = (int)g_wifi_entries.size() - 1;
        if(g_wifi_sel < 0) g_wifi_sel = 0;
        int start = std::max(0, g_wifi_sel - 6);
        for(int i = 0; i < 7 && start + i < (int)g_wifi_entries.size(); ++i) {
            int idx = start + i;
            const auto &n = g_wifi_entries[idx];
            lv_obj_t *r = box(g_root, 8, 88 + i * 50, 1008, 46, idx == g_wifi_sel);
            lv_obj_t *l = label(r, n.ssid + "  " + n.signal + "dBm  " + n.flags, 6, 7, 988, 30);
            if(idx == g_wifi_sel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
        }
        if(g_wifi_entries.empty()) {
            std::string tip = g_wifi_task_busy.load() ? (g_wifi_task_hint.empty() ? std::string("请稍候...") : g_wifi_task_hint)
                                                      : (powered ? std::string("暂无网络，按 r 刷新") : std::string("WiFi 电源已关闭"));
            lv_obj_t *m = label_raw(g_root, tip, 0, 220, screen_w(), 40);
            lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_CENTER, 0);
        }
    }
    g_wifi_password = lv_textarea_create(g_root);
    lv_obj_set_pos(g_wifi_password, 8, 452);
    lv_obj_set_size(g_wifi_password, 1008, 54);
    base_style(g_wifi_password);
    lv_textarea_set_one_line(g_wifi_password, true);
    lv_textarea_set_password_mode(g_wifi_password, true);
    lv_textarea_set_placeholder_text(g_wifi_password,
                                     !powered ? "WiFi 电源已关闭: 返回设置,打开 WiFi开关"
                                     : g_wifi_saved_mode
                                         ? "已保存网络: Enter选择 d删除 r刷新 x断开 c重连"
                                         : "扫描网络: 输入密码 Enter连接 Tab切换 r刷新");
    draw_status_bar(st.connected ? ("WiFi  " + st.ssid) : "WiFi");
}

static std::string dict_trim(const std::string &s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if(start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

static const char *dict_kind_label(int kind) {
    if(kind == IME::FIXED_DICT) return "固定词库";
    if(kind == IME::PREDICT_DICT) return "联想词库";
    return "动态词库";
}

static int dict_kind_limit(int kind) {
    if(kind == IME::DYNAMIC_DICT) return 5000;
    if(kind == IME::PREDICT_DICT) return 2000;
    return 1000;
}

static void dict_reload() {
    IME &ime = IME::getInstance();
    ime.ensureUserDictLoaded();
    g_dict_entries = ime.userDictEntries((IME::UserDictKind)g_dict_kind);
    std::string q = dict_trim(g_dict_query);
    g_dict_filtered.clear();
    for(int i = 0; i < (int)g_dict_entries.size(); ++i) {
        if(q.empty() || g_dict_entries[i].code.find(q) != std::string::npos ||
           g_dict_entries[i].word.find(q) != std::string::npos)
            g_dict_filtered.push_back(i);
    }
    if(g_dict_sel >= (int)g_dict_filtered.size()) g_dict_sel = (int)g_dict_filtered.size() - 1;
    if(g_dict_sel < 0) g_dict_sel = 0;
}

static void render_dict() {
    clear_root();
    if(g_dict_mode == DictMode::Choose) {
        label(g_root, "词库管理", 8, 8, 1008, 32);
        lv_obj_t *r0 = box(g_root, 8, 72, 1008, 56, g_dict_sel == 0);
        lv_obj_t *l0 = label(r0, "固定词库", 6, 10, 988, 34);
        if(g_dict_sel == 0) lv_obj_set_style_text_color(l0, g_theme.bg, 0);
        lv_obj_t *r1 = box(g_root, 8, 136, 1008, 56, g_dict_sel == 1);
        lv_obj_t *l1 = label(r1, "动态词库", 6, 10, 988, 34);
        if(g_dict_sel == 1) lv_obj_set_style_text_color(l1, g_theme.bg, 0);
        lv_obj_t *r2 = box(g_root, 8, 200, 1008, 56, g_dict_sel == 2);
        lv_obj_t *l2 = label(r2, "联想词库", 6, 10, 988, 34);
        if(g_dict_sel == 2) lv_obj_set_style_text_color(l2, g_theme.bg, 0);
        label(g_root, "固定词库长期保留；动态词库由输入法自动积累，超限后淘汰旧词；联想词库记录上文与联想词。",
              8, 284, 1008, 68);
        draw_status_bar("↑↓选择  Enter进入  Esc返回");
        return;
    }

    if(g_dict_mode == DictMode::Add) {
        label(g_root, std::string("添加") + dict_kind_label(g_dict_kind), 8, 8, 1008, 32);
        g_dict_text = lv_textarea_create(g_root);
        lv_obj_set_pos(g_dict_text, 8, 72);
        lv_obj_set_size(g_dict_text, 1008, 58);
        base_style(g_dict_text);
        lv_textarea_set_one_line(g_dict_text, true);
        lv_textarea_set_cursor_click_pos(g_dict_text, true);
        lv_obj_add_state(g_dict_text, LV_STATE_FOCUSED);
        lv_group_focus_obj(g_dict_text);
        create_ime_bar();
        update_ime_bar();
        label(g_root, g_dict_kind == IME::PREDICT_DICT ? "格式: 上文 空格 联想词，例如 输入法 设置"
                                                       : "格式: 编码 空格 候选词，例如 aaa 好",
              8, 156, 1008, 34);
        draw_status_bar("Enter确定  Esc取消");
        return;
    }

    if(g_dict_mode == DictMode::Search) {
        label(g_root, "检索词条", 8, 8, 1008, 32);
        g_dict_text = lv_textarea_create(g_root);
        lv_obj_set_pos(g_dict_text, 8, 72);
        lv_obj_set_size(g_dict_text, 1008, 58);
        base_style(g_dict_text);
        lv_textarea_set_one_line(g_dict_text, true);
        lv_textarea_set_cursor_click_pos(g_dict_text, true);
        lv_textarea_set_text(g_dict_text, g_dict_query.c_str());
        lv_obj_add_state(g_dict_text, LV_STATE_FOCUSED);
        lv_group_focus_obj(g_dict_text);
        create_ime_bar();
        update_ime_bar();
        label(g_root, "输入编码或候选词，Enter 应用过滤；清空后显示全部。", 8, 156, 1008, 34);
        draw_status_bar("Enter搜索  Esc取消");
        return;
    }

    std::string title = std::string(dict_kind_label(g_dict_kind)) + " " + std::to_string(g_dict_entries.size()) + "/" +
                        std::to_string(dict_kind_limit(g_dict_kind));
    if(!g_dict_query.empty()) title += "  检索: " + g_dict_query;
    label(g_root, title, 8, 8, 1008, 32);
    label(g_root, g_dict_kind == IME::PREDICT_DICT ? "上文" : "编码", 18, 44, 180, 28);
    label(g_root, g_dict_kind == IME::PREDICT_DICT ? "联想词" : "候选词", 232, 44, 620, 28);
    label(g_root, "频次", 872, 44, 120, 28);

    int visible = 9;
    if(g_dict_sel < g_dict_scroll) g_dict_scroll = g_dict_sel;
    if(g_dict_sel >= g_dict_scroll + visible) g_dict_scroll = g_dict_sel - visible + 1;
    if(g_dict_scroll < 0) g_dict_scroll = 0;
    if(g_dict_filtered.empty()) {
        lv_obj_t *empty = label_raw(g_root, g_dict_entries.empty() ? "暂无词条。按 a 添加。" : "无匹配词条。",
                                0, screen_h() / 2 - 20, screen_w(), 40);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
    }
    for(int i = 0; i < visible && g_dict_scroll + i < (int)g_dict_filtered.size(); ++i) {
        int view = g_dict_scroll + i;
        int idx = g_dict_filtered[view];
        const IME::UserEntryView &e = g_dict_entries[idx];
        bool selected = view == g_dict_sel;
        lv_obj_t *r = box(g_root, 8, 78 + i * 50, 1008, 46, selected);
        lv_obj_t *lc = label(r, (g_dict_selected.count(idx) ? "* " : "  ") + e.code, 6, 7, 208, 30);
        lv_obj_t *lw = label(r, e.word, 220, 7, 620, 30);
        lv_obj_t *ln = label(r, std::to_string(e.count), 860, 7, 130, 30);
        if(selected) {
            lv_obj_set_style_text_color(lc, g_theme.bg, 0);
            lv_obj_set_style_text_color(lw, g_theme.bg, 0);
            lv_obj_set_style_text_color(ln, g_theme.bg, 0);
        }
    }
    draw_status_bar("a添加 d删除 /检索 已选" + std::to_string(g_dict_selected.size()) +
                    "  Space多选  Tab切换  q返回");
}

static void render_filemgr() {
    clear_root();
    label(g_root, "文件管理", 8, 8, 1008, 32);
    if(!file_manager_server_running()) {
        lv_obj_t *m = label_raw(g_root, "服务未启动。端口 8080 可能已被占用。", 0, screen_h() / 2 - 20, screen_w(), 40);
        lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_CENTER, 0);
        draw_status_bar("q返回");
        return;
    }
    WifiStatus st = g_wifi.status();
    label(g_root, "目录: " + g_settings.journal_dir(), 8, 72, 1008, 34);
    label(g_root, "WiFi: " + (st.connected ? st.ssid : std::string("未连接")), 8, 116, 1008, 34);
    std::string ip = st.ip.empty() ? std::string("设备IP") : st.ip;
    std::string url = "地址: http://" + ip + ":" + std::to_string(file_manager_server_get_port());
    label(g_root, url, 8, 160, 1008, 34);
    label(g_root, "在手机或电脑浏览器打开上面的地址，即可浏览、上传、下载日记文件。", 8, 220, 1008, 68);
    if(!g_settings.get("file_mgr_token", "").empty())
        label(g_root, "已启用访问密码: 网页需勾选密码并填入相同内容。", 8, 292, 1008, 34);
    draw_status_bar("q返回并停止服务");
}

static void render_inspiration() {
    clear_root();
    inspiration_rebuild();
    if(g_inspiration_mode == InspirationMode::EditContent) {
        std::string title = g_inspiration_edit_idx >= 0 ? "编辑灵感" : "添加灵感";
        label(g_root, title, 8, 8, 1008, 32);
        g_inspiration_text = lv_textarea_create(g_root);
        lv_obj_set_pos(g_inspiration_text, 8, 54);
        lv_obj_set_size(g_inspiration_text, 1008, 476);
        base_style(g_inspiration_text);
        lv_textarea_set_one_line(g_inspiration_text, false);
        lv_textarea_set_cursor_click_pos(g_inspiration_text, true);
        if(g_inspiration_edit_idx >= 0) {
            lv_textarea_set_text(g_inspiration_text, g_inspiration_data["items"][g_inspiration_edit_idx]["content"].asString().c_str());
        }
        lv_obj_add_state(g_inspiration_text, LV_STATE_FOCUSED);
        lv_group_focus_obj(g_inspiration_text);
        create_ime_bar();
        update_ime_bar();
        draw_status_bar("Ctrl+S保存  Esc取消  Enter换行");
        return;
    }

    if(g_inspiration_mode == InspirationMode::EditKeywords || g_inspiration_mode == InspirationMode::Search) {
        bool keyword = g_inspiration_mode == InspirationMode::EditKeywords;
        label(g_root, keyword ? "编辑关键词" : "检索灵感", 8, 8, 1008, 32);
        g_inspiration_text = lv_textarea_create(g_root);
        lv_obj_set_pos(g_inspiration_text, 8, 72);
        lv_obj_set_size(g_inspiration_text, 1008, 58);
        base_style(g_inspiration_text);
        lv_textarea_set_one_line(g_inspiration_text, true);
        lv_textarea_set_cursor_click_pos(g_inspiration_text, true);
        if(keyword && g_inspiration_edit_idx >= 0) {
            lv_textarea_set_text(g_inspiration_text, g_inspiration_data["items"][g_inspiration_edit_idx]["keywords"].asString().c_str());
        } else if(!keyword) {
            lv_textarea_set_text(g_inspiration_text, g_inspiration_query.c_str());
        }
        lv_obj_add_state(g_inspiration_text, LV_STATE_FOCUSED);
        lv_group_focus_obj(g_inspiration_text);
        create_ime_bar();
        update_ime_bar();
        label(g_root, keyword ? "多个关键词可用空格分隔。" : "输入内容或关键词，Enter 应用过滤；清空后显示全部。", 8, 156, 1008, 34);
        draw_status_bar("Enter保存/搜索  Esc取消");
        return;
    }

    label(g_root, "灵感面板", 8, 8, 1008, 32);
    std::string sub = g_inspiration_query.empty() ? "全部" : ("检索: " + g_inspiration_query);
    label(g_root, sub, 8, 40, 1008, 28);
    int visible = 9;
    if(g_inspiration_sel < g_inspiration_scroll) g_inspiration_scroll = g_inspiration_sel;
    if(g_inspiration_sel >= g_inspiration_scroll + visible) g_inspiration_scroll = g_inspiration_sel - visible + 1;
    if(g_inspiration_scroll < 0) g_inspiration_scroll = 0;
    auto &items = g_inspiration_data["items"];
    if(g_inspiration_filtered.empty()) {
        lv_obj_t *empty = label_raw(g_root, "暂无灵感。按 a 添加，/ 检索。", 0, screen_h() / 2 - 20, screen_w(), 40);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
    }
    for(int i = 0; i < visible && g_inspiration_scroll + i < (int)g_inspiration_filtered.size(); ++i) {
        int display_idx = g_inspiration_scroll + i;
        int item_idx = g_inspiration_filtered[display_idx];
        auto &item = items[item_idx];
        std::string content = utf8_preview(item["content"].asString(), 48);
        if(content.empty()) content = "(空内容)";
        std::string kw = item["keywords"].asString();
        std::string row = content;
        if(!kw.empty()) row += "  [" + kw + "]";
        lv_obj_t *r = box(g_root, 8, 78 + i * 50, 1008, 46, display_idx == g_inspiration_sel);
        lv_obj_t *l = label(r, row, 6, 7, 988, 30);
        if(display_idx == g_inspiration_sel) lv_obj_set_style_text_color(l, g_theme.bg, 0);
    }
    draw_status_bar("灵感  a添加 Enter编辑 k关键词 /检索 c复制 d删除 q返回");
}

static void render_sync() {
    clear_root();
    label(g_root, "WebDAV 同步", 8, 8, 1008, 34);
    label(g_root, "远端: " + webdav_remote_base() + "/", 8, 62, 1008, 34);
    label(g_root, "本地: " + g_settings.journal_dir(), 8, 106, 1008, 34);
    std::string msg = g_sync_message.empty() ? "按 Enter 开始同步。请先在设置中配置 WebDAV URL、用户和密码。" : g_sync_message;
    lv_obj_t *m = label(g_root, msg, 8, 180, 1008, 160);
    lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_CENTER, 0);
    draw_status_bar(g_sync_done ? "同步完成" : "WebDAV");
}

// ── 使用说明 ────────────────────────────────────────────────────────
// 照 pjournal-esp32 的 README 整理成本版实际按键。左侧章节、右侧条目，
// 全部颜色取自当前主题(g_theme)，换主题重绘即可生效；↑↓ 滚动，←→ 翻章。
enum : uint8_t { kHelpBlank, kHelpSection, kHelpKey, kHelpBody, kHelpNote };

struct HelpLine {
    uint8_t kind;
    const char *key;
    const char *text;
};

struct HelpChapter {
    const char *title;
    const HelpLine *lines;
    int count;
};

static const HelpLine k_help_keymap[] = {
    {kHelpBody, nullptr,
     "这台机器的键盘是日文配列，部分按键在控制台键表里做了自定义映射。下面按按键"
     "本来的日文名称，列出它在这台机器上的作用。"},
    {kHelpSection, nullptr, "自定义映射"},
    {kHelpKey, "menu", "打开快捷菜单；编辑区有选区时打开编辑菜单（等同于单击 Menu）"},
    {kHelpKey, "無変換", "Home：光标到行首，列表跳到第一项，输入法组字时上一页候选"},
    {kHelpKey, "変換", "End：光标到行尾，列表跳到最后一项，输入法组字时下一页候选"},
    {kHelpKey, "ひらがな", "PageDown：向下翻一页（ひらがな／カタカナ键，位于 変換 右侧）"},
    {kHelpKey, "半角/全角", "F11：终端中作为 tmux 的 prefix 键；其它界面打开 WiFi 电源开关；长按 1.5 秒切换 USB 键盘模式"},
    {kHelpSection, nullptr, "PageUp"},
    {kHelpKey, "Ctrl+PageDown", "PageUp：向上翻一页"},
    {kHelpNote, nullptr,
     "menu 键在系统里仍然是左 Win，所以快捷菜单的「单击 Menu」就是按 menu。"},
    {kHelpNote, nullptr,
     "PageUp 改由 Ctrl+PageDown 触发，避免翻页和快捷菜单同时发生。"},
    {kHelpSection, nullptr, "电源与休眠"},
    {kHelpKey, "电源键", "正常关机"},
    {kHelpKey, "合盖", "进入 warp 休眠"},
};

static const HelpLine k_help_start[] = {
    {kHelpBody, nullptr,
     "pjournal-lvgl 是运行在 Linux 帧缓冲上的个人日记工具：写作、任务管理、大纲、灵感、"
     "AI 对话与终端都在这一个键盘界面里完成。"},
    {kHelpBody, nullptr, "数据全部保存在本地；WebDAV 同步和 AI 功能需要联网，并在设置里填好账号。"},
    {kHelpSection, nullptr, "快速开始"},
    {kHelpKey, "Ctrl+?/?", "随时打开本说明"},
    {kHelpKey, "Ctrl+Q", "退出程序，会先弹出确认框"},
    {kHelpKey, "Alt+I", "打开灵感面板"},
    {kHelpKey, "Alt+V", "剪贴板历史，保留最近 20 条"},
    {kHelpNote, nullptr, "界面文字为中文；所有文本与文件均按 UTF-8 处理。"},
    {kHelpNote, nullptr, "字体优先从 ~/.fonts 加载 TTF/OTF，可在设置里更换正文字体。"},
    {kHelpSection, nullptr, "保存与恢复"},
    {kHelpBody, nullptr, "日记按日期保存在设置里的「保存位置」，一天一篇，文件名由日期生成。"},
    {kHelpKey, "Ctrl+S", "立即保存当前内容"},
    {kHelpBody, nullptr,
     "开启「自动保存」后，停止输入一段时间会自动落盘；「恢复草稿」会在异常退出后"
     "下次进入时提示恢复。"},
    {kHelpSection, nullptr, "三种工作模式"},
    {kHelpBody, nullptr,
     "设置→工作模式：个人日记（默认）、快捷编辑（F1-F10 编辑十个固定文件）、"
     "文件编辑（直接打开任意文件）。"},
};

static const HelpLine k_help_main[] = {
    {kHelpBody, nullptr, "首页上方是日历，下方是一排功能入口，最底部是状态栏。"},
    {kHelpBody, nullptr, "写过日记的日期显示 ✓，已经过去但没有记录的日期显示圆点。"},
    {kHelpSection, nullptr, "导航"},
    {kHelpKey, "← → / h l", "左右移动选中项"},
    {kHelpKey, "↑ ↓ / j k", "同样可以移动，到两端就停住"},
    {kHelpKey, "Enter", "打开选中的功能"},
    {kHelpKey, "Home / End", "跳到第一项 / 最后一项"},
    {kHelpSection, nullptr, "功能入口"},
    {kHelpKey, "p", "提示写作：随机写作提示 + 编辑器"},
    {kHelpKey, "f", "自由写作：空白编辑器"},
    {kHelpKey, "m", "模板日记：按设置里的模板新建"},
    {kHelpKey, "v", "查看过往日记"},
    {kHelpKey, "w", "同步到 WebDAV"},
    {kHelpKey, "t", "写作计划（GTD）"},
    {kHelpKey, "o", "大纲写作"},
    {kHelpKey, "a", "ai对话：全屏对话"},
    {kHelpKey, "n", "浮墨笔记"},
    {kHelpKey, "d", "词典"},
    {kHelpKey, "c", "终端"},
    {kHelpKey, "s", "设置"},
    {kHelpSection, nullptr, "状态栏"},
    {kHelpBody, nullptr, "底部显示连续天数、总篇数、今日篇数；右侧是时间、电池与输入法状态。"},
    {kHelpNote, nullptr, "周视图 / 月视图在设置→主页视图切换。"},
};

static const HelpLine k_help_editor[] = {
    {kHelpBody, nullptr,
     "编辑器支持 Markdown 实时渲染、标题折叠、查找替换、撤销重做、版本历史、"
     "AI 润色与剪贴板。"},
    {kHelpSection, nullptr, "输入与光标"},
    {kHelpKey, "方向键", "移动光标"},
    {kHelpKey, "Shift+方向键", "选择文本（没在组字时）"},
    {kHelpKey, "Home / End", "行首 / 行尾"},
    {kHelpKey, "PgUp / PgDn", "上下翻页"},
    {kHelpKey, "Ctrl+Space", "开关输入法"},
    {kHelpSection, nullptr, "编辑操作"},
    {kHelpKey, "Ctrl+S", "保存"},
    {kHelpKey, "Ctrl+A", "全选"},
    {kHelpKey, "Ctrl+C/X/V", "复制 / 剪切 / 粘贴"},
    {kHelpKey, "Ctrl+B/I/U/H", "选中文字加粗 / 斜体 / 下划线 / 高亮"},
    {kHelpKey, "Ctrl+@/^", "选中文字代码化 / 加删除线"},
    {kHelpKey, "Ctrl+Z", "撤销"},
    {kHelpKey, "Ctrl+R/Shift+Z", "重做"},
    {kHelpKey, "Alt+V", "剪贴板历史"},
    {kHelpKey, "Ctrl+/", "查找 / 替换"},
    {kHelpKey, "Ctrl+Y", "版本历史（日记模式下）"},
    {kHelpKey, "Ctrl+E", "文件面板（文件编辑时）"},
    {kHelpSection, nullptr, "Markdown"},
    {kHelpKey, "Ctrl+M", "即时开关 Markdown 渲染"},
    {kHelpKey, "Alt+Z", "折叠 / 展开当前标题（渲染开启时）"},
    {kHelpKey, "Ctrl+1-6", "把光标所在行设为 1-6 级标题"},
    {kHelpKey, "Ctrl+T", "下一行插入任务列表"},
    {kHelpKey, "Ctrl+-", "下一行插入无序列表"},
    {kHelpKey, "Ctrl+0", "插入有序列表"},
    {kHelpKey, "Ctrl+L", "把选区文字转为链接，光标移至括号内"},
    {kHelpKey, "Alt+O", "大纲目录（TOC）"},
    {kHelpBody, nullptr,
     "支持标题、列表、任务、引用、分隔线、代码、粗斜体、删除线、高亮与链接；"
     "所有标记都按同宽替换，光标和选区保持对齐。"},
    {kHelpBody, nullptr,
     "列表行回车自动续行：无序列表接同样的圆点，有序列表序号递增；空列表项回车结束列表。"},
    {kHelpSection, nullptr, "查找与替换"},
    {kHelpKey, "Enter/Ctrl+Enter", "下一处 / 上一处"},
    {kHelpKey, "Tab", "切换查找与替换输入框"},
    {kHelpKey, "Ctrl+R", "替换当前匹配"},
    {kHelpKey, "Ctrl+A", "全部替换"},
    {kHelpKey, "Esc", "关闭面板"},
    {kHelpSection, nullptr, "编辑模式与文字方向"},
    {kHelpBody, nullptr,
     "设置→编辑模式：正常 / 打字机（光标行固定在屏幕中央）/ 聚焦（暗化非当前行）/ 打字机聚焦。"},
    {kHelpBody, nullptr, "设置→文字方向：横排 / 竖排。竖排可另开参考线，样式分实线、虚线、点线。"},
    {kHelpSection, nullptr, "智能功能"},
    {kHelpKey, "Ctrl+P", "生成写作提示（日记模式）"},
    {kHelpKey, "Ctrl+O", "AI 润色；有选区时只润色选区"},
    {kHelpKey, "Alt+C", "ai对话，带上当前选区或正文"},
    {kHelpKey, "Alt+D", "浮窗查词典，Esc 返回"},
    {kHelpKey, "Ctrl+F", "发送到 Flomo"},
    {kHelpKey, "Alt+W", "模板日记获取天气，填入 {{weather}}"},
    {kHelpKey, "单击Menu", "打开快捷菜单；有选区时打开编辑菜单"},
};

static const HelpLine k_help_ime[] = {
    {kHelpBody, nullptr,
     "支持内置拼音与直连 rime（雾凇拼音）两种后端，在设置→输入法切换。直连 rime 的"
     "方案、模糊音等由设备上的 rime 配置决定。"},
    {kHelpSection, nullptr, "开关与切换"},
    {kHelpKey, "Ctrl+Space", "开关输入法"},
    {kHelpKey, "Ctrl+Shift", "切换 rime 方案（直连 rime 时）"},
    {kHelpKey, "单按左 Shift", "临时英文模式"},
    {kHelpKey, "Shift+Space", "全角 / 半角切换"},
    {kHelpKey, "Ctrl+Shift+F", "简繁切换"},
    {kHelpSection, nullptr, "候选操作"},
    {kHelpKey, "1-9", "直接选择对应候选"},
    {kHelpKey, "空格", "上屏首选"},
    {kHelpKey, "方向键 / - =", "上 / 下翻页（rime 由方案绑定 - 与 =）"},
    {kHelpKey, "Home / End", "竖排组字时上一页 / 下一页"},
    {kHelpKey, "Ctrl+D", "删除模式：下次上屏的候选从用户词库删掉"},
    {kHelpBody, nullptr,
     "字母选字按键可设为关闭、Tab、左 Ctrl、左 Win、左 Alt、右 Alt、右 Win 或右 Ctrl。"},
    {kHelpSection, nullptr, "竖排候选条"},
    {kHelpBody, nullptr,
     "竖排时候选条贴着光标所在列竖着排；框顶固定不跳，高度按这一页真实的候选数收缩，"
     "不会再为空格候选白画整页。"},
    {kHelpKey, "参考线", "设置→竖排参考线，样式可选实线、虚线、点线"},
    {kHelpSection, nullptr, "设置项"},
    {kHelpBody, nullptr,
     "拼音模糊音、联想候选、整句候选、正文词优先、候选高亮和输入法字号都在设置里调整。"},
};

static const HelpLine k_help_browse[] = {
    {kHelpBody, nullptr, "主界面按 v 打开过往日记，列表按日期倒序，可以过滤和全文检索。"},
    {kHelpSection, nullptr, "日记列表"},
    {kHelpKey, "↑ ↓ / j k", "选择条目"},
    {kHelpKey, "Enter", "查看"},
    {kHelpKey, "e", "编辑"},
    {kHelpKey, "h", "版本历史"},
    {kHelpKey, "d", "删除（需确认）"},
    {kHelpKey, "t", "日历日期筛选"},
    {kHelpKey, "/", "搜索：标题与首行实时过滤，Enter 做全文扫描"},
    {kHelpKey, "Ctrl+F", "发送到 Flomo"},
    {kHelpKey, "Esc / q", "返回"},
    {kHelpSection, nullptr, "查看正文"},
    {kHelpKey, "↑ ↓ / j k", "滚动一行"},
    {kHelpKey, "PgUp / PgDn", "翻页"},
    {kHelpKey, "e", "编辑当前篇"},
    {kHelpKey, "h", "版本历史"},
    {kHelpKey, "q / Esc", "返回"},
    {kHelpSection, nullptr, "版本历史"},
    {kHelpKey, "↑ ↓ / j k", "选择版本"},
    {kHelpKey, "Enter", "预览"},
    {kHelpKey, "r", "恢复此版本（需确认）"},
    {kHelpKey, "d", "删除此版本（需确认）"},
    {kHelpKey, "q / Esc", "返回"},
    {kHelpNote, nullptr, "版本历史需要在设置里开启「历史版本」。"},
};

static const HelpLine k_help_gtd[] = {
    {kHelpBody, nullptr, "分层任务管理：任务归属项目，可带优先级、状态、截止日期、情境与标签。"},
    {kHelpSection, nullptr, "视图"},
    {kHelpKey, "1-5 / ← →", "切换视图"},
    {kHelpSection, nullptr, "列表"},
    {kHelpKey, "↑ ↓", "上下移动"},
    {kHelpKey, "j / k", "上移 / 下移任务"},
    {kHelpKey, "h / l", "提升 / 降低层级"},
    {kHelpKey, "z / Z", "折叠 / 全部折叠展开"},
    {kHelpKey, "a / i", "添加任务 / 子任务"},
    {kHelpKey, "r", "重命名"},
    {kHelpKey, "Enter", "打开详情"},
    {kHelpKey, "空格", "切换完成状态"},
    {kHelpKey, "Shift+↑↓", "多选"},
    {kHelpKey, "d", "删除（多选时批量）"},
    {kHelpKey, "/", "筛选"},
    {kHelpKey, "c / t", "情境 / 标签管理"},
    {kHelpKey, "s", "摘要"},
    {kHelpKey, "A", "归档管理"},
    {kHelpKey, "n", "新建项目"},
    {kHelpKey, "?", "帮助"},
    {kHelpSection, nullptr, "详情"},
    {kHelpKey, "↑ ↓", "选择字段"},
    {kHelpKey, "Enter", "编辑字段"},
    {kHelpKey, "空格", "切换状态 / 优先级"},
    {kHelpKey, "s", "摘要"},
    {kHelpKey, "Ctrl+Enter", "保存备注（编辑备注时）"},
    {kHelpKey, "Esc", "返回"},
    {kHelpSection, nullptr, "通用"},
    {kHelpKey, "Esc / q", "返回 / 取消"},
};

static const HelpLine k_help_outline[] = {
    {kHelpBody, nullptr,
     "以项目为单位组织标题树，可折叠、调整层级、加书签与标签，节点还能关联到文件。"},
    {kHelpSection, nullptr, "项目列表"},
    {kHelpKey, "↑ ↓", "选择项目"},
    {kHelpKey, "Enter", "打开项目"},
    {kHelpKey, "n", "新建项目"},
    {kHelpKey, "d", "删除项目"},
    {kHelpKey, "Esc", "返回主界面"},
    {kHelpSection, nullptr, "大纲列表"},
    {kHelpKey, "↑ ↓", "选择标题"},
    {kHelpKey, "a / i", "添加同级 / 子标题"},
    {kHelpKey, "r", "重命名"},
    {kHelpKey, "Enter", "详情面板"},
    {kHelpKey, "f", "关联文件并编辑"},
    {kHelpKey, "s", "摘要"},
    {kHelpKey, "d", "删除"},
    {kHelpKey, "c", "清除文件关联"},
    {kHelpKey, "Tab", "切换项目"},
    {kHelpKey, "/", "筛选标题"},
    {kHelpKey, "t / b", "标签 / 书签管理"},
    {kHelpKey, "m", "加 / 去书签"},
    {kHelpKey, "z / Z", "折叠 / 全部折叠"},
    {kHelpKey, "j / k", "上 / 下移动"},
    {kHelpKey, "h / l", "提升 / 降低层级"},
    {kHelpKey, "Ctrl+E", "导出 Markdown"},
    {kHelpSection, nullptr, "详情面板"},
    {kHelpKey, "↑ ↓", "选择字段"},
    {kHelpKey, "Enter", "编辑字段"},
    {kHelpKey, "s / f", "摘要 / 关联文件"},
    {kHelpKey, "Esc", "返回"},
};

static const HelpLine k_help_inspiration[] = {
    {kHelpSection, nullptr, "灵感面板"},
    {kHelpKey, "Alt+I", "打开 / 关闭灵感面板"},
    {kHelpKey, "a", "添加"},
    {kHelpKey, "Enter", "编辑"},
    {kHelpKey, "k", "关键词"},
    {kHelpKey, "/", "检索"},
    {kHelpKey, "c", "复制到剪贴板"},
    {kHelpKey, "d", "删除"},
    {kHelpKey, "q / Esc", "返回"},
    {kHelpBody, nullptr, "灵感保存在本地，可随时检索，或复制到编辑器和剪贴板历史。"},
    {kHelpSection, nullptr, "模板日记"},
    {kHelpBody, nullptr,
     "在设置→模板日记选择模板。模板放在 ~/Templates，进入时展开 {{date}}、{{weekday}} "
     "等占位符。"},
    {kHelpKey, "m", "主界面打开模板日记"},
    {kHelpKey, "Alt+W", "获取当前天气（模板含 {{weather}} 时）"},
    {kHelpNote, nullptr, "天气地区在设置里填写；离线时取不到天气，正文不受影响。"},
};

static const HelpLine k_help_ai[] = {
    {kHelpBody, nullptr,
     "通过 DeepSeek 提供写作提示、润色和问答，需要在设置里填写 Deepseek Key。"},
    {kHelpSection, nullptr, "打开方式"},
    {kHelpKey, "a", "主界面全屏聊天"},
    {kHelpKey, "Alt+C", "编辑器内 ai对话 浮窗，带入当前选区或正文"},
    {kHelpKey, "Alt+D", "编辑器中浮窗查词典，Esc 返回"},
    {kHelpKey, "Ctrl+P", "按个人设置生成写作提示"},
    {kHelpKey, "Ctrl+O", "润色全文或选区"},
    {kHelpSection, nullptr, "聊天"},
    {kHelpKey, "Enter", "发送"},
    {kHelpKey, "PgUp / PgDn", "滚动对话"},
    {kHelpKey, "Ctrl+J", "新建会话"},
    {kHelpKey, "Ctrl+H", "显示 / 隐藏会话列表"},
    {kHelpKey, "↑ ↓ + Enter", "会话列表中选择并打开"},
    {kHelpKey, "d / n", "会话列表中删除 / 新建"},
    {kHelpKey, "Tab", "切换列表与输入焦点"},
    {kHelpKey, "Ctrl+L", "清空当前会话"},
    {kHelpKey, "Esc", "关闭"},
    {kHelpBody, nullptr, "回答按 Markdown 渲染，问题与回答用不同的主题色区分；会话保存在内存里。"},
    {kHelpSection, nullptr, "润色浮窗"},
    {kHelpKey, "Enter", "应用润色结果"},
    {kHelpKey, "R", "修改指令后重新润色"},
    {kHelpKey, "Esc", "取消"},
};

static const HelpLine k_help_flomo[] = {
    {kHelpSection, nullptr, "浮墨笔记"},
    {kHelpKey, "n", "主界面打开浮墨"},
    {kHelpBody, nullptr, "登录后可浏览、搜索、编辑、加标签与回顾；Ctrl+F 在编辑器里发送当前内容。"},
    {kHelpKey, "↑ ↓ / j k", "上下移动"},
    {kHelpKey, "PgUp / PgDn", "翻页"},
    {kHelpKey, "Enter", "打开 / 确定"},
    {kHelpKey, "n / e / d", "新建 / 编辑 / 删除"},
    {kHelpKey, "p", "置顶 / 取消置顶"},
    {kHelpKey, "/", "搜索"},
    {kHelpKey, "t", "标签列表"},
    {kHelpKey, "y", "今日回顾"},
    {kHelpKey, "r", "同步 / 相关笔记"},
    {kHelpKey, "s", "设置"},
    {kHelpKey, "l / L", "邮箱登录 / Token 登录"},
    {kHelpKey, "h", "浮墨自己的帮助"},
    {kHelpKey, "Ctrl+S", "保存"},
    {kHelpSection, nullptr, "词典"},
    {kHelpKey, "d", "主界面打开词典"},
    {kHelpKey, "Enter", "查词 / 打开选中的词典"},
    {kHelpKey, "↑ ↓ / j k", "上下滚动 / 移动"},
    {kHelpKey, "PgUp PgDn / h l", "上下翻页"},
    {kHelpKey, "+ / -", "词条正文放大 / 缩小字号"},
    {kHelpKey, "F10 / 1 2 3", "切换搜索 / 词典库 / 设置"},
    {kHelpKey, "Tab / Enter", "词条里选链接 / 跳转"},
    {kHelpKey, "Esc", "返回上一层；搜索页再按返回主界面"},
    {kHelpSection, nullptr, "终端"},
    {kHelpKey, "F10", "终端菜单：返回主菜单 / 设置 / 清屏 / 快捷键"},
    {kHelpKey, "Shift+↑↓", "回看输出"},
    {kHelpKey, "PgUp / PgDn", "发给 shell"},
    {kHelpKey, "Esc", "发给 shell"},
    {kHelpBody, nullptr, "终端运行真实 PTY 和 shell，支持 256 色与六像素图形（sixel）。"},
    {kHelpSection, nullptr, "文件管理"},
    {kHelpKey, "Ctrl+E", "文件编辑时打开文件面板"},
    {kHelpKey, "a / d / r", "新建 / 删除 / 改名"},
    {kHelpKey, "Enter", "编辑所选文件"},
    {kHelpBody, nullptr, "设置→文件管理可启动浏览器访问的网页文件管理器，并可设置访问密码。"},
};

static const HelpLine k_help_sync[] = {
    {kHelpSection, nullptr, "WebDAV 同步"},
    {kHelpBody, nullptr, "主界面按 w 打开同步页；先填写 WebDAV URL、用户名、密码和远程目录。"},
    {kHelpKey, "Enter", "开始同步"},
    {kHelpBody, nullptr, "同步会把保存位置下的日记上传到远端目录；冲突以本地为准，操作前先确认内容。"},
    {kHelpSection, nullptr, "设置"},
    {kHelpKey, "↑ ↓", "选择设置项"},
    {kHelpKey, "Enter", "进入 / 切换选项"},
    {kHelpKey, "Esc", "返回"},
    {kHelpBody, nullptr,
     "外观：主题（20 套配色）、界面字号、文字编辑字号、输入法字号、正文字体和粗 / 斜体字体。"},
    {kHelpBody, nullptr,
     "写作：工作模式、主页视图、保存位置、模板日记、天气地区、Markdown 渲染、首行缩进、行距、"
     "历史版本、自动保存、恢复草稿、文字方向、编辑模式。"},
    {kHelpBody, nullptr,
     "账号：WebDAV、Deepseek Key、润色提示词、Flomo 邮箱 / 密码 / Token、个人经历与爱好。"},
    {kHelpBody, nullptr,
     "设备：背光亮度、WiFi 开关与管理、输入法与模糊音、词库管理、文件管理密码、重新加载。"},
    {kHelpSection, nullptr, "主题"},
    {kHelpBody, nullptr,
     "界面和 Markdown 渲染都跟随主题：黑底白字、白底黑字、纸质 Sepia、"
     "Solarized 暗 / 亮、Gruvbox 暗 / 亮、Nord、Dracula、Monokai、One Dark、Dark+、Tokyo Night、"
     "Nightfox、Dayfox、Dawnfox、Duskfox、Nordfox、Terafox、Carbonfox。"},
    {kHelpSection, nullptr, "WiFi"},
    {kHelpKey, "Tab", "扫描网络 / 已保存网络"},
    {kHelpKey, "r", "刷新"},
    {kHelpKey, "Enter", "连接 / 选择"},
    {kHelpKey, "d", "删除已保存网络"},
    {kHelpKey, "x", "断开"},
    {kHelpKey, "c", "重连"},
};

static const HelpLine k_help_shortcuts[] = {
    {kHelpSection, nullptr, "全局"},
    {kHelpKey, "Ctrl+?", "帮助（本页）"},
    {kHelpKey, "Ctrl+Q", "退出程序"},
    {kHelpKey, "Alt+I", "灵感面板"},
    {kHelpKey, "Alt+V", "剪贴板历史"},
    {kHelpKey, "F1-F10", "快捷编辑模式下切换文件"},
    {kHelpKey, "F11", "终端外打开 WiFi 电源快捷开关；长按 1.5 秒切换 USB 键盘模式"},
    {kHelpKey, "Esc / q", "返回上一级"},
    {kHelpSection, nullptr, "编辑器"},
    {kHelpKey, "Ctrl+S", "保存"},
    {kHelpKey, "Ctrl+Z/R", "撤销 / 重做"},
    {kHelpKey, "Ctrl+A/C/X/V", "全选 / 复制 / 剪切 / 粘贴"},
    {kHelpKey, "Ctrl+/", "查找替换"},
    {kHelpKey, "Alt+Z", "折叠 / 展开标题"},
    {kHelpKey, "Ctrl+1-6", "当前行设为 1-6 级标题"},
    {kHelpKey, "Ctrl+T/-/0", "任务列表 / 无序列表 / 有序列表"},
    {kHelpKey, "Ctrl+B/I/U/H", "选中文字加粗 / 斜体 / 下划线 / 高亮"},
    {kHelpKey, "Ctrl+@/^/L", "代码化 / 删除线 / 链接"},
    {kHelpKey, "Ctrl+M", "Markdown 渲染开关"},
    {kHelpKey, "Alt+O", "大纲目录"},
    {kHelpKey, "Ctrl+E", "文件面板"},
    {kHelpKey, "Ctrl+Y", "版本历史"},
    {kHelpKey, "Ctrl+O / Alt+C", "AI 润色 / ai对话"},
    {kHelpKey, "Alt+D", "浮窗查词典"},
    {kHelpKey, "Ctrl+F", "发送到 Flomo"},
    {kHelpKey, "Ctrl+P", "生成写作提示"},
    {kHelpKey, "Alt+W", "获取天气"},
    {kHelpKey, "单击Menu", "快捷菜单（有选区时为编辑菜单）"},
    {kHelpSection, nullptr, "输入法"},
    {kHelpKey, "Ctrl+Space", "开关输入法"},
    {kHelpKey, "Ctrl+Shift", "切换 rime 方案"},
    {kHelpKey, "Shift+Space", "全角 / 半角"},
    {kHelpKey, "Ctrl+Shift+F", "简繁切换"},
    {kHelpKey, "单按左 Shift", "临时英文"},
    {kHelpKey, "1-9 / 空格", "选候选 / 首选上屏"},
    {kHelpKey, "- = / Home End", "翻页"},
    {kHelpKey, "Ctrl+D", "从用户词库删除候选"},
};

#define HELP_CHAPTER(title, arr) {title, arr, (int)(sizeof(arr) / sizeof((arr)[0]))}
static const HelpChapter k_help_chapters[] = {
    HELP_CHAPTER("按键映射", k_help_keymap),
    HELP_CHAPTER("开始使用", k_help_start),
    HELP_CHAPTER("主界面", k_help_main),
    HELP_CHAPTER("编辑器", k_help_editor),
    HELP_CHAPTER("输入法", k_help_ime),
    HELP_CHAPTER("浏览与历史", k_help_browse),
    HELP_CHAPTER("写作计划", k_help_gtd),
    HELP_CHAPTER("大纲写作", k_help_outline),
    HELP_CHAPTER("灵感与模板", k_help_inspiration),
    HELP_CHAPTER("AI 助手", k_help_ai),
    HELP_CHAPTER("浮墨与终端", k_help_flomo),
    HELP_CHAPTER("同步与设置", k_help_sync),
    HELP_CHAPTER("快捷键总表", k_help_shortcuts),
};
#undef HELP_CHAPTER

static int g_help_chapter = 0;
static int g_help_scroll = 0;   // 正文滚动量(像素)
static int g_help_top = 0;      // 章节列表的窗口起点

static const lv_font_t *help_font() { return g_ui_font ? g_ui_font : LV_FONT_DEFAULT; }
static int help_header_bottom() { return ui_px(8) + ui_line_h() + ui_px(8); }
static int help_view_top() { return help_header_bottom() + ui_px(10); }
static int help_sb_w() { return ui_px(168) + ui_line_h() * 2; }   // 留够 5 个汉字加序号
static int help_content_x() { return help_sb_w() + ui_px(22); }
static int help_content_w() { return screen_w() - help_content_x() - ui_px(20); }
static int help_key_col() { return ui_px(210); }   // 放得下 Ctrl+PageDown 不裁字
static int help_entries_top() { return help_view_top() + ui_line_h() + ui_px(16); }
static int help_entries_bottom() { return screen_h() - ui_px(10); }   // 没有底部状态栏,直到底边

// 每条的高度按实际文字折行量算,字号调大后滚动范围仍然对得上。
static int help_entry_h(const HelpLine &ln, int text_w) {
    int lh = ui_line_h();
    if(ln.kind == kHelpSection) return lh + ui_px(14);
    if(ln.kind == kHelpBlank) return ui_px(6);
    lv_point_t sz {};
    // 量宽留一点余量:正好卡在行宽边上的折行,label 实际排版会比这里多拆一行,
    // 超出的那行会压到下一个条目上。
    int w = text_w - ui_px(8);
    if(ln.kind == kHelpKey) w = text_w - help_key_col() - ui_px(8);
    if(w < ui_px(40)) w = ui_px(40);
    lv_text_get_size(&sz, ln.text ? ln.text : "", help_font(), 0, 0, w, LV_TEXT_FLAG_NONE);
    int h = sz.y > 0 ? sz.y : lh;
    if(ln.kind == kHelpKey) {
        // 组合键名字比键位列宽时折行,不能裁掉左边;行高按左右两列较高的一边算。
        int kw = help_key_col() - ui_px(10) - ui_px(8);
        if(kw < ui_px(40)) kw = ui_px(40);
        lv_point_t ksz {};
        lv_text_get_size(&ksz, ln.key ? ln.key : "", help_font(), 0, 0, kw, LV_TEXT_FLAG_NONE);
        int kh = ksz.y > 0 ? ksz.y : lh;
        if(kh > h) h = kh;
    }
    return h + (ln.kind == kHelpNote ? ui_px(4) : ui_px(8));
}

static void render_help() {
    clear_root();
    const int nchap = (int)(sizeof(k_help_chapters) / sizeof(k_help_chapters[0]));
    if(g_help_chapter < 0) g_help_chapter = 0;
    if(g_help_chapter >= nchap) g_help_chapter = nchap - 1;
    const int lh = ui_line_h();
    const int cx = help_content_x();
    const int text_w = help_content_w();

    // 顶栏:左侧标题(强调色方块 + 标题色文字),右侧操作提示
    lv_obj_t *bar = box_raw(g_root, ui_px(22), help_header_bottom() - ui_px(22), ui_px(4), lh - ui_px(8));
    lv_obj_set_style_bg_color(bar, g_theme.accent, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_t *t = label_raw(g_root, "使用说明", ui_px(34), ui_px(8), LV_SIZE_CONTENT, lh + ui_px(6));
    lv_obj_set_style_text_color(t, g_theme.heading, 0);
    lv_obj_t *hint =
        label_raw(g_root, "←→ 章节   ↑↓ 滚动   PgUp/PgDn 翻页   ? / Esc 退出", 0, ui_px(10),
                  screen_w() - ui_px(22), lh + ui_px(4));
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(hint, g_theme.muted, 0);
    lv_obj_t *hsep = box_raw(g_root, 0, help_header_bottom(), screen_w(), 1);
    lv_obj_set_style_bg_color(hsep, g_theme.muted, 0);
    lv_obj_set_style_bg_opa(hsep, LV_OPA_50, 0);
    lv_obj_set_style_border_width(hsep, 0, 0);
    lv_obj_set_style_pad_all(hsep, 0, 0);

    // 左栏:章节列表,选中项反白
    const int row_h = lh + ui_px(8);
    int sb_top = help_view_top();
    int vis = (help_entries_bottom() - sb_top) / row_h;
    if(vis < 1) vis = 1;
    if(g_help_chapter < g_help_top) g_help_top = g_help_chapter;
    if(g_help_chapter >= g_help_top + vis) g_help_top = g_help_chapter - vis + 1;
    if(g_help_top > nchap - vis) g_help_top = nchap - vis;
    if(g_help_top < 0) g_help_top = 0;
    for(int i = g_help_top; i < nchap && i < g_help_top + vis; ++i) {
        int y = sb_top + (i - g_help_top) * row_h;
        // 序号和标题分两个标签:一个标签里换行会把「灵感与模板」拆成两行。
        const bool sel = i == g_help_chapter;
        std::string num = std::to_string(i + 1);
        int tx = ui_px(14);
        if(sel) {
            lv_obj_t *b = box_raw(g_root, ui_px(8), y + ui_px(2), help_sb_w() - ui_px(16),
                                  row_h - ui_px(6), true);
            lv_obj_set_style_pad_all(b, 0, 0);
            tx = ui_px(10);
        }
        lv_obj_t *nl = label_raw(g_root, num, ui_px(8) + tx, y + ui_px(3), ui_px(30), row_h);
        lv_label_set_long_mode(nl, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_align(nl, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_color(nl, sel ? g_theme.bg : g_theme.muted, 0);
        lv_obj_t *l = label_raw(g_root, k_help_chapters[i].title, ui_px(8) + tx + ui_px(40),
                                y + ui_px(3), help_sb_w() - tx - ui_px(62), row_h);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_color(l, sel ? g_theme.bg : g_theme.fg, 0);
    }
    lv_obj_t *vsep = box_raw(g_root, help_sb_w(), sb_top, 1, help_entries_bottom() - sb_top);
    lv_obj_set_style_bg_color(vsep, g_theme.muted, 0);
    lv_obj_set_style_bg_opa(vsep, LV_OPA_50, 0);
    lv_obj_set_style_border_width(vsep, 0, 0);
    lv_obj_set_style_pad_all(vsep, 0, 0);

    // 右栏:章节标题固定,条目按滚动量绘制
    const HelpChapter &ch = k_help_chapters[g_help_chapter];
    lv_obj_t *ct = label_raw(g_root, ch.title, cx, help_view_top(), text_w, lh + ui_px(6));
    lv_obj_set_style_text_color(ct, g_theme.heading, 0);
    lv_obj_t *cnt = label_raw(g_root, "第 " + std::to_string(g_help_chapter + 1) + " / " +
                                             std::to_string(nchap) + " 章",
                              cx, help_view_top(), text_w, lh + ui_px(6));
    lv_obj_set_style_text_align(cnt, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(cnt, g_theme.muted, 0);
    lv_obj_t *ul = box_raw(g_root, cx, help_view_top() + lh + ui_px(6), ui_px(56), 2);
    lv_obj_set_style_bg_color(ul, g_theme.accent, 0);
    lv_obj_set_style_bg_opa(ul, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ul, 0, 0);
    lv_obj_set_style_pad_all(ul, 0, 0);

    const int top = help_entries_top();
    const int bottom = help_entries_bottom();
    const int view_h = bottom - top;
    int total = 0;
    for(int i = 0; i < ch.count; ++i) total += help_entry_h(ch.lines[i], text_w);
    if(g_help_scroll > total - view_h) g_help_scroll = total - view_h;
    if(g_help_scroll < 0) g_help_scroll = 0;

    // 正文放进裁剪容器:滚动到一半的条目只露出视窗内的部分,不会画到上方
    // 标题栏和章节标题上。容器本身透明、无边框、无滚动条。
    lv_obj_t *pane = lv_obj_create(g_root);
    lv_obj_set_pos(pane, cx, top);
    lv_obj_set_size(pane, text_w, view_h);
    lv_obj_set_style_bg_opa(pane, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(pane, 0, 0);
    lv_obj_set_style_radius(pane, 0, 0);
    lv_obj_set_style_pad_all(pane, 0, 0);
    lv_obj_remove_flag(pane, LV_OBJ_FLAG_SCROLLABLE);

    int y = -g_help_scroll;
    for(int i = 0; i < ch.count; ++i) {
        const HelpLine &ln = ch.lines[i];
        int h = help_entry_h(ln, text_w);
        if(y + h > 0 && y < view_h) {
            if(ln.kind == kHelpSection) {
                lv_obj_t *mk = box_raw(pane, 0, y + ui_px(6), ui_px(4), lh - ui_px(12));
                lv_obj_set_style_bg_color(mk, g_theme.accent, 0);
                lv_obj_set_style_bg_opa(mk, LV_OPA_COVER, 0);
                lv_obj_set_style_border_width(mk, 0, 0);
                lv_obj_set_style_pad_all(mk, 0, 0);
                lv_obj_t *s = label_raw(pane, ln.text, ui_px(12), y, text_w - ui_px(12),
                                        lh + ui_px(6));
                lv_obj_set_style_text_color(s, g_theme.heading, 0);
            } else if(ln.kind == kHelpKey) {
                lv_obj_t *k =
                    label_raw(pane, ln.key ? ln.key : "", 0, y, help_key_col() - ui_px(10),
                              h - ui_px(4));
                lv_label_set_long_mode(k, LV_LABEL_LONG_WRAP);
                lv_obj_set_style_text_align(k, LV_TEXT_ALIGN_RIGHT, 0);
                lv_obj_set_style_text_color(k, g_theme.accent, 0);
                lv_obj_t *d = label_raw(pane, ln.text ? ln.text : "", help_key_col(), y,
                                        text_w - help_key_col(), h - ui_px(4));
                lv_obj_set_style_text_color(d, g_theme.fg, 0);
            } else if(ln.kind == kHelpNote) {
                lv_obj_t *n = label_raw(pane, ln.text ? ln.text : "", 0, y, text_w, h - ui_px(2));
                lv_obj_set_style_text_color(n, g_theme.muted, 0);
            } else if(ln.kind == kHelpBody) {
                label_raw(pane, ln.text ? ln.text : "", 0, y, text_w, h - ui_px(4));
            }
        }
        y += h;
    }
}

static void render() {
    switch(g_screen) {
    case Screen::Main: render_main(); break;
    case Screen::Editor: render_editor(); break;
    case Screen::Browser: render_browser(); break;
    case Screen::Viewer: render_viewer(); break;
    case Screen::History: render_history(); break;
    case Screen::Gtd: render_gtd(); break;
    case Screen::Outline: render_outline(); break;
    case Screen::Flomo: flomo::render(); break;
    case Screen::DictApp: dictapp::render(); break;
    case Screen::Terminal: terminal::render(); break;
    case Screen::Sync: render_sync(); break;
    case Screen::SettingText: render_setting_text(); break;
    case Screen::Settings: render_settings(); break;
    case Screen::SoftwareUpdate: render_update(); break;
    case Screen::Wifi: render_wifi(); break;
    case Screen::Inspiration: render_inspiration(); break;
    case Screen::Dict: render_dict(); break;
    case Screen::FileMgr: render_filemgr(); break;
    case Screen::Help: render_help(); break;
    case Screen::AiChat: render_ai_chat(); break;
    }
    // 退出框不属于任何一屏的渲染函数,clear_root 会把它抹掉,所以在这里补画一次。
    if(g_quit_asking) draw_quit_confirm();
    if(g_bl_osd_until) draw_backlight_osd();
}

static void handle_help(int key) {
    const int nchap = (int)(sizeof(k_help_chapters) / sizeof(k_help_chapters[0]));
    const int lh = ui_line_h();
    int page = help_entries_bottom() - help_entries_top() - lh;
    if(page < lh) page = lh;
    bool redraw = true;
    if(key == 27 || key == 'q' || key == 'Q' || key == KEY_HELP) {
        goto_screen(g_prev_screen);
        return;
    } else if(key == KEY_LEFT || key == 'h') {
        g_help_chapter = (g_help_chapter + nchap - 1) % nchap;
        g_help_scroll = 0;
    } else if(key == KEY_RIGHT || key == 'l') {
        g_help_chapter = (g_help_chapter + 1) % nchap;
        g_help_scroll = 0;
    } else if(key == KEY_UP || key == 'k') {
        g_help_scroll -= lh;
    } else if(key == KEY_DOWN || key == 'j') {
        g_help_scroll += lh;
    } else if(key == KEY_PAGE_UP) {
        g_help_scroll -= page;
    } else if(key == KEY_PAGE_DOWN) {
        g_help_scroll += page;
    } else if(key == KEY_HOME) {
        g_help_scroll = 0;
    } else if(key == KEY_END) {
        g_help_scroll = 1 << 30;   // 渲染时按正文总高度夹紧
    } else if(key >= '1' && key <= '9' && key - '1' < nchap) {
        g_help_chapter = key - '1';
        g_help_scroll = 0;
    } else {
        redraw = false;
    }
    if(redraw) render();
}

static void goto_screen(Screen s) {
    // 只有从「设置外面」进来才更新返回目标;设置自己的子界面退回来时保持不动
    if(s == Screen::Settings && g_screen != Screen::SettingText && g_screen != Screen::Wifi &&
       g_screen != Screen::Dict && g_screen != Screen::FileMgr &&
       g_screen != Screen::SoftwareUpdate) {
        g_settings_return = g_screen;
        for(int i = 0; i < SG_COUNT; ++i) g_setting_group_open[i] = false;
        g_settings_sel = 0;
        g_settings_scroll = 0;
    }
    g_prev_screen = g_screen;
    // 离开浮墨屏时先让它收尾(关输入法、落盘、清屏),它自己清掉的是同一个 root。
    if(g_screen == Screen::Flomo && s != Screen::Flomo) flomo::leave();
    // 离开词典屏时收画布、清 root、关输入法(词典自己的状态留着,下次进来接着用)。
    if(g_screen == Screen::DictApp && s != Screen::DictApp) dictapp::leave();
    // 终端离开即关闭 shell 会话(用户选的),再进来是全新的一只。
    if(g_screen == Screen::Terminal && s != Screen::Terminal) terminal::leave();
    // 离开全屏聊天页:收掉会话状态并恢复输入法,后台结果之后到达也没人收。
    if(g_screen == Screen::AiChat && s != Screen::AiChat && g_ai_chat.open) {
        g_ai_chat.open = false;
        g_ai_chat.pending = false;
        g_ai_chat.fullscreen = false;
        g_ai_focus_list = false;
        g_ai_pending_idx = -1;  // 后台结果之后到达也没人收
        g_linux_ime.set_active(g_ai_chat.ime_saved);
    }
    if(g_screen == Screen::Editor && s != Screen::Editor && dictapp::quick_active()) {
        dictapp::quick_close();
        g_linux_ime.set_active(g_quick_dict_ime_saved);
    }
    // 离开编辑器时把「大纲正文文件」的路径收回来(进入时保留,供编辑器读取)。
    bool back_from_outline_file = false;
    if(g_screen == Screen::Editor && s != Screen::Editor) {
        back_from_outline_file = !g_ol.editPath.empty();
        g_ol.editPath.clear();
        ++g_prompt_gen;
        // 离开编辑器就把撤销栈和整篇排版缓存真正释放掉。
        g_undo_stack.clear();
        g_redo_stack.clear();
        std::vector<std::string>().swap(g_undo_stack);
        std::vector<std::string>().swap(g_redo_stack);
        g_vt_data = VerticalData{};
        g_vt_doc = MdDoc{};
        g_md_geom_cache.clear();
        std::vector<MdGeomEntry>().swap(g_md_geom_cache);
        g_md_geom_sig = MdGeomSig{};
        g_editor_blocked = false;
        g_editor_blocked_size = 0;
    }
    g_screen = s;
    if(s != Screen::Settings) {
        g_setting_pick_active = false;
        g_setting_confirm_reset = false;
    }
    if(s == Screen::Browser) {
        g_browser_confirm_delete = false;
        g_browser.calOpen = false;
        g_browser.searchOpen = false;
        g_browser.sel = g_browser.scroll = 0;
        const bool had_full = g_browser.fullTextActive;
        browser_cancel_scan();
        g_browser_needs_reload = true;
        // 重读列表后如果全文结果已过期,渲染时自动重新增量扫描
        g_browser.rescanAfterReload = had_full && !g_browser.query.empty();
    }
    if(s == Screen::Editor) {
        g_recovery_checked = false;
        g_recovery_meta.clear();
        g_last_recovery_hash = 0;
        g_next_recovery_ms = 0;
        g_undo_stack.clear();
        g_redo_stack.clear();
        std::vector<std::string>().swap(g_undo_stack);
        std::vector<std::string>().swap(g_redo_stack);
        g_md_folded.clear();
        g_md_geom_cache.clear();
        g_md_geom_sig = MdGeomSig{};
    }
    if(s == Screen::Gtd) {
        gtd_load();
        gtd_auto_archive();
        gtd_rebuild();
    }
    if(s == Screen::Outline) {
        outline_list_projects();
        if(!back_from_outline_file) g_ol.project.clear();
        g_ol.mode = g_ol.project.empty() ? OutlineMode::Projects : OutlineMode::Browse;
        g_ol.filterText.clear();
        g_ol.filterTags.clear();
        g_ol.folded.clear();
        g_ol.editBuf.clear();
        g_ol.insertAfter = -1;
        if(g_ol.project.empty()) {
            g_ol.data = JsonValue();
            outline_normalize();
            g_ol.filtered.clear();
            g_ol.sel = 0;
        } else {
            outline_load_project(g_ol.project);
            outline_rebuild_filter();
        }
        g_ol.scroll = 0;
    }
    if(s == Screen::Sync) {
        g_sync_message = g_sync_op.busy.load() ? "同步中..." : std::string();
        g_sync_done = false;
    }
    if(s == Screen::Wifi) {
        g_wifi_status_cache = WifiStatus{};
        wifi_refresh_start(g_wifi_saved_mode);
    }
    if(s == Screen::Inspiration) {
        g_inspiration_mode = InspirationMode::List;
        inspiration_load();
    }
    if(s == Screen::Dict) {
        g_dict_mode = DictMode::Choose;
        g_dict_kind = IME::FIXED_DICT;
        g_dict_sel = 0;
        g_dict_scroll = 0;
        g_dict_selected.clear();
        g_dict_query.clear();
        dict_reload();
    }
    if(s == Screen::FileMgr) file_manager_server_start(8080);
    if(s == Screen::Flomo) {
        // 浮墨屏自己画 root,app_ui 的背光浮层指针会变成野指针,先进来收掉。
        if(g_bl_osd_until) backlight_osd_hide();
        flomo::create();
    }
    if(s == Screen::DictApp) {
        // 词典屏同样自己画 root,先收掉 app_ui 的背光浮层。
        if(g_bl_osd_until) backlight_osd_hide();
        dictapp::create();
    }
    if(s == Screen::Terminal) {
        // 终端同样自己画 root。
        if(g_bl_osd_until) backlight_osd_hide();
        terminal::create();
    }
    render();
}

static void save_editor_text() {
    if(!g_editor || g_editor_blocked) return;
    std::string body = lv_textarea_get_text(g_editor);
    if(body.empty()) {
        if(!g_file_edit_path.empty()) {
            bool ok = safe_write_file(g_file_edit_path, "");
            if(ok) {
                editor_mark_clean();
                file_edit_set_last(g_file_edit_path.substr(g_file_edit_path.find_last_of('/') + 1));
            }
            set_status(ok ? "已保存文件" : "保存文件失败");
            return;
        }
        if(!g_ol.editPath.empty()) {
            bool ok = safe_write_file(g_ol.editPath, "");
            if(ok) editor_mark_clean();
            set_status(ok ? "已保存" : "保存失败");
            return;
        }
        if(g_quick_slot < 0) g_journal.clear_recovery_draft();
        set_status("内容为空，未保存");
        return;
    }
    if(!utf8_valid(body)) {
        set_status("UTF-8无效，未保存");
        return;
    }
    if(g_quick_slot >= 0) {
        bool ok = ensure_dir_path(quick_dir()) && safe_write_file(quick_file(g_quick_slot), body);
        if(ok) editor_mark_clean();
        set_status(ok ? "已保存快捷文件" : "保存快捷文件失败");
        return;
    }
    if(!g_file_edit_path.empty()) {
        bool ok = safe_write_file(g_file_edit_path, body);
        if(ok) {
            editor_mark_clean();
            file_edit_set_last(g_file_edit_path.substr(g_file_edit_path.find_last_of('/') + 1));
        }
        set_status(ok ? "已保存文件" : "保存文件失败");
        return;
    }
    if(!g_ol.editPath.empty()) {
        bool ok = safe_write_file(g_ol.editPath, body);
        if(ok) editor_mark_clean();
        set_status(ok ? "已保存" : "保存失败");
        return;
    }
    std::string content = make_journal_text(g_prompt, body);
    std::string name;
    bool ok;
    if(g_edit_file.empty()) {
        ok = g_journal.save_entry(content, &name);
        // 记住新文件名,否则再按一次 Ctrl+S 又会建一篇新日记
        if(ok) g_edit_file = name;
    } else {
        ok = g_journal.save_entry_raw(g_edit_file, content, true);
    }
    if(ok) {
        g_journal.clear_recovery_draft();
        g_last_recovery_hash = 0;
        g_recovery_meta.clear();
        editor_mark_clean();
    }
    set_status(ok ? "已保存" : "保存失败");
}

static bool save_editor_text_for_history() {
    if(!g_editor || g_editor_blocked) return false;
    std::string body = lv_textarea_get_text(g_editor);
    if(body.empty()) return false;
    if(!utf8_valid(body)) return false;
    if(g_quick_slot >= 0) return ensure_dir_path(quick_dir()) && safe_write_file(quick_file(g_quick_slot), body);
    if(!g_file_edit_path.empty()) { safe_write_file(g_file_edit_path, body); return false; }
    if(!g_ol.editPath.empty()) { safe_write_file(g_ol.editPath, body); return false; }
    std::string content = make_journal_text(g_prompt, body);
    if(!g_edit_file.empty()) {
        bool ok = g_journal.save_entry_raw(g_edit_file, content, true);
        if(ok) g_journal.clear_recovery_draft();
        return ok;
    }
    std::string name;
    if(!g_journal.save_entry(content, &name)) return false;
    g_journal.clear_recovery_draft();
    g_edit_file = name;
    return true;
}

static void open_history(const std::string &filename, Screen return_to) {
    g_history_file = filename;
    g_history_return = return_to;
    g_history_versions = g_journal.list_history_versions(filename);
    g_history_sel = 0;
    g_history_scroll = 0;
    g_history_preview_scroll = 0;
    g_history_preview = false;
    g_history_confirm_restore = false;
    g_history_confirm_delete = false;
    goto_screen(Screen::History);
}

static void open_setting_text(const std::string &key, const std::string &title) {
    g_setting_key = key;
    g_setting_title = title;
    goto_screen(Screen::SettingText);
}

static void open_quick_editor(int slot) {
    if(slot < 0) slot = 0;
    if(slot > 9) slot = 9;
    if(g_screen == Screen::Editor && g_quick_slot >= 0) save_editor_text();
    clear_template_session();
    g_quick_slot = slot;
    g_file_edit_path.clear();
    g_prompt.clear();
    g_edit_file.clear();
    ++g_prompt_gen;
    goto_screen(Screen::Editor);
}

static void open_file_editor(const std::string &name) {
    if(g_screen == Screen::Editor && !g_file_edit_path.empty()) save_editor_text();
    clear_template_session();
    file_edit_ensure_default();
    std::string clean = file_edit_clean_name(name.empty() ? file_edit_last_name() : name);
    g_file_edit_path = file_edit_path_for(clean);
    if(!path_is_file(g_file_edit_path)) safe_write_file(g_file_edit_path, "");
    file_edit_set_last(clean);
    g_quick_slot = -1;
    g_prompt.clear();
    g_edit_file.clear();
    g_ol.editPath.clear();
    ++g_prompt_gen;
    goto_screen(Screen::Editor);
}

static void file_panel_begin_prompt(bool rename) {
    auto &p = g_file_panel_state;
    p.prompt = true;
    p.rename = rename;
    p.confirmDelete = false;
    p.message.clear();
    if(rename && !p.entries.empty()) p.input = p.entries[p.sel];
    else p.input = "untitled.txt";
    draw_file_panel();
}

static bool handle_file_panel_key(int key) {
    auto &p = g_file_panel_state;
    if(!p.active) return false;
    if(p.confirmDelete) {
        if((key == '\n' || key == '\r' || key == 'y' || key == 'Y') && !p.entries.empty()) {
            std::string name = p.entries[p.sel];
            std::string path = file_edit_path_for(name);
            p.message = remove(path.c_str()) == 0 ? "已删除" : "删除失败";
            file_panel_reload();
            p.confirmDelete = false;
        } else if(key == 27 || key == 'n' || key == 'N' || key == 'q' || key == 'Q') {
            p.confirmDelete = false;
            p.message = "已取消";
        }
        draw_file_panel();
        return true;
    }
    if(p.prompt) {
        // 文件名也能用中文输入法:面板的输入是一个裸 string(不是 textarea),自己接。
        // 输入法没开时 handle_key 直接返回 false,下面的 ASCII 分支照旧。
        if(key == KEY_IME_TOGGLE) {
            g_linux_ime.toggle();
            draw_file_panel();
            update_ime_bar();
            return true;
        }
        std::string ime_out;
        if(g_linux_ime.handle_key(key, ime_out)) {
            if(!ime_out.empty()) p.input += ime_out;
            draw_file_panel();
            update_ime_bar();
            return true;
        }
        if(key == 27) {
            p.prompt = false;
        } else if(key == '\n' || key == '\r') {
            std::string clean = file_edit_clean_name(p.input);
            bool ok = false;
            if(p.rename && !p.entries.empty()) {
                std::string old = p.entries[p.sel];
                std::string old_path = file_edit_path_for(old);
                std::string new_path = file_edit_path_for(clean);
                if(old != clean && !path_is_file(new_path)) ok = rename(old_path.c_str(), new_path.c_str()) == 0;
                if(ok && g_file_edit_path == old_path) {
                    g_file_edit_path = new_path;
                    file_edit_set_last(clean);
                }
            } else {
                std::string path = file_edit_path_for(clean);
                if(!path_is_file(path)) ok = safe_write_file(path, "");
            }
            p.prompt = false;
            p.message = ok ? "完成" : "失败";
            file_panel_reload(clean);
        } else if(key == 8 || key == 127) {
            utf8_pop_back(p.input);
        } else if(key >= 32 && key < 127) {
            p.input.push_back((char)key);
        }
        draw_file_panel();
        update_ime_bar();
        return true;
    }
    if(key == 0x05 || key == 27 || key == 'q' || key == 'Q') {
        p.active = false;
        draw_file_panel();
        update_ime_bar();
        return true;
    }
    if(key == KEY_UP || key == 'k') {
        if(p.sel > 0) p.sel--;
    } else if(key == KEY_DOWN || key == 'j') {
        if(p.sel < (int)p.entries.size() - 1) p.sel++;
    } else if(key == 'a' || key == 'A') {
        file_panel_begin_prompt(false);
        return true;
    } else if((key == 'r' || key == 'R') && !p.entries.empty()) {
        file_panel_begin_prompt(true);
        return true;
    } else if((key == 'd' || key == 'D') && !p.entries.empty()) {
        std::string name = p.entries[p.sel];
        std::string path = file_edit_path_for(name);
        if(path == g_file_edit_path) {
            p.message = "当前文件不可删";
        } else {
            p.confirmDelete = true;
            p.message = "删除 " + name + "?";
        }
    } else if((key == '\n' || key == '\r') && !p.entries.empty()) {
        std::string name = p.entries[p.sel];
        save_editor_text();
        p.active = false;
        open_file_editor(name);
        return true;
    }
    draw_file_panel();
    return true;
}

static void insert_utf8(const std::string &s) {
    if(dictapp::quick_active()) {
        dictapp::quick_insert_utf8(s);
        update_ime_bar();
        return;
    }
    if(g_screen == Screen::Flomo) { flomo::insert_utf8(s); return; }
    if(g_screen == Screen::DictApp) { dictapp::insert_utf8(s); return; }
    if(g_screen == Screen::Terminal) { terminal::insert_utf8(s); return; }
    if(g_screen == Screen::Editor && g_editor && utf8_valid(s)) lv_textarea_add_text(g_editor, s.c_str());
    if(g_screen == Screen::SettingText && g_setting_text && utf8_valid(s)) lv_textarea_add_text(g_setting_text, s.c_str());
    if(g_screen == Screen::Gtd && g_gtd.input && utf8_valid(s)) lv_textarea_add_text(g_gtd.input, s.c_str());
    if(g_screen == Screen::Outline && g_ol.input && utf8_valid(s)) lv_textarea_add_text(g_ol.input, s.c_str());
    if(g_screen == Screen::Inspiration && g_inspiration_text && utf8_valid(s)) lv_textarea_add_text(g_inspiration_text, s.c_str());
    if(g_screen == Screen::Wifi && g_wifi_password && utf8_valid(s)) lv_textarea_add_text(g_wifi_password, s.c_str());
}

static void handle_main(int key) {
    const std::vector<int> acts = main_action_indices(g_journal.stats().total > 0);
    const int count = (int)acts.size();
    if(g_main_sel >= count) g_main_sel = count - 1;
    if(g_main_sel < 0) g_main_sel = 0;
    // 左右在两端是夹紧,不循环 —— 横向滚动时循环会让人分不清从哪头进来的。
    if(key == KEY_LEFT || key == KEY_UP || key == 'h' || key == 'k') {
        if(g_main_sel > 0) --g_main_sel;
    } else if(key == KEY_RIGHT || key == KEY_DOWN || key == 'l' || key == 'j') {
        if(g_main_sel + 1 < count) ++g_main_sel;
    } else if(key == KEY_HOME) {
        g_main_sel = 0;
    } else if(key == KEY_END) {
        g_main_sel = count - 1;
    } else {
        char ch = key >= 'A' && key <= 'Z' ? key + 32 : key;
        for(int i = 0; i < count; ++i) {
            if(k_actions[acts[i]].key == ch) {
                g_main_sel = i;
                key = '\n';
                break;
            }
        }
    }
    if(key == '\n' || key == '\r') {
        const Action &a = k_actions[acts[g_main_sel]];
        if(a.key == 'p') { clear_template_session(); g_quick_slot = -1; g_file_edit_path.clear(); g_prompt = random_builtin_prompt(); g_edit_file.clear(); goto_screen(Screen::Editor); return; }
        if(a.key == 'f') { clear_template_session(); g_quick_slot = -1; g_file_edit_path.clear(); g_prompt.clear(); g_edit_file.clear(); goto_screen(Screen::Editor); return; }
        if(a.key == 'm') {
            std::string content, error;
            if(!journal_template_load_selected(content, error)) {
                // render() 会重建状态栏,提示得在它之后再写
                render();
                set_status(error);
                return;
            }
            clear_template_session();
            g_template_journal = true;
            g_template_content = std::move(content);
            g_edit_file.clear();
            g_prompt.clear();
            g_quick_slot = -1;
            g_file_edit_path.clear();
            g_ol.editPath.clear();
            ++g_template_gen;
            // 只有模板里真的留了数据段才值得发网络请求
            g_template_auto_weather_pending =
                g_template_content.find("{{weather}}") != std::string::npos ||
                g_template_content.find("{{ weather }}") != std::string::npos;
            goto_screen(Screen::Editor);
            return;
        }
        if(a.key == 'v') { g_browser_needs_reload = true; goto_screen(Screen::Browser); return; }
        if(a.screen == Screen::AiChat) { ai_chat_open(true); return; }
        goto_screen(a.screen);
        return;
    }
    render();
}

static void handle_browser(int key) {
    if(g_browser_confirm_delete) {
        const JournalEntry *sel = browser_selected_entry();
        if((key == '\n' || key == '\r' || key == 'y' || key == 'Y') && sel) {
            const bool was_full = g_browser.fullTextActive;
            g_journal.delete_entry(sel->filename);
            g_browser_confirm_delete = false;
            browser_refresh_cache();
            g_browser_needs_reload = false;
            // 原来在全文结果里删除:重新增量扫描,别退化成只看首行/标题
            if(was_full && !g_browser.query.empty()) browser_start_full_text_scan();
            if(g_browser.view.empty() && g_browser.query.empty() && g_browser.filterDate.empty()) {
                goto_screen(Screen::Main);
                return;
            }
        } else if(key == 27 || key == 'q' || key == 'n' || key == 'N') {
            g_browser_confirm_delete = false;
        }
        render();
        return;
    }

    // 全文扫描进行中:任何按键先中止扫描,再按常规按键处理;Esc 只中止扫描,
    // 保留搜索词,再按一次才清除。
    if(g_browser.scanActive) {
        const bool esc = key == 27;
        browser_cancel_scan();
        browser_rebuild_view();
        if(esc) {
            render();
            return;
        }
    }

    if(g_browser.searchOpen) {
        // 输入法优先消费按键,其余字符逐字追加并实时过滤
        if(key == KEY_IME_TOGGLE) {
            g_linux_ime.toggle();
            update_ime_bar();
            render();
            return;
        }
        std::string ime_out;
        if(g_linux_ime.handle_key(key, ime_out)) {
            if(!ime_out.empty() &&
               g_browser.query.size() + ime_out.size() <= kBrowserMaxSearchBytes) {
                g_browser.query += ime_out;
                g_browser.sel = g_browser.scroll = 0;
                browser_invalidate_full_text();
                browser_rebuild_view();
            }
            render();
            return;
        }
        if(key == 27) {
            g_browser.searchOpen = false;
            g_linux_ime.cancel_composition();  // 只丢未上屏的拼音,不动输入法开关
            g_browser.query.clear();
            g_browser.sel = g_browser.scroll = 0;
            browser_invalidate_full_text();
            browser_rebuild_view();
        } else if(key == '\n' || key == '\r') {
            g_browser.searchOpen = false;
            g_linux_ime.cancel_composition();
            browser_start_full_text_scan();  // 输入期按首行实时过滤,Enter 再补搜全文
        } else if(key == 8 || key == 127) {
            browser_pop_utf8(g_browser.query);
            g_browser.sel = g_browser.scroll = 0;
            browser_invalidate_full_text();
            browser_rebuild_view();
        } else if(key >= 32 && key <= 126) {
            if(g_browser.query.size() < kBrowserMaxSearchBytes) {
                g_browser.query += (char)key;
                g_browser.sel = g_browser.scroll = 0;
                browser_invalidate_full_text();
                browser_rebuild_view();
            }
        }
        render();
        return;
    }

    if(g_browser.calOpen) {
        // 浮动日历独占按键:Enter 按日期筛选,退格/c 清除筛选,Esc 关闭面板
        if(key == 27 || key == 'q') {
            g_browser.calOpen = false;
        } else if(key == '\n' || key == '\r') {
            char date[16];
            snprintf(date, sizeof(date), "%04d-%02d-%02d",
                     g_browser.calYear, g_browser.calMonth, g_browser.calDay);
            g_browser.filterDate = date;
            g_browser.sel = g_browser.scroll = 0;
            browser_invalidate_full_text();
            browser_rebuild_view();
            g_browser.calOpen = false;
        } else if(key == 'c' || key == 'C' || key == 8 || key == 127) {
            g_browser.filterDate.clear();
            g_browser.sel = g_browser.scroll = 0;
            browser_invalidate_full_text();
            browser_rebuild_view();
            g_browser.calOpen = false;
        } else if(key == KEY_LEFT) {
            if(g_browser.calDay > 1) --g_browser.calDay;
        } else if(key == KEY_RIGHT) {
            if(g_browser.calDay < cal_days_in_month(g_browser.calYear, g_browser.calMonth))
                ++g_browser.calDay;
        } else if(key == KEY_UP || key == 'k') {
            g_browser.calDay -= 7;
            if(g_browser.calDay < 1) g_browser.calDay = 1;
        } else if(key == KEY_DOWN || key == 'j') {
            g_browser.calDay += 7;
            int days = cal_days_in_month(g_browser.calYear, g_browser.calMonth);
            if(g_browser.calDay > days) g_browser.calDay = days;
        } else if(key == 'h' || key == 'H' || key == KEY_PAGE_UP) {
            if(--g_browser.calMonth < 1) { g_browser.calMonth = 12; --g_browser.calYear; }
            int days = cal_days_in_month(g_browser.calYear, g_browser.calMonth);
            if(g_browser.calDay > days) g_browser.calDay = days;
        } else if(key == 'l' || key == 'L' || key == KEY_PAGE_DOWN) {
            if(++g_browser.calMonth > 12) { g_browser.calMonth = 1; ++g_browser.calYear; }
            int days = cal_days_in_month(g_browser.calYear, g_browser.calMonth);
            if(g_browser.calDay > days) g_browser.calDay = days;
        }
        render();
        return;
    }

    if(key == 'q' || key == 27) {
        // 有搜索/日期筛选时 Esc 逐层清除,全部清空后再按才返回主界面
        if(key == 27 && !g_browser.query.empty()) {
            g_browser.query.clear();
            g_browser.sel = g_browser.scroll = 0;
            browser_invalidate_full_text();
            browser_rebuild_view();
            render();
            return;
        }
        if(key == 27 && !g_browser.filterDate.empty()) {
            g_browser.filterDate.clear();
            g_browser.sel = g_browser.scroll = 0;
            browser_invalidate_full_text();
            browser_rebuild_view();
            render();
            return;
        }
        goto_screen(Screen::Main);
        return;
    }
    if(key == '/') {
        g_browser.searchOpen = true;
        render();
        return;
    }
    if(key == 't' || key == 'T') {
        std::string base = g_browser.filterDate;
        if(base.empty()) {
            const JournalEntry *sel = browser_selected_entry();
            if(sel) base = sel->date;
        }
        time_t now = time(nullptr);
        tm local {};
        localtime_r(&now, &local);
        int y = local.tm_year + 1900, m = local.tm_mon + 1, d = local.tm_mday;
        if(base.size() >= 10) {
            int py = atoi(base.substr(0, 4).c_str());
            int pm = atoi(base.substr(5, 2).c_str());
            int pd = atoi(base.substr(8, 2).c_str());
            if(py >= 1970 && pm >= 1 && pm <= 12) {
                y = py;
                m = pm;
                int days = cal_days_in_month(y, m);
                d = (pd >= 1 && pd <= days) ? pd : 1;
            }
        }
        g_browser.calYear = y;
        g_browser.calMonth = m;
        g_browser.calDay = d;
        g_browser.calOpen = true;
        render();
        return;
    }

    const int total = (int)g_browser.view.size();
    if(key == KEY_DOWN || key == 'j') {
        if(g_browser.sel < total - 1) ++g_browser.sel;
    }
    if(key == KEY_UP || key == 'k') {
        if(g_browser.sel > 0) --g_browser.sel;
    }
    const JournalEntry *sel = browser_selected_entry();
    if(sel && (key == '\n' || key == '\r')) {
        g_view_file = sel->filename;
        g_viewer_scroll = 0;
        goto_screen(Screen::Viewer);
        return;
    }
    if(sel && (key == 'e' || key == 'E')) {
        clear_template_session();
        g_quick_slot = -1;
        g_file_edit_path.clear();
        g_edit_file = sel->filename;
        g_prompt.clear();
        goto_screen(Screen::Editor);
        return;
    }
    if(sel && (key == 'h' || key == 'H')) {
        open_history(sel->filename, Screen::Browser);
        return;
    }
    if(sel && (key == 'd' || key == 'D')) g_browser_confirm_delete = true;
    render();
}

static void handle_history(int key) {
    if(g_history_confirm_restore) {
        if((key == '\n' || key == '\r' || key == 'y' || key == 'Y') && !g_history_versions.empty()) {
            std::string hist = g_history_versions[g_history_sel].filename;
            bool ok = g_journal.restore_history_version(g_history_file, hist);
            g_history_confirm_restore = false;
            if(ok) {
                if(g_history_return == Screen::Editor) {
                    g_quick_slot = -1;
                    g_file_edit_path.clear();
                    g_edit_file = g_history_file;
                    g_prompt.clear();
                }
                // 恢复会改正文,列表里的标题/预览是从正文推出来的,得重读
                if(g_history_return == Screen::Browser) g_browser_needs_reload = true;
                goto_screen(g_history_return);
            } else {
                set_status("恢复失败");
            }
            return;
        }
        if(key == 'q' || key == 'n' || key == 'N' || key == 27) {
            g_history_confirm_restore = false;
            render();
            return;
        }
        render();
        return;
    }
    if(g_history_confirm_delete) {
        if((key == '\n' || key == '\r' || key == 'y' || key == 'Y') && !g_history_versions.empty()) {
            bool ok = g_journal.delete_history_version(g_history_file, g_history_versions[g_history_sel].filename);
            g_history_versions = g_journal.list_history_versions(g_history_file);
            if(g_history_sel >= (int)g_history_versions.size()) g_history_sel = (int)g_history_versions.size() - 1;
            if(g_history_sel < 0) g_history_sel = 0;
            g_history_preview = false;
            g_history_confirm_delete = false;
            render();
            set_status(ok ? "已删除历史版本" : "删除失败");
            return;
        }
        if(key == 'q' || key == 'n' || key == 'N' || key == 27) {
            g_history_confirm_delete = false;
            render();
            return;
        }
        render();
        return;
    }

    if(g_history_preview) {
        if(key == 'q' || key == 'Q' || key == 27) {
            g_history_preview = false;
            g_history_preview_scroll = 0;
            render();
            return;
        }
        if(key == KEY_DOWN || key == 'j' || key == KEY_PAGE_DOWN || key == KEY_UP || key == 'k' ||
           key == KEY_PAGE_UP) {
            int n = (int)g_viewer_line_y.size();
            if(key == KEY_DOWN || key == 'j') g_history_preview_scroll += 1;
            else if(key == KEY_PAGE_DOWN) g_history_preview_scroll += 10;
            else if(key == KEY_UP || key == 'k') g_history_preview_scroll -= 1;
            else if(key == KEY_PAGE_UP) g_history_preview_scroll -= 10;
            if(g_history_preview_scroll < 0) g_history_preview_scroll = 0;
            if(n > 0 && g_history_preview_scroll >= n) g_history_preview_scroll = n - 1;
            if(n > 0 && g_ro_view) {
                lv_obj_scroll_to_y(g_ro_view, g_viewer_line_y[g_history_preview_scroll], LV_ANIM_OFF);
                lv_obj_update_layout(g_ro_view);
                md_readonly_refresh_visible();
            }
            return;
        }
        if(key == 'r' || key == 'R') { g_history_confirm_restore = true; render(); }
        else if(key == 'd' || key == 'D') { g_history_confirm_delete = true; render(); }
        return;
    }

    int total = (int)g_history_versions.size();
    if(key == 'q' || key == 'Q' || key == 27) { goto_screen(g_history_return); return; }
    if((key == KEY_DOWN || key == 'j') && g_history_sel < total - 1) g_history_sel++;
    if((key == KEY_UP || key == 'k') && g_history_sel > 0) g_history_sel--;
    if((key == '\n' || key == '\r') && total > 0) {
        g_history_preview = true;
        g_history_preview_scroll = 0;
    }
    if((key == 'r' || key == 'R') && total > 0) g_history_confirm_restore = true;
    if((key == 'd' || key == 'D') && total > 0) g_history_confirm_delete = true;
    render();
}

// 设置界面的退出。回到进来时的那个界面:快捷/文件编辑模式下按 Esc 是进来调参数的,
// 退出要回到原来那个编辑模式和同一个文件,而不是被丢回个人日记——设备常把工作模式设
// 成 file、当专用编辑器用,一按 Esc 就跳去个人日记很突兀。工作模式若刚在设置里改过,
// 以新模式为准。
static void settings_leave() {
    if(g_settings_return != Screen::Editor) { goto_screen(g_settings_return); return; }
    const std::string am = g_settings.app_mode();
    if(am == "journal") {
        g_quick_slot = -1;
        g_file_edit_path.clear();
        goto_screen(Screen::Main);
        return;
    }
    if(am == "quick" && g_quick_slot < 0) { open_quick_editor(0); return; }
    if(am == "file" && g_file_edit_path.empty()) { open_file_editor(file_edit_last_name()); return; }
    goto_screen(Screen::Editor);
}

static void handle_settings(int key) {
    auto items = settings_items();
    auto rows = setting_rows(items);
    if(g_setting_confirm_reset) {
        if(key == '\n' || key == '\r') {
            g_setting_confirm_reset = false;
            process::run_capture({"/usr/local/bin/bt-reset"}, 10000);
            render();
            set_status("已清除配对信息,手机需忽略该设备后重新配对");
            return;
        }
        if(key == 27 || key == 'q') {
            g_setting_confirm_reset = false;
            render();
        }
        return;
    }
    if(g_setting_pick_active) {
        int total = (int)g_setting_pick_opts.size();
        if(key == 27 || key == 'q') {
            // 背光是边移边生效的,退出得把进列表前那一档写回去
            if(g_setting_pick_key == "backlight") backlight_set_percent(atoi(g_setting_pick_orig.c_str()));
            g_setting_pick_active = false;
            render();
            return;
        }
        bool moved = false;
        if(key == KEY_DOWN || key == 'j') { g_setting_pick_sel++; moved = true; }
        if(key == KEY_UP || key == 'k') { g_setting_pick_sel--; moved = true; }
        if(g_setting_pick_sel < 0) g_setting_pick_sel = 0;
        if(g_setting_pick_sel >= total) g_setting_pick_sel = total - 1;
        // 背光每挪一格就立刻写硬件,这样看着屏幕就能挑,不用靠猜
        if(moved && g_setting_pick_key == "backlight" && total > 0)
            backlight_set_percent(atoi(g_setting_pick_opts[g_setting_pick_sel].first.c_str()));
        if((key == '\n' || key == '\r' || key == KEY_RIGHT) && total > 0) {
            const bool wifi_power = g_setting_pick_key == "wifi_power";
            if(wifi_power) {
                const bool want = g_setting_pick_opts[g_setting_pick_sel].first == "1";
                g_settings.set("wifi_power", want ? "1" : "0");
                g_setting_pick_active = false;
                const bool started = wifi_power_start(want);
                render();
                set_status(started ? (want ? "正在开启 WiFi..." : "正在关闭 WiFi...") : "WiFi 电源切换中，请稍候");
                return;
            }
            setting_apply(g_setting_pick_key, g_setting_pick_opts[g_setting_pick_sel].first);
            g_setting_pick_active = false;
            render();
            return;
        }
        render();
        return;
    }
    if(key == 'q' || key == 27) { settings_leave(); return; }
    if(key == KEY_DOWN || key == 'j') g_settings_sel++;
    if(key == KEY_UP || key == 'k') g_settings_sel--;
    if(g_settings_sel < 0) g_settings_sel = 0;
    if(g_settings_sel >= (int)rows.size()) g_settings_sel = rows.empty() ? 0 : (int)rows.size() - 1;
    if(key == '\n' || key == '\r' || key == KEY_RIGHT || key == KEY_LEFT) {
        const SetRow &row = rows[g_settings_sel];
        if(row.header) {
            g_setting_group_open[row.group] = !g_setting_group_open[row.group];
            render();
            return;
        }
        const SetItem &it = items[row.item];
        const std::string &k = it.key;
        if(k == "reload") { app_ui_request_reload(); return; }
        if(k == "wifi") {
            g_wifi_entries.clear();
            g_wifi_saved_entries.clear();
            goto_screen(Screen::Wifi);
            return;
        }
        if(k == "dict") { goto_screen(Screen::Dict); return; }
        if(k == "file_mgr") { goto_screen(Screen::FileMgr); return; }
        if(k == "update_journal") { update_open(UpdateKind::Journal); return; }
        if(k == "update_dict") { update_open(UpdateKind::Dict); return; }
        if(k == "journal_dir") { open_setting_text("journal_dir", "保存位置"); return; }
        if(k == "weather_city") { open_setting_text("weather_city", "天气地区"); return; }
        if(k == "webdav_url") { open_setting_text("webdav_url", "WebDAV URL"); return; }
        if(k == "webdav_user") { open_setting_text("webdav_user", "WebDAV 用户"); return; }
        if(k == "webdav_pass") { open_setting_text("webdav_pass", "WebDAV 密码"); return; }
        if(k == "webdav_dir") { open_setting_text("webdav_dir", "远程目录"); return; }
        if(k == "deepseek_key") { open_setting_text("deepseek_key", "Deepseek Key"); return; }
        if(k == "polish_prompt") { open_setting_text("polish_prompt", "润色提示词"); return; }
        if(k == "flomo_email") { open_setting_text("flomo_email", "Flomo 邮箱"); return; }
        if(k == "flomo_pass") { open_setting_text("flomo_pass", "Flomo 密码"); return; }
        if(k == "flomo_token") {
            if(g_flomo_token_op.busy.load()) {
                set_status("正在生成Flomo Token...");
                return;
            }
            set_status("正在生成Flomo Token...");
            async_op_start(g_flomo_token_op, [](bool &ok, std::string &value, std::string &error) {
                std::string m;
                ok = flomo_generate_token(m);
                if(ok) value = m;
                else error = m.empty() ? "生成失败" : m;
            });
            return;
        }
        if(k == "personal_exp") { open_setting_text("personal_exp", "个人经历"); return; }
        if(k == "personal_hob") { open_setting_text("personal_hob", "个人爱好"); return; }
        if(k == "file_mgr_token") { open_setting_text("file_mgr_token", "文件管理密码"); return; }
        if(k == "max_text_kb") { open_setting_text("max_text_kb", "大文件上限(KB)"); return; }
        if(k == "bt_pair_reset") {
            g_setting_confirm_reset = true;
            render();
            return;
        }
        open_setting_pick(it);
        return;
    }
    render();
}

static void handle_setting_text(int key) {
    if(key == KEY_IME_TOGGLE) {
        g_linux_ime.toggle();
        update_ime_bar();
        return;
    }
    std::string ime_out;
    if(g_linux_ime.handle_key(key, ime_out)) {
        if(!ime_out.empty() && g_setting_text) lv_textarea_add_text(g_setting_text, ime_out.c_str());
        update_ime_bar();
        return;
    }
    if(key == 27) {
        goto_screen(Screen::Settings);
        return;
    }
    if(key == '\n' || key == '\r' || key == 0x13) {
        std::string value = g_setting_text ? lv_textarea_get_text(g_setting_text) : "";
        if(g_setting_key == "max_text_kb") {
            bool digits = !value.empty() && value.size() <= 6;
            for(char c : value)
                if(c < '0' || c > '9') { digits = false; break; }
            long n = digits ? strtol(value.c_str(), nullptr, 10) : -1;
            if(!digits || n < 0 || n > 65536) {
                set_status("请输入 0-65536 的整数");
                return;
            }
            value = std::to_string(n);
        }
        if(g_setting_key == "journal_dir") {
            if(value.empty() || value[0] != '/') {
                set_status("请输入绝对路径");
                return;
            }
            if(!ensure_dir_path(value)) {
                set_status("无法创建目录");
                return;
            }
        }
        if(!utf8_valid(value)) {
            set_status("UTF-8无效，未保存");
            return;
        }
        g_settings.set(g_setting_key, value);
        g_journal.begin();
        g_entries.clear();
        g_browser_needs_reload = true;
        goto_screen(Screen::Settings);
        return;
    }
    if(key == KEY_LEFT) lv_textarea_cursor_left(g_setting_text);
    else if(key == KEY_RIGHT) lv_textarea_cursor_right(g_setting_text);
    else if(key == KEY_HOME) lv_textarea_set_cursor_pos(g_setting_text, 0);
    else if(key == KEY_END) lv_textarea_set_cursor_pos(g_setting_text, LV_TEXTAREA_CURSOR_LAST);
    else if(key == 8 || key == 127) lv_textarea_delete_char(g_setting_text);
    else if(key >= 32 && key < 127) lv_textarea_add_char(g_setting_text, (uint32_t)key);
}

static void gtd_cycle_status(JsonValue &task) {
    std::string s = task["status"].asString("todo");
    if(s == "todo") s = "doing";
    else if(s == "doing") s = "done";
    else if(s == "done") s = "waiting";
    else s = "todo";
    task.set("status", s);
    task.set("completed", s == "done" ? today_string() : "");
}

static void gtd_remember_project(const std::string &name) {
    if(name.empty()) return;
    auto &projs = g_gtd.data["projects"];
    for(int i = 0; i < (int)projs.size(); ++i)
        if(projs[i].asString() == name) return;
    projs.pushBack(JsonValue(name));
}

static void gtd_remember_named(const char *arrayKey, const std::string &name) {
    if(name.empty()) return;
    auto &arr = g_gtd.data[arrayKey];
    for(int i = 0; i < (int)arr.size(); ++i)
        if(arr[i].asString() == name) return;
    arr.pushBack(JsonValue(name));
}

static void gtd_open_picker(int fieldIdx) {
    if(g_gtd.detailIdx < 0 || g_gtd.detailIdx >= (int)g_gtd.data["tasks"].size()) return;
    auto &task = g_gtd.data["tasks"][g_gtd.detailIdx];
    const GtdField &f = k_gtd_fields[fieldIdx];
    g_gtd.pickerOpts.clear();
    g_gtd.pickerToggled.clear();
    g_gtd.pickerField = fieldIdx;
    g_gtd.pickerSel = 0;
    g_gtd.pickerScroll = 0;
    if(f.type == 'p') {
        for(int i = 0; i < 3; ++i) g_gtd.pickerOpts.push_back({k_gtd_priority[i], k_gtd_priority_disp[i]});
        std::string cur = task["priority"].asString("B");
        for(int i = 0; i < 3; ++i)
            if(std::string(k_gtd_priority[i]) == cur) g_gtd.pickerSel = i;
    } else if(f.type == 't') {
        for(int i = 0; i < 4; ++i) g_gtd.pickerOpts.push_back({k_gtd_status[i], k_gtd_status_disp[i]});
        std::string cur = task["status"].asString("todo");
        for(int i = 0; i < 4; ++i)
            if(std::string(k_gtd_status[i]) == cur) g_gtd.pickerSel = i;
    } else if(f.type == 'j') {
        gtd_build_project_list();
        g_gtd.pickerOpts.push_back({"", "(无)"});
        for(auto &p : g_gtd.projectList) g_gtd.pickerOpts.push_back({p, p});
        std::string cur = task["project"].asString();
        for(int i = 0; i < (int)g_gtd.pickerOpts.size(); ++i)
            if(g_gtd.pickerOpts[i].first == cur) { g_gtd.pickerSel = i; break; }
    } else if(f.type == 'c') {
        gtd_build_context_list();
        g_gtd.pickerOpts.push_back({"", "(无)"});
        for(auto &c : g_gtd.contextList) g_gtd.pickerOpts.push_back({c, "@" + c});
        std::string cur = task["context"].asString();
        for(int i = 0; i < (int)g_gtd.pickerOpts.size(); ++i)
            if(g_gtd.pickerOpts[i].first == cur) { g_gtd.pickerSel = i; break; }
    } else if(f.type == 'g') {
        gtd_build_tag_list();
        for(auto &t : g_gtd.tagList) g_gtd.pickerOpts.push_back({t, "#" + t});
        auto &tt = task["tags"];
        if(tt.isArray())
            for(int i = 0; i < (int)g_gtd.pickerOpts.size(); ++i)
                for(int j = 0; j < (int)tt.size(); ++j)
                    if(g_gtd.pickerOpts[i].first == tt[j].asString()) {
                        g_gtd.pickerToggled.insert(i);
                        break;
                    }
    }
    g_gtd.mode = GtdMode::Picker;
}

static void gtd_picker_commit() {
    if(g_gtd.detailIdx < 0 || g_gtd.pickerField < 0 || g_gtd.pickerField >= k_gtd_field_count) return;
    auto &task = g_gtd.data["tasks"][g_gtd.detailIdx];
    const GtdField &f = k_gtd_fields[g_gtd.pickerField];
    if(f.type == 'g') {
        JsonValue arr = JsonValue::array();
        for(int i : g_gtd.pickerToggled)
            if(i >= 0 && i < (int)g_gtd.pickerOpts.size()) arr.pushBack(JsonValue(g_gtd.pickerOpts[i].first));
        task.set("tags", arr);
        gtd_save();
        return;
    }
    if(g_gtd.pickerSel < 0 || g_gtd.pickerSel >= (int)g_gtd.pickerOpts.size()) return;
    std::string val = g_gtd.pickerOpts[g_gtd.pickerSel].first;
    if(f.type == 'p') {
        task.set("priority", val);
    } else if(f.type == 't') {
        task.set("status", val);
        task.set("completed", val == "done" ? today_string() : "");
    } else if(f.type == 'j') {
        task.set("project", val);
        gtd_remember_project(val);
    } else if(f.type == 'c') {
        task.set("context", val);
        gtd_remember_named("contexts", val);
    }
    gtd_save();
}

static void gtd_open_calendar() {
    std::string due = g_gtd.detailIdx >= 0 ? g_gtd.data["tasks"][g_gtd.detailIdx]["due"].asString() : "";
    time_t now = time(nullptr);
    tm local {};
    localtime_r(&now, &local);
    g_gtd.calYear = local.tm_year + 1900;
    g_gtd.calMonth = local.tm_mon + 1;
    g_gtd.calSelDay = local.tm_mday;
    if(due.size() >= 10) {
        g_gtd.calYear = atoi(due.substr(0, 4).c_str());
        g_gtd.calMonth = atoi(due.substr(5, 2).c_str());
        g_gtd.calSelDay = atoi(due.substr(8, 2).c_str());
        if(g_gtd.calMonth < 1 || g_gtd.calMonth > 12) g_gtd.calMonth = 1;
    }
    int days = gtd_days_in_month(g_gtd.calYear, g_gtd.calMonth);
    if(g_gtd.calSelDay < 1 || g_gtd.calSelDay > days) g_gtd.calSelDay = 1;
    g_gtd.mode = GtdMode::Calendar;
}

static void gtd_calendar_commit(bool clear) {
    if(g_gtd.detailIdx < 0) return;
    auto &task = g_gtd.data["tasks"][g_gtd.detailIdx];
    if(clear) {
        task.set("due", "");
    } else {
        char buf[16];
        snprintf(buf, sizeof(buf), "%04d-%02d-%02d", g_gtd.calYear, g_gtd.calMonth, g_gtd.calSelDay);
        task.set("due", std::string(buf));
    }
    gtd_save();
}

static void gtd_delete_task(int taskIdx) {
    auto &tasks = g_gtd.data["tasks"];
    if(taskIdx < 0 || taskIdx >= (int)tasks.size()) return;
    tasks.elements.erase(tasks.elements.begin() + taskIdx);
}

static void gtd_delete_selected() {
    auto &tasks = g_gtd.data["tasks"];
    std::vector<int> idxs;
    for(int i = 0; i < (int)tasks.size(); ++i)
        if(g_gtd.multiSel.count(tasks[i]["id"].asString())) idxs.push_back(i);
    std::sort(idxs.rbegin(), idxs.rend());
    for(int i : idxs)
        if(i < (int)tasks.elements.size()) tasks.elements.erase(tasks.elements.begin() + i);
    g_gtd.multiSel.clear();
    g_gtd.multiAnchor = -1;
}

static void gtd_exec_confirm() {
    switch(g_gtd.confirm) {
        case GtdConfirm::Task:
            gtd_delete_task(g_gtd.detailIdx);
            g_gtd.detailIdx = -1;
            break;
        case GtdConfirm::Tasks: gtd_delete_selected(); break;
        case GtdConfirm::Project:
            if(g_gtd.projectDrill >= 0 && g_gtd.projectDrill < (int)g_gtd.projectList.size()) {
                std::string name = g_gtd.projectList[g_gtd.projectDrill];
                auto &projs = g_gtd.data["projects"];
                for(int i = (int)projs.size() - 1; i >= 0; --i)
                    if(projs[i].asString() == name) projs.elements.erase(projs.elements.begin() + i);
                auto &tasks = g_gtd.data["tasks"];
                for(int i = 0; i < (int)tasks.size(); ++i)
                    if(tasks[i]["project"].asString() == name) tasks[i].set("project", "");
                g_gtd.projectDrill = -1;
            }
            break;
        case GtdConfirm::Context:
            if(!g_gtd.renameTarget.empty()) {
                auto &arr = g_gtd.data["contexts"];
                for(int i = (int)arr.size() - 1; i >= 0; --i)
                    if(arr[i].asString() == g_gtd.renameTarget) arr.elements.erase(arr.elements.begin() + i);
                auto &tasks = g_gtd.data["tasks"];
                for(int i = 0; i < (int)tasks.size(); ++i)
                    if(tasks[i]["context"].asString() == g_gtd.renameTarget) tasks[i].set("context", "");
            }
            break;
        case GtdConfirm::Tag:
            if(!g_gtd.renameTarget.empty()) {
                auto &arr = g_gtd.data["tags"];
                for(int i = (int)arr.size() - 1; i >= 0; --i)
                    if(arr[i].asString() == g_gtd.renameTarget) arr.elements.erase(arr.elements.begin() + i);
                auto &tasks = g_gtd.data["tasks"];
                for(int i = 0; i < (int)tasks.size(); ++i) {
                    auto &tt = tasks[i]["tags"];
                    if(!tt.isArray()) continue;
                    JsonValue kept = JsonValue::array();
                    for(int j = 0; j < (int)tt.size(); ++j)
                        if(tt[j].asString() != g_gtd.renameTarget) kept.pushBack(tt[j]);
                    tasks[i].set("tags", kept);
                }
            }
            break;
        case GtdConfirm::ArchiveMonth:
            if(g_gtd.archiveSel >= 0 && g_gtd.archiveSel < (int)g_gtd.archiveMonths.size()) {
                std::string path = gtd_archive_dir() + "/" + g_gtd.archiveMonths[g_gtd.archiveSel] + ".json";
                remove(path.c_str());
                g_gtd.archiveMonths.erase(g_gtd.archiveMonths.begin() + g_gtd.archiveSel);
                if(g_gtd.archiveSel >= (int)g_gtd.archiveMonths.size())
                    g_gtd.archiveSel = (int)g_gtd.archiveMonths.size() - 1;
                if(g_gtd.archiveSel < 0) g_gtd.archiveSel = 0;
            }
            break;
        default: break;
    }
    g_gtd.confirm = GtdConfirm::None;
    gtd_save();
    gtd_rebuild();
}

static void gtd_open_detail() {
    if(g_gtd.sel < 0 || g_gtd.sel >= (int)g_gtd.filtered.size()) return;
    g_gtd.detailIdx = g_gtd.filtered[g_gtd.sel];
    g_gtd.detailField = 0;
    g_gtd.mode = GtdMode::Detail;
}

static void gtd_begin_confirm(const std::string &title, const std::string &action, GtdConfirm kind,
                              GtdMode ret = GtdMode::List) {
    g_gtd.confirmTitle = title;
    g_gtd.confirmAction = action;
    g_gtd.confirm = kind;
    g_gtd.confirmReturn = ret;
    g_gtd.mode = GtdMode::Confirm;
}

static void gtd_cycle_view(int dir) {
    g_gtd.view = (g_gtd.view + dir + 5) % 5;
    g_gtd.sel = 0;
    g_gtd.scroll = 0;
    g_gtd.projectDrill = -1;
    g_gtd.folded.clear();
    g_gtd.multiSel.clear();
    g_gtd.multiAnchor = -1;
    gtd_rebuild();
}

static void handle_gtd(int key) {
    // ── 文本输入类模式 ────────────────────────────────────────────────
    if(g_gtd.mode == GtdMode::Add || g_gtd.mode == GtdMode::AddProject ||
       g_gtd.mode == GtdMode::AddContext || g_gtd.mode == GtdMode::AddTag) {
        if(key == KEY_CTRL_ENTER) key = '\n';
        if(gtd_input_key(key)) return;
        if(key == 27) {
            g_gtd.mode = GtdMode::List;
            g_gtd.pendingParent.clear();
            g_gtd.pendingProject.clear();
            render();
            return;
        }
        if(key == '\n' || key == '\r') {
            std::string text = g_gtd.input ? lv_textarea_get_text(g_gtd.input) : "";
            if(!text.empty() && utf8_valid(text)) {
                if(g_gtd.mode == GtdMode::AddProject) {
                    gtd_remember_project(text);
                } else if(g_gtd.mode == GtdMode::AddContext) {
                    gtd_remember_named("contexts", text);
                } else if(g_gtd.mode == GtdMode::AddTag) {
                    gtd_remember_named("tags", text);
                } else {
                    std::string status = g_gtd.view == 1 ? "doing" : (g_gtd.view == 2 ? "waiting" : "todo");
                    JsonValue t = gtd_new_task(text, status, g_gtd.pendingParent, g_gtd.pendingProject);
                    auto &tasks = g_gtd.data["tasks"];
                    if(g_gtd.insertAfter >= 0 && g_gtd.insertAfter < (int)tasks.size())
                        tasks.elements.insert(tasks.elements.begin() + g_gtd.insertAfter + 1, t);
                    else
                        tasks.pushBack(t);
                    if(!g_gtd.pendingProject.empty()) gtd_remember_project(g_gtd.pendingProject);
                }
                gtd_save();
            }
            g_gtd.mode = GtdMode::List;
            g_gtd.pendingParent.clear();
            g_gtd.pendingProject.clear();
            g_gtd.insertAfter = -1;
            gtd_rebuild();
            render();
            return;
        }
        return;
    }

    if(g_gtd.mode == GtdMode::Filter) {
        if(gtd_input_key(key)) return;
        if(key == 27) {
            g_gtd.filterText.clear();
            g_gtd.mode = GtdMode::List;
            gtd_rebuild();
            render();
            return;
        }
        if(key == '\n' || key == '\r') {
            g_gtd.filterText = g_gtd.input ? lv_textarea_get_text(g_gtd.input) : "";
            g_gtd.mode = GtdMode::List;
            g_gtd.sel = 0;
            g_gtd.scroll = 0;
            gtd_rebuild();
            render();
            return;
        }
        return;
    }

    if(g_gtd.mode == GtdMode::Rename || g_gtd.mode == GtdMode::RenameProject ||
       g_gtd.mode == GtdMode::RenameContext || g_gtd.mode == GtdMode::RenameTag) {
        if(gtd_input_key(key)) return;
        GtdMode back = g_gtd.mode == GtdMode::RenameProject ? GtdMode::List
                       : (g_gtd.mode == GtdMode::RenameContext ? GtdMode::ContextMgr
                                                               : GtdMode::TagMgr);
        if(key == 27) {
            g_gtd.mode = back;
            render();
            return;
        }
        if(key == '\n' || key == '\r') {
            std::string text = g_gtd.input ? lv_textarea_get_text(g_gtd.input) : "";
            if(!text.empty() && utf8_valid(text)) {
                if(g_gtd.mode == GtdMode::Rename) {
                    if(g_gtd.detailIdx >= 0 && g_gtd.detailIdx < (int)g_gtd.data["tasks"].size())
                        g_gtd.data["tasks"][g_gtd.detailIdx].set("title", text);
                } else if(g_gtd.mode == GtdMode::RenameProject) {
                    if(g_gtd.projectDrill >= 0 && g_gtd.projectDrill < (int)g_gtd.projectList.size()) {
                        std::string old = g_gtd.projectList[g_gtd.projectDrill];
                        auto &projs = g_gtd.data["projects"];
                        for(int i = 0; i < (int)projs.size(); ++i)
                            if(projs[i].asString() == old) projs[i] = JsonValue(text);
                        auto &tasks = g_gtd.data["tasks"];
                        for(int i = 0; i < (int)tasks.size(); ++i)
                            if(tasks[i]["project"].asString() == old) tasks[i].set("project", text);
                    }
                } else {
                    const char *arrKey = g_gtd.mode == GtdMode::RenameContext ? "contexts" : "tags";
                    const char *taskKey = g_gtd.mode == GtdMode::RenameContext ? "context" : nullptr;
                    std::string old = g_gtd.renameTarget;
                    auto &arr = g_gtd.data[arrKey];
                    for(int i = 0; i < (int)arr.size(); ++i)
                        if(arr[i].asString() == old) arr[i] = JsonValue(text);
                    auto &tasks = g_gtd.data["tasks"];
                    for(int i = 0; i < (int)tasks.size(); ++i) {
                        if(taskKey) {
                            if(tasks[i][taskKey].asString() == old) tasks[i].set(taskKey, text);
                        } else {
                            auto &tt = tasks[i]["tags"];
                            if(!tt.isArray()) continue;
                            for(int j = 0; j < (int)tt.size(); ++j)
                                if(tt[j].asString() == old) tt[j] = JsonValue(text);
                        }
                    }
                }
                gtd_save();
            }
            g_gtd.mode = back;
            if(back == GtdMode::List) gtd_rebuild();
            render();
            return;
        }
        return;
    }

    if(g_gtd.mode == GtdMode::Note) {
        if(key == KEY_CTRL_ENTER || key == 27) {
            if(key == KEY_CTRL_ENTER && g_gtd.detailIdx >= 0 &&
               g_gtd.detailIdx < (int)g_gtd.data["tasks"].size()) {
                g_gtd.data["tasks"][g_gtd.detailIdx].set(
                    "note", g_gtd.input ? lv_textarea_get_text(g_gtd.input) : "");
                gtd_save();
            }
            g_gtd.mode = GtdMode::Detail;
            render();
            return;
        }
        gtd_input_key(key);
        return;
    }

    // ── 弹窗类模式 ────────────────────────────────────────────────────
    if(g_gtd.mode == GtdMode::Picker) {
        int n = (int)g_gtd.pickerOpts.size();
        if(key == 27 || key == 'q') { g_gtd.mode = GtdMode::Detail; render(); return; }
        if(key == KEY_UP || key == 'k') { if(g_gtd.pickerSel > 0) g_gtd.pickerSel--; render(); return; }
        if(key == KEY_DOWN || key == 'j') { if(g_gtd.pickerSel < n - 1) g_gtd.pickerSel++; render(); return; }
        if(key == ' ' && k_gtd_fields[g_gtd.pickerField].type == 'g') {
            if(g_gtd.pickerToggled.count(g_gtd.pickerSel)) g_gtd.pickerToggled.erase(g_gtd.pickerSel);
            else g_gtd.pickerToggled.insert(g_gtd.pickerSel);
            render();
            return;
        }
        if(key == '\n' || key == '\r') {
            gtd_picker_commit();
            g_gtd.mode = GtdMode::Detail;
            render();
            return;
        }
        return;
    }

    if(g_gtd.mode == GtdMode::Calendar) {
        if(key == 27 || key == 'q') { g_gtd.mode = GtdMode::Detail; render(); return; }
        if(key == 'c' || key == 'C') {
            gtd_calendar_commit(true);
            g_gtd.mode = GtdMode::Detail;
            render();
            return;
        }
        if(key == '\n' || key == '\r') {
            gtd_calendar_commit(false);
            g_gtd.mode = GtdMode::Detail;
            render();
            return;
        }
        int days = gtd_days_in_month(g_gtd.calYear, g_gtd.calMonth);
        if(key == KEY_LEFT) { if(g_gtd.calSelDay > 1) g_gtd.calSelDay--; }
        else if(key == KEY_RIGHT) { if(g_gtd.calSelDay < days) g_gtd.calSelDay++; }
        else if(key == KEY_UP) { g_gtd.calSelDay -= 7; }
        else if(key == KEY_DOWN) { g_gtd.calSelDay += 7; }
        else if(key == KEY_PAGE_UP || key == 'h') {
            if(--g_gtd.calMonth < 1) { g_gtd.calMonth = 12; g_gtd.calYear--; }
        } else if(key == KEY_PAGE_DOWN || key == 'l') {
            if(++g_gtd.calMonth > 12) { g_gtd.calMonth = 1; g_gtd.calYear++; }
        }
        days = gtd_days_in_month(g_gtd.calYear, g_gtd.calMonth);
        if(g_gtd.calSelDay < 1) g_gtd.calSelDay = 1;
        if(g_gtd.calSelDay > days) g_gtd.calSelDay = days;
        render();
        return;
    }

    if(g_gtd.mode == GtdMode::Confirm) {
        if(key == '\n' || key == '\r') {
            GtdMode ret = g_gtd.confirmReturn;
            gtd_exec_confirm();
            g_gtd.mode = ret;
            render();
            return;
        }
        if(key == 27 || key == 'q') {
            g_gtd.confirm = GtdConfirm::None;
            g_gtd.mode = g_gtd.confirmReturn;
            render();
            return;
        }
        return;
    }

    if(g_gtd.mode == GtdMode::Help) {
        int n = (int)(sizeof(k_gtd_help) / sizeof(k_gtd_help[0]));
        if(key == KEY_UP || key == 'k') { if(g_gtd.helpScroll > 0) g_gtd.helpScroll--; render(); return; }
        if(key == KEY_DOWN || key == 'j') { if(g_gtd.helpScroll < n - 1) g_gtd.helpScroll++; render(); return; }
        g_gtd.mode = g_gtd.helpPrev;
        render();
        return;
    }

    if(g_gtd.mode == GtdMode::Summary) {
        if(key == KEY_UP || key == 'k') { if(g_gtd.summaryScroll > 0) g_gtd.summaryScroll--; render(); return; }
        if(key == KEY_DOWN || key == 'j') { g_gtd.summaryScroll++; render(); return; }
        g_gtd.mode = g_gtd.summaryPrev;
        render();
        return;
    }

    if(g_gtd.mode == GtdMode::Archive) {
        if(key == 27 || key == 'q') {
            if(g_gtd.archiveBrowsing) g_gtd.archiveBrowsing = false;
            else g_gtd.mode = GtdMode::List;
            render();
            return;
        }
        if(key == KEY_UP || key == 'k') {
            if(g_gtd.archiveBrowsing) { if(g_gtd.archiveViewSel > 0) g_gtd.archiveViewSel--; }
            else if(g_gtd.archiveSel > 0) g_gtd.archiveSel--;
            render();
            return;
        }
        if(key == KEY_DOWN || key == 'j') {
            if(g_gtd.archiveBrowsing) {
                if(g_gtd.archiveViewSel < (int)g_gtd.archiveTasks.size() - 1) g_gtd.archiveViewSel++;
            } else if(g_gtd.archiveSel < (int)g_gtd.archiveMonths.size() - 1) g_gtd.archiveSel++;
            render();
            return;
        }
        if(key == '\n' || key == '\r') {
            if(!g_gtd.archiveBrowsing && g_gtd.archiveSel >= 0 &&
               g_gtd.archiveSel < (int)g_gtd.archiveMonths.size()) {
                g_gtd.archiveViewMonth = g_gtd.archiveMonths[g_gtd.archiveSel];
                gtd_load_archive_month(g_gtd.archiveViewMonth);
                g_gtd.archiveBrowsing = true;
                g_gtd.archiveViewSel = 0;
            }
            render();
            return;
        }
        if((key == 'd' || key == 'D') && !g_gtd.archiveBrowsing && !g_gtd.archiveMonths.empty()) {
            gtd_begin_confirm("删除归档", g_gtd.archiveMonths[g_gtd.archiveSel] + " 的全部任务",
                              GtdConfirm::ArchiveMonth, GtdMode::Archive);
            render();
            return;
        }
        if(key == '?' || key == 'h') {
            g_gtd.helpScroll = 0;
            g_gtd.helpPrev = GtdMode::Archive;
            g_gtd.mode = GtdMode::Help;
            render();
            return;
        }
        return;
    }

    if(g_gtd.mode == GtdMode::ContextMgr || g_gtd.mode == GtdMode::TagMgr) {
        bool isCtx = g_gtd.mode == GtdMode::ContextMgr;
        auto &list = isCtx ? g_gtd.contextList : g_gtd.tagList;
        int &sel = isCtx ? g_gtd.ctxSel : g_gtd.tagSel;
        if(key == 27 || key == 'q') { g_gtd.mode = GtdMode::List; render(); return; }
        if(key == KEY_UP || key == 'k') { if(sel > 0) sel--; render(); return; }
        if(key == KEY_DOWN || key == 'j') { if(sel < (int)list.size() - 1) sel++; render(); return; }
        if((key == 'a' || key == 'A')) {
            g_gtd.mode = isCtx ? GtdMode::AddContext : GtdMode::AddTag;
            render();
            return;
        }
        if((key == 'r' || key == 'R') && sel >= 0 && sel < (int)list.size()) {
            g_gtd.renameTarget = list[sel];
            g_gtd.mode = isCtx ? GtdMode::RenameContext : GtdMode::RenameTag;
            render();
            return;
        }
        if((key == 'd' || key == 'D') && sel >= 0 && sel < (int)list.size()) {
            g_gtd.renameTarget = list[sel];
            gtd_begin_confirm(isCtx ? "删除情境" : "删除标签",
                              (isCtx ? "@" : "#") + list[sel], isCtx ? GtdConfirm::Context : GtdConfirm::Tag,
                              g_gtd.mode);
            render();
            return;
        }
        return;
    }

    // ── 详情模式 ─────────────────────────────────────────────────────
    if(g_gtd.mode == GtdMode::Detail) {
        if(g_gtd.detailIdx < 0 || g_gtd.detailIdx >= (int)g_gtd.data["tasks"].size()) {
            g_gtd.mode = GtdMode::List;
            render();
            return;
        }
        if(key == 27 || key == 'q') { g_gtd.mode = GtdMode::List; g_gtd.detailIdx = -1; render(); return; }
        if(key == KEY_UP || key == 'k') { if(g_gtd.detailField > 0) g_gtd.detailField--; render(); return; }
        if(key == KEY_DOWN || key == 'j') {
            if(g_gtd.detailField < k_gtd_field_count - 1) g_gtd.detailField++;
            render();
            return;
        }
        if(key == '?' || key == 'h') { g_gtd.helpScroll = 0; g_gtd.helpPrev = GtdMode::Detail; g_gtd.mode = GtdMode::Help; render(); return; }
        if(key == 's' || key == 'S') { g_gtd.summaryScroll = 0; g_gtd.summaryPrev = GtdMode::Detail; g_gtd.mode = GtdMode::Summary; render(); return; }
        if(key == 'd' || key == 'D') {
            gtd_begin_confirm("删除任务", g_gtd.data["tasks"][g_gtd.detailIdx]["title"].asString(),
                              GtdConfirm::Task, GtdMode::List);
            render();
            return;
        }
        if(key == ' ') {
            gtd_cycle_status(g_gtd.data["tasks"][g_gtd.detailIdx]);
            gtd_save();
            render();
            return;
        }
        if(key == '\n' || key == '\r') {
            const GtdField &f = k_gtd_fields[g_gtd.detailField];
            if(f.type == 'p' || f.type == 't' || f.type == 'j' || f.type == 'c' || f.type == 'g') {
                gtd_open_picker(g_gtd.detailField);
                render();
                return;
            }
            if(f.type == 'd') { gtd_open_calendar(); render(); return; }
            if(f.type == 's') { g_gtd.mode = GtdMode::Rename; render(); return; }
            if(f.type == 'm') { g_gtd.mode = GtdMode::Note; render(); return; }
            if(f.type == 'n') {
                auto &task = g_gtd.data["tasks"][g_gtd.detailIdx];
                int p = task["progress"].asInt(0);
                p = p >= 100 ? 0 : (p / 10 + 1) * 10;
                task.set("progress", p);
                gtd_save();
                render();
                return;
            }
            return;
        }
        return;
    }

    if(g_gtd.mode != GtdMode::List) return;

    // ── 列表模式 ─────────────────────────────────────────────────────
    bool projectList = g_gtd.view == 3 && g_gtd.projectDrill < 0;
    if(key == 27 || key == 'q') {
        if(!g_gtd.multiSel.empty()) {
            g_gtd.multiSel.clear();
            g_gtd.multiAnchor = -1;
        } else if(g_gtd.view == 3 && g_gtd.projectDrill >= 0) {
            g_gtd.projectDrill = -1;
            g_gtd.sel = 0;
            g_gtd.scroll = 0;
            g_gtd.folded.clear();
            gtd_rebuild();
        } else {
            goto_screen(Screen::Main);
            return;
        }
        render();
        return;
    }
    if(key >= '1' && key <= '5') {
        g_gtd.view = key - '1';
        g_gtd.sel = 0;
        g_gtd.scroll = 0;
        g_gtd.projectDrill = -1;
        g_gtd.folded.clear();
        g_gtd.multiSel.clear();
        g_gtd.multiAnchor = -1;
        gtd_rebuild();
        render();
        return;
    }
    if(key == KEY_LEFT) { gtd_cycle_view(-1); render(); return; }
    if(key == KEY_RIGHT) { gtd_cycle_view(1); render(); return; }
    if(key == KEY_SHIFT_DOWN || key == KEY_SHIFT_UP) {
        int n = projectList ? (int)g_gtd.projectList.size() : (int)g_gtd.filtered.size();
        if(key == KEY_SHIFT_DOWN && g_gtd.sel < n - 1) {
            if(g_gtd.multiAnchor < 0) g_gtd.multiAnchor = g_gtd.sel;
            g_gtd.sel++;
        } else if(key == KEY_SHIFT_UP && g_gtd.sel > 0) {
            if(g_gtd.multiAnchor < 0) g_gtd.multiAnchor = g_gtd.sel;
            g_gtd.sel--;
        }
        g_gtd.multiSel.clear();
        int a = std::min(g_gtd.multiAnchor, g_gtd.sel);
        int b = std::max(g_gtd.multiAnchor, g_gtd.sel);
        if(projectList) {
            for(int i = a; i <= b && i < (int)g_gtd.projectList.size(); ++i)
                g_gtd.multiSel.insert(g_gtd.projectList[i]);
        } else {
            auto &tasks = g_gtd.data["tasks"];
            for(int i = a; i <= b && i < (int)g_gtd.filtered.size(); ++i)
                g_gtd.multiSel.insert(tasks[g_gtd.filtered[i]]["id"].asString());
        }
        render();
        return;
    }
    if(key == KEY_UP || key == KEY_DOWN) {
        g_gtd.multiSel.clear();
        g_gtd.multiAnchor = -1;
        int n = projectList ? (int)g_gtd.projectList.size() : (int)g_gtd.filtered.size();
        if(key == KEY_UP && g_gtd.sel > 0) g_gtd.sel--;
        if(key == KEY_DOWN && g_gtd.sel < n - 1) g_gtd.sel++;
        render();
        return;
    }
    if(key == '\t') {
        g_gtd.view = (g_gtd.view + 1) % 5;
        g_gtd.sel = 0;
        g_gtd.scroll = 0;
        g_gtd.projectDrill = -1;
        g_gtd.folded.clear();
        gtd_rebuild();
        render();
        return;
    }
    if(key == '?') {
        g_gtd.helpScroll = 0;
        g_gtd.helpPrev = GtdMode::List;
        g_gtd.mode = GtdMode::Help;
        render();
        return;
    }
    if(key == 'z' || key == 'Z') {
        if(gtd_in_project_drill()) {
            if(key == 'Z') {
                if((int)g_gtd.folded.size() < (int)g_gtd.treeOrder.size()) {
                    for(int i = 0; i < (int)g_gtd.treeDepth.size(); ++i)
                        if(gtd_has_children(i)) g_gtd.folded.insert(i);
                } else {
                    g_gtd.folded.clear();
                }
            } else if(g_gtd.sel < (int)g_gtd.visPos.size()) {
                int pos = g_gtd.visPos[g_gtd.sel];
                if(gtd_has_children(pos)) {
                    if(g_gtd.folded.count(pos)) g_gtd.folded.erase(pos);
                    else g_gtd.folded.insert(pos);
                }
            }
            gtd_rebuild_visible();
            gtd_clamp_sel();
        }
        render();
        return;
    }
    if(key == '/') {
        if(!g_gtd.filterText.empty()) {
            g_gtd.filterText.clear();
            gtd_rebuild();
            render();
            return;
        }
        g_gtd.mode = GtdMode::Filter;
        render();
        return;
    }
    if(key == 'c' || key == 'C') {
        gtd_build_context_list();
        g_gtd.ctxSel = 0;
        g_gtd.mode = GtdMode::ContextMgr;
        render();
        return;
    }
    if(key == 't' || key == 'T') {
        gtd_build_tag_list();
        g_gtd.tagSel = 0;
        g_gtd.mode = GtdMode::TagMgr;
        render();
        return;
    }
    if(key == 'A') {
        ensure_dir_path(gtd_archive_dir());
        gtd_load_archive_months();
        g_gtd.archiveSel = 0;
        g_gtd.archiveBrowsing = false;
        g_gtd.mode = GtdMode::Archive;
        render();
        return;
    }
    if(key == 'E') {
        std::string path = g_settings.journal_dir() + "/gtd-export.md";
        ensure_dir_path(g_settings.journal_dir());
        g_gtd.notice = safe_write_file(path, gtd_export_md()) ? "已导出 " + path : "导出失败";
        render();
        return;
    }
    if((key == 's' || key == 'S') && !projectList && !g_gtd.filtered.empty()) {
        g_gtd.summaryScroll = 0;
        g_gtd.summaryPrev = GtdMode::List;
        g_gtd.mode = GtdMode::Summary;
        render();
        return;
    }
    if((key == 'n' || key == 'N') && g_gtd.view == 3 && g_gtd.projectDrill < 0) {
        g_gtd.mode = GtdMode::AddProject;
        render();
        return;
    }
    if((key == 'r' || key == 'R') && g_gtd.view == 3 && g_gtd.projectDrill < 0) {
        if(g_gtd.sel >= 0 && g_gtd.sel < (int)g_gtd.projectList.size()) {
            g_gtd.projectDrill = g_gtd.sel;
            g_gtd.renameTarget = g_gtd.projectList[g_gtd.sel];
            g_gtd.mode = GtdMode::RenameProject;
            render();
            return;
        }
    }
    if((key == 'd' || key == 'D') && g_gtd.view == 3 && g_gtd.projectDrill < 0) {
        if(g_gtd.sel >= 0 && g_gtd.sel < (int)g_gtd.projectList.size()) {
            g_gtd.projectDrill = g_gtd.sel;
            gtd_begin_confirm("删除项目", g_gtd.projectList[g_gtd.sel], GtdConfirm::Project);
            render();
            return;
        }
    }
    if(key == '\n' || key == '\r') {
        if(projectList) {
            if(g_gtd.sel >= 0 && g_gtd.sel < (int)g_gtd.projectList.size()) {
                g_gtd.projectDrill = g_gtd.sel;
                g_gtd.sel = 0;
                g_gtd.scroll = 0;
                g_gtd.folded.clear();
                gtd_rebuild();
            }
        } else {
            gtd_open_detail();
        }
        render();
        return;
    }
    if(projectList) { render(); return; }

    if(key == 'a' || key == 'A') {
        g_gtd.pendingParent.clear();
        g_gtd.insertAfter = -1;
        g_gtd.pendingProject = gtd_in_project_drill() ? g_gtd.projectList[g_gtd.projectDrill] : std::string();
        g_gtd.mode = GtdMode::Add;
        render();
        return;
    }
    if((key == 'i' || key == 'I') && !g_gtd.filtered.empty()) {
        int idx = g_gtd.filtered[g_gtd.sel];
        g_gtd.pendingParent = g_gtd.data["tasks"][idx]["id"].asString();
        g_gtd.insertAfter = idx;
        g_gtd.pendingProject = gtd_in_project_drill() ? g_gtd.projectList[g_gtd.projectDrill]
                                                      : g_gtd.data["tasks"][idx]["project"].asString();
        g_gtd.mode = GtdMode::Add;
        render();
        return;
    }
    if((key == 'r' || key == 'R') && !g_gtd.filtered.empty()) {
        g_gtd.detailIdx = g_gtd.filtered[g_gtd.sel];
        g_gtd.mode = GtdMode::Rename;
        render();
        return;
    }
    if((key == 'd' || key == 'D') && !g_gtd.filtered.empty()) {
        if(!g_gtd.multiSel.empty()) {
            gtd_begin_confirm("批量删除", std::to_string((int)g_gtd.multiSel.size()) + " 个任务", GtdConfirm::Tasks);
        } else {
            g_gtd.detailIdx = g_gtd.filtered[g_gtd.sel];
            gtd_begin_confirm("删除任务", g_gtd.data["tasks"][g_gtd.detailIdx]["title"].asString(),
                              GtdConfirm::Task);
        }
        render();
        return;
    }
    if(key == ' ' && !g_gtd.filtered.empty()) {
        gtd_cycle_status(g_gtd.data["tasks"][g_gtd.filtered[g_gtd.sel]]);
        gtd_save();
        gtd_rebuild();
        render();
        return;
    }
    if(!g_gtd.filtered.empty() && g_gtd.view != 4) {
        auto &tasks = g_gtd.data["tasks"];
        int cur = g_gtd.filtered[g_gtd.sel];
        if((key == 'j' || key == 'J') && g_gtd.sel > 0) {
            int above = g_gtd.filtered[g_gtd.sel - 1];
            std::swap(tasks.elements[cur], tasks.elements[above]);
            g_gtd.sel--;
            gtd_save();
            gtd_rebuild();
        } else if((key == 'k' || key == 'K') && g_gtd.sel < (int)g_gtd.filtered.size() - 1) {
            int below = g_gtd.filtered[g_gtd.sel + 1];
            std::swap(tasks.elements[cur], tasks.elements[below]);
            g_gtd.sel++;
            gtd_save();
            gtd_rebuild();
        } else if(key == 'h' || key == 'H') {
            // 升一级:认祖父当爹。已经是顶层(parent 为空)就什么都不做。
            std::string pid = tasks[cur]["parent"].asString();
            if(!pid.empty()) {
                std::string gid;
                for(int i = 0; i < (int)tasks.size(); ++i)
                    if(tasks[i]["id"].asString() == pid) { gid = tasks[i]["parent"].asString(); break; }
                std::string id = tasks[cur]["id"].asString();
                tasks[cur].set("parent", gid);
                gtd_save();
                gtd_rebuild();
                gtd_reselect(id);
            }
        } else if(key == 'l' || key == 'L') {
            // 降一级:认「上一个同层兄弟」当爹,不是上一「行」。上一行可能是自己的
            // 孩子或者更深的节点,认它当爹深度会一次跳好几级。
            int d = g_gtd.sel < (int)g_gtd.depth.size() ? g_gtd.depth[g_gtd.sel] : 0;
            int sib = -1;
            for(int i = g_gtd.sel - 1; i >= 0; --i) {
                if(g_gtd.depth[i] < d) break;  // 走到更浅的一层,说明上面没有同层兄弟了
                if(g_gtd.depth[i] == d) { sib = g_gtd.filtered[i]; break; }
            }
            if(sib >= 0) {
                std::string id = tasks[cur]["id"].asString();
                tasks[cur].set("parent", tasks[sib]["id"].asString());
                gtd_save();
                gtd_rebuild();
                gtd_reselect(id);
            }
        }
    }
    render();
}

static bool outline_input_key(int key, bool multiline) {
    if(!g_ol.input) return false;
    if(key == KEY_IME_TOGGLE) {
        g_linux_ime.toggle();
        update_ime_bar();
        return true;
    }
    std::string ime_out;
    if(g_linux_ime.handle_key(key, ime_out)) {
        if(!ime_out.empty()) lv_textarea_add_text(g_ol.input, ime_out.c_str());
        update_ime_bar();
        return true;
    }
    if(key == KEY_LEFT) { lv_textarea_cursor_left(g_ol.input); return true; }
    if(key == KEY_RIGHT) { lv_textarea_cursor_right(g_ol.input); return true; }
    if(key == KEY_UP) { if(multiline) lv_textarea_cursor_up(g_ol.input); return true; }
    if(key == KEY_DOWN) { if(multiline) lv_textarea_cursor_down(g_ol.input); return true; }
    if(key == KEY_HOME) { lv_textarea_set_cursor_pos(g_ol.input, 0); return true; }
    if(key == KEY_END) { lv_textarea_set_cursor_pos(g_ol.input, LV_TEXTAREA_CURSOR_LAST); return true; }
    if(key == 8) { lv_textarea_delete_char(g_ol.input); return true; }
    if(key == 127) { lv_textarea_delete_char_forward(g_ol.input); return true; }
    if(key == '\n' || key == '\r') {
        if(multiline) { lv_textarea_add_char(g_ol.input, '\n'); return true; }
        return false;
    }
    if(key >= 32 && key < 127) { lv_textarea_add_char(g_ol.input, (uint32_t)key); return true; }
    return false;
}

static std::string outline_input_text() {
    return g_ol.input ? lv_textarea_get_text(g_ol.input) : "";
}

static void outline_open_project(const std::string &name) {
    outline_load_project(name);
    outline_rebuild_filter();
    g_ol.mode = OutlineMode::Browse;
    g_ol.sel = 0;
    g_ol.scroll = 0;
    g_ol.folded.clear();
}

static void outline_back_to_projects() {
    g_ol.mode = OutlineMode::Projects;
    g_ol.scroll = 0;
    outline_list_projects();
    g_ol.sel = 0;
    for(int i = 0; i < (int)g_ol.projects.size(); ++i)
        if(g_ol.projects[i] == g_ol.project) { g_ol.sel = i; break; }
}

// 明细化路径:把标题变成同名内容文件,交给编辑器打开。
static void outline_edit_contents(int idx) {
    auto &nodes = outline_nodes();
    if(idx < 0 || idx >= (int)nodes.size()) return;
    std::string file = nodes[idx]["file"].asString();
    if(file.empty()) {
        file = outline_safe_filename(nodes[idx]["title"].asString());
        nodes[idx].set("file", file);
        outline_save();
    }
    g_ol.editPath = outline_ensure_content_file(file);
    clear_template_session();
    g_prompt.clear();
    g_quick_slot = -1;
    g_file_edit_path.clear();
    g_edit_file.clear();
    goto_screen(Screen::Editor);
}

static void outline_commit_input() {
    std::string text = outline_input_text();
    OutlineMode m = g_ol.mode;
    if(m == OutlineMode::AddProject) {
        if(!text.empty() && utf8_valid(text) && safe_project_name(text)) {
            ensure_dir_path(outline_project_dir(text));
            JsonValue data = JsonValue::object();
            data.set("nodes", JsonValue::array());
            data.set("bookmarks", JsonValue::array());
            data.set("tags", JsonValue::array());
            JsonValue::saveToFile(outline_project_file(text), data);
            g_ol.project = text;
            outline_open_project(text);
        } else {
            g_ol.mode = g_ol.project.empty() ? OutlineMode::Projects : OutlineMode::Browse;
        }
    } else if(m == OutlineMode::AddHeading || m == OutlineMode::AddSub) {
        if(!text.empty() && utf8_valid(text)) {
            auto &nodes = outline_nodes();
            int level = g_ol.pendingLevel;
            int cur = outline_cur_node();
            if(m == OutlineMode::AddSub && cur >= 0) level = nodes[cur]["level"].asInt(0) + 1;
            JsonValue node = JsonValue::object();
            node.set("id", make_id());
            node.set("title", text);
            node.set("level", level);
            node.set("file", "");
            node.set("note", "");
            node.set("keywords", "");
            node.set("status", "draft");
            node.set("tags", JsonValue::array());
            int newIdx;
            if(g_ol.insertAfter >= 0 && g_ol.insertAfter < (int)nodes.size()) {
                nodes.elements.insert(nodes.elements.begin() + g_ol.insertAfter + 1, node);
                newIdx = g_ol.insertAfter + 1;
            } else {
                nodes.pushBack(node);
                newIdx = (int)nodes.size() - 1;
            }
            outline_save();
            outline_rebuild_filter();
            for(int i = 0; i < (int)g_ol.filtered.size(); ++i)
                if(g_ol.filtered[i] == newIdx) { g_ol.sel = i; break; }
        }
        g_ol.insertAfter = -1;
        g_ol.mode = OutlineMode::Browse;
    } else if(m == OutlineMode::EditText) {
        int idx = g_ol.editIdx;
        auto &nodes = outline_nodes();
        if(idx >= 0 && idx < (int)nodes.size()) {
            if(g_ol.editingTitle) nodes[idx].set("title", text);
            else if(g_ol.editingKeyword) nodes[idx].set("keywords", text);
            else nodes[idx].set("note", text);
            outline_save();
        }
        g_ol.detailIdx = idx;
        g_ol.mode = OutlineMode::Detail;
    } else if(m == OutlineMode::AddTag || m == OutlineMode::RenameTag) {
        std::string name = text;
        if(!name.empty() && name[0] == '#') name = name.substr(1);
        if(!name.empty()) {
            if(m == OutlineMode::AddTag) {
                g_ol.data["tags"].pushBack(name);
            } else {
                auto &arr = g_ol.data["tags"];
                for(int i = 0; i < (int)arr.size(); ++i)
                    if(arr[i].asString() == g_ol.renameTag) arr.elements[i] = JsonValue(name);
                auto &nodes = outline_nodes();
                for(int i = 0; i < (int)nodes.size(); ++i) {
                    auto &tt = nodes[i]["tags"];
                    if(tt.isArray())
                        for(int j = 0; j < (int)tt.size(); ++j)
                            if(tt[j].asString() == g_ol.renameTag) tt.elements[j] = JsonValue(name);
                }
            }
            outline_save();
            outline_build_tags();
        }
        g_ol.mode = OutlineMode::TagMgr;
    }
    g_ol.editBuf.clear();
    render();
}

static void outline_open_picker(int field) {
    g_ol.pickerVal.clear();
    g_ol.pickerDisp.clear();
    g_ol.pickerField = field;
    g_ol.pickerSel = 0;
    auto &node = outline_nodes()[g_ol.detailIdx];
    if(field == 1) {
        for(int i = 0; i < k_outline_status_count; ++i) {
            g_ol.pickerVal.push_back(k_outline_status[i]);
            g_ol.pickerDisp.push_back(k_outline_status_disp[i]);
        }
        g_ol.pickerSel = outline_status_index(node["status"].asString("draft"));
    } else if(field == 4) {
        outline_build_tags();
        for(auto &t : g_ol.tagList) {
            g_ol.pickerVal.push_back(t);
            g_ol.pickerDisp.push_back("#" + t);
        }
        g_ol.pickerToggled.clear();
        auto &tt = node["tags"];
        if(tt.isArray())
            for(int i = 0; i < (int)tt.size(); ++i)
                for(int j = 0; j < (int)g_ol.pickerVal.size(); ++j)
                    if(g_ol.pickerVal[j] == tt[i].asString()) { g_ol.pickerToggled.insert(j); break; }
    }
    g_ol.mode = OutlineMode::Picker;
}

static void outline_apply_confirm() {
    auto &nodes = outline_nodes();
    if(g_ol.confirmAction == 1 && g_ol.confirmIdx >= 0 && g_ol.confirmIdx < (int)nodes.size()) {
        outline_remove_file(g_ol.project, nodes[g_ol.confirmIdx]["file"].asString());
        nodes.elements.erase(nodes.elements.begin() + g_ol.confirmIdx);
        outline_save();
        outline_rebuild_filter();
        outline_scroll_into(g_ol.sel, g_ol.scroll, (int)g_ol.filtered.size(), 9);
    } else if(g_ol.confirmAction == 2 && g_ol.confirmIdx >= 0 && g_ol.confirmIdx < (int)g_ol.projects.size()) {
        std::string name = g_ol.projects[g_ol.confirmIdx];
        outline_delete_project_dir(name);
        if(name == g_ol.project) {
            g_ol.project.clear();
            g_ol.data = JsonValue();
            outline_normalize();
        }
        outline_list_projects();
        g_ol.sel = 0;
        g_ol.scroll = 0;
    } else if(g_ol.confirmAction == 3 && g_ol.confirmIdx >= 0 && g_ol.confirmIdx < (int)nodes.size()) {
        outline_remove_file(g_ol.project, nodes[g_ol.confirmIdx]["file"].asString());
        nodes[g_ol.confirmIdx].set("file", "");
        outline_save();
    }
    g_ol.mode = (g_ol.confirmAction == 2) ? OutlineMode::Projects : OutlineMode::Browse;
}

static void handle_outline(int key) {
    // ── 单行文本输入 ─────────────────────────────────────────────────
    if(g_ol.mode == OutlineMode::AddProject || g_ol.mode == OutlineMode::AddHeading ||
       g_ol.mode == OutlineMode::AddSub || g_ol.mode == OutlineMode::EditText ||
       g_ol.mode == OutlineMode::AddTag || g_ol.mode == OutlineMode::RenameTag) {
        OutlineMode m = g_ol.mode;
        if(outline_input_key(key, false)) return;
        if(key == 27) {
            if(m == OutlineMode::AddTag || m == OutlineMode::RenameTag) g_ol.mode = OutlineMode::TagMgr;
            else if(m == OutlineMode::EditText) { g_ol.detailIdx = g_ol.editIdx; g_ol.mode = OutlineMode::Detail; }
            else g_ol.mode = g_ol.project.empty() ? OutlineMode::Projects : OutlineMode::Browse;
            g_ol.insertAfter = -1;
            render();
            return;
        }
        if(key == '\n' || key == '\r') { outline_commit_input(); return; }
        return;
    }

    // ── 筛选 ─────────────────────────────────────────────────────────
    if(g_ol.mode == OutlineMode::Filter) {
        if(key == 27) {
            if(!g_ol.filterText.empty()) { g_ol.filterText.clear(); outline_rebuild_filter(); }
            else g_ol.mode = OutlineMode::Browse;
            render();
            return;
        }
        if(key == KEY_IME_TOGGLE) {
            g_linux_ime.toggle();
            update_ime_bar();
            render();
            return;
        }
        std::string ime_out;
        if(g_linux_ime.handle_key(key, ime_out)) {
            if(!ime_out.empty()) { g_ol.filterText += ime_out; outline_rebuild_filter(); }
            update_ime_bar();
            render();
            return;
        }
        if(key == 8 || key == 127) {
            if(!g_ol.filterText.empty()) {
                size_t len = g_ol.filterText.size();
                while(len > 1 && ((unsigned char)g_ol.filterText[len - 1] & 0xC0) == 0x80) len--;
                g_ol.filterText.erase(len - 1);
                outline_rebuild_filter();
            }
            render();
            return;
        }
        if(key == '\n' || key == '\r') { g_ol.mode = OutlineMode::Browse; render(); return; }
        if(key >= 32 && key < 127) { g_ol.filterText += (char)key; outline_rebuild_filter(); render(); return; }
        render();
        return;
    }

    // ── 选择浮层(状态/标签) ─────────────────────────────────────────
    if(g_ol.mode == OutlineMode::Picker) {
        if(key == 27 || key == 'q' || key == 'Q') { g_ol.mode = OutlineMode::Detail; render(); return; }
        if(key == KEY_UP && g_ol.pickerSel > 0) g_ol.pickerSel--;
        if(key == KEY_DOWN && g_ol.pickerSel < (int)g_ol.pickerVal.size() - 1) g_ol.pickerSel++;
        if(key == '\n' || key == '\r' || key == ' ') {
            if(!g_ol.pickerVal.empty() && g_ol.detailIdx >= 0 && g_ol.detailIdx < (int)outline_nodes().size()) {
                auto &node = outline_nodes()[g_ol.detailIdx];
                if(g_ol.pickerField == 1) {
                    node.set("status", g_ol.pickerVal[g_ol.pickerSel]);
                    outline_save();
                    g_ol.mode = OutlineMode::Detail;
                } else if(g_ol.pickerField == 4) {
                    if(g_ol.pickerToggled.count(g_ol.pickerSel)) g_ol.pickerToggled.erase(g_ol.pickerSel);
                    else g_ol.pickerToggled.insert(g_ol.pickerSel);
                }
            }
        } else if(key == 'y' || key == 'Y') {
            if(g_ol.pickerField == 4 && g_ol.detailIdx >= 0 && g_ol.detailIdx < (int)outline_nodes().size()) {
                JsonValue tags = JsonValue::array();
                for(int idx : g_ol.pickerToggled)
                    if(idx >= 0 && idx < (int)g_ol.pickerVal.size()) tags.pushBack(g_ol.pickerVal[idx]);
                outline_nodes()[g_ol.detailIdx].set("tags", tags);
                outline_save();
                g_ol.mode = OutlineMode::Detail;
            }
        }
        render();
        return;
    }

    // ── 标签管理 ─────────────────────────────────────────────────────
    if(g_ol.mode == OutlineMode::TagMgr) {
        int total = (int)g_ol.tagList.size();
        if(key == 27 || key == 'q' || key == 'Q') { g_ol.mode = OutlineMode::Browse; render(); return; }
        if(key == KEY_UP || key == 'k') { if(g_ol.tagSel > 0) g_ol.tagSel--; }
        if(key == KEY_DOWN || key == 'j') { if(g_ol.tagSel < total - 1) g_ol.tagSel++; }
        if(key == 'a' || key == 'A') { g_ol.editBuf.clear(); g_ol.mode = OutlineMode::AddTag; render(); return; }
        if((key == 'd' || key == 'D') && g_ol.tagSel >= 0 && g_ol.tagSel < total) {
            std::string name = g_ol.tagList[g_ol.tagSel];
            auto &arr = g_ol.data["tags"];
            for(int i = (int)arr.size() - 1; i >= 0; --i)
                if(arr[i].asString() == name) arr.elements.erase(arr.elements.begin() + i);
            auto &nodes = outline_nodes();
            for(int i = 0; i < (int)nodes.size(); ++i) {
                auto &tt = nodes[i]["tags"];
                if(!tt.isArray()) continue;
                for(int j = (int)tt.size() - 1; j >= 0; --j)
                    if(tt[j].asString() == name) tt.elements.erase(tt.elements.begin() + j);
            }
            outline_save();
            outline_build_tags();
            if(g_ol.tagSel >= (int)g_ol.tagList.size()) g_ol.tagSel = (int)g_ol.tagList.size() - 1;
            if(g_ol.tagSel < 0) g_ol.tagSel = 0;
        } else if((key == 'r' || key == 'R') && g_ol.tagSel >= 0 && g_ol.tagSel < total) {
            g_ol.renameTag = g_ol.tagList[g_ol.tagSel];
            g_ol.editBuf = g_ol.renameTag;
            g_ol.mode = OutlineMode::RenameTag;
            render();
            return;
        } else if((key == '\n' || key == '\r') && g_ol.tagSel >= 0 && g_ol.tagSel < total) {
            std::string name = g_ol.tagList[g_ol.tagSel];
            bool found = false;
            for(int i = 0; i < (int)g_ol.filterTags.size(); ++i)
                if(g_ol.filterTags[i] == name) { g_ol.filterTags.erase(g_ol.filterTags.begin() + i); found = true; break; }
            if(!found) g_ol.filterTags.push_back(name);
            outline_rebuild_filter();
        }
        render();
        return;
    }

    // ── 摘要 ─────────────────────────────────────────────────────────
    if(g_ol.mode == OutlineMode::Summary) {
        if(key == 27 || key == 'q' || key == 'Q') { g_ol.mode = OutlineMode::Browse; render(); return; }
        if(key == KEY_UP) { if(g_ol.summaryScroll > 0) g_ol.summaryScroll--; }
        if(key == KEY_DOWN) g_ol.summaryScroll++;
        render();
        return;
    }

    // ── 帮助 ─────────────────────────────────────────────────────────
    if(g_ol.mode == OutlineMode::Help) {
        if(key == 27 || key == 'q' || key == 'Q' || key == '\n' || key == '\r') {
            g_ol.mode = g_ol.helpPrev;
            render();
            return;
        }
        if(key == KEY_UP) { if(g_ol.helpScroll > 0) g_ol.helpScroll--; }
        if(key == KEY_DOWN) g_ol.helpScroll++;
        if(key == KEY_LEFT) g_ol.helpScroll = g_ol.helpScroll > 5 ? g_ol.helpScroll - 5 : 0;
        if(key == KEY_RIGHT) g_ol.helpScroll += 5;
        render();
        return;
    }

    // ── 书签管理 ─────────────────────────────────────────────────────
    if(g_ol.mode == OutlineMode::BookmarkMgr) {
        auto &bm = g_ol.data["bookmarks"];
        int bmCount = bm.isArray() ? (int)bm.size() : 0;
        if(key == 27 || key == 'q' || key == 'Q') { g_ol.mode = OutlineMode::Browse; render(); return; }
        if(key == KEY_UP || key == 'k') { if(g_ol.bmSel > 0) g_ol.bmSel--; }
        if(key == KEY_DOWN || key == 'j') { if(g_ol.bmSel < bmCount - 1) g_ol.bmSel++; }
        if((key == '\n' || key == '\r') && g_ol.bmSel >= 0 && g_ol.bmSel < bmCount) {
            std::string bid = bm[g_ol.bmSel]["id"].asString();
            auto &nodes = outline_nodes();
            for(int i = 0; i < (int)nodes.size(); ++i) {
                if(nodes[i]["id"].asString() != bid) continue;
                g_ol.folded.clear();
                outline_rebuild_filter();
                for(int fi = 0; fi < (int)g_ol.filtered.size(); ++fi)
                    if(g_ol.filtered[fi] == i) { g_ol.sel = fi; break; }
                g_ol.mode = OutlineMode::Browse;
                break;
            }
        } else if((key == 'd' || key == 'D') && g_ol.bmSel >= 0 && g_ol.bmSel < bmCount) {
            bm.elements.erase(bm.elements.begin() + g_ol.bmSel);
            if(g_ol.bmSel >= bmCount - 1) g_ol.bmSel = bmCount - 2;
            if(g_ol.bmSel < 0) g_ol.bmSel = 0;
            outline_save();
        }
        render();
        return;
    }

    // ── 确认对话框 ───────────────────────────────────────────────────
    if(g_ol.mode == OutlineMode::Confirm) {
        if(key == '\n' || key == '\r') { outline_apply_confirm(); render(); return; }
        if(key == 27) {
            g_ol.mode = (g_ol.confirmAction == 2) ? OutlineMode::Projects : OutlineMode::Browse;
            render();
            return;
        }
        render();
        return;
    }

    // ── 节点详情面板 ─────────────────────────────────────────────────
    if(g_ol.mode == OutlineMode::Detail) {
        auto &nodes = outline_nodes();
        if(g_ol.detailIdx < 0 || g_ol.detailIdx >= (int)nodes.size()) { g_ol.mode = OutlineMode::Browse; render(); return; }
        auto &node = nodes[g_ol.detailIdx];
        if(key == 27 || key == 'q' || key == 'Q') { g_ol.mode = OutlineMode::Browse; render(); return; }
        if(key == KEY_UP && g_ol.detailField > 0) g_ol.detailField--;
        if(key == KEY_DOWN && g_ol.detailField < 4) g_ol.detailField++;
        if(key == '\n' || key == '\r') {
            if(g_ol.detailField == 0 || g_ol.detailField == 2 || g_ol.detailField == 3) {
                g_ol.editIdx = g_ol.detailIdx;
                g_ol.editingTitle = (g_ol.detailField == 0);
                g_ol.editingKeyword = (g_ol.detailField == 2);
                g_ol.editBuf = g_ol.editingTitle ? node["title"].asString()
                               : (g_ol.editingKeyword ? node["keywords"].asString() : node["note"].asString());
                g_ol.mode = OutlineMode::EditText;
            } else {
                outline_open_picker(g_ol.detailField);
            }
        } else if(key == 's' || key == 'S') {
            g_ol.summaryIdx = g_ol.detailIdx;
            g_ol.summaryScroll = 0;
            g_ol.mode = OutlineMode::Summary;
        } else if(key == 'f' || key == 'F') {
            outline_edit_contents(g_ol.detailIdx);
            return;
        } else if(key == '?') {
            g_ol.helpScroll = 0;
            g_ol.helpPrev = OutlineMode::Detail;
            g_ol.mode = OutlineMode::Help;
        }
        render();
        return;
    }

    // ── 项目列表 ─────────────────────────────────────────────────────
    if(g_ol.mode == OutlineMode::Projects) {
        int total = (int)g_ol.projects.size();
        if(key == 'q' || key == 'Q' || key == 27) { goto_screen(Screen::Main); return; }
        if(key == 'j' || key == KEY_DOWN) { if(g_ol.sel < total - 1) g_ol.sel++; }
        if(key == 'k' || key == KEY_UP) { if(g_ol.sel > 0) g_ol.sel--; }
        if(key == 'n' || key == 'N') { g_ol.editBuf.clear(); g_ol.mode = OutlineMode::AddProject; render(); return; }
        if((key == '\n' || key == '\r') && g_ol.sel >= 0 && g_ol.sel < total) {
            outline_open_project(g_ol.projects[g_ol.sel]);
            render();
            return;
        }
        if((key == 'd' || key == 'D') && g_ol.sel >= 0 && g_ol.sel < total) {
            g_ol.confirmAction = 2;
            g_ol.confirmIdx = g_ol.sel;
            g_ol.confirmMsg = "删除项目「" + g_ol.projects[g_ol.sel] + "」?";
            g_ol.mode = OutlineMode::Confirm;
        }
        if(key == '?') {
            g_ol.helpScroll = 0;
            g_ol.helpPrev = OutlineMode::Projects;
            g_ol.mode = OutlineMode::Help;
        }
        render();
        return;
    }

    // ── 大纲树 ───────────────────────────────────────────────────────
    {
        auto &nodes = outline_nodes();
        int total = (int)g_ol.filtered.size();
        if(key == 'q' || key == 'Q' || key == 27) {
            if(!g_ol.filterTags.empty()) { g_ol.filterTags.clear(); outline_rebuild_filter(); }
            else if(!g_ol.filterText.empty()) { g_ol.filterText.clear(); outline_rebuild_filter(); }
            else outline_back_to_projects();
            render();
            return;
        }
        if(key == '\t') {
            if(!g_ol.projects.empty()) {
                int cur = 0;
                for(int i = 0; i < (int)g_ol.projects.size(); ++i)
                    if(g_ol.projects[i] == g_ol.project) { cur = i; break; }
                outline_open_project(g_ol.projects[(cur + 1) % (int)g_ol.projects.size()]);
            }
            render();
            return;
        }
        if(key == KEY_UP) { if(g_ol.sel > 0) g_ol.sel--; }
        if(key == KEY_DOWN) { if(g_ol.sel < total - 1) g_ol.sel++; }

        int idx = outline_cur_node();
        bool plain = g_ol.filterText.empty() && g_ol.filterTags.empty();

        // j/k 上下移动、h/l 升降层级(仅在不筛选时)
        if(plain && idx >= 0 && idx < (int)nodes.size()) {
            if(key == 'j' && idx > 0) {
                std::swap(nodes[idx], nodes[idx - 1]);
                g_ol.sel--;
                outline_save();
                outline_rebuild_filter();
            } else if(key == 'k' && idx < (int)nodes.size() - 1) {
                std::swap(nodes[idx], nodes[idx + 1]);
                g_ol.sel++;
                outline_save();
                outline_rebuild_filter();
            } else if(key == 'h') {
                if(outline_shift_subtree(nodes, idx, -1)) outline_save();
            } else if(key == 'l') {
                if(outline_shift_subtree(nodes, idx, +1)) outline_save();
            }
        }

        if(key == 'a' || key == 'A') {
            if(idx >= 0 && idx < (int)nodes.size()) {
                g_ol.pendingLevel = nodes[idx]["level"].asInt(0);
                int insertPos = idx + 1;
                while(insertPos < (int)nodes.size() && nodes[insertPos]["level"].asInt(0) > g_ol.pendingLevel) insertPos++;
                g_ol.insertAfter = insertPos - 1;
            } else {
                g_ol.pendingLevel = 0;
                g_ol.insertAfter = -1;
            }
            g_ol.editBuf.clear();
            g_ol.mode = OutlineMode::AddHeading;
            render();
            return;
        }
        if(key == 'i' || key == 'I') {
            g_ol.insertAfter = (idx >= 0 && idx < (int)nodes.size()) ? idx : -1;
            g_ol.editBuf.clear();
            g_ol.mode = (int)nodes.size() == 0 ? OutlineMode::AddHeading : OutlineMode::AddSub;
            render();
            return;
        }
        if(key == '/' || key == KEY_SEARCH) { g_ol.mode = OutlineMode::Filter; render(); return; }
        if(key == 'r' || key == 'R') {
            if(idx >= 0 && idx < (int)nodes.size()) {
                g_ol.editIdx = idx;
                g_ol.editingTitle = true;
                g_ol.editingKeyword = false;
                g_ol.editBuf = nodes[idx]["title"].asString();
                g_ol.mode = OutlineMode::EditText;
                render();
                return;
            }
        }
        if((key == 's' || key == 'S') && idx >= 0) {
            g_ol.summaryIdx = idx;
            g_ol.summaryScroll = 0;
            g_ol.mode = OutlineMode::Summary;
            render();
            return;
        }
        if(key == 0x05) {  // Ctrl+E 导出 Markdown
            std::string md = outline_export_md();
            time_t now = time(nullptr);
            char name[64];
            strftime(name, sizeof(name), "export_%Y%m%d_%H%M%S.md", localtime(&now));
            ensure_dir_path(outline_dir());
            bool ok = safe_write_file(outline_dir() + "/" + name, md);
            set_status(ok ? std::string("已导出 ") + name : "导出失败");
            render();
            return;
        }
        if((key == 'd' || key == 'D') && idx >= 0) {
            g_ol.confirmAction = 1;
            g_ol.confirmIdx = idx;
            g_ol.confirmMsg = "删除标题「" + nodes[idx]["title"].asString() + "」?";
            g_ol.mode = OutlineMode::Confirm;
            render();
            return;
        }
        if((key == 'c' || key == 'C') && idx >= 0 && !nodes[idx]["file"].asString().empty()) {
            g_ol.confirmAction = 3;
            g_ol.confirmIdx = idx;
            g_ol.confirmMsg = "清除「" + nodes[idx]["title"].asString() + "」的文件关联?";
            g_ol.mode = OutlineMode::Confirm;
            render();
            return;
        }
        if(key == 'n' || key == 'N') { g_ol.editBuf.clear(); g_ol.mode = OutlineMode::AddProject; render(); return; }
        if(key == '\n' || key == '\r') {
            if(idx >= 0) {
                g_ol.detailIdx = idx;
                g_ol.detailField = 0;
                g_ol.mode = OutlineMode::Detail;
            }
            render();
            return;
        }
        if(key == 'f' || key == 'F') {
            if(idx >= 0) { outline_edit_contents(idx); return; }
        }
        if(key == '?') {
            g_ol.helpScroll = 0;
            g_ol.helpPrev = OutlineMode::Browse;
            g_ol.mode = OutlineMode::Help;
            render();
            return;
        }
        if(key == 'z' && idx >= 0) {
            if(g_ol.folded.count(idx)) g_ol.folded.erase(idx);
            else g_ol.folded.insert(idx);
            outline_rebuild_filter();
        }
        if(key == 'Z') {
            if(g_ol.folded.empty()) {
                for(int i = 0; i < (int)nodes.size(); ++i)
                    if(outline_has_children(i)) g_ol.folded.insert(i);
            } else {
                g_ol.folded.clear();
            }
            outline_rebuild_filter();
        }
        if((key == 'm' || key == 'M') && idx >= 0) {
            auto &bm = g_ol.data["bookmarks"];
            std::string nid = nodes[idx]["id"].asString();
            bool found = false;
            for(int i = 0; i < (int)bm.size(); ++i)
                if(bm[i]["id"].asString() == nid) { bm.elements.erase(bm.elements.begin() + i); found = true; break; }
            if(!found) {
                JsonValue item = JsonValue::object();
                item.set("id", nid);
                item.set("title", nodes[idx]["title"].asString());
                item.set("level", nodes[idx]["level"].asInt(0));
                bm.pushBack(item);
            }
            outline_save();
        }
        if(key == 't' || key == 'T') {
            outline_build_tags();
            g_ol.tagSel = 0;
            g_ol.scroll = 0;
            g_ol.mode = OutlineMode::TagMgr;
            render();
            return;
        }
        if(key == 'b' || key == 'B') {
            g_ol.bmSel = 0;
            g_ol.scroll = 0;
            g_ol.mode = OutlineMode::BookmarkMgr;
            render();
            return;
        }
        render();
    }
}

static void sync_start() {
    async_op_start(g_sync_op, [](bool &ok, std::string &value, std::string &error) {
        WebdavSyncResult r = webdav_sync_journal();
        ok = r.success;
        if(ok) value = r.message;
        else error = r.message.empty() ? "同步失败" : r.message;
    });
}

static void sync_poll() {
    bool ok = false;
    std::string value, error;
    if(!async_op_take(g_sync_op, ok, value, error)) return;
    if(g_screen != Screen::Sync) return;
    g_sync_done = true;
    g_sync_message = std::string(ok ? "同步成功: " : "同步失败: ") + (ok ? value : error);
    render();
}

static void flomo_send_poll() {
    bool ok = false;
    std::string value, error;
    if(!async_op_take(g_flomo_send_op, ok, value, error)) return;
    if(g_screen != Screen::Editor || !g_editor) return;
    set_status(ok ? value : (error.empty() ? std::string("Flomo发送失败") : error));
}

static void flomo_token_poll() {
    bool ok = false;
    std::string value, error;
    if(!async_op_take(g_flomo_token_op, ok, value, error)) return;
    if(g_screen != Screen::Settings) return;
    render();
    set_status(ok ? value : (error.empty() ? std::string("生成失败") : error));
}

static void prompt_poll() {
    bool ok = false;
    std::string value, error;
    if(!async_op_take(g_prompt_op, ok, value, error)) return;
    if(g_screen != Screen::Editor || !g_editor) return;
    if(g_prompt_req_gen != g_prompt_gen) return;
    std::string prompt = ok ? value : random_builtin_prompt();
    g_prompt = prompt;
    g_edit_file.clear();
    editor_prompt_refresh();
    set_status(editor_status_text());
}

static void wifi_poll() {
    if(g_wifi_task_ready.load(std::memory_order_acquire)) {
        WifiAsyncResult r;
        {
            std::lock_guard<std::mutex> lk(g_wifi_task_mutex);
            r = std::move(g_wifi_task_result);
            g_wifi_task_result = WifiAsyncResult{};
        }
        g_wifi_task_ready.store(false, std::memory_order_relaxed);
        g_wifi_task_hint.clear();
        if(r.has_snapshot) {
            if(!r.powered) g_wifi_status_cache = WifiStatus{};
            else if(r.has_status) g_wifi_status_cache = r.status;
        }
        if(r.has_scan) g_wifi_entries = std::move(r.scan);
        if(r.has_saved) g_wifi_saved_entries = std::move(r.saved);
        if(g_screen == Screen::Wifi) {
            render();
            std::string msg = r.ok ? r.message : (r.error.empty() ? r.message : r.error);
            if(!msg.empty()) set_status(msg);
        }
    }
    bool ok = false;
    std::string value, error;
    if(async_op_take(g_wifi_power_op, ok, value, error)) {
        if(ok) g_settings.set("wifi_power", g_wifi_power_want_on ? "1" : "0");
        if(ok && g_screen == Screen::Wifi) {
            g_wifi_status_cache = WifiStatus{};
            g_wifi_entries.clear();
            g_wifi_saved_entries.clear();
            wifi_refresh_start(g_wifi_saved_mode);
        }
        if(g_screen == Screen::Settings || g_screen == Screen::Wifi) render();
        std::string msg = ok ? value : (error.empty() ? std::string("WiFi 电源切换失败") : error);
        if(msg.empty())
            msg = ok ? (g_wifi_power_want_on ? std::string("WiFi 已开启") : std::string("WiFi 已关闭"))
                     : std::string("WiFi 电源切换失败");
        if(g_screen != Screen::Flomo) set_status(msg);
    }
}

static void handle_sync(int key) {
    if(key == 'q' || key == 27) { goto_screen(Screen::Main); return; }
    if(key == '\n' || key == '\r') {
        if(g_sync_op.busy.load()) {
            g_sync_done = false;
            g_sync_message = "同步中...";
            render();
            return;
        }
        g_sync_done = false;
        g_sync_message = "同步中...";
        sync_start();
        render();
        return;
    }
    render();
}

static void handle_wifi(int key) {
    if(key == 'q' || key == 27) { goto_screen(Screen::Settings); return; }
    if(key == '\t') {
        if(g_wifi_task_busy.load() || g_wifi_task_ready.load()) {
            set_status("操作进行中，请稍候");
            return;
        }
        g_wifi_saved_mode = !g_wifi_saved_mode;
        g_wifi_entries.clear();
        g_wifi_saved_entries.clear();
        if(g_wifi.powered()) wifi_refresh_start(g_wifi_saved_mode);
        render();
        return;
    }
    // 射频断电时 wpa_cli 什么都不做,别让按键看着像没反应
    if(!g_wifi.powered()) {
        render();
        set_status("WiFi 电源已关闭,请在设置中打开 WiFi开关");
        return;
    }
    if(key == 'r' || key == 'R') {
        if(!wifi_refresh_start(g_wifi_saved_mode)) {
            render();
            set_status("操作进行中，请稍候");
        } else {
            render();
        }
        return;
    }
    if(key == 'x' || key == 'X') {
        if(wifi_action_start([](std::string &m) { return g_wifi.disconnect(m); }, false, false)) {
            render();
            set_status("正在断开 WiFi...");
        } else {
            render();
            set_status("操作进行中，请稍候");
        }
        return;
    }
    if(key == 'c' || key == 'C') {
        if(wifi_action_start([](std::string &m) { return g_wifi.reconnect(m); }, false, false)) {
            render();
            set_status("正在请求重连...");
        } else {
            render();
            set_status("操作进行中，请稍候");
        }
        return;
    }
    if(g_wifi_saved_mode) {
        if(key == KEY_DOWN || key == 'j') g_wifi_saved_sel++;
        if(key == KEY_UP || key == 'k') g_wifi_saved_sel--;
        if(g_wifi_saved_sel < 0) g_wifi_saved_sel = 0;
        if(g_wifi_saved_sel >= (int)g_wifi_saved_entries.size()) g_wifi_saved_sel = (int)g_wifi_saved_entries.size() - 1;
        if((key == '\n' || key == '\r') && !g_wifi_saved_entries.empty()) {
            std::string id = g_wifi_saved_entries[g_wifi_saved_sel].id;
            if(wifi_action_start([id](std::string &m) { return g_wifi.select_network(id, m); }, true, false)) {
                render();
                set_status("正在选择网络...");
            } else {
                render();
                set_status("操作进行中，请稍候");
            }
            return;
        }
        if((key == 'd' || key == 'D') && !g_wifi_saved_entries.empty()) {
            std::string id = g_wifi_saved_entries[g_wifi_saved_sel].id;
            if(wifi_action_start([id](std::string &m) { return g_wifi.remove_network(id, m); }, true, false)) {
                render();
                set_status("正在移除网络...");
            } else {
                render();
                set_status("操作进行中，请稍候");
            }
            return;
        }
        render();
        return;
    }
    if(key == KEY_DOWN || key == 'j') g_wifi_sel++;
    if(key == KEY_UP || key == 'k') g_wifi_sel--;
    if(g_wifi_sel < 0) g_wifi_sel = 0;
    if(g_wifi_sel >= (int)g_wifi_entries.size()) g_wifi_sel = (int)g_wifi_entries.size() - 1;
    if((key == '\n' || key == '\r') && !g_wifi_entries.empty()) {
        std::string ssid = g_wifi_entries[g_wifi_sel].ssid;
        std::string password = g_wifi_password ? lv_textarea_get_text(g_wifi_password) : "";
        if(wifi_action_start([ssid, password](std::string &m) { return g_wifi.connect_psk(ssid, password, m); }, true, false)) {
            render();
            set_status("正在连接 " + ssid + "...");
        } else {
            render();
            set_status("操作进行中，请稍候");
        }
        return;
    }
    render();
}

static bool handle_textarea_key(lv_obj_t *ta, int key, bool multiline) {
    if(!ta) return false;
    if(key == KEY_LEFT) lv_textarea_cursor_left(ta);
    else if(key == KEY_RIGHT) lv_textarea_cursor_right(ta);
    else if(key == KEY_UP && multiline) lv_textarea_cursor_up(ta);
    else if(key == KEY_DOWN && multiline) lv_textarea_cursor_down(ta);
    else if(key == KEY_HOME) lv_textarea_set_cursor_pos(ta, 0);
    else if(key == KEY_END) lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST);
    else if(key == 8 || key == 127) lv_textarea_delete_char(ta);
    else if((key == '\n' || key == '\r') && multiline) lv_textarea_add_char(ta, '\n');
    else if(key >= 32 && key < 127) lv_textarea_add_char(ta, (uint32_t)key);
    else return false;
    update_ime_bar();
    return true;
}

static void handle_inspiration(int key) {
    if(g_inspiration_mode != InspirationMode::List) {
        if(key == KEY_IME_TOGGLE) {
            g_linux_ime.toggle();
            update_ime_bar();
            return;
        }
        std::string ime_out;
        if(g_linux_ime.handle_key(key, ime_out)) {
            if(!ime_out.empty() && g_inspiration_text) lv_textarea_add_text(g_inspiration_text, ime_out.c_str());
            update_ime_bar();
            return;
        }
        if(key == 27) {
            g_inspiration_mode = InspirationMode::List;
            g_inspiration_edit_idx = -1;
            render();
            return;
        }
        bool editing_content = g_inspiration_mode == InspirationMode::EditContent;
        if(key == 0x13 || (!editing_content && (key == '\n' || key == '\r'))) {
            std::string value = g_inspiration_text ? lv_textarea_get_text(g_inspiration_text) : "";
            if(!utf8_valid(value)) {
                set_status("UTF-8无效，未保存");
                return;
            }
            if(g_inspiration_mode == InspirationMode::EditContent) {
                inspiration_normalize();
                if(g_inspiration_edit_idx >= 0 && g_inspiration_edit_idx < (int)g_inspiration_data["items"].size()) {
                    g_inspiration_data["items"][g_inspiration_edit_idx].set("content", value);
                } else if(!value.empty()) {
                    JsonValue item = JsonValue::object();
                    item.set("id", make_id());
                    item.set("content", value);
                    item.set("keywords", "");
                    g_inspiration_data["items"].pushBack(item);
                    g_inspiration_sel = (int)g_inspiration_data["items"].size() - 1;
                }
                inspiration_save();
            } else if(g_inspiration_mode == InspirationMode::EditKeywords) {
                if(g_inspiration_edit_idx >= 0 && g_inspiration_edit_idx < (int)g_inspiration_data["items"].size()) {
                    g_inspiration_data["items"][g_inspiration_edit_idx].set("keywords", value);
                    inspiration_save();
                }
            } else if(g_inspiration_mode == InspirationMode::Search) {
                g_inspiration_query = value;
                g_inspiration_sel = 0;
                g_inspiration_scroll = 0;
            }
            g_inspiration_mode = InspirationMode::List;
            g_inspiration_edit_idx = -1;
            inspiration_rebuild();
            render();
            return;
        }
        if(handle_textarea_key(g_inspiration_text, key, editing_content)) return;
        return;
    }

    int total = (int)g_inspiration_filtered.size();
    if(key == 'q' || key == 'Q' || key == 27) { goto_screen(Screen::Main); return; }
    if((key == KEY_DOWN || key == 'j') && g_inspiration_sel < total - 1) g_inspiration_sel++;
    if(key == KEY_UP && g_inspiration_sel > 0) g_inspiration_sel--;
    if(key == 'a' || key == 'A') {
        g_inspiration_mode = InspirationMode::EditContent;
        g_inspiration_edit_idx = -1;
        render();
        return;
    }
    if(key == '/' || key == KEY_SEARCH) {
        g_inspiration_mode = InspirationMode::Search;
        g_inspiration_edit_idx = -1;
        render();
        return;
    }
    int idx = inspiration_selected_item_index();
    if((key == '\n' || key == '\r') && idx >= 0) {
        g_inspiration_mode = InspirationMode::EditContent;
        g_inspiration_edit_idx = idx;
        render();
        return;
    }
    if((key == 'k' || key == 'K') && idx >= 0) {
        g_inspiration_mode = InspirationMode::EditKeywords;
        g_inspiration_edit_idx = idx;
        render();
        return;
    }
    if((key == 'c' || key == 'C') && idx >= 0) {
        clipboard_set(g_inspiration_data["items"][idx]["content"].asString());
        set_status("已复制到内部剪贴板");
        return;
    }
    if((key == 'd' || key == 'D') && idx >= 0) {
        g_inspiration_data["items"].elements.erase(g_inspiration_data["items"].elements.begin() + idx);
        inspiration_save();
        inspiration_rebuild();
        render();
        return;
    }
    render();
}

static void handle_dict(int key) {
    IME &ime = IME::getInstance();

    if(g_dict_mode == DictMode::Add || g_dict_mode == DictMode::Search) {
        bool adding = g_dict_mode == DictMode::Add;
        if(key == KEY_IME_TOGGLE) {
            g_linux_ime.toggle();
            update_ime_bar();
            return;
        }
        std::string ime_out;
        if(g_linux_ime.handle_key(key, ime_out)) {
            if(!ime_out.empty() && g_dict_text) lv_textarea_add_text(g_dict_text, ime_out.c_str());
            update_ime_bar();
            return;
        }
        if(key == 27) {
            g_dict_mode = DictMode::List;
            g_dict_text = nullptr;
            render();
            return;
        }
        if(key == '\n' || key == '\r') {
            std::string value = g_dict_text ? lv_textarea_get_text(g_dict_text) : "";
            std::string msg;
            if(adding) {
                std::string s = dict_trim(value);
                size_t sp = s.find(' ');
                std::string code = sp == std::string::npos ? "" : dict_trim(s.substr(0, sp));
                std::string word = sp == std::string::npos ? "" : dict_trim(s.substr(sp + 1));
                if(code.empty() || word.empty()) msg = "格式应为: 编码 空格 候选词";
                else if(!ime.addUserDictEntry((IME::UserDictKind)g_dict_kind, code, word))
                    msg = g_dict_kind == IME::PREDICT_DICT ? "添加失败: 上文和联想词都要是 1~4 个汉字"
                                                           : "添加失败: 候选词至少一个汉字";
                else {
                    msg = "已添加 " + code + " " + word;
                    g_dict_query.clear();
                    dict_reload();
                    for(int i = 0; i < (int)g_dict_entries.size(); ++i) {
                        if(g_dict_entries[i].code == code && g_dict_entries[i].word == word) { g_dict_sel = i; break; }
                    }
                }
            } else {
                g_dict_query = dict_trim(value);
                g_dict_sel = 0;
                g_dict_scroll = 0;
            }
            dict_reload();
            g_dict_mode = DictMode::List;
            g_dict_text = nullptr;
            render();
            if(!msg.empty()) set_status(msg);
            return;
        }
        if(handle_textarea_key(g_dict_text, key, false)) return;
        return;
    }

    if(g_dict_mode == DictMode::Choose) {
        if(key == 'q' || key == 'Q' || key == 27) { goto_screen(Screen::Settings); return; }
        if(key == KEY_UP || key == 'k') g_dict_sel = (g_dict_sel + 2) % 3;
        else if(key == KEY_DOWN || key == 'j') g_dict_sel = (g_dict_sel + 1) % 3;
        else if(key == '\n' || key == '\r') {
            g_dict_kind = (IME::UserDictKind)g_dict_sel;
            g_dict_sel = 0;
            g_dict_scroll = 0;
            g_dict_selected.clear();
            g_dict_query.clear();
            dict_reload();
            g_dict_mode = DictMode::List;
        }
        render();
        return;
    }

    int total = (int)g_dict_filtered.size();
    if(key == 'q' || key == 'Q' || key == 27) {
        g_dict_mode = DictMode::Choose;
        g_dict_sel = 0;
        g_dict_scroll = 0;
        g_dict_selected.clear();
        g_dict_query.clear();
        render();
        return;
    }
    if((key == KEY_DOWN || key == 'j') && g_dict_sel < total - 1) { g_dict_sel++; render(); return; }
    if((key == KEY_UP || key == 'k') && g_dict_sel > 0) { g_dict_sel--; render(); return; }
    if(key == KEY_PAGE_DOWN && total > 0) { g_dict_sel = std::min(total - 1, g_dict_sel + 9); render(); return; }
    if(key == KEY_PAGE_UP) { g_dict_sel = std::max(0, g_dict_sel - 9); render(); return; }
    if(key == '\t') {
        g_dict_kind = (g_dict_kind + 1) % 3;
        g_dict_sel = 0;
        g_dict_scroll = 0;
        g_dict_selected.clear();
        dict_reload();
        render();
        return;
    }
    if(key == 'a' || key == 'A') {
        g_dict_mode = DictMode::Add;
        render();
        return;
    }
    if(key == '/' || key == KEY_SEARCH) {
        g_dict_mode = DictMode::Search;
        render();
        return;
    }
    if(key == ' ') {
        if(total > 0) {
            int idx = g_dict_filtered[g_dict_sel];
            if(g_dict_selected.count(idx)) g_dict_selected.erase(idx);
            else g_dict_selected.insert(idx);
        }
        render();
        return;
    }
    if((key == 'd' || key == 'D') && total > 0) {
        std::vector<int> indices;
        if(g_dict_selected.empty()) indices.push_back(g_dict_filtered[g_dict_sel]);
        else for(int idx : g_dict_selected) indices.push_back(idx);
        ime.removeUserDictEntries((IME::UserDictKind)g_dict_kind, indices);
        g_dict_selected.clear();
        dict_reload();
        render();
        return;
    }
    render();
}

static void handle_filemgr(int key) {
    if(key == 'q' || key == 'Q' || key == 27) {
        file_manager_server_stop();
        goto_screen(Screen::Settings);
        return;
    }
    render();
}

// 撤销栈的每个快照都是整篇正文的副本。按条数和总字节双上限约束,全文很长时
// 自远古的快照先丢,免得 50 份整篇副本把设备内存吃光。
static constexpr size_t kUndoMaxCount = 50;
static constexpr size_t kUndoMaxBytes = 8u * 1024u * 1024u;

static size_t undo_stack_bytes(const std::vector<std::string> &st) {
    size_t total = 0;
    for(const std::string &s : st) total += s.size();
    return total;
}

static void undo_stack_trim(std::vector<std::string> &st) {
    size_t bytes = undo_stack_bytes(st);
    while(!st.empty() && (st.size() > kUndoMaxCount || bytes > kUndoMaxBytes)) {
        bytes -= st.front().size();
        st.erase(st.begin());
    }
}

static void editor_record_undo() {
    if(!g_editor) return;
    std::string cur = lv_textarea_get_text(g_editor);
    if(!g_undo_stack.empty() && g_undo_stack.back() == cur) return;
    g_undo_stack.push_back(cur);
    undo_stack_trim(g_undo_stack);
    g_redo_stack.clear();
}

static bool editor_undo() {
    if(!g_editor || g_undo_stack.empty()) return false;
    std::string cur = lv_textarea_get_text(g_editor);
    g_redo_stack.push_back(cur);
    undo_stack_trim(g_redo_stack);
    std::string prev = g_undo_stack.back();
    g_undo_stack.pop_back();
    g_ed_sel_anchor = -1;
    lv_textarea_set_text(g_editor, prev.c_str());
    lv_textarea_set_cursor_pos(g_editor, LV_TEXTAREA_CURSOR_LAST);
    return true;
}

static bool editor_redo() {
    if(!g_editor || g_redo_stack.empty()) return false;
    std::string cur = lv_textarea_get_text(g_editor);
    g_undo_stack.push_back(cur);
    undo_stack_trim(g_undo_stack);
    std::string next = g_redo_stack.back();
    g_redo_stack.pop_back();
    g_ed_sel_anchor = -1;
    lv_textarea_set_text(g_editor, next.c_str());
    lv_textarea_set_cursor_pos(g_editor, LV_TEXTAREA_CURSOR_LAST);
    return true;
}

// ---------------------------------------------------------------------------
// 编辑器 Markdown 叠加层
//
// lv_textarea 依旧是唯一的数据源;这一层只负责盖在它上面做只读渲染:隐藏成对
// 的行内标记、给块元素上色、自己画光标,并把折叠标题下面的行整段藏起来。
// "Markdown渲染"关掉时根本不创建这一层,编辑器就是原来的纯文本样子。
// ---------------------------------------------------------------------------

// 标题按级别分三档配色,主题里的 accent 在黑白主题下和正文同色,分不出来。
static lv_color_t md_heading_color_for(int level) {
    if(level <= 2) return g_theme.heading;
    if(level <= 4) return g_theme.heading2;
    return g_theme.heading3;
}

// 行内样式 → 实际字体。faux_bold 表示这一片要靠"再描一遍、偏移 1px"补粗:
// FreeType 位图模式不支持 FT_Outline_Embolden,伪粗体只能自己画两遍;伪斜体则免费
// (建 face 时的 FT_Set_Transform 斜切,位图模式同样生效)。
static const lv_font_t *md_style_font(const MdStyle &st, bool &faux_bold) {
    faux_bold = false;
    const lv_font_t *base = g_editor_font ? g_editor_font : lv_font_default();
    const lv_font_t *ital = g_editor_italic_font ? g_editor_italic_font
                                                 : (g_editor_faux_italic ? g_editor_faux_italic : base);
    if(st.bold) {
        if(g_editor_bold_font) return g_editor_bold_font;
        faux_bold = true;
        return st.italic ? ital : base;
    }
    return st.italic ? ital : base;
}

static MdStyle runs_style_at(const std::vector<MdRun> &runs, int at) {
    for(const auto &r : runs) {
        if(at < r.lo) break;
        if(at < r.hi) return r.st;
    }
    return MdStyle {};
}

// 一个排版碎片:显示文本里的一段,画在第 row 个视觉行、行内 x 处。
struct MdPiece {
    int row = 0, x = 0, w = 0, lo = 0, hi = 0;
    const lv_font_t *font = nullptr;
    bool faux_bold = false;
    MdStyle st;
};

// 唯一的排版逻辑:标签摆放、光标位置、选区矩形全部从这里读,三者天然一致。
static void md_layout_line(const std::string &disp, const std::vector<MdRun> &runs,
                           int letter_space, int max_w, std::vector<MdPiece> &out) {
    out.clear();
    if(max_w < 1) max_w = 1;
    int n = (int)disp.size();
    int row = 0, x = 0, i = 0;
    while(i < n) {
        MdStyle st = runs_style_at(runs, i);
        bool faux = false;
        const lv_font_t *f = md_style_font(st, faux);
        // 本段到下一个样式边界为止
        int seg_end = n;
        for(const auto &r : runs) {
            if(r.lo > i && r.lo < seg_end) seg_end = r.lo;
            if(r.hi > i && r.hi < seg_end) seg_end = r.hi;
        }
        while(i < seg_end) {
            int avail = max_w - x;
            if(avail < 1) { ++row; x = 0; avail = max_w; }
            uint32_t len = lv_text_get_next_line(disp.c_str() + i, f, letter_space, (uint32_t)avail, NULL,
                                                 LV_TEXT_FLAG_NONE);
            if(len == 0 || (int)len > seg_end - i) len = (uint32_t)(seg_end - i);
            if(len == 0) len = (uint32_t)(md_utf8_step(disp, (size_t)i) - (size_t)i);
            if(len == 0) break;
            int wpx = (int)lv_text_get_width(disp.c_str() + i, len, f, letter_space);
            if(wpx > avail && x > 0) { ++row; x = 0; continue; }
            out.push_back({row, x, wpx, i, i + (int)len, f, faux, st});
            i += (int)len;
            x += wpx;
            if(x >= max_w) { ++row; x = 0; }
        }
    }
}

// 显示字节偏移 → 在排版碎片里的位置。
static void md_caret_from_pieces(const std::string &disp, const std::vector<MdPiece> &p, int byte_off,
                                 int letter_space, int line_h, int &out_x, int &out_y) {
    out_x = 0;
    out_y = 0;
    if(p.empty()) return;
    if(byte_off <= p.front().lo) {
        out_x = p.front().x;
        out_y = p.front().row * line_h;
        return;
    }
    for(const MdPiece &q : p) {
        if(byte_off < q.lo) continue;
        if(byte_off <= q.hi) {
            out_x = q.x + (int)lv_text_get_width(disp.c_str() + q.lo, (uint32_t)(byte_off - q.lo), q.font,
                                                 letter_space);
            out_y = q.row * line_h;
            return;
        }
    }
    const MdPiece &q = p.back();
    out_x = q.x + q.w;
    out_y = q.row * line_h;
}

// 显示字节区间 → 每段一个高亮矩形(与文字同一套排版,不会跑偏)。
static void md_sel_from_pieces(const std::string &disp, const std::vector<MdPiece> &p, int d0, int d1,
                               int letter_space, int line_h, std::vector<lv_area_t> &out) {
    if(d1 <= d0) return;
    for(const MdPiece &q : p) {
        int lo = d0 > q.lo ? d0 : q.lo;
        int hi = d1 < q.hi ? d1 : q.hi;
        if(hi <= lo) continue;
        int x0 = q.x + (int)lv_text_get_width(disp.c_str() + q.lo, (uint32_t)(lo - q.lo), q.font, letter_space);
        int x1 = q.x + (int)lv_text_get_width(disp.c_str() + q.lo, (uint32_t)(hi - q.lo), q.font, letter_space);
        if(x1 > x0)
            out.push_back({x0, q.row * line_h, x1 - 1, q.row * line_h + line_h - 1});
    }
}

// 反白底色块、着重号小方点、选区都画在内容层自己的绘制回调里(先于子标签),
// 文字正好压在色块上。绘制回调里的坐标是屏幕绝对坐标,而矩形是按内容层局部
// 坐标算的,要加上层原点。
static void editor_md_draw_deco(lv_event_t *e) {
    lv_layer_t *layer = lv_event_get_layer(e);
    if(!layer) return;
    lv_obj_t *o = lv_event_get_current_target_obj(e);
    if(!o) return;
    lv_area_t org;
    lv_obj_get_coords(o, &org);
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.radius = 0;
    dsc.border_width = 0;
    dsc.bg_opa = LV_OPA_COVER;
    auto draw_tbl = [&](const std::vector<lv_area_t> &tbl, lv_color_t color) {
        dsc.bg_color = color;
        for(const lv_area_t &a : tbl) {
            lv_area_t r{a.x1 + org.x1, a.y1 + org.y1, a.x2 + org.x1, a.y2 + org.y1};
            lv_draw_rect(layer, &dsc, &r);
        }
    };
    draw_tbl(g_md_box_rects, g_theme.code_bg);
    draw_tbl(g_md_dot_rects, g_theme.deco);
    draw_tbl(g_md_wave_rects, g_theme.deco);
    if(g_md_sel_rects.empty()) return;
    dsc.bg_color = g_theme.accent;
    dsc.bg_opa = LV_OPA_50;
    for(const lv_area_t &a : g_md_sel_rects) {
        lv_area_t r{a.x1 + org.x1, a.y1 + org.y1, a.x2 + org.x1, a.y2 + org.y1};
        lv_draw_rect(layer, &dsc, &r);
    }
}

static lv_obj_t *md_label_in(std::vector<lv_obj_t *> &pool, lv_obj_t *parent, int idx,
                             const lv_font_t *font, int letter_space, int line_space) {
    lv_obj_t *o = idx < (int)pool.size() ? pool[idx] : nullptr;
    if(!o) {
        o = lv_label_create(parent);
        // 排版已经在 md_layout_line 里算好了,标签只负责把这一小段画出来,不能再让它自己折行。
        lv_label_set_long_mode(o, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_pad_all(o, 0, 0);
        lv_obj_set_style_border_width(o, 0, 0);
        lv_obj_set_style_shadow_width(o, 0, 0);
        // 布局是自己算的,标签不承担滚动职责,否则裁边时也会冒出滚动条
        lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
        pool.push_back(o);
    }
    // 字体随片段变(粗体/斜体/正体),复用的标签必须重设,否则上一帧的字形会留在原地。
    // 比如正在输入 **粗体** 时,闭合的 * 敲下去前这一格还是斜体字形,敲完变粗体却只叠了一层。
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_letter_space(o, letter_space, 0);
    lv_obj_set_style_text_line_space(o, line_space, 0);
    return o;
}

static lv_obj_t *md_rule_in(std::vector<lv_obj_t *> &pool, lv_obj_t *parent, int idx) {
    if(idx < (int)pool.size()) return pool[idx];
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_bg_color(o, g_theme.muted, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    pool.push_back(o);
    return o;
}

// 书名波浪线:周期 8px、振幅 2px 的三角波,和 ESP32 那条同一套几何。
// 横排沿 x 走、画在字下;竖排沿 y 走、画在列左侧。每段 2px 宽、2px 高。
static void md_push_wave(int x, int y, int w, std::vector<lv_area_t> &out) {
    for(int dx = 0; dx < w; dx += 2) {
        int ph = dx & 7;
        int dy = ph < 2 ? 0 : (ph < 4 ? 1 : (ph < 6 ? 2 : 1));
        int x2 = (dx + 1 < w) ? x + dx + 1 : x + dx;
        out.push_back({x + dx, y + dy, x2, y + dy + 1});
    }
}

static void vt_push_wave(int x, int y, int h, std::vector<lv_area_t> &out) {
    for(int dy = 0; dy < h; dy += 2) {
        int ph = dy & 7;
        int dx = ph < 2 ? 0 : (ph < 4 ? 1 : (ph < 6 ? 2 : 1));
        int y2 = (dy + 1 < h) ? y + dy + 1 : y + dy;
        out.push_back({x + dx, y + dy, x + dx + 1, y2});
    }
}

// 一行的反白底块与着重号小方点,推进绘制回调要用的矩形表。矩形表由调用方给:
// 编辑器/阅读视图用全局那套,AI 聊天用自己的,互不串装饰。
static void md_push_deco(const std::string &disp, const std::vector<MdPiece> &pieces,
                         int line_y, int line_h, int letter_h, int letter_space,
                         std::vector<lv_area_t> &boxes, std::vector<lv_area_t> &dots,
                         std::vector<lv_area_t> &waves) {
    for(const MdPiece &q : pieces) {
        if(q.hi <= q.lo) continue;
        int ry = line_y + q.row * line_h;
        int extra = q.faux_bold ? 1 : 0;
        if(q.st.invert)
            boxes.push_back({q.x, ry, q.x + q.w + extra - 1, ry + letter_h - 1});
        if(q.st.wavy) md_push_wave(q.x, ry + letter_h - 3, q.w + extra, waves);
        if(q.st.emph) {
            // 和 ESP32 一样落在字脚下面:基线再往下一个 descent,正好压住 em 框下沿
            int dy = ry + letter_h + 1;
            for(int k = q.lo; k < q.hi;) {
                size_t n = md_utf8_step(disp, (size_t)k);
                if(disp[k] != ' ') {
                    int w0 = (int)lv_text_get_width(disp.c_str() + q.lo, (uint32_t)(k - q.lo), q.font,
                                                    letter_space);
                    int w1 = (int)lv_text_get_width(disp.c_str() + q.lo, (uint32_t)((int)n - q.lo), q.font,
                                                    letter_space);
                    int cx = q.x + w0 + (w1 - w0 - 3) / 2;
                    dots.push_back({cx, dy, cx + 2, dy + 1});
                }
                k = (int)n;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 聚焦模式:光标行之外的正文压暗
//
// 用的是两块半透明底色罩,和下面那套叠加层排版无关,所以 markdown 视图和纯文本
// textarea 两条渲染路径共用。底色取主题背景色:深色主题下压暗、浅色主题下洗淡,
// 两边都成立。罩子插在正文层(叠加层/textarea)的紧后面,既盖得住正文,又不会
// 盖到状态栏和输入法候选条。
// ---------------------------------------------------------------------------
static lv_obj_t *focus_dim_obj(int i) {
    if(g_focus_dim[i]) return g_focus_dim[i];
    lv_obj_t *o = lv_obj_create(g_root);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_bg_color(o, g_theme.bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_60, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *base = g_md_view ? g_md_view : g_editor;
    if(base) lv_obj_move_to_index(o, (int)lv_obj_get_index(base) + 1);
    g_focus_dim[i] = o;
    return o;
}

// caret / vp 都取绝对坐标(调用方用 lv_obj_get_coords 拿)
static void focus_dim_update(bool caret_visible, lv_area_t caret, const lv_area_t &vp) {
    if(!editor_focus() || !caret_visible) {
        for(lv_obj_t *o : g_focus_dim)
            if(o) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if(caret.y1 < vp.y1) caret.y1 = vp.y1;
    if(caret.y2 > vp.y2) caret.y2 = vp.y2;
    // 夹完如果区间反了,说明光标行整个落在视口外(纯文本路径不居中时会这样),
    // 这时不该留一块「亮带」——两块罩直接全隐,否则整屏都会被压暗
    bool band_ok = caret.y1 <= caret.y2;
    for(int i = 0; i < 2; ++i) {
        lv_obj_t *o = focus_dim_obj(i);
        int y1 = i == 0 ? vp.y1 : caret.y2 + 1;
        int y2 = i == 0 ? caret.y1 - 1 : vp.y2;
        if(!band_ok || y2 < y1) {
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_set_pos(o, vp.x1, y1);
        lv_obj_set_size(o, vp.x2 - vp.x1 + 1, y2 - y1 + 1);
        obj_show(o);
    }
}

// 当前行的亮带。挂在视口的 DRAW_MAIN 上(先于子对象绘制,所以只染底色不糊字)。
// 不能挂在内容层上:LVGL 会把对象自己的绘制裁到对象坐标范围内,首行行顶在内容层
// 局部 y=0,居中后亮带顶超出内容层上沿,被裁掉后看着就像字贴在带顶、下面留白。
// 挂视口的话裁剪区是整个编辑区,亮带可以画到首行上方去。
static void md_focus_band_draw(lv_event_t *e) {
    if(!g_md_focus_band_on || !g_md_content) return;
    lv_layer_t *layer = lv_event_get_layer(e);
    if(!layer) return;
    lv_area_t org;
    lv_obj_get_coords(g_md_content, &org);
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.radius = 0;
    dsc.border_width = 0;
    dsc.bg_color = g_theme.accent;
    dsc.bg_opa = LV_OPA_20;
    lv_area_t r{g_md_focus_band.x1 + org.x1, g_md_focus_band.y1 + org.y1,
                g_md_focus_band.x2 + org.x1, g_md_focus_band.y2 + org.y1};
    lv_draw_rect(layer, &dsc, &r);
}

static void editor_md_create(int x, int y, int w, int h, int content_w) {
    g_md_max_w = content_w > 0 ? content_w : w;
    g_md_view_h = h;

    g_md_view = lv_obj_create(g_root);
    lv_obj_set_pos(g_md_view, x, y);
    lv_obj_set_size(g_md_view, w, h);
    lv_obj_set_style_radius(g_md_view, 0, 0);
    lv_obj_set_style_border_width(g_md_view, 0, 0);
    lv_obj_set_style_pad_all(g_md_view, 0, 0);
    lv_obj_set_style_shadow_width(g_md_view, 0, 0);
    lv_obj_set_style_bg_color(g_md_view, g_theme.bg, 0);
    lv_obj_set_style_bg_opa(g_md_view, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(g_md_view, LV_SCROLLBAR_MODE_OFF);

    g_md_content = lv_obj_create(g_md_view);
    lv_obj_set_pos(g_md_content, 0, 0);
    lv_obj_set_size(g_md_content, w, h);
    lv_obj_set_style_radius(g_md_content, 0, 0);
    lv_obj_set_style_border_width(g_md_content, 0, 0);
    lv_obj_set_style_pad_all(g_md_content, 0, 0);
    lv_obj_set_style_shadow_width(g_md_content, 0, 0);
    lv_obj_set_style_bg_opa(g_md_content, LV_OPA_TRANSP, 0);
    // 这一层只负责盛放排版好的碎片,滚动由 g_md_view 做。若它自己可滚动,碎片超出
    // 1px(伪粗体副本)就会触发 AUTO 滚动条,在文字底部画出一条横贯整屏的灰线。
    lv_obj_remove_flag(g_md_content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(g_md_content, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(g_md_view, md_focus_band_draw, LV_EVENT_DRAW_MAIN, nullptr);
    lv_obj_add_event_cb(g_md_content, editor_md_draw_deco, LV_EVENT_DRAW_MAIN, nullptr);

    g_md_caret = lv_obj_create(g_md_content);
    lv_obj_set_pos(g_md_caret, 0, 0);
    lv_obj_set_size(g_md_caret, 2, 24);
    lv_obj_set_style_radius(g_md_caret, 0, 0);
    lv_obj_set_style_border_width(g_md_caret, 0, 0);
    lv_obj_set_style_pad_all(g_md_caret, 0, 0);
    lv_obj_set_style_shadow_width(g_md_caret, 0, 0);
    lv_obj_set_style_bg_color(g_md_caret, g_theme.accent, 0);
    lv_obj_set_style_bg_opa(g_md_caret, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_md_caret, LV_OBJ_FLAG_SCROLLABLE);
}

static void editor_md_refresh() {
    if(!g_md_view || !g_md_content || !g_editor || g_md_max_w <= 0) return;
    const lv_font_t *font = g_editor_font ? g_editor_font : lv_font_default();
    int letter_space = (int)lv_obj_get_style_text_letter_space(g_editor, 0);
    int line_space = (int)lv_obj_get_style_text_line_space(g_editor, 0);
    int letter_h = lv_font_get_line_height(font);
    int line_h = letter_h + line_space;

    const char *ctxt = lv_textarea_get_text(g_editor);
    std::string text = ctxt ? ctxt : "";
    uint32_t caret_byte = lv_text_encoded_get_byte_id(ctxt ? ctxt : "", lv_textarea_get_cursor_pos(g_editor));

    g_md_sel_rects.clear();
    g_md_box_rects.clear();
    g_md_dot_rects.clear();
    g_md_wave_rects.clear();
    g_md_focus_band_on = false;
    int sel_lo = -1, sel_hi = -1;
    if(g_ed_sel_anchor >= 0 && g_ed_sel_anchor != (int)caret_byte) {
        sel_lo = g_ed_sel_anchor < (int)caret_byte ? g_ed_sel_anchor : (int)caret_byte;
        sel_hi = g_ed_sel_anchor < (int)caret_byte ? (int)caret_byte : g_ed_sel_anchor;
    }

    MdDoc ml;
    md_split_caret(text, caret_byte, ml);
    std::vector<std::string> &lines = ml.lines;
    size_t nlines = lines.size();

    // 代码块范围
    std::vector<char> in_code(nlines, 0);
    {
        bool code = false;
        for(size_t i = 0; i < nlines; ++i) {
            size_t lead = 0;
            while(lead < lines[i].size() && lines[i][lead] == ' ') lead++;
            bool fence = lines[i].compare(lead, 3, "```") == 0 || lines[i].compare(lead, 3, "~~~") == 0;
            in_code[i] = code ? 1 : 0;
            if(fence) code = !code;
        }
    }

    // 标题级别
    std::vector<int> hlevel(nlines, 0);
    for(size_t i = 0; i < nlines; ++i) {
        if(!in_code[i]) hlevel[i] = md_heading_level_of(lines[i]);
    }

    // 行号变了(增删行)之后旧折叠就不可信了,顺手清掉失效项
    for(auto it = g_md_folded.begin(); it != g_md_folded.end();) {
        if(*it >= (int)nlines || hlevel[*it] == 0) it = g_md_folded.erase(it);
        else ++it;
    }

    // 折叠:被折叠标题之后、直到同级或更高级标题之前的所有行都藏起来
    std::vector<char> hidden(nlines, 0);
    for(int guard = 0; guard < 32; ++guard) {
        bool in_fold = false;
        int fold_level = 0;
        for(size_t i = 0; i < nlines; ++i) {
            if(in_fold && hlevel[i] && hlevel[i] <= fold_level) in_fold = false;
            hidden[i] = in_fold ? 1 : 0;
            if(!in_fold && hlevel[i] && g_md_folded.count((int)i)) {
                in_fold = true;
                fold_level = hlevel[i];
            }
        }
        if(!hidden[ml.caret_line]) break;
        // 光标跑进了折叠区,把盖住它的那个折叠展开
        int victim = -1;
        for(int j = ml.caret_line - 1; j >= 0; --j) {
            if(g_md_folded.count(j)) { victim = j; break; }
        }
        if(victim < 0) break;
        g_md_folded.erase(victim);
    }

    MdGeomSig sig{g_md_max_w, letter_space, line_space, g_settings.first_line_indent(), font};
    if(!(sig == g_md_geom_sig)) {
        g_md_geom_cache.clear();
        g_md_geom_sig = sig;
    }

    auto build_line_geom = [&](size_t i, const MdRender &d, int &indent_bytes, std::string &disp,
                               std::vector<MdRun> &druns) {
        disp = d.text;
        if(d.heading) disp += g_md_folded.count((int)i) ? "  [+]" : "  [-]";
        const bool caret_blank_line = ((int)i == ml.caret_line) && disp.empty();
        indent_bytes = 0;
        if(g_settings.first_line_indent() && !d.heading && !d.rule && !d.muted &&
           d.prefix_bytes == 0 && in_code[i] == 0 && (!disp.empty() || caret_blank_line)) {
            disp = "\xe3\x80\x80\xe3\x80\x80" + disp;
            indent_bytes = 6;
        }
        druns = d.runs;
        for(MdRun &r : druns) {
            r.lo += indent_bytes;
            r.hi += indent_bytes;
        }
        if(d.heading && !druns.empty()) druns.back().hi = (int)disp.size();
    };

    // 第一遍只算每行几何(y/高度)与光标位置;行几何按内容哈希缓存,只编辑一行时
    // 其余行直接命中。真正创建 LVGL label 放到第二遍,而且只做视口内的行。
    std::vector<MdPiece> pieces;
    std::vector<int> line_y(nlines, -1), line_hs(nlines, 0);
    int y = 0;
    int caret_x = -1, caret_y = -1;
    for(size_t i = 0; i < nlines; ++i) {
        if(hidden[i]) continue;
        bool is_caret = ((int)i == ml.caret_line);
        bool rule = false;
        int rows = 1;
        if(!is_caret) {
            size_t h = fnv1a_init();
            h = fnv1a_append(h, lines[i].data(), lines[i].size());
            char flags = (char)((in_code[i] ? 1 : 0) | (g_md_folded.count((int)i) ? 2 : 0));
            h = fnv1a_append(h, &flags, 1);
            if(i < g_md_geom_cache.size() && g_md_geom_cache[i].hash == h) {
                rule = g_md_geom_cache[i].rule;
                rows = g_md_geom_cache[i].rows;
            } else {
                MdRender d = md_build_line(lines[i], in_code[i] != 0, -1);
                rule = d.rule;
                if(!rule) {
                    int ib = 0;
                    std::string disp;
                    std::vector<MdRun> druns;
                    build_line_geom(i, d, ib, disp, druns);
                    md_layout_line(disp, druns, letter_space, g_md_max_w, pieces);
                    rows = 1;
                    for(const MdPiece &q : pieces)
                        if(q.row + 1 > rows) rows = q.row + 1;
                } else {
                    rows = 0;
                }
                if(g_md_geom_cache.size() <= i) g_md_geom_cache.resize(i + 1);
                g_md_geom_cache[i] = MdGeomEntry{h, rows, rule};
            }
        } else {
            MdRender d = md_build_line(lines[i], in_code[i] != 0, ml.caret_rel);
            rule = d.rule;
            if(!rule) {
                int ib = 0;
                std::string disp;
                std::vector<MdRun> druns;
                build_line_geom(i, d, ib, disp, druns);
                md_layout_line(disp, druns, letter_space, g_md_max_w, pieces);
                rows = 1;
                for(const MdPiece &q : pieces)
                    if(q.row + 1 > rows) rows = q.row + 1;
                md_caret_from_pieces(disp, pieces, md_display_offset(d, ml.caret_rel) + ib, letter_space,
                                     line_h, caret_x, caret_y);
                caret_y += y;
            }
        }
        int h = rule ? line_h : rows * line_h + md_para_extra(lines, i, in_code, line_h);
        line_y[i] = y;
        line_hs[i] = h;
        if(is_caret && !rule && editor_focus() && !g_search_panel) {
            // 行距和段后留白都挂在文字下面,亮带高度又算进了它们,直接 [y, y+h) 会让
            // 文字贴在带顶、下面空一大截;把文字块在带内竖直居中(带整体上移半个留白)。
            // 空行没输入时段后留白有时是 0,一打字就多出半行,亮带高度会跳变,
            // 所以按「这一行有文字时」的段距算,输入前后带高保持一致(代码块本来没段距)。
            int band_extra = in_code[i] ? 0 : line_h / 2;
            int text_h = rows * line_h - line_space;
            int band_h = rows * line_h + band_extra;
            int top = y - (band_h - text_h) / 2;
            g_md_focus_band = {0, top, g_md_max_w - 1, top + band_h - 1};
            g_md_focus_band_on = true;
        }
        y += h;
    }
    if(g_md_geom_cache.size() > nlines) g_md_geom_cache.resize(nlines);

    // 打字机模式:光标行钉在「编辑区正中再往上一行」。中线按**编辑区**算(下边取
    // chrome_bottom()),不含状态栏,不是屏幕正中。
    // 内容层整体下移 pad、高度也多出这一截,滚动范围因此上下各多出 pad 的空白,
    // 首行/末行都能落到 target——不留白的话 lv_obj_scroll_to_y 会把滚动量夹进
    // [0, 内容高-视口高],文首/文末的居中看着就像没生效。pad 的取值是反推出来的:
    // 末行需要的滚动量 = 可滚上限时刚好够,所以既不浪费空白也不会被夹。
    bool tw = editor_typewriter();
    bool caret_shown = caret_y >= 0 && !g_search_panel;
    int view_y = (int)lv_obj_get_y(g_md_view);
    int view_h = g_md_view_h;
    int center = (view_y + chrome_bottom()) / 2;
    int target = center - line_h;
    int pad = tw ? view_y + view_h - center : 0;
    // 普通聚焦模式首行行顶在内容层 y=0,亮带居中后顶部会超出半行多,被视口裁掉就
    // 显得字贴在带顶、下面留白。内容层下移一点,给亮带顶留出空间。
    if(!tw && editor_focus() && !g_search_panel) pad = (line_h / 2 + line_space) / 2 + 1;
    if(pad < 0) pad = 0;
    lv_obj_set_pos(g_md_content, 0, pad);
    lv_obj_set_height(g_md_content, (y > 0 ? y : letter_h) + pad);
    // 滚动范围是按子对象坐标算的,先把这一层排完版再滚动
    lv_obj_update_layout(g_md_view);

    if(caret_y >= 0) {
        int scroll;
        if(tw) {
            if(editor_focus() && line_y[ml.caret_line] >= 0 && line_hs[ml.caret_line] > 0) {
                // 打字机聚焦: 让光标行的文字块(连同亮带)中心落在编辑区正中。
                // 行距和段后留白都挂在文字下面,按光标行顶钉到 target 会让文字整体偏高。
                size_t li = ml.caret_line;
                int extra = md_para_extra(lines, li, in_code, line_h);
                int text_h = line_hs[li] - extra - line_space;
                scroll = view_y + pad + line_y[li] + text_h / 2 - center;
            } else {
                // 正文已经整体下移了 pad,要让光标行顶落在 target,滚这一点就够了
                scroll = view_y + pad + caret_y - target;
            }
        } else {
            scroll = (int)lv_obj_get_scroll_y(g_md_view);
            if(caret_y + pad - scroll < 0) scroll = caret_y + pad;
            else if(caret_y + line_h + pad - scroll > g_md_view_h)
                scroll = caret_y + line_h + pad - g_md_view_h;
        }
        lv_obj_scroll_to_y(g_md_view, scroll, LV_ANIM_OFF);
    }

    int scroll_y = (int)lv_obj_get_scroll_y(g_md_view);
    int vis_top = scroll_y - pad - line_h * 2;
    int vis_bot = scroll_y - pad + g_md_view_h + line_h * 2;
    int lbi = 0, rbi = 0;
    for(size_t i = 0; i < nlines; ++i) {
        if(line_y[i] < 0) continue;
        bool visible = line_hs[i] > 0 && line_y[i] + line_hs[i] >= vis_top && line_y[i] <= vis_bot;
        if(!visible && (int)i != ml.caret_line) continue;
        const int ly = line_y[i];
        MdRender d = md_build_line(lines[i], in_code[i] != 0, ((int)i == ml.caret_line) ? ml.caret_rel : -1);

        if(d.rule) {
            lv_obj_t *o = md_rule_in(g_md_rules, g_md_content, rbi++);
            obj_show(o);
            lv_obj_set_pos(o, 0, ly + letter_h / 2 - 1);
            lv_obj_set_size(o, g_md_max_w, 2);
            continue;
        }

        int indent_bytes = 0;
        std::string disp;
        std::vector<MdRun> druns;
        build_line_geom(i, d, indent_bytes, disp, druns);
        pieces.clear();
        md_layout_line(disp, druns, letter_space, g_md_max_w, pieces);

        lv_color_t color = d.heading   ? md_heading_color_for(d.level)
                           : d.quote   ? g_theme.quote
                           : d.muted   ? g_theme.muted
                                       : g_theme.fg;

        // 选区:落在本行的部分映射成显示坐标,再按排版碎片切成矩形
        if(sel_lo >= 0) {
            int lb = (int)ml.start[i];
            int le = lb + (int)lines[i].size();
            if(sel_hi > lb && sel_lo < le) {
                int a = sel_lo > lb ? sel_lo : lb;
                int b = sel_hi < le ? sel_hi : le;
                int d0 = md_display_offset(d, a - lb) + indent_bytes;
                int d1 = md_display_offset(d, b - lb) + indent_bytes;
                size_t before = g_md_sel_rects.size();
                md_sel_from_pieces(disp, pieces, d0, d1, letter_space, line_h, g_md_sel_rects);
                for(size_t k = before; k < g_md_sel_rects.size(); ++k) {
                    g_md_sel_rects[k].y1 += ly;
                    g_md_sel_rects[k].y2 += ly;
                }
            }
        }

        // 反白底块与着重号小方点:按排版碎片算好,交给内容层的绘制回调
        md_push_deco(disp, pieces, ly, line_h, letter_h, letter_space,
                     g_md_box_rects, g_md_dot_rects, g_md_wave_rects);

        for(const MdPiece &q : pieces) {
            int pw = g_md_max_w - q.x;
            if(pw < 1) pw = 1;
            std::string seg = disp.substr((size_t)q.lo, (size_t)(q.hi - q.lo));
            uint32_t decor = LV_TEXT_DECOR_NONE;
            if(q.st.underline) decor |= LV_TEXT_DECOR_UNDERLINE;
            if(q.st.strike) decor |= LV_TEXT_DECOR_STRIKETHROUGH;
            int nlab = q.faux_bold ? 2 : 1;
            for(int d2 = 0; d2 < nlab; ++d2) {
                lv_obj_t *o = md_label_in(g_md_labels, g_md_content, lbi++, q.font, letter_space, line_space);
                obj_show(o);
                lv_obj_set_pos(o, q.x + d2, ly + q.row * line_h);
                lv_obj_set_size(o, pw, letter_h);
                lv_label_set_text(o, seg.c_str());
                lv_obj_set_style_text_decor(o, (lv_text_decor_t)decor, 0);
                lv_color_t pc = color;
                if(q.st.invert) pc = g_theme.code_fg;
                else if(q.st.link) pc = g_theme.link;
                else if(q.st.marker) pc = g_theme.marker;
                lv_obj_set_style_text_color(o, pc, 0);
            }
        }
    }
    for(int k = lbi; k < (int)g_md_labels.size(); ++k) lv_obj_add_flag(g_md_labels[k], LV_OBJ_FLAG_HIDDEN);
    for(int k = rbi; k < (int)g_md_rules.size(); ++k) lv_obj_add_flag(g_md_rules[k], LV_OBJ_FLAG_HIDDEN);

    if(g_md_caret) {
        if(caret_shown) {
            if(caret_x > g_md_max_w - 2) caret_x = g_md_max_w - 2;
            if(caret_x < 0) caret_x = 0;
            obj_show(g_md_caret);
            lv_obj_set_pos(g_md_caret, caret_x, caret_y);
            lv_obj_set_size(g_md_caret, 2, letter_h);
            lv_obj_move_to_index(g_md_caret, -1);
        } else {
            lv_obj_add_flag(g_md_caret, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // 聚焦模式:光标行不动,上下盖两块罩把别处压暗。暗罩的「亮带」直接取上面那块亮带
    // 的几何,而不是去读光标对象的 coords:光标是在这一步之后才 set_pos 的,它的
    // coords 要等下一次排版才更新,这里读到的会落后一行(实测),亮带和暗罩就会差一行。
    // 亮带和内容层用的是同一次算出来的行坐标,两者都在内容层局部坐标里,只差一个
    // 内容层原点,拿它折算绝对坐标最稳。
    lv_area_t vp {};
    lv_obj_get_coords(g_md_view, &vp);
    lv_area_t org {};
    lv_obj_get_coords(g_md_content, &org);
    bool caret_on = g_md_focus_band_on && g_md_caret &&
                    !lv_obj_has_flag(g_md_caret, LV_OBJ_FLAG_HIDDEN);
    lv_area_t ca = vp;
    if(caret_on) {
        ca.y1 = org.y1 + g_md_focus_band.y1;
        ca.y2 = org.y1 + g_md_focus_band.y2;
    }
    focus_dim_update(caret_on, ca, vp);

    // 光标行的屏幕几何,给候选条定位用。行坐标和上面那块亮带是同一份(都在内容层局部
    // 坐标里),内容层的原点已经把重排的 pad 和这次的滚动都算进去了,加一下就成绝对坐标。
    if(caret_shown) {
        g_md_caret_line_x = org.x1 + caret_x;
        // 要用 caret_y(已经带上自动折行的行号),不是逻辑行的行顶:一行折成多行时
        // 光标停在第几行,候选条就得跟着摆在第几行下面。
        g_md_caret_line_top = org.y1 + caret_y;
        g_md_caret_line_pitch = line_h;
    } else {
        g_md_caret_line_top = -1;
        g_md_caret_line_pitch = 0;
    }
}

// 运行时拆除 Markdown 叠加层:只删叠加层/聚焦暗罩,textarea 本身原样保留,
// 于是未保存的正文、选区、撤销栈都不受影响。
static void editor_md_destroy_overlay() {
    if(g_md_view) lv_obj_delete(g_md_view);
    g_md_view = nullptr;
    g_md_content = nullptr;
    g_md_caret = nullptr;
    g_md_labels.clear();
    g_md_rules.clear();
    g_md_sel_rects.clear();
    g_md_box_rects.clear();
    g_md_dot_rects.clear();
    g_md_wave_rects.clear();
    g_md_focus_band_on = false;
    g_md_caret_line_top = -1;
    g_md_caret_line_pitch = 0;
    for(lv_obj_t *&o : g_focus_dim)
        if(o) { lv_obj_delete(o); o = nullptr; }
}

// Ctrl+M:即时开关 Markdown 实时渲染。写回设置(与设置面板同一项同步),再就地
// 增删叠加层——真正的 textarea 从头到尾不动,不会像整屏 render() 那样把正文读回文件。
static void editor_md_toggle_live() {
    if(!g_editor) return;
    if(editor_vertical()) { set_status("竖排模式始终按 Markdown 渲染"); return; }
    const bool on = !g_settings.markdown_render();
    g_settings.set("md_render", on ? "1" : "0");
    if(on) {
        if(!g_md_view) {
            lv_obj_update_layout(g_editor);
            editor_md_create(lv_obj_get_x(g_editor), lv_obj_get_y(g_editor),
                             lv_obj_get_width(g_editor), lv_obj_get_height(g_editor),
                             lv_obj_get_content_width(g_editor));
            // 叠在 textarea 正上方,但在输入法候选条/状态栏之下(整屏 render 时的创建顺序)。
            lv_obj_move_to_index(g_md_view, (int)lv_obj_get_index(g_editor) + 1);
        }
        editor_md_refresh();
    } else {
        editor_md_destroy_overlay();
        editor_sel_style_plain();
        editor_follow_cursor();
    }
    set_status(on ? "Markdown渲染: 开" : "Markdown渲染: 关");
    update_ime_bar();
}

// ---------------------------------------------------------------------------
// 只读 Markdown 渲染(阅读视图 / 历史预览)
//
// 复用编辑器那套行级排版:同样的隐藏标记、行内样式、代码围栏、分隔线、任务框。
// 区别只是没有光标、没有选区、没有折叠,滚动由调用方按行号驱动。
// ---------------------------------------------------------------------------

static void md_code_flags(const std::vector<std::string> &lines, std::vector<char> &in_code) {
    in_code.assign(lines.size(), 0);
    bool code = false;
    for(size_t i = 0; i < lines.size(); ++i) {
        size_t lead = 0;
        while(lead < lines[i].size() && lines[i][lead] == ' ') lead++;
        bool fence = lines[i].compare(lead, 3, "```") == 0 || lines[i].compare(lead, 3, "~~~") == 0;
        in_code[i] = code ? 1 : 0;
        if(fence) code = !code;
    }
}

static void md_readonly_create(int x, int y, int w, int h) {
    g_ro_view = lv_obj_create(g_root);
    lv_obj_set_pos(g_ro_view, x, y);
    lv_obj_set_size(g_ro_view, w, h);
    base_style(g_ro_view);
    lv_obj_set_style_radius(g_ro_view, 0, 0);
    lv_obj_set_style_border_width(g_ro_view, 0, 0);
    lv_obj_set_style_pad_all(g_ro_view, 0, 0);
    lv_obj_set_style_shadow_width(g_ro_view, 0, 0);
    lv_obj_set_scrollbar_mode(g_ro_view, LV_SCROLLBAR_MODE_OFF);

    g_ro_content = lv_obj_create(g_ro_view);
    lv_obj_set_pos(g_ro_content, 0, 0);
    lv_obj_set_size(g_ro_content, w, h);
    lv_obj_set_style_radius(g_ro_content, 0, 0);
    lv_obj_set_style_border_width(g_ro_content, 0, 0);
    lv_obj_set_style_pad_all(g_ro_content, 0, 0);
    lv_obj_set_style_shadow_width(g_ro_content, 0, 0);
    lv_obj_set_style_bg_opa(g_ro_content, LV_OPA_TRANSP, 0);
    // 同编辑器:内容层自己不能滚动,否则伪粗体多出的 1px 会冒出假滚动条横线。
    lv_obj_remove_flag(g_ro_content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(g_ro_content, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(g_ro_content, editor_md_draw_deco, LV_EVENT_DRAW_MAIN, nullptr);
}

// 把一段 Markdown 追加排到 content 的 start_y 处,返回排版后的新 y。标签/分隔线池
// 和装饰矩形表由调用方给:阅读视图复用全局池(每帧整体覆盖),AI 聊天每次重建
// 用自己那份,免得和编辑器/阅读视图互相串装饰。
static int md_render_block(lv_obj_t *content, std::vector<lv_obj_t *> &labels,
                           std::vector<lv_obj_t *> &rules, int &lbi, int &rbi, int start_y,
                           const std::string &text, int content_w, int line_space,
                           lv_color_t body_color, bool first_line_indent,
                           std::vector<lv_area_t> &boxes, std::vector<lv_area_t> &dots,
                           std::vector<lv_area_t> &waves, std::vector<int> *line_y_out) {
    if(!content || content_w <= 0) return start_y;
    const lv_font_t *font = g_editor_font ? g_editor_font : lv_font_default();
    const int letter_space = 0;
    const int letter_h = lv_font_get_line_height(font);
    const int line_h = letter_h + line_space;

    MdDoc doc;
    md_split_caret(text, 0, doc);
    std::vector<char> in_code;
    md_code_flags(doc.lines, in_code);
    if(line_y_out) line_y_out->assign(doc.lines.size(), 0);

    int y = start_y;
    for(size_t i = 0; i < doc.lines.size(); ++i) {
        if(line_y_out) (*line_y_out)[i] = y;
        MdRender d = md_build_line(doc.lines[i], in_code[i] != 0, -1);

        if(d.rule) {
            lv_obj_t *o = md_rule_in(rules, content, rbi++);
            obj_show(o);
            lv_obj_set_pos(o, 0, y + letter_h / 2 - 1);
            lv_obj_set_size(o, content_w, 2);
            y += line_h;
            continue;
        }

        std::string disp = d.text;
        int indent_bytes = 0;
        if(first_line_indent && !d.heading && !d.muted &&
           d.prefix_bytes == 0 && in_code[i] == 0 && !disp.empty()) {
            disp = "\xe3\x80\x80\xe3\x80\x80" + disp;
            indent_bytes = 6;
        }
        std::vector<MdRun> druns = d.runs;
        for(MdRun &r : druns) {
            r.lo += indent_bytes;
            r.hi += indent_bytes;
        }
        if(d.heading && !druns.empty()) druns.back().hi = (int)disp.size();

        std::vector<MdPiece> pieces;
        md_layout_line(disp, druns, letter_space, content_w, pieces);
        int rows = 1;
        for(const MdPiece &q : pieces)
            if(q.row + 1 > rows) rows = q.row + 1;
        int h = rows * line_h + md_para_extra(doc.lines, i, in_code, line_h);
        lv_color_t color = d.heading   ? md_heading_color_for(d.level)
                           : d.quote   ? g_theme.quote
                           : d.muted   ? g_theme.muted
                                       : body_color;

        md_push_deco(disp, pieces, y, line_h, letter_h, letter_space, boxes, dots, waves);

        for(const MdPiece &q : pieces) {
            int pw = content_w - q.x;
            if(pw < 1) pw = 1;
            std::string seg = disp.substr((size_t)q.lo, (size_t)(q.hi - q.lo));
            uint32_t decor = LV_TEXT_DECOR_NONE;
            if(q.st.underline) decor |= LV_TEXT_DECOR_UNDERLINE;
            if(q.st.strike) decor |= LV_TEXT_DECOR_STRIKETHROUGH;
            int nlab = q.faux_bold ? 2 : 1;
            for(int d2 = 0; d2 < nlab; ++d2) {
                lv_obj_t *o = md_label_in(labels, content, lbi++, q.font, letter_space, line_space);
                obj_show(o);
                lv_obj_set_pos(o, q.x + d2, y + q.row * line_h);
                lv_obj_set_size(o, pw, letter_h);
                lv_label_set_text(o, seg.c_str());
                lv_obj_set_style_text_decor(o, (lv_text_decor_t)decor, 0);
                lv_color_t pc = color;
                if(q.st.invert) pc = g_theme.code_fg;
                else if(q.st.link) pc = g_theme.link;
                else if(q.st.marker) pc = g_theme.marker;
                lv_obj_set_style_text_color(o, pc, 0);
            }
        }
        y += h;
    }
    return y;
}

static void md_readonly_build_cache(const std::string &text, int content_w, int line_space) {
    RoCache &c = g_ro_cache;
    c = RoCache{};
    c.content_w = content_w;
    c.line_space = line_space;
    c.first_line_indent = g_settings.first_line_indent();
    const lv_font_t *font = g_editor_font ? g_editor_font : lv_font_default();
    const int letter_h = lv_font_get_line_height(font);
    const int line_h = letter_h + line_space;
    md_split_caret(text, 0, c.doc);
    const std::vector<std::string> &lines = c.doc.lines;
    md_code_flags(lines, c.in_code);
    c.geom.resize(lines.size());
    std::vector<MdPiece> pieces;
    int y = 0;
    for(size_t i = 0; i < lines.size(); ++i) {
        MdRender d = md_build_line(lines[i], c.in_code[i] != 0, -1);
        int h = line_h;
        if(!d.rule) {
            std::string disp = d.text;
            int indent_bytes = 0;
            if(c.first_line_indent && !d.heading && !d.muted &&
               d.prefix_bytes == 0 && c.in_code[i] == 0 && !disp.empty()) {
                disp = "\xe3\x80\x80\xe3\x80\x80" + disp;
                indent_bytes = 6;
            }
            std::vector<MdRun> druns = d.runs;
            for(MdRun &r : druns) {
                r.lo += indent_bytes;
                r.hi += indent_bytes;
            }
            if(d.heading && !druns.empty()) druns.back().hi = (int)disp.size();
            md_layout_line(disp, druns, 0, content_w, pieces);
            int rows = 1;
            for(const MdPiece &q : pieces)
                if(q.row + 1 > rows) rows = q.row + 1;
            h = rows * line_h + md_para_extra(lines, i, c.in_code, line_h);
        }
        c.geom[i] = RoGeom{y, h};
        y += h;
    }
    c.total_h = y;
    c.valid = true;
}

static void md_readonly_refresh_visible() {
    if(!g_ro_view || !g_ro_content || !g_ro_cache.valid) return;
    lv_obj_update_layout(g_ro_view);
    RoCache &c = g_ro_cache;
    const lv_font_t *font = g_editor_font ? g_editor_font : lv_font_default();
    const int letter_h = lv_font_get_line_height(font);
    const int line_h = letter_h + c.line_space;
    const int view_h = (int)lv_obj_get_height(g_ro_view);
    const int scroll_y = (int)lv_obj_get_scroll_y(g_ro_view);
    const int vis_top = scroll_y - line_h * 2;
    const int vis_bot = scroll_y + view_h + line_h * 2;

    g_md_box_rects.clear();
    g_md_dot_rects.clear();
    g_md_wave_rects.clear();

    const std::vector<std::string> &lines = c.doc.lines;
    std::vector<MdPiece> pieces;
    int lbi = 0, rbi = 0;
    for(size_t i = 0; i < lines.size(); ++i) {
        const RoGeom &g = c.geom[i];
        if(g.y + g.h < vis_top || g.y > vis_bot) continue;
        const int ly = g.y;
        MdRender d = md_build_line(lines[i], c.in_code[i] != 0, -1);
        if(d.rule) {
            lv_obj_t *o = md_rule_in(g_ro_rules, g_ro_content, rbi++);
            obj_show(o);
            lv_obj_set_pos(o, 0, ly + letter_h / 2 - 1);
            lv_obj_set_size(o, c.content_w, 2);
            continue;
        }
        std::string disp = d.text;
        int indent_bytes = 0;
        if(c.first_line_indent && !d.heading && !d.muted &&
           d.prefix_bytes == 0 && c.in_code[i] == 0 && !disp.empty()) {
            disp = "\xe3\x80\x80\xe3\x80\x80" + disp;
            indent_bytes = 6;
        }
        std::vector<MdRun> druns = d.runs;
        for(MdRun &r : druns) {
            r.lo += indent_bytes;
            r.hi += indent_bytes;
        }
        if(d.heading && !druns.empty()) druns.back().hi = (int)disp.size();
        pieces.clear();
        md_layout_line(disp, druns, 0, c.content_w, pieces);
        lv_color_t color = d.heading ? md_heading_color_for(d.level)
                           : d.quote ? g_theme.quote
                           : d.muted ? g_theme.muted
                                     : g_theme.fg;
        md_push_deco(disp, pieces, ly, line_h, letter_h, 0,
                     g_md_box_rects, g_md_dot_rects, g_md_wave_rects);
        for(const MdPiece &q : pieces) {
            int pw = c.content_w - q.x;
            if(pw < 1) pw = 1;
            std::string seg = disp.substr((size_t)q.lo, (size_t)(q.hi - q.lo));
            uint32_t decor = LV_TEXT_DECOR_NONE;
            if(q.st.underline) decor |= LV_TEXT_DECOR_UNDERLINE;
            if(q.st.strike) decor |= LV_TEXT_DECOR_STRIKETHROUGH;
            int nlab = q.faux_bold ? 2 : 1;
            for(int d2 = 0; d2 < nlab; ++d2) {
                lv_obj_t *o = md_label_in(g_ro_labels, g_ro_content, lbi++, q.font, 0, c.line_space);
                obj_show(o);
                lv_obj_set_pos(o, q.x + d2, ly + q.row * line_h);
                lv_obj_set_size(o, pw, letter_h);
                lv_label_set_text(o, seg.c_str());
                lv_obj_set_style_text_decor(o, (lv_text_decor_t)decor, 0);
                lv_color_t pc = color;
                if(q.st.invert) pc = g_theme.code_fg;
                else if(q.st.link) pc = g_theme.link;
                else if(q.st.marker) pc = g_theme.marker;
                lv_obj_set_style_text_color(o, pc, 0);
            }
        }
    }
    for(int k = lbi; k < (int)g_ro_labels.size(); ++k) lv_obj_add_flag(g_ro_labels[k], LV_OBJ_FLAG_HIDDEN);
    for(int k = rbi; k < (int)g_ro_rules.size(); ++k) lv_obj_add_flag(g_ro_rules[k], LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(g_ro_content);
}

static void md_render_readonly(const std::string &text, int content_w, int line_space,
                               std::vector<int> *line_y_out) {
    if(!g_ro_view || !g_ro_content || content_w <= 0) return;
    md_readonly_build_cache(text, content_w, line_space);
    if(line_y_out) {
        line_y_out->resize(g_ro_cache.geom.size());
        for(size_t i = 0; i < g_ro_cache.geom.size(); ++i) (*line_y_out)[i] = g_ro_cache.geom[i].y;
    }
    int letter_h = lv_font_get_line_height(g_editor_font ? g_editor_font : lv_font_default());
    lv_obj_set_height(g_ro_content, g_ro_cache.total_h > 0 ? g_ro_cache.total_h : letter_h);
    // 滚动范围是按子对象坐标算的,先把这一层排完版,调用方再滚动
    lv_obj_update_layout(g_ro_view);
    md_readonly_refresh_visible();
}

// ---------------------------------------------------------------------------
// 竖排编辑器
//
// 与 Markdown 叠加层同一套路:lv_textarea 仍是唯一数据源,这一层按「格」重排,
// 每列是一个用 \n 连接的标签,参考线/选区/光标自己画。设置里的「文字方向」
// 选竖排时才创建,切换回横排就整个不存在。
// ---------------------------------------------------------------------------

static bool editor_vertical() {
    return g_settings.editor_orientation() == "vertical";
}

static const lv_font_t *editor_font() {
    return g_editor_font ? g_editor_font : lv_font_default();
}

// 提示写作的题目:只有「提示写作」起始的这次编辑才有(新建/编辑已有日记都没有)。
static std::string editor_prompt_text() {
    if(g_quick_slot >= 0 || !g_edit_file.empty() || g_prompt.empty()) return "";
    return "提示:" + g_prompt;
}

// Ctrl+P 生成完提示后就地刷新题目显示,不重建 textarea(未保存正文、光标、撤销栈都保留)。
static void editor_prompt_refresh() {
    if(!g_editor) return;
    if(editor_vertical()) {
        if(g_vt_view) editor_vt_refresh();
        return;
    }
    int editor_y = ui_px(8);
    bool show = g_quick_slot < 0 && g_file_edit_path.empty() && g_edit_file.empty() && !g_prompt.empty();
    if(show) {
        std::string text = "提示: " + g_prompt;
        if(g_prompt_label) {
            lv_label_set_text(g_prompt_label, text.c_str());
        } else {
            g_prompt_label = label(g_root, text, 8, 8, 1008);
            lv_obj_set_style_text_color(g_prompt_label, g_theme.muted, 0);
        }
        lv_obj_update_layout(g_prompt_label);
        editor_y = lv_obj_get_y(g_prompt_label) + lv_obj_get_height(g_prompt_label) + ui_px(6);
    } else if(g_prompt_label) {
        lv_obj_delete(g_prompt_label);
        g_prompt_label = nullptr;
    }
    int editor_h = chrome_bottom() - editor_y;
    lv_obj_set_pos(g_editor, 8, editor_y);
    lv_obj_set_size(g_editor, 1008, editor_h);
    lv_obj_update_layout(g_editor);
    if(g_md_view) {
        lv_obj_set_pos(g_md_view, 8, editor_y);
        lv_obj_set_size(g_md_view, 1008, editor_h);
        g_md_view_h = editor_h;
        editor_md_refresh();
    } else {
        editor_follow_cursor();
    }
}

// lv_obj_remove_flag(HIDDEN) 不管当前是不是隐藏都会整块失效,每帧对可见标签调一次
// 会把整屏拖进重绘。只在确实隐藏时才清标志。
static void obj_show(lv_obj_t *o) {
    if(o && lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
}

// 参考线画在视口自己的图层上,子标签之后绘制,正好压在线右侧。
static void vt_guides_release() {
    if(g_vt_guide_buf) {
        free(g_vt_guide_buf);
        g_vt_guide_buf = nullptr;
    }
    g_vt_guides = nullptr;
    g_vt_guide_w = g_vt_guide_h = 0;
    g_vt_guide_col = 0;
    g_vt_guide_style = -1;
}

// 参考线只是几何图案,和正文无关。预渲染进一张 A8 遮罩图,换字号/主题/开关时才重画,
// 平时每帧只画这一张图。以前在 DRAW_MAIN 里逐点画,dot 样式一列一百多个 1px 矩形,
// 一次按键重绘要生成两三千个 draw task,单帧从 6ms 涨到 180ms。
static void vt_guides_sync() {
    if(!g_vt_view) return;
    if(!g_settings.vertical_reference_line()) {
        if(g_vt_guides) lv_obj_add_flag(g_vt_guides, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    int w = g_vt_m.w, h = g_vt_m.h;
    if(w <= 0 || h <= 0) return;

    std::string sk = g_settings.vertical_reference_line_style();
    int style = sk == "dash" ? 1 : sk == "dot" ? 2 : 0;
    bool same = g_vt_guides && g_vt_guide_w == w && g_vt_guide_h == h &&
                g_vt_guide_col == g_vt_m.colAdvance && g_vt_guide_style == style &&
                lv_color_eq(g_vt_guide_color, g_theme.muted);
    if(same) {
        obj_show(g_vt_guides);
        return;
    }

    if(g_vt_guides && g_vt_guide_buf && (g_vt_guide_w != w || g_vt_guide_h != h)) {
        // 先分配新的再释放旧的:分配失败时 canvas 仍指向一块有效内存。
        uint8_t *nb = (uint8_t *)malloc((size_t)w * (size_t)h);
        if(!nb) return;
        free(g_vt_guide_buf);
        g_vt_guide_buf = nb;
        lv_canvas_set_buffer(g_vt_guides, g_vt_guide_buf, w, h, LV_COLOR_FORMAT_A8);
    }
    if(!g_vt_guide_buf) {
        g_vt_guide_buf = (uint8_t *)malloc((size_t)w * (size_t)h);
        if(!g_vt_guide_buf) return;
    }
    if(!g_vt_guides) {
        g_vt_guides = lv_canvas_create(g_vt_view);
        lv_obj_set_style_radius(g_vt_guides, 0, 0);
        lv_obj_set_style_border_width(g_vt_guides, 0, 0);
        lv_obj_set_style_pad_all(g_vt_guides, 0, 0);
        lv_obj_set_style_bg_opa(g_vt_guides, LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(g_vt_guides, LV_OBJ_FLAG_SCROLLABLE);
    }
    memset(g_vt_guide_buf, 0, (size_t)w * (size_t)h);

    // 参考线落在两列之间的空档正中。列宽和间距都随字号变,这里现算而不是写死。
    int lh = lv_font_get_line_height(editor_font());
    int gap = g_vt_m.colAdvance - lh;
    if(gap < 2) gap = 2;
    int rightX = w - g_vt_m.colAdvance + lh + gap / 2;
    int step = style == 1 ? 8 : style == 2 ? 4 : 1;
    int seg = style == 1 ? 5 : style == 2 ? 1 : h;
    for(int i = 0; i <= g_vt_m.cols; ++i) {
        int gx = rightX - i * g_vt_m.colAdvance;
        if(gx < 0 || gx >= w) continue;
        for(int y = 0; y < h; y += step) {
            int h2 = seg;
            if(y + h2 > h) h2 = h - y;
            if(h2 <= 0) continue;
            memset(g_vt_guide_buf + (size_t)y * (size_t)w + gx, LV_OPA_50, (size_t)h2);
        }
    }

    lv_canvas_set_buffer(g_vt_guides, g_vt_guide_buf, w, h, LV_COLOR_FORMAT_A8);
    lv_obj_set_style_image_recolor(g_vt_guides, g_theme.muted, 0);
    lv_obj_set_style_image_recolor_opa(g_vt_guides, LV_OPA_COVER, 0);
    lv_obj_set_pos(g_vt_guides, g_vt_m.x, g_vt_m.y);
    lv_obj_set_size(g_vt_guides, w, h);
    lv_obj_move_to_index(g_vt_guides, 0);   // 垫到所有列标签下面
    obj_show(g_vt_guides);
    g_vt_guide_w = w;
    g_vt_guide_h = h;
    g_vt_guide_col = g_vt_m.colAdvance;
    g_vt_guide_style = style;
    g_vt_guide_color = g_theme.muted;
}

// 竖排的装饰几何与 ESP32 对齐:反白是整格实心块,下划线/删除线是列左侧/中央的
// 竖线(横排的线画在字下,竖排就得画在列的侧向),着重号是每行一个 3×3 小方块。
static void editor_vt_draw_deco(lv_event_t *e) {
    if(g_vt_box_rects.empty() && g_vt_deco_rects.empty()) return;
    lv_layer_t *layer = lv_event_get_layer(e);
    if(!layer) return;
    lv_area_t org;
    lv_obj_get_coords(g_vt_view, &org);
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.radius = 0;
    dsc.border_width = 0;
    dsc.bg_opa = LV_OPA_COVER;
    auto draw_tbl = [&](const std::vector<lv_area_t> &tbl, lv_color_t color) {
        dsc.bg_color = color;
        for(const lv_area_t &a : tbl) {
            lv_area_t r{a.x1 + org.x1, a.y1 + org.y1, a.x2 + org.x1, a.y2 + org.y1};
            lv_draw_rect(layer, &dsc, &r);
        }
    };
    draw_tbl(g_vt_box_rects, g_theme.code_bg);
    draw_tbl(g_vt_deco_rects, g_theme.deco);
}

static lv_obj_t *vt_col_at(int idx) {
    if(idx < (int)g_vt_cols.size()) return g_vt_cols[idx];
    lv_obj_t *o = lv_label_create(g_vt_view);
    lv_label_set_long_mode(o, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(o, editor_font(), 0);
    lv_obj_set_style_text_letter_space(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    // LVGL 的 label 默认带 "Text"(LV_WIDGETS_HAS_DEFAULT_VALUE)。空列不会走到
    // set_text,不先清掉就会在列顶留下这个词。
    lv_label_set_text(o, "");
    g_vt_cols.push_back(o);
    g_vt_col_txt.emplace_back();
    return o;
}

// 提示词的竖列:只用弱化色,与正文区分。
static lv_obj_t *vt_prompt_col_at(int idx) {
    if(idx < (int)g_vt_prompt_cols.size()) return g_vt_prompt_cols[idx];
    lv_obj_t *o = lv_label_create(g_vt_view);
    lv_label_set_long_mode(o, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(o, editor_font(), 0);
    lv_obj_set_style_text_color(o, g_theme.muted, 0);
    lv_obj_set_style_text_letter_space(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_label_set_text(o, "");
    g_vt_prompt_cols.push_back(o);
    g_vt_prompt_txt.emplace_back();
    return o;
}

// 列里有带样式的格时整列改成逐格标签:紧贴该列,尺寸一格一拍。
static lv_obj_t *vt_cell_at(int idx) {
    if(idx < (int)g_vt_cells.size()) return g_vt_cells[idx];
    lv_obj_t *o = lv_label_create(g_vt_view);
    lv_label_set_long_mode(o, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_letter_space(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_label_set_text(o, "");
    g_vt_cells.push_back(o);
    g_vt_cell_txt.emplace_back();
    return o;
}

static lv_obj_t *vt_mark_at(int idx) {
    if(idx < (int)g_vt_marks.size()) return g_vt_marks[idx];
    lv_obj_t *o = lv_obj_create(g_vt_view);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_bg_color(o, g_theme.accent, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    g_vt_marks.push_back(o);
    return o;
}

static lv_color_t vt_cell_color(const VerticalCell &c) {
    if(c.style.invert) return g_theme.code_fg;
    if(c.style.link) return g_theme.link;
    if(c.style.marker) return g_theme.marker;
    if(c.kind == VerticalCellKind::Heading) return md_heading_color_for(c.headingLevel);
    if(c.kind == VerticalCellKind::Quote) return g_theme.quote;
    if(c.kind == VerticalCellKind::Muted || c.kind == VerticalCellKind::Rule) return g_theme.muted;
    return g_theme.fg;
}

// ---------------------------------------------------------------------------
// 竖排标点
//
// 横排标点的墨迹是给横排设计的:、。，在字面左下角,：；！？贴着左边。竖排里
// 这些得挪到格的右上角(句读)或居中。字体自带竖排表现形(︵︶ ︽︾ ﹁﹂ ﹃﹄ ︱ 那批)
// 就直接换码点,让字体给真正的竖排字形;字体没有的(︐︑︒︓︔︕︖︙ 全缺)才退回
// 平移:把原字形在格内挪一下,不去动字库。
// ---------------------------------------------------------------------------

// 横排标点 → 竖排表现形(与 ESP32 同一张表)
static uint32_t vt_punct_cp(uint32_t cp) {
    switch(cp) {
    case 0x3001: return 0xFE11;  // 、 → ︑
    case 0x3002: return 0xFE12;  // 。 → ︒
    case 0xFF0C: return 0xFE10;  // ， → ︐
    case 0xFF61: return 0xFE12;  // ｡ → ︒
    case 0xFF62: return 0xFE41;  // ｢ → ﹁
    case 0xFF63: return 0xFE42;  // ｣ → ﹂
    case 0xFF64: return 0xFE11;  // ､ → ︑
    case 0xFF1A: return 0xFE13;  // ： → ︓
    case 0xFF1B: return 0xFE14;  // ； → ︔
    case 0xFF01: return 0xFE15;  // ！ → ︕
    case 0xFF1F: return 0xFE16;  // ？ → ︖
    case 0x2026: return 0xFE19;  // … → ︙
    case 0xFF08: return 0xFE35;  // （ → ︵
    case 0xFF09: return 0xFE36;  // ） → ︶
    case 0x3008: return 0xFE3F;  // 〈 → ︿
    case 0x3009: return 0xFE40;  // 〉 → ﹀
    case 0x300A: return 0xFE3D;  // 《 → ︽
    case 0x300B: return 0xFE3E;  // 》 → ︾
    case 0x300C: return 0xFE41;  // 「 → ﹁
    case 0x300D: return 0xFE42;  // 」 → ﹂
    case 0x300E: return 0xFE43;  // 『 → ﹃
    case 0x300F: return 0xFE44;  // 』 → ﹄
    case 0x201C: return 0xFE41;  // “ → ﹁
    case 0x201D: return 0xFE42;  // ” → ﹂
    case 0x2018: return 0xFE43;  // ‘ → ﹃
    case 0x2019: return 0xFE44;  // ’ → ﹄
    case 0x2014: return 0xFE31;  // — → ︱
    default: return 0;
    }
}

// 字库里有这个字形吗。必须看 is_placeholder:缺字时 FreeType 会退回 .notdef,
// 而这份字体的 .notdef 是有轮廓的方框,靠 box_w 判会把缺字当成有字。
static bool vt_font_has_glyph(const lv_font_t *f, uint32_t cp) {
    if(!f) return false;
    lv_font_glyph_dsc_t dsc {};
    if(!lv_font_get_glyph_dsc(f, &dsc, cp, 0)) return false;
    if(dsc.is_placeholder) return false;
    return dsc.box_w > 0 || dsc.box_h > 0;
}

static std::string vt_utf8_from_cp(uint32_t cp) {
    std::string s;
    if(cp < 0x80) {
        s += (char)cp;
    } else if(cp < 0x800) {
        s += (char)(0xC0 | (cp >> 6));
        s += (char)(0x80 | (cp & 0x3F));
    } else if(cp < 0x10000) {
        s += (char)(0xE0 | (cp >> 12));
        s += (char)(0x80 | ((cp >> 6) & 0x3F));
        s += (char)(0x80 | (cp & 0x3F));
    } else {
        s += (char)(0xF0 | (cp >> 18));
        s += (char)(0x80 | ((cp >> 12) & 0x3F));
        s += (char)(0x80 | ((cp >> 6) & 0x3F));
        s += (char)(0x80 | (cp & 0x3F));
    }
    return s;
}

// 整格正好一个字符时给出它的码点;空串/多字符格返回 0
static uint32_t vt_cell_cp(const std::string &g) {
    if(g.empty()) return 0;
    unsigned char c = (unsigned char)g[0];
    size_t n = 1;
    uint32_t cp = c;
    if((c & 0xE0) == 0xC0) { n = 2; cp = c & 0x1F; }
    else if((c & 0xF0) == 0xE0) { n = 3; cp = c & 0x0F; }
    else if((c & 0xF8) == 0xF0) { n = 4; cp = c & 0x07; }
    if(n != g.size()) return 0;
    for(size_t k = 1; k < n; ++k) {
        unsigned char cc = (unsigned char)g[k];
        if((cc & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (cc & 0x3F);
    }
    return cp;
}

// 字体没有竖排字形、只能平移的几类。TopRight/MidRight 是格内偏移,Stack 是省略号:
// 横排的三点要竖过来,平移做不到,改画三个小方点。
enum class VtPunctPlace { None, TopRight, MidRight, Stack };

static VtPunctPlace vt_punct_place(uint32_t cp) {
    switch(cp) {
    case 0x3001: case 0x3002: case 0xFF0C: case 0xFF61: case 0xFF64:
        return VtPunctPlace::TopRight;  // 、。，｡､ → 右上角
    case 0xFF1A: case 0xFF1B: case 0xFF01: case 0xFF1F:
        return VtPunctPlace::MidRight;  // ：；！？ → 向右居中
    case 0x2026:
        return VtPunctPlace::Stack;
    default: return VtPunctPlace::None;
    }
}

// 该列有没有需要格内挪位的格。有的话整列得逐格摆,列标签没法只挪其中一格。
static bool vt_col_has_placed_punct(const std::vector<VerticalCell> &cells, int start, int end) {
    for(int i = start; i < end; ++i)
        if(vt_punct_place(vt_cell_cp(cells[i].glyph)) != VtPunctPlace::None) return true;
    return false;
}

// 同上,给不是格数据的整串文字(提示词列)用
static bool vt_needs_place(const std::string &s) {
    for(size_t p = 0; p < s.size();) {
        size_t n = md_utf8_step(s, p);
        if(vt_punct_place(vt_cell_cp(s.substr(p, n - p))) != VtPunctPlace::None) return true;
        p = n;
    }
    return false;
}

// 整串过一遍竖排标点(提示词列不走格数据,自己换码点)
static std::string vt_punct_text(const std::string &s, const lv_font_t *f) {
    std::string out;
    for(size_t p = 0; p < s.size();) {
        size_t n = md_utf8_step(s, p);
        std::string ch = s.substr(p, n - p);
        uint32_t vcp = vt_punct_cp(vt_cell_cp(ch));
        out += (vcp && vt_font_has_glyph(f, vcp)) ? vt_utf8_from_cp(vcp) : ch;
        p = n;
    }
    return out;
}

// 格内偏移(相对格的左上角,格宽是 lh)。字体行高 = 字号(Go-Lava 的 ascent+descent
// 正好是一个 em),所以按 lh 取分数就能落在该落的地方。
static lv_point_t vt_punct_offset(VtPunctPlace pl, int lh) {
    if(pl == VtPunctPlace::TopRight) return {lh / 2, -lh / 2};
    if(pl == VtPunctPlace::MidRight) return {lh / 3, 0};
    return {0, 0};
}

static bool vt_cell_is_ascii_alnum(const std::vector<VerticalCell> &cells, int idx) {
    if(idx < 0 || idx >= (int)cells.size()) return false;
    const std::string &g = cells[idx].glyph;
    if(g.size() != 1) return false;
    unsigned char c = (unsigned char)g[0];
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

// ASCII 直引号在竖排里按开合次序换成竖排引号(﹁﹂ / ﹃﹄)。词内的撇号(don't)不动,
// 否则英文单词会被拆成引号对。
static void vt_normalize_quotes(std::vector<VerticalCell> &cells, const lv_font_t *f) {
    bool dq_open = true, sq_open = true;
    for(size_t i = 0; i < cells.size(); ++i) {
        uint32_t cp = vt_cell_cp(cells[i].glyph);
        bool dq = (cp == '"' || cp == 0xFF02);        // " / ＂
        bool sq = (cp == '\'' || cp == 0xFF07);       // ' / ＇
        if(!dq && !sq) continue;
        if(sq && cp == '\'' && vt_cell_is_ascii_alnum(cells, (int)i - 1) &&
           vt_cell_is_ascii_alnum(cells, (int)i + 1))
            continue;
        uint32_t want = dq ? (dq_open ? 0xFE41 : 0xFE42) : (sq_open ? 0xFE43 : 0xFE44);
        if(!vt_font_has_glyph(f, want)) continue;
        cells[i].glyph = vt_utf8_from_cp(want);
        if(dq) dq_open = !dq_open;
        else sq_open = !sq_open;
    }
}

// 逐格过一遍竖排标点:能换竖排字形的换掉,换不了的留在原字形上由渲染层挪位。
static void vt_apply_punct(VerticalData &data, const lv_font_t *f) {
    if(!f) return;
    for(auto &cells : data.cells) {
        vt_normalize_quotes(cells, f);
        for(auto &c : cells) {
            uint32_t cp = vt_cell_cp(c.glyph);
            if(!cp) continue;
            uint32_t vcp = vt_punct_cp(cp);
            if(vcp && vt_font_has_glyph(f, vcp)) c.glyph = vt_utf8_from_cp(vcp);
        }
    }
}

static void editor_vt_create(int x, int y, int w, int h) {
    g_vt_cols.clear();
    g_vt_marks.clear();
    g_vt_cells.clear();
    g_vt_prompt_cols.clear();
    g_vt_col_txt.clear();
    g_vt_cell_txt.clear();
    g_vt_prompt_txt.clear();
    g_vt_box_rects.clear();
    g_vt_deco_rects.clear();
    g_ed_sel_anchor = -1;
    g_vt_scroll = 0;
    g_vt_h = h;

    g_vt_view = lv_obj_create(g_root);
    lv_obj_set_pos(g_vt_view, x, y);
    lv_obj_set_size(g_vt_view, w, h);
    lv_obj_set_style_radius(g_vt_view, 0, 0);
    lv_obj_set_style_border_width(g_vt_view, 0, 0);
    lv_obj_set_style_pad_all(g_vt_view, 0, 0);
    lv_obj_set_style_shadow_width(g_vt_view, 0, 0);
    lv_obj_set_style_bg_color(g_vt_view, g_theme.bg, 0);
    lv_obj_set_style_bg_opa(g_vt_view, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(g_vt_view, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(g_vt_view, editor_vt_draw_deco, LV_EVENT_DRAW_MAIN, nullptr);

    g_vt_caret = lv_obj_create(g_vt_view);
    lv_obj_set_style_radius(g_vt_caret, 0, 0);
    lv_obj_set_style_border_width(g_vt_caret, 0, 0);
    lv_obj_set_style_pad_all(g_vt_caret, 0, 0);
    lv_obj_set_style_shadow_width(g_vt_caret, 0, 0);
    lv_obj_set_style_bg_color(g_vt_caret, g_theme.accent, 0);
    lv_obj_set_style_bg_opa(g_vt_caret, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_vt_caret, LV_OBJ_FLAG_SCROLLABLE);
    // 尺寸/坐标是存进样式的,要跑一次布局才落到 coords 上;刷新时要读视口宽度,
    // 不先更新的话拿到的是 0,整列会被排到屏幕外。
    lv_obj_update_layout(g_vt_view);
}

static void editor_vt_destroy_overlay() {
    if(g_vt_view) lv_obj_delete(g_vt_view);
    g_vt_view = nullptr;
    g_vt_caret = nullptr;
    vt_guides_release();
    g_vt_cols.clear();
    g_vt_marks.clear();
    g_vt_cells.clear();
    g_vt_prompt_cols.clear();
    std::vector<std::string>().swap(g_vt_col_txt);
    std::vector<std::string>().swap(g_vt_cell_txt);
    std::vector<std::string>().swap(g_vt_prompt_txt);
    std::vector<lv_area_t>().swap(g_vt_box_rects);
    std::vector<lv_area_t>().swap(g_vt_deco_rects);
    g_vt_data = VerticalData{};
    g_vt_doc = MdDoc{};
    g_ed_sel_anchor = -1;
}

static void editor_vt_refresh() {
    if(!g_vt_view || !g_editor) return;
    const char *ctxt = lv_textarea_get_text(g_editor);
    if(ctxt && strlen(ctxt) > kVerticalVtMaxBytes) {
        editor_vt_destroy_overlay();
        if(g_settings.markdown_render()) {
            lv_obj_update_layout(g_editor);
            editor_md_create(lv_obj_get_x(g_editor), lv_obj_get_y(g_editor),
                             lv_obj_get_width(g_editor), lv_obj_get_height(g_editor),
                             lv_obj_get_content_width(g_editor));
            lv_obj_move_to_index(g_md_view, (int)lv_obj_get_index(g_editor) + 1);
            editor_md_refresh();
        } else {
            editor_sel_style_plain();
            editor_follow_cursor();
        }
        set_status("竖排正文过大，已切换为横排");
        update_ime_bar();
        return;
    }
    g_vt_box_rects.clear();
    g_vt_deco_rects.clear();
    std::string text = ctxt ? ctxt : "";
    uint32_t caret_byte = lv_text_encoded_get_byte_id(ctxt ? ctxt : "",
                                                      lv_textarea_get_cursor_pos(g_editor));
    MdDoc ml;
    md_split_caret(text, caret_byte, ml);

    bool md_on = g_settings.markdown_render();
    // 行号变了之后旧折叠不可信,顺手清掉失效项
    for(auto it = g_md_folded.begin(); it != g_md_folded.end();) {
        if(*it >= (int)ml.lines.size() || md_heading_level_of(ml.lines[*it]) == 0)
            it = g_md_folded.erase(it);
        else ++it;
    }

    int lh = lv_font_get_line_height(editor_font());
    int vt_w = lv_obj_get_width(g_vt_view);
    g_vt_m = vertical_metrics(0, 0, vt_w, g_vt_h, lh);

    // 提示写作的题目竖排在右侧:正文整块让出左边,提示自己占最右的若干列。
    // 提示列数与正文列数一样受窗口高度限制,最多占一半宽度,免得正文挤没了。
    std::string prompt = vt_punct_text(editor_prompt_text(), editor_font());
    int prompt_cols = 0;
    if(!prompt.empty()) {
        int chars = 0;
        for(size_t p = 0; p < prompt.size();) {
            p = md_utf8_step(prompt, p);
            ++chars;
        }
        int need = (chars + g_vt_m.rows - 1) / g_vt_m.rows;
        int cap = g_vt_m.cols / 2;
        if(need > cap) need = cap;
        if(need > 0) {
            prompt_cols = need;
            g_vt_m = vertical_metrics(0, 0, vt_w - need * g_vt_m.colAdvance, g_vt_h, lh);
        }
    }

    auto hidden = vertical_fold_hidden(ml.lines, &g_md_folded, md_on);
    // 光标跑进折叠区时把它展开,否则打字看不见
    if(ml.caret_line < (int)hidden.size() && hidden[ml.caret_line]) {
        for(int j = ml.caret_line - 1; j >= 0; --j) {
            if(g_md_folded.count(j)) { g_md_folded.erase(j); break; }
        }
        hidden = vertical_fold_hidden(ml.lines, &g_md_folded, md_on);
    }

    g_vt_data = build_vertical_data(ml.lines, g_vt_m.rows, &hidden, md_on, &g_md_folded,
                                    ml.caret_line, ml.caret_rel,
                                    g_settings.first_line_indent());
    VerticalData &data = g_vt_data;
    vt_apply_punct(data, editor_font());

    int cursorCol = vertical_find_col(data, ml.caret_line, ml.caret_rel);
    bool tw = editor_typewriter();
    if(tw) {
        g_vt_scroll = cursorCol - g_vt_m.cols / 2;
    } else {
        if(cursorCol < g_vt_scroll) g_vt_scroll = cursorCol;
        if(cursorCol >= g_vt_scroll + g_vt_m.cols) g_vt_scroll = cursorCol - g_vt_m.cols + 1;
    }
    int maxScroll = (int)data.cols.size() - g_vt_m.cols;
    if(maxScroll < 0) maxScroll = 0;
    // 打字机模式下上下都不夹:首列/末列也要能停在正中,越界的列由下面的绘制循环
    // 跳过,自然变成留白(和横排那条走同一个思路)。
    if(!tw && g_vt_scroll > maxScroll) g_vt_scroll = maxScroll;
    if(!tw && g_vt_scroll < 0) g_vt_scroll = 0;
    vt_guides_sync();

    int right = g_vt_m.x + g_vt_m.w - g_vt_m.colAdvance;
    int col_h = g_vt_m.rows * g_vt_m.rowAdvance;
    int cell_i = 0;

    for(int ci = 0; ci < g_vt_m.cols; ++ci) {
        int colIdx = g_vt_scroll + ci;
        if(colIdx < 0 || colIdx >= (int)data.cols.size()) {
            if(ci < (int)g_vt_cols.size()) lv_obj_add_flag(g_vt_cols[ci], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const VerticalCol &col = data.cols[colIdx];
        const std::vector<VerticalCell> &cells = data.cells[col.lineIdx];

        bool styled = false;
        for(int i = col.start; i < col.end && !styled; ++i)
            styled = cells[i].style.bold || cells[i].style.italic || cells[i].style.strike ||
                     cells[i].style.underline || cells[i].style.invert || cells[i].style.emph ||
                     cells[i].style.wavy || cells[i].style.link || cells[i].style.marker;
        // 有需要格内挪位的竖排标点时整列也得逐格摆:列标签里没法只挪其中一个字
        bool punct = !styled && vt_col_has_placed_punct(cells, col.start, col.end);

        if(styled || punct) {
            // 带样式的列整列改成逐格标签:每格一个字符、用自己的字体和颜色,
            // 伪粗体的格再多画一层偏移 1px 的副本。
            lv_obj_add_flag(vt_col_at(ci), LV_OBJ_FLAG_HIDDEN);
            int cx = right - ci * g_vt_m.colAdvance;
            int row = 0;
            for(int i = col.start; i < col.end; ++i, ++row) {
                const VerticalCell &c = cells[i];
                bool faux = false;
                const lv_font_t *f = md_style_font(c.style, faux);
                int cy = g_vt_m.y + row * g_vt_m.rowAdvance;
                if(c.style.invert) {
                    // 反白块铺满整格行距,否则连续反白的两字之间会露出 2px 缝
                    bool next_inv = (i + 1 < col.end) && cells[i + 1].style.invert;
                    int bh = next_inv ? g_vt_m.rowAdvance : lh;
                    g_vt_box_rects.push_back({cx, cy, cx + lh - 1, cy + bh - 1});
                }
                VtPunctPlace pl = vt_punct_place(vt_cell_cp(c.glyph));
                lv_point_t off = vt_punct_offset(pl, lh);
                for(int d = 0; d < (faux ? 2 : 1); ++d) {
                    int si = cell_i++;
                    lv_obj_t *g = vt_cell_at(si);
                    obj_show(g);
                    lv_obj_set_style_text_font(g, f, 0);
                    lv_obj_set_style_text_decor(g, LV_TEXT_DECOR_NONE, 0);
                    lv_obj_set_style_text_color(g, vt_cell_color(c), 0);
                    lv_obj_set_pos(g, cx + d + off.x, cy + off.y);
                    lv_obj_set_size(g, lh, g_vt_m.rowAdvance);
                    // 省略号画成小方点,横排那三个点就别再画了
                    if(pl == VtPunctPlace::Stack) {
                        if(!g_vt_cell_txt[si].empty()) {
                            lv_label_set_text(g, "");
                            g_vt_cell_txt[si].clear();
                        }
                    } else if(g_vt_cell_txt[si] != c.glyph) {
                        lv_label_set_text(g, c.glyph.c_str());
                        g_vt_cell_txt[si] = c.glyph;
                    }
                }
                if(pl == VtPunctPlace::Stack) {
                    // 省略号:横排的三点竖过来,平移做不到,画成三个小方点
                    int px = cx + lh / 2 - 1;
                    for(int py : {cy + 3, cy + lh / 2 - 1, cy + lh - 5})
                        g_vt_deco_rects.push_back({px, py, px + 2, py + 2});
                }
            }
            // 下划线/删除线是竖线,波浪线是折线:同意样式的连续格并成一条
            for(int flag = 0; flag < 3; ++flag) {
                int rs = -1;
                for(int i = col.start; i <= col.end; ++i) {
                    const MdStyle *s = i < col.end ? &cells[i].style : nullptr;
                    bool on = s && (flag == 0 ? s->underline : (flag == 1 ? s->strike : s->wavy));
                    if(on && rs < 0) rs = i;
                    if(rs >= 0 && !on) {
                        int row0 = rs - col.start, row1 = i - col.start;
                        int y0 = g_vt_m.y + row0 * g_vt_m.rowAdvance + 2;
                        int hh = (row1 - row0 - 1) * g_vt_m.rowAdvance + lh - 4;
                        if(hh > 0) {
                            if(flag == 2) {
                                vt_push_wave(cx - 4, y0, hh, g_vt_deco_rects);
                            } else {
                                int x0 = flag == 0 ? cx - 2 : cx + lh / 2;
                                int w0 = flag == 0 ? 1 : 2;
                                g_vt_deco_rects.push_back({x0, y0, x0 + w0 - 1, y0 + hh - 1});
                            }
                        }
                        rs = -1;
                    }
                }
            }
            for(int i = col.start; i < col.end; ++i) {
                if(!cells[i].style.emph) continue;
                int cy = g_vt_m.y + (i - col.start) * g_vt_m.rowAdvance + lh / 2 - 1;
                g_vt_deco_rects.push_back({cx - 6, cy, cx - 4, cy + 2});
            }
            continue;
        }

        std::string disp;
        for(int i = col.start; i < col.end; ++i) {
            if(i > col.start) disp += "\n";
            disp += cells[i].glyph;
        }
        lv_obj_t *o = vt_col_at(ci);
        obj_show(o);
        lv_obj_set_pos(o, right - ci * g_vt_m.colAdvance, g_vt_m.y);
        lv_obj_set_size(o, lh, col_h);
        lv_obj_set_style_text_line_space(o, g_vt_m.rowAdvance - lh, 0);
        lv_obj_set_style_text_color(
            o, col.start < col.end ? vt_cell_color(cells[col.start]) : g_theme.fg, 0);
        if(g_vt_col_txt[ci] != disp) {
            lv_label_set_text(o, disp.c_str());
            g_vt_col_txt[ci] = disp;
        }
    }
    for(int ci = g_vt_m.cols; ci < (int)g_vt_cols.size(); ++ci)
        lv_obj_add_flag(g_vt_cols[ci], LV_OBJ_FLAG_HIDDEN);

    // 提示词的列:从最右列往左排,每列顶天立地放满 rows 个字
    if(prompt_cols > 0) {
        std::vector<std::string> parts;
        std::string cur;
        int n = 0;
        for(size_t p = 0; p < prompt.size();) {
            size_t step = md_utf8_step(prompt, p);
            cur += prompt.substr(p, step - p);
            p = step;
            if(++n == g_vt_m.rows && (int)parts.size() + 1 < prompt_cols) {
                parts.push_back(cur);
                cur.clear();
                n = 0;
            }
        }
        if(!cur.empty()) parts.push_back(cur);
        int prow = g_vt_m.x + vt_w - g_vt_m.colAdvance;
        int pcol_h = g_vt_m.rows * g_vt_m.rowAdvance;
        for(int k = 0; k < (int)parts.size(); ++k) {
            int px = prow - k * g_vt_m.colAdvance;
            lv_obj_t *o = vt_prompt_col_at(k);
            if(vt_needs_place(parts[k])) {
                // 这一列里有要挪位的标点,整列逐字摆(与正文同一套偏移)
                lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
                int row = 0;
                for(size_t p = 0; p < parts[k].size(); ++row) {
                    size_t step = md_utf8_step(parts[k], p);
                    std::string ch = parts[k].substr(p, step - p);
                    p = step;
                    VtPunctPlace pl = vt_punct_place(vt_cell_cp(ch));
                    lv_point_t off = vt_punct_offset(pl, lh);
                    int cy = g_vt_m.y + row * g_vt_m.rowAdvance;
                    int si = cell_i++;
                    lv_obj_t *g = vt_cell_at(si);
                    obj_show(g);
                    lv_obj_set_style_text_font(g, editor_font(), 0);
                    lv_obj_set_style_text_decor(g, LV_TEXT_DECOR_NONE, 0);
                    lv_obj_set_style_text_color(g, g_theme.muted, 0);
                    lv_obj_set_pos(g, px + off.x, cy + off.y);
                    lv_obj_set_size(g, lh, g_vt_m.rowAdvance);
                    if(pl == VtPunctPlace::Stack) {
                        if(!g_vt_cell_txt[si].empty()) {
                            lv_label_set_text(g, "");
                            g_vt_cell_txt[si].clear();
                        }
                    } else if(g_vt_cell_txt[si] != ch) {
                        lv_label_set_text(g, ch.c_str());
                        g_vt_cell_txt[si] = ch;
                    }
                    if(pl == VtPunctPlace::Stack) {
                        int dx = px + lh / 2 - 1;
                        for(int py : {cy + 3, cy + lh / 2 - 1, cy + lh - 5})
                            g_vt_deco_rects.push_back({dx, py, dx + 2, py + 2});
                    }
                }
                continue;
            }
            std::string disp;
            for(size_t p = 0; p < parts[k].size();) {
                size_t step = md_utf8_step(parts[k], p);
                if(!disp.empty()) disp += "\n";
                disp += parts[k].substr(p, step - p);
                p = step;
            }
            obj_show(o);
            lv_obj_set_pos(o, px, g_vt_m.y);
            lv_obj_set_size(o, lh, pcol_h);
            lv_obj_set_style_text_line_space(o, g_vt_m.rowAdvance - lh, 0);
            if(g_vt_prompt_txt[k] != disp) {
                lv_label_set_text(o, disp.c_str());
                g_vt_prompt_txt[k] = disp;
            }
        }
        for(int k = (int)parts.size(); k < (int)g_vt_prompt_cols.size(); ++k)
            lv_obj_add_flag(g_vt_prompt_cols[k], LV_OBJ_FLAG_HIDDEN);
    } else {
        for(lv_obj_t *o : g_vt_prompt_cols) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    // 提示列也用格标签,残留的空闲标签等它排完再收
    for(int k = cell_i; k < (int)g_vt_cells.size(); ++k)
        lv_obj_add_flag(g_vt_cells[k], LV_OBJ_FLAG_HIDDEN);

    // 选区:锚点到光标之间的格反白
    int nmark = 0;
    if(g_ed_sel_anchor >= 0 && g_ed_sel_anchor != (int)caret_byte) {
        int lo = g_ed_sel_anchor < (int)caret_byte ? g_ed_sel_anchor : (int)caret_byte;
        int hi = g_ed_sel_anchor < (int)caret_byte ? (int)caret_byte : g_ed_sel_anchor;
        auto abs_of = [&](int line, int off) {
            if(line < 0 || line >= (int)ml.start.size()) return 0;
            return (int)ml.start[line] + off;
        };

        for(int ci = 0; ci < g_vt_m.cols; ++ci) {
            int colIdx = g_vt_scroll + ci;
            if(colIdx < 0 || colIdx >= (int)data.cols.size()) continue;
            const VerticalCol &col = data.cols[colIdx];
            const std::vector<VerticalCell> &cells = data.cells[col.lineIdx];
            int runStart = -1, runEnd = -1;
            auto flush_run = [&]() {
                if(runStart < 0) return;
                lv_obj_t *o = vt_mark_at(nmark++);
                obj_show(o);
                lv_obj_set_pos(o, right - ci * g_vt_m.colAdvance - 1,
                               g_vt_m.y + runStart * g_vt_m.rowAdvance - 1);
                lv_obj_set_size(o, lh + 2, (runEnd - runStart) * g_vt_m.rowAdvance + 2);
                lv_obj_move_to_index(o, -1);
                runStart = runEnd = -1;
            };
            for(int i = col.start; i < col.end; ++i) {
                int a = abs_of(col.lineIdx, cells[i].start);
                bool sel = a >= lo && a < hi;
                if(sel) {
                    if(runStart < 0) runStart = i - col.start;
                    runEnd = i - col.start + 1;
                } else {
                    flush_run();
                }
            }
            flush_run();
        }
    }
    for(int k = nmark; k < (int)g_vt_marks.size(); ++k)
        lv_obj_add_flag(g_vt_marks[k], LV_OBJ_FLAG_HIDDEN);

    // 光标
    if(g_vt_caret) {
        if(cursorCol >= g_vt_scroll && cursorCol < g_vt_scroll + g_vt_m.cols) {
            const VerticalCol &col = data.cols[cursorCol];
            int row = vertical_cell_row(data.cells[col.lineIdx], ml.caret_rel) - col.start;
            if(row >= g_vt_m.rows) row = g_vt_m.rows - 1;
            if(row < 0) row = 0;
            int ci = cursorCol - g_vt_scroll;
            obj_show(g_vt_caret);
            lv_obj_set_pos(g_vt_caret, right - ci * g_vt_m.colAdvance + 2,
                           g_vt_m.y + row * g_vt_m.rowAdvance + g_vt_m.rowAdvance - 4);
            lv_obj_set_size(g_vt_caret, lh - 4 > 2 ? lh - 4 : 2, 3);
            lv_obj_move_to_index(g_vt_caret, -1);
        } else {
            lv_obj_add_flag(g_vt_caret, LV_OBJ_FLAG_HIDDEN);
        }
    }
    g_vt_doc = std::move(ml);
}

// ---------------------------------------------------------------------------
// 竖排的格级导航与选区。选区用整篇文本里的字节区间表示(锚点 + 光标),
// 因为 lv_textarea 里文本本就是一条含 \n 的扁平字符串。
// ---------------------------------------------------------------------------

static void vt_set_caret_byte(int abs) {
    const char *t = g_editor ? lv_textarea_get_text(g_editor) : nullptr;
    std::string s = t ? t : "";
    if(abs < 0) abs = 0;
    if(abs > (int)s.size()) abs = (int)s.size();
    lv_textarea_set_cursor_pos(g_editor, lv_text_encoded_get_char_id(s.c_str(), (uint32_t)abs));
}

// 沿文本前后挪一个 UTF-8 字符(跨行,与 lv_textarea 光标步进一致)。
static int vt_step_byte(int abs, int dir) {
    const char *t = g_editor ? lv_textarea_get_text(g_editor) : nullptr;
    std::string s = t ? t : "";
    if(dir < 0) {
        if(abs <= 0) return 0;
        int p = abs - 1;
        while(p > 0 && ((unsigned char)s[p] & 0xC0) == 0x80) --p;
        return p;
    }
    if(abs >= (int)s.size()) return (int)s.size();
    return (int)md_utf8_step(s, (size_t)abs);
}

static void editor_sel_range(int &lo, int &hi) {
    int caret = editor_caret_byte();
    if(g_ed_sel_anchor < 0) { lo = hi = caret; return; }
    lo = g_ed_sel_anchor < caret ? g_ed_sel_anchor : caret;
    hi = g_ed_sel_anchor < caret ? caret : g_ed_sel_anchor;
}

static std::string editor_selected_text() {
    int lo, hi;
    editor_sel_range(lo, hi);
    const char *t = g_editor ? lv_textarea_get_text(g_editor) : nullptr;
    std::string s = t ? t : "";
    if(lo < 0) lo = 0;
    if(hi > (int)s.size()) hi = (int)s.size();
    if(hi <= lo) return "";
    return s.substr(lo, hi - lo);
}

static void editor_delete_selection() {
    int lo, hi;
    editor_sel_range(lo, hi);
    if(hi <= lo) { g_ed_sel_anchor = -1; return; }
    const char *t = g_editor ? lv_textarea_get_text(g_editor) : nullptr;
    std::string s = t ? t : "";
    s.erase(lo, hi - lo);
    editor_record_undo();
    lv_textarea_set_text(g_editor, s.c_str());
    g_ed_sel_anchor = -1;
    vt_set_caret_byte(lo);
}

// 把光标所在行设成指定层级的标题:去掉旧的 # 前缀,换成新层级,保留原有正文。
static void editor_set_heading_level(int level) {
    if(!g_editor || level < 1 || level > 6) return;
    const char *t = lv_textarea_get_text(g_editor);
    std::string s = t ? t : "";
    int caret = editor_caret_byte();
    if(caret < 0) caret = 0;
    if(caret > (int)s.size()) caret = (int)s.size();
    int ls = 0;
    if(caret > 0) {
        size_t p = s.rfind('\n', (size_t)caret - 1);
        ls = (p == std::string::npos) ? 0 : (int)p + 1;
    }
    size_t le = s.find('\n', (size_t)caret);
    if(le == std::string::npos) le = s.size();

    std::string line = s.substr((size_t)ls, le - (size_t)ls);
    size_t lead = 0;
    while(lead < line.size() && line[lead] == ' ') lead++;
    size_t h = 0;
    while(lead + h < line.size() && line[lead + h] == '#' && h < 6) h++;
    size_t body = lead;
    if(h >= 1 && (lead + h == line.size() || line[lead + h] == ' ')) {
        body = lead + h;
        while(body < line.size() && line[body] == ' ') body++;
    }
    std::string newline = line.substr(0, lead) + std::string((size_t)level, '#') + " " +
                          line.substr(body);
    if(newline == line) return;
    int delta = (int)newline.size() - (int)line.size();
    auto map_pos = [&](int old_pos) -> int {
        if(old_pos < ls) return old_pos;
        if(old_pos >= (int)le) return old_pos + delta;
        int rel = old_pos - ls;
        if(rel <= (int)body) return ls + (int)lead + level + 1;
        return old_pos + delta;
    };
    int new_caret = map_pos(caret);
    int new_anchor = g_ed_sel_anchor >= 0 ? map_pos(g_ed_sel_anchor) : -1;

    editor_record_undo();
    std::string out = s.substr(0, (size_t)ls) + newline + s.substr(le);
    lv_textarea_set_text(g_editor, out.c_str());
    g_ed_sel_anchor = -1;
    vt_set_caret_byte(new_caret);
    if(new_anchor >= 0 && new_anchor != new_caret) g_ed_sel_anchor = new_anchor;
}

// 给选区包上 Markdown 行内标记,光标落到闭标记之后,让渲染层立刻隐藏标记显示样式。
static void editor_wrap_selection(const char *mark, const char *status) {
    if(!g_editor) return;
    int lo, hi;
    editor_sel_range(lo, hi);
    const char *t = lv_textarea_get_text(g_editor);
    std::string s = t ? t : "";
    if(lo < 0) lo = 0;
    if(hi > (int)s.size()) hi = (int)s.size();
    if(hi <= lo) return;
    std::string m = mark;
    std::string sel = s.substr(lo, hi - lo);
    editor_record_undo();
    std::string out = s.substr(0, lo) + m + sel + m + s.substr(hi);
    lv_textarea_set_text(g_editor, out.c_str());
    g_ed_sel_anchor = -1;
    vt_set_caret_byte(lo + (int)m.size() + (int)sel.size() + (int)m.size());
    set_status(status);
}

// 在当前行下一行插入列表项;当前行是空行时直接把它变成列表项。
static void editor_insert_list_line(const char *mark, const char *status) {
    if(!g_editor) return;
    const char *t = lv_textarea_get_text(g_editor);
    std::string s = t ? t : "";
    int caret = editor_caret_byte();
    if(caret < 0) caret = 0;
    if(caret > (int)s.size()) caret = (int)s.size();
    size_t ls = 0;
    if(caret > 0) {
        size_t p = s.rfind('\n', (size_t)caret - 1);
        ls = p == std::string::npos ? 0 : p + 1;
    }
    size_t le = s.find('\n', (size_t)caret);
    if(le == std::string::npos) le = s.size();
    std::string cur = s.substr(ls, le - ls);
    std::string m = mark;
    editor_record_undo();
    std::string out;
    int new_caret = 0;
    if(cur.find_first_not_of(" \t") == std::string::npos) {
        out = s.substr(0, ls) + m + s.substr(le);
        new_caret = (int)ls + (int)m.size();
    } else {
        out = s.substr(0, le) + "\n" + m + s.substr(le);
        new_caret = (int)le + 1 + (int)m.size();
    }
    lv_textarea_set_text(g_editor, out.c_str());
    g_ed_sel_anchor = -1;
    vt_set_caret_byte(new_caret);
    set_status(status);
}

// 把选区文字变成链接文字,补成 [文字]() 并把光标放进括号里等着填 URL。
static void editor_make_link() {
    if(!g_editor) return;
    int lo, hi;
    editor_sel_range(lo, hi);
    const char *t = lv_textarea_get_text(g_editor);
    std::string s = t ? t : "";
    if(lo < 0) lo = 0;
    if(hi > (int)s.size()) hi = (int)s.size();
    if(hi <= lo) {
        set_status("先选中链接文字");
        return;
    }
    std::string sel = s.substr(lo, hi - lo);
    editor_record_undo();
    std::string out = s.substr(0, lo) + "[" + sel + "]()" + s.substr(hi);
    lv_textarea_set_text(g_editor, out.c_str());
    g_ed_sel_anchor = -1;
    vt_set_caret_byte(lo + 1 + (int)sel.size() + 2);
    set_status("已创建链接，请输入链接地址");
}

// 纯文本模式(没有 Markdown/竖排叠加层)时,选区交给 lv_textarea 自带的标签
// 选区来显示:把字节区间换算成字符下标设进去即可。
static void editor_sel_sync_label() {
    if(!g_editor) return;
    lv_obj_t *l = lv_textarea_get_label(g_editor);
    if(!l) return;
    int lo, hi;
    editor_sel_range(lo, hi);
    const char *t = lv_textarea_get_text(g_editor);
    if(!t || hi <= lo) {
        lv_label_set_text_selection_start(l, LV_DRAW_LABEL_NO_TXT_SEL);
        lv_label_set_text_selection_end(l, LV_DRAW_LABEL_NO_TXT_SEL);
        return;
    }
    lv_label_set_text_selection_start(l, lv_text_encoded_get_char_id(t, (uint32_t)lo));
    lv_label_set_text_selection_end(l, lv_text_encoded_get_char_id(t, (uint32_t)hi));
}

// 纯文本模式:让 lv_textarea 自带的标签能画出选区色块(否则选中了也看不见)。
static void editor_sel_style_plain() {
    if(!g_editor) return;
    lv_obj_t *l = lv_textarea_get_label(g_editor);
    if(!l) return;
    lv_obj_set_style_bg_color(l, g_theme.accent, LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, LV_PART_SELECTED);
    lv_obj_set_style_text_color(l, g_theme.bg, LV_PART_SELECTED);
}

// 把润色结果写回编辑器:有选区就只替换选区,否则整篇替换。
static void editor_apply_polish(const std::string &text) {
    if(!g_editor) return;
    int lo, hi;
    editor_sel_range(lo, hi);
    const char *t = lv_textarea_get_text(g_editor);
    std::string s = t ? t : "";
    editor_record_undo();
    if(hi > lo) {
        // hi 来自 editor_sel_range(),它不夹取;文本被截短过而锚点还留着时 hi 会越过
        // 末尾,s.substr 会抛 std::out_of_range → terminate → 控制台留在 KD_GRAPHICS。
        // 和 editor_selected_text() 一样先夹一次。
        if(lo < 0) lo = 0;
        if(hi > (int)s.size()) hi = (int)s.size();
        if(hi < lo) hi = lo;
        s = s.substr(0, (size_t)lo) + text + s.substr((size_t)hi);
        g_ed_sel_anchor = -1;
        lv_textarea_set_text(g_editor, s.c_str());
        vt_set_caret_byte(lo + (int)text.size());
    } else {
        g_ed_sel_anchor = -1;
        lv_textarea_set_text(g_editor, text.c_str());
        lv_textarea_set_cursor_pos(g_editor, LV_TEXTAREA_CURSOR_LAST);
    }
}

// ---------------------------------------------------------------------------
// AI 润色:选区(Ctrl+O 前先 Shift+方向键选中)或整篇送 DeepSeek;结果页里
// R 可补一条自定义指令重润色,Enter 把结果写回编辑器。
// 和查找框一样是模态面板:打开期间按键全由它接管,不触发整屏 render()。
// ---------------------------------------------------------------------------

static bool g_polish_ime_saved = false;

static void close_polish_panel() {
    if(g_polish_panel) lv_obj_delete(g_polish_panel);
    g_polish_panel = nullptr;
    g_polish_preview = nullptr;
    g_polish_instr = nullptr;
    g_polish_instr_mode = false;
    g_polish_waiting = false;
    g_linux_ime.set_active(g_polish_ime_saved);
    if(g_editor) lv_group_focus_obj(g_editor);
    update_ime_bar();
}

static void open_polish_result() {
    close_polish_panel();
    g_polish_panel = box(g_root, 60, 30, 904, 496, false);
    lv_obj_set_style_bg_color(g_polish_panel, g_theme.bg, 0);
    lv_obj_set_style_border_width(g_polish_panel, 2, 0);
    label(g_polish_panel, g_polish_is_sel ? "AI润色(选区)" : "AI润色", 8, 8, 500, 32);
    g_polish_preview = lv_textarea_create(g_polish_panel);
    lv_obj_set_pos(g_polish_preview, 8, 44);
    lv_obj_set_size(g_polish_preview, 888, 440);
    base_style(g_polish_preview);
    lv_obj_set_style_border_width(g_polish_preview, 1, 0);
    lv_textarea_set_one_line(g_polish_preview, false);
    lv_obj_remove_flag(g_polish_preview, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_textarea_set_cursor_click_pos(g_polish_preview, false);
    lv_textarea_set_text(g_polish_preview, g_polish_result.c_str());
    lv_obj_scroll_to_y(g_polish_preview, 0, LV_ANIM_OFF);
    lv_obj_move_foreground(g_polish_panel);
    set_status("Enter 应用 · R 改指令重润色 · Esc 取消");
}

static void open_polish_instr() {
    close_polish_panel();
    g_polish_instr_mode = true;
    g_polish_panel = box(g_root, 120, 190, 784, 210, false);
    lv_obj_set_style_bg_color(g_polish_panel, g_theme.bg, 0);
    lv_obj_set_style_border_width(g_polish_panel, 2, 0);
    label(g_polish_panel, "AI润色 · 优化指令", 8, 8, 600, 32);
    lv_obj_t *hint = label(g_polish_panel, "默认:轻度润色,保留原文风格与叙事,以语义通顺为主。", 8, 46, 760, 28);
    lv_obj_set_style_text_color(hint, g_theme.muted, 0);
    label(g_polish_panel, "补充指令:", 8, 84, 110, 32);
    g_polish_instr = lv_textarea_create(g_polish_panel);
    lv_obj_set_pos(g_polish_instr, 120, 78);
    lv_obj_set_size(g_polish_instr, 648, 44);
    base_style(g_polish_instr);
    lv_textarea_set_one_line(g_polish_instr, true);
    lv_textarea_set_placeholder_text(g_polish_instr, "留空则按默认原则润色");
    lv_textarea_set_text(g_polish_instr, g_polish_instr_text.c_str());
    lv_textarea_set_cursor_pos(g_polish_instr, LV_TEXTAREA_CURSOR_LAST);
    lv_obj_add_state(g_polish_instr, LV_STATE_FOCUSED);
    lv_group_focus_obj(g_polish_instr);
    lv_obj_move_foreground(g_polish_panel);
    g_linux_ime.set_active(true);
    update_ime_bar();
    set_status("Enter 重润色 · Esc 返回结果");
}

static void open_polish_waiting() {
    close_polish_panel();
    g_polish_waiting = true;
    g_polish_panel = box(g_root, 120, 190, 784, 210, false);
    lv_obj_set_style_bg_color(g_polish_panel, g_theme.bg, 0);
    lv_obj_set_style_border_width(g_polish_panel, 2, 0);
    label(g_polish_panel, "AI润色", 8, 8, 600, 32);
    label(g_polish_panel, "正在润色… Esc 取消", 8, 70, 760, 34);
    lv_obj_move_foreground(g_polish_panel);
}

static void polish_poll() {
    bool ok = false;
    std::string value, error;
    if(!async_op_take(g_polish_op, ok, value, error)) return;
    if(!g_polish_waiting) return;
    g_polish_waiting = false;
    if(g_screen != Screen::Editor || !g_editor) {
        if(g_polish_panel) close_polish_panel();
        return;
    }
    if(ok) {
        g_polish_result = std::move(value);
        open_polish_result();
    } else {
        close_polish_panel();
        set_status(error.empty() ? std::string("润色失败") : error);
    }
}

// 拿当前指令重跑一次润色,结果仍回到结果页。网络请求在后台跑,主循环 tick 里回收。
static void polish_run() {
    if(g_polish_op.busy.load()) {
        set_status("正在润色...");
        return;
    }
    std::string src = g_polish_source;
    std::string instr = g_polish_instr_text;
    open_polish_waiting();
    set_status("正在润色...");
    async_op_start(g_polish_op, [src, instr](bool &ok, std::string &value, std::string &error) {
        std::string out, err;
        bool r = deepseek_polish_text(src, instr, out, err);
        ok = r;
        if(r) value = std::move(out);
        else error = err.empty() ? "润色失败" : err;
    });
}

// Ctrl+O 入口:有选区就润色选区,否则润色整篇。
static void polish_begin() {
    if(!g_editor) return;
    std::string sel = editor_selected_text();
    bool has_sel = !sel.empty();
    const char *t = lv_textarea_get_text(g_editor);
    g_polish_source = has_sel ? sel : std::string(t ? t : "");
    if(!has_sel) g_ed_sel_anchor = -1;   // 整篇润色:清掉可能残留的选区
    bool blank = true;
    for(char c : g_polish_source)
        if(c != ' ' && c != '\n' && c != '\r' && c != '\t') { blank = false; break; }
    if(blank) { set_status("编辑区内容为空"); return; }
    g_polish_is_sel = has_sel;
    g_polish_instr_text.clear();
    g_polish_ime_saved = g_linux_ime.active();
    polish_run();
}

// 返回 true 表示面板已消费该键。
static bool polish_panel_key(int key) {
    if(!g_polish_panel) return false;

    if(g_polish_waiting) {
        if(key == 27) {
            g_polish_waiting = false;
            close_polish_panel();
            set_status("已取消润色");
        }
        return true;
    }

    if(g_polish_instr_mode) {
        if(key == KEY_IME_TOGGLE) { g_linux_ime.toggle(); update_ime_bar(); return true; }
        std::string ime_out;
        if(g_linux_ime.handle_key(key, ime_out)) {
            if(!ime_out.empty() && g_polish_instr) lv_textarea_add_text(g_polish_instr, ime_out.c_str());
            update_ime_bar();
            return true;
        }
        if(key == 27) { open_polish_result(); return true; }   // Esc 回到结果页
        if(key == '\n' || key == '\r') {
            if(g_polish_instr) g_polish_instr_text = lv_textarea_get_text(g_polish_instr);
            polish_run();
            return true;
        }
        if(key == KEY_LEFT) lv_textarea_cursor_left(g_polish_instr);
        else if(key == KEY_RIGHT) lv_textarea_cursor_right(g_polish_instr);
        else if(key == KEY_HOME) lv_textarea_set_cursor_pos(g_polish_instr, 0);
        else if(key == KEY_END) lv_textarea_set_cursor_pos(g_polish_instr, LV_TEXTAREA_CURSOR_LAST);
        else if(key == 8 || key == 127) lv_textarea_delete_char(g_polish_instr);
        else if(key >= 32 && key < 127) lv_textarea_add_char(g_polish_instr, (uint32_t)key);
        update_ime_bar();
        return true;
    }

    if(key == '\n' || key == '\r') {          // 应用结果
        std::string r = g_polish_result;
        close_polish_panel();
        editor_apply_polish(r);
        set_status(g_polish_is_sel ? "已替换选区" : "已替换全文");
        return true;
    }
    if(key == 'r' || key == 'R') { open_polish_instr(); return true; }
    if(key == 27 || key == 'q' || key == 'Q') {
        close_polish_panel();
        set_status(editor_status_text());
        return true;
    }
    if(g_polish_preview) {
        if(key == KEY_UP) lv_obj_scroll_by(g_polish_preview, 0, 40, LV_ANIM_OFF);
        else if(key == KEY_DOWN) lv_obj_scroll_by(g_polish_preview, 0, -40, LV_ANIM_OFF);
        else if(key == KEY_PAGE_UP) lv_obj_scroll_by(g_polish_preview, 0, 400, LV_ANIM_OFF);
        else if(key == KEY_PAGE_DOWN) lv_obj_scroll_by(g_polish_preview, 0, -400, LV_ANIM_OFF);
    }
    return true;
}

// ---------------------------------------------------------------------------
// AI 聊天:编辑器里 Alt+C(快捷菜单「ai对话」)。浮窗底部输入框,Enter 发给
// DeepSeek;请求跑在后台线程,主循环 tick 里回收结果,等待时界面不冻。
// 打开时会抓当前选区(没有选区就整篇正文)作为上下文一起发过去。
// ---------------------------------------------------------------------------

static std::string ai_chat_trim_utf8(const std::string &s, size_t max_bytes) {
    if(s.size() <= max_bytes) return s;
    size_t n = max_bytes;
    while(n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;
    return s.substr(0, n);
}

// 会话区的装饰(反白底块/着重号/书名波浪线)画在 content 自己的图层上,
// 坐标是 content 局部坐标,绘制时再加层原点。
static void ai_chat_draw_deco(lv_event_t *e) {
    lv_layer_t *layer = lv_event_get_layer(e);
    if(!layer) return;
    lv_obj_t *o = lv_event_get_current_target_obj(e);
    if(!o) return;
    lv_area_t org;
    lv_obj_get_coords(o, &org);
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.radius = 0;
    dsc.border_width = 0;
    dsc.bg_opa = LV_OPA_COVER;
    auto draw_tbl = [&](const std::vector<lv_area_t> &tbl, lv_color_t color) {
        dsc.bg_color = color;
        for(const lv_area_t &a : tbl) {
            lv_area_t r{a.x1 + org.x1, a.y1 + org.y1, a.x2 + org.x1, a.y2 + org.y1};
            lv_draw_rect(layer, &dsc, &r);
        }
    };
    draw_tbl(g_ai_chat.boxes, g_theme.code_bg);
    draw_tbl(g_ai_chat.dots, g_theme.deco);
    draw_tbl(g_ai_chat.waves, g_theme.deco);
}

// 会话区:外层可滚动,内层 content 放排版碎片。
static void ai_chat_view_build(lv_obj_t *parent, int x, int y, int w, int h) {
    g_ai_chat.view = lv_obj_create(parent);
    lv_obj_set_pos(g_ai_chat.view, x, y);
    lv_obj_set_size(g_ai_chat.view, w, h);
    base_style(g_ai_chat.view);
    lv_obj_set_style_radius(g_ai_chat.view, 0, 0);
    lv_obj_set_style_border_width(g_ai_chat.view, 1, 0);
    lv_obj_set_style_pad_all(g_ai_chat.view, 0, 0);
    lv_obj_set_style_shadow_width(g_ai_chat.view, 0, 0);
    lv_obj_set_scrollbar_mode(g_ai_chat.view, LV_SCROLLBAR_MODE_OFF);

    const int pad = ui_px(8);
    g_ai_chat.content = lv_obj_create(g_ai_chat.view);
    lv_obj_set_pos(g_ai_chat.content, pad, pad);
    lv_obj_set_size(g_ai_chat.content, w - 2 * pad, h - 2 * pad);
    lv_obj_set_style_radius(g_ai_chat.content, 0, 0);
    lv_obj_set_style_border_width(g_ai_chat.content, 0, 0);
    lv_obj_set_style_pad_all(g_ai_chat.content, 0, 0);
    lv_obj_set_style_shadow_width(g_ai_chat.content, 0, 0);
    lv_obj_set_style_bg_opa(g_ai_chat.content, LV_OPA_TRANSP, 0);
    // 同编辑器:内容层不自滚,否则伪粗体多出的 1px 会冒出假滚动条
    lv_obj_remove_flag(g_ai_chat.content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(g_ai_chat.content, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(g_ai_chat.content, ai_chat_draw_deco, LV_EVENT_DRAW_MAIN, nullptr);
}

// 问句颜色从当前主题取:优先标题色;个别主题标题色和正文同值,依次退回
// 强调色、次要色,保证问与答在每种主题下都能分开。不写死色值,换主题自动跟着变。
static lv_color_t ai_chat_question_color() {
    if(!lv_color_eq(g_theme.heading, g_theme.fg)) return g_theme.heading;
    if(!lv_color_eq(g_theme.accent, g_theme.fg)) return g_theme.accent;
    return g_theme.muted;
}

// 重建整段会话:问题用主题的强调色,回答按 Markdown 排版(正文 fg,标题/引用
// 沿用各自颜色)。会话不长,直接清空重排最省心。
static void ai_chat_rebuild_msgs() {
    if(!g_ai_chat.content) return;
    lv_obj_clean(g_ai_chat.content);  // 标签池会跟着失效,先清池
    g_ai_chat.labels.clear();
    g_ai_chat.rules.clear();
    g_ai_chat.boxes.clear();
    g_ai_chat.dots.clear();
    g_ai_chat.waves.clear();
    const lv_font_t *font = g_editor_font ? g_editor_font : lv_font_default();
    const int inner_w = lv_obj_get_width(g_ai_chat.content);
    const int gap = ui_px(10);
    int y = 0, lbi = 0, rbi = 0;
    for(const AiChatTurn &m : ai_cur().msgs) {
        const bool user = m.role == "user";
        const bool error = m.role == "error";
        lv_obj_t *rl = label_raw(g_ai_chat.content, user ? "你：" : (error ? "AI（出错）：" : "AI："),
                                 0, y, inner_w);
        lv_obj_set_style_text_font(rl, font, 0);
        lv_obj_set_style_text_color(rl, user ? ai_chat_question_color() : g_theme.muted, 0);
        lv_obj_update_layout(rl);
        y += lv_obj_get_height(rl);
        if(user) {
            lv_obj_t *tl = label_raw(g_ai_chat.content, m.content, 0, y, inner_w);
            lv_obj_set_style_text_font(tl, font, 0);
            lv_obj_set_style_text_color(tl, ai_chat_question_color(), 0);
            lv_obj_update_layout(tl);
            y += lv_obj_get_height(tl);
        } else {
            y = md_render_block(g_ai_chat.content, g_ai_chat.labels, g_ai_chat.rules, lbi, rbi, y,
                                m.content, inner_w, g_settings.line_spacing(),
                                error ? g_theme.muted : g_theme.fg, false,
                                g_ai_chat.boxes, g_ai_chat.dots, g_ai_chat.waves, nullptr);
        }
        y += gap;
    }
    int letter_h = lv_font_get_line_height(font);
    lv_obj_set_height(g_ai_chat.content, y > 0 ? y : letter_h);
    lv_obj_update_layout(g_ai_chat.view);
}

static void ai_chat_scroll_bottom() {
    if(!g_ai_chat.view) return;
    lv_obj_update_layout(g_ai_chat.view);
    lv_obj_scroll_to_y(g_ai_chat.view, LV_COORD_MAX, LV_ANIM_OFF);
}

static void ai_chat_refresh_view() {
    ai_chat_rebuild_msgs();
    ai_chat_scroll_bottom();
}

// 会话标题取自首条用户消息的首行,只设一次。
static void ai_session_set_title(AiChatSession &s, const std::string &text) {
    if(!s.title.empty()) return;
    size_t nl = text.find('\n');
    std::string line = nl == std::string::npos ? text : text.substr(0, nl);
    size_t b = line.find_first_not_of(" \t\r\n");
    if(b == std::string::npos) return;
    size_t e = line.find_last_not_of(" \t\r\n");
    s.title = ai_chat_trim_utf8(line.substr(b, e - b + 1), 30);
}

// 左侧会话列表:标题 + 当前高亮。列表比视口高时可滚。
static void ai_chat_side_build(int x, int y, int w, int h) {
    lv_obj_t *parent = g_ai_chat.io_parent;
    if(!parent) return;
    if(!g_ai_chat.side) {
        g_ai_chat.side = lv_obj_create(parent);
        base_style(g_ai_chat.side);
        lv_obj_set_style_radius(g_ai_chat.side, 0, 0);
        lv_obj_set_style_border_width(g_ai_chat.side, 1, 0);
        lv_obj_set_style_pad_all(g_ai_chat.side, 0, 0);
        lv_obj_set_style_shadow_width(g_ai_chat.side, 0, 0);
        lv_obj_set_scroll_dir(g_ai_chat.side, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(g_ai_chat.side, LV_SCROLLBAR_MODE_AUTO);
    }
    lv_obj_clear_flag(g_ai_chat.side, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_pos(g_ai_chat.side, x, y);
    lv_obj_set_size(g_ai_chat.side, w, h);
    lv_obj_clean(g_ai_chat.side);

    const lv_font_t *font = g_editor_font ? g_editor_font : lv_font_default();
    const int pad = ui_px(6);
    const int iw = w - 2 * pad;
    int yy = pad;
    lv_obj_t *hd = label_raw(g_ai_chat.side, "会话", pad, yy, iw);
    lv_obj_set_style_text_font(hd, font, 0);
    lv_obj_set_style_text_color(hd, g_theme.muted, 0);
    lv_obj_update_layout(hd);
    yy += lv_obj_get_height(hd) + ui_px(4);

    const int item_h = ui_line_h() + ui_px(6);
    for(int i = 0; i < (int)g_ai_sessions.size(); ++i) {
        const bool active = i == g_ai_cur;
        const bool cursor = g_ai_focus_list && i == g_ai_sel;
        std::string t = g_ai_sessions[i].title.empty() ? "新会话" : g_ai_sessions[i].title;
        std::string line = (cursor ? "▸ " : (active ? "• " : "  ")) + t;
        lv_obj_t *it = lv_label_create(g_ai_chat.side);
        lv_label_set_long_mode(it, LV_LABEL_LONG_DOT);
        lv_label_set_text(it, line.c_str());
        lv_obj_set_pos(it, pad, yy);
        lv_obj_set_size(it, iw, item_h);
        lv_obj_set_style_text_font(it, font, 0);
        lv_obj_set_style_text_color(it, cursor ? ai_chat_question_color() : (active ? g_theme.accent : g_theme.fg), 0);
        lv_obj_remove_flag(it, LV_OBJ_FLAG_SCROLLABLE);
        yy += item_h;
    }
    lv_obj_update_layout(g_ai_chat.side);
}

// 按 g_ai_show_sessions 重排:会话区与输入框要么占满,要么让出左侧四分之一。
static void ai_chat_apply_layout() {
    if(!g_ai_chat.view) return;
    const int gap = ui_px(8);
    const int ax = g_ai_chat.area_x, ay = g_ai_chat.area_y, aw = g_ai_chat.area_w;
    int chat_x = ax, chat_w = aw;
    if(g_ai_show_sessions) {
        const int side_w = aw / 4;
        chat_x = ax + side_w + gap;
        chat_w = aw - side_w - gap;
        ai_chat_side_build(ax, ay, side_w, g_ai_chat.view_h);
    } else if(g_ai_chat.side) {
        lv_obj_add_flag(g_ai_chat.side, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_pos(g_ai_chat.view, chat_x, ay);
    lv_obj_set_size(g_ai_chat.view, chat_w, g_ai_chat.view_h);
    const int pad = ui_px(8);
    if(g_ai_chat.content) lv_obj_set_size(g_ai_chat.content, chat_w - 2 * pad, g_ai_chat.view_h - 2 * pad);
    if(g_ai_chat.input) {
        lv_obj_set_pos(g_ai_chat.input, chat_x, g_ai_chat.input_y);
        lv_obj_set_size(g_ai_chat.input, chat_w, g_ai_chat.input_h);
    }
    ai_chat_refresh_view();
}

// 焦点在列表还是输入框(仅列表展开时有意义)。输入框的 FOCUSED 态决定光标显隐。
static void ai_chat_set_focus(bool list) {
    g_ai_focus_list = list && g_ai_show_sessions;
    if(!g_ai_chat.input) return;
    if(g_ai_focus_list) {
        lv_obj_clear_state(g_ai_chat.input, LV_STATE_FOCUSED);
    } else {
        lv_obj_add_state(g_ai_chat.input, LV_STATE_FOCUSED);
        lv_group_focus_obj(g_ai_chat.input);
    }
}

// 新建空会话并切过去,焦点回到输入框。
static void ai_chat_new_session() {
    g_ai_sessions.emplace_back();
    g_ai_cur = (int)g_ai_sessions.size() - 1;
    g_ai_sel = g_ai_cur;
    ai_chat_set_focus(false);
    ai_chat_apply_layout();
}

// 删除第 i 个会话;只剩一个时清空它,始终保留一个空会话。
static void ai_session_delete(int i) {
    if(i < 0 || i >= (int)g_ai_sessions.size()) return;
    if(g_ai_sessions.size() == 1) {
        g_ai_sessions[0] = AiChatSession{};
        if(g_ai_pending_idx == 0) {
            g_ai_chat.pending = false;
            g_ai_pending_idx = -1;
        }
        g_ai_cur = 0;
        g_ai_sel = 0;
    } else {
        g_ai_sessions.erase(g_ai_sessions.begin() + i);
        if(g_ai_pending_idx == i) {
            g_ai_chat.pending = false;
            g_ai_pending_idx = -1;
        } else if(g_ai_pending_idx > i) {
            --g_ai_pending_idx;
        }
        if(g_ai_cur > i) --g_ai_cur;
        if(g_ai_sel > i) --g_ai_sel;
        const int n = (int)g_ai_sessions.size();
        if(g_ai_cur >= n) g_ai_cur = n - 1;
        if(g_ai_sel >= n) g_ai_sel = n - 1;
    }
    ai_chat_apply_layout();
    ai_chat_status("已删除会话");
}

static std::string ai_chat_body() {
    std::string sys = "你是一个友好的中文 AI 助手，正在协助用户写日记。回答简洁、实用，直接给内容，不必客套。";
    if(!g_ai_chat.context.empty())
        sys += "\n\n用户当前正在编辑的日记内容（供参考）：\n" + g_ai_chat.context;
    std::string body = "{\"model\":\"deepseek-chat\",\"messages\":[";
    body += "{\"role\":\"system\",\"content\":\"" + json_escape(sys) + "\"}";
    for(const auto &t : ai_cur().turns)
        body += ",{\"role\":\"" + t.role + "\",\"content\":\"" + json_escape(t.content) + "\"}";
    body += "],\"max_tokens\":1024,\"temperature\":0.7}";
    return body;
}

static void ai_chat_worker(std::string body) {
    std::string out, err;
    bool ok = false;
    try {
        ok = deepseek_chat(body, out, err);
    } catch(const std::exception &e) {
        ok = false;
        out.clear();
        err = e.what() && *e.what() ? e.what() : "内部错误";
    } catch(...) {
        ok = false;
        out.clear();
        err = "内部错误";
    }
    try {
        std::lock_guard<std::mutex> lock(g_ai_req_mutex);
        g_ai_req_text = ok ? out : std::string();
        g_ai_req_error = ok ? std::string() : err;
    } catch(...) {
    }
    g_ai_req_ready.store(true, std::memory_order_release);
    g_ai_req_busy.store(false, std::memory_order_release);
}

static std::string ai_chat_hint() {
    return g_ai_chat.fullscreen ? "Enter 发送 · Ctrl+J 新会话 · Ctrl+H 列表 · Ctrl+L 清空 · Esc 返回"
                                : "Enter 发送 · Ctrl+J 新会话 · Ctrl+H 列表 · Ctrl+L 清空 · Esc 关闭";
}

// 浮窗有自己的一行提示,状态信息写到那里,别去占用编辑器底部的状态栏;
// 全屏聊天页没有额外提示行,仍走状态栏。
static void ai_chat_status(const std::string &text) {
    if(g_ai_chat.fullscreen) { set_status(text); return; }
    if(g_ai_chat.hint) lv_label_set_text(g_ai_chat.hint, text.c_str());
}

static void ai_chat_close() {
    const bool fullscreen = g_ai_chat.fullscreen;
    if(g_ai_chat.panel) lv_obj_delete(g_ai_chat.panel);  // 子控件(view/side/input)随之释放
    g_ai_chat.panel = nullptr;
    g_ai_chat.side = nullptr;
    g_ai_chat.view = nullptr;
    g_ai_chat.input = nullptr;
    g_ai_chat.hint = nullptr;
    g_ai_chat.content = nullptr;
    g_ai_chat.io_parent = nullptr;
    g_ai_chat.open = false;
    g_ai_chat.pending = false;
    g_ai_chat.fullscreen = false;
    g_ai_focus_list = false;
    g_ai_pending_idx = -1;
    g_linux_ime.set_active(g_ai_chat.ime_saved);
    if(fullscreen) {
        goto_screen(Screen::Main);
        // 别让聊天页变成 Help 的返回目标
        g_prev_screen = Screen::Main;
        return;
    }
    if(g_editor) lv_group_focus_obj(g_editor);
    update_ime_bar();
    set_status(editor_status_text());
}

static void ai_chat_open(bool fullscreen) {
    if(g_ai_chat.open) return;
    if(!fullscreen && !g_editor) return;
    g_linux_ime.cancel_composition();
    // 会话常驻内存:重新打开沿用上次的会话列表,不会清空(Ctrl+J 才是新会话)。
    if(g_ai_sessions.empty()) g_ai_sessions.emplace_back();
    if(g_ai_cur < 0 || g_ai_cur >= (int)g_ai_sessions.size()) g_ai_cur = 0;
    g_ai_sel = g_ai_cur;
    g_ai_focus_list = false;  // 打开时焦点在输入框
    g_ai_chat.context.clear();
    g_ai_chat.context_label.clear();
    if(!fullscreen) {
        std::string sel = editor_selected_text();
        const char *t = lv_textarea_get_text(g_editor);
        std::string draft = t ? t : "";
        if(!sel.empty()) {
            g_ai_chat.context = ai_chat_trim_utf8(sel, 16000);
            g_ai_chat.context_label = "选区";
        } else if(draft.find_first_not_of(" \t\r\n") != std::string::npos) {
            g_ai_chat.context = ai_chat_trim_utf8(draft, 16000);
            g_ai_chat.context_label = "全文";
        }
    }
    g_ai_chat.ime_saved = g_linux_ime.active();
    g_linux_ime.set_active(true);
    if(fullscreen) {
        g_ai_chat.pending = false;
        goto_screen(Screen::AiChat);  // 控件由 render_ai_chat 建
        return;
    }
    g_ai_chat.open = true;
    g_ai_chat.pending = false;

    g_ai_chat.panel = box(g_root, 60, 30, 904, 496, false);
    lv_obj_set_style_bg_color(g_ai_chat.panel, g_theme.bg, 0);
    lv_obj_set_style_border_width(g_ai_chat.panel, 2, 0);
    label(g_ai_chat.panel, "ai对话", 8, 8, 300, 32);
    if(!g_ai_chat.context_label.empty()) {
        lv_obj_t *ctx = label(g_ai_chat.panel, "上下文: " + g_ai_chat.context_label, 440, 8, 450, 32);
        lv_obj_set_style_text_align(ctx, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_color(ctx, g_theme.muted, 0);
    }

    // 会话区是自绘 Markdown 排版层,输入只看底部输入框。
    ai_chat_view_build(g_ai_chat.panel, 8, 44, 888, 352);
    g_ai_chat.io_parent = g_ai_chat.panel;
    g_ai_chat.area_x = 8;
    g_ai_chat.area_y = 44;
    g_ai_chat.area_w = 888;
    g_ai_chat.view_h = 352;
    g_ai_chat.input_y = 404;
    g_ai_chat.input_h = 48;

    g_ai_chat.input = lv_textarea_create(g_ai_chat.panel);
    lv_obj_set_pos(g_ai_chat.input, 8, 404);
    lv_obj_set_size(g_ai_chat.input, 888, 48);
    base_style(g_ai_chat.input);
    lv_obj_set_style_border_width(g_ai_chat.input, 1, 0);
    lv_textarea_set_one_line(g_ai_chat.input, true);
    lv_textarea_set_placeholder_text(g_ai_chat.input, "输入问题，Enter 发送");
    lv_obj_add_state(g_ai_chat.input, LV_STATE_FOCUSED);
    lv_group_focus_obj(g_ai_chat.input);
    g_ai_chat.hint = label(g_ai_chat.panel, ai_chat_hint(), 8, 458, 888, 28);
    lv_obj_set_style_text_color(g_ai_chat.hint, g_theme.muted, 0);
    ai_chat_apply_layout();
    lv_obj_move_foreground(g_ai_chat.panel);

    update_ime_bar();
}

// 全屏聊天页(主界面入口):控件重建时从 msgs 重排整段会话,换主题/重绘不丢。
static void render_ai_chat() {
    // clear_root 会清掉 open/pending,重绘时把在途请求状态带过去,别把回答弄丢
    const bool keep_pending = g_ai_chat.pending;
    const int keep_idx = g_ai_pending_idx;
    clear_root();
    g_ai_chat.open = true;
    g_ai_chat.fullscreen = true;
    g_ai_chat.panel = nullptr;
    g_ai_chat.pending = keep_pending;
    g_ai_pending_idx = keep_idx;
    const int w = screen_w() - 16;
    label(g_root, "ai对话", 8, 8, 300, 32);
    if(!g_ai_chat.context_label.empty()) {
        lv_obj_t *ctx = label(g_root, "上下文: " + g_ai_chat.context_label, screen_w() - 8 - 450, 8, 450, 32);
        lv_obj_set_style_text_align(ctx, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_color(ctx, g_theme.muted, 0);
    }
    const int input_h = 48;
    const int gap = ui_px(8);
    const int view_y = 44;
    int view_h = chrome_bottom() - view_y - input_h - gap;
    if(view_h < ui_line_h() * 3) view_h = ui_line_h() * 3;

    ai_chat_view_build(g_root, 8, view_y, w, view_h);
    g_ai_chat.io_parent = g_root;
    g_ai_chat.area_x = 8;
    g_ai_chat.area_y = view_y;
    g_ai_chat.area_w = w;
    g_ai_chat.view_h = view_h;
    g_ai_chat.input_y = view_y + view_h + gap;
    g_ai_chat.input_h = input_h;

    g_ai_chat.input = lv_textarea_create(g_root);
    lv_obj_set_pos(g_ai_chat.input, 8, view_y + view_h + gap);
    lv_obj_set_size(g_ai_chat.input, w, input_h);
    base_style(g_ai_chat.input);
    lv_obj_set_style_border_width(g_ai_chat.input, 1, 0);
    lv_textarea_set_one_line(g_ai_chat.input, true);
    lv_textarea_set_placeholder_text(g_ai_chat.input, "输入问题，Enter 发送");
    lv_obj_add_state(g_ai_chat.input, LV_STATE_FOCUSED);
    lv_group_focus_obj(g_ai_chat.input);

    ai_chat_apply_layout();
    ai_chat_set_focus(g_ai_focus_list);  // 重绘后按原焦点恢复光标
    draw_status_bar(ai_chat_hint());
    update_ime_bar();
}

static void ai_chat_send() {
    if(!g_ai_chat.input) return;
    if(g_ai_req_busy.load() || g_ai_chat.pending) {
        ai_chat_status("AI 思考中…");
        return;
    }
    std::string text = lv_textarea_get_text(g_ai_chat.input);
    size_t b = text.find_first_not_of(" \t\r\n");
    if(b == std::string::npos) return;
    size_t e = text.find_last_not_of(" \t\r\n");
    text = text.substr(b, e - b + 1);
    lv_textarea_set_text(g_ai_chat.input, "");
    AiChatSession &s = ai_cur();
    s.turns.push_back({"user", text});
    while(s.turns.size() > 20) s.turns.erase(s.turns.begin());
    s.msgs.push_back({"user", text});
    ai_session_set_title(s, text);
    ai_chat_apply_layout();  // 会话标题可能刚生成,左侧列表要刷新
    g_ai_chat.pending = true;
    g_ai_pending_idx = g_ai_cur;
    g_ai_req_ready.store(false, std::memory_order_relaxed);
    g_ai_req_busy.store(true, std::memory_order_relaxed);
    ai_chat_status("AI 思考中…");
    try {
        std::string body = ai_chat_body();
        std::thread(ai_chat_worker, std::move(body)).detach();
    } catch(...) {
        g_ai_chat.pending = false;
        g_ai_pending_idx = -1;
        g_ai_req_ready.store(false, std::memory_order_relaxed);
        g_ai_req_busy.store(false, std::memory_order_release);
        ai_chat_status("无法启动AI请求");
    }
}

// 主线程节拍:后台线程置位后把结果贴回对应会话;聊天已关或会话已被清空就丢掉。
static void ai_chat_poll() {
    if(!g_ai_req_ready.load(std::memory_order_acquire)) return;
    g_ai_req_ready.store(false, std::memory_order_relaxed);
    const bool was_pending = g_ai_chat.pending;
    const int idx = g_ai_pending_idx;
    g_ai_pending_idx = -1;
    g_ai_chat.pending = false;
    if(!g_ai_chat.open || !was_pending) return;
    std::string text, err;
    {
        std::lock_guard<std::mutex> lock(g_ai_req_mutex);
        text = g_ai_req_text;
        err = g_ai_req_error;
    }
    AiChatSession *s = (idx >= 0 && idx < (int)g_ai_sessions.size()) ? &g_ai_sessions[idx] : nullptr;
    if(s) {
        if(err.empty() && !text.empty()) {
            s->turns.push_back({"assistant", text});
            s->msgs.push_back({"assistant", text});
        } else {
            s->msgs.push_back({"error", err.empty() ? "无响应" : err});
        }
    }
    // 仍停在发出请求的那个会话才重排;切到别的会话别把回答贴过来。
    if(idx == g_ai_cur) ai_chat_apply_layout();
    ai_chat_status(ai_chat_hint());
}

// 返回 true 表示浮窗已消费该键。
static bool ai_chat_key(int key) {
    if(!g_ai_chat.open) return false;
    if(key == KEY_IME_TOGGLE) {
        g_linux_ime.toggle();
        update_ime_bar();
        return true;
    }
    if(key == KEY_CTRL_J) {  // Ctrl+J 新会话
        ai_chat_new_session();
        ai_chat_status(ai_chat_hint());
        return true;
    }
    if(key == KEY_CTRL_H) {  // Ctrl+H 显示/隐藏会话列表
        g_ai_show_sessions = !g_ai_show_sessions;
        if(g_ai_show_sessions) {
            g_ai_sel = g_ai_cur;
            ai_chat_set_focus(true);
            ai_chat_status("会话列表:↑/↓ 选择 · Enter 进入 · d 删除 · n 新建 · Tab 切回");
        } else {
            ai_chat_set_focus(false);
            ai_chat_status(ai_chat_hint());
        }
        ai_chat_apply_layout();
        return true;
    }
    if(key == 0x0C) {  // Ctrl+L 清空当前会话
        AiChatSession &s = ai_cur();
        s.turns.clear();
        s.msgs.clear();
        s.title.clear();
        // 在途回答作废:留着 pending 会让清空后突然冒出一条没有问题的回复
        if(g_ai_pending_idx == g_ai_cur) {
            g_ai_chat.pending = false;
            g_ai_pending_idx = -1;
        }
        ai_chat_apply_layout();
        ai_chat_status("已清空当前会话");
        return true;
    }
    if(key == 27) {  // Esc 关闭聊天
        ai_chat_close();
        return true;
    }

    // 焦点在左侧会话列表
    if(g_ai_show_sessions && g_ai_focus_list) {
        const int n = (int)g_ai_sessions.size();
        if(key == KEY_UP || key == KEY_DOWN) {
            if(n > 0) {
                g_ai_sel = (g_ai_sel + (key == KEY_UP ? -1 : 1) + n) % n;
                ai_chat_apply_layout();
            }
            return true;
        }
        if(key == '\t') {  // 焦点回到输入框
            ai_chat_set_focus(false);
            ai_chat_apply_layout();
            ai_chat_status(ai_chat_hint());
            return true;
        }
        if(key == '\n' || key == '\r') {  // 进入选中的会话,焦点落到输入框
            if(g_ai_sel >= 0 && g_ai_sel < n) g_ai_cur = g_ai_sel;
            ai_chat_set_focus(false);
            ai_chat_apply_layout();
            ai_chat_status(ai_chat_hint());
            return true;
        }
        if(key == 'd' || key == 'D') { ai_session_delete(g_ai_sel); return true; }
        if(key == 'n' || key == 'N') {
            ai_chat_new_session();
            ai_chat_status(ai_chat_hint());
            return true;
        }
        return true;  // 列表焦点吃掉其它键,别落进输入框
    }

    // 焦点在输入框
    if(key == '\t') {  // 列表展开时切到列表,否则忽略
        if(g_ai_show_sessions) {
            g_ai_sel = g_ai_cur;
            ai_chat_set_focus(true);
            ai_chat_apply_layout();
            ai_chat_status("会话列表:↑/↓ 选择 · Enter 进入 · d 删除 · n 新建 · Tab 切回");
        }
        return true;
    }
    std::string ime_out;
    if(g_linux_ime.handle_key(key, ime_out)) {
        if(!ime_out.empty() && g_ai_chat.input) lv_textarea_add_text(g_ai_chat.input, ime_out.c_str());
        update_ime_bar();
        return true;
    }
    if(key == '\n' || key == '\r') {
        ai_chat_send();
        return true;
    }
    // 对话区翻页:上翻内容往下挪,所以 PageUp 给正位移、PageDown 给负位移。
    if(key == KEY_PAGE_UP || key == KEY_PAGE_DOWN || key == KEY_UP || key == KEY_DOWN) {
        if(g_ai_chat.view) {
            bool up = key == KEY_PAGE_UP || key == KEY_UP;
            int step = (key == KEY_PAGE_UP || key == KEY_PAGE_DOWN)
                           ? lv_obj_get_height(g_ai_chat.view) - ui_line_h()
                           : ui_line_h() * 2;
            lv_obj_scroll_by_bounded(g_ai_chat.view, 0, up ? step : -step, LV_ANIM_OFF);
        }
        return true;
    }
    if(!g_ai_chat.input) return true;
    if(key == KEY_LEFT) lv_textarea_cursor_left(g_ai_chat.input);
    else if(key == KEY_RIGHT) lv_textarea_cursor_right(g_ai_chat.input);
    else if(key == KEY_HOME) lv_textarea_set_cursor_pos(g_ai_chat.input, 0);
    else if(key == KEY_END) lv_textarea_set_cursor_pos(g_ai_chat.input, LV_TEXTAREA_CURSOR_LAST);
    else if(key == 8 || key == 127) lv_textarea_delete_char(g_ai_chat.input);
    else if(key >= 32 && key < 127) lv_textarea_add_char(g_ai_chat.input, (uint32_t)key);
    update_ime_bar();
    return true;
}


// 列内左右挪一格(dcol > 0 是往左一列),行内保持同一格位。
static void vt_move_col(int dcol) {
    if(g_vt_data.cols.empty()) return;
    int curCol = vertical_find_col(g_vt_data, g_vt_doc.caret_line, g_vt_doc.caret_rel);
    int dstCol = curCol + dcol;
    if(dstCol < 0) dstCol = 0;
    if(dstCol >= (int)g_vt_data.cols.size()) dstCol = (int)g_vt_data.cols.size() - 1;
    if(dstCol == curCol) return;
    int row = vertical_cell_row(g_vt_data.cells[g_vt_doc.caret_line], g_vt_doc.caret_rel) -
              g_vt_data.cols[curCol].start;
    const VerticalCol &dst = g_vt_data.cols[dstCol];
    if(dst.lineIdx >= (int)g_vt_doc.start.size()) return;
    int rel = vertical_row_to_byte(g_vt_data.cells[dst.lineIdx], dst.start, dst.end, row);
    vt_set_caret_byte((int)g_vt_doc.start[dst.lineIdx] + rel);
}

// 竖排按键映射:Up/Down = 前后一字符,Left/Right = 左右一列,PageUp/PageDown =
// 一屏列;带 Shift 时先落选区锚点。返回 true 表示该键已由竖排消费。
static bool editor_vt_key(int key) {
    int dcol = 0, dchar = 0;
    bool shift = false, move = false;
    switch(key) {
    case KEY_UP: dchar = -1; move = true; break;
    case KEY_DOWN: dchar = 1; move = true; break;
    case KEY_LEFT: dcol = 1; move = true; break;
    case KEY_RIGHT: dcol = -1; move = true; break;
    case KEY_PAGE_UP: dcol = -g_vt_m.cols; move = true; break;
    case KEY_PAGE_DOWN: dcol = g_vt_m.cols; move = true; break;
    case KEY_SHIFT_UP: dchar = -1; shift = move = true; break;
    case KEY_SHIFT_DOWN: dchar = 1; shift = move = true; break;
    case KEY_SHIFT_LEFT: dcol = 1; shift = move = true; break;
    case KEY_SHIFT_RIGHT: dcol = -1; shift = move = true; break;
    default: return false;
    }
    if(!move) return false;
    if(shift) {
        if(g_ed_sel_anchor < 0) g_ed_sel_anchor = editor_caret_byte();
    } else {
        g_ed_sel_anchor = -1;
    }
    if(dchar) vt_set_caret_byte(vt_step_byte(editor_caret_byte(), dchar));
    if(dcol) vt_move_col(dcol);
    return true;
}

static void editor_toggle_fold() {
    if((!g_md_view && !g_vt_view) || !g_editor) {
        set_status("先打开设置里的 Markdown 渲染");
        return;
    }
    if(!g_settings.markdown_render()) { set_status("先打开设置里的 Markdown 渲染"); return; }
    const char *ctxt = lv_textarea_get_text(g_editor);
    std::string text = ctxt ? ctxt : "";
    uint32_t caret_byte = lv_text_encoded_get_byte_id(ctxt ? ctxt : "", lv_textarea_get_cursor_pos(g_editor));
    MdDoc ml;
    md_split_caret(text, caret_byte, ml);

    int target = -1;
    for(int j = ml.caret_line; j >= 0; --j) {
        if(md_heading_level_of(ml.lines[j]) > 0) { target = j; break; }
    }
    if(target < 0) { set_status("光标之前没有标题"); return; }
    if(g_md_folded.count(target)) {
        g_md_folded.erase(target);
        set_status("已展开标题");
    } else {
        g_md_folded.insert(target);
        set_status("已折叠标题 · Alt+Z 再按一次展开");
    }
    if(g_vt_view) editor_vt_refresh();
    else editor_md_refresh();
}

// 打字机模式:光标行钉在「编辑区正中再往上一行」,随输入滚动;聚焦模式则在这儿更新压暗罩。
// 纯文本视图没有叠加层可用,留白做不出来——textarea 的 padding 同时就是裁剪区,上下各留
// 一截会把视口压成 0,整屏变黑。所以这里的落点要夹进 [0, 可滚距离]:文档首尾那一屏做不到
// 居中,但也不像以前那样算出负数目标、把内容顶成负偏移,把光标顶到视口外面去。
static void editor_follow_cursor() {
    if(!g_editor || g_md_view || g_vt_view) return;
    if((int)lv_obj_get_style_pad_top(g_editor, 0) != 0 ||
       (int)lv_obj_get_style_pad_bottom(g_editor, 0) != 0) {
        lv_obj_set_style_pad_top(g_editor, 0, 0);
        lv_obj_set_style_pad_bottom(g_editor, 0, 0);
    }
    lv_obj_t *ta_label = lv_textarea_get_label(g_editor);
    if(!ta_label) return;
    lv_point_t p {};
    lv_label_get_letter_pos(ta_label, lv_textarea_get_cursor_pos(g_editor), &p);
    const lv_font_t *f = lv_obj_get_style_text_font(g_editor, 0);
    int line_h = (f ? lv_font_get_line_height(f) : 0) + (int)lv_obj_get_style_text_line_space(g_editor, 0);

    // 聚焦模式(和 markdown 路径共用同一套罩子):p 是 label 内坐标,label 的屏幕坐标
    // 已经把滚动算进去了,两者相加就是光标行的绝对位置。打字机模式下要先滚再取坐标,
    // 否则暗罩会停在滚动之前的位置、和光标差出滚动的量。
    if(editor_typewriter()) {
        int view_y = (int)lv_obj_get_y(g_editor);
        int center = (view_y + chrome_bottom()) / 2;
        int target = view_y + (int)p.y - (center - line_h);
        if(target < 0) target = 0;
        int maxs = (int)lv_obj_get_scroll_bottom(g_editor);
        if(target > maxs) target = maxs;
        int cur = (int)lv_obj_get_scroll_y(g_editor);
        if(cur != target) lv_obj_scroll_by(g_editor, 0, cur - target, LV_ANIM_OFF);
    }

    lv_area_t vp {}, la {};
    lv_obj_get_coords(g_editor, &vp);
    lv_obj_get_coords(ta_label, &la);
    lv_area_t ca {vp.x1, la.y1 + (int)p.y, vp.x2, la.y1 + (int)p.y + line_h - 1};
    focus_dim_update(true, ca, vp);
}

// ── 模板日记:天气后台获取与 {{weather}} 填充 ───────────────────────────

// 正文里的 {{weather}} / {{ weather }} 全部替换成 summary。返回 false 表示没有占位符。
static bool fill_weather_placeholders(const std::string &summary) {
    if(!g_editor) return false;
    static const char *kPatterns[] = {"{{weather}}", "{{ weather }}"};
    std::string text = lv_textarea_get_text(g_editor);
    bool found = false;
    for(const char *p : kPatterns)
        if(text.find(p) != std::string::npos) { found = true; break; }
    if(!found) return false;

    struct Occ { size_t pos; size_t len; };
    std::vector<Occ> occs;
    for(const char *p : kPatterns) {
        size_t plen = strlen(p);
        size_t pos = 0;
        while((pos = text.find(p, pos)) != std::string::npos) {
            occs.push_back({pos, plen});
            pos += plen;
        }
    }
    std::sort(occs.begin(), occs.end(),
              [](const Occ &a, const Occ &b) { return a.pos < b.pos; });

    // 光标按「原位置 + 占位符替换造成的字节差」重映射;落在占位符内部的落到替换文本末尾。
    const int caret = editor_caret_byte();
    long new_caret = caret;
    {
        long adj = 0;
        bool mapped = false;
        for(const Occ &o : occs) {
            long delta = (long)summary.size() - (long)o.len;
            if(o.pos + o.len <= (size_t)caret) adj += delta;
            else if(o.pos < (size_t)caret) {
                new_caret = (long)o.pos + adj + (long)summary.size();
                mapped = true;
                break;
            } else {
                new_caret = (long)caret + adj;
                mapped = true;
                break;
            }
        }
        if(!mapped) new_caret = (long)caret + adj;
    }

    editor_record_undo();
    std::string out = text;
    for(auto it = occs.rbegin(); it != occs.rend(); ++it)
        out.replace(it->pos, it->len, summary);
    lv_textarea_set_text(g_editor, out.c_str());
    lv_textarea_set_cursor_pos(g_editor, byte_to_char_pos(out, (size_t)new_caret));
    return true;
}

static void apply_weather_result(const WeatherResult &result, bool auto_mode) {
    if(!g_editor) return;
    if(!result.success) {
        if(!auto_mode) set_status(result.error.empty() ? "天气获取失败" : result.error);
        return;
    }
    bool filled = fill_weather_placeholders(result.summary);
    if(!filled) {
        if(auto_mode) return;  // 自动获取只在有占位符时动正文
        editor_record_undo();
        lv_textarea_add_text(g_editor, result.summary.c_str());
    }
    if(g_vt_view) editor_vt_refresh();
    else if(g_md_view) editor_md_refresh();
    update_ime_bar();
    set_status(filled ? "已填入天气" : "已插入天气");
}

// 主线程调用:手动(Alt+W)或进入模板日记时自动取一次。单飞行,结果由 weather_poll 应用。
static void start_weather_fetch(bool auto_mode) {
    if(!g_template_journal) return;
    std::string city = trim_copy(g_settings.get("weather_city"));
    if(city.empty()) {
        if(!auto_mode) set_status("请先在设置中设置天气地区");
        return;
    }
    if(g_weather_busy.exchange(true)) {
        if(!auto_mode) set_status("天气获取中，请稍候");
        return;
    }
    g_weather_gen = g_template_gen;
    g_weather_auto = auto_mode;
    g_weather_ready = false;
    {
        std::lock_guard<std::mutex> lk(g_weather_mutex);
        g_weather_result = WeatherResult();
    }
    try {
        std::thread([city, auto_mode]() {
            WeatherResult result;
            try {
                // 自动获取时先确认 WiFi 连着;wpa_cli 不能放在 UI 线程上跑
                if(auto_mode && !(g_wifi.powered() && g_wifi.status().connected)) {
                    result.error = "当前未连接 WiFi";
                } else {
                    result = weather_fetch_current(city);
                }
            } catch(const std::exception &e) {
                result = WeatherResult();
                result.error = e.what() && *e.what() ? e.what() : "获取失败";
            } catch(...) {
                result = WeatherResult();
                result.error = "获取失败";
            }
            try {
                std::lock_guard<std::mutex> lk(g_weather_mutex);
                g_weather_result = std::move(result);
            } catch(...) {
            }
            // 先置 ready 再放开 busy:否则主线程可能在新任务清空结果之后才看到 ready。
            g_weather_ready.store(true, std::memory_order_release);
            g_weather_busy.store(false, std::memory_order_release);
        }).detach();
    } catch(...) {
        g_weather_ready.store(false, std::memory_order_relaxed);
        g_weather_busy.store(false, std::memory_order_release);
        if(!auto_mode) set_status("无法启动天气任务");
    }
}

// 主线程轮询:只有还停在原来的模板会话里才应用,否则丢弃。
static void weather_poll() {
    if(!g_weather_ready.load()) return;
    WeatherResult result;
    {
        std::lock_guard<std::mutex> lk(g_weather_mutex);
        result = g_weather_result;
        g_weather_result = WeatherResult();
    }
    g_weather_ready = false;
    if(g_screen != Screen::Editor || !g_template_journal || g_weather_gen != g_template_gen) return;
    apply_weather_result(result, g_weather_auto);
}

static void handle_editor_keys(int key);

static void handle_editor(int key) {
    if(g_editor_blocked) {
        if(key == 27 || key == 'q' || key == 'Q') {
            editor_exit_target_from_state();
            editor_leave();
        }
        return;
    }
    uint32_t caret_before = g_editor ? lv_textarea_get_cursor_pos(g_editor) : 0;
    int anchor_before = g_ed_sel_anchor;
    handle_editor_keys(key);
    // 竖排/叠加层每键整篇重排 + 全屏重绘很贵。组字、翻页、选候选这些按键既不改字也不
    // 移光标,屏幕内容一点没变,只有候选条在变(handle_editor_keys 里已经更新过)。
    bool changed = g_ed_text_dirty ||
                   (g_editor && lv_textarea_get_cursor_pos(g_editor) != caret_before) ||
                   g_ed_sel_anchor != anchor_before;
    if(g_vt_view) { if(changed) editor_vt_refresh(); }
    else if(g_md_view) { if(changed) editor_md_refresh(); }
    else { editor_sel_sync_label(); editor_follow_cursor(); }
    g_ed_text_dirty = false;
    // 候选条得按「这一键之后」的光标行摆:编辑器是在上面这几步才滚到新位置的(叠加层
    // 还趁排版顺手记下光标行的屏幕坐标),而 handle_editor_keys() 里那次 update_ime_bar()
    // 跑在前面,读到的还是滚之前的位置。没组字就没什么可摆的,省下这一次调用;
    // 这次没重排(位置没动),前面那次摆的就是最终位置,也不必再算。
    if(changed && g_linux_ime.composing()) update_ime_bar();
    if(g_file_panel_state.active) draw_file_panel();
}

// 行尾回车时,若当前行是列表项,续行带上递增后的同款标记(空列表项只换行)。
static std::string editor_list_continue() {
    if(!g_editor) return "\n";
    std::string full = lv_textarea_get_text(g_editor);
    int cb = editor_caret_byte();
    size_t ls = 0;
    if(cb > 0) {
        size_t p = full.rfind('\n', (size_t)cb - 1);
        ls = (p == std::string::npos) ? 0 : p + 1;
    }
    size_t le = full.find('\n', (size_t)cb);
    if(le == std::string::npos) le = full.size();
    if((size_t)cb != le) return "\n";  // 只在行尾续行
    std::string cur = full.substr(ls, le - ls);
    MdListMarker m = md_list_marker(cur);
    if(!m.ok) return "\n";
    if(cur.substr((size_t)(m.start + m.len)).find_first_not_of(" \t") == std::string::npos)
        return "\n";  // 空列表项:只换行,不续标记
    std::string lead = cur.substr(0, (size_t)m.start);
    if(m.task) return "\n" + lead + "- [ ] ";
    if(m.ordered) {
        std::string after = cur.substr((size_t)m.start + (size_t)m.num_len,
                                       (size_t)m.len - (size_t)m.num_len);
        return "\n" + lead + (m.cn ? md_cn_numeral(m.num + 1) : std::to_string(m.num + 1)) + after;
    }
    return "\n" + lead + cur.substr((size_t)m.start, 1) + " ";  // 保留 -/*/+
}

static void handle_editor_keys(int key) {
    // 大纲目录浮层是模态子状态:所有按键(含 Ctrl+E 等面板快捷键)都交给它,
    // 免得目录快照指向的正文被别的面板替换掉。
    if(g_toc.active) { editor_toc_handle(key); return; }
    if(handle_file_panel_key(key)) return;
    if(g_editor_exit_asking) {
        if(key == '\n' || key == '\r') {
            g_editor_exit_asking = false;
            save_editor_text();
            editor_leave();
        } else if(key == 'n' || key == 'N') {
            g_editor_exit_asking = false;
            editor_leave();
        } else if(key == 27 || key == 'q') {
            g_editor_exit_asking = false;
            if(g_editor_exit_dlg) {
                lv_obj_delete(g_editor_exit_dlg);
                g_editor_exit_dlg = nullptr;
            }
        }
        return;
    }
    if(g_polish_panel) { polish_panel_key(key); return; }
    if(g_ai_chat.open) { ai_chat_key(key); return; }
    if(key == KEY_ALT_W) {
        // 天气只属于模板日记;普通编辑会话里这个组合键没有含义,直接吞掉。
        if(g_template_journal) start_weather_fetch(false);
        return;
    }
    if(g_search_panel) {
        if(key == KEY_IME_TOGGLE) {
            g_linux_ime.toggle();
            update_ime_bar();
            return;
        }
        lv_obj_t *fld = g_search_focus_rep ? g_search_replace : g_search_input;
        std::string ime_out;
        if(g_linux_ime.handle_key(key, ime_out)) {
            if(!ime_out.empty() && fld) lv_textarea_add_text(fld, ime_out.c_str());
            update_ime_bar();
            return;
        }
        if(key == 27) {
            close_search_panel();
            return;
        }
        if(key == 0x09) {  // Tab:切换查找/替换字段
            g_search_focus_rep = !g_search_focus_rep;
            lv_group_focus_obj(g_search_focus_rep ? g_search_replace : g_search_input);
            return;
        }
        if(key == 0x12) { search_replace_current(); return; }   // Ctrl+R 替换当前
        if(key == 0x01) { search_replace_all(); return; }       // Ctrl+A 全部替换
        if(key == KEY_SEARCH || key == '\n' || key == '\r' || key == KEY_DOWN) {
            search_step(true);
            return;
        }
        if(key == KEY_CTRL_ENTER || key == KEY_UP) {
            search_step(false);
            return;
        }
        if(key == KEY_LEFT) lv_textarea_cursor_left(fld);
        else if(key == KEY_RIGHT) lv_textarea_cursor_right(fld);
        else if(key == KEY_HOME) lv_textarea_set_cursor_pos(fld, 0);
        else if(key == KEY_END) lv_textarea_set_cursor_pos(fld, LV_TEXTAREA_CURSOR_LAST);
        else if(key == 8 || key == 127) lv_textarea_delete_char(fld);
        else if(key >= 32 && key < 127) lv_textarea_add_char(fld, (uint32_t)key);
        return;
    }
    if(key == KEY_ALT_C) { ai_chat_open(false); return; }
    if(key == KEY_ALT_D) { quick_dict_open(); return; }
    // Alt+O → 打开大纲目录;Ctrl+M → 即时开关 Markdown 渲染。放在输入法之前,
    // 这两个专用键码不会被输入法当普通按键处理。
    if(key == KEY_TOC) { editor_toc_open(); return; }
    if(key == KEY_MD_TOGGLE) { editor_md_toggle_live(); return; }
    if(key == KEY_ALT_Z) { editor_toggle_fold(); return; }
    if(key == 0x14) {  // Ctrl+T:下一行插入任务列表
        editor_insert_list_line("- [ ] ", "已插入任务列表");
        update_ime_bar();
        return;
    }
    if(key == 0x0C) {  // Ctrl+L:选区文字转链接,光标落到括号内
        editor_make_link();
        update_ime_bar();
        return;
    }
    if(key == KEY_UNORDERED_LIST) {  // Ctrl+-:下一行插入无序列表
        editor_insert_list_line("- ", "已插入无序列表");
        update_ime_bar();
        return;
    }
    if(key == KEY_ORDERED_LIST) {  // Ctrl+0:插入有序列表
        editor_insert_list_line("1. ", "已插入有序列表");
        update_ime_bar();
        return;
    }
    if(key >= KEY_HEADING_BASE && key < KEY_HEADING_BASE + 6) {
        editor_set_heading_level(key - KEY_HEADING_BASE + 1);
        update_ime_bar();
        return;
    }
    if(key == KEY_IME_TOGGLE) {
        g_linux_ime.toggle();
        update_ime_bar();
        return;
    }
    // 选区行内格式:有选区时把选中文字包成对应的 Markdown 标记。
    if(key == 0x02 || key == KEY_CTRL_I || key == 0x15 || key == KEY_CTRL_H ||
       key == KEY_INLINE_CODE || key == KEY_STRIKE) {
        if(g_ed_sel_anchor >= 0 && !editor_selected_text().empty()) {
            if(key == 0x02) editor_wrap_selection("**", "已加粗");
            else if(key == KEY_CTRL_I) editor_wrap_selection("*", "已斜体");
            else if(key == 0x15) editor_wrap_selection("__", "已加下划线");
            else if(key == KEY_CTRL_H) editor_wrap_selection("==", "已高亮");
            else if(key == KEY_INLINE_CODE) editor_wrap_selection("`", "已设为代码");
            else editor_wrap_selection("~~", "已加删除线");
        }
        update_ime_bar();
        return;
    }
    // Shift+方向键选字:横排拉选区、竖排按格走。必须抢在输入法前面——fcitx5 后端会把
    // Shift+方向键翻成 Shift+Left 发给 rime,rime 收下就轮不到编辑器了(设备键表里
    // Shift+方向键 发的是 KEY_SHIFT_*,普通方向键走 CSI,两者本来就不冲突)。
    if(!g_linux_ime.composing() && (key == KEY_SHIFT_LEFT || key == KEY_SHIFT_RIGHT ||
                                    key == KEY_SHIFT_UP || key == KEY_SHIFT_DOWN)) {
        if(g_vt_view) {
            editor_vt_key(key);
        } else {
            // 先落锚点,退回锚点即取消。
            if(g_ed_sel_anchor < 0) g_ed_sel_anchor = editor_caret_byte();
            if(key == KEY_SHIFT_LEFT) lv_textarea_cursor_left(g_editor);
            else if(key == KEY_SHIFT_RIGHT) lv_textarea_cursor_right(g_editor);
            else if(key == KEY_SHIFT_UP) lv_textarea_cursor_up(g_editor);
            else lv_textarea_cursor_down(g_editor);
            if(g_ed_sel_anchor == editor_caret_byte()) g_ed_sel_anchor = -1;
        }
        update_ime_bar();
        return;
    }
    std::string ime_out;
    // 组字前把光标前的正文尾部喂给输入法,正文里出现过的词会小幅加分。
    if(g_linux_ime.active() && !g_linux_ime.composing())
        g_linux_ime.set_document_context(editor_ime_context_text());
    if(g_linux_ime.handle_key(key, ime_out)) {
        if(!ime_out.empty()) {
            if(g_ed_sel_anchor >= 0) editor_delete_selection();
            else editor_record_undo();
            lv_textarea_add_text(g_editor, ime_out.c_str());
        }
        std::string ime_status = g_linux_ime.take_status_message();
        if(!ime_status.empty()) set_status(ime_status);
        // 刚上屏的词也要立刻进文档上下文(同一篇里再打同一个人名/术语就该排前面)
        if(!ime_out.empty() && g_linux_ime.active() && !g_linux_ime.composing())
            g_linux_ime.set_document_context(editor_ime_context_text());
        update_ime_bar();
        return;
    }
    // Ctrl+D:输入法开着时切"删除模式"——下次上屏的候选从用户词库里删掉。
    if(key == 0x04 && g_linux_ime.active()) {
        g_linux_ime.toggle_delete_mode();
        std::string msg = g_linux_ime.take_status_message();
        set_status(msg.empty() ? "删除模式" : msg);
        update_ime_bar();
        return;
    }
    if(key == KEY_HELP) { goto_screen(Screen::Help); return; }
    if(key == KEY_SEARCH) { open_search_panel(); return; }
    if(key == 0x05 && !g_file_edit_path.empty()) {
        g_file_panel_state.active = true;
        g_file_panel_state.prompt = false;
        g_file_panel_state.confirmDelete = false;
        g_file_panel_state.message.clear();
        file_panel_reload();
        draw_file_panel();
        return;
    }
    if(key == 0x13) { save_editor_text(); return; }
    if(key == 0x06) {
        if(g_flomo_send_op.busy.load()) {
            set_status("正在发送Flomo...");
            return;
        }
        std::string text = g_editor ? lv_textarea_get_text(g_editor) : "";
        set_status("正在发送Flomo...");
        async_op_start(g_flomo_send_op, [text](bool &ok, std::string &value, std::string &error) {
            std::string msg;
            ok = flomo_send_text(text, msg);
            if(ok) value = msg;
            else error = msg.empty() ? "Flomo发送失败" : msg;
        });
        return;
    }
    if(key == 27) {
        editor_exit_target_from_state();
        // 自动保存开着就不用问,内容迟早会落到文件里
        if(editor_dirty() && !g_settings.auto_save()) {
            g_editor_exit_asking = true;
            draw_editor_exit_confirm();
            return;
        }
        if(editor_dirty()) save_editor_text();
        editor_leave();
        return;
    }
    if(g_quick_slot >= 0 && key == 0x0E) { open_quick_editor((g_quick_slot + 1) % 10); return; }
    if(g_quick_slot >= 0 && key == 0x10) { open_quick_editor((g_quick_slot + 9) % 10); return; }
    if(g_settings.app_mode() == "journal" && key == 0x10) {
        if(g_prompt_op.busy.load()) {
            set_status("正在生成提示...");
            return;
        }
        g_prompt_req_gen = ++g_prompt_gen;
        g_prompt.clear();
        g_edit_file.clear();
        set_status("正在生成提示...");
        async_op_start(g_prompt_op, [](bool &ok, std::string &value, std::string &error) {
            std::string prompt, err;
            ok = deepseek_generate_prompt(prompt, err);
            if(ok && !prompt.empty()) value = prompt;
            else {
                ok = false;
                error = err.empty() ? "生成失败" : err;
            }
        });
        return;
    }
    if(key == 0x0F) { polish_begin(); return; }
    if(key == 0x01 && g_editor) { g_ed_sel_anchor = 0; lv_textarea_set_cursor_pos(g_editor, LV_TEXTAREA_CURSOR_LAST); return; }
    if(key == 0x03 && g_editor) {
        if(g_ed_sel_anchor >= 0) {
            std::string sel = editor_selected_text();
            if(!sel.empty()) { clipboard_set(sel); set_status("已复制选中文本"); return; }
        }
        clipboard_set(lv_textarea_get_text(g_editor));
        set_status("已复制全部文本");
        return;
    }
    if(key == 0x18 && g_editor) {
        if(g_ed_sel_anchor >= 0) {
            std::string sel = editor_selected_text();
            if(!sel.empty()) { clipboard_set(sel); editor_delete_selection(); set_status("已剪切选中文本"); return; }
        }
        editor_record_undo();
        clipboard_set(lv_textarea_get_text(g_editor));
        lv_textarea_set_text(g_editor, "");
        return;
    }
    if(key == 0x16 && g_editor) {
        if(g_ed_sel_anchor >= 0) editor_delete_selection();
        else editor_record_undo();
        lv_textarea_add_text(g_editor, g_clipboard.c_str());
        return;
    }
    if(key == 0x19) {
        if(save_editor_text_for_history()) open_history(g_edit_file, Screen::Editor);
        else set_status("保存失败，无法查看历史");
        return;
    }
    if(key == 0x1A) { set_status(editor_undo() ? "已撤销" : "没有可撤销内容"); return; }
    if(key == KEY_REDO || key == 0x12) { set_status(editor_redo() ? "已重做" : "没有可重做内容"); return; }
    // 竖排:方向键按「格」走(上下 = 前后一字符,左右 = 左右一列),Shift 拉选区。
    if(g_vt_view && editor_vt_key(key)) {
        update_ime_bar();
        return;
    }
    // 横排:Shift+方向键拉选区(见上面输入法之前那一段),这里只剩普通方向键。
    if(key == KEY_LEFT) { g_ed_sel_anchor = -1; lv_textarea_cursor_left(g_editor); }
    else if(key == KEY_RIGHT) { g_ed_sel_anchor = -1; lv_textarea_cursor_right(g_editor); }
    else if(key == KEY_UP) { g_ed_sel_anchor = -1; lv_textarea_cursor_up(g_editor); }
    else if(key == KEY_DOWN) { g_ed_sel_anchor = -1; lv_textarea_cursor_down(g_editor); }
    else if(key == KEY_HOME) { g_ed_sel_anchor = -1; lv_textarea_set_cursor_pos(g_editor, 0); }
    else if(key == KEY_END) { g_ed_sel_anchor = -1; lv_textarea_set_cursor_pos(g_editor, LV_TEXTAREA_CURSOR_LAST); }
    else if(key == KEY_PAGE_UP || key == KEY_PAGE_DOWN) {
        // textarea 有焦点时会自己把视图滚回光标处,所以翻页只能靠移光标:一页 = 当前可见行数。
        g_ed_sel_anchor = -1;
        const lv_font_t *pf = lv_obj_get_style_text_font(g_editor, LV_PART_MAIN);
        int lh = pf ? lv_font_get_line_height(pf) : 0;
        int ls = (int)lv_obj_get_style_text_line_space(g_editor, LV_PART_MAIN);
        int chh = (int)lv_obj_get_content_height(g_editor);
        int page = (lh > 0 && chh > 0) ? (chh + ls) / (lh + ls) : 10;
        if(page < 1) page = 1;
        for(int i = 0; i < page; ++i) {
            if(key == KEY_PAGE_UP) lv_textarea_cursor_up(g_editor);
            else lv_textarea_cursor_down(g_editor);
        }
    }
    else if(key == 8 || key == 127) {
        if(g_ed_sel_anchor >= 0) editor_delete_selection();
        else { editor_record_undo(); lv_textarea_delete_char(g_editor); }
        // 联想/学习上下文跟着正文回退
        if(g_linux_ime.active()) g_linux_ime.handle_host_backspace();
    } else if(key == '\n' || key == '\r') {
        if(g_ed_sel_anchor >= 0) {
            editor_delete_selection();
            lv_textarea_add_char(g_editor, '\n');
        } else {
            editor_record_undo();
            lv_textarea_add_text(g_editor, editor_list_continue().c_str());
        }
    } else if(key >= 32 && key < 127) {
        if(g_ed_sel_anchor >= 0) editor_delete_selection();
        else editor_record_undo();
        lv_textarea_add_char(g_editor, (uint32_t)key);
    }
    update_ime_bar();
}

// ─────────────────────────────────────────────────────────────────────────
// 浮层菜单:剪贴板历史 / 编辑器快捷菜单
//
// 原项目是 u8g2 整帧缓冲,打开菜单时先复制一帧当底板,以后每次重绘都还原底板
// 再画面板。这里是 LVGL 的保留模式:直接在 g_root 上盖一层全屏半透明容器,
// 底层控件一个都不碰 —— 关掉时删掉这一层就回到原样。菜单开着期间 app_ui_tick
// 会跳过 flomo/terminal 的 tick,否则它们重建 root 时会把浮层一起抹掉。
// ─────────────────────────────────────────────────────────────────────────

static void overlay_drop(lv_obj_t *&layer) {
    if(layer) {
        lv_obj_delete(layer);
        layer = nullptr;
    }
}

static lv_obj_t *overlay_layer_begin() {
    lv_obj_t *layer = lv_obj_create(g_root);
    lv_obj_remove_style_all(layer);
    lv_obj_set_pos(layer, 0, 0);
    lv_obj_set_size(layer, screen_w(), screen_h());
    lv_obj_set_style_bg_color(layer, g_theme.bg, 0);
    lv_obj_set_style_bg_opa(layer, LV_OPA_70, 0);
    lv_obj_set_style_text_color(layer, g_theme.fg, 0);
    if(g_ui_font) lv_obj_set_style_text_font(layer, g_ui_font, 0);
    lv_obj_remove_flag(layer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_foreground(layer);
    return layer;
}

// 面板里的一行文字。sel 时反白(文字用底色),muted 时压暗。
static void menu_text(lv_obj_t *parent, const std::string &text, int x, int y, int w, int h,
                      bool sel = false, bool muted = false) {
    lv_obj_t *lbl = label_raw(parent, text, x, y, w, h);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    if(sel) lv_obj_set_style_text_color(lbl, g_theme.bg, 0);
    else if(muted) lv_obj_set_style_text_color(lbl, g_theme.muted, 0);
}

static void menu_highlight(lv_obj_t *panel, int x, int y, int w, int h) {
    lv_obj_t *hl = lv_obj_create(panel);
    lv_obj_remove_style_all(hl);
    lv_obj_set_pos(hl, x, y);
    lv_obj_set_size(hl, w, h);
    lv_obj_set_style_bg_color(hl, g_theme.fg, 0);
    lv_obj_set_style_bg_opa(hl, LV_OPA_COVER, 0);
    lv_obj_remove_flag(hl, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(hl, LV_OBJ_FLAG_CLICKABLE);
}

static lv_obj_t *menu_panel(lv_obj_t *layer, int w, int h) {
    lv_obj_t *panel = box_raw(layer, (screen_w() - w) / 2, (screen_h() - h) / 2, w, h);
    lv_obj_set_style_bg_color(panel, g_theme.bg, 0);
    lv_obj_set_style_border_width(panel, 2, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    return panel;
}

// 首行预览(最多 max_bytes 字节,不劈开 UTF-8 字符)。截断时补省略号。
static std::string clip_preview(int idx, size_t max_bytes) {
    std::string data;
    if(!cliphist_get(idx, data)) return "（空）";
    const char *p = data.data();
    const uint32_t len = (uint32_t)data.size();
    std::string out;
    uint32_t k = 0;
    bool cut = false;
    while(k < len) {
        unsigned char c = (unsigned char)p[k];
        if(c == '\n' || c == '\r') {
            cut = k + 1 < len;
            break;
        }
        size_t step = 1;
        if((c & 0xE0) == 0xC0) step = 2;
        else if((c & 0xF0) == 0xE0) step = 3;
        else if((c & 0xF8) == 0xF0) step = 4;
        if(k + step > len) break;
        if(out.size() + step > max_bytes) {
            cut = true;
            break;
        }
        if(c < 0x20) out += ' ';
        else out.append(p + k, step);
        k += (uint32_t)step;
    }
    if(out.empty()) return "（空）";
    if(cut) out += " …";
    return out;
}

struct ClipMenuState {
    bool active = false;
    bool web = false;
    int sel = 0;
    int scroll = 0;
    uint32_t last_delete_ms = 0;
    bool wifi_owned = false;
    std::string web_url;
    std::string web_msg;
    lv_obj_t *layer = nullptr;
};
static ClipMenuState g_clip_menu;

// 网络剪贴板要连 WiFi + 拉 IP,原来全在 UI 线程上跑,断网时最多卡 ~3 秒。
// 挪到后台线程,UI 只负责轮询结果(见 clip_web_poll)。全局单飞:同一时刻只跑
// 一个连接任务,重复按 w 复用在途任务,按 Esc 则标记丢弃等它跑完回收。
struct ClipWebJob {
    bool running = false;
    bool done = false;
    bool consumed = true;
    bool want_discard = false;  // UI 已放弃(返回列表/关菜单),结果到了直接回收
    bool ok = false;
    bool wifi_owned = false;    // 这次任务连上的 WiFi(结束时归还需断开)
    std::string ip;
    std::string msg;
};
static ClipWebJob g_clip_web_job;
static std::mutex g_clip_web_mutex;

static void clip_web_connect_worker() {
    std::string failure;
    std::string ip;
    bool owned = false;

    WifiStatus st = g_wifi.status();
    if(!st.connected) {
        std::vector<WifiSavedNetwork> saved = g_wifi.list_networks();
        if(saved.empty()) {
            failure = "没有已保存的 WiFi,请先在设置里连接";
        } else {
            std::string msg;
            if(!g_wifi.select_network(saved.front().id, msg)) {
                failure = msg.empty() ? "WiFi 连接失败" : ("连接失败: " + msg);
            } else {
                owned = true;
                for(int i = 0; i < 20; ++i) {
                    st = g_wifi.status();
                    if(st.connected) break;
                    usleep(150000);
                }
            }
        }
    }
    if(failure.empty()) {
        if(!st.connected || st.ip.empty()) {
            failure = "获取 IP 失败";
        } else if(!clip_web_start(80)) {
            failure = "服务启动失败(端口被占用?)";
        } else {
            ip = st.ip;
        }
    }
    // 失败就不要留下这次任务连上的那根线。
    if(!failure.empty() && owned) {
        std::string msg;
        g_wifi.disconnect(msg);
        owned = false;
    }

    std::lock_guard<std::mutex> lk(g_clip_web_mutex);
    g_clip_web_job.running = false;
    g_clip_web_job.done = true;
    g_clip_web_job.consumed = false;
    g_clip_web_job.ok = failure.empty();
    g_clip_web_job.wifi_owned = owned;
    g_clip_web_job.ip = ip;
    g_clip_web_job.msg = failure;
}

// 停 HTTP 服务,并只在「WiFi 是本菜单连的」时断开,别踢掉用户原来的连接。
static void clip_web_stop_resources() {
    // 在途任务:标记丢弃,后台跑完后由 clip_web_poll 回收(它可能连了网/起了服务)。
    // 已完成未消费的结果:现在直接回收。
    ClipWebJob stale;
    bool take_stale = false;
    {
        std::lock_guard<std::mutex> lk(g_clip_web_mutex);
        if(g_clip_web_job.running) {
            g_clip_web_job.want_discard = true;
        } else if(g_clip_web_job.done && !g_clip_web_job.consumed) {
            stale = g_clip_web_job;
            g_clip_web_job = ClipWebJob{};
            take_stale = true;
        }
    }
    if(clip_web_active()) clip_web_stop();
    if((take_stale && stale.wifi_owned) || g_clip_menu.wifi_owned) {
        wifi_disconnect_async();
        g_clip_menu.wifi_owned = false;
    }
    g_clip_menu.web = false;
    g_clip_menu.web_url.clear();
    g_clip_menu.web_msg.clear();
}

static void draw_clip_web_panel(lv_obj_t *layer) {
    const int lh = ui_line_h();
    const int row_h = lh + ui_px(6);
    const int pad = ui_px(12);
    const int margin = ui_px(24);
    int panel_w = screen_w() - margin * 2;
    if(panel_w > ui_px(620)) panel_w = ui_px(620);
    const int panel_h = pad * 2 + row_h * 5;
    lv_obj_t *panel = menu_panel(layer, panel_w, panel_h);
    const int inner_x = pad;
    const int inner_w = panel_w - pad * 2;

    WifiStatus st = g_wifi.status();
    menu_text(panel, "网络剪贴板", inner_x, pad, inner_w, row_h);
    menu_text(panel, "WiFi: " + (st.ssid.empty() ? std::string("（未连接）") : st.ssid),
              inner_x, pad + row_h, inner_w, row_h);
    if(!g_clip_menu.web_url.empty())
        menu_text(panel, "地址: " + g_clip_menu.web_url, inner_x, pad + row_h * 2, inner_w, row_h);
    else
        menu_text(panel, "状态: " + (g_clip_menu.web_msg.empty() ? std::string("准备中…") : g_clip_menu.web_msg),
                  inner_x, pad + row_h * 2, inner_w, row_h);
    menu_text(panel, "历史: " + std::to_string(cliphist_count()) + "/" +
                        std::to_string(CLIPHIST_MAX_ENTRIES) + " 条（最新在前）",
              inner_x, pad + row_h * 3, inner_w, row_h);
    menu_text(panel, "电脑浏览器打开后可查看/编辑  Esc 返回列表", inner_x, pad + row_h * 4,
              inner_w, row_h, false, true);
}

static void draw_clip_menu() {
    overlay_drop(g_clip_menu.layer);
    g_clip_menu.layer = overlay_layer_begin();
    lv_obj_t *layer = g_clip_menu.layer;
    if(g_clip_menu.web) {
        draw_clip_web_panel(layer);
        return;
    }

    const int count = cliphist_count();
    const int lh = ui_line_h();
    const int row_h = lh + ui_px(6);
    const int pad = ui_px(10);
    const int margin = ui_px(24);
    int panel_w = screen_w() - margin * 2;
    if(panel_w > ui_px(720)) panel_w = ui_px(720);
    const int max_h = screen_h() - margin * 2;
    int visible = (max_h - pad * 2 - row_h * 2) / row_h;
    if(visible > CLIPHIST_MAX_ENTRIES) visible = CLIPHIST_MAX_ENTRIES;
    if(visible < 1) visible = 1;
    const int panel_h = pad * 2 + row_h * 2 + visible * row_h;

    if(g_clip_menu.sel >= count) g_clip_menu.sel = count - 1;
    if(g_clip_menu.sel < 0) g_clip_menu.sel = 0;
    const int max_scroll = count > visible ? count - visible : 0;
    if(g_clip_menu.scroll > max_scroll) g_clip_menu.scroll = max_scroll;
    if(g_clip_menu.scroll < 0) g_clip_menu.scroll = 0;
    if(g_clip_menu.sel < g_clip_menu.scroll) g_clip_menu.scroll = g_clip_menu.sel;
    if(g_clip_menu.sel >= g_clip_menu.scroll + visible)
        g_clip_menu.scroll = g_clip_menu.sel - visible + 1;

    lv_obj_t *panel = menu_panel(layer, panel_w, panel_h);
    const int inner_x = pad;
    const int inner_w = panel_w - pad * 2;

    menu_text(panel, "剪贴板历史  " + std::to_string(count) + "/" + std::to_string(CLIPHIST_MAX_ENTRIES),
              inner_x, pad, inner_w, row_h);

    const int list_y = pad + row_h;
    if(count == 0) {
        menu_text(panel, "（暂无剪贴板历史）", inner_x, list_y + (visible / 2) * row_h,
                  inner_w, row_h, false, true);
    } else {
        for(int i = 0; i < visible; ++i) {
            const int idx = g_clip_menu.scroll + i;
            if(idx >= count) break;
            const int top = list_y + i * row_h;
            const bool sel = idx == g_clip_menu.sel;
            if(sel) menu_highlight(panel, ui_px(4), top, panel_w - ui_px(8), row_h);
            menu_text(panel, clip_preview(idx, 160), inner_x, top, inner_w, row_h, sel);
        }
    }

    menu_text(panel, "↑↓ 选择  Enter 粘贴  d 删除  w 网络  Esc 关闭",
              inner_x, panel_h - pad - row_h, inner_w, row_h, false, true);
}

static void clip_menu_close() {
    if(!g_clip_menu.active) return;
    clip_web_stop_resources();
    g_clip_menu.active = false;
    overlay_drop(g_clip_menu.layer);
    // 打开时取消了输入法的组字,候选条可能还停在旧位置;让底层界面再刷一次状态。
    if(g_screen == Screen::Editor && g_editor) update_ime_bar();
}

// 后台连接任务的结果回主线程:成功就贴地址,失败就贴提示;若期间菜单已关
// (want_discard)或已不在网络页,则把任务可能连上的 WiFi / 起来的服务回收掉。
static void clip_web_poll() {
    ClipWebJob job;
    bool apply = false;
    bool reclaim = false;
    {
        std::lock_guard<std::mutex> lk(g_clip_web_mutex);
        if(!g_clip_web_job.done || g_clip_web_job.consumed) return;
        job = g_clip_web_job;
        g_clip_web_job = ClipWebJob{};
        if(job.want_discard || !g_clip_menu.active || !g_clip_menu.web) reclaim = true;
        else apply = true;
    }
    if(reclaim) {
        if(job.ok && clip_web_active()) clip_web_stop();
        if(job.wifi_owned) wifi_disconnect_async();
        return;
    }
    if(apply) {
        g_clip_menu.wifi_owned = job.wifi_owned;
        if(job.ok) {
            g_clip_menu.web_url = "http://" + job.ip + "/";
            g_clip_menu.web_msg.clear();
        } else {
            g_clip_menu.web_msg = job.msg.empty() ? "WiFi 连接失败" : job.msg;
        }
        draw_clip_menu();
    }
}

static void clip_enter_web() {
    g_clip_menu.web = true;
    g_clip_menu.web_url.clear();
    g_clip_menu.web_msg = "正在连接 WiFi...";
    draw_clip_menu();

    ClipWebJob stale;
    bool reclaim_stale = false;
    bool spawn = false;
    bool need_draw = false;
    {
        std::lock_guard<std::mutex> lk(g_clip_web_mutex);
        if(g_clip_web_job.running) {
            // 复用在途任务:之前按过 Esc 的丢弃意图作废,重新接管结果。
            g_clip_web_job.want_discard = false;
        } else if(g_clip_web_job.done && !g_clip_web_job.consumed &&
                  !g_clip_web_job.want_discard) {
            // 有效结果还没贴上去,留给下一次 clip_web_poll。
        } else {
            // 空闲,或上一个结果已被要求丢弃(可能连了网/起了服务):先回收再重连。
            if(g_clip_web_job.done && !g_clip_web_job.consumed) {
                stale = g_clip_web_job;
                reclaim_stale = true;
            }
            g_clip_web_job = ClipWebJob{};
            g_clip_web_job.running = true;
            g_clip_web_job.consumed = false;
            spawn = true;
        }
    }
    if(reclaim_stale) {
        if(stale.ok && clip_web_active()) clip_web_stop();
        if(stale.wifi_owned) wifi_disconnect_async();
    }
    if(spawn) {
        try {
            std::thread(clip_web_connect_worker).detach();
        } catch(...) {
            std::lock_guard<std::mutex> lk(g_clip_web_mutex);
            g_clip_web_job = ClipWebJob{};
            g_clip_menu.web_msg = "无法启动连接任务";
            need_draw = true;
        }
    }
    if(need_draw) draw_clip_menu();
}

static void clip_menu_open() {
    if(g_clip_menu.active) return;
    g_linux_ime.cancel_composition();  // 只丢未上屏的拼音,不动输入法开关
    g_clip_menu.active = true;
    g_clip_menu.web = false;
    g_clip_menu.sel = 0;
    g_clip_menu.scroll = 0;
    g_clip_menu.last_delete_ms = 0;
    g_clip_menu.wifi_owned = false;
    g_clip_menu.web_url.clear();
    g_clip_menu.web_msg.clear();
    g_clip_menu.layer = nullptr;
    draw_clip_menu();
}

// 把一条历史粘贴进当前输入目标。单行输入框先把多行压平。
static void clip_paste_active(const std::string &text) {
    if(text.empty()) return;
    if(dictapp::quick_active()) {
        if(dictapp::quick_paste_text(text)) update_ime_bar();
        return;
    }
    if(g_screen == Screen::Flomo) { flomo::paste_text(text); return; }
    if(g_screen == Screen::DictApp) { dictapp::paste_text(text); return; }
    if(g_screen == Screen::Terminal) { terminal::insert_utf8(text); return; }
    lv_obj_t *ta = active_textarea();
    if(!ta) return;
    if(ta == g_editor && g_editor_blocked) return;
    std::string t = lv_textarea_get_one_line(ta) ? flatten_single_line(text) : text;
    if(t.empty()) return;
    if(ta == g_editor) {
        if(g_ed_sel_anchor >= 0) editor_delete_selection();
        else editor_record_undo();
    }
    lv_textarea_add_text(ta, t.c_str());
    // 编辑器有自己的叠加层/竖排视图,插入后要按 handle_editor 的收尾流程重排一次。
    if(ta == g_editor) {
        if(g_vt_view) editor_vt_refresh();
        else if(g_md_view) editor_md_refresh();
        else { editor_sel_sync_label(); editor_follow_cursor(); }
        if(g_linux_ime.composing()) update_ime_bar();
    }
}

static void clip_menu_handle(int key) {
    if(!g_clip_menu.active) return;

    // 网络模式:HTTP 线程可能正在增删条目,这里不读历史。Esc 停服回列表,
    // Win+V 关掉整个菜单;其余键吞掉。
    if(g_clip_menu.web) {
        if(key == 27) {
            clip_web_stop_resources();
            const int count = cliphist_count();
            if(g_clip_menu.sel >= count) g_clip_menu.sel = count - 1;
            if(g_clip_menu.sel < 0) g_clip_menu.sel = 0;
            draw_clip_menu();
        } else if(key == KEY_WIN_V) {
            clip_menu_close();
        }
        return;
    }

    int count = cliphist_count();
    if(g_clip_menu.sel >= count) g_clip_menu.sel = count - 1;
    if(g_clip_menu.sel < 0) g_clip_menu.sel = 0;

    if(key == 'w' || key == 'W') { clip_enter_web(); return; }
    if(key == KEY_UP || key == 'k') {
        if(g_clip_menu.sel > 0) --g_clip_menu.sel;
        draw_clip_menu();
        return;
    }
    if(key == KEY_DOWN || key == 'j') {
        if(g_clip_menu.sel + 1 < count) ++g_clip_menu.sel;
        draw_clip_menu();
        return;
    }
    if(key == KEY_WIN_V || key == 27) { clip_menu_close(); return; }
    if(key == 'd' || key == 'D') {
        // 300ms 去抖:按住 d 的自动重复不该把历史一口气清空。
        const uint32_t now = lv_tick_get();
        if(count > 0 && (g_clip_menu.last_delete_ms == 0 || now - g_clip_menu.last_delete_ms >= 300)) {
            g_clip_menu.last_delete_ms = now;
            cliphist_remove(g_clip_menu.sel);
            count = cliphist_count();
            if(g_clip_menu.sel >= count) g_clip_menu.sel = count - 1;
            if(g_clip_menu.sel < 0) g_clip_menu.sel = 0;
        }
        draw_clip_menu();
        return;
    }
    if(key == '\n' || key == '\r') {
        if(count == 0) return;
        std::string text;
        bool linewise = false;
        if(!cliphist_get(g_clip_menu.sel, text, &linewise)) return;
        // 用历史条目不算一次新的复制:只更新当前剪贴板,不重排历史。
        clipboard_set(text, linewise, false);
        clip_menu_close();
        clip_paste_active(text);
        return;
    }
    // 其余按键吞掉,避免菜单开着时触发底层界面的快捷键。
}

// ── 编辑器快捷菜单(单按左 Win 弹出) ────────────────────────────────────

enum class ShortcutAction {
    None = 0,
    Save,
    Clipboard,
    Inspiration,
    Flomo,
    Search,
    Outline,
    MarkdownToggle,
    History,
    Prompt,
    Polish,
    AiChat,
    DictLookup,
    Weather,
    FileManager,
    Help,
    Exit,
    Bold,
    Italic,
    Underline,
    Highlight,
    Code,
    Strike,
    Link,
    Cut,
    Copy,
    Paste,
    SelectAll,
};

struct ShortcutItem {
    ShortcutAction action;
    const char *label;
    const char *shortcut;
};

static ShortcutItem g_sc_items[24];
static int g_sc_count = 0;
static int g_sc_sel = 0;
static int g_sc_scroll = 0;  // 列表首项下标(放不下时滚动)
static bool g_sc_active = false;
static lv_obj_t *g_sc_layer = nullptr;
static const char *g_sc_title = "快捷菜单";

static bool editor_has_selection() {
    if(!g_editor || g_ed_sel_anchor < 0) return false;
    return !editor_selected_text().empty();
}

static bool editor_is_empty() {
    if(!g_editor) return true;
    const char *t = lv_textarea_get_text(g_editor);
    return !t || !*t;
}

// 单按 Win 时是否允许弹快捷菜单。模态框/后台生成期间不弹;字母选字键设为 lwin
// 且候选正可用时,这一下轻点归输入法。
static bool shortcut_menu_allowed() {
    if(g_editor_exit_asking) return false;
    if(g_toc.active) return false;
    if(g_search_panel || g_polish_panel || g_ai_chat.open || g_file_panel_state.active) return false;
    if(dictapp::quick_active()) return false;
    if(g_settings.letterSelKey() == "lwin" && g_linux_ime.active() &&
       g_linux_ime.letter_sel_tap_available())
        return false;
    return true;
}

static void sc_add(ShortcutAction action, const char *label, const char *shortcut) {
    if(g_sc_count >= (int)(sizeof(g_sc_items) / sizeof(g_sc_items[0]))) return;
    g_sc_items[g_sc_count].action = action;
    g_sc_items[g_sc_count].label = label;
    g_sc_items[g_sc_count].shortcut = shortcut;
    ++g_sc_count;
}

static void sc_build() {
    g_sc_count = 0;
    if(editor_has_selection()) {
        g_sc_title = "编辑菜单";
        sc_add(ShortcutAction::Bold, "粗体", "Ctrl+B");
        sc_add(ShortcutAction::Italic, "斜体", "Ctrl+I");
        sc_add(ShortcutAction::Underline, "下划线", "Ctrl+U");
        sc_add(ShortcutAction::Highlight, "高亮", "Ctrl+H");
        sc_add(ShortcutAction::Code, "代码", "Ctrl+@");
        sc_add(ShortcutAction::Strike, "删除线", "Ctrl+^");
        sc_add(ShortcutAction::Link, "链接", "Ctrl+L");
        sc_add(ShortcutAction::Cut, "剪切", "Ctrl+X");
        sc_add(ShortcutAction::Copy, "复制", "Ctrl+C");
        sc_add(ShortcutAction::Paste, "粘贴", "Ctrl+V");
        sc_add(ShortcutAction::SelectAll, "全选", "Ctrl+A");
        return;
    }
    g_sc_title = "快捷菜单";
    sc_add(ShortcutAction::Save, "保存", "Ctrl+S");
    sc_add(ShortcutAction::Clipboard, "剪贴板", "Alt+V");
    sc_add(ShortcutAction::Inspiration, "灵感", "Alt+I");
    sc_add(ShortcutAction::Flomo, "发送到 Flomo", "Ctrl+F");
    sc_add(ShortcutAction::Search, "查找/替换", "Ctrl+/");
    sc_add(ShortcutAction::Outline, "大纲目录", "Alt+O");
    sc_add(ShortcutAction::MarkdownToggle,
           g_settings.markdown_render() ? "Markdown渲染 开" : "Markdown渲染 关", "Ctrl+M");
    // 快捷编辑/文件编辑里 Ctrl+Y 有自己的含义,版本历史只在日记会话里列。
    if(g_settings.version_history() && g_quick_slot < 0 && g_file_edit_path.empty())
        sc_add(ShortcutAction::History, "版本历史", "Ctrl+Y");
    if(g_settings.app_mode() == "journal")
        sc_add(ShortcutAction::Prompt, "AI 提示词", "Ctrl+P");
    if(editor_has_selection()) sc_add(ShortcutAction::Polish, "AI 润色(选区)", "Ctrl+O");
    else if(!editor_is_empty()) sc_add(ShortcutAction::Polish, "AI 润色", "Ctrl+O");
    sc_add(ShortcutAction::AiChat, "ai对话", "Alt+C");
    sc_add(ShortcutAction::DictLookup, "查词典", "Alt+D");
    if(g_template_journal) sc_add(ShortcutAction::Weather, "获取天气", "Alt+W");
    if(!g_file_edit_path.empty()) sc_add(ShortcutAction::FileManager, "文件管理器", "Ctrl+E");
    sc_add(ShortcutAction::Help, "帮助", "Ctrl+?");
    sc_add(ShortcutAction::Exit, "退出", "Ctrl+Q");
}

static int menu_text_width(const std::string &s) {
    const lv_font_t *f = g_ui_font ? g_ui_font : LV_FONT_DEFAULT;
    return (int)lv_text_get_width(s.c_str(), (uint32_t)s.size(), f, 0);
}

static void draw_shortcut_menu() {
    overlay_drop(g_sc_layer);
    g_sc_layer = overlay_layer_begin();
    lv_obj_t *layer = g_sc_layer;
    if(g_sc_count <= 0) return;

    const int lh = ui_line_h();
    const int row_h = lh + ui_px(4);
    const int pad = ui_px(10);
    const int margin = ui_px(24);
    int panel_w = screen_w() - margin * 2;
    if(panel_w > ui_px(640)) panel_w = ui_px(640);
    // 条件项全开时一屏放不下,固定标题/提示行,中间列表滚动。
    const int max_h = screen_h() - margin * 2;
    const int fixed_h = pad * 2 + row_h * 2;
    int max_rows = (max_h - fixed_h) / row_h;
    if(max_rows < 1) max_rows = 1;
    const int visible = g_sc_count < max_rows ? g_sc_count : max_rows;
    const int panel_h = fixed_h + visible * row_h;

    if(g_sc_sel < 0) g_sc_sel = 0;
    if(g_sc_sel >= g_sc_count) g_sc_sel = g_sc_count - 1;
    if(g_sc_sel < g_sc_scroll) g_sc_scroll = g_sc_sel;
    if(g_sc_sel >= g_sc_scroll + visible) g_sc_scroll = g_sc_sel - visible + 1;
    if(g_sc_scroll > g_sc_count - visible) g_sc_scroll = g_sc_count - visible;
    if(g_sc_scroll < 0) g_sc_scroll = 0;

    lv_obj_t *panel = menu_panel(layer, panel_w, panel_h);
    const int inner_x = pad;
    const int inner_w = panel_w - pad * 2;

    int sc_w = 0;
    for(int i = 0; i < g_sc_count; ++i) {
        const int w = menu_text_width(g_sc_items[i].shortcut);
        if(w > sc_w) sc_w = w;
    }
    const int label_x = inner_x + ui_px(4) + sc_w + ui_px(14);

    menu_text(panel, g_sc_title, inner_x, pad, inner_w, row_h);
    const int list_y = pad + row_h;
    for(int row = 0; row < visible; ++row) {
        const int i = g_sc_scroll + row;
        if(i >= g_sc_count) break;
        const int top = list_y + row * row_h;
        const bool sel = i == g_sc_sel;
        if(sel) menu_highlight(panel, ui_px(4), top, panel_w - ui_px(8), row_h);
        menu_text(panel, g_sc_items[i].shortcut, inner_x, top, sc_w + ui_px(8), row_h, sel);
        menu_text(panel, g_sc_items[i].label, label_x, top,
                  panel_w - label_x - pad, row_h, sel);
    }
    // 列表放不下时右侧画滚动条,提示还有被裁掉的项。
    if(g_sc_count > visible) {
        const int track_x = panel_w - ui_px(8);
        const int track_y = list_y + ui_px(2);
        const int track_h = visible * row_h - ui_px(4);
        if(track_h > 0) {
            lv_obj_t *track = lv_obj_create(panel);
            lv_obj_remove_style_all(track);
            lv_obj_set_pos(track, track_x, track_y);
            lv_obj_set_size(track, ui_px(3), track_h);
            lv_obj_set_style_bg_color(track, g_theme.muted, 0);
            lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
            lv_obj_remove_flag(track, LV_OBJ_FLAG_SCROLLABLE);
            int thumb_h = track_h * visible / g_sc_count;
            if(thumb_h < ui_px(8)) thumb_h = ui_px(8);
            if(thumb_h > track_h) thumb_h = track_h;
            int thumb_y = track_y;
            if(track_h > thumb_h)
                thumb_y += (track_h - thumb_h) * g_sc_scroll / (g_sc_count - visible);
            lv_obj_t *thumb = lv_obj_create(panel);
            lv_obj_remove_style_all(thumb);
            lv_obj_set_pos(thumb, track_x, thumb_y);
            lv_obj_set_size(thumb, ui_px(3), thumb_h);
            lv_obj_set_style_bg_color(thumb, g_theme.fg, 0);
            lv_obj_set_style_bg_opa(thumb, LV_OPA_COVER, 0);
            lv_obj_remove_flag(thumb, LV_OBJ_FLAG_SCROLLABLE);
        }
    }
    menu_text(panel, "↑↓ 选择  Enter/快捷键 执行  Esc 关闭",
              inner_x, panel_h - pad - row_h, inner_w, row_h, false, true);
}

static void shortcut_menu_close() {
    if(!g_sc_active) return;
    g_sc_active = false;
    overlay_drop(g_sc_layer);
    if(g_editor) update_ime_bar();
}

static void shortcut_menu_open() {
    if(g_sc_active) return;
    g_linux_ime.cancel_composition();
    sc_build();
    g_sc_sel = 0;
    g_sc_scroll = 0;
    g_sc_active = true;
    g_sc_layer = nullptr;
    draw_shortcut_menu();
}

static ShortcutAction shortcut_action_from_key(int key) {
    switch(key) {
    case 0x13: return ShortcutAction::Save;
    case KEY_WIN_V: return ShortcutAction::Clipboard;
    case KEY_ALT_I: return ShortcutAction::Inspiration;
    case 0x06: return ShortcutAction::Flomo;
    case KEY_SEARCH: return ShortcutAction::Search;
    case KEY_TOC: return ShortcutAction::Outline;
    case KEY_MD_TOGGLE: return ShortcutAction::MarkdownToggle;
    case 0x19: return ShortcutAction::History;
    case 0x10: return ShortcutAction::Prompt;
    case 0x0F: return ShortcutAction::Polish;
    case KEY_ALT_C: return ShortcutAction::AiChat;
    case KEY_ALT_D: return ShortcutAction::DictLookup;
    case KEY_ALT_W: return ShortcutAction::Weather;
    case 0x05: return ShortcutAction::FileManager;
    case KEY_HELP: return ShortcutAction::Help;
    case 0x11: return ShortcutAction::Exit;
    case 0x02: return ShortcutAction::Bold;
    case KEY_CTRL_I: return ShortcutAction::Italic;
    case 0x15: return ShortcutAction::Underline;
    case KEY_CTRL_H: return ShortcutAction::Highlight;
    case KEY_INLINE_CODE: return ShortcutAction::Code;
    case KEY_STRIKE: return ShortcutAction::Strike;
    case 0x0C: return ShortcutAction::Link;
    case 0x18: return ShortcutAction::Cut;
    case 0x03: return ShortcutAction::Copy;
    case 0x16: return ShortcutAction::Paste;
    case 0x01: return ShortcutAction::SelectAll;
    default: return ShortcutAction::None;
    }
}

static ShortcutAction shortcut_menu_handle(int key) {
    if(!g_sc_active) return ShortcutAction::None;
    if(key == KEY_UP || key == 'k') {
        if(g_sc_sel > 0) --g_sc_sel;
        draw_shortcut_menu();
        return ShortcutAction::None;
    }
    if(key == KEY_DOWN || key == 'j') {
        if(g_sc_sel + 1 < g_sc_count) ++g_sc_sel;
        draw_shortcut_menu();
        return ShortcutAction::None;
    }
    if(key == 27 || key == 'q' || key == 'Q' || key == KEY_MOD_TAP_LGUI) {
        shortcut_menu_close();
        return ShortcutAction::None;
    }
    if(key == '\n' || key == '\r') {
        ShortcutAction act = ShortcutAction::None;
        if(g_sc_sel >= 0 && g_sc_sel < g_sc_count) act = g_sc_items[g_sc_sel].action;
        shortcut_menu_close();
        return act;
    }
    // 菜单里列出的快捷键直接执行对应项,不用先移光标再 Enter。
    const ShortcutAction keyed = shortcut_action_from_key(key);
    if(keyed != ShortcutAction::None) {
        for(int i = 0; i < g_sc_count; ++i) {
            if(g_sc_items[i].action != keyed) continue;
            shortcut_menu_close();
            return keyed;
        }
    }
    // 其余按键吞掉,避免菜单开着时触发底层界面的快捷键。
    return ShortcutAction::None;
}

// ─────────────────────────────────────────────────────────────────────────
// WiFi 电源快捷开关 (F11,终端模式除外)
// ─────────────────────────────────────────────────────────────────────────

struct WifiPopupState {
    bool active = false;
    int sel = 0;
    lv_obj_t *layer = nullptr;
};
static WifiPopupState g_wifi_popup;

static void draw_wifi_popup() {
    overlay_drop(g_wifi_popup.layer);
    g_wifi_popup.layer = overlay_layer_begin();
    lv_obj_t *layer = g_wifi_popup.layer;

    const bool on = g_wifi.powered();
    const bool available = g_wifi.power_control_available();
    const int lh = ui_line_h();
    const int row_h = lh + ui_px(4);
    const int pad = ui_px(10);
    int panel_w = screen_w() - ui_px(48);
    if(panel_w > ui_px(460)) panel_w = ui_px(460);
    const int panel_h = pad * 2 + row_h * 4;

    lv_obj_t *panel = menu_panel(layer, panel_w, panel_h);
    const int inner_x = pad;
    const int inner_w = panel_w - pad * 2;

    menu_text(panel, std::string("WiFi 电源（当前：") + (on ? "开" : "关") + "）",
              inner_x, pad, inner_w, row_h);
    const char *labels[2] = {"开启 WiFi", "关闭 WiFi"};
    for(int i = 0; i < 2; ++i) {
        const int top = pad + row_h * (1 + i);
        const bool sel = i == g_wifi_popup.sel;
        if(sel) menu_highlight(panel, ui_px(4), top, panel_w - ui_px(8), row_h);
        bool is_current = (i == 0) == on;
        std::string text = labels[i];
        if(is_current) text += "（当前）";
        menu_text(panel, text, inner_x, top, inner_w, row_h, sel);
    }
    const char *hint = available ? "↑↓ 选择  Enter 应用  Esc 关闭"
                                 : "此设备不支持 WiFi 电源开关";
    menu_text(panel, hint, inner_x, panel_h - pad - row_h, inner_w, row_h, false, true);
}

static void wifi_popup_close() {
    if(!g_wifi_popup.active) return;
    g_wifi_popup.active = false;
    overlay_drop(g_wifi_popup.layer);
    if(g_editor) update_ime_bar();
}

static void wifi_popup_open() {
    if(g_wifi_popup.active) return;
    g_linux_ime.cancel_composition();
    g_wifi_popup.active = true;
    g_wifi_popup.sel = g_wifi.powered() ? 0 : 1;
    g_wifi_popup.layer = nullptr;
    draw_wifi_popup();
}

static void wifi_popup_handle(int key) {
    if(!g_wifi_popup.active) return;
    if(key == KEY_UP || key == 'k') {
        if(g_wifi_popup.sel > 0) --g_wifi_popup.sel;
        draw_wifi_popup();
        return;
    }
    if(key == KEY_DOWN || key == 'j') {
        if(g_wifi_popup.sel < 1) ++g_wifi_popup.sel;
        draw_wifi_popup();
        return;
    }
    if(key == 27 || key == 'q' || key == 'Q' || key == KEY_F11) {
        wifi_popup_close();
        return;
    }
    if(key == '\n' || key == '\r') {
        const bool want_on = g_wifi_popup.sel == 0;
        const bool cur_on = g_wifi.powered();
        std::string message;
        if(want_on != cur_on || !g_wifi.power_control_available()) {
            if(!g_wifi.power_control_available())
                message = "此设备不支持 WiFi 电源开关";
            else if(wifi_power_start(want_on))
                message = want_on ? "正在开启 WiFi..." : "正在关闭 WiFi...";
            else
                message = "WiFi 电源切换中，请稍候";
        } else {
            message = cur_on ? "WiFi 已开启" : "WiFi 已关闭";
        }
        wifi_popup_close();
        if(g_screen == Screen::Settings) render();
        if(g_screen != Screen::Flomo) set_status(message);
        return;
    }
    // 其余按键吞掉,避免浮窗开着时触发底层界面的快捷键。
}

// ─────────────────────────────────────────────────────────────────────────
// 大纲目录浮层 (Alt+O)
//
// 与 ESP32 版同一套交互:打开时快照标题行号/级别,↑↓/PgUp/PgDn/Home/End 选择,
// Enter 跳到该标题,Esc/Alt+O 关闭。与 "Markdown渲染" 开关无关 —— 关掉实时渲染
// 也能按标题跳转,目录里始终显示渲染后的标题(级别图标 + 隐藏内联标记)。
// ─────────────────────────────────────────────────────────────────────────


static int toc_row_h() { return ui_line_h() + ui_px(4); }

// 一屏能放下的列表行数(标题行、提示行各占一行,固定不滚)。
static int toc_max_rows() {
    const int pad = ui_px(10);
    const int margin = ui_px(24);
    const int row_h = toc_row_h();
    int rows = (screen_h() - margin * 2 - pad * 2 - row_h * 2) / row_h;
    if(rows < 1) rows = 1;
    return rows;
}

// 与编辑器叠加层/竖排同一套代码围栏状态机,只挑出标题行,不建整篇 MdLineInfo。
static void toc_collect(const std::string &text, std::vector<int> &lines, std::vector<int> &levels) {
    MdDoc ml;
    md_split_caret(text, 0, ml);
    bool inCode = false;
    for(size_t i = 0; i < ml.lines.size(); ++i) {
        const std::string &ln = ml.lines[i];
        size_t lead = 0;
        while(lead < ln.size() && ln[lead] == ' ') ++lead;
        bool fence = ln.compare(lead, 3, "```") == 0 || ln.compare(lead, 3, "~~~") == 0;
        if(fence) { inCode = !inCode; continue; }
        if(inCode) continue;
        int h = md_heading_level_of(ln);
        if(h > 0) { lines.push_back((int)i); levels.push_back(h); }
    }
}

static const lv_font_t *toc_heading_font() {
    if(g_editor_bold_font) return g_editor_bold_font;
    if(g_editor_font) return g_editor_font;
    return g_ui_font ? g_ui_font : LV_FONT_DEFAULT;
}

static void editor_toc_close() {
    if(!g_toc.active) return;
    g_toc.active = false;
    overlay_drop(g_toc.layer);
    g_toc.sel = 0;
    g_toc.scroll = 0;
    std::vector<int>().swap(g_toc.lines);  // clear 只改 size,容量会常驻内部内存
    std::vector<int>().swap(g_toc.levels);
    if(g_editor) update_ime_bar();
}

static void editor_toc_draw() {
    overlay_drop(g_toc.layer);
    g_toc.layer = overlay_layer_begin();
    lv_obj_t *layer = g_toc.layer;
    const int total = (int)g_toc.lines.size();
    const int row_h = toc_row_h();
    const int pad = ui_px(10);
    const int margin = ui_px(24);
    int panel_w = screen_w() - margin * 2;
    if(panel_w > ui_px(720)) panel_w = ui_px(720);
    const int max_rows = toc_max_rows();
    const int visible = total > 0 ? (total < max_rows ? total : max_rows) : 1;
    const int panel_h = pad * 2 + row_h * (visible + 2);

    if(g_toc.sel < 0) g_toc.sel = 0;
    if(total > 0 && g_toc.sel >= total) g_toc.sel = total - 1;
    if(g_toc.sel < g_toc.scroll) g_toc.scroll = g_toc.sel;
    if(g_toc.sel >= g_toc.scroll + visible) g_toc.scroll = g_toc.sel - visible + 1;
    if(total > visible && g_toc.scroll > total - visible) g_toc.scroll = total - visible;
    if(g_toc.scroll < 0) g_toc.scroll = 0;

    lv_obj_t *panel = menu_panel(layer, panel_w, panel_h);
    const int inner_x = pad;
    const int inner_w = panel_w - pad * 2;

    menu_text(panel, "大纲目录", inner_x, pad, inner_w, row_h);
    if(total > 0) {
        std::string info = std::to_string(g_toc.sel + 1) + "/" + std::to_string(total);
        const int iw = menu_text_width(info);
        menu_text(panel, info, panel_w - pad - iw, pad, iw, row_h);
    }
    const int list_y = pad + row_h;

    if(total == 0) {
        menu_text(panel, "当前文件没有可跳转的标题", inner_x, list_y, inner_w, row_h, false, true);
    } else {
        const char *ctxt = g_editor ? lv_textarea_get_text(g_editor) : "";
        MdDoc ml;
        md_split_caret(ctxt ? ctxt : "", 0, ml);
        const int indent = ui_px(22);  // 每级标题缩进
        const lv_font_t *hfont = toc_heading_font();
        for(int row = 0; row < visible; ++row) {
            const int idx = g_toc.scroll + row;
            if(idx >= total) break;
            const int li = g_toc.lines[idx];
            if(li < 0 || li >= (int)ml.lines.size()) continue;
            const int row_top = list_y + row * row_h;
            const bool sel = idx == g_toc.sel;
            if(sel) menu_highlight(panel, ui_px(4), row_top, panel_w - ui_px(8), row_h);
            int level = g_toc.levels[idx];
            if(level < 1) level = 1;
            if(level > 6) level = 6;
            // 目录里始终用渲染后的标题(级别图标 + 去掉内联标记),与实时渲染开关无关。
            MdRender d = md_build_line(ml.lines[li], false, -1);
            const int x = inner_x + ui_px(4) + (level - 1) * indent;
            int w = panel_w - pad - x;
            if(w < ui_px(16)) w = ui_px(16);
            lv_obj_t *lbl = label_raw(panel, d.text, x, row_top, w, row_h);
            lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_font(lbl, hfont, 0);
            lv_obj_set_style_text_color(lbl, sel ? g_theme.bg : md_heading_color_for(level), 0);
            lv_obj_remove_flag(lbl, LV_OBJ_FLAG_SCROLLABLE);
        }
        // 列表放不下时右侧画滚动条,提示还有被裁掉的项。
        if(total > visible) {
            const int track_x = panel_w - ui_px(8);
            const int track_y = list_y + ui_px(2);
            const int track_h = visible * row_h - ui_px(4);
            if(track_h > 0) {
                lv_obj_t *track = lv_obj_create(panel);
                lv_obj_remove_style_all(track);
                lv_obj_set_pos(track, track_x, track_y);
                lv_obj_set_size(track, ui_px(3), track_h);
                lv_obj_set_style_bg_color(track, g_theme.muted, 0);
                lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
                lv_obj_remove_flag(track, LV_OBJ_FLAG_SCROLLABLE);
                int thumb_h = track_h * visible / total;
                if(thumb_h < ui_px(8)) thumb_h = ui_px(8);
                if(thumb_h > track_h) thumb_h = track_h;
                int thumb_y = track_y;
                if(track_h > thumb_h)
                    thumb_y += (track_h - thumb_h) * g_toc.scroll / (total - visible);
                lv_obj_t *thumb = lv_obj_create(panel);
                lv_obj_remove_style_all(thumb);
                lv_obj_set_pos(thumb, track_x, thumb_y);
                lv_obj_set_size(thumb, ui_px(3), thumb_h);
                lv_obj_set_style_bg_color(thumb, g_theme.fg, 0);
                lv_obj_set_style_bg_opa(thumb, LV_OPA_COVER, 0);
                lv_obj_remove_flag(thumb, LV_OBJ_FLAG_SCROLLABLE);
            }
        }
    }

    menu_text(panel, "↑↓ 选择  Enter 跳转  Esc 关闭",
              inner_x, panel_h - pad - row_h, inner_w, row_h, false, true);
}

static void editor_toc_jump() {
    if(!g_editor) return;
    if(g_toc.sel < 0 || g_toc.sel >= (int)g_toc.lines.size()) { editor_toc_close(); return; }
    const int li = g_toc.lines[g_toc.sel];
    const char *ctxt = lv_textarea_get_text(g_editor);
    std::string text = ctxt ? ctxt : "";
    MdDoc ml;
    md_split_caret(text, 0, ml);
    if(li < 0 || li >= (int)ml.lines.size()) { editor_toc_close(); return; }
    // 光标落在标题标记(含其后的空格)之后,渲染时正好从图标/正文开始。
    MdRender d = md_build_line(ml.lines[li], false, -1);
    uint32_t byte = ml.start[li] + (uint32_t)d.body_off;
    if(byte > (uint32_t)text.size()) byte = (uint32_t)text.size();
    editor_toc_close();
    // 离开选区,否则跳转后旧锚点会留下一大段选区。
    g_ed_sel_anchor = -1;
    if(editor_vertical()) vt_set_caret_byte((int)byte);
    else lv_textarea_set_cursor_pos(g_editor, utf8_char_count(text.substr(0, byte)));
    if(g_vt_view) editor_vt_refresh();
    else if(g_md_view) editor_md_refresh();
    else editor_follow_cursor();
    update_ime_bar();
}

static void editor_toc_open() {
    if(!g_editor || g_toc.active) return;
    g_linux_ime.cancel_composition();  // 只丢未上屏的组合,保留输入法开关状态
    const char *ctxt = lv_textarea_get_text(g_editor);
    std::string text = ctxt ? ctxt : "";
    std::vector<int>().swap(g_toc.lines);
    std::vector<int>().swap(g_toc.levels);
    toc_collect(text, g_toc.lines, g_toc.levels);
    // 默认选中光标之前(含)的最后一个标题,从当前阅读位置继续。
    MdDoc ml;
    md_split_caret(text, (uint32_t)editor_caret_byte(), ml);
    g_toc.sel = 0;
    for(int i = 0; i < (int)g_toc.lines.size(); ++i) {
        if(g_toc.lines[i] <= ml.caret_line) g_toc.sel = i;
        else break;
    }
    g_toc.scroll = 0;
    const int vis = toc_max_rows();
    if(g_toc.sel >= vis) g_toc.scroll = g_toc.sel - vis + 1;
    g_toc.active = true;
    g_toc.layer = nullptr;
    editor_toc_draw();
}

static void editor_toc_handle(int key) {
    const int total = (int)g_toc.lines.size();
    const int vis = toc_max_rows();
    if(key == KEY_TOC || key == 27 || key == 'q' || key == 'Q' || key == KEY_MOD_TAP_LGUI) {
        editor_toc_close();
        return;
    }
    if(key == KEY_UP || key == 'k') {
        if(g_toc.sel > 0) --g_toc.sel;
    } else if(key == KEY_DOWN || key == 'j') {
        if(g_toc.sel + 1 < total) ++g_toc.sel;
    } else if(key == KEY_PAGE_UP) {
        g_toc.sel -= vis;
        if(g_toc.sel < 0) g_toc.sel = 0;
    } else if(key == KEY_PAGE_DOWN) {
        if(total > 0) {
            g_toc.sel += vis;
            if(g_toc.sel >= total) g_toc.sel = total - 1;
        }
    } else if(key == KEY_HOME) {
        g_toc.sel = 0;
    } else if(key == KEY_END) {
        g_toc.sel = total > 0 ? total - 1 : 0;
    } else if((key == '\n' || key == '\r') && total > 0) {
        editor_toc_jump();
        return;
    }
    editor_toc_draw();
}

static void handle_key(int key) {
    if(key == KEY_USB_KBD_TOGGLE) {
        usb_kbd_toggle_from_key();
        return;
    }
    // 退出确认框是模态的:吃掉所有按键。Ctrl+Q 在三种工作模式下都灵,也放在最前面,
    // 免得被下面的输入法/文件槽位快捷键抢走。
    if(g_quit_asking) { quit_confirm_key(key); return; }
    // 浮层菜单开着时吞掉所有键。快捷菜单的选项在这里翻译成原有快捷键、再走一遍
    // handle_key —— 比如「剪贴板」注入 KEY_WIN_V,正好命中下面的剪贴板历史分支。
    if(g_clip_menu.active) { clip_menu_handle(key); return; }
    if(g_sc_active) {
        ShortcutAction act = shortcut_menu_handle(key);
        switch(act) {
        case ShortcutAction::Clipboard: handle_key(KEY_WIN_V); break;
        case ShortcutAction::Save: handle_key(0x13); break;
        case ShortcutAction::Inspiration: handle_key(KEY_ALT_I); break;
        case ShortcutAction::Flomo: handle_key(0x06); break;
        case ShortcutAction::Search: handle_key(KEY_SEARCH); break;
        case ShortcutAction::Outline: handle_key(KEY_TOC); break;
        case ShortcutAction::MarkdownToggle: handle_key(KEY_MD_TOGGLE); break;
        case ShortcutAction::History: handle_key(0x19); break;
        case ShortcutAction::Prompt: handle_key(0x10); break;
        case ShortcutAction::Polish: handle_key(0x0F); break;
        case ShortcutAction::AiChat: handle_key(KEY_ALT_C); break;
        case ShortcutAction::DictLookup: handle_key(KEY_ALT_D); break;
        case ShortcutAction::Weather: start_weather_fetch(false); break;
        case ShortcutAction::FileManager: handle_key(0x05); break;
        case ShortcutAction::Help: handle_key(KEY_HELP); break;
        case ShortcutAction::Exit: handle_key(0x11); break;
        case ShortcutAction::Bold: handle_key(0x02); break;
        case ShortcutAction::Italic: handle_key(KEY_CTRL_I); break;
        case ShortcutAction::Underline: handle_key(0x15); break;
        case ShortcutAction::Highlight: handle_key(KEY_CTRL_H); break;
        case ShortcutAction::Code: handle_key(KEY_INLINE_CODE); break;
        case ShortcutAction::Strike: handle_key(KEY_STRIKE); break;
        case ShortcutAction::Link: handle_key(0x0C); break;
        case ShortcutAction::Cut: handle_key(0x18); break;
        case ShortcutAction::Copy: handle_key(0x03); break;
        case ShortcutAction::Paste: handle_key(0x16); break;
        case ShortcutAction::SelectAll: handle_key(0x01); break;
        case ShortcutAction::None: break;
        }
        return;
    }
    if(g_wifi_popup.active) { wifi_popup_handle(key); return; }
    if(key == 0x11) { quit_begin(); return; }
    if(dictapp::quick_active()) { quick_dict_handle_key(key); return; }
    // F11(半角/全角)在非终端模式下是 WiFi 电源快捷开关;终端里继续转发给 shell。
    if(key == KEY_F11 && g_screen != Screen::Terminal) { wifi_popup_open(); return; }
    // 大纲目录是模态浮层:开着时所有按键归它,别让全局快捷键(剪贴板/灵感/输入法)
    // 在浮层下面改状态。Ctrl+Q 已在上一步放行。
    if(g_screen == Screen::Editor && g_toc.active) { handle_editor(key); return; }
    // 剪贴板历史是全局的,必须在把按键转给浮墨/终端之前拦截。
    if(key == KEY_WIN_V) { clip_menu_open(); return; }
    // 单按左 Win → 编辑器快捷菜单。右 Win 不认,免得设备报文误解析成修饰键单击。
    if(key == KEY_MOD_TAP_LGUI && g_screen == Screen::Editor && shortcut_menu_allowed()) {
        shortcut_menu_open();
        return;
    }
    // 浮墨屏自己处理所有键(含背光 OSD、输入法修饰键);Ctrl+Q 已在上面分流。
    // 它每帧 launder root,绝不能让 app_ui 的 OSD/退出框指针活到那一屏里。
    if(g_screen == Screen::Flomo) { flomo::handle_key(key); return; }
    // 词典屏同样自己处理所有键(背光 OSD、输入法修饰键、各页内导航)。
    if(g_screen == Screen::DictApp) { dictapp::handle_key(key); return; }
    // 终端自己处理所有键(含 F10 菜单、输入法键、背光和回看)。
    if(g_screen == Screen::Terminal) { terminal::handle_key(key); return; }
    if(key == KEY_BACKLIGHT_UP || key == KEY_BACKLIGHT_DOWN) {
        backlight_osd_step(key == KEY_BACKLIGHT_UP ? 1 : -1);
        return;
    }
    if(g_bl_osd_until) {
        if(key == 27) { backlight_osd_hide(); return; }
        backlight_osd_hide();
    }
    // Ctrl+Shift 轻点:只有 fcitx5 后端认(切 rime 方案),内置后端返回 false,不动。
    if(key == KEY_IM_SWITCH) {
        if(g_linux_ime.switch_schema()) update_ime_bar();
        return;
    }
    if(g_linux_ime.active()) {
        if(key == KEY_FULLWIDTH_TOGGLE) {
            g_linux_ime.toggle_fullwidth();
            update_ime_bar();
            return;
        }
        if(key == KEY_TRAD_TOGGLE) {
            g_linux_ime.toggle_trad();
            update_ime_bar();
            return;
        }
        if(key == KEY_LSHIFT_TAP) {
            g_linux_ime.toggle_english();
            update_ime_bar();
            return;
        }
    }
    if(g_settings.app_mode() == "quick" && key >= KEY_FILE_BASE && key <= KEY_FILE_BASE + 9) {
        open_quick_editor(key - KEY_FILE_BASE);
        return;
    }
    if(g_screen == Screen::AiChat) { ai_chat_key(key); return; }
    if(key == KEY_HELP && g_screen != Screen::Editor) { g_screen = g_screen == Screen::Help ? g_prev_screen : Screen::Help; render(); return; }
    if(g_screen == Screen::Help) { handle_help(key); return; }
    if(key == KEY_ALT_I) { goto_screen(Screen::Inspiration); return; }
    switch(g_screen) {
    case Screen::Main: handle_main(key); break;
    case Screen::Editor: handle_editor(key); break;
    case Screen::Browser: handle_browser(key); break;
    case Screen::Viewer:
        if(key == 'q' || key == 27) goto_screen(Screen::Browser);
        else if(key == 'e' || key == 'E') { clear_template_session(); g_quick_slot = -1; g_file_edit_path.clear(); g_edit_file = g_view_file; g_prompt.clear(); goto_screen(Screen::Editor); }
        else if(key == 'h' || key == 'H') { open_history(g_view_file, Screen::Viewer); }
        else if(key == KEY_DOWN || key == 'j') viewer_scroll_by(1);
        else if(key == KEY_UP || key == 'k') viewer_scroll_by(-1);
        else if(key == KEY_PAGE_DOWN) viewer_scroll_by(10);
        else if(key == KEY_PAGE_UP) viewer_scroll_by(-10);
        else render();
        break;
    case Screen::History: handle_history(key); break;
    case Screen::SettingText: handle_setting_text(key); break;
    case Screen::Gtd: handle_gtd(key); break;
    case Screen::Outline: handle_outline(key); break;
    case Screen::Sync: handle_sync(key); break;
    case Screen::Settings: handle_settings(key); break;
    case Screen::SoftwareUpdate: handle_update(key); break;
    case Screen::Wifi: handle_wifi(key); break;
    case Screen::Inspiration: handle_inspiration(key); break;
    case Screen::Dict: handle_dict(key); break;
    case Screen::FileMgr: handle_filemgr(key); break;
    case Screen::Flomo: break;   // 已在前面整键转给 flomo::handle_key
    case Screen::DictApp: break;  // 同上,已转给 dictapp::handle_key
    case Screen::Terminal: break;  // 同上,已转给 terminal::handle_key
    case Screen::Help: break;
    case Screen::AiChat: break;  // 已在前面整键转给 ai_chat_key
    }
    if(g_bl_osd_until) draw_backlight_osd();
}

// 屏幕是这台机器最大的耗电项:背光 50% 加上 LCD 控制器持续扫描。
// 空闲时间在设置里配(默认 30s 压到 20%,120s 关背光并 FBIOBLANK,0=永不);
// 任意按键立即恢复。只接管自己调暗/关掉的情况,用户手动关的背光不动。
static constexpr int kIdleDimPercent = 20;

static int g_idle_saved_pct = 0;  // >0: 已进入空闲,唤醒时恢复到这个亮度
static bool g_idle_screen_off = false;

static bool fb_blank_set(bool blank) {
    static int fd = -1;
    if(fd < 0) {
        const char *path = getenv("PJOURNAL_FB");
        if(!path || !*path) path = "/dev/fb0";
        fd = open(path, O_RDWR | O_CLOEXEC);
    }
    if(fd < 0) return false;
    return ioctl(fd, FBIOBLANK, blank ? FB_BLANK_NORMAL : FB_BLANK_UNBLANK) == 0;
}

static bool g_idle_warp_tried = false;

static void idle_wake() {
    g_idle_warp_tried = false;
    if(g_idle_screen_off) {
        // FBIOBLANK 只停/恢复 LCD 输出,帧缓冲里的画面还在,不用全屏重绘。
        // 重绘会在背光亮起后分条带写回 fb,armv7 上能看到一闪。
        fb_blank_set(false);
        g_idle_screen_off = false;
    }
    if(g_idle_saved_pct > 0) {
        const int pct = g_idle_saved_pct;
        g_idle_saved_pct = 0;
        backlight_set_percent(pct);
    }
}

static void idle_note_input() {
    idle_wake();
    g_idle_last_input_ms = lv_tick_get();
}

// 冷恢复/开盖不是按键事件,但面板已经被内核或脚本点亮。检查开盖沿和
// coldwarp.sh 留的唤醒标记,把空闲状态和硬件对齐,免得停在背光 0 等按键。
static int idle_read_lid() {
    FILE *f = fopen("/sys/class/gpio/gpio20/value", "r");
    if(!f) return -1;
    int v = -1;
    if(fscanf(f, "%d", &v) != 1) v = -1;
    fclose(f);
    return (v == 0 || v == 1) ? v : -1;
}

static void idle_poll_external_wake() {
    static uint32_t next_poll_ms = 0;
    static int last_lid = -1;
    const uint32_t now = lv_tick_get();
    if(next_poll_ms != 0 && (int32_t)(now - next_poll_ms) < 0) return;
    next_poll_ms = now + 200;

    bool wake = false;
    if(access("/run/pjournal-screen-wake", F_OK) == 0) {
        unlink("/run/pjournal-screen-wake");
        wake = true;
    }
    const int lid = idle_read_lid();
    if(lid >= 0) {
        if(last_lid == 0 && lid == 1) wake = true;
        last_lid = lid;
    }
    if(wake) idle_note_input();
}

static bool idle_ac_online() {
    FILE *f = fopen("/sys/class/power_supply/ac/online", "r");
    if(!f) return true;  // 判断不了就按外电处理,不 warp
    int v = 1;
    if(fscanf(f, "%d", &v) != 1) v = 1;
    fclose(f);
    return v != 0;
}

static pid_t g_idle_warp_pid = -1;

static void idle_start_warp() {
    pid_t pid = fork();
    if(pid < 0) return;
    if(pid == 0) {
        setsid();
        int fd = open("/tmp/pjournal-idle-warp.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
        if(fd >= 0) {
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            close(fd);
        }
        execl("/root/bin/coldwarp.sh", "coldwarp.sh", (char *)nullptr);
        unlink("/run/coldwarp.lock");
        unlink("/run/warpnet.off");
        _exit(127);
    }
    g_idle_warp_pid = pid;
}

static void idle_process() {
    idle_poll_external_wake();
    if(g_idle_warp_pid > 0) {
        int st = 0;
        if(waitpid(g_idle_warp_pid, &st, WNOHANG) == g_idle_warp_pid) g_idle_warp_pid = -1;
        else return;
    }
    if(!backlight_available() || backlight_is_off()) return;
    const uint32_t now = lv_tick_get();
    if(g_idle_last_input_ms == 0) { g_idle_last_input_ms = now; return; }
    const uint32_t idle = now - g_idle_last_input_ms;
    const uint32_t dim_ms = (uint32_t)g_settings.idle_dim_sec() * 1000u;
    const uint32_t off_ms = (dim_ms > 0 ? dim_ms : 0) + 60000u;
    const uint32_t sleep_ms = (uint32_t)g_settings.idle_sleep_sec() * 1000u;

    if(dim_ms > 0 && g_idle_saved_pct == 0 && idle >= dim_ms) {
        int cur = backlight_current_percent();
        g_idle_saved_pct = cur > 0 ? cur : kIdleDimPercent;
        if(cur > kIdleDimPercent) backlight_set_percent(kIdleDimPercent);
    }
    if(g_settings.idle_screenoff() && !g_idle_screen_off && idle >= off_ms) {
        if(g_idle_saved_pct == 0) {
            int cur = backlight_current_percent();
            g_idle_saved_pct = cur > 0 ? cur : kIdleDimPercent;
        }
        if(!backlight_is_off()) backlight_toggle_power();
        fb_blank_set(true);
        g_idle_screen_off = true;
    }
    // 到点真正 warp:快照保存后断电,下次按电源/开盖冷恢复。
    // 合盖归 lidwarp.sh 管;外电在位 coldwarp 会拒绝,只熄屏不 warp。
    if(sleep_ms > 0 && !g_idle_warp_tried && idle >= sleep_ms) {
        if(!g_idle_screen_off) {
            if(g_idle_saved_pct == 0) {
                int cur = backlight_current_percent();
                g_idle_saved_pct = cur > 0 ? cur : kIdleDimPercent;
            }
            if(!backlight_is_off()) backlight_toggle_power();
            fb_blank_set(true);
            g_idle_screen_off = true;
        }
        if(idle_read_lid() != 0 && !idle_ac_online() && access("/root/bin/coldwarp.sh", X_OK) == 0) {
            g_idle_warp_tried = true;
            idle_start_warp();
        }
    }
}

extern "C" void app_ui_handle_key(int key) {
    idle_note_input();
    handle_key(key);
}

extern "C" void app_ui_request_quit() {
    dictapp::shutdown();
    g_should_quit = true;
}

extern "C" bool app_ui_is_main_screen() {
    return g_screen == Screen::Main;
}

extern "C" void app_ui_insert_utf8(const char *text) {
    if(text) insert_utf8(text);
}

void app_ui_create() {
    srand((unsigned)time(nullptr));
    (void)app_ui_exe_path();
    apply_theme_values();
    journal_template_ensure_defaults();
    g_root = lv_screen_active();
    lv_obj_remove_style_all(g_root);
    g_linux_ime.begin();
    g_linux_ime.set_width_fn(ime_measure_width);
    app_ui_reload_font();
    if(g_settings.app_mode() == "quick") {
        open_quick_editor(0);
        return;
    }
    if(g_settings.app_mode() == "file") {
        open_file_editor(file_edit_last_name());
        return;
    }
    render();
}

bool app_ui_should_quit() {
    return g_should_quit;
}

void app_ui_request_reload() {
    dictapp::shutdown();
    g_reload_requested = true;
    g_should_quit = true;
}

bool app_ui_reload_requested() {
    return g_reload_requested;
}

void app_ui_return_to_main() {
    goto_screen(Screen::Main);
}

// 按键由输入线程写 eventfd 唤醒,主循环平时可以睡久一点。终端要频繁读 PTY
// 输出(回显、程序输出),保持 5ms;其它界面没有非要 30ms 一次的活,100ms 够了
// (按键会立即叫醒),搜索扫描/状态刷新都是按时间戳判断,不受轮询间隔影响。
int app_ui_poll_interval_ms() {
    return g_screen == Screen::Terminal ? 5 : 100;
}

void app_ui_tick() {
    // 网络剪贴板的 WiFi 连接在后台线程跑;结果在这里回主线程(菜单开着时也要跑)。
    clip_web_poll();
    // 空闲暗屏/关屏也要在菜单盖着时继续计时。
    idle_process();
    // 浮层菜单开着时,底层界面(尤其 flomo/terminal)不能继续 tick —— 它们可能重建
    // root,把盖在上面的菜单层一起删掉。菜单自己按按键事件重绘,不需要帧定时。
    if(g_clip_menu.active || g_sc_active || g_wifi_popup.active) return;
    // WiFi 管理页/电源开关的后台任务;放在浮层return之后,render 不会砸掉浮层。
    // 也要在浮墨/终端提前return之前跑:F11 电源浮窗在浮墨屏上也能开。
    wifi_poll();
    // 软件更新的检查/下载进度/替换主程序;放在各屏提前 return 之前,更新中切走也照常完成。
    update_poll();
    // 词典屏的后台装载也靠这里推进;不在词典屏时同样排空它的闭包队列,免得堆着。
    dictapp::tick();
    if(g_screen == Screen::DictApp) return;
    if(g_screen == Screen::Flomo) { flomo::tick(); return; }
    if(g_screen == Screen::Terminal) { terminal::tick(); return; }
    // AI 聊天:后台请求跑完的结果回到主线程再贴进浮窗(浮窗已关就丢弃)。
    ai_chat_poll();
    // 模板日记的天气请求同理。
    weather_poll();
    // 其它后台一次性任务(WebDAV 同步、AI 润色/提示/Flomo 发送/Token)。
    sync_poll();
    polish_poll();
    flomo_send_poll();
    flomo_token_poll();
    prompt_poll();
    // 全文搜索逐批推进:每 ~30ms 处理一小批,进度写进状态栏;跑完再重绘结果。
    if(g_screen == Screen::Browser && g_browser.scanActive) {
        uint32_t tick = lv_tick_get();
        if(g_browser.scanNextTick == 0 || (int32_t)(tick - g_browser.scanNextTick) >= 0) {
            g_browser.scanNextTick = tick + 30;
            browser_step_full_text_scan();
            if(g_browser.scanActive) {
                set_status("全文搜索 " + std::to_string(g_browser.scanDone) + "/" +
                           std::to_string(g_browser.scanTotal) + "  Esc取消");
            } else {
                render();
            }
        }
    }
    static uint32_t next_main_status_ms = 0;
    if(g_bl_osd_until && (int32_t)(lv_tick_get() - g_bl_osd_until) >= 0) backlight_osd_hide();
    if(g_screen == Screen::Main && g_status) {
        uint32_t tick = lv_tick_get();
        if(g_main_ymd != 0 && g_main_ymd != local_ymd()) {
            render();
            next_main_status_ms = 0;
            return;
        }
        if(next_main_status_ms == 0 || (int32_t)(tick - next_main_status_ms) >= 0) {
            // 和当前标签文本相同就不重绘,让 5 秒一次的刷新不产生多余的重排。
            // 用标签实际文本比较,临时提示被状态栏覆盖后还能照常恢复。
            std::string s = main_status_text();
            const char *cur = lv_label_get_text(g_status);
            if(!cur || s != cur) set_status(s);
            next_main_status_ms = tick + 5000;
        }
    }
    if(g_screen != Screen::Editor || !g_editor || g_editor_blocked) return;
    if(!g_file_edit_path.empty() || g_quick_slot >= 0) {
        if(!g_settings.auto_save()) return;
        // tick 每 5ms 跑一次,而 editor_dirty 要对全文做哈希、保存还要 fsync 整个文件。
        // 和日记模式一样攒 1 秒再落盘。
        uint32_t now = lv_tick_get();
        if(g_next_recovery_ms != 0 && (int32_t)(now - g_next_recovery_ms) < 0) return;
        g_next_recovery_ms = now + 1000;
        if(editor_dirty()) save_editor_text();
        return;
    }
    if(!g_ol.editPath.empty()) return;  // 大纲正文文件不做草稿恢复
    uint32_t now = lv_tick_get();
    if(g_next_recovery_ms != 0 && (int32_t)(now - g_next_recovery_ms) < 0) return;
    g_next_recovery_ms = now + 3000;

    std::string body = lv_textarea_get_text(g_editor);
    if(body.empty() || !utf8_valid(body)) return;
    // 增量算哈希,别为了比对再拼一份 body + 文件名的临时串。
    size_t h = fnv1a_append(fnv1a_init(), body.data(), body.size());
    h = fnv1a_append(h, "\n", 1);
    h = fnv1a_append(h, g_edit_file.data(), g_edit_file.size());
    h = fnv1a_append(h, "\n", 1);
    h = fnv1a_append(h, g_prompt.data(), g_prompt.size());
    if(h == g_last_recovery_hash) return;

    if(g_settings.auto_save()) {
        // 空闲自动提交:沿用同一文件,不写历史版本,避免重复建档
        std::string content = make_journal_text(g_prompt, body);
        bool ok = false;
        if(g_edit_file.empty()) {
            std::string name;
            ok = g_journal.save_entry(content, &name);
            if(ok) g_edit_file = name;
        } else {
            ok = g_journal.save_entry_raw(g_edit_file, content, false);
        }
        if(ok) {
            g_journal.clear_recovery_draft();
            // 自动保存后标记干净,Esc 退出时就不会再写一遍(还会白白生成一个历史版本)
            editor_mark_clean();
            g_last_recovery_hash = h;
        }
        return;
    }
    if(!g_settings.recovery_draft()) return;

    std::string meta;
    meta += "mode=journal\n";
    meta += "filename=" + g_edit_file + "\n";
    meta += "prompt=" + g_prompt + "\n";
    meta += "timestamp=" + std::to_string((long long)time(nullptr)) + "\n";
    if(g_journal.save_recovery_draft(body, meta)) {
        g_last_recovery_hash = h;
    }
}
