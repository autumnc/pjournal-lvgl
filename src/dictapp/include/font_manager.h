#pragma once

#include <lvgl.h>

#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace dictapp {

struct FontInfo {
    std::string path;
    std::string name;
};

enum class FontStyle { Normal, Bold, Italic };

// 扫描并加载 TTF/OTF。界面 chrome 用 load() 拿 lv_font_t;阅读正文不走这里 ——
// 正文要按页码逐个字形定位,直接吃 FreeType 的位图(见 engine/free_type_font.h)。
class FontManager {
public:
    // 扫哪个目录由调用方给($HOME/.fonts、/usr/share/fonts,或 READER_FONT_DIR)。
    void scan(const std::string &dir);
    // 一次扫两个目录:先 ~/.fonts,一支都没扫到才退到 /usr/share/fonts。
    void scan_defaults();

    const std::vector<FontInfo> &fonts() const { return fonts_; }

    // 默认界面字体:优先认中文的那支,没有就随便给一支。
    std::string default_font_path() const;
    // 第一支认下 中 。 的字体。挑不出给空串。
    std::string first_cjk_font() const;

    bool supports_cjk(const std::string &path) const;
    bool supports_symbols(const std::string &path) const;

    // size 是像素高度。style 要粗/斜而字体没有对应 face 时,lv_freetype 会合成。
    // 中文字体、生僻字平面、符号、emoji 等按需挂成回退链,标题和输入法候选里
    // 才不会掉豆腐。
    lv_font_t *load(const std::string &path, int size, FontStyle style = FontStyle::Normal);
    lv_font_t *current() const { return current_; }
    int current_size() const { return current_size_; }
    std::string current_path() const { return current_path_; }

    ~FontManager();

private:
    lv_font_t *create(const std::string &path, int size, FontStyle style);
    lv_font_t *create_one(const std::string &path, int size, FontStyle style);
    std::vector<std::string> pick_wide(const std::string &primary) const;
    std::string pick_emoji(const std::string &primary, bool want_color,
                           const std::string &exclude) const;
    std::string pick_symbol(const std::string &primary) const;
    std::vector<std::string> pick_fallbacks(const std::string &primary) const;

    std::vector<FontInfo> fonts_;
    std::map<std::tuple<std::string, int, int>, lv_font_t *> loaded_;
    lv_font_t *current_ = nullptr;
    int current_size_ = 0;
    std::string current_path_;
    std::vector<std::string> fallback_chain_;
    std::string fallback_primary_;
    bool fallback_resolved_ = false;
};

extern FontManager g_fonts;

}  // namespace dictapp
