#include "settings.h"

#include "safe_file.h"

#include <cstdlib>
#include <map>
#include <mutex>
#include <pwd.h>
#include <unistd.h>

Settings g_settings;

static std::mutex g_mutex;
static std::map<std::string, std::string> g_cache;

std::string home_dir() {
    const char *home = getenv("HOME");
    if(home && *home) return home;
    if(struct passwd *pw = getpwuid(getuid())) return pw->pw_dir;
    return "/";
}

std::string Settings::settings_dir() const {
    return home_dir() + "/.pjournal-lvgl/settings";
}

bool Settings::begin() {
    return ensure_dir_path(settings_dir());
}

std::string Settings::get(const std::string &key, const std::string &def) const {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_cache.find(key);
    if(it != g_cache.end()) return it->second.empty() ? def : it->second;
    std::string path = settings_dir() + "/" + key;
    std::string value = read_whole_file(path);
    while(!value.empty() && (value.back() == '\n' || value.back() == '\r')) value.pop_back();
    g_cache[key] = value;
    return value.empty() ? def : value;
}

void Settings::set(const std::string &key, const std::string &value) {
    std::lock_guard<std::mutex> lock(g_mutex);
    ensure_dir_path(settings_dir());
    if(safe_write_file(settings_dir() + "/" + key, value)) g_cache[key] = value;
}

std::string Settings::journal_dir() const { return get("journal_dir", home_dir() + "/pjournal"); }
std::string Settings::theme() const { return get("theme", "dark"); }
std::string Settings::font_file() const { return get("font_file", ""); }
std::string Settings::font_bold_file() const { return get("font_bold_file", ""); }
std::string Settings::font_italic_file() const { return get("font_italic_file", ""); }
int Settings::font_size() const {
    int n = atoi(get("font_size", "24").c_str());
    if(n < 12) n = 12;
    if(n > 72) n = 72;
    return n;
}
int Settings::ime_font_size() const {
    int n = atoi(get("ime_font_size", "27").c_str());
    if(n < 12) n = 12;
    if(n > 72) n = 72;
    return n;
}
int Settings::ui_font_size() const {
    int n = atoi(get("ui_font_size", "34").c_str());
    if(n < 24) n = 24;
    if(n > 60) n = 60;
    return n;
}
int Settings::line_spacing() const {
    int n = atoi(get("line_spacing", "6").c_str());
    if(n < 0) n = 0;
    if(n > 40) n = 40;
    return n;
}
int Settings::max_text_kb() const {
    int n = atoi(get("max_text_kb", "1024").c_str());
    if(n < 0) n = 0;
    if(n > 65536) n = 65536;
    return n;
}
bool Settings::markdown_render() const { return get("md_render", "1") != "0"; }
bool Settings::version_history() const { return get("version_history", "1") != "0"; }
bool Settings::first_line_indent() const { return get("first_line_indent", "0") == "1"; }
bool Settings::auto_save() const { return get("auto_save", "0") == "1"; }
bool Settings::recovery_draft() const { return get("recovery_draft", "1") != "0"; }
std::string Settings::app_mode() const { return get("app_mode", "journal"); }
std::string Settings::home_view() const { return get("home_view", "week"); }
std::string Settings::input_mode() const { return get("input_mode", "builtin"); }
std::string Settings::editor_mode() const { return get("editor_mode", "normal"); }
std::string Settings::editor_orientation() const { return get("editor_orientation", "horizontal"); }
bool Settings::vertical_reference_line() const { return get("vertical_ref_line", "0") == "1"; }
std::string Settings::vertical_reference_line_style() const {
    std::string s = get("vertical_ref_line_style", "solid");
    if(s != "dash" && s != "dot") return "solid";
    return s;
}
std::string Settings::wlan_interface() const {
    const char *env = getenv("PJOURNAL_WLAN");
    return env && *env ? env : get("wlan_interface", "wlan0");
}
bool Settings::wifi_power() const { return get("wifi_power", "1") != "0"; }
int Settings::backlight_percent() const {
    // 0 等于「没设过」。最低档位是 5%,所以 0 不会跟真实档位撞上。
    int n = atoi(get("backlight", "0").c_str());
    if(n < 0) n = 0;
    if(n > 100) n = 100;
    return n;
}

static int timeout_seconds(const std::string &key, const std::string &def) {
    int n = atoi(g_settings.get(key, def).c_str());
    static const int kAllowed[] = {0, 5, 10, 30, 60, 300, 600, 1200, 1800, 3600};
    for(int v : kAllowed)
        if(n == v) return n;
    return atoi(def.c_str());
}
int Settings::idle_dim_sec() const { return timeout_seconds("idle_dim_sec", "30"); }
bool Settings::idle_screenoff() const { return get("idle_screenoff", "1") != "0"; }
int Settings::idle_sleep_sec() const { return timeout_seconds("idle_sleep_sec", "0"); }
int Settings::lid_sleep_sec() const { return timeout_seconds("lid_sleep_sec", "300"); }

std::string Settings::imeFuzzy() const { return get("ime_fuzzy", "zcs"); }
std::string Settings::imePredictMode() const { return get("ime_predict_mode", "always"); }
bool Settings::imeSentence() const { return get("ime_sentence", "1") != "0"; }
bool Settings::imeDocContext() const { return get("ime_doc_context", "1") != "0"; }
bool Settings::imeCandidateHighlight() const { return get("ime_candidate_highlight", "0") == "1"; }
std::string Settings::letterSelKey() const { return get("letter_sel_key", "off"); }
bool Settings::imeDebug() const { return get("ime_debug", "0") == "1"; }
