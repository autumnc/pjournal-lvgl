#include "settings.h"

#include "file_util.h"
#include "util.h"

#include <cstdlib>
#include <map>
#include <mutex>

namespace dictapp {

Settings g_settings;

namespace {

std::mutex g_mutex;
std::map<std::string, std::string> g_shared_cache;
std::map<std::string, std::string> g_own_cache;

// 共用键和自有键放两个 map,免得同名键互相污染。
std::string read_key(const std::string &dir, const std::string &key,
                     std::map<std::string, std::string> &cache) {
    auto it = cache.find(key);
    if(it != cache.end()) return it->second;
    std::string value = read_whole_file(path_join(dir, key));
    while(!value.empty() && (value.back() == '\n' || value.back() == '\r')) value.pop_back();
    cache[key] = value;
    return value;
}

void write_key(const std::string &dir, const std::string &key, const std::string &value,
               std::map<std::string, std::string> &cache) {
    ensure_dir_path(dir);
    if(safe_write_file(path_join(dir, key), value)) cache[key] = value;
}

std::string pick(const std::string &value, const std::string &fallback) {
    return value.empty() ? fallback : value;
}

int clamp_int(const std::string &value, const char *fallback, int lo, int hi) {
    int n = atoi(pick(value, fallback).c_str());
    if(n < lo) n = lo;
    if(n > hi) n = hi;
    return n;
}

}  // namespace

std::string Settings::shared_dir() const { return home_dir() + "/.pjournal-lvgl/settings"; }
std::string Settings::own_dir() const { return home_dir() + "/.typix-dict/settings"; }

bool Settings::begin() {
    ensure_dirs();
    ensure_dir_path(shared_dir());
    ensure_dir_path(own_dir());
    return true;
}

std::string Settings::shared(const std::string &key, const std::string &fallback) const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return pick(read_key(shared_dir(), key, g_shared_cache), fallback);
}

void Settings::set_shared(const std::string &key, const std::string &value) {
    std::lock_guard<std::mutex> lock(g_mutex);
    write_key(shared_dir(), key, value, g_shared_cache);
}

void invalidate_shared_cache() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_shared_cache.clear();
}

std::string Settings::own(const std::string &key, const std::string &fallback) const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return pick(read_key(own_dir(), key, g_own_cache), fallback);
}

void Settings::set_own(const std::string &key, const std::string &value) {
    std::lock_guard<std::mutex> lock(g_mutex);
    write_key(own_dir(), key, value, g_own_cache);
}

std::string Settings::theme() const { return shared("theme", "dark"); }

int Settings::ui_font_size() const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return clamp_int(read_key(shared_dir(), "ui_font_size", g_shared_cache), "34", 24, 60);
}

std::string Settings::ui_font_file() const { return shared("font_file", ""); }
std::string Settings::ui_font_bold_file() const { return shared("font_bold_file", ""); }

std::string Settings::library_dir() const { return own("dict_dir", "/mnt/sd/Dict"); }
void Settings::set_library_dir(const std::string &dir) { set_own("dict_dir", dir); }
std::string Settings::last_dict() const { return own("last_dict", ""); }
void Settings::set_last_dict(const std::string &name) { set_own("last_dict", name); }

int Settings::entry_font_size() const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return clamp_int(read_key(own_dir(), "entry_font_size", g_own_cache), "24", 16, 72);
}

int Settings::entry_line_height_pct() const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return clamp_int(read_key(own_dir(), "entry_line_height", g_own_cache), "160", 100, 250);
}

int Settings::margin_px() const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return clamp_int(read_key(own_dir(), "margin", g_own_cache), "24", 0, 120);
}

std::string Settings::data_dir() const { return home_dir() + "/.typix-dict"; }
std::string Settings::cache_dir() const { return data_dir() + "/cache"; }

void Settings::ensure_dirs() const {
    // 词典库目录不建:用户没放词典时建个空目录出来只会让人以为装好了。
    // 界面那边对「目录不存在」有自己的提示。
    ensure_dir_path(data_dir());
    ensure_dir_path(cache_dir());
}

}  // namespace dictapp
