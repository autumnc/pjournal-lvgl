#include "font_manager.h"

#include "util.h"

#include <lvgl.h>
#include <src/libs/freetype/lv_freetype.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <dirent.h>
#include <sys/stat.h>

namespace dictapp {

FontManager g_fonts;

static bool font_ext(const std::string &p) {
    const size_t dot = p.rfind('.');
    if(dot == std::string::npos) return false;
    std::string e = p.substr(dot);
    std::transform(e.begin(), e.end(), e.begin(),
                   [](unsigned char c) { return (char)tolower(c); });
    return e == ".ttf" || e == ".otf" || e == ".ttc";
}

void FontManager::scan(const std::string &dir) {
    fonts_.clear();
    std::vector<std::string> dirs{dir};
    // 用下标遍历而不是迭代器:循环里会往 dirs 里塞子目录,范围 for 的迭代器
    // 一 reallocate 就废了。
    for(size_t di = 0; di < dirs.size(); ++di) {
        DIR *d = opendir(dirs[di].c_str());
        if(!d) continue;
        while(dirent *de = readdir(d)) {
            const std::string name = de->d_name;
            if(name.empty() || name[0] == '.') continue;
            const std::string path = dirs[di] + "/" + name;
            struct stat st {};
            if(stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                dirs.push_back(path);
            } else if(font_ext(path)) {
                fonts_.push_back({path, name});
            }
        }
        closedir(d);
    }
    std::sort(fonts_.begin(), fonts_.end(),
              [](const auto &a, const auto &b) { return a.name < b.name; });
}

void FontManager::scan_defaults() {
    const char *env = getenv("READER_FONT_DIR");
    if(env && *env) {
        scan(env);
        return;
    }
    // 先扫当前用户的 ~/.fonts,一支都没找到才退到系统的 —— 用户装的那支按
    // APPS.md 的约定应该赢。
    scan(home_dir() + "/.fonts");
    if(!fonts_.empty()) return;
    scan("/usr/share/fonts");
}

// 这个字体认下 probes 里几个码位。挑回退字体要靠「认下几个」来排序,
// 不是简单的是/否 —— 同一档里覆盖广的该排在前面。
static int face_cover_count(const std::string &path, const uint32_t *codepoints, size_t count) {
    if(path.empty()) return 0;
    FT_Library lib = nullptr;
    if(FT_Init_FreeType(&lib) != 0) return 0;
    FT_Face face = nullptr;
    int hits = 0;
    if(FT_New_Face(lib, path.c_str(), 0, &face) == 0) {
        for(size_t i = 0; i < count; ++i) {
            if(FT_Get_Char_Index(face, codepoints[i]) != 0) ++hits;
        }
        FT_Done_Face(face);
    }
    FT_Done_FreeType(lib);
    return hits;
}

bool FontManager::supports_cjk(const std::string &path) const {
    static const uint32_t probe[] = {0x4E2D, 0x3002};  // 中 。
    return face_cover_count(path, probe, 2) > 0;
}

std::string FontManager::first_cjk_font() const {
    // 探针命中最多的那支:同样是「认中文」,覆盖广的当回退更值。
    std::string best;
    int best_hits = 0;
    static const uint32_t probe[] = {0x4E2D, 0x3002, 0x4EBA, 0x56FD, 0x65E5};
    for(const auto &f : fonts_) {
        const int hits = face_cover_count(f.path, probe, sizeof probe / sizeof *probe);
        if(hits > best_hits) {
            best_hits = hits;
            best = f.path;
        }
    }
    return best;
}

std::string FontManager::default_font_path() const {
    const std::string cjk = first_cjk_font();
    if(!cjk.empty()) return cjk;
    if(!fonts_.empty()) return fonts_.front().path;
    return "";
}

void FontManager::resolve_fallback(const std::string &primary) {
    fallback_resolved_ = true;
    // 回退只挑「不是主字体、且认中文」的那支。挑不出就不挂 —— 和没有回退一样,
    // 主字体自己那套照常用。
    for(const auto &f : fonts_) {
        if(f.path == primary) continue;
        if(!supports_cjk(f.path)) continue;
        fallback_path_ = f.path;
        return;
    }
}

lv_font_t *FontManager::create_one(const std::string &path, int size, FontStyle style) {
    if(path.empty()) return nullptr;
    auto key = std::make_tuple(path, size, (int)style);
    auto it = loaded_.find(key);
    if(it != loaded_.end()) return it->second;
    lv_freetype_font_style_t fs = LV_FREETYPE_FONT_STYLE_NORMAL;
    if(style == FontStyle::Bold) fs = LV_FREETYPE_FONT_STYLE_BOLD;
    else if(style == FontStyle::Italic) fs = LV_FREETYPE_FONT_STYLE_ITALIC;
    lv_font_t *font = lv_freetype_font_create(path.c_str(), LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                              (uint32_t)size, fs);
    if(!font) return nullptr;
    loaded_[key] = font;
    return font;
}

lv_font_t *FontManager::create(const std::string &path, int size, FontStyle style) {
    if(path.empty()) return nullptr;
    if(!fallback_resolved_) resolve_fallback(path);
    lv_font_t *font = create_one(path, size, style);
    if(!font) return nullptr;
    // 回退挂成单向的一跳,A 指 B 而 B 不指回 A —— 两跳互相指的话
    // lv_font_get_glyph_dsc 里的 while(f) f = f->fallback 就转不出来了。
    if(!fallback_path_.empty() && fallback_path_ != path) {
        lv_font_t *fb = create_one(fallback_path_, size, FontStyle::Normal);
        if(fb && fb != font) font->fallback = fb;
    }
    return font;
}

lv_font_t *FontManager::load(const std::string &path, int size, FontStyle style) {
    lv_font_t *font = create(path, size, style);
    if(!font) return nullptr;
    current_ = font;
    current_path_ = path;
    current_size_ = size;
    return current_;
}

FontManager::~FontManager() {
    for(auto &p : loaded_) {
        if(p.second) lv_freetype_font_delete(p.second);
    }
}

}  // namespace dictapp
